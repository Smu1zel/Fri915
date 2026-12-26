/* Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
 *
 * Does the picture survive sleep and a switched off monitor?
 *   sleep-check [seconds] [rounds] [minutes]   sleep, wake up by timer, compare. If the screen
 *                                    is locked then, wait that long for somebody to unlock it.
 *   sleep-check monitor [seconds]    only turn the monitor off and on again
 *
 * Build: gcc -Wall -O1 -static sleep-check.c -o sleep-check.exe -lgdi32 -luser32 -lpowrprof -ld3d9 -lopengl32 */
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <powrprof.h>
#include <d3d9.h>
#include <GL/gl.h>

#define SIDE 384

static unsigned checks, failures;
static HWND window;
static HBITMAP kept;       /* Drawn once, before the first sleep */
static HDC kept_dc;
static IDirect3DDevice9Ex *dev;
static IDirect3DSurface9 *kept_target; /* Filled once, like the bitmap */
static HWND gl_window;
static HDC gl_dc;
static GLuint gl_texture;

static void expect(int ok, const char *format, ...)
{
   checks++;
   if (ok) return;
   failures++;
   va_list args;
   va_start(args, format);
   printf("FAIL ");
   vprintf(format, args);
   printf("\n");
   va_end(args);
}

static COLORREF pattern(int x, int y)
{
   const int cx = x / 16, cy = y / 16;
   return RGB((cx * 37 + cy * 11) & 255, (cx * 5 + cy * 71) & 255, (cx * 97 + cy * 23) & 255);
}

static void pump(DWORD milliseconds)
{
   const DWORD start = GetTickCount();
   do {
      MSG m;
      while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
      Sleep(5);
   } while (GetTickCount() - start < milliseconds);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
   if (m == WM_PAINT) {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w, &ps);
      BitBlt(dc, 0, 0, SIDE, SIDE, kept_dc, 0, 0, SRCCOPY);
      EndPaint(w, &ps);
      return 0;
   }
   if (m == WM_POWERBROADCAST) {
      printf("  power event %u\n", (unsigned)wp);
      return TRUE;
   }
   return DefWindowProcA(w, m, wp, lp);
}

/* Compare the middle of every tile of a surface with the pattern. */
static void compare(const char *what, HDC from, int left, int top)
{
   int bad = 0, x0 = 0, y0 = 0;
   COLORREF seen = 0;
   BITMAPINFO bi = {{sizeof(bi.bmiHeader), SIDE, -SIDE, 1, 32, BI_RGB}};
   DWORD *bits;
   HDC dc = CreateCompatibleDC(NULL);
   HBITMAP copy = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
   HGDIOBJ old = SelectObject(dc, copy);
   expect(BitBlt(dc, 0, 0, SIDE, SIDE, from, left, top, SRCCOPY), "%s: copy failed %lu", what, GetLastError());
   GdiFlush();
   for (int y = 8; y < SIDE; y += 16) {
      for (int x = 8; x < SIDE; x += 16) {
         const DWORD v = bits[y * SIDE + x];
         const COLORREF c = RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
         if (c != pattern(x, y) && !bad++) { x0 = x; y0 = y; seen = c; }
      }
   }
   expect(!bad, "%s: %d tiles wrong, first %d,%d is %06lx instead of %06lx", what, bad, x0, y0,
          (unsigned long)seen, (unsigned long)pattern(x0, y0));
   SelectObject(dc, old);
   DeleteObject(copy);
   DeleteDC(dc);
}

static void device(void)
{
   IDirect3D9Ex *d3d;
   if (FAILED(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d))) { expect(0, "no Direct3D 9Ex"); return; }
   D3DPRESENT_PARAMETERS pp = {0};
   pp.BackBufferWidth = pp.BackBufferHeight = 64;
   pp.BackBufferFormat = D3DFMT_X8R8G8B8;
   pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
   pp.hDeviceWindow = window;
   pp.Windowed = TRUE;
   HRESULT hr = IDirect3D9Ex_CreateDeviceEx(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, NULL, &dev);
   if (FAILED(hr))
      hr = IDirect3D9Ex_CreateDeviceEx(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, NULL, &dev);
   expect(SUCCEEDED(hr), "device: %08lx", hr);
   IDirect3D9Ex_Release(d3d);
   if (dev && SUCCEEDED(IDirect3DDevice9Ex_CreateRenderTarget(dev, 64, 64, D3DFMT_A8R8G8B8, 0, 0, FALSE, &kept_target, NULL)))
      IDirect3DDevice9Ex_ColorFill(dev, kept_target, NULL, 0xff12ab34);
}

