/* MS-PL. Fullscreen Direct3D 9 (page flips, mode list) and Direct3D 9Ex: flip-model
 * windows and surfaces shared between two devices, as the desktop compositor uses them.
 *   d3d9ex-check          everything
 *   d3d9ex-check ex       only Direct3D 9Ex, without leaving the desktop
 *   d3d9ex-check flip     only flip-model windows
 *   d3d9ex-check noflip   everything except flip-model windows */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>

static int failures, checks;
static void expect(int ok, const char *what, unsigned long value)
{
   checks++;
   if (!ok) { failures++; printf("FAIL %s: %08lx\n", what, value); }
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), #call, hr_); } while (0)

static DWORD WINAPI watchdog(void *unused)
{
   Sleep(120000); /* Some displays have many slow modes */
   printf("FAIL: hung after %d checks\n", checks);
   fflush(stdout);
   TerminateProcess(GetCurrentProcess(), 3);
   return 0;
}

static void pump(void)
{
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

static HWND open_window(DWORD style, DWORD ex, int w, int h)
{
   RECT r = {0, 0, w, h};
   AdjustWindowRect(&r, style, FALSE);
   HWND win = CreateWindowExA(ex, "d3d9ex-check", "d3d9ex-check", style | WS_VISIBLE, 90, 90, r.right - r.left,
                              r.bottom - r.top, NULL, NULL, GetModuleHandleA(NULL), NULL);
   pump();
   return win;
}

static double now(void)
{
   LARGE_INTEGER t, f;
   QueryPerformanceCounter(&t);
   QueryPerformanceFrequency(&f);
   return (double)t.QuadPart / f.QuadPart;
}

static DWORD first_pixel(IDirect3DDevice9 *dev, IDirect3DSurface9 *s)
{
   D3DSURFACE_DESC d;
   IDirect3DSurface9 *copy = NULL;
   D3DLOCKED_RECT l;
   DWORD v = 0xdeadbeef;
   OK(IDirect3DSurface9_GetDesc(s, &d));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &copy, NULL));
   if (!copy) return v;
   OK(IDirect3DDevice9_GetRenderTargetData(dev, s, copy));
   if (SUCCEEDED(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY))) {
      v = *(DWORD *)((BYTE *)l.pBits + 10 * l.Pitch + 40);
      IDirect3DSurface9_UnlockRect(copy);
   }
   IDirect3DSurface9_Release(copy);
   return v & 0xffffff;
}

static void front_is(IDirect3DDevice9 *dev, int w, int h, DWORD want, const char *what)
{
   IDirect3DSurface9 *s = NULL;
   D3DLOCKED_RECT l;
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &s, NULL));
   if (!s) return;
   OK(IDirect3DDevice9_GetFrontBufferData(dev, 0, s));
   if (SUCCEEDED(IDirect3DSurface9_LockRect(s, &l, NULL, D3DLOCK_READONLY))) {
      const DWORD v = ((DWORD *)((BYTE *)l.pBits + h / 2 * l.Pitch))[w / 2] & 0xffffff;
      IDirect3DSurface9_UnlockRect(s);
      expect(v == want, what, v);
   }
   IDirect3DSurface9_Release(s);
}

