/* MS-PL. Fullscreen DirectDraw 7 and Direct3D 7. The driver may let such a program draw into hidden surfaces
 * and copy every finished frame to the one that Windows shows. DirectDraw also allows changes to the visible
 * surface without a flip, by the program and by GDI, and nothing of that may get lost.
 *
 * Each run draws with the 3D engine, flips, and looks at the front and the back buffers. Then it changes the
 * visible surface in every possible way. A lock of the front surface shows what is in the one of Windows.
 *
 * ddraw-check                   all checks
 * ddraw-check speed [layers]    frames per second with so many blended layers, 1024x768, 32 bits
 * ddraw-check show              only the first run, and leaves each step on the screen for a while
 * ddraw-check one               only the first run, for a trace
 * gcc -O2 -Wall -static ddraw-check.c -o ddraw-check.exe -lddraw -ldxguid -luser32 -lgdi32 */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

enum { CELL = 32, FRAMES = 12 };

static int failures, checks, show;
static HWND window;
static IDirectDraw7 *dd;
static IDirect3D7 *d3d;
static IDirectDrawSurface7 *front, *back;
static IDirect3DDevice7 *dev;
static int width, height, bits;
static char run[80];

static void expect(int ok, const char *what, unsigned long got, unsigned long want)
{
   checks++;
   if (ok) return;
   if (failures++ < 40) printf("FAIL %s, %s: %08lx, not %08lx\n", run, what, got, want);
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), #call, hr_, 0); } while (0)

static void look(void)
{
   MSG m;
   while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
   if (show) Sleep(3000);
}

/* Colors that 16 bits hold exactly. The low bits repeat the high ones, as the GPU expands them. */
static DWORD color(int n)
{
   const DWORD r = (n * 7 + 3) & 31, g = (n * 11 + 9) & 63, b = (n * 5 + 1) & 31;
   return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}
static DWORD native(DWORD c) { return bits == 16 ? (c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 0x1f) : c; }
static DWORD at(const DDSURFACEDESC2 *d, int x, int y)
{
   const BYTE *line = (const BYTE *)d->lpSurface + y * d->lPitch;
   return bits == 16 ? ((const WORD *)line)[x] : ((const DWORD *)line)[x] & 0xffffff;
}

/* A frame is a grid of cells in different colors, so any pixel in the wrong place shows. */
static DWORD cell(int frame, int x, int y) { return color(frame * 3 + x / CELL + y / CELL * 5); }

static void draw(IDirectDrawSurface7 *target, int frame, const RECT *part)
{
   struct { float x, y, z, w; DWORD c; } q[6];
   OK(IDirect3DDevice7_SetRenderTarget(dev, target, 0));
   D3DVIEWPORT7 v = {0, 0, width, height, 0, 1};
   OK(IDirect3DDevice7_SetViewport(dev, &v));
   if (!part) OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xffff00ff, 1, 0));
   OK(IDirect3DDevice7_BeginScene(dev));
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, FALSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_DITHERENABLE, FALSE);
   for (int y = part ? part->top : 0; y < (part ? part->bottom : height); y += CELL)
      for (int x = part ? part->left : 0; x < (part ? part->right : width); x += CELL) {
         static const int corner[6] = {0, 1, 2, 2, 1, 3};
         for (int i = 0; i < 6; i++) {
            q[i].x = x + (corner[i] & 1 ? CELL : 0) - .5f;
            q[i].y = y + (corner[i] & 2 ? CELL : 0) - .5f;
            q[i].z = 0;
            q[i].w = 1;
            q[i].c = 0xff000000 | cell(frame, x, y);
         }
         if (FAILED(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 6, 0)))
            expect(0, "DrawPrimitive", 0, 0);
      }
   OK(IDirect3DDevice7_EndScene(dev));
}

/* A rectangle that was changed after the frame was drawn, with its color */
struct patch { RECT r; DWORD c; };

static DWORD wanted(int frame, const struct patch *p, int patches, int x, int y)
{
   for (int i = patches - 1; i >= 0; i--)
      if (x >= p[i].r.left && x < p[i].r.right && y >= p[i].r.top && y < p[i].r.bottom) return p[i].c;
   return cell(frame, x, y);
}

static void compare(IDirectDrawSurface7 *s, int frame, const struct patch *p, int patches, const char *what)
{
   DDSURFACEDESC2 d = {sizeof(d)};
   const HRESULT hr = IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
   expect(SUCCEEDED(hr), what, hr, 0);
   if (FAILED(hr)) return;
   int wrong = 0;
   char more[120];
   DWORD got = 0, want = 0;
   for (int y = 0; y < height; y++)
      for (int x = 0; x < width; x++) {
         const DWORD g = at(&d, x, y), w = native(wanted(frame, p, patches, x, y));
         if (g != w && !wrong++) sprintf(more, "%s, first at %d,%d", what, x, y), got = g, want = w;
      }
   IDirectDrawSurface7_Unlock(s, NULL);
   if (wrong) sprintf(more + strlen(more), ", %d pixels", wrong);
   expect(!wrong, wrong ? more : what, got, want);
}