static void opengl(void)
{
   gl_window = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, "STATIC", "", WS_POPUP | WS_VISIBLE, 200, 120, 64, 64,
                               NULL, NULL, NULL, NULL);
   gl_dc = GetDC(gl_window);
   PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
   SetPixelFormat(gl_dc, ChoosePixelFormat(gl_dc, &pfd), &pfd);
   HGLRC rc = wglCreateContext(gl_dc);
   expect(rc && wglMakeCurrent(gl_dc, rc), "no OpenGL: %lu", GetLastError());
   if (!rc) { gl_dc = NULL; return; }
   printf("  OpenGL: %s\n", (const char *)glGetString(GL_RENDERER));
   static GLubyte image[64 * 64 * 4];
   for (int i = 0; i < 64 * 64; i++) {
      const COLORREF c = pattern(i % 64, i / 64);
      image[i * 4] = GetRValue(c), image[i * 4 + 1] = GetGValue(c), image[i * 4 + 2] = GetBValue(c), image[i * 4 + 3] = 255;
   }
   glGenTextures(1, &gl_texture);
   glBindTexture(GL_TEXTURE_2D, gl_texture);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, image);
   glEnable(GL_TEXTURE_2D);
}

/* The texture from before the sleep still has its contents. */
static void draw_gl(void)
{
   static GLubyte seen[64 * 64 * 4];
   int bad = 0;
   if (!gl_dc) return;
   glViewport(0, 0, 64, 64);
   glClear(GL_COLOR_BUFFER_BIT);
   glBegin(GL_QUADS);
   glTexCoord2f(0, 0), glVertex2f(-1, -1);
   glTexCoord2f(1, 0), glVertex2f(1, -1);
   glTexCoord2f(1, 1), glVertex2f(1, 1);
   glTexCoord2f(0, 1), glVertex2f(-1, 1);
   glEnd();
   glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, seen);
   for (int i = 0; i < 64 * 64; i++)
      bad += RGB(seen[i * 4], seen[i * 4 + 1], seen[i * 4 + 2]) != pattern(i % 64, i / 64);
   const GLenum error = glGetError();
   expect(!bad && !error, "OpenGL: %d pixels wrong, error %x", bad, error);
   expect(SwapBuffers(gl_dc), "SwapBuffers: %lu", GetLastError());
}

/* The device from before the sleep still draws. */
static void draw(void)
{
   IDirect3DSurface9 *rt, *sys;
   if (!dev) return;
   HRESULT state = IDirect3DDevice9Ex_CheckDeviceState(dev, window);
   expect(SUCCEEDED(state), "device state %08lx", state);
   HRESULT hr = IDirect3DDevice9Ex_CreateRenderTarget(dev, 64, 64, D3DFMT_A8R8G8B8, 0, 0, FALSE, &rt, NULL);
   expect(SUCCEEDED(hr), "render target: %08lx", hr);
   if (FAILED(hr)) return;
   hr = IDirect3DDevice9Ex_CreateOffscreenPlainSurface(dev, 64, 64, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
   expect(SUCCEEDED(hr), "system surface: %08lx", hr);
   if (SUCCEEDED(hr)) {
      static const struct { float x, y, z, w; D3DCOLOR c; } quad[4] = {
         {-.5f, -.5f, 0, 1, 0xff3366cc}, {63.5f, -.5f, 0, 1, 0xff3366cc},
         {-.5f, 63.5f, 0, 1, 0xff3366cc}, {63.5f, 63.5f, 0, 1, 0xff3366cc}};
      IDirect3DDevice9Ex_SetRenderTarget(dev, 0, rt);
      IDirect3DDevice9Ex_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0);
      IDirect3DDevice9Ex_BeginScene(dev);
      IDirect3DDevice9Ex_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
      IDirect3DDevice9Ex_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
      IDirect3DDevice9Ex_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
      hr = IDirect3DDevice9Ex_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
      expect(SUCCEEDED(hr), "draw: %08lx", hr);
      IDirect3DDevice9Ex_EndScene(dev);
      hr = IDirect3DDevice9Ex_GetRenderTargetData(dev, rt, sys);
      expect(SUCCEEDED(hr), "read back: %08lx", hr);
      D3DLOCKED_RECT lr;
      if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
         const DWORD v = ((const DWORD *)((const char *)lr.pBits + 32 * lr.Pitch))[32];
         expect(v == 0xff3366cc, "Direct3D pixel %08lx", v);
         IDirect3DSurface9_UnlockRect(sys);
      }
      if (kept_target && SUCCEEDED(IDirect3DDevice9Ex_GetRenderTargetData(dev, kept_target, sys)) &&
          SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
         int bad = 0;
         for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++)
               bad += ((const DWORD *)((const char *)lr.pBits + y * lr.Pitch))[x] != 0xff12ab34;
         expect(!bad, "Direct3D surface: %d pixels lost", bad);
         IDirect3DSurface9_UnlockRect(sys);
      }
      IDirect3DSurface9_Release(sys);
   }
   IDirect3DSurface9_Release(rt);
}

/* Windows may ask for the password after sleep. Then something else is on the screen. */
static int locked(void)
{
   HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
   if (d) CloseDesktop(d);
   /* The lock screen of Windows 10 is a window on the same desktop */
   char title[64] = "";
   GetWindowTextA(GetForegroundWindow(), title, sizeof(title));
   return !d || !strcmp(title, "Windows Default Lock Screen");
}

