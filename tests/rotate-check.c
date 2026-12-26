// MS-PL. Turns the screen and shows a picture whose corners tell which side is up: red at the
// top left, green at the top right, blue at the bottom left, yellow at the bottom right. The
// arrow points up, and the tip of the mouse pointer belongs into the white square.
//   rotate-check <0|90|180|270> <gdi|d3d9|d3d9fast|lock|window|ddraw|front|hold|basic|stay> [seconds [widthxheight[x16]]]
// "hold" shows nothing, so that other programs can run on the turned screen. "basic" does the same
// with Aero off. "window" is Direct3D in a window, also with Aero off. "stay" ends at once and leaves it turned.
// "front" locks the visible surface of DirectDraw. The size is that of the mode before it is turned.
// Every 5 seconds the pointer goes to another corner. The old orientation comes back at the end.
// i686-w64-mingw32-gcc -O2 -Wall rotate-check.c -o rotate-check.exe -ld3d9 -lddraw -ldxguid -lgdi32
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3d9.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 120, MARK = 40 };
static int width, height, failures;

typedef void (*FILL)(void *to, RECT r, COLORREF color);

static void picture(FILL fill, void *to, int frame)
{
   const RECT all = { 0, 0, width, height };
   const COLORREF corners[4] = { RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0) };
   fill(to, all, RGB(60, 60, 60));
   for (int i = 0; i < 4; i++) {
      const int x = i & 1 ? width - SIDE : 0, y = i & 2 ? height - SIDE : 0;
      fill(to, (RECT){ x, y, x + SIDE, y + SIDE }, corners[i]);
      fill(to, (RECT){ x + MARK, y + MARK, x + MARK + 20, y + MARK + 20 }, RGB(255, 255, 255));
   }
   for (int i = 0; i < 10; i++) // An arrow that points up
      fill(to, (RECT){ width / 2 - 10 * i, height / 3 + 10 * i, width / 2 + 10 * i, height / 3 + 10 * i + 10 }, RGB(255, 255, 255));
   fill(to, (RECT){ width / 2 - 20, height / 3 + 100, width / 2 + 20, height / 3 + 250 }, RGB(255, 255, 255));
   const int bar = frame * 4 % width; // Moves to the right
   fill(to, (RECT){ bar, height * 3 / 4, min(bar + 16, width), height * 3 / 4 + 40 }, RGB(255, 128, 0));
}

static void fill_dc(void *to, RECT r, COLORREF color)
{
   HBRUSH b = CreateSolidBrush(color);
   FillRect(to, &r, b);
   DeleteObject(b);
}

static D3DCOLOR swap(COLORREF c) { return D3DCOLOR_XRGB(GetRValue(c), GetGValue(c), GetBValue(c)); }

static void fill_d3d(void *to, RECT r, COLORREF color)
{
   const D3DRECT d = { r.left, r.top, r.right, r.bottom };
   if (r.left < r.right) IDirect3DDevice9_Clear((IDirect3DDevice9 *)to, 1, &d, D3DCLEAR_TARGET, swap(color), 1, 0);
}

static void fill_locked(void *to, RECT r, COLORREF color)
{
   const D3DLOCKED_RECT *l = to;
   for (int y = r.top; y < r.bottom; y++)
      for (int x = r.left; x < r.right; x++) ((D3DCOLOR *)((char *)l->pBits + y * l->Pitch))[x] = swap(color);
}

