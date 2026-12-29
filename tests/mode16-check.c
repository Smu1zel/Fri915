// MS-PL. 16-bit display modes: GDI, windowed Direct3D 9 and OpenGL on a 16-bit
// desktop, then Direct3D 9 and DirectDraw in 16-bit full screen modes.
// mode16-check [show]: "show" holds the pictures for a look at the display.
// cl /W3 /MT /O2 mode16-check.c d3d9.lib ddraw.lib dxguid.lib opengl32.lib user32.lib gdi32.lib dwmapi.lib
//    dwmapi.lib
#define _WIN32_WINNT 0x0601
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <dwmapi.h>
#include <d3d9.h>
#include <ddraw.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 512, H = 384, X = 60, Y = 40 };
static int checks, failures, hold;

static void report(const char *name, int ok, const char *more)
{
   checks++, failures += !ok;
   printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, more[0] ? ": " : "", more);
}

static void pump(void)
{
   MSG m;
   while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
}

static void look(void)
{
   for (int i = 0; hold && i < 60; i++) { pump(); Sleep(100); } // Else Windows calls the program hung
}

static DWORD picture(int x, int y)
{
   return (DWORD)(x * 255 / (W - 1)) << 16 | (DWORD)(y * 255 / (H - 1)) << 8 | (DWORD)((x ^ y) & 255);
}

// Largest difference of any channel
static int apart(DWORD a, DWORD b)
{
   int most = 0;
   for (int c = 0; c < 24; c += 8) {
      const int d = abs((int)(a >> c & 255) - (int)(b >> c & 255));
      if (d > most) most = d;
   }
   return most;
}

static HDC bitmap(int w, int h, DWORD **bits)
{
   BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
   HDC dc = CreateCompatibleDC(NULL);
   SelectObject(dc, CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)bits, NULL, 0));
   return dc;
}

static void drop(HDC dc)
{
   HGDIOBJ b = GetCurrentObject(dc, OBJ_BITMAP);
   DeleteDC(dc);
   DeleteObject(b);
}

static int depth(void)
{
   HDC dc = GetDC(NULL);
   const int bits = GetDeviceCaps(dc, BITSPIXEL);
   ReleaseDC(NULL, dc);
   return bits;
}

// Since Windows 8 the compositor always runs, and 16-bit modes only exist for programs.
static int always_composed(void)
{
   OSVERSIONINFOW v = { .dwOSVersionInfoSize = sizeof(v) };
   LONG (WINAPI *version)(OSVERSIONINFOW *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
   return version && !version(&v) && (v.dwMajorVersion > 6 || (v.dwMajorVersion == 6 && v.dwMinorVersion >= 2));
}

// Windows 7 turns Aero off in 16-bit modes and discards what was drawn before that. Mostly
// it takes 10 ms, but dwmcore.dll may see the new mode first. It takes every depth below
// 32 bits for a display that is not ready and tries again for up to 8.2 seconds.
static int aero_off(void)
{
   const DWORD begin = GetTickCount();
   BOOL on = TRUE;
   while (on && GetTickCount() - begin < 12000) {
      pump();
      DwmIsCompositionEnabled(&on);
      Sleep(10);
   }
   return !on;
}

static LONG set_mode(int w, int h, int bits)
{
   DEVMODEA m = { .dmSize = sizeof(m), .dmPelsWidth = w, .dmPelsHeight = h, .dmBitsPerPel = bits,
                  .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL };
   return ChangeDisplaySettingsA(&m, CDS_FULLSCREEN); // Not stored
}

static HWND open_window(const char *kind, int w, int h)
{
   HWND win = CreateWindowExA(WS_EX_TOPMOST, kind, "mode16-check", WS_POPUP | WS_VISIBLE, X, Y, w, h, 0, 0, 0, 0);
   SetForegroundWindow(win);
   pump();
   Sleep(100);
   return win;
}

// Reads the screen where the window is and compares it with a color function.
static void on_screen(const char *name, DWORD (*want)(int, int), int tolerance)
{
   DWORD *got;
   HDC screen = GetDC(NULL), dc = bitmap(W, H, &got);
   int bad = 0, worst = 0, fx = 0, fy = 0;
   char more[120];
   GdiFlush();
   BitBlt(dc, 0, 0, W, H, screen, X, Y, SRCCOPY);
   GdiFlush();
   for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
         const int d = apart(got[y * W + x], want(x, y));
         if (d > worst) worst = d;
         if (d > tolerance && !bad++) fx = x, fy = y;
      }
   sprintf(more, "worst %d", worst);
   if (bad) sprintf(more + strlen(more), ", %d pixels, first %d,%d got %06lx want %06lx", bad, fx, fy,
                    got[fy * W + fx] & 0xffffff, want(fx, fy));
   report(name, !bad, more);
   drop(dc);
   ReleaseDC(NULL, screen);
}

