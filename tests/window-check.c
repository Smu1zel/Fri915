/* MS-PL. What GDI, Direct3D 9, and OpenGL leave in a window, compared pixel by pixel with what should be there.
 *
 * On Gen 4 and 5 the surface behind a window, and the picture that a program shows in it, can have tiles. Each part of
 * the system then has to agree about where a pixel is: the blitter, the 3D engine, the processor, and the compositor.
 * A mistake shows as blocks in the wrong place, and only where a size, an offset, or a pitch is no multiple of a tile
 * of 128 x 8 pixels. So the sizes and the places here are odd on purpose, and no two neighboring cells of a picture
 * have the same color.
 *
 * GDI draws everything twice, into the window and into a bitmap in memory, which Windows draws without the driver.
 * Direct3D and OpenGL draw a grid whose colors are known. The result is read from the window and from the screen. With
 * Aero the second one is what the compositor made of the first one.
 *
 * window-check [off] [gdi] [d3d] [gl] [speed]    all parts without an argument, in less than a minute
 *    off      turns Aero off until the program ends
 *    speed    how many pictures per second Direct3D and OpenGL show in a window, in three sizes
 * It prints what fails, one line about each part, and a summary. It covers the screen while it runs.
 * gcc -O2 -Wall -static window-check.c -o window-check.exe -ld3d9 -lopengl32 -ldwmapi -lmsimg32 -lgdi32 -luser32 */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <dwmapi.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* No multiple or divisor of a tile, so that the edges of the cells are everywhere in the tiles */
enum { CELL_W = 23, CELL_H = 13 };
/* A window that reaches beyond the edge of the screen. Its surface is wider than what the 3D engine of Gen 3 takes. */
enum { WIDE = 2304, WIDE_ROWS = 300 };
#define MARK RGB(250, 20, 240) /* Of a window on top of the one that is checked */

static int checks, failures, part_checks, part_failures;
static BOOL aero;
static int screen_w, screen_h, slack; /* Slack: what a screen with 16 bits rounds off */
static HWND window;
static HDC window_dc;
static int width, height; /* Of its client area */

/* ---- What should be there, and what is ---- */

static struct canvas { HDC dc; DWORD *bits; int stride, rows; } model, seen;

static struct canvas canvas(int w, int h)
{
   BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
   struct canvas c = {CreateCompatibleDC(NULL), NULL, w, h};
   SelectObject(c.dc, CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&c.bits, NULL, 0));
   return c;
}

static void expect(int ok, const char *what, const char *more)
{
   checks++;
   if (ok) return;
   if (failures++ < 60) printf("FAIL %dx%d, %s%s%s\n", width, height, what, more[0] ? ": " : "", more);
   fflush(stdout);
}

static int apart(DWORD a, DWORD b)
{
   int most = 0;
   for (int c = 0; c < 24; c += 8) {
      const int d = abs((int)(a >> c & 255) - (int)(b >> c & 255));
      if (d > most) most = d;
   }
   return most;
}

static DWORD expand(WORD c)
{
   const DWORD r = c >> 11, g = c >> 5 & 63, b = c & 31;
   return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* Compares an area of the model with pixels in memory. The pitch is negative if the last row comes first. */
static int wrong_pixels(const void *pixels, int pitch, int bits, RECT area, int tolerance, char more[160])
{
   int wrong = 0;
   more[0] = 0;
   for (int y = area.top; y < area.bottom; y++) {
      const BYTE *line = (const BYTE *)pixels + (ptrdiff_t)y * pitch;
      const DWORD *want = model.bits + y * model.stride;
      for (int x = area.left; x < area.right; x++) {
         const DWORD got = bits == 16 ? expand(((const WORD *)line)[x]) : ((const DWORD *)line)[x];
         if (!((got ^ want[x]) & 0xffffff) || apart(got, want[x]) <= tolerance) continue;
         if (!wrong++) sprintf(more, "%06lx instead of %06lx at %d,%d", got & 0xffffff, want[x] & 0xffffff, x, y);
      }
   }
   if (wrong) sprintf(more + strlen(more), ", %d of %ld pixels", wrong, (area.right - area.left) * (area.bottom - area.top));
   return wrong;
}

static void pump(void)
{
   MSG m;
   while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
}

/* Without Aero, GDI normally leaves out windows with transparency when it reads the screen, and returns what it has
 * stored of the area below them. Direct3D and OpenGL do not update that copy, so it has old pixels wherever such a
 * window lies below this one, for example the Start button or a notification. CAPTUREBLT reads the screen itself. */
static BOOL matches(HDC from, int left, int top, RECT area, int tolerance, char more[160])
{
   BitBlt(seen.dc, area.left, area.top, area.right - area.left, area.bottom - area.top, from, left + area.left, top + area.top,
          aero ? SRCCOPY : SRCCOPY | CAPTUREBLT);
   GdiFlush();
   return !wrong_pixels(seen.bits, seen.stride * 4, 32, area, tolerance, more);
}

/* The part of the client area that is on the screen */
static RECT visible(POINT *origin)
{
   RECT r = {0, 0, width, height};
   origin->x = origin->y = 0;
   ClientToScreen(window, origin);
   if (r.right > screen_w - origin->x) r.right = screen_w - origin->x;
   if (r.bottom > screen_h - origin->y) r.bottom = screen_h - origin->y;
   return r;
}

static void expect_window(const char *what, int tolerance)
{
   char more[160], text[200];
   POINT origin;
   const RECT all = visible(&origin); /* Windows clips at the edge of the screen. */
   snprintf(text, sizeof(text), "%s, in the window", what);
   expect(matches(window_dc, 0, 0, all, tolerance + slack, more), text, more);
}

/* A picture needs a moment to get through the compositor, so this has patience before it calls something wrong. */
static void expect_screen(const char *what, int tolerance)
{
   char more[160], text[200];
   POINT origin;
   const RECT area = visible(&origin);
   const DWORD start = GetTickCount();
   BOOL ok;
   do {
      pump();
      if (aero) DwmFlush();
      HDC dc = GetDC(NULL);
      ok = matches(dc, origin.x, origin.y, area, tolerance + slack, more);
      ReleaseDC(NULL, dc);
   } while (!ok && GetTickCount() - start < 800);
   snprintf(text, sizeof(text), "%s, on the screen", what);
   expect(ok, text, more);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
   if (m == WM_ERASEBKGND) return 1;
   if (m == WM_PAINT) { ValidateRect(w, NULL); return 0; } /* Nothing may paint over what a test has drawn. */
   return DefWindowProcA(w, m, a, b);
}

static HWND make_window(int x, int y, int w, int h)
{
   const HWND hwnd = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "window-check", "window-check", WS_POPUP,
                                     x, y, w, h, NULL, NULL, GetModuleHandleA(NULL), NULL);
   const BOOL off = TRUE;
   const DWORD square = 1;
   DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
   DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE of Windows 11 */, &square, sizeof(square));
   ShowWindow(hwnd, SW_SHOWNOACTIVATE);
   pump();
   return hwnd;
}

