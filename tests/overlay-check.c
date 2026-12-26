/* Shows a known picture through the hardware overlay, with Direct3D 9 or DirectDraw. The overlay
 * never becomes part of the desktop, so look at the monitor: a copy of the screen has the color key.
 *
 * overlay-check list
 * overlay-check d3d9 <format> [seconds] [percent]
 *    Percent is the size of the window, 125 without it. The chip only has the colors of BT.601.
 * overlay-check ddraw <format> [seconds] [options]
 *    Windows 7 only, and Aero is off meanwhile.
 *    flip         three surfaces with a moving bar
 *    fields       every other row is of the other field: green rows and red rows
 *    gray, dark, strong, turned   color controls
 *    small        half the size
 *    edge         partly outside of the screen
 *    move         the window wanders over the screen
 *    16bit        in a mode with 65536 colors
 * Formats: yuy2 uyvy yv12 imc3 rgb32
 *
 * gcc -O2 -static -o overlay-check.exe overlay-check.c -ld3d9 -lddraw -ldxguid -lole32 -lgdi32 */
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <d3d9.h>
#include <ddraw.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { W = 640, H = 360 };
#define KEY RGB(16, 0, 16)

static int failures;
static bool check(const char *what, HRESULT hr)
{
   if (SUCCEEDED(hr)) return true;
   printf("FAIL %s: %08lx\n", what, hr);
   failures++;
   return false;
}

static const struct { const char *name; D3DFORMAT format; } formats[] = {
   {"yuy2", D3DFMT_YUY2}, {"uyvy", D3DFMT_UYVY}, {"yv12", MAKEFOURCC('Y', 'V', '1', '2')},
   {"imc3", MAKEFOURCC('I', 'M', 'C', '3')}, {"rgb32", D3DFMT_X8R8G8B8},
};

/* Eight color bars, below them a gray ramp, below that lines of one pixel, and a white frame */
static uint32_t color_at(int x, int y, int bar, bool fields)
{
   static const uint32_t bars[8] = {0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000};
   if (fields) return y & 1 ? 0xff0000 : 0x00ff00;
   if (x < 2 || y < 2 || x >= W - 2 || y >= H - 2) return 0xffffff;
   if (bar >= 0 && x >= bar && x < bar + 16) return 0xff8000;
   if (y < 180) return bars[x * 8 / W];
   if (y < 260) return (x * 255 / (W - 1)) * 0x010101u;
   if (x < W / 2) return x & 1 ? 0xffffff : 0;
   return y & 1 ? 0xffffff : 0;
}

static uint8_t clip(double v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)(v + 0.5); }

static void convert(uint32_t c, uint8_t yuv[3])
{
   const double r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255, kr = 0.299, kb = 0.114;
   const double y = kr * r + (1 - kr - kb) * g + kb * b;
   yuv[0] = clip(16 + y * 219 / 255);
   yuv[1] = clip(128 + (b - y) / (2 * (1 - kb)) * 224 / 255);
   yuv[2] = clip(128 + (r - y) / (2 * (1 - kr)) * 224 / 255);
}

static void paint(D3DFORMAT f, uint8_t *p, unsigned pitch, int bar, bool fields)
{
   for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
         const uint32_t c = color_at(x, y, bar, fields);
         uint8_t t[3], n[3];
         uint8_t *row = p + y * pitch;
         if (f == D3DFMT_X8R8G8B8) {
            ((uint32_t *)row)[x] = c;
            continue;
         }
         convert(c, t);
         if (f == D3DFMT_YUY2 || f == D3DFMT_UYVY) {
            const int first = f == D3DFMT_YUY2 ? 0 : 1;
            convert(color_at(x ^ 1, y, bar, fields), n);
            row[2 * x + first] = t[0];
            row[2 * x + 1 - first] = x & 1 ? (t[2] + n[2] + 1) / 2 : (t[1] + n[1] + 1) / 2;
            continue;
         }
         row[x] = t[0];
         /* Fields have colors of their own: rows 0 and 2 share the first one, 1 and 3 the second. */
         if ((x & 1) || (fields ? y & 2 : y & 1)) continue;
         const unsigned cy = fields ? (y / 4) * 2 + (y & 1) : y / 2;
         const bool yv12 = f == MAKEFOURCC('Y', 'V', '1', '2');
         const unsigned half = yv12 ? pitch / 2 : pitch, rows = yv12 ? H : (H + 15) & ~15;
         uint8_t *v = p + rows * pitch, *u = v + half * (yv12 ? H / 2 : (rows / 2 + 15) & ~15);
         u[cy * half + x / 2] = t[1];
         v[cy * half + x / 2] = t[2];
      }
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
   if (m == WM_DESTROY) PostQuitMessage(0);
   return DefWindowProcA(w, m, a, b);
}