static DWORD orange(int x, int y) { return 0xff8020; }
static DWORD quarters(int x, int y)
{
   static const DWORD c[4] = { 0xff0000, 0x00ff00, 0x0000ff, 0xffffff };
   return c[(y >= H / 2) * 2 + (x >= W / 2)];
}
static DWORD moved(int x, int y) { return y < H - 10 ? picture(x, y + 10) : picture(x, y); }

static void gdi(void)
{
   DWORD *bits;
   HWND win = open_window("STATIC", W, H);
   HDC dc = GetDC(win), mem = bitmap(W, H, &bits);
   HBRUSH brush = CreateSolidBrush(RGB(0xff, 0x80, 0x20));
   const RECT all = {0, 0, W, H};
   for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) bits[y * W + x] = picture(x, y);
   FillRect(dc, &all, brush);
   on_screen("GDI fill", orange, 8);
   BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
   on_screen("GDI picture", picture, 8);
   look();
   BitBlt(dc, 0, 0, W, H - 10, dc, 0, 10, SRCCOPY);
   on_screen("GDI scroll", moved, 8);

   // Drawing with a device bitmap in between
   HDC dev = CreateCompatibleDC(dc);
   HBITMAP b = CreateCompatibleBitmap(dc, W, H);
   SelectObject(dev, b);
   BitBlt(dev, 0, 0, W, H, mem, 0, 0, SRCCOPY);
   BitBlt(dc, 0, 0, W, H, dev, 0, 0, SRCCOPY);
   on_screen("GDI device bitmap", picture, 8);

   // The kinds that the graphics chip draws under Aero, with software for comparison
   static const char *kinds[] = { "stretch", "blend", "color key", "ClearType" };
   HFONT smooth = CreateFontA(-20, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
   for (int k = 0; k < 4; k++) {
      const BLENDFUNCTION half = {AC_SRC_OVER, 0, 128, 0};
      DWORD *soft, *seen;
      HDC to[3] = {dc, dev, bitmap(W, H, &soft)}, back = bitmap(W, H, &seen);
      int worst[2] = {0};
      char more[60];
      for (int i = 0; i < 3; i++) {
         FillRect(to[i], &all, brush);
         SetStretchBltMode(to[i], COLORONCOLOR);
         if (k == 0) StretchBlt(to[i], 10, 10, 400, 300, mem, 0, 0, 200, 150, SRCCOPY);
         if (k == 1) GdiAlphaBlend(to[i], 10, 10, 400, 300, mem, 0, 0, 400, 300, half);
         if (k == 2) GdiTransparentBlt(to[i], 10, 10, 400, 300, mem, 0, 0, 400, 300, RGB(0, 0, 0));
         if (k == 3) {
            SelectObject(to[i], smooth);
            SetBkMode(to[i], TRANSPARENT);
            for (int y = 0; y < 12; y++) TextOutA(to[i], 5 + y, y * 30, "The quick brown fox jumps over", 30);
            SelectObject(to[i], GetStockObject(SYSTEM_FONT));
         }
      }
      for (int i = 0; i < 2; i++) {
         BitBlt(back, 0, 0, W, H, to[i], 0, 0, SRCCOPY);
         GdiFlush();
         for (int j = 0; j < W * H; j++) {
            const int d = apart(seen[j], soft[j]);
            if (d > worst[i]) worst[i] = d;
         }
      }
      sprintf(more, "worst %d on the screen, %d in a bitmap", worst[0], worst[1]);
      char name[40] = "GDI ";
      report(strcat(name, kinds[k]), worst[0] <= 17 && worst[1] <= 17, more);
      drop(to[2]);
      drop(back);
   }
   DeleteObject(smooth);

   // Text on both must agree
   int differ = 0, ink = 0;
   HFONT f = CreateFontA(-20, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, "Arial");
   HDC both[2] = {dc, mem};
   for (int i = 0; i < 2; i++) {
      FillRect(both[i], &all, GetStockObject(WHITE_BRUSH));
      SelectObject(both[i], f);
      for (int y = 0; y < 12; y++) TextOutA(both[i], 5 + y, y * 30, "The quick brown fox jumps over", 30);
      SelectObject(both[i], GetStockObject(SYSTEM_FONT));
   }
   GdiFlush();
   for (int y = 0; y < H; y += 3)
      for (int x = 0; x < W; x += 3) {
         const DWORD c = GetPixel(dc, x, y);
         differ += (c == 0) != ((bits[y * W + x] & 0xffffff) == 0);
         ink += c == 0;
      }
   report("GDI text", !differ && ink > 100, "");
   DeleteObject(f);
   DeleteDC(dev);
   DeleteObject(b);
   DeleteObject(brush);
   drop(mem);
   ReleaseDC(win, dc);
   DestroyWindow(win);
   pump();
}