static void measure_window(void)
{
   RECT r;
   GetClientRect(window, &r);
   width = r.right;
   height = r.bottom;
}

/* The window that the next checks look at. One that is smaller than the screen gets an odd place. */
static void open_window(int w, int h)
{
   const int x = w + 37 <= screen_w ? 37 : 0, y = h + 23 <= screen_h ? 23 : 0;
   window = make_window(x, y, w, h);
   window_dc = GetDC(window);
   measure_window();
   expect(width == w && height == h, "size of the window", "");
}

static void close_window(void)
{
   ReleaseDC(window, window_dc);
   DestroyWindow(window);
   pump();
}

/* Colors that 16 bits hold exactly. The low bits repeat the high ones. */
static DWORD color(int n) { return expand((WORD)(((n * 7 + 3) & 31) << 11 | ((n * 11 + 9) & 63) << 5 | ((n * 5 + 1) & 31))); }
static DWORD cell(int frame, int x, int y) { return color(frame * 3 + x / CELL_W + y / CELL_H * 9); }

static void model_grid(int frame, int w, int h)
{
   GdiFlush();
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) model.bits[y * model.stride + x] = cell(frame, x, y);
}

static void part_done(const char *name)
{
   printf("%-34s%5d checks, %d failures\n", name, checks - part_checks, failures - part_failures);
   fflush(stdout);
   part_checks = checks;
   part_failures = failures;
}

/* ---- GDI ---- */

static HDC pictures[2]; /* The same one of 256 x 256 in the memory of the driver, and in that of the program */
#define BOTH(call) do { HDC dc = window_dc; int s = 0; { call; } dc = model.dc; s = 1; { call; } (void)dc; (void)s; } while (0)

/* A picture with other colors in every pixel. Also after a failure, so that the next check starts with equal ones. */
static void restart(void)
{
   GdiFlush();
   for (int y = 0; y < height; y++)
      for (int x = 0; x < width; x++)
         model.bits[y * model.stride + x] = (DWORD)((x * 5 + y) & 255) << 16 | ((y * 3 + x / 7) & 255) << 8 | (((x ^ y) * 7) & 255);
   BitBlt(window_dc, 0, 0, width, height, model.dc, 0, 0, SRCCOPY);
}

static void look_gdi(const char *what, int tolerance)
{
   const int before = failures;
   expect_window(what, tolerance);
   if (failures != before || tolerance) BitBlt(window_dc, 0, 0, width, height, model.dc, 0, 0, SRCCOPY);
}

static void gdi_fills(void)
{
   static const struct { DWORD rop; const char *name; } rops[] = {{PATCOPY, "fills"}, {PATINVERT, "fills with XOR"}, {DSTINVERT, "inverted areas"}};
   const HBRUSH brush = CreateSolidBrush(RGB(0x31, 0xc6, 0x7b));
   restart();
   BOTH(SelectObject(dc, brush));
   for (unsigned i = 0; i < ARRAYSIZE(rops); i++) {
      for (int n = 0; n < 24; n++) { /* From single pixels to areas of many tiles */
         const int x = n * 37 % width, y = n * 29 % height, w = 1 + n * n * 5 % 300, h = 1 + n * 7 % 90;
         BOTH(PatBlt(dc, x, y, w, h, rops[i].rop));
      }
      look_gdi(rops[i].name, 0);
   }
   expect_screen("fills", 0);
   BOTH(PatBlt(dc, 0, 0, width, height, PATCOPY));
   look_gdi("fill of the whole window", 0);
   BOTH(SelectObject(dc, GetStockObject(NULL_BRUSH)));
   DeleteObject(brush);
}

/* Source and destination overlap. The order of the rows, and of the pixels in a row, must not destroy what is still to
 * be copied, and that is more difficult with tiles, where a copy cannot simply go backwards. */