static void fill(IDirectDrawSurface7 *s, struct patch p)
{
   DDBLTFX fx = {sizeof(fx)};
   fx.dwFillColor = native(p.c);
   OK(IDirectDrawSurface7_Blt(s, &p.r, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
}

static void write_pixels(IDirectDrawSurface7 *s, struct patch p, BOOL whole)
{
   DDSURFACEDESC2 d = {sizeof(d)};
   const HRESULT hr = IDirectDrawSurface7_Lock(s, whole ? NULL : &p.r, &d, DDLOCK_WAIT | (whole ? DDLOCK_WRITEONLY : 0), NULL);
   expect(SUCCEEDED(hr), "Lock to write", hr, 0);
   if (FAILED(hr)) return;
   for (int y = 0; y < p.r.bottom - p.r.top; y++)
      for (int x = 0; x < p.r.right - p.r.left; x++) {
         BYTE *line = (BYTE *)d.lpSurface + (y + (whole ? p.r.top : 0)) * d.lPitch;
         const int column = x + (whole ? p.r.left : 0);
         if (bits == 16) ((WORD *)line)[column] = native(p.c);
         else ((DWORD *)line)[column] = p.c;
      }
   OK(IDirectDrawSurface7_Unlock(s, whole ? NULL : &p.r));
}

/* Windows 7 may keep what GDI draws for a moment before it goes to the screen. */
static void gdi(HDC dc, struct patch p)
{
   HBRUSH b = CreateSolidBrush(RGB(p.c >> 16 & 255, p.c >> 8 & 255, p.c & 255));
   expect(FillRect(dc, &p.r, b) != 0, "FillRect", GetLastError(), 0);
   GdiFlush();
   DeleteObject(b);
   Sleep(150);
}

static BOOL open_screen(int w, int h, int depth, int buffers, BOOL use_3d)
{
   DDSURFACEDESC2 d = {sizeof(d)};
   DDSCAPS2 caps = {DDSCAPS_BACKBUFFER};
   width = w, height = h, bits = depth;
   HRESULT hr = IDirectDraw7_SetDisplayMode(dd, w, h, depth, 0, 0);
   d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
   d.dwBackBufferCount = buffers;
   d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY | (use_3d ? DDSCAPS_3DDEVICE : 0);
   if (SUCCEEDED(hr)) hr = IDirectDraw7_CreateSurface(dd, &d, &front, NULL);
   if (SUCCEEDED(hr)) hr = IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back);
   if (SUCCEEDED(hr) && use_3d) hr = IDirect3D7_CreateDevice(d3d, &IID_IDirect3DHALDevice, back, &dev);
   expect(SUCCEEDED(hr), "screen", hr, 0);
   return SUCCEEDED(hr);
}

static void close_screen(void)
{
   if (dev) IDirect3DDevice7_Release(dev);
   if (back) IDirectDrawSurface7_Release(back);
   if (front) IDirectDrawSurface7_Release(front);
   dev = NULL;
   front = back = NULL;
}

/* Changes of the visible surface, which shows this frame */
static void change_front(int frame)
{
   struct patch p[3];
   int n = 0;
   fill(front, p[n++] = (struct patch){{5, 7, 105, 57}, color(60)});
   compare(front, frame, p, n, "front after a fill");
   look();
   write_pixels(front, p[n++] = (struct patch){{120, 7, 220, 57}, color(61)}, FALSE);
   compare(front, frame, p, n, "front after a lock of a part");
   write_pixels(front, p[n++] = (struct patch){{230, 7, 330, 57}, color(62)}, TRUE);
   compare(front, frame, p, n, "front after a lock of everything");
   look();
   const RECT some = {64, 96, 192, 160};
   const struct patch unread = {{200, 100, 300, 150}, color(64)}; /* Nobody reads this fill before the 3D graphics. */
   fill(front, unread);
   draw(front, 20, &some);
   for (int y = some.top; y < some.bottom; y += CELL)
      for (int x = some.left; x < some.right; x += 2 * CELL) {
         DDSURFACEDESC2 d = {sizeof(d)};
         if (FAILED(IDirectDrawSurface7_Lock(front, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL))) continue;
         const DWORD got = at(&d, x + 9, y + 9), beside = at(&d, 330, y + 9), filled = at(&d, 250, 120);
         IDirectDrawSurface7_Unlock(front, NULL);
         expect(got == native(cell(20, x, y)), "3D graphics in the front", got, native(cell(20, x, y)));
         expect(filled == native(unread.c), "a fill right before them", filled, native(unread.c));
         expect(beside == native(cell(frame, 330, y + 9)), "beside them", beside, native(cell(frame, 330, y + 9)));
      }
   look();
   HDC dc = NULL;
   if (SUCCEEDED(IDirectDrawSurface7_GetDC(front, &dc))) {
      const struct patch a = {{340, 7, 440, 57}, color(63)};
      gdi(dc, a);
      OK(IDirectDrawSurface7_ReleaseDC(front, dc));
      DDSURFACEDESC2 d = {sizeof(d)};
      if (SUCCEEDED(IDirectDrawSurface7_Lock(front, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL))) {
         const DWORD got = at(&d, 400, 30);
         IDirectDrawSurface7_Unlock(front, NULL);
         expect(got == native(a.c), "front after GetDC", got, native(a.c));
      }
   }
}

static void test(int w, int h, int depth, int buffers, DWORD flip)
{
   sprintf(run, "%dx%dx%d, %d back buffers, %s", w, h, depth, buffers, flip & DDFLIP_NOVSYNC ? "fast" : "with VSync");
   if (!open_screen(w, h, depth, buffers, TRUE)) { close_screen(); return; }
   struct patch p[12] = {0};
   int n = 0;
   for (int f = 0; f < FRAMES; f++) {
      /* Flips turn the chain by one surface, so the back buffer has an old frame. */
      if (f > buffers) compare(back, f - buffers - 1, NULL, 0, "back buffer");
      draw(back, f, NULL);
      if (f == FRAMES - 2) { /* Also with something that the program adds by itself */
         p[0] = (struct patch){{11, 13, 200, 77}, color(50)};
         p[1] = (struct patch){{301, 99, 333, 131}, color(51)};
         fill(back, p[0]);
         write_pixels(back, p[1], FALSE);
         n = 2;
      } else {
         n = 0;
      }
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | flip));
      if (f % 3 || f >= FRAMES - 2) compare(front, f, p, n, "front buffer");
   }
   look();

   /* One surface of the chain is the one of GDI, and the driver treats it in another way. So each of them comes
    * to the front once. Fast frames before that let the kernel driver leave copies out. */
   for (int i = 0; i <= buffers; i++) {
      const int frame = FRAMES + i;
      LARGE_INTEGER a, b, f;
      QueryPerformanceFrequency(&f);
      QueryPerformanceCounter(&a);
      do { /* A whole number of turns of the chain */
         for (int k = 0; k <= buffers; k++) {
            OK(IDirect3DDevice7_SetRenderTarget(dev, back, 0));
            OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0));
            OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | flip));
         }
         QueryPerformanceCounter(&b);
      } while (b.QuadPart - a.QuadPart < f.QuadPart);
      draw(back, frame, NULL);
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | flip));
      change_front(frame);
   }

   /* The picture of GDI, where dialogs of the program appear. GDI draws into the surface of Windows. */
   const int gdi_frame = 30;
   for (int i = 0; i <= buffers; i++) { /* All of them get the same picture, whichever one is that of GDI. */
      draw(back, gdi_frame, NULL);
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | flip));
   }
   OK(IDirectDraw7_FlipToGDISurface(dd));
   HDC screen = GetDC(window);
   n = 0;
   gdi(screen, p[n++] = (struct patch){{40, 200, 140, 260}, color(70)});
   look();
   IDirectDrawSurface7 *visible = NULL;
   OK(IDirectDraw7_GetGDISurface(dd, &visible));
   if (visible) {
      compare(visible, gdi_frame, p, n, "GDI surface");
      fill(visible, p[n++] = (struct patch){{200, 200, 300, 260}, color(71)});
      compare(visible, gdi_frame, p, n, "GDI surface after a fill");
      write_pixels(visible, p[n++] = (struct patch){{120, 240, 220, 300}, color(72)}, TRUE);
      compare(visible, gdi_frame, p, n, "GDI surface after a lock");
      look();
      gdi(screen, p[n++] = (struct patch){{400, 200, 480, 260}, color(73)});
      compare(visible, gdi_frame, p, n, "GDI surface after more of GDI");
      /* Nobody reads the surface in between, so the driver has not seen what GDI has drawn. */
      gdi(screen, p[n++] = (struct patch){{40, 300, 140, 360}, color(74)});
      fill(visible, p[n++] = (struct patch){{100, 320, 200, 380}, color(75)});
      gdi(screen, p[n++] = (struct patch){{300, 300, 400, 360}, color(76)});
      write_pixels(visible, p[n++] = (struct patch){{350, 320, 450, 380}, color(77)}, FALSE);
      compare(visible, gdi_frame, p, n, "GDI surface after both in turn");
      IDirectDrawSurface7_Release(visible);
   }
   ReleaseDC(window, screen);
   for (int f = 31; f < 31 + FRAMES; f++) {
      draw(back, f, NULL);
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | flip));
      compare(front, f, NULL, 0, "front after the picture of GDI");
   }
   close_screen();
}