// The same four rectangles in any API
static void draw9(IDirect3DDevice9 *d, int w, int h)
{
   for (int i = 0; i < 4; i++) {
      const D3DRECT r = { i % 2 * w / 2, i / 2 * h / 2, (i % 2 + 1) * w / 2, (i / 2 + 1) * h / 2 };
      IDirect3DDevice9_Clear(d, 1, &r, D3DCLEAR_TARGET, quarters(i % 2 * W / 2, i / 2 * H / 2), 1, 0);
   }
}

// And drawn with vertices: red to the right, green down
static HRESULT ramp9(IDirect3DDevice9 *d, int w, int h)
{
   const struct { float x, y, z, q; DWORD c; } v[4] = {
      { -0.5f, -0.5f, 0, 1, 0xff000000 }, { w - 0.5f, -0.5f, 0, 1, 0xffff0000 },
      { -0.5f, h - 0.5f, 0, 1, 0xff00ff00 }, { w - 0.5f, h - 0.5f, 0, 1, 0xffffff00 } };
   IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE);
   IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
   IDirect3DDevice9_SetFVF(d, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
   IDirect3DDevice9_BeginScene(d);
   const HRESULT hr = IDirect3DDevice9_DrawPrimitiveUP(d, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0]));
   IDirect3DDevice9_EndScene(d);
   return hr;
}
static DWORD ramp(int x, int y) { return (DWORD)(x * 255 / (W - 1)) << 16 | (DWORD)(y * 255 / (H - 1)) << 8; }

static void windowed9(IDirect3D9 *d3d, D3DFORMAT format, const char *kind)
{
   char name[100], more[60] = "";
   HWND win = open_window("STATIC", W, H);
   IDirect3DDevice9 *d = NULL;
   D3DPRESENT_PARAMETERS pp = { .BackBufferWidth = W, .BackBufferHeight = H, .BackBufferFormat = format, .BackBufferCount = 1,
                                .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = win, .Windowed = TRUE,
                                .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE };
   HRESULT hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, win, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d);
   sprintf(name, "Direct3D 9 window, %s", kind);
   if (FAILED(hr)) { sprintf(more, "%08lx", hr); report(name, 0, more); DestroyWindow(win); return; }
   for (int i = 0; i < 3; i++) { draw9(d, W, H); hr = IDirect3DDevice9_Present(d, NULL, NULL, NULL, NULL); }
   if (SUCCEEDED(hr)) on_screen(name, quarters, 8);
   else sprintf(more, "%08lx", hr), report(name, 0, more);
   ramp9(d, W, H);
   IDirect3DDevice9_Present(d, NULL, NULL, NULL, NULL);
   strcat(name, ", ramp");
   on_screen(name, ramp, 10);
   IDirect3DDevice9_Release(d);
   DestroyWindow(win);
   pump();
}