static void gdi_scrolls(void)
{
   static const int ways[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
   static const int steps[][2] = {{1, 1}, {13, 9}, {128, 8}, {141, 75}}; /* One is exactly a tile. */
   char text[80];
   for (unsigned s = 0; s < ARRAYSIZE(steps); s++) {
      if (steps[s][0] * 2 >= width || steps[s][1] * 2 >= height) continue;
      restart();
      for (int i = 0; i < 8; i++) {
         const int dx = ways[i][0] * steps[s][0], dy = ways[i][1] * steps[s][1];
         const int w = width - abs(dx) - 1, h = height - abs(dy), x = dx < 0 ? -dx : 0, y = dy < 0 ? -dy : 0;
         BOTH(BitBlt(dc, x + dx, y + dy, w, h, dc, x, y, SRCCOPY));
         sprintf(text, "scroll by %d,%d", dx, dy);
         look_gdi(text, 0);
      }
      expect_screen("scrolls", 0);
   }
   /* As a program does it: many short scrolls, each followed by the lines that are new */
   if (height < 40) return;
   restart();
   for (int n = 0; n < 40; n++) {
      BOTH(BitBlt(dc, 0, 0, width, height - 3, dc, 0, 3, SRCCOPY));
      BOTH(BitBlt(dc, 0, height - 3, width, 3, pictures[s], n, n * 3, SRCCOPY));
   }
   look_gdi("40 scrolls with new lines", 0);
   RECT part = {5, 7, width - 11, height - 5};
   BOTH(IntersectClipRect(dc, 9, 11, width - 20, height - 13); BitBlt(dc, 5, 19, part.right - 5, part.bottom - 19, dc, 5, 7, SRCCOPY); SelectClipRgn(dc, NULL));
   look_gdi("scroll with a clip region", 0);
   expect_screen("scrolls of a program", 0);
}

static void gdi_rest(void)
{
   static const wchar_t line[] = L"The quick brown fox jumps over the lazy dog 0123456789";
   static const struct { int quality, tolerance; const char *name; } kinds[] = {
      {NONANTIALIASED_QUALITY, 0, "plain text"}, {ANTIALIASED_QUALITY, 3, "smooth text"}, {CLEARTYPE_QUALITY, 3, "ClearType text"}};
   static const int places[][4] = {{7, 5, 256, 256}, {31, 3, 301, 77}, {1, 17, 64, 85}, {129, 9, 512, 384}};
   restart();
   BOTH(BitBlt(dc, 3, 1, 200, 180, pictures[s], 5, 9, SRCCOPY); BitBlt(dc, 130, 9, 126, 100, pictures[s], 130, 9, SRCINVERT));
   look_gdi("pictures", 0);

   /* The window is the source here. */
   const HDC copy = CreateCompatibleDC(window_dc);
   const HBITMAP bitmap = CreateCompatibleBitmap(window_dc, width, height);
   const HGDIOBJ old = SelectObject(copy, bitmap);
   restart();
   BitBlt(copy, 0, 0, width, height, window_dc, 0, 0, SRCCOPY);
   PatBlt(window_dc, 0, 0, width, height, BLACKNESS);
   BitBlt(window_dc, 0, 0, width, height, copy, 0, 0, SRCCOPY);
   look_gdi("through another bitmap and back", 0);
   SelectObject(copy, old);
   DeleteObject(bitmap);
   DeleteDC(copy);

   /* The processor draws these, into the same surface. */
   restart();
   BOTH(SelectObject(dc, GetStockObject(GRAY_BRUSH)); Ellipse(dc, 3, 5, width - 7, height - 2); MoveToEx(dc, 0, height - 1, NULL); LineTo(dc, width, 0);
        for (int i = 0; i < 20; i++) SetPixel(dc, (i * 131 + 2) % width, (i * 17 + 3) % height, RGB(i * 9, 255 - i, 77)));
   look_gdi("ellipse, line, and pixels", 0);
   BOTH(SelectObject(dc, GetStockObject(NULL_BRUSH)));

   restart();
   for (unsigned i = 0; i < ARRAYSIZE(kinds); i++) {
      const HFONT font = CreateFontW(-15, 0, 0, 0, i == 1 ? 700 : 400, i == 2, 0, 0, DEFAULT_CHARSET, 0, 0, kinds[i].quality, 0, L"Segoe UI");
      BOTH(HGDIOBJ before = SelectObject(dc, font); SetTextColor(dc, RGB(200, 30 + i * 80, 90)); SetBkMode(dc, TRANSPARENT);
           for (int y = 0; y < 14; y++) TextOutW(dc, 10 + y * 3, 3 + y * 19 + (int)i * 5, line, ARRAYSIZE(line) - 1);
           SelectObject(dc, before));
      look_gdi(kinds[i].name, kinds[i].tolerance);
      DeleteObject(font);
   }
   expect_screen("text", 3);

   BOTH(SetStretchBltMode(dc, COLORONCOLOR));
   restart();
   for (unsigned i = 0; i < ARRAYSIZE(places); i++) {
      const int *p = places[i];
      BOTH(StretchBlt(dc, p[0], p[1], p[2], p[3], pictures[s], 0, 0, 256, 256, SRCCOPY));
      look_gdi("stretched picture", 2); /* The pixel next to the right one is good enough. */
   }
   for (int alpha = 40; alpha < 256; alpha += 107) {
      const BLENDFUNCTION half = {AC_SRC_OVER, 0, (BYTE)alpha, 0};
      restart();
      BOTH(GdiAlphaBlend(dc, 11, 3, 256, 256, pictures[s], 0, 0, 256, 256, half));
      look_gdi("see-through picture", 2);
   }
   expect_screen("see-through picture", 2);
}

/* Windows copies what is left of the contents into a surface of another size. */
static void gdi_resizing(void)
{
   static const int sizes[][2] = {{201, 155}, {333, 156}, {512, 384}, {515, 200}, {129, 9}, {900, 601}, {640, 480}, {127, 333}};
   char text[80];
   open_window(200, 150);
   restart();
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      const int w = width, h = height;
      SetWindowPos(window, NULL, 0, 0, sizes[i][0], sizes[i][1], SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      pump();
      measure_window();
      const int new_w = width, new_h = height;
      sprintf(text, "what is left after the size was %dx%d", w, h);
      width = min(w, new_w);
      height = min(h, new_h);
      expect_window(text, 0);
      width = new_w;
      height = new_h;
      restart();
      look_gdi("new size", 0);
      expect_screen("new size", 0);
   }
   close_window();
}

static void test_gdi(void)
{
   const int sizes[][2] = {{64, 64}, {127, 9}, {128, 8}, {129, 17}, {333, 211}, {641, 361}, {1023, 701}, {screen_w, screen_h}, {WIDE, WIDE_ROWS}};
   DWORD *bits = NULL;
   BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), 256, -256, 1, 32, BI_RGB}};
   HDC screen = GetDC(NULL);
   for (int i = 0; i < 2; i++) pictures[i] = CreateCompatibleDC(screen);
   SelectObject(pictures[0], CreateCompatibleBitmap(screen, 256, 256));
   SelectObject(pictures[1], CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0));
   ReleaseDC(NULL, screen);
   /* Without jumps in the colors, since drivers round differently when they stretch it. Windows leaves out pixels that are zero. */
   for (int i = 0; i < 256 * 256; i++) bits[i] = 0xff000000 | i % 256 << 16 | i / 256 << 8 | (255 - (i % 256 + i / 256) / 2);
   BitBlt(pictures[0], 0, 0, 256, 256, pictures[1], 0, 0, SRCCOPY);
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      open_window(sizes[i][0], sizes[i][1]);
      restart();
      look_gdi("picture of the program", 0);
      expect_screen("picture of the program", 0);
      gdi_fills();
      if (width <= screen_w) gdi_scrolls(); /* Windows does not move what is outside of the screen. */
      gdi_rest();
      close_window();
   }
   part_done("GDI");
   gdi_resizing();
   part_done("GDI, other sizes of the window");
}