/* Programs without 3D graphics write all pixels themselves. */
static void test_2d(int depth)
{
   sprintf(run, "only DirectDraw, %d bits", depth);
   if (!open_screen(640, 480, depth, 1, FALSE)) { close_screen(); return; }
   LARGE_INTEGER a, b, f;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&a);
   for (int n = 0; n < 60; n++) {
      const struct patch all = {{0, 0, 640, 480}, color(n)};
      write_pixels(back, all, TRUE);
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | DDFLIP_NOVSYNC));
      if (n % 20 == 19) compare(front, 0, &all, 1, "front buffer");
   }
   QueryPerformanceCounter(&b);
   printf("  %s: %.0f frames/s\n", run, 60. * f.QuadPart / (b.QuadPart - a.QuadPart));
   close_screen();
}

static void speed(int layers, int buffers)
{
   struct { float x, y, z, w; DWORD c; } q[4] = {{0, 0, 0, 1}, {1024, 0, 0, 1}, {0, 768, 0, 1}, {1024, 768, 0, 1}};
   sprintf(run, "speed");
   if (!open_screen(1024, 768, 32, buffers, TRUE)) { close_screen(); return; }
   LARGE_INTEGER a, b, f;
   int n = 0;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&a);
   do {
      for (int i = 0; i < 4; i++) q[i].c = 0x10000000 | color(n / 20);
      OK(IDirect3DDevice7_SetRenderTarget(dev, back, 0));
      OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff204060, 1, 0));
      OK(IDirect3DDevice7_BeginScene(dev));
      IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
      IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, FALSE);
      IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
      IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
      IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
      for (int i = 0; i < layers; i++) IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
      OK(IDirect3DDevice7_EndScene(dev));
      OK(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT | DDFLIP_NOVSYNC));
      n++;
      QueryPerformanceCounter(&b);
   } while (b.QuadPart - a.QuadPart < 4 * f.QuadPart);
   printf("  %d layers, %d back buffers: %.1f frames/s\n", layers, buffers, n * (double)f.QuadPart / (b.QuadPart - a.QuadPart));
   close_screen();
}