static void opengl(void)
{
   WNDCLASSA c = { .style = CS_OWNDC, .lpfnWndProc = DefWindowProcA, .lpszClassName = "mode16gl" };
   RegisterClassA(&c);
   HWND win = open_window("mode16gl", W, H);
   HDC dc = GetDC(win);
   PIXELFORMATDESCRIPTOR p = { sizeof(p), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 16 };
   p.cDepthBits = 16;
   const int n = ChoosePixelFormat(dc, &p);
   HGLRC gl = SetPixelFormat(dc, n, &p) ? wglCreateContext(dc) : NULL;
   if (!gl || !wglMakeCurrent(dc, gl)) report("OpenGL window", 0, "no context");
   else {
      const char *who = (const char *)glGetString(GL_RENDERER);
      report("OpenGL is hardware", who && !strstr(who, "GDI Generic"), who ? who : "none");
      for (int k = 0; k < 3; k++) {
         glEnable(GL_SCISSOR_TEST);
         for (int i = 0; i < 4; i++) {
            const DWORD q = quarters(i % 2 * W / 2, i / 2 * H / 2);
            glScissor(i % 2 * W / 2, (1 - i / 2) * H / 2, W / 2, H / 2);
            glClearColor((q >> 16) / 255.f, (q >> 8 & 255) / 255.f, (q & 255) / 255.f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
         }
         SwapBuffers(dc);
      }
      glFinish();
      on_screen("OpenGL window", quarters, 8);
      wglMakeCurrent(NULL, NULL);
      wglDeleteContext(gl);
   }
   ReleaseDC(win, dc);
   DestroyWindow(win);
   pump();
}

static void full9(IDirect3D9 *d3d, int w, int h, int buffers, UINT interval)
{
   char name[100], more[120] = "";
   HWND win = open_window("STATIC", w, h);
   IDirect3DDevice9 *d = NULL;
   IDirect3DSurface9 *front = NULL;
   D3DPRESENT_PARAMETERS pp = { .BackBufferWidth = w, .BackBufferHeight = h, .BackBufferFormat = D3DFMT_R5G6B5,
                                .BackBufferCount = buffers, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = win,
                                .EnableAutoDepthStencil = TRUE, .AutoDepthStencilFormat = D3DFMT_D16,
                                .PresentationInterval = interval };
   sprintf(name, "Direct3D 9 full screen %dx%dx16, %d back, %s", w, h, buffers,
           interval == D3DPRESENT_INTERVAL_ONE ? "VSync" : "immediate");
   HRESULT hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, win, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d);
   if (FAILED(hr)) { sprintf(more, "%08lx", hr); report(name, 0, more); DestroyWindow(win); return; }
   D3DDISPLAYMODE mode = {0};
   IDirect3DDevice9_GetDisplayMode(d, 0, &mode);
   LARGE_INTEGER f, a, b;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&a);
   int bad = 0, frames = 40;
   for (int i = 0; i < frames && SUCCEEDED(hr); i++) {
      if (i == frames - 1) hr = ramp9(d, w, h);
      else draw9(d, w, h);
      if (SUCCEEDED(hr)) hr = IDirect3DDevice9_Present(d, NULL, NULL, NULL, NULL);
   }
   QueryPerformanceCounter(&b);
   Sleep(60);
   if (SUCCEEDED(hr)) hr = IDirect3DDevice9_CreateOffscreenPlainSurface(d, w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &front, NULL);
   if (SUCCEEDED(hr)) hr = IDirect3DDevice9_GetFrontBufferData(d, 0, front);
   D3DLOCKED_RECT l;
   DWORD got = 0, want = 0;
   if (SUCCEEDED(hr) && SUCCEEDED(hr = IDirect3DSurface9_LockRect(front, &l, NULL, D3DLOCK_READONLY))) {
      for (int y = 1; y < h; y += 7)
         for (int x = 1; x < w; x += 5) {
            const DWORD c = *(DWORD *)((BYTE *)l.pBits + y * l.Pitch + x * 4);
            const DWORD e = (DWORD)(x * 255 / (w - 1)) << 16 | (DWORD)(y * 255 / (h - 1)) << 8;
            if (apart(c, e) > 10 && !bad++) got = c, want = e;
         }
      IDirect3DSurface9_UnlockRect(front);
   }
   look();
   sprintf(more, "%08lx, format %d, %.0f frames/s, %d pixels differ (%06lx for %06lx)", hr, mode.Format,
           frames * (double)f.QuadPart / (b.QuadPart - a.QuadPart), bad, got & 0xffffff, want);
   report(name, SUCCEEDED(hr) && !bad && (mode.Format == D3DFMT_R5G6B5 || always_composed()), more);
   if (front) IDirect3DSurface9_Release(front);
   IDirect3DDevice9_Release(d);
   DestroyWindow(win);
   pump();
}