/* ---- Direct3D 9 ---- */

static IDirect3D9 *d3d;
static IDirect3DDevice9 *dev;
static D3DPRESENT_PARAMETERS setup;

/* Counts only what fails, since there are thousands of calls. */
static void ok(HRESULT hr, const char *what)
{
   char more[20];
   if (SUCCEEDED(hr)) return;
   sprintf(more, "%08lx", hr);
   expect(FALSE, what, more);
}
#define OK(call) ok(call, #call)

static void prepare_device(void)
{
   IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_DITHERENABLE, FALSE);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); /* The color of the vertices */
}

static BOOL open_device(int w, int h, D3DFORMAT format, D3DSWAPEFFECT effect, DWORD flags)
{
   memset(&setup, 0, sizeof(setup));
   setup.Windowed = TRUE;
   setup.hDeviceWindow = window;
   setup.SwapEffect = effect;
   setup.BackBufferCount = effect == D3DSWAPEFFECT_FLIP ? 2 : 1;
   setup.BackBufferFormat = format;
   setup.BackBufferWidth = w;
   setup.BackBufferHeight = h;
   setup.Flags = flags;
   setup.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
   const HRESULT hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &setup, &dev);
   ok(hr, "CreateDevice");
   if (FAILED(hr)) return FALSE;
   prepare_device();
   return TRUE;
}

/* The same as model_grid. The color under it shows if some of it is missing. */
static void draw_d3d(int frame)
{
   static struct { float x, y, z, rhw; DWORD color; } v[1000 * 6];
   const int w = setup.BackBufferWidth, h = setup.BackBufferHeight;
   int n = 0;
   OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xffff00ff, 1, 0));
   OK(IDirect3DDevice9_BeginScene(dev));
   for (int y = 0; y < h; y += CELL_H)
      for (int x = 0; x < w; x += CELL_W) {
         static const int corner[6] = {0, 1, 2, 2, 1, 3};
         for (int i = 0; i < 6; i++, n++) {
            v[n].x = x + (corner[i] & 1 ? CELL_W : 0) - .5f;
            v[n].y = y + (corner[i] & 2 ? CELL_H : 0) - .5f;
            v[n].z = 0;
            v[n].rhw = 1;
            v[n].color = 0xff000000 | cell(frame, x, y);
         }
         if (n < (int)ARRAYSIZE(v) && (x + CELL_W < w || y + CELL_H < h)) continue;
         OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, n / 3, v, sizeof(v[0])));
         n = 0;
      }
   OK(IDirect3DDevice9_EndScene(dev));
}