static void fullscreen(void)
{
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   D3DDISPLAYMODE desk, m;
   if (!d3d) { expect(0, "Direct3DCreate9", 0); return; }
   OK(IDirect3D9_GetAdapterDisplayMode(d3d, 0, &desk));
   const UINT n = IDirect3D9_GetAdapterModeCount(d3d, 0, D3DFMT_X8R8G8B8);
   printf("desktop %ux%u %u Hz, %u fullscreen modes, %u with 16 bits\n", desk.Width, desk.Height, desk.RefreshRate, n,
          IDirect3D9_GetAdapterModeCount(d3d, 0, D3DFMT_R5G6B5));
   for (UINT i = 0; i < n; i++)
      if (SUCCEEDED(IDirect3D9_EnumAdapterModes(d3d, 0, D3DFMT_X8R8G8B8, i, &m)))
         printf("  %ux%u %u Hz\n", m.Width, m.Height, m.RefreshRate);
   for (UINT i = 0; i < n && i < 32; i++) {
      if (FAILED(IDirect3D9_EnumAdapterModes(d3d, 0, D3DFMT_X8R8G8B8, i, &m))) continue;
      const BOOL native = m.Width == desk.Width && m.Height == desk.Height;
      if (!native && !(m.Width == 640 && m.Height == 480) && !(m.Width == 1024 && m.Height == 768)) continue;
      HWND w = open_window(WS_POPUP, WS_EX_TOPMOST, 64, 64);
      D3DPRESENT_PARAMETERS pp = {0};
      pp.BackBufferWidth = m.Width;
      pp.BackBufferHeight = m.Height;
      pp.BackBufferFormat = D3DFMT_X8R8G8B8;
      pp.BackBufferCount = 1;
      pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
      pp.hDeviceWindow = w;
      pp.FullScreen_RefreshRateInHz = m.RefreshRate;
      pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
      IDirect3DDevice9 *dev = NULL;
      HRESULT hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
      expect(SUCCEEDED(hr), "fullscreen CreateDevice", hr);
      if (dev) {
         static const DWORD colors[3] = {0xff0000, 0x00ff00, 0x0000ff};
         /* Windows queues the first pictures at once, and the display may still be busy with the new mode. */
         double start = 0;
         for (int f = 0; f < 120; f++) {
            if (f == 30) start = now();
            OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, colors[f % 3], 1, 0));
            OK(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL));
            pump();
         }
         const double rate = 90 / (now() - start);
         printf("  %ux%u: %.1f flips per second\n", m.Width, m.Height, rate);
         /* Windows names the whole pictures of an interlaced mode, such as 30 Hz for 1080i, but every one of its two
          * fields can show another frame. Some monitors also have progressive modes that slow. */
         const double want = m.RefreshRate <= 30 && rate > 1.5 * m.RefreshRate ? 2.0 * m.RefreshRate : m.RefreshRate;
         expect(rate > 0.9 * want && rate < 1.2 * want, "flips follow the display", (unsigned long)rate);
         front_is(dev, m.Width, m.Height, colors[119 % 3], "front buffer");
         /* The same without waiting for the display, after a Reset */
         pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
         OK(IDirect3DDevice9_Reset(dev, &pp));
         double clear_time = 0, present_time = 0;
         const double free_start = now();
         int frames = 0;
         for (; frames < 200 && now() - free_start < 2; frames++) {
            const double t0 = now();
            OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, colors[frames % 3], 1, 0));
            const double t1 = now();
            OK(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL));
            clear_time += t1 - t0;
            present_time += now() - t1;
         }
         printf("    without waiting: %.0f per second, clear %.2f ms, present %.2f ms\n", frames / (now() - free_start),
                1000 * clear_time / frames, 1000 * present_time / frames);
         front_is(dev, m.Width, m.Height, colors[(frames - 1) % 3], "front buffer after Reset");
         const ULONG left = IDirect3DDevice9_Release(dev);
         expect(!left, "references", left);
      }
      DestroyWindow(w);
      pump();
   }
   D3DDISPLAYMODE after;
   OK(IDirect3D9_GetAdapterDisplayMode(d3d, 0, &after));
   expect(after.Width == desk.Width && after.Height == desk.Height, "desktop mode restored", after.Width);
   IDirect3D9_Release(d3d);
}

static IDirect3DDevice9Ex *ex_device(IDirect3D9Ex *d3d, HWND w, D3DSWAPEFFECT effect)
{
   D3DPRESENT_PARAMETERS pp = {0};
   IDirect3DDevice9Ex *dev = NULL;
   pp.BackBufferWidth = pp.BackBufferHeight = 128;
   pp.BackBufferFormat = effect == D3DSWAPEFFECT_FLIPEX ? D3DFMT_X8R8G8B8 : D3DFMT_A8R8G8B8;
   pp.BackBufferCount = effect == D3DSWAPEFFECT_FLIPEX ? 2 : 1;
   pp.SwapEffect = effect;
   pp.Windowed = TRUE;
   pp.hDeviceWindow = w;
   pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
   const HRESULT hr = IDirect3D9Ex_CreateDeviceEx(d3d, 0, D3DDEVTYPE_HAL, w,
                                                  D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, NULL, &dev);
   expect(SUCCEEDED(hr), effect == D3DSWAPEFFECT_FLIPEX ? "CreateDeviceEx with FLIPEX" : "CreateDeviceEx", hr);
   return dev;
}