static HWND window(int x, int y, int w, int h)
{
   WNDCLASSA c = {.lpfnWndProc = proc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "overlay-check",
                  .hbrBackground = CreateSolidBrush(KEY), .hCursor = LoadCursor(NULL, IDC_ARROW)};
   RECT r = {0, 0, w, h};
   RegisterClassA(&c);
   AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
   HWND out = CreateWindowExA(WS_EX_TOPMOST, "overlay-check", "overlay-check", WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y,
                              r.right - r.left, r.bottom - r.top, NULL, NULL, c.hInstance, NULL);
   UpdateWindow(out);
   return out;
}

static void pump(void)
{
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

/* ---- Direct3D 9 ---- */

typedef struct { UINT Caps, MaxOverlayDisplayWidth, MaxOverlayDisplayHeight; } OVERLAY_CAPS;
struct extension;
struct extension_table {
   HRESULT (WINAPI *QueryInterface)(struct extension *, REFIID, void **);
   ULONG (WINAPI *AddRef)(struct extension *);
   ULONG (WINAPI *Release)(struct extension *);
   HRESULT (WINAPI *CheckDeviceOverlayType)(struct extension *, UINT, D3DDEVTYPE, UINT, UINT, D3DFORMAT,
                                            D3DDISPLAYMODEEX *, D3DDISPLAYROTATION, OVERLAY_CAPS *);
};
struct extension { const struct extension_table *t; };
static const GUID extension_id = {0x187aeb13, 0xaaf5, 0x4c59, {0x87, 0x6d, 0xe0, 0x59, 0x08, 0x8c, 0x0d, 0xf8}};

static IDirect3D9Ex *open9(void)
{
   HRESULT (WINAPI *create)(UINT, IDirect3D9Ex **) = (void *)GetProcAddress(LoadLibraryA("d3d9.dll"), "Direct3DCreate9Ex");
   IDirect3D9Ex *d3d = NULL;
   return create && check("Direct3DCreate9Ex", create(D3D_SDK_VERSION, &d3d)) ? d3d : NULL;
}

static void list(void)
{
   IDirect3D9Ex *d3d = open9();
   D3DCAPS9 caps = {0};
   struct extension *e = NULL;
   if (!d3d) return;
   check("GetDeviceCaps", IDirect3D9Ex_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps));
   printf("D3DCAPS_OVERLAY %s\n", caps.Caps & 0x800 ? "yes" : "no");
   if (check("IDirect3D9ExOverlayExtension", IDirect3D9Ex_QueryInterface(d3d, &extension_id, (void **)&e))) {
      for (unsigned i = 0; i < ARRAYSIZE(formats); i++) {
         OVERLAY_CAPS c = {0};
         const HRESULT hr = e->t->CheckDeviceOverlayType(e, 0, D3DDEVTYPE_HAL, W, H, formats[i].format, NULL,
                                                         D3DDISPLAYROTATION_IDENTITY, &c);
         printf("Direct3D %-5s %08lx caps %x up to %ux%u\n", formats[i].name, hr, c.Caps, c.MaxOverlayDisplayWidth,
                c.MaxOverlayDisplayHeight);
      }
      e->t->Release(e);
   }
   IDirect3D9Ex_Release(d3d);

   IDirectDraw7 *dd = NULL;
   DDCAPS hal = {.dwSize = sizeof(hal)}, hel = {.dwSize = sizeof(hel)};
   if (!check("DirectDrawCreateEx", DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL))) return;
   check("GetCaps", IDirectDraw7_GetCaps(dd, &hal, &hel));
   printf("DirectDraw caps %08lx, overlays %lu, stretch %lu to %lu, keys %08lx, fx %08lx, caps2 %08lx\n", hal.dwCaps,
          hal.dwMaxVisibleOverlays, hal.dwMinOverlayStretch, hal.dwMaxOverlayStretch, hal.dwCKeyCaps, hal.dwFXCaps, hal.dwCaps2);
   DWORD codes[32], count = ARRAYSIZE(codes);
   check("GetFourCCCodes", IDirectDraw7_GetFourCCCodes(dd, &count, codes));
   for (unsigned i = 0; i < count && i < ARRAYSIZE(codes); i++) printf("%.4s ", (const char *)&codes[i]);
   printf("\n");
   IDirectDraw7_Release(dd);
}