/* Reads the back buffer with the GPU, or with a lock if the program may have one. */
static void expect_back(const char *what, BOOL lock)
{
   IDirect3DSurface9 *back = NULL, *copy = NULL;
   D3DLOCKED_RECT l;
   char more[160];
   const RECT all = {0, 0, setup.BackBufferWidth, setup.BackBufferHeight};
   OK(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back));
   if (!back) return;
   if (!lock) {
      OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, all.right, all.bottom, setup.BackBufferFormat, D3DPOOL_SYSTEMMEM, &copy, NULL));
      if (copy) OK(IDirect3DDevice9_GetRenderTargetData(dev, back, copy));
   }
   IDirect3DSurface9 *const s = lock ? back : copy;
   const HRESULT hr = s ? IDirect3DSurface9_LockRect(s, &l, NULL, D3DLOCK_READONLY) : E_FAIL;
   ok(hr, "LockRect");
   if (SUCCEEDED(hr)) {
      const int wrong = wrong_pixels(l.pBits, l.Pitch, setup.BackBufferFormat == D3DFMT_R5G6B5 ? 16 : 32, all, 0, more);
      expect(!wrong, what, more);
      IDirect3DSurface9_UnlockRect(s);
   }
   if (copy) IDirect3DSurface9_Release(copy);
   IDirect3DSurface9_Release(back);
}

/* The colors of 16 bits become those of 32 on the way, and not every unit rounds them in the same way. */
static int rounding(void) { return setup.BackBufferFormat == D3DFMT_R5G6B5 ? 2 : 0; }

static void present(const RECT *from, const RECT *to) { OK(IDirect3DDevice9_Present(dev, from, to, NULL, NULL)); }

/* Another window hides an ellipse of this one, so Windows splits the picture into many rectangles without Aero. */
static HWND cover_part(void)
{
   POINT origin;
   visible(&origin);
   const int w = width / 2, h = height / 2;
   const HWND top = make_window(origin.x + width / 4 + 3, origin.y + height / 4 + 1, w, h);
   const HDC dc = GetDC(top);
   RECT all = {0, 0, w, h};
   const HBRUSH brush = CreateSolidBrush(MARK);
   SetWindowRgn(top, CreateEllipticRgn(0, 0, w, h), TRUE);
   pump();
   FillRect(dc, &all, brush);
   DeleteObject(brush);
   ReleaseDC(top, dc);
   GdiFlush();
   return top;
}

static void model_cover(void)
{
   const int w = width / 2, h = height / 2;
   const HRGN region = CreateEllipticRgn(0, 0, w, h);
   GdiFlush();
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
         if (PtInRegion(region, x, y))
            model.bits[(y + height / 4 + 1) * model.stride + x + width / 4 + 3] = GetRValue(MARK) << 16 | GetGValue(MARK) << 8 | GetBValue(MARK);
   DeleteObject(region);
}

static void d3d_windows(D3DFORMAT format, D3DSWAPEFFECT effect, const char *name)
{
   const int sizes[][2] = {{64, 64}, {333, 211}, {641, 481}, {min(1280, screen_w), min(1024, screen_h)}};
   char text[120];
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      open_window(sizes[i][0], sizes[i][1]);
      if (open_device(width, height, format, effect, 0)) {
         for (int frame = 0; frame < 3; frame++) {
            draw_d3d(frame);
            model_grid(frame, width, height);
            sprintf(text, "%s, back buffer", name);
            expect_back(text, FALSE);
            present(NULL, NULL);
            sprintf(text, "%s, picture %d", name, frame);
            expect_screen(text, rounding());
         }
         expect_window(text, rounding());
         const HWND top = cover_part();
         draw_d3d(5);
         model_grid(5, width, height);
         model_cover();
         present(NULL, NULL);
         sprintf(text, "%s, partly hidden", name);
         expect_screen(text, rounding());
         DestroyWindow(top);
         pump();
         if (!aero) { /* Windows has nothing of the hidden part. */
            draw_d3d(5);
            present(NULL, NULL);
         }
         model_grid(5, width, height);
         sprintf(text, "%s, not hidden any more", name);
         expect_screen(text, rounding());
         IDirect3DDevice9_Release(dev);
      }
      close_window();
   }
}

/* Presents only a part, to another place. Only D3DSWAPEFFECT_COPY allows that, and it keeps the back buffer. */
static void d3d_parts(D3DFORMAT format)
{
   open_window(641, 481);
   if (open_device(width, height, format, D3DSWAPEFFECT_COPY, 0)) {
      static const struct { int from_x, from_y, to_x, to_y, w, h; } parts[] = {
         {0, 0, 0, 0, 128, 8}, {41, 31, 17, 11, 301, 155}, {1, 1, 300, 200, 200, 97}, {130, 9, 131, 7, 255, 300}};
      draw_d3d(1);
      model_grid(1, width, height);
      present(NULL, NULL);
      for (unsigned i = 0; i < ARRAYSIZE(parts); i++) {
         const int frame = 2 + i, dx = parts[i].from_x - parts[i].to_x, dy = parts[i].from_y - parts[i].to_y;
         const RECT from = {parts[i].from_x, parts[i].from_y, parts[i].from_x + parts[i].w, parts[i].from_y + parts[i].h};
         RECT to = from;
         OffsetRect(&to, -dx, -dy);
         draw_d3d(frame);
         present(&from, &to);
         GdiFlush();
         for (int y = to.top; y < to.bottom; y++)
            for (int x = to.left; x < to.right; x++) model.bits[y * model.stride + x] = cell(frame, x + dx, y + dy);
         expect_screen("part of the back buffer", rounding());
      }
      model_grid(2 + ARRAYSIZE(parts) - 1, width, height);
      expect_back("back buffer after it was presented", FALSE);

      /* GDI draws into the same window afterwards, as programs with a menu or a status line do. */
      present(NULL, NULL);
      GdiFlush();
      expect_screen("whole back buffer", rounding());
      BitBlt(window_dc, 33, 21, 200, 100, model.dc, 3, 2, SRCCOPY);
      BitBlt(model.dc, 33, 21, 200, 100, model.dc, 3, 2, SRCCOPY);
      expect_screen("GDI on top of Direct3D", rounding());

      /* Other sizes of the same device */
      static const int sizes[][2] = {{320, 240}, {515, 389}, {129, 65}, {800, 600}};
      for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
         SetWindowPos(window, NULL, 0, 0, sizes[i][0], sizes[i][1], SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
         pump();
         measure_window();
         setup.BackBufferWidth = width;
         setup.BackBufferHeight = height;
         OK(IDirect3DDevice9_Reset(dev, &setup));
         prepare_device();
         draw_d3d(20 + i);
         model_grid(20 + i, width, height);
         present(NULL, NULL);
         expect_screen("after a reset", rounding());
      }
      IDirect3DDevice9_Release(dev);
   }
   close_window();
}