static void all(const char *when)
{
   printf("%s\n", when);
   compare("bitmap", kept_dc, 0, 0);
   if (locked()) {
      printf("  screen is locked, window not compared\n");
   } else {
      POINT p = {0, 0};
      ClientToScreen(window, &p);
      HDC screen = GetDC(NULL);
      compare("window as it was", screen, p.x, p.y);
      InvalidateRect(window, NULL, FALSE);
      pump(300);
      compare("window drawn again", screen, p.x, p.y);
      ReleaseDC(NULL, screen);
   }
   draw();
   draw_gl();
   DEVMODEA m = {.dmSize = sizeof(m)};
   EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &m);
   printf("  mode %lux%lu\n", m.dmPelsWidth, m.dmPelsHeight);
   fflush(stdout);
}

static void monitor(int seconds)
{
   SendMessageA(window, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
   pump(seconds * 1000);
   SetThreadExecutionState(ES_DISPLAY_REQUIRED);
   SendMessageA(window, WM_SYSCOMMAND, SC_MONITORPOWER, -1);
   mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
   pump(2500);
}

static int suspend(int seconds)
{
   HANDLE timer = CreateWaitableTimerA(NULL, TRUE, NULL);
   LARGE_INTEGER due = {.QuadPart = -10000000LL * seconds};
   if (!SetWaitableTimer(timer, &due, 0, NULL, NULL, TRUE) || GetLastError() == ERROR_NOT_SUPPORTED) {
      expect(0, "no wake timer: %lu", GetLastError());
      return 0;
   }
   SYSTEMTIME a, b;
   FILETIME fa, fb;
   GetSystemTime(&a);
   const BOOL ok = SetSuspendState(FALSE, FALSE, FALSE);
   const DWORD error = GetLastError();
   GetSystemTime(&b);
   SystemTimeToFileTime(&a, &fa);
   SystemTimeToFileTime(&b, &fb);
   const double slept = (((LONGLONG)fb.dwHighDateTime << 32 | fb.dwLowDateTime) -
                         ((LONGLONG)fa.dwHighDateTime << 32 | fa.dwLowDateTime)) / 1e7;
   expect(ok, "sleep refused: %lu", error);
   printf("  away for %.1f s\n", slept);
   CloseHandle(timer);
   SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
   pump(6000);
   return ok;
}

int main(int argc, char **argv)
{
   const int only_monitor = argc > 1 && !strcmp(argv[1], "monitor");
   const int seconds = argc > 1 + only_monitor ? atoi(argv[1 + only_monitor]) : only_monitor ? 8 : 45;
   const int rounds = !only_monitor && argc > 2 ? atoi(argv[2]) : 1;
   setvbuf(stdout, NULL, _IONBF, 0);

   HANDLE token;
   TOKEN_PRIVILEGES tp = {1, {{{0, 0}, SE_PRIVILEGE_ENABLED}}};
   OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token);
   LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid);
   AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);

   HDC screen = GetDC(NULL);
   kept = CreateCompatibleBitmap(screen, SIDE, SIDE);
   kept_dc = CreateCompatibleDC(screen);
   SelectObject(kept_dc, kept);
   ReleaseDC(NULL, screen);
   for (int y = 0; y < SIDE; y += 16) {
      for (int x = 0; x < SIDE; x += 16) {
         HBRUSH brush = CreateSolidBrush(pattern(x, y));
         const RECT r = {x, y, x + 16, y + 16};
         FillRect(kept_dc, &r, brush);
         DeleteObject(brush);
      }
   }

   WNDCLASSA wc = {.lpfnWndProc = proc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "sleep-check"};
   RegisterClassA(&wc);
   window = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, "sleep-check", "", WS_POPUP | WS_VISIBLE,
                            300, 120, SIDE, SIDE, NULL, NULL, wc.hInstance, NULL);
   pump(1000);
   device();
   opengl();
   all("before");
   for (int i = 0; i < rounds; i++) {
      char name[40];
      if (only_monitor) monitor(seconds);
      else if (!suspend(seconds)) break;
      snprintf(name, sizeof(name), "after %d", i + 1);
      all(name);
   }
   if (locked() && argc > 3) {
      const DWORD start = GetTickCount(), limit = atoi(argv[3]) * 60000;
      printf("waiting for the screen to be unlocked\n");
      while (locked() && GetTickCount() - start < limit) pump(500);
      pump(3000);
      all("unlocked");
   }
   if (kept_target) IDirect3DSurface9_Release(kept_target);
   if (dev) IDirect3DDevice9Ex_Release(dev);
   wglMakeCurrent(NULL, NULL);
   DestroyWindow(gl_window);
   DestroyWindow(window);
   SetThreadExecutionState(ES_CONTINUOUS);
   printf("%u checks, %u failures\n", checks, failures);
   return failures != 0;
}