static void fill_ddraw(void *to, RECT r, COLORREF color)
{
   DDBLTFX fx = { .dwSize = sizeof(fx), .dwFillColor = swap(color) & 0xffffff };
   if (r.left < r.right) IDirectDrawSurface7_Blt((IDirectDrawSurface7 *)to, &r, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
   if (m == WM_SETCURSOR) {
      SetCursor(LoadCursor(NULL, IDC_ARROW));
      return TRUE;
   }
   return DefWindowProcA(w, m, wp, lp);
}

static DWORD size[3] = { 0, 0, 32 }; // Of the mode

static BOOL turn(DWORD orientation, const DEVMODEA *old)
{
   DEVMODEA m = *old;
   m.dmFields = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
   if (size[0]) {
      m.dmPelsWidth = size[orientation & 1];
      m.dmPelsHeight = size[!(orientation & 1)];
      m.dmBitsPerPel = size[2];
   } else if ((orientation ^ old->dmDisplayOrientation) & 1) {
      m.dmPelsWidth = old->dmPelsHeight;
      m.dmPelsHeight = old->dmPelsWidth;
   }
   m.dmDisplayOrientation = orientation;
   const LONG r = ChangeDisplaySettingsExA(NULL, &m, NULL, CDS_UPDATEREGISTRY, NULL); // Games get their modes from there
   if (r) printf("orientation %lu: result %ld\n", orientation, r);
   return r == DISP_CHANGE_SUCCESSFUL;
}

#define CHECK(what, hr) do { const HRESULT x = (hr); if (FAILED(x)) { printf("%s: %08lx\n", what, x); failures++; return; } } while (0)

static DWORD end;
static int frames;

static BOOL next(void)
{
   static DWORD moved;
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
   const DWORD now = GetTickCount();
   if (!moved || now - moved > 5000) {
      static int i;
      SetCursorPos(i & 1 ? width - SIDE + MARK + 5 : MARK + 5, i & 2 ? height - SIDE + MARK + 5 : MARK + 5);
      printf("%5lu pointer at corner %d\n", now % 100000, i & 3);
      i++;
      moved = now;
   }
   frames++;
   return (LONG)(end - now) > 0;
}

static void run_gdi(HWND w)
{
   HDC dc = GetDC(w);
   do {
      picture(fill_dc, dc, frames);
      TextOutA(dc, width / 2 - 60, height / 2 + 140, "Which way is up?", 16);
      Sleep(500);
   } while (next());
   ReleaseDC(w, dc);
}

static void run_d3d9(HWND w, BOOL fast, BOOL lock, BOOL windowed)
{
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *d;
   D3DDISPLAYMODE now, any;
   IDirect3D9_GetAdapterDisplayMode(d3d, 0, &now);
   printf("adapter mode %ux%u, all:", now.Width, now.Height);
   for (UINT i = 0; i < IDirect3D9_GetAdapterModeCount(d3d, 0, D3DFMT_X8R8G8B8); i++)
      if (SUCCEEDED(IDirect3D9_EnumAdapterModes(d3d, 0, D3DFMT_X8R8G8B8, i, &any))) printf(" %ux%u@%u", any.Width, any.Height, any.RefreshRate);
   printf("\n");
   D3DPRESENT_PARAMETERS p = { .BackBufferWidth = width, .BackBufferHeight = height, .BackBufferFormat = D3DFMT_X8R8G8B8,
                               .BackBufferCount = lock ? 2 : 1, .Windowed = windowed, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = w,
                               .Flags = lock ? D3DPRESENTFLAG_LOCKABLE_BACKBUFFER : 0,
                               .PresentationInterval = fast ? D3DPRESENT_INTERVAL_IMMEDIATE : D3DPRESENT_INTERVAL_ONE };
   CHECK("CreateDevice", IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &p, &d));
   IDirect3DSurface9 *copy;
   CHECK("Surface", IDirect3DDevice9_CreateOffscreenPlainSurface(d, width, height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
   do {
      if (lock) {
         IDirect3DSurface9 *back;
         D3DLOCKED_RECT l;
         CHECK("GetBackBuffer", IDirect3DDevice9_GetBackBuffer(d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back));
         CHECK("LockRect", IDirect3DSurface9_LockRect(back, &l, NULL, 0));
         picture(fill_locked, &l, frames);
         IDirect3DSurface9_UnlockRect(back);
         IDirect3DSurface9_Release(back);
      } else {
         picture(fill_d3d, d, frames);
      }
      CHECK("Present", IDirect3DDevice9_Present(d, NULL, NULL, NULL, NULL));
   } while (next());
   if (windowed) {
      // What Windows reads back from the screen
      const DWORD want[4] = { 0xff0000, 0x00ff00, 0x0000ff, 0xffff00 };
      HDC dc = GetDC(NULL);
      for (int i = 0; i < 4; i++) {
         const COLORREF c = GetPixel(dc, 100 + (i & 1 ? width - 10 : 10), 50 + (i & 2 ? height - 10 : 10));
         const DWORD got = GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
         printf("%s read %06lx, corner %d has %06lx\n", got == want[i] ? "ok  " : (failures++, "FAIL"), got, i, want[i]);
      }
      ReleaseDC(NULL, dc);
      return;
   }
   D3DDISPLAYMODE m;
   D3DLOCKED_RECT l;
   IDirect3DDevice9_GetDisplayMode(d, 0, &m);
   CHECK("GetFrontBufferData", IDirect3DDevice9_GetFrontBufferData(d, 0, copy));
   CHECK("LockRect", IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
   const D3DCOLOR a = *(D3DCOLOR *)((char *)l.pBits + 5 * l.Pitch + 5 * 4) & 0xffffff;
   const D3DCOLOR b = *(D3DCOLOR *)((char *)l.pBits + 5 * l.Pitch + (width - 5) * 4) & 0xffffff;
   printf("%s mode %ux%u, front buffer %06lx %06lx\n", a == 0xff0000 && b == 0xff00 ? "ok  " : (failures++, "FAIL"), m.Width, m.Height, a, b);
   IDirect3DSurface9_Release(copy);
   IDirect3DDevice9_Release(d);
   IDirect3D9_Release(d3d);
}

static void fill_front(void *to, RECT r, COLORREF color)
{
   const DDSURFACEDESC2 *d = to;
   const DWORD wide = swap(color), high = (wide >> 8 & 0xf800) | (wide >> 5 & 0x7e0) | (wide >> 3 & 0x1f);
   for (int y = r.top; y < r.bottom; y++)
      for (int x = r.left; x < r.right; x++) {
         char *line = (char *)d->lpSurface + y * d->lPitch;
         if (d->ddpfPixelFormat.dwRGBBitCount == 16) ((WORD *)line)[x] = high;
         else ((DWORD *)line)[x] = wide;
      }
}

static void run_ddraw(HWND w, BOOL lock)
{
   IDirectDraw7 *dd;
   IDirectDrawSurface7 *front, *back;
   CHECK("DirectDraw", DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL));
   CHECK("Level", IDirectDraw7_SetCooperativeLevel(dd, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
   DDSURFACEDESC2 desc = { .dwSize = sizeof(desc), .dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT, .dwBackBufferCount = 1 };
   desc.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY;
   CHECK("Primary", IDirectDraw7_CreateSurface(dd, &desc, &front, NULL));
   DDSCAPS2 caps = { .dwCaps = DDSCAPS_BACKBUFFER };
   CHECK("Back", IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back));
   while (lock) {
      DDSURFACEDESC2 l = { .dwSize = sizeof(l) };
      CHECK("Lock", IDirectDrawSurface7_Lock(front, NULL, &l, DDLOCK_WAIT, NULL));
      picture(fill_front, &l, frames);
      CHECK("Unlock", IDirectDrawSurface7_Unlock(front, NULL));
      Sleep(200);
      if (!next()) return;
   }
   const DWORD half = end - (end - GetTickCount()) / 2;
   do {
      picture(fill_ddraw, back, frames);
      CHECK("Flip", IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT));
   } while (next() && (LONG)(half - GetTickCount()) > 0);
   printf("Now without flips\n");
   do {
      picture(fill_ddraw, front, frames);
      Sleep(200);
   } while (next());
   IDirectDrawSurface7_Release(back);
   IDirectDrawSurface7_Release(front);
   IDirectDraw7_Release(dd);
}

int main(int argc, char **argv)
{
   setvbuf(stdout, NULL, _IONBF, 0);
   if (argc < 3) return 2;
   DEVMODEA old = { .dmSize = sizeof(old) };
   POINT at;
   GetCursorPos(&at);
   EnumDisplaySettingsExA(NULL, ENUM_CURRENT_SETTINGS, &old, 0);
   if (argc > 4) sscanf(argv[4], "%lux%lux%lu", &size[0], &size[1], &size[2]);
   if (!turn(atoi(argv[1]) / 90, &old)) return 1;
   size[0] = 0; // The old one comes back
   Sleep(1500);
   width = GetSystemMetrics(SM_CXSCREEN);
   height = GetSystemMetrics(SM_CYSCREEN);
   printf("screen %dx%d, was %lux%lu\n", width, height, old.dmPelsWidth, old.dmPelsHeight);
   if (!strcmp(argv[2], "stay")) return 0;
   const BOOL windowed = !strcmp(argv[2], "window");
   HRESULT (WINAPI *compose)(UINT) = (void *)GetProcAddress(LoadLibraryA("dwmapi"), "DwmEnableComposition");
   if ((windowed || !strcmp(argv[2], "basic")) && compose) compose(0); // Until this program ends
   if (!strcmp(argv[2], "hold") || !strcmp(argv[2], "basic")) {
      Sleep(1000 * (argc > 3 ? atoi(argv[3]) : 21));
      turn(old.dmDisplayOrientation, &old);
      return 0;
   }
   const WNDCLASSA c = { .lpfnWndProc = proc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "rotate-check" };
   RegisterClassA(&c);
   if (windowed) width = 600, height = 500;
   HWND w = CreateWindowExA(WS_EX_TOPMOST, "rotate-check", "rotate-check", WS_POPUP | WS_VISIBLE, windowed * 100, windowed * 50, width, height, NULL, NULL, c.hInstance, NULL);
   SetForegroundWindow(w);
   const DWORD begin = GetTickCount();
   end = begin + 1000 * (argc > 3 ? atoi(argv[3]) : 21);
   if (!strcmp(argv[2], "gdi")) run_gdi(w);
   else if (!strcmp(argv[2], "ddraw") || !strcmp(argv[2], "front")) run_ddraw(w, argv[2][0] == 'f');
   else run_d3d9(w, !strcmp(argv[2], "d3d9fast"), !strcmp(argv[2], "lock"), windowed);
   printf("%.1f pictures per second, %d failures\n", frames * 1000.0 / (GetTickCount() - begin), failures);
   DestroyWindow(w);
   turn(old.dmDisplayOrientation, &old);
   SetCursorPos(at.x, at.y);
   return failures != 0;
}