/* The size of the back buffer is not that of the window. Filters mix the colors at the edges of the cells, so only
 * the middle of each one has to be right. */
static void d3d_stretched(D3DFORMAT format, D3DSWAPEFFECT effect)
{
   static const int sizes[][2] = {{320, 240}, {333, 211}, {900, 700}, {640, 240}};
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      const int w = sizes[i][0], h = sizes[i][1];
      open_window(640, 480);
      if (open_device(w, h, format, effect, 0)) {
         for (int frame = 7; frame < 9; frame++) {
            draw_d3d(frame);
            present(NULL, NULL);
         }
         int wrong = 0, points = 0;
         char more[160] = "";
         const DWORD start = GetTickCount();
         do { /* As in expect_screen */
            pump();
            if (aero) DwmFlush();
            POINT origin;
            const RECT area = visible(&origin);
            HDC dc = GetDC(NULL);
            BitBlt(seen.dc, 0, 0, area.right, area.bottom, dc, origin.x, origin.y, SRCCOPY);
            ReleaseDC(NULL, dc);
            GdiFlush();
            wrong = points = 0;
            for (int y = CELL_H / 2; y < h; y += CELL_H)
               for (int x = CELL_W / 2; x < w; x += CELL_W) {
                  const int sx = (x * 2 + 1) * width / (w * 2), sy = (y * 2 + 1) * height / (h * 2);
                  /* The last cell of a row can be narrower than the filter. */
                  if (sx >= area.right || sy >= area.bottom || x + CELL_W / 2 >= w || y + CELL_H / 2 >= h) continue;
                  const DWORD got = seen.bits[sy * seen.stride + sx], want = cell(8, x, y);
                  points++;
                  if (apart(got, want) > 2 + slack && !wrong++) sprintf(more, "%06lx instead of %06lx at %d,%d", got & 0xffffff, want, sx, sy);
               }
         } while (wrong && GetTickCount() - start < 800);
         if (wrong) sprintf(more + strlen(more), ", %d of %d cells", wrong, points);
         char text[80];
         sprintf(text, "stretched from %dx%d", w, h);
         expect(!wrong && points, text, more);
         IDirect3DDevice9_Release(dev);
      }
      close_window();
   }
}

/* The program reads and writes the back buffer itself, between pictures of the 3D engine. */
static void d3d_locks(D3DFORMAT format, D3DSWAPEFFECT effect)
{
   static const int sizes[][2] = {{333, 211}, {641, 481}};
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      open_window(sizes[i][0], sizes[i][1]);
      if (open_device(width, height, format, effect, D3DPRESENTFLAG_LOCKABLE_BACKBUFFER)) {
         for (int frame = 30; frame < 33; frame++) {
            IDirect3DSurface9 *back = NULL;
            HDC dc = NULL;
            draw_d3d(frame);
            model_grid(frame, width, height);
            expect_back("lock of the back buffer", TRUE);
            OK(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back));
            if (!back) break;
            OK(IDirect3DSurface9_GetDC(back, &dc));
            if (dc) {
               const DWORD c = color(frame + 11);
               const RECT area = {19, 9, 211, 47};
               const HBRUSH brush = CreateSolidBrush(RGB(c >> 16 & 255, c >> 8 & 255, c & 255));
               FillRect(dc, &area, brush);
               BitBlt(dc, 40, 60, 150, 31, model.dc, 3, 2, SRCCOPY);
               OK(IDirect3DSurface9_ReleaseDC(back, dc));
               BitBlt(model.dc, 40, 60, 150, 31, model.dc, 3, 2, SRCCOPY); /* While the source is still untouched */
               FillRect(model.dc, &area, brush);
               GdiFlush();
               DeleteObject(brush);
            }
            expect_back("GetDC of the back buffer", FALSE);
            const RECT area = {7, 101, 150, 180};
            D3DLOCKED_RECT l;
            const HRESULT hr = IDirect3DSurface9_LockRect(back, &l, &area, 0);
            ok(hr, "LockRect of a part");
            if (SUCCEEDED(hr)) {
               for (int y = area.top; y < area.bottom; y++)
                  for (int x = area.left; x < area.right; x++) {
                     const DWORD c = color(x + y * 3);
                     BYTE *line = (BYTE *)l.pBits + (y - area.top) * l.Pitch;
                     if (format == D3DFMT_R5G6B5) ((WORD *)line)[x - area.left] = (WORD)((c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 31));
                     else ((DWORD *)line)[x - area.left] = c;
                     model.bits[y * model.stride + x] = c;
                  }
               IDirect3DSurface9_UnlockRect(back);
            }
            IDirect3DSurface9_Release(back);
            expect_back("what the program wrote", FALSE);
            present(NULL, NULL);
            expect_screen("back buffer with changes of the program", rounding());
         }
         IDirect3DDevice9_Release(dev);
      }
      close_window();
   }
}