static void d3d9(D3DFORMAT f, int seconds, int percent)
{
   IDirect3D9Ex *d3d = open9();
   IDirect3DDevice9Ex *dev = NULL;
   IDirect3DSwapChain9 *chain = NULL;
   if (!d3d) return;
   HWND w = window(100, 20, W * percent / 100, H * percent / 100);
   D3DPRESENT_PARAMETERS pp = {
      .BackBufferWidth = W, .BackBufferHeight = H, .BackBufferFormat = D3DFMT_X8R8G8B8, .BackBufferCount = 1,
      .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = w, .Windowed = TRUE,
   };
   if (!check("CreateDeviceEx", IDirect3D9Ex_CreateDeviceEx(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                                            &pp, NULL, &dev))) return;
   pp.BackBufferFormat = f;
   pp.BackBufferCount = 2;
   pp.SwapEffect = (D3DSWAPEFFECT)4; /* D3DSWAPEFFECT_OVERLAY */
   pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
   HRESULT hr = IDirect3DDevice9Ex_CreateAdditionalSwapChain(dev, &pp, &chain);
   IDirect3DSurface9 *source = NULL;
   if (check("CreateAdditionalSwapChain", hr) &&
       check("CreateOffscreenPlainSurface",
             IDirect3DDevice9Ex_CreateOffscreenPlainSurface(dev, W, H, f, D3DPOOL_DEFAULT, &source, NULL))) {
      const DWORD start = GetTickCount();
      unsigned frames = 0;
      while (GetTickCount() - start < seconds * 1000u && !failures) {
         IDirect3DSurface9 *back = NULL;
         D3DLOCKED_RECT l;
         pump();
         if (!check("GetBackBuffer", IDirect3DSwapChain9_GetBackBuffer(chain, 0, D3DBACKBUFFER_TYPE_MONO, &back))) break;
         if (check("LockRect", IDirect3DSurface9_LockRect(source, &l, NULL, 0))) {
            paint(f, l.pBits, l.Pitch, frames * 4 % W, false);
            IDirect3DSurface9_UnlockRect(source);
         }
         check("StretchRect", IDirect3DDevice9Ex_StretchRect(dev, source, NULL, back, NULL, D3DTEXF_NONE));
         IDirect3DSurface9_Release(back);
         hr = IDirect3DSwapChain9_Present(chain, NULL, NULL, w, NULL, 0);
         if (!check("Present", hr)) break;
         frames++;
      }
      printf("%.1f frames/s\n", frames * 1000.0 / (GetTickCount() - start));
   }
   if (source) IDirect3DSurface9_Release(source);
   if (chain) IDirect3DSwapChain9_Release(chain);
   IDirect3DDevice9Ex_Release(dev);
   IDirect3D9Ex_Release(d3d);
   DestroyWindow(w);
}

/* ---- DirectDraw ---- */

static bool has(int argc, char **argv, const char *word)
{
   for (int i = 4; i < argc; i++) if (!strcmp(argv[i], word)) return true;
   return false;
}