static void nine_ex(BOOL flip, BOOL rest)
{
   IDirect3D9Ex *d3d = NULL;
   OK(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d));
   if (!d3d) return;
   HWND w = open_window(WS_CAPTION, WS_EX_TOPMOST, 128, 128);
   static const D3DSWAPEFFECT effects[2] = {D3DSWAPEFFECT_DISCARD, D3DSWAPEFFECT_FLIPEX};
   for (int e = 0; e < 2; e++) {
      if (effects[e] == D3DSWAPEFFECT_FLIPEX ? !flip : !rest) continue;
      IDirect3DDevice9Ex *dev = ex_device(d3d, w, effects[e]);
      if (!dev) continue;
      for (int f = 0; f < 5; f++) {
         OK(IDirect3DDevice9Ex_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff80, 1, 0));
         OK(IDirect3DDevice9Ex_PresentEx(dev, NULL, NULL, NULL, NULL, 0));
         pump();
      }
      Sleep(600); /* With composition on, a new window fades in */
      POINT p = {60, 60};
      ClientToScreen(w, &p);
      HDC dc = GetDC(NULL);
      const COLORREF got = GetPixel(dc, p.x, p.y);
      ReleaseDC(NULL, dc);
      expect(got == RGB(0, 255, 0x80), effects[e] == D3DSWAPEFFECT_FLIPEX ? "FLIPEX window" : "window", got);
      OK(IDirect3DDevice9Ex_CheckDeviceState(dev, w));
      const ULONG left = IDirect3DDevice9Ex_Release(dev);
      expect(!left, "references", left);
   }
   IDirect3DDevice9Ex *a = rest ? ex_device(d3d, w, D3DSWAPEFFECT_DISCARD) : NULL;
   IDirect3DDevice9Ex *b = rest ? ex_device(d3d, w, D3DSWAPEFFECT_DISCARD) : NULL;
   if (a && b) {
      /* One device draws into a texture that the other opens. */
      IDirect3DTexture9 *mine = NULL, *theirs = NULL;
      IDirect3DSurface9 *s = NULL, *t = NULL;
      HANDLE share = NULL;
      OK(IDirect3DDevice9Ex_CreateTexture(a, 64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &mine, &share));
      expect(share != NULL, "shared handle", 0);
      if (mine) {
         OK(IDirect3DTexture9_GetSurfaceLevel(mine, 0, &s));
         OK(IDirect3DDevice9Ex_ColorFill(a, s, NULL, 0xff123456));
         expect(first_pixel((IDirect3DDevice9 *)a, s) == 0x123456, "own content", first_pixel((IDirect3DDevice9 *)a, s));
         OK(IDirect3DDevice9Ex_CreateTexture(b, 64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &theirs, &share));
      }
      if (theirs) {
         OK(IDirect3DTexture9_GetSurfaceLevel(theirs, 0, &t));
         DWORD v = first_pixel((IDirect3DDevice9 *)b, t);
         expect(v == 0x123456, "content seen by the other device", v);
         OK(IDirect3DDevice9Ex_ColorFill(b, t, NULL, 0xff654321));
         v = first_pixel((IDirect3DDevice9 *)b, t);
         expect(v == 0x654321, "their content", v);
         v = first_pixel((IDirect3DDevice9 *)a, s);
         expect(v == 0x654321, "content written by the other device", v);
         IDirect3DSurface9_Release(t);
         IDirect3DTexture9_Release(theirs);
      }
      if (s) IDirect3DSurface9_Release(s);
      if (mine) IDirect3DTexture9_Release(mine);
   }
   if (a) IDirect3DDevice9Ex_Release(a);
   if (b) IDirect3DDevice9Ex_Release(b);
   DestroyWindow(w);
   IDirect3D9Ex_Release(d3d);
}

int main(int argc, char **argv)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* No crash dialog to close by hand */
   WNDCLASSA wc = {0};
   wc.lpfnWndProc = DefWindowProcA;
   wc.hInstance = GetModuleHandleA(NULL);
   wc.lpszClassName = "d3d9ex-check";
   RegisterClassA(&wc);
   CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
   const char *mode = argc > 1 ? argv[1] : "";
   nine_ex(strcmp(mode, "noflip") != 0, strcmp(mode, "flip") != 0);
   if (!mode[0] || !strcmp(mode, "noflip")) fullscreen();
   printf("Direct3D 9Ex and fullscreen: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