/* Windows must not paint into the picture by itself. */
static LRESULT CALLBACK quiet(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
   if (m == WM_ERASEBKGND) return 1;
   if (m == WM_PAINT) ValidateRect(w, NULL);
   return m == WM_PAINT ? 0 : DefWindowProcA(w, m, wp, lp);
}

int main(int argc, char **argv)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
   setvbuf(stdout, NULL, _IONBF, 0);
   show = argc > 1 && !strcmp(argv[1], "show");
   const WNDCLASSA c = {.lpfnWndProc = quiet, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "ddraw-check"};
   RegisterClassA(&c);
   window = CreateWindowExA(WS_EX_TOPMOST, "ddraw-check", "ddraw-check", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, c.hInstance, 0);
   SetForegroundWindow(window);
   HRESULT hr = DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL);
   if (SUCCEEDED(hr)) hr = IDirectDraw7_SetCooperativeLevel(dd, window, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
   if (SUCCEEDED(hr)) hr = IDirectDraw7_QueryInterface(dd, &IID_IDirect3D7, (void **)&d3d);
   if (FAILED(hr)) return printf("FAIL no DirectDraw: %08lx\n", hr), 2;
   if (argc > 1 && !strcmp(argv[1], "speed")) {
      for (int buffers = 1; buffers < 3; buffers++) speed(argc > 2 ? atoi(argv[2]) : 8, buffers);
   } else if (show || (argc > 1 && !strcmp(argv[1], "one"))) {
      test(1024, 768, 32, 1, DDFLIP_NOVSYNC);
   } else {
      test(1024, 768, 32, 1, DDFLIP_NOVSYNC);
      test(1024, 768, 32, 2, DDFLIP_NOVSYNC);
      test(640, 480, 16, 1, 0);
      test(800, 600, 16, 2, DDFLIP_NOVSYNC);
      test(1280, 720, 32, 1, 0);
      test_2d(32);
      test_2d(16);
   }
   IDirectDraw7_RestoreDisplayMode(dd);
   IDirect3D7_Release(d3d);
   IDirectDraw7_Release(dd);
   DestroyWindow(window);
   printf("Fullscreen DirectDraw: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
