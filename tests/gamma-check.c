/* Checks that Windows can change the gamma ramp, which its fades and the brightness
 * settings of games use. Always puts the old ramp back.
 *
 *   gamma-check               set and read back several ramps. Windows keeps them even if the
 *                             driver ignores them, so only a look at the screen tells.
 *   gamma-check show 60 5     show the screen at 60 % for 5 seconds. Windows refuses less than about half.
 *   gamma-check d3d9 60 5     the same from a fullscreen Direct3D 9 program: white, gray, red, green, blue
 *   gamma-check fade 4000     fade to a second desktop and back, 4 seconds each. Windows 7 lets
 *                             only its own logon do that (error 0).
 *
 * i686-w64-mingw32-gcc -O2 -Wall gamma-check.c -o gamma-check.exe -lgdi32 -luser32 -ld3d9
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "screen.h"

static int checks, failures;

static void check(int ok, const char *what)
{
   checks++;
   if (!ok) failures++;
   printf("%s %s\n", ok ? "ok  " : "FAIL", what);
   fflush(stdout);
}

static void scale(WORD ramp[3][256], int red, int green, int blue)
{
   const int part[3] = {red, green, blue};
   for (int c = 0; c < 3; c++)
      for (int i = 0; i < 256; i++) ramp[c][i] = (WORD)(i * 257 * part[c] / 100);
}

static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
   return DefWindowProcA(w, m, a, b);
}

/* The window belongs to the second desktop, so its thread does, too. */
static DWORD WINAPI paint_thread(void *arg)
{
   HANDLE *shared = arg; /* desktop, ready, stop */
   if (!SetThreadDesktop(shared[0])) return 1;
   const WNDCLASSA c = {.lpfnWndProc = window_proc, .hInstance = GetModuleHandleA(NULL),
                        .hbrBackground = CreateSolidBrush(RGB(0, 160, 60)), .lpszClassName = "gamma-check"};
   RegisterClassA(&c);
   HWND w = CreateWindowExA(WS_EX_TOPMOST, "gamma-check", "", WS_POPUP | WS_VISIBLE, 0, 0,
                            GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, c.hInstance, NULL);
   UpdateWindow(w);
   SetEvent(shared[1]);
   while (MsgWaitForMultipleObjects(1, &shared[2], FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0) {
      MSG m;
      while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
   }
   DestroyWindow(w);
   return 0;
}

static void fade(DWORD ms)
{
   /* Exported by user32 since Windows Vista, but in no header. Winlogon uses it. */
   BOOL (WINAPI *with_fade)(HDESK, DWORD, COLORREF) = (void *)GetProcAddress(GetModuleHandleA("user32"), "SwitchDesktopWithFade");
   HDESK old = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
   HDESK other = CreateDesktopA("fri915fade", NULL, NULL, 0, GENERIC_ALL, NULL);
   check(with_fade && old && other, "second desktop");
   if (!with_fade || !old || !other) return;
   HANDLE shared[3] = {other, CreateEvent(NULL, TRUE, FALSE, NULL), CreateEvent(NULL, TRUE, FALSE, NULL)};
   HANDLE thread = CreateThread(NULL, 0, paint_thread, shared, 0, NULL);
   WaitForSingleObject(shared[1], 3000);
   for (int back = 0; back < 2; back++) {
      const DWORD start = GetTickCount();
      SetLastError(0);
      const BOOL ok = with_fade(back ? old : other, ms, RGB(0, 0, 0));
      printf("%s: %d, error %lu, %lu ms\n", back ? "back" : "there", ok, GetLastError(), GetTickCount() - start);
      fflush(stdout);
      Sleep(ms + 1500);
   }
   SwitchDesktop(old);
   SetEvent(shared[2]);
   WaitForSingleObject(thread, 3000);
   CloseDesktop(other);
   CloseDesktop(old);
}

static void game(int percent, int seconds)
{
   const WNDCLASSA c = {.lpfnWndProc = window_proc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "gamma-game"};
   RegisterClassA(&c);
   HWND w = CreateWindowExA(WS_EX_TOPMOST, "gamma-game", "", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, c.hInstance, NULL);
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   D3DDISPLAYMODE mode;
   IDirect3D9_GetAdapterDisplayMode(d3d, 0, &mode);
   D3DPRESENT_PARAMETERS p = {.BackBufferWidth = mode.Width, .BackBufferHeight = mode.Height,
                              .BackBufferFormat = D3DFMT_X8R8G8B8, .BackBufferCount = 1,
                              .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = w};
   IDirect3DDevice9 *dev = NULL;
   check(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &p, &dev) == D3D_OK, "fullscreen device");
   if (!dev) return;
   D3DCAPS9 caps;
   IDirect3DDevice9_GetDeviceCaps(dev, &caps);
   check(caps.Caps2 & D3DCAPS2_FULLSCREENGAMMA, "gamma capability");
   D3DGAMMARAMP wanted, now;
   for (int i = 0; i < 256; i++) wanted.red[i] = wanted.green[i] = wanted.blue[i] = (WORD)(i * 257 * percent / 100);
   IDirect3DDevice9_SetGammaRamp(dev, 0, D3DSGR_NO_CALIBRATION, &wanted);
   IDirect3DDevice9_GetGammaRamp(dev, 0, &now);
   check(!memcmp(&wanted, &now, sizeof(now)), "read the ramp of the program");
   const DWORD end = GetTickCount() + seconds * 1000;
   HRESULT hr = D3D_OK;
   while (GetTickCount() < end && hr == D3D_OK) {
      static const D3DCOLOR colors[5] = {0xffffffff, 0xff808080, 0xffff0000, 0xff00ff00, 0xff0000ff};
      MSG m;
      while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
      for (int i = 0; i < 5; i++) {
         const D3DRECT r = {mode.Width * i / 5, 0, mode.Width * (i + 1) / 5, mode.Height};
         IDirect3DDevice9_Clear(dev, 1, &r, D3DCLEAR_TARGET, colors[i], 1, 0);
      }
      hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
   }
   check(hr == D3D_OK, "present");
   IDirect3DDevice9_Release(dev);
   IDirect3D9_Release(d3d);
   DestroyWindow(w);
}