static void ddraw(D3DFORMAT f, int seconds, int argc, char **argv)
{
   const bool fields = has(argc, argv, "fields"), flip = fields || has(argc, argv, "flip"), move = has(argc, argv, "move");
   const int w = has(argc, argv, "small") ? W / 2 : W * 5 / 4, h = has(argc, argv, "small") ? H / 2 : H * 5 / 4;
   /* DirectDraw has no overlays next to Aero, and none since Windows 8. */
   HRESULT (WINAPI *enable)(UINT) = (void *)GetProcAddress(LoadLibraryA("dwmapi.dll"), "DwmEnableComposition");
   if (enable) check("DwmEnableComposition", enable(0));
   Sleep(1000);
   if (has(argc, argv, "16bit")) {
      DEVMODEA m = {.dmSize = sizeof(m), .dmFields = DM_BITSPERPEL, .dmBitsPerPel = 16};
      check("ChangeDisplaySettings", ChangeDisplaySettingsA(&m, CDS_FULLSCREEN) == DISP_CHANGE_SUCCESSFUL ? S_OK : E_FAIL);
      Sleep(1500);
   }
   IDirectDraw7 *dd = NULL;
   IDirectDrawSurface7 *primary = NULL, *surface = NULL;
   HWND win = window(has(argc, argv, "edge") ? -200 : 200, has(argc, argv, "edge") ? 400 : 100, w, h);
   if (!check("DirectDrawCreateEx", DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL)) ||
       !check("SetCooperativeLevel", IDirectDraw7_SetCooperativeLevel(dd, win, DDSCL_NORMAL))) return;
   DDSURFACEDESC2 d = {.dwSize = sizeof(d), .dwFlags = DDSD_CAPS, .ddsCaps = {.dwCaps = DDSCAPS_PRIMARYSURFACE}};
   if (!check("Primary surface", IDirectDraw7_CreateSurface(dd, &d, &primary, NULL))) return;
   d = (DDSURFACEDESC2){
      .dwSize = sizeof(d), .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT, .dwWidth = W, .dwHeight = H,
      .ddsCaps = {.dwCaps = DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY},
      .ddpfPixelFormat = {.dwSize = sizeof(DDPIXELFORMAT), .dwFlags = DDPF_FOURCC, .dwFourCC = f},
   };
   if (f == D3DFMT_X8R8G8B8) {
      d.ddpfPixelFormat.dwFlags = DDPF_RGB;
      d.ddpfPixelFormat.dwFourCC = 0;
      d.ddpfPixelFormat.dwRGBBitCount = 32;
      d.ddpfPixelFormat.dwRBitMask = 0xff0000;
      d.ddpfPixelFormat.dwGBitMask = 0xff00;
      d.ddpfPixelFormat.dwBBitMask = 0xff;
   }
   if (flip) {
      d.dwFlags |= DDSD_BACKBUFFERCOUNT;
      d.dwBackBufferCount = 2;
      d.ddsCaps.dwCaps |= DDSCAPS_FLIP | DDSCAPS_COMPLEX;
   }
   if (!check("Overlay surface", IDirectDraw7_CreateSurface(dd, &d, &surface, NULL))) goto done;

   /* The color that Windows has made of the key */
   HDC dc = GetDC(win);
   const COLORREF seen = GetPixel(dc, w / 2, 5);
   ReleaseDC(win, dc);
   DDSURFACEDESC2 mode = {.dwSize = sizeof(mode)};
   check("GetDisplayMode", IDirectDraw7_GetDisplayMode(dd, &mode));
   const bool high = mode.ddpfPixelFormat.dwRGBBitCount == 16;
   const DWORD key = high ? (GetRValue(seen) >> 3) << 11 | (GetGValue(seen) >> 2) << 5 | GetBValue(seen) >> 3 :
                            GetRValue(seen) << 16 | GetGValue(seen) << 8 | GetBValue(seen);
   DDOVERLAYFX fx = {.dwSize = sizeof(fx), .dckDestColorkey = {key, key}};
   printf("Key %lx in %lu bits\n", key, mode.ddpfPixelFormat.dwRGBBitCount);
   IDirectDrawColorControl *controls = NULL;
   if (check("IDirectDrawColorControl", IDirectDrawSurface7_QueryInterface(surface, &IID_IDirectDrawColorControl, (void **)&controls))) {
      DDCOLORCONTROL c = {.dwSize = sizeof(c)};
      if (check("GetColorControls", IDirectDrawColorControl_GetColorControls(controls, &c)))
         printf("Color controls %lx: brightness %ld contrast %ld hue %ld saturation %ld\n", c.dwFlags, c.lBrightness,
                c.lContrast, c.lHue, c.lSaturation);
      if (has(argc, argv, "gray")) c.lSaturation = 0;
      if (has(argc, argv, "dark")) c.lBrightness = 0, c.lContrast = 5000;
      if (has(argc, argv, "strong")) c.lSaturation = 15000, c.lContrast = 12000;
      if (has(argc, argv, "turned")) c.lHue = 180;
      check("SetColorControls", IDirectDrawColorControl_SetColorControls(controls, &c));
   }

   const DWORD start = GetTickCount();
   unsigned frames = 0;
   RECT last = {0};
   while (GetTickCount() - start < seconds * 1000u && !failures) {
      IDirectDrawSurface7 *back = surface;
      pump();
      if (flip) {
         DDSCAPS2 caps = {.dwCaps = DDSCAPS_BACKBUFFER};
         if (!check("GetAttachedSurface", IDirectDrawSurface7_GetAttachedSurface(surface, &caps, &back))) break;
      }
      if (flip || !frames) {
         DDSURFACEDESC2 l = {.dwSize = sizeof(l)};
         if (!check("Lock", IDirectDrawSurface7_Lock(back, NULL, &l, DDLOCK_WAIT, NULL))) break;
         paint(f, l.lpSurface, l.lPitch, flip && !fields ? frames * 4 % W : -1, fields);
         check("Unlock", IDirectDrawSurface7_Unlock(back, NULL));
      }
      if (flip) {
         /* Only one of the two fields, a second each */
         const DWORD field = (GetTickCount() - start) / 1000 & 1 ? DDFLIP_ODD : DDFLIP_EVEN;
         check("Flip", IDirectDrawSurface7_Flip(surface, NULL, DDFLIP_WAIT | (fields ? field : 0)));
         IDirectDrawSurface7_Release(back);
      } else {
         Sleep(15);
      }
      if (move) SetWindowPos(win, NULL, 100 + frames * 3 % 400, 50 + frames * 2 % 250, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
      RECT to, from = {0, 0, W, H};
      GetClientRect(win, &to);
      MapWindowPoints(win, NULL, (POINT *)&to, 2);
      if (memcmp(&to, &last, sizeof(to))) {
         last = to;
         /* The overlay must not leave the screen. */
         const LONG sw = mode.dwWidth, sh = mode.dwHeight, tw = to.right - to.left, th = to.bottom - to.top;
         if (to.left < 0) from.left = -to.left * W / tw, to.left = 0;
         if (to.top < 0) from.top = -to.top * H / th, to.top = 0;
         if (to.right > sw) from.right = W - (to.right - sw) * W / tw, to.right = sw;
         if (to.bottom > sh) from.bottom = H - (to.bottom - sh) * H / th, to.bottom = sh;
         from.left &= ~1;
         from.right &= ~1;
         check("UpdateOverlay", IDirectDrawSurface7_UpdateOverlay(surface, &from, primary, &to,
               DDOVER_SHOW | DDOVER_KEYDESTOVERRIDE | (fields ? DDOVER_BOB | DDOVER_INTERLEAVED : 0), &fx));
      }
      frames++;
   }
   printf("%.1f frames/s\n", frames * 1000.0 / (GetTickCount() - start));
   check("Hide", IDirectDrawSurface7_UpdateOverlay(surface, NULL, primary, NULL, DDOVER_HIDE, NULL));
   if (controls) IDirectDrawColorControl_Release(controls);
done:
   if (surface) IDirectDrawSurface7_Release(surface);
   IDirectDrawSurface7_Release(primary);
   IDirectDraw7_Release(dd);
   DestroyWindow(win);
}

int main(int argc, char **argv)
{
   const char *mode = argc > 1 ? argv[1] : "list";
   D3DFORMAT f = D3DFMT_YUY2;
   setvbuf(stdout, NULL, _IONBF, 0);
   for (unsigned i = 0; argc > 2 && i < ARRAYSIZE(formats); i++) if (!strcmp(argv[2], formats[i].name)) f = formats[i].format;
   const int seconds = argc > 3 ? atoi(argv[3]) : 5;
   if (!strcmp(mode, "d3d9")) d3d9(f, seconds, argc > 4 ? atoi(argv[4]) : 125);
   else if (!strcmp(mode, "ddraw")) ddraw(f, seconds, argc, argv);
   else list();
   printf("%d failures\n", failures);
   return failures != 0;
}