static BOOL takes(D3DFORMAT format)
{
   D3DDISPLAYMODE mode;
   IDirect3D9_GetAdapterDisplayMode(d3d, D3DADAPTER_DEFAULT, &mode);
   return SUCCEEDED(IDirect3D9_CheckDeviceType(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format, format, TRUE));
}

static void test_d3d(void)
{
   if (!d3d) { expect(0, "Direct3DCreate9", ""); return; }
   d3d_windows(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_DISCARD, "DISCARD");
   d3d_windows(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_COPY, "COPY");
   d3d_windows(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_FLIP, "FLIP");
   d3d_parts(D3DFMT_X8R8G8B8);
   d3d_stretched(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_DISCARD);
   d3d_stretched(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_COPY);
   d3d_locks(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_COPY);
   d3d_locks(D3DFMT_X8R8G8B8, D3DSWAPEFFECT_DISCARD);
   part_done("Direct3D 9, 32 bits");
   if (!takes(D3DFMT_R5G6B5)) { printf("no back buffers with 16 bits on this screen\n"); return; }
   d3d_windows(D3DFMT_R5G6B5, D3DSWAPEFFECT_DISCARD, "DISCARD, 16 bits");
   d3d_parts(D3DFMT_R5G6B5);
   d3d_stretched(D3DFMT_R5G6B5, D3DSWAPEFFECT_DISCARD);
   d3d_locks(D3DFMT_R5G6B5, D3DSWAPEFFECT_COPY);
   part_done("Direct3D 9, 16 bits");
}

/* ---- OpenGL ---- */

static HGLRC context;

static BOOL open_gl(void)
{
   PIXELFORMATDESCRIPTOR f = {sizeof(f), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
   SetPixelFormat(window_dc, ChoosePixelFormat(window_dc, &f), &f);
   context = wglCreateContext(window_dc);
   const BOOL ready = context && wglMakeCurrent(window_dc, context);
   expect(ready, "OpenGL context", "");
   if (!ready) return FALSE;
   BOOL (WINAPI *interval)(int) = (BOOL (WINAPI *)(int))(void *)wglGetProcAddress("wglSwapIntervalEXT");
   if (interval) interval(0);
   glDisable(GL_DITHER);
   return TRUE;
}

static void close_gl(void)
{
   wglMakeCurrent(NULL, NULL);
   wglDeleteContext(context);
}

static void draw_gl(int frame)
{
   glViewport(0, 0, width, height);
   glMatrixMode(GL_PROJECTION);
   glLoadIdentity();
   glOrtho(0, width, height, 0, -1, 1);
   glClearColor(1, 0, 1, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glBegin(GL_QUADS);
   for (int y = 0; y < height; y += CELL_H)
      for (int x = 0; x < width; x += CELL_W) {
         const DWORD c = cell(frame, x, y);
         glColor3ub(c >> 16 & 255, c >> 8 & 255, c & 255);
         glVertex2i(x, y);
         glVertex2i(x + CELL_W, y);
         glVertex2i(x + CELL_W, y + CELL_H);
         glVertex2i(x, y + CELL_H);
      }
   glEnd();
}

static void look_gl(const char *what, int frame)
{
   char more[160], text[120];
   const RECT all = {0, 0, width, height};
   DWORD *pixels = malloc(width * height * 4);
   draw_gl(frame);
   model_grid(frame, width, height);
   glPixelStorei(GL_PACK_ALIGNMENT, 4);
   glReadPixels(0, 0, width, height, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, pixels);
   sprintf(text, "%s, back buffer", what);
   expect(!wrong_pixels(pixels + (height - 1) * width, -width * 4, 32, all, 0, more), text, more);
   free(pixels);
   expect(SwapBuffers(window_dc), "SwapBuffers", "");
   expect_screen(what, 0);
}

static void test_gl(void)
{
   const int sizes[][2] = {{64, 64}, {129, 9}, {333, 211}, {641, 481}, {min(1280, screen_w), min(1024, screen_h)}};
   char text[80];
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      open_window(sizes[i][0], sizes[i][1]);
      if (open_gl()) {
         for (int frame = 0; frame < 3; frame++) {
            sprintf(text, "OpenGL picture %d", frame);
            look_gl(text, frame);
         }
         expect_window(text, 0);
         const HWND top = cover_part();
         draw_gl(5);
         model_grid(5, width, height);
         model_cover();
         SwapBuffers(window_dc);
         expect_screen("OpenGL, partly hidden", 0);
         DestroyWindow(top);
         pump();
         look_gl("OpenGL, not hidden any more", 6);
         /* Each picture comes at once after the one before, so a copy that is late or too early shows. */
         for (int frame = 7; frame < 27; frame++) {
            draw_gl(frame);
            SwapBuffers(window_dc);
         }
         model_grid(26, width, height);
         expect_screen("last one of many OpenGL pictures", 0);
         expect(glGetError() == GL_NO_ERROR, "glGetError", "");
         close_gl();
      }
      close_window();
   }
   open_window(300, 200);
   if (open_gl()) {
      static const int other[][2] = {{515, 389}, {129, 65}, {901, 601}, {320, 240}};
      look_gl("OpenGL before the size changes", 0);
      for (unsigned i = 0; i < ARRAYSIZE(other); i++) {
         SetWindowPos(window, NULL, 0, 0, other[i][0], other[i][1], SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
         pump();
         measure_window();
         draw_gl(40); /* Lets the driver notice the new size */
         SwapBuffers(window_dc);
         look_gl("OpenGL after the size changed", 41 + i);
      }
      close_gl();
   }
   close_window();
   part_done("OpenGL");
}

/* ---- Speed ---- */

static double now(void)
{
   LARGE_INTEGER f, t;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&t);
   return (double)t.QuadPart / f.QuadPart;
}

static void speed_picture_d3d(int n)
{
   const DWORD c = 0xff000000 | (n * 5 & 255) * 0x10101;
   const float w = 2.f * width, h = 2.f * height;
   const struct { float x, y, z, rhw; DWORD color; } v[3] = {{0, 0, 0, 1, c}, {w, 0, 0, 1, c}, {0, h, 0, 1, 0xff2060a0}};
   IDirect3DDevice9_BeginScene(dev);
   IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0]));
   IDirect3DDevice9_EndScene(dev);
   IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
}