int main(int argc, char **argv)
{
   static WORD before[3][256], wanted[3][256], now[3][256];
   if (argc > 2 && !strcmp(argv[1], "fade")) {
      fade(atoi(argv[2]));
      return failures != 0;
   }
   if (argc > 3 && !strcmp(argv[1], "d3d9")) {
      game(atoi(argv[2]), atoi(argv[3]));
      printf("%d checks, %d failures\n", checks, failures);
      return failures != 0;
   }
   HDC dc = main_screen();
   check(GetDeviceGammaRamp(dc, before), "read the ramp");
   if (argc > 3 && !strcmp(argv[1], "show")) {
      scale(wanted, atoi(argv[2]), atoi(argv[2]), atoi(argv[2]));
      const BOOL ok = SetDeviceGammaRamp(dc, wanted);
      check(ok, "set the ramp");
      if (ok) Sleep(atoi(argv[3]) * 1000);
   } else {
      static const struct { int red, green, blue; const char *name; } ramps[] = {
         {100, 100, 100, "linear"}, {70, 70, 70, "darker"}, {100, 70, 70, "red"},
         {70, 100, 70, "green"}, {70, 70, 100, "blue"}, {60, 60, 60, "darkest"},
      };
      for (unsigned i = 0; i < sizeof(ramps) / sizeof(ramps[0]); i++) {
         char text[64];
         scale(wanted, ramps[i].red, ramps[i].green, ramps[i].blue);
         sprintf(text, "set %s", ramps[i].name);
         check(SetDeviceGammaRamp(dc, wanted), text);
         memset(now, 0, sizeof(now));
         sprintf(text, "read %s", ramps[i].name);
         check(GetDeviceGammaRamp(dc, now) && !memcmp(now, wanted, sizeof(now)), text);
         Sleep(300);
      }
   }
   check(SetDeviceGammaRamp(dc, before), "put the ramp back");
   DeleteDC(dc);
   printf("%d checks, %d failures\n", checks, failures);
   return failures != 0;
}