// Old games write 16-bit pixels themselves and flip.
static void directdraw(void)
{
   HWND win = open_window("STATIC", 640, 480);
   IDirectDraw7 *dd = NULL;
   IDirectDrawSurface7 *front = NULL, *back = NULL;
   char more[120];
   int bad = 0;
   HRESULT hr = DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL);
   if (SUCCEEDED(hr)) hr = IDirectDraw7_SetCooperativeLevel(dd, win, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
   if (SUCCEEDED(hr)) hr = IDirectDraw7_SetDisplayMode(dd, 640, 480, 16, 0, 0);
   DDSURFACEDESC2 s = { .dwSize = sizeof(s), .dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT, .dwBackBufferCount = 1 };
   s.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
   if (SUCCEEDED(hr)) hr = IDirectDraw7_CreateSurface(dd, &s, &front, NULL);
   DDSCAPS2 caps = { DDSCAPS_BACKBUFFER };
   if (SUCCEEDED(hr)) hr = IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back);
   DWORD mask = 0;
   for (int i = 0; i < 6 && SUCCEEDED(hr); i++) {
      DDSURFACEDESC2 l = { .dwSize = sizeof(l) };
      hr = IDirectDrawSurface7_Lock(back, NULL, &l, DDLOCK_WAIT, NULL);
      if (FAILED(hr)) break;
      mask = l.ddpfPixelFormat.dwRBitMask;
      for (int y = 0; y < 480; y++)
         for (int x = 0; x < 640; x++) ((WORD *)((BYTE *)l.lpSurface + y * l.lPitch))[x] = (WORD)(x * 97 + y * 31 + i);
      IDirectDrawSurface7_Unlock(back, NULL);
      hr = IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT);
   }
   Sleep(60);
   if (SUCCEEDED(hr)) {
      DDSURFACEDESC2 l = { .dwSize = sizeof(l) };
      hr = IDirectDrawSurface7_Lock(front, NULL, &l, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
      if (SUCCEEDED(hr)) {
         for (int y = 0; y < 480; y++)
            for (int x = 0; x < 640; x++)
               bad += ((WORD *)((BYTE *)l.lpSurface + y * l.lPitch))[x] != (WORD)(x * 97 + y * 31 + 5);
         IDirectDrawSurface7_Unlock(front, NULL);
      }
   }
   look();
   sprintf(more, "%08lx, red %04lx, %d pixels differ", hr, mask, bad);
   report("DirectDraw full screen 640x480x16", SUCCEEDED(hr) && !bad && mask == 0xf800, more);
   if (back) IDirectDrawSurface7_Release(back);
   if (front) IDirectDrawSurface7_Release(front);
   if (dd) { IDirectDraw7_RestoreDisplayMode(dd); IDirectDraw7_Release(dd); }
   DestroyWindow(win);
   pump();
}

int main(int argc, char **argv)
{
   char more[80];
   DEVMODEA m = { .dmSize = sizeof(m) };
   int count[2] = {0};
   setvbuf(stdout, NULL, _IONBF, 0);
   hold = argc > 1 && !strcmp(argv[1], "show");
   for (DWORD i = 0; EnumDisplaySettingsA(NULL, i, &m); i++)
      if (m.dmBitsPerPel == 32) count[0]++;
      else if (m.dmBitsPerPel == 16) count[1]++;
   sprintf(more, "%d with 32 bits, %d with 16", count[0], count[1]);
   if (sizeof(void *) == 8 && !count[1] && always_composed()) {
      printf("SKIP 16-bit modes: this Windows only offers them to 32-bit programs, 0 failures\n");
      return 0;
   }
   report("mode list", count[0] && count[0] == count[1], more);
   const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN), bits = depth();

   HWND win = open_window("STATIC", 64, 64); // Hears of the change
   const LONG set = set_mode(1024, 768, 16);
   sprintf(more, "result %ld, %d bits", set, depth());
   report("16-bit desktop", set == DISP_CHANGE_SUCCESSFUL && depth() == 16, more);
   if (!always_composed()) report("Aero is off", aero_off(), "");
   DestroyWindow(win);
   pump();
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (depth() == 16) {
      gdi();
      windowed9(d3d, D3DFMT_R5G6B5, "16-bit back buffer");
      windowed9(d3d, D3DFMT_X8R8G8B8, "32-bit back buffer");
      opengl();
   }
   ChangeDisplaySettingsA(NULL, 0);
   Sleep(500);

   static const int sizes[][2] = { {640, 480}, {800, 600}, {1024, 768}, {1280, 720} };
   for (int i = 0; i < 4; i++) full9(d3d, sizes[i][0], sizes[i][1], 1 + i % 2, i < 2 ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE);
   IDirect3D9_Release(d3d);
   directdraw();
   Sleep(500);
   sprintf(more, "%dx%d, %d bits", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), depth());
   report("old mode is back", GetSystemMetrics(SM_CXSCREEN) == w && GetSystemMetrics(SM_CYSCREEN) == h && depth() == bits, more);
   printf("%s 16-bit modes: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
   return failures != 0;
}