static void speed_picture_gl(int n)
{
   glBegin(GL_TRIANGLES);
   glColor3ub(n * 5 & 255, n * 5 & 255, n * 5 & 255);
   glVertex2i(0, 0);
   glVertex2i(2 * width, 0);
   glColor3ub(0x20, 0x60, 0xa0);
   glVertex2i(0, 2 * height);
   glEnd();
   SwapBuffers(window_dc);
}

static double rate(void (*picture)(int))
{
   int n = 0;
   for (; n < 20; n++) picture(n); /* Without the work that only the first ones need */
   const double start = now();
   double t;
   do {
      for (int i = 0; i < 8; i++) picture(n++);
      pump();
      t = now() - start;
   } while (t < 1);
   return (n - 20) / t;
}

/* One triangle that covers the window, so nearly all of the time is for the way to the screen. */
static void test_speed(void)
{
   const int sizes[][2] = {{64, 64}, {640, 480}, {min(1280, screen_w), min(1024, screen_h)}};
   for (unsigned i = 0; i < ARRAYSIZE(sizes); i++) {
      double d3d_rate = 0, gl_rate = 0;
      open_window(sizes[i][0], sizes[i][1]);
      if (d3d && open_device(width, height, D3DFMT_X8R8G8B8, D3DSWAPEFFECT_DISCARD, 0)) {
         d3d_rate = rate(speed_picture_d3d);
         draw_d3d(50);
         model_grid(50, width, height);
         present(NULL, NULL);
         expect_screen("Direct3D after the measurement", 0);
         IDirect3DDevice9_Release(dev);
      }
      close_window();
      open_window(sizes[i][0], sizes[i][1]);
      if (open_gl()) {
         draw_gl(0);
         gl_rate = rate(speed_picture_gl);
         look_gl("OpenGL after the measurement", 51);
         close_gl();
      }
      close_window();
      printf("speed %4dx%-4d  Direct3D %8.1f  OpenGL %8.1f pictures/s\n", sizes[i][0], sizes[i][1], d3d_rate, gl_rate);
      fflush(stdout);
   }
}

static DWORD WINAPI watchdog(void *arg)
{
   (void)arg;
   Sleep(150000);
   printf("FAIL still running after 150 s\n");
   fflush(stdout);
   ExitProcess(3);
}

int main(int argc, char **argv)
{
   BOOL all = TRUE, off = FALSE;
   BOOL wanted[4] = {0};
   static const char *const names[] = {"gdi", "d3d", "gl", "speed"};
   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "off")) off = TRUE;
      for (int k = 0; k < 4; k++)
         if (!strcmp(argv[i], names[k])) wanted[k] = TRUE, all = FALSE;
   }
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
   SetProcessDPIAware();
   SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
   setvbuf(stdout, NULL, _IONBF, 0);
   CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
   if (off) {
      DwmEnableComposition(DWM_EC_DISABLECOMPOSITION);
      Sleep(1000);
   }
   DwmIsCompositionEnabled(&aero);
   screen_w = GetSystemMetrics(SM_CXSCREEN);
   screen_h = GetSystemMetrics(SM_CYSCREEN);
   const HDC dc = GetDC(NULL);
   slack = GetDeviceCaps(dc, BITSPIXEL) < 32 ? 8 : 0;
   ReleaseDC(NULL, dc);
   model = canvas(max(screen_w, WIDE), max(screen_h, 1024));
   seen = canvas(model.stride, model.rows);
   WNDCLASSA c = {0};
   c.style = CS_OWNDC;
   c.lpfnWndProc = proc;
   c.hInstance = GetModuleHandleA(NULL);
   c.lpszClassName = "window-check";
   RegisterClassA(&c);
   d3d = Direct3DCreate9(D3D_SDK_VERSION);
   D3DADAPTER_IDENTIFIER9 id = {{0}};
   if (d3d) IDirect3D9_GetAdapterIdentifier(d3d, D3DADAPTER_DEFAULT, 0, &id);
   printf("%s, %s %u.%u.%u.%u, %dx%d, Aero %s\n", id.Description, id.Driver, HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart),
          HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart), screen_w, screen_h, aero ? "on" : "off");
   if (all || wanted[0]) test_gdi();
   if (all || wanted[1]) test_d3d();
   if (all || wanted[2]) test_gl();
   if (all || wanted[3]) test_speed();
   if (d3d) IDirect3D9_Release(d3d);
   printf("window-check: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
