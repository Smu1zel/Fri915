/* MS-PL. Direct3D 9 test for the real driver: draws small scenes, reads them
 * back and compares pixels, then checks what reaches the screen.
 *   d3d9-check          all checks and a short speed test
 *   d3d9-check caps     what the driver reports */
#define COBJMACROS
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>

#define SIDE 256
#define FVF_SCREEN (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define FVF_MODEL (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static IDirect3D9 *d3d;
static IDirect3DDevice9 *dev;
static IDirect3DSurface9 *back, *copy;
static HWND window;
static int failures, checks;
static const char *step = "start";

typedef struct { float x, y, z, w; DWORD color; float u, v; } Screen;
typedef struct { float x, y, z; DWORD color; float u, v; } Model;

static void expect(int ok, const char *format, ...)
{
   ++checks;
   if (ok) return;
   ++failures;
   va_list args;
   va_start(args, format);
   printf("FAIL %s: ", step);
   vprintf(format, args);
   printf("\n");
   va_end(args);
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), "line %d: %08lx", __LINE__, hr_); } while (0)

static void begin(const char *name) { step = name; printf("- %s\n", name); fflush(stdout); }

static DWORD pixel_of(IDirect3DSurface9 *s, int x, int y)
{
   D3DLOCKED_RECT l;
   if (FAILED(IDirect3DSurface9_LockRect(s, &l, NULL, D3DLOCK_READONLY))) return 0xdeadbeef;
   const DWORD v = *(DWORD *)((BYTE *)l.pBits + y * l.Pitch + x * 4);
   IDirect3DSurface9_UnlockRect(s);
   return v;
}

static void fetch(void) { OK(IDirect3DDevice9_GetRenderTargetData(dev, back, copy)); }

static void same(DWORD got, DWORD want, int slack, const char *where, int x, int y)
{
   int ok = 1;
   for (int s = 0; s < 24; s += 8) ok = ok && abs((int)(got >> s & 255) - (int)(want >> s & 255)) <= slack;
   expect(ok, "%s %d,%d is %06lx instead of %06lx", where, x, y, got & 0xffffff, want);
}
static void is(int x, int y, DWORD want) { same(pixel_of(copy, x, y), want, 3, "pixel", x, y); }

static void rect(float x0, float y0, float x1, float y1, float z, DWORD c)
{
   /* Direct3D 9 pixel centers are at whole numbers. */
   const Screen v[4] = {
      {x0 - .5f, y0 - .5f, z, 1, c, 0, 0}, {x1 - .5f, y0 - .5f, z, 1, c, 1, 0},
      {x0 - .5f, y1 - .5f, z, 1, c, 0, 1}, {x1 - .5f, y1 - .5f, z, 1, c, 1, 1},
   };
   OK(IDirect3DDevice9_SetFVF(dev, FVF_SCREEN));
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
}

static void rs(D3DRENDERSTATETYPE s, DWORD v) { OK(IDirect3DDevice9_SetRenderState(dev, s, v)); }
static void clear(DWORD c)
{
   OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, c, 1, 0));
}

static void defaults(void)
{
   rs(D3DRS_LIGHTING, FALSE);
   rs(D3DRS_CULLMODE, D3DCULL_NONE);
   rs(D3DRS_ZENABLE, FALSE);
   IDirect3DDevice9_SetTexture(dev, 0, NULL);
   for (int i = 0; i < 3; i++) {
      D3DMATRIX m = {{{0}}};
      m._11 = m._22 = m._33 = m._44 = 1;
      const D3DTRANSFORMSTATETYPE t[3] = {D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION};
      OK(IDirect3DDevice9_SetTransform(dev, t[i], &m));
   }
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
}

static const char *format_name(D3DFORMAT f)
{
   static char text[16];
   if (f > 0xffff) snprintf(text, sizeof(text), "%.4s", (const char *)&f);
   else snprintf(text, sizeof(text), "%d", f);
   return text;
}

static void print_caps(void)
{
   D3DADAPTER_IDENTIFIER9 id;
   D3DCAPS9 c;
   OK(IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id));
   printf("adapter: %s, %s, %04lx:%04lx\n", id.Description, id.Driver, id.VendorId, id.DeviceId);
   const HRESULT hr = IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &c);
   expect(SUCCEEDED(hr), "GetDeviceCaps %08lx", hr);
   if (FAILED(hr)) return;
   printf("shaders vs %lx ps %lx, textures %lux%lu, %lu at once, targets %lu, hardware vertices %d\n",
          c.VertexShaderVersion & 0xffff, c.PixelShaderVersion & 0xffff, c.MaxTextureWidth,
          c.MaxTextureHeight, c.MaxSimultaneousTextures, c.NumSimultaneousRTs,
          (c.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0);
   static const D3DFORMAT f[] = {D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5, D3DFMT_A1R5G5B5,
      D3DFMT_A4R4G4B4, D3DFMT_L8, D3DFMT_A8, D3DFMT_A8L8, D3DFMT_DXT1, D3DFMT_DXT3, D3DFMT_DXT5};
   for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++)
      printf("  %-4s texture %d target %d\n", format_name(f[i]),
             IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, f[i]) == D3D_OK,
             IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, f[i]) == D3D_OK);
   expect(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL,
                                       D3DRTYPE_SURFACE, D3DFMT_D24S8) == D3D_OK, "no D24S8");
}

static HRESULT open_device(void)
{
   D3DPRESENT_PARAMETERS pp = {0};
   pp.BackBufferWidth = pp.BackBufferHeight = SIDE;
   pp.BackBufferFormat = D3DFMT_X8R8G8B8;
   pp.SwapEffect = D3DSWAPEFFECT_COPY; /* The contents stay for the speed test */
   pp.hDeviceWindow = window;
   pp.Windowed = TRUE;
   pp.EnableAutoDepthStencil = TRUE;
   pp.AutoDepthStencilFormat = D3DFMT_D24S8;
   pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
   HRESULT hr;
   if (!dev) {
      hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
   } else {
      IDirect3DSurface9_Release(back);
      IDirect3DSurface9_Release(copy);
      hr = IDirect3DDevice9_Reset(dev, &pp);
   }
   expect(SUCCEEDED(hr), "device: %08lx", hr);
   if (FAILED(hr)) return hr;
   OK(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
   defaults();
   return D3D_OK;
}

static void fill(IDirect3DTexture9 *t, UINT level, UINT side, DWORD a, DWORD b)
{
   D3DLOCKED_RECT l;
   OK(IDirect3DTexture9_LockRect(t, level, &l, NULL, 0));
   for (UINT y = 0; y < side; y++)
      for (UINT x = 0; x < side; x++) ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = x < side / 2 ? a : b;
   OK(IDirect3DTexture9_UnlockRect(t, level));
}

/* Signed and 16-bit formats: each channel times one half plus one half, then alpha.
 * Direct3D fills missing channels with one. */
static void format_checks(void)
{
   static const struct { D3DFORMAT format; int bytes; unsigned __int64 texel; DWORD color, alpha; const char *name; } all[] = {
      {D3DFMT_V8U8, 2, 0xc040, 0xbf40ff, 0xffffff, "V8U8"},
      {D3DFMT_Q8W8V8U8, 4, 0x20e0c040, 0xbf405f, 0xa0a0a0, "Q8W8V8U8"},
      {D3DFMT_V16U16, 4, 0xc0004000, 0xbf40ff, 0xffffff, "V16U16"},
      {D3DFMT_X8L8V8U8, 4, 0x0040c040, 0xbf409f, 0xffffff, "X8L8V8U8"},
      {D3DFMT_A2W10V10U10, 4, 0x780c0100, 0xbf405f, 0xaaaaaa, "A2W10V10U10"},
      {D3DFMT_G16R16, 4, 0x40008000, 0xbf9fff, 0xffffff, "G16R16"},
      {D3DFMT_L16, 2, 0x4000, 0x9f9f9f, 0xffffff, "L16"},
      {D3DFMT_A8L8, 2, 0x4080, 0xbfbfbf, 0x9f9f9f, "A8L8"},
      {D3DFMT_L6V5U5, 2, 0x4308, 0xc33ba0, 0xffffff, "L6V5U5"},
      {D3DFMT_A4L4, 1, 0x4a, 0xd4d4d4, 0xa1a1a1, "A4L4"},
   };
   static const DWORD head[] = {
      0xffff0200, 0x05000051, 0xa00f0000, 0x3f000000, 0x3f000000, 0x3f000000, 0x3f000000, /* def c0, .5 */
      0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000, 0xa00f0800,             /* dcl t0.xy, s0 */
      0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800,                                     /* texld r0, t0, s0 */
      0x04000004, 0x800f0000, 0x80e40000, 0xa0e40000, 0xa0e40000,                         /* mad r0, r0, c0, c0 */
      0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff,                                     /* mov oC0, r0 */
   };
   IDirect3DPixelShader9 *color = NULL, *alpha = NULL;
   DWORD code[ARRAYSIZE(head)];
   begin("signed and 16-bit textures");
   memcpy(code, head, sizeof(code));
   OK(IDirect3DDevice9_CreatePixelShader(dev, code, &color));
   code[19] = 0x80ff0000; /* r0.w */
   OK(IDirect3DDevice9_CreatePixelShader(dev, code, &alpha));
   for (unsigned i = 0; i < ARRAYSIZE(all); i++) {
      IDirect3DTexture9 *t = NULL;
      D3DLOCKED_RECT l;
      if (FAILED(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, all[i].format))) {
         printf("  no %s\n", all[i].name);
         continue;
      }
      OK(IDirect3DDevice9_CreateTexture(dev, 16, 16, 1, 0, all[i].format, D3DPOOL_MANAGED, &t, NULL));
      if (!t) continue;
      OK(IDirect3DTexture9_LockRect(t, 0, &l, NULL, 0));
      for (int y = 0; y < 16; y++)
         for (int x = 0; x < 16; x++) memcpy((BYTE *)l.pBits + y * l.Pitch + x * all[i].bytes, &all[i].texel, all[i].bytes);
      OK(IDirect3DTexture9_UnlockRect(t, 0));
      clear(0);
      OK(IDirect3DDevice9_BeginScene(dev));
      OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
      OK(IDirect3DDevice9_SetPixelShader(dev, color));
      rect(0, 0, 32, 32, 0, 0xffffffff);
      OK(IDirect3DDevice9_SetPixelShader(dev, alpha));
      rect(32, 0, 64, 32, 0, 0xffffffff);
      OK(IDirect3DDevice9_EndScene(dev));
      fetch();
      same(pixel_of(copy, 10, 10), all[i].color, 3, all[i].name, 10, 10);
      same(pixel_of(copy, 40, 10), all[i].alpha, 3, all[i].name, 40, 10);
      OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
      IDirect3DTexture9_Release(t);
   }
   OK(IDirect3DDevice9_SetPixelShader(dev, NULL));
   if (color) IDirect3DPixelShader9_Release(color);
   if (alpha) IDirect3DPixelShader9_Release(alpha);
}

/* What the texel at this distance adds to a pixel */
static double texel_weight(DWORD filter, double d)
{
   const double s = 1 / (2 * .6 * .6), t = d - floor(d);
   d = fabs(d);
   if (filter == D3DTEXF_LINEAR) return d < 1 ? 1 - d : 0;
   if (d >= 2) return 0;
   if (filter == D3DTEXF_PYRAMIDALQUAD) return (2 - d) / 4;
   return exp(-d * d * s) / (exp(-t * t * s) + exp(-(1 + t) * (1 + t) * s) +
                             exp(-(1 - t) * (1 - t) * s) + exp(-(2 - t) * (2 - t) * s));
}

/* One bright texel, 16 pixels wide, seen through the filters that weigh 4x4 texels */
static void filter_checks(void)
{
   static const struct { DWORD filter, min_cap, mag_cap; const char *name; } all[] = {
      {D3DTEXF_LINEAR, D3DPTFILTERCAPS_MINFLINEAR, D3DPTFILTERCAPS_MAGFLINEAR, "linear"},
      {D3DTEXF_PYRAMIDALQUAD, D3DPTFILTERCAPS_MINFPYRAMIDALQUAD, D3DPTFILTERCAPS_MAGFPYRAMIDALQUAD, "pyramidal"},
      {D3DTEXF_GAUSSIANQUAD, D3DPTFILTERCAPS_MINFGAUSSIANQUAD, D3DPTFILTERCAPS_MAGFGAUSSIANQUAD, "Gaussian"},
   };
   IDirect3DTexture9 *t = NULL;
   D3DLOCKED_RECT l;
   D3DCAPS9 caps;
   begin("texture filters");
   OK(IDirect3DDevice9_GetDeviceCaps(dev, &caps));
   OK(IDirect3DDevice9_CreateTexture(dev, 8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL));
   if (!t) return;
   fill(t, 0, 8, 0xff000000, 0xff000000);
   OK(IDirect3DTexture9_LockRect(t, 0, &l, NULL, 0));
   ((DWORD *)((BYTE *)l.pBits + 4 * l.Pitch))[4] = 0xffffffff;
   OK(IDirect3DTexture9_UnlockRect(t, 0));
   for (unsigned i = 0; i < ARRAYSIZE(all); i++) {
      if (!(caps.TextureFilterCaps & all[i].min_cap) || !(caps.TextureFilterCaps & all[i].mag_cap)) {
         printf("  no %s filter\n", all[i].name);
         continue;
      }
      clear(0);
      OK(IDirect3DDevice9_BeginScene(dev));
      OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
      OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, all[i].filter));
      OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, all[i].filter));
      rect(0, 0, 128, 128, 0, 0xffffffff);
      OK(IDirect3DDevice9_EndScene(dev));
      fetch();
      for (int y = 26; y < 124; y += 7)
         for (int x = 26; x < 124; x += 5) {
            const int c = (int)(255 * texel_weight(all[i].filter, (x + .5) / 16 - 4.5) *
                                texel_weight(all[i].filter, (y + .5) / 16 - 4.5) + .5);
            same(pixel_of(copy, x, y), c * 0x010101, 5, all[i].name, x, y);
         }
   }
   OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT));
   OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT));
   OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
   IDirect3DTexture9_Release(t);
}

/* U moves the picture below by half its width. Its color is multiplied by L plus a quarter. */
static void bump_checks(void)
{
   IDirect3DTexture9 *bump = NULL, *picture = NULL;
   const float one = 1, zero = 0, quarter = .25f;
   begin("bump mapping with luminance");
   if (FAILED(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_X8L8V8U8)))
      return;
   OK(IDirect3DDevice9_CreateTexture(dev, 16, 16, 1, 0, D3DFMT_X8L8V8U8, D3DPOOL_MANAGED, &bump, NULL));
   OK(IDirect3DDevice9_CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &picture, NULL));
   if (bump && picture) {
      fill(bump, 0, 16, 0x00800040, 0x00800040);
      fill(picture, 0, 16, 0xffff0000, 0xff00ff00);
      clear(0);
      OK(IDirect3DDevice9_BeginScene(dev));
      OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)bump));
      OK(IDirect3DDevice9_SetTexture(dev, 1, (IDirect3DBaseTexture9 *)picture));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_BUMPENVMAPLUMINANCE));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVMAT00, *(const DWORD *)&one));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVMAT01, *(const DWORD *)&zero));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVMAT10, *(const DWORD *)&zero));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVMAT11, *(const DWORD *)&one));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVLSCALE, *(const DWORD *)&one));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_BUMPENVLOFFSET, *(const DWORD *)&quarter));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLORARG1, D3DTA_TEXTURE));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_TEXCOORDINDEX, 0));
      rect(0, 0, 32, 32, 0, 0xffffffff);
      OK(IDirect3DDevice9_EndScene(dev));
      fetch();
      same(pixel_of(copy, 8, 10), 0x00c000, 3, "left", 8, 10);
      same(pixel_of(copy, 24, 10), 0xc00000, 3, "right", 24, 10);
      OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
      OK(IDirect3DDevice9_SetTexture(dev, 1, NULL));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_TEXCOORDINDEX, 1));
      OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE));
   }
   if (bump) IDirect3DTexture9_Release(bump);
   if (picture) IDirect3DTexture9_Release(picture);
}

/* Reading decodes 188 to 128, writing encodes 128 to 188. */
static void srgb_checks(void)
{
   IDirect3DTexture9 *t = NULL;
   begin("sRGB textures and targets");
   OK(IDirect3DDevice9_CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL));
   if (!t) return;
   fill(t, 0, 16, 0xffbcbcbc, 0xffbcbcbc);
   clear(0);
   OK(IDirect3DDevice9_BeginScene(dev));
   rs(D3DRS_SRGBWRITEENABLE, TRUE);
   rect(0, 0, 32, 32, 0, 0xff808080);
   rs(D3DRS_ALPHABLENDENABLE, TRUE);
   rs(D3DRS_SRCBLEND, D3DBLEND_ONE);
   rs(D3DRS_DESTBLEND, D3DBLEND_ONE);
   rect(0, 0, 16, 32, 0, 0xff404040);
   rs(D3DRS_ALPHABLENDENABLE, FALSE);
   rs(D3DRS_SRGBWRITEENABLE, FALSE);
   OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
   OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
   rect(32, 0, 64, 32, 0, 0xffffffff);
   OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_SRGBTEXTURE, TRUE));
   rect(64, 0, 96, 32, 0, 0xffffffff);
   OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_SRGBTEXTURE, FALSE));
   rect(96, 0, 128, 32, 0, 0xffffffff);
   OK(IDirect3DDevice9_EndScene(dev));
   OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
   IDirect3DTexture9_Release(t);
   fetch();
   is(24, 10, 0xbcbcbc);
   printf("  half plus a quarter: %06lx (e1e1e1 when blended in linear space)\n", pixel_of(copy, 8, 10) & 0xffffff);
   is(40, 10, 0xbcbcbc);
   is(70, 10, 0x808080);
   is(100, 10, 0xbcbcbc);
}

static void draw_checks(void)
{
   begin("clear");
   clear(0xff204060);
   fetch();
   is(0, 0, 0x204060);
   is(SIDE - 1, SIDE - 1, 0x204060);

   OK(IDirect3DDevice9_BeginScene(dev));
   begin("rectangle");
   rect(64, 64, 192, 192, 0, 0xffff8000);
   fetch();
   is(128, 128, 0xff8000);
   is(64, 64, 0xff8000);
   is(191, 191, 0xff8000);
   is(63, 63, 0x204060);
   is(192, 192, 0x204060);

   begin("depth");
   clear(0xff000000);
   rs(D3DRS_ZENABLE, TRUE);
   rect(0, 0, 128, 256, .25f, 0xffff0000);
   rect(0, 0, 256, 256, .75f, 0xff0000ff);
   rs(D3DRS_ZENABLE, FALSE);
   fetch();
   is(40, 100, 0xff0000);
   is(200, 100, 0x0000ff);

   begin("stencil");
   clear(0xff000000);
   rs(D3DRS_STENCILENABLE, TRUE);
   rs(D3DRS_STENCILREF, 1);
   rs(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
   rect(0, 0, 128, 256, 0, 0xff101010);
   rs(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
   rect(0, 0, 256, 128, 0, 0xffffffff);
   rs(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
   rs(D3DRS_STENCILENABLE, FALSE);
   fetch();
   is(60, 60, 0xffffff);
   is(200, 60, 0);
   is(60, 200, 0x101010);

   begin("blending");
   clear(0xff0000ff);
   rs(D3DRS_ALPHABLENDENABLE, TRUE);
   rs(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
   rs(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
   rect(0, 0, 256, 256, 0, 0x80ff0000);
   rs(D3DRS_ALPHABLENDENABLE, FALSE);
   fetch();
   is(100, 100, 0x80007f);

   begin("managed texture with mips");
   IDirect3DTexture9 *tex = NULL;
   OK(IDirect3DDevice9_CreateTexture(dev, 32, 32, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL));
   if (tex) {
      fill(tex, 0, 32, 0xffff0000, 0xff00ff00);
      fill(tex, 1, 16, 0xff00ffff, 0xffffff00);
      OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex));
      IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
      rect(0, 0, 256, 256, 0, 0xffffffff);
      rect(0, 0, 16, 16, 0, 0xffffffff);
      fetch();
      is(60, 100, 0xff0000);
      is(200, 100, 0x00ff00);
      is(3, 8, 0x00ffff);
      is(12, 8, 0xffff00);
      fill(tex, 0, 32, 0xff0000ff, 0xff808080);
      rect(0, 0, 256, 256, 0, 0xffffffff);
      fetch();
      is(60, 100, 0x0000ff);
      is(200, 100, 0x808080);
      OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
      IDirect3DTexture9_Release(tex);
   }

   begin("vertex and index buffers");
   static const Model quad[4] = {{-1, 1, .5f, 0xff00ffff, 0, 0}, {1, 1, .5f, 0xff00ffff, 1, 0},
                                 {-1, -1, .5f, 0xff00ffff, 0, 1}, {1, -1, .5f, 0xff00ffff, 1, 1}};
   static const WORD index[6] = {0, 1, 2, 2, 1, 3};
   IDirect3DVertexBuffer9 *vb = NULL;
   IDirect3DIndexBuffer9 *ib = NULL;
   void *data;
   for (int pass = 0; pass < 2; pass++) {
      const D3DPOOL pool = pass ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT;
      const DWORD usage = pass ? 0 : D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY;
      OK(IDirect3DDevice9_CreateVertexBuffer(dev, sizeof(quad), usage, FVF_MODEL, pool, &vb, NULL));
      OK(IDirect3DDevice9_CreateIndexBuffer(dev, sizeof(index), usage, D3DFMT_INDEX16, pool, &ib, NULL));
      if (!vb || !ib) break;
      OK(IDirect3DVertexBuffer9_Lock(vb, 0, 0, &data, pass ? 0 : D3DLOCK_DISCARD));
      memcpy(data, quad, sizeof(quad));
      OK(IDirect3DVertexBuffer9_Unlock(vb));
      OK(IDirect3DIndexBuffer9_Lock(ib, 0, 0, &data, pass ? 0 : D3DLOCK_DISCARD));
      memcpy(data, index, sizeof(index));
      OK(IDirect3DIndexBuffer9_Unlock(ib));
      clear(0xff000000);
      OK(IDirect3DDevice9_SetFVF(dev, FVF_MODEL));
      OK(IDirect3DDevice9_SetStreamSource(dev, 0, vb, 0, sizeof(Model)));
      OK(IDirect3DDevice9_SetIndices(dev, ib));
      OK(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2));
      fetch();
      is(4, 4, 0x00ffff);
      is(250, 250, 0x00ffff);
      IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0);
      IDirect3DDevice9_SetIndices(dev, NULL);
      IDirect3DVertexBuffer9_Release(vb);
      IDirect3DIndexBuffer9_Release(ib);
   }

   begin("lighting");
   {
      D3DLIGHT9 light = {D3DLIGHT_DIRECTIONAL, {1, 1, 1, 1}};
      D3DMATERIAL9 mat = {{0, 1, 0, 1}};
      light.Direction.z = 1;
      mat.Emissive.r = .5f;
      const float lit[3][6] = {{-1, 3, .5f, 0, 0, -1}, {3, -1, .5f, 0, 0, -1}, {-1, -1, .5f, 0, 0, -1}};
      OK(IDirect3DDevice9_SetLight(dev, 0, &light));
      OK(IDirect3DDevice9_LightEnable(dev, 0, TRUE));
      OK(IDirect3DDevice9_SetMaterial(dev, &mat));
      rs(D3DRS_LIGHTING, TRUE);
      OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZ | D3DFVF_NORMAL));
      OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, lit, sizeof(lit[0])));
      rs(D3DRS_LIGHTING, FALSE);
      fetch();
      is(128, 128, 0x80ff00);
   }

   begin("shaders");
   {
      static const DWORD vs_code[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x03000002, 0xc00f0000,
         0x90e40000, 0xa0e40000, 0x02000001, 0xd00f0000, 0xa0e40001, 0x0000ffff};
      static const DWORD ps_code[] = {0xffff0200, 0x0200001f, 0x80000000, 0x900f0000, 0x03000005, 0x800f0000,
         0x90e40000, 0xa0e40000, 0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};
      const float vc[8] = {1, 0, 0, 0, 1, .5f, 0, 1}, pc[4] = {1, 1, 1, 1};
      IDirect3DVertexShader9 *vs = NULL;
      IDirect3DPixelShader9 *ps = NULL;
      OK(IDirect3DDevice9_CreateVertexShader(dev, vs_code, &vs));
      OK(IDirect3DDevice9_CreatePixelShader(dev, ps_code, &ps));
      OK(IDirect3DDevice9_SetVertexShader(dev, vs));
      OK(IDirect3DDevice9_SetPixelShader(dev, ps));
      OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, vc, 2));
      OK(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, pc, 1));
      OK(IDirect3DDevice9_SetFVF(dev, FVF_MODEL));
      clear(0xff000000);
      OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0])));
      fetch();
      is(200, 128, 0xff8000);
      is(60, 128, 0);
      OK(IDirect3DDevice9_SetVertexShader(dev, NULL));
      OK(IDirect3DDevice9_SetPixelShader(dev, NULL));
      if (vs) IDirect3DVertexShader9_Release(vs);
      if (ps) IDirect3DPixelShader9_Release(ps);
   }

   begin("render to texture and StretchRect");
   {
      IDirect3DTexture9 *rt = NULL;
      IDirect3DSurface9 *s = NULL;
      OK(IDirect3DDevice9_CreateTexture(dev, 128, 128, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt, NULL));
      if (rt) {
         OK(IDirect3DTexture9_GetSurfaceLevel(rt, 0, &s));
         OK(IDirect3DDevice9_SetRenderTarget(dev, 0, s));
         OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0));
         rect(0, 0, 64, 128, 0, 0xffff00ff);
         OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
         OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)rt));
         rect(0, 0, 256, 256, 0, 0xffffffff);
         OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
         fetch();
         is(60, 100, 0xff00ff);
         is(200, 100, 0x00ff00);
         clear(0xff000000);
         OK(IDirect3DDevice9_StretchRect(dev, s, NULL, back, NULL, D3DTEXF_LINEAR));
         fetch();
         is(60, 100, 0xff00ff);
         is(200, 100, 0x00ff00);
         OK(IDirect3DDevice9_ColorFill(dev, s, NULL, 0xff123456));
         const RECT r = {10, 10, 138, 138};
         OK(IDirect3DDevice9_StretchRect(dev, s, NULL, back, &r, D3DTEXF_NONE));
         fetch();
         is(10, 10, 0x123456);
         is(137, 137, 0x123456);
         is(138, 138, 0x00ff00);
         IDirect3DSurface9_Release(s);
         IDirect3DTexture9_Release(rt);
      }
   }

   begin("compressed, cube and volume textures");
   {
      IDirect3DTexture9 *t = NULL;
      D3DLOCKED_RECT l;
      OK(IDirect3DDevice9_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &t, NULL));
      if (t && SUCCEEDED(IDirect3DTexture9_LockRect(t, 0, &l, NULL, 0))) {
         for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            DWORD *block = (DWORD *)((BYTE *)l.pBits + y * l.Pitch) + 2 * x;
            block[0] = 0x07e0f800;
            block[1] = y < 8 ? 0 : 0x55555555;
         }
         IDirect3DTexture9_UnlockRect(t, 0);
         OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
         rect(0, 0, 256, 256, 0, 0xffffffff);
         fetch();
         is(128, 60, 0xff0000);
         is(128, 200, 0x00ff00);
      }
      IDirect3DDevice9_SetTexture(dev, 0, NULL);
      if (t) IDirect3DTexture9_Release(t);

      IDirect3DCubeTexture9 *cube = NULL;
      OK(IDirect3DDevice9_CreateCubeTexture(dev, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, NULL));
      if (cube) {
         for (int face = 0; face < 6; face++) {
            OK(IDirect3DCubeTexture9_LockRect(cube, face, 0, &l, NULL, 0));
            for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++)
               ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = 0xff000000 | 0x202020 * (face + 1);
            OK(IDirect3DCubeTexture9_UnlockRect(cube, face, 0));
         }
         const float d[3][3] = {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}}; /* +Z +Y -X */
         OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)cube));
         OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0)));
         for (int i = 0; i < 3; i++) {
            const float a = (float)(80 * i), v[3][7] = {{a, 0, 0, 1, d[i][0], d[i][1], d[i][2]},
               {a + 160, 0, 0, 1, d[i][0] + .1f, d[i][1], d[i][2]}, {a, 160, 0, 1, d[i][0], d[i][1] + .1f, d[i][2]}};
            OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0])));
         }
         fetch();
         is(20, 20, 0xa0a0a0);
         is(100, 20, 0x606060);
         is(180, 20, 0x404040);
         IDirect3DDevice9_SetTexture(dev, 0, NULL);
         IDirect3DCubeTexture9_Release(cube);
      }

      IDirect3DVolumeTexture9 *vol = NULL;
      D3DLOCKED_BOX b;
      OK(IDirect3DDevice9_CreateVolumeTexture(dev, 8, 8, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &vol, NULL));
      if (vol) {
         OK(IDirect3DVolumeTexture9_LockBox(vol, 0, &b, NULL, 0));
         for (int z = 0; z < 4; z++) for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++)
            ((DWORD *)((BYTE *)b.pBits + z * b.SlicePitch + y * b.RowPitch))[x] = 0xff000000 | 0x40 * z;
         OK(IDirect3DVolumeTexture9_UnlockBox(vol, 0));
         OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)vol));
         const float v[3][7] = {{0, 0, 0, 1, 0, 0, .6f}, {160, 0, 0, 1, 1, 0, .6f}, {0, 160, 0, 1, 0, 1, .6f}};
         OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0)));
         OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0])));
         fetch();
         is(20, 20, 0x000080);
         IDirect3DDevice9_SetTexture(dev, 0, NULL);
         IDirect3DVolumeTexture9_Release(vol);
      }
   }

   begin("state block and event query");
   {
      IDirect3DStateBlock9 *sb = NULL;
      IDirect3DQuery9 *q = NULL;
      BOOL done = FALSE;
      DWORD v = 0;
      OK(IDirect3DDevice9_CreateStateBlock(dev, D3DSBT_ALL, &sb));
      rs(D3DRS_COLORWRITEENABLE, 0);
      if (sb) {
         OK(IDirect3DStateBlock9_Apply(sb));
         IDirect3DStateBlock9_Release(sb);
      }
      OK(IDirect3DDevice9_GetRenderState(dev, D3DRS_COLORWRITEENABLE, &v));
      expect(v == 15, "color writes %lx", v);
      rect(0, 0, 256, 256, 0, 0xff445566);
      fetch();
      is(9, 9, 0x445566);
      OK(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &q));
      if (q) {
         OK(IDirect3DQuery9_Issue(q, D3DISSUE_END));
         const DWORD start = GetTickCount();
         HRESULT hr;
         while ((hr = IDirect3DQuery9_GetData(q, &done, sizeof(done), D3DGETDATA_FLUSH)) == S_FALSE &&
                GetTickCount() - start < 3000) Sleep(1);
         expect(hr == S_OK && done, "query %08lx", hr);
         IDirect3DQuery9_Release(q);
      }
   }
   OK(IDirect3DDevice9_EndScene(dev));
}

/* The driver tiles render targets and depth buffers. Every kind of access has to find the
 * same pixels, so each step also runs on a plain array and all of it is compared.
 */
enum { TW = 300, TH = 200 };
static DWORD model[TH][TW];

static void model_rect(RECT r, DWORD c)
{
   for (int y = r.top; y < r.bottom; y++)
      for (int x = r.left; x < r.right; x++) model[y][x] = c;
}

static void model_compare(IDirect3DSurface9 *s, IDirect3DSurface9 *memory, const char *what)
{
   D3DLOCKED_RECT l;
   int wrong = 0, wx = 0, wy = 0;
   DWORD got = 0;
   if (memory) OK(IDirect3DDevice9_GetRenderTargetData(dev, s, memory));
   HRESULT hr = IDirect3DSurface9_LockRect(memory ? memory : s, &l, NULL, D3DLOCK_READONLY);
   expect(SUCCEEDED(hr), "lock for %s: %08lx", what, hr);
   if (FAILED(hr)) return;
   for (int y = 0; y < TH; y++)
      for (int x = 0; x < TW; x++) {
         const DWORD v = ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x];
         int ok = 1;
         for (int b = 0; b < 24; b += 8) ok = ok && abs((int)(v >> b & 255) - (int)(model[y][x] >> b & 255)) <= 1;
         if (!ok && !wrong++) got = v, wx = x, wy = y;
      }
   IDirect3DSurface9_UnlockRect(memory ? memory : s);
   expect(!wrong, "%s: %d pixels are wrong, the first at %d,%d is %06lx instead of %06lx", what, wrong,
          wx, wy, got & 0xffffff, model[wy][wx] & 0xffffff);
}

static void tile_checks(void)
{
   IDirect3DTexture9 *tex[2] = {NULL};
   IDirect3DSurface9 *s[2] = {NULL}, *depth = NULL, *old_depth = NULL, *memory = NULL, *source = NULL, *lockable = NULL;
   D3DLOCKED_RECT l;
   begin("tiled surfaces");
   IDirect3DDevice9_GetDepthStencilSurface(dev, &old_depth);
   for (int i = 0; i < 2; i++) {
      OK(IDirect3DDevice9_CreateTexture(dev, TW, TH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex[i], NULL));
      if (!tex[i]) return;
      OK(IDirect3DTexture9_GetSurfaceLevel(tex[i], 0, &s[i]));
   }
   OK(IDirect3DDevice9_CreateDepthStencilSurface(dev, TW, TH, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, NULL));
   OK(IDirect3DDevice9_CreateRenderTarget(dev, TW, TH, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE, &lockable, NULL));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, TW, TH, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &memory, NULL));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, TW, TH, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &source, NULL));
   if (!depth || !lockable || !memory || !source) return;

   /* Written by the CPU: every pixel is different. */
   OK(IDirect3DSurface9_LockRect(source, &l, NULL, 0));
   for (int y = 0; y < TH; y++)
      for (int x = 0; x < TW; x++)
         ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = model[y][x] =
            0xff000000 | (x & 255) << 16 | y << 8 | (x >> 8) << 7 | ((x ^ y) & 63);
   IDirect3DSurface9_UnlockRect(source);
   OK(IDirect3DDevice9_UpdateSurface(dev, source, NULL, s[0], NULL));
   model_compare(s[0], memory, "upload");

   /* Copied and read again as a texture */
   OK(IDirect3DDevice9_StretchRect(dev, s[0], NULL, lockable, NULL, D3DTEXF_NONE));
   model_compare(lockable, NULL, "copy to a lockable target");
   defaults();
   rs(D3DRS_ALPHABLENDENABLE, FALSE);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
   IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
   IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, NULL));
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, s[1]));
   OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex[0]));
   rect(0, 0, TW, TH, 0, ~0u);
   OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
   model_compare(s[1], memory, "drawn as a texture");

   /* Parts of it, across the borders of the tiles */
   const RECT fill = {120, 5, 133, 91}, from = {3, 10, 140, 50};
   const POINT to = {101, 131};
   OK(IDirect3DDevice9_ColorFill(dev, s[1], &fill, 0xff123456));
   model_rect(fill, 0xff123456);
   OK(IDirect3DDevice9_UpdateSurface(dev, source, &from, s[1], &to));
   OK(IDirect3DSurface9_LockRect(source, &l, NULL, D3DLOCK_READONLY));
   for (int y = from.top; y < from.bottom; y++)
      memcpy(&model[to.y + y - from.top][to.x], (DWORD *)((BYTE *)l.pBits + y * l.Pitch) + from.left,
             (from.right - from.left) * 4);
   IDirect3DSurface9_UnlockRect(source);
   const D3DRECT parts[2] = {{0, 7, 129, 9}, {255, 100, 300, 200}};
   OK(IDirect3DDevice9_Clear(dev, 2, parts, D3DCLEAR_TARGET, 0xff00ff80, 1, 0));
   for (int i = 0; i < 2; i++)
      model_rect((RECT){parts[i].x1, parts[i].y1, parts[i].x2, parts[i].y2}, 0xff00ff80);
   model_compare(s[1], memory, "partial writes");

   /* Depth and stencil. An early depth test must not write what the alpha test drops. */
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, depth));
   for (int round = 0; round < 2; round++) {
      const RECT all = {0, 0, TW, TH}, near_part = {17, 11, 141, 77}, middle = {30, 20, 280, 180},
                 dropped = {150, 30, 250, 150}, behind = {10, 60, 290, 160}, marked = {33, 90, 270, 99};
      clear(0xff202020);
      model_rect(all, 0xff202020);
      /* Rectangles outside the viewport do nothing. */
      D3DVIEWPORT9 whole, view = {0, 0, 200, 100, 0, 1};
      const D3DRECT z = {17, 11, 141, 77}, st = {33, 90, 270, 99}, out = {210, 110, 290, 190};
      OK(IDirect3DDevice9_GetViewport(dev, &whole));
      OK(IDirect3DDevice9_SetViewport(dev, &view));
      OK(IDirect3DDevice9_Clear(dev, 1, &out, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xffff0000, 0, 5));
      OK(IDirect3DDevice9_SetViewport(dev, &whole));
      OK(IDirect3DDevice9_Clear(dev, 1, &z, D3DCLEAR_ZBUFFER, 0, 0, 0));
      OK(IDirect3DDevice9_Clear(dev, 1, &st, D3DCLEAR_STENCIL, 0, 0, 5));
      rs(D3DRS_ZENABLE, TRUE);
      rs(D3DRS_ZWRITEENABLE, TRUE);
      rs(D3DRS_ZFUNC, D3DCMP_LESS);
      rs(D3DRS_ALPHATESTENABLE, TRUE);
      rs(D3DRS_ALPHAREF, 128);
      rs(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
      rect(dropped.left, dropped.top, dropped.right, dropped.bottom, .1f, 0x00ff0000);
      rect(middle.left, middle.top, middle.right, middle.bottom, .5f, 0xff4080c0);
      rs(D3DRS_ALPHATESTENABLE, FALSE);
      rect(behind.left, behind.top, behind.right, behind.bottom, .7f, 0xffc08040);
      model_rect(behind, 0xffc08040);
      model_rect(middle, 0xff4080c0);
      model_rect(near_part, 0xff202020);
      rs(D3DRS_ZENABLE, FALSE);
      rs(D3DRS_STENCILENABLE, TRUE);
      rs(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
      rs(D3DRS_STENCILREF, 5);
      rs(D3DRS_STENCILMASK, 255);
      rect(0, 0, TW, TH, 0, 0xffeeddcc);
      rs(D3DRS_STENCILENABLE, FALSE);
      model_rect(marked, 0xffeeddcc);
      model_compare(s[1], memory, round ? "depth and stencil again" : "depth and stencil");
   }

   defaults();
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, old_depth));
   if (old_depth) IDirect3DSurface9_Release(old_depth);
   for (int i = 0; i < 2; i++) IDirect3DSurface9_Release(s[i]), IDirect3DTexture9_Release(tex[i]);
   IDirect3DSurface9_Release(depth);
   IDirect3DSurface9_Release(lockable);
   IDirect3DSurface9_Release(memory);
   IDirect3DSurface9_Release(source);
}

/* The driver clears tiled buffers with the 3D engine and must not need the program's shader for
 * that. Only 3DMark 99 is known to clear at a moment when none is set: the runtime passes on
 * SetPixelShader(NULL) with the next draw, so this test comes close but passed before the fix too. */
static void deleted_shader_checks(void)
{
   static const DWORD code[] = {0xffff0200, 0x02000001, 0x800f0800, 0xa0e40000, 0x0000ffff}; /* mov oC0, c0 */
   const float blue[4] = {0, 0, 1, 1};
   const RECT part = {0, 0, SIDE, SIDE};
   const D3DVIEWPORT9 all = {0, 0, 800, 600, 0, 1}, normal = {0, 0, SIDE, SIDE, 0, 1};
   begin("clear after the shader is deleted");
   IDirect3DPixelShader9 *ps = NULL;
   IDirect3DSurface9 *source = NULL, *target = NULL, *depth = NULL, *old = NULL;
   OK(IDirect3DDevice9_CreatePixelShader(dev, code, &ps));
   OK(IDirect3DDevice9_CreateRenderTarget(dev, 64, 64, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &source, NULL));
   OK(IDirect3DDevice9_CreateRenderTarget(dev, 800, 600, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
   OK(IDirect3DDevice9_CreateDepthStencilSurface(dev, 800, 600, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, NULL));
   OK(IDirect3DDevice9_GetDepthStencilSurface(dev, &old));
   if (!ps || !source || !target || !depth || !old) return;
   OK(IDirect3DDevice9_ColorFill(dev, source, NULL, 0xff804020));
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, depth));
   OK(IDirect3DDevice9_SetViewport(dev, &all));
   defaults();
   clear(0);
   OK(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, blue, 1));
   OK(IDirect3DDevice9_SetPixelShader(dev, ps));
   OK(IDirect3DDevice9_BeginScene(dev));
   rect(0, 0, 128, 128, .5f, 0xffffffff);
   OK(IDirect3DDevice9_EndScene(dev));
   OK(IDirect3DDevice9_StretchRect(dev, target, &part, back, NULL, D3DTEXF_NONE));
   fetch();
   is(20, 20, 0x0000ff);
   OK(IDirect3DDevice9_SetPixelShader(dev, NULL));
   IDirect3DPixelShader9_Release(ps);
   OK(IDirect3DDevice9_StretchRect(dev, source, NULL, target, NULL, D3DTEXF_LINEAR));
   OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_ZBUFFER, 0, .5f, 0));
   rs(D3DRS_ZENABLE, TRUE);
   rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
   OK(IDirect3DDevice9_BeginScene(dev));
   rect(0, 0, 128, 128, .25f, 0xff00ff00);
   rect(128, 128, 256, 256, .75f, 0xffff0000);
   OK(IDirect3DDevice9_EndScene(dev));
   OK(IDirect3DDevice9_StretchRect(dev, target, &part, back, NULL, D3DTEXF_NONE));
   fetch();
   is(20, 20, 0x00ff00);
   is(200, 200, 0x804020);
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, old));
   OK(IDirect3DDevice9_SetViewport(dev, &normal));
   IDirect3DSurface9_Release(old);
   IDirect3DSurface9_Release(depth);
   IDirect3DSurface9_Release(target);
   IDirect3DSurface9_Release(source);
}

/* The registers of a vertex shader may leave some out, as those of the desktop compositor do. */
static void input_checks(void)
{
   static const DWORD vs_code[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, /* dcl_position v0 */
      0x0200001f, 0x80020005, 0x900f0002, 0x0200001f, 0x80050005, 0x900f0005, /* dcl_texcoord2 v2, dcl_texcoord5 v5 */
      0x02000001, 0xc00f0000, 0x90e40000, 0x02000001, 0xe00f0001, 0x90e40002, /* mov oPos, v0; mov oT1, v2 */
      0x02000001, 0xe00f0003, 0x90e40005, 0x0000ffff}; /* mov oT3, v5 */
   static const DWORD ps_code[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb00f0001, 0x0200001f, 0x80000000, 0xb00f0003,
      0x02000001, 0x800f0000, 0xb0e40001, 0x03000002, 0x800f0000, 0x80e40000, 0xb0e40003, /* t1 + t3 */
      0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};
   static const D3DVERTEXELEMENT9 elements[] = {
      {0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0}, {0, 16, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 1},
      {0, 32, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 2}, {0, 48, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_TEXCOORD, 5},
      D3DDECL_END()};
   static const struct { float position[4], unused[4], color[4]; DWORD other; } v[3] = {
      {{-1, 1, .5f, 1}, {1, 1, 1, 1}, {1, .4f, 0, 1}, 0xff000099}, {{3, 1, .5f, 1}, {1, 1, 1, 1}, {1, .4f, 0, 1}, 0xff000099},
      {{-1, -3, .5f, 1}, {1, 1, 1, 1}, {1, .4f, 0, 1}, 0xff000099}};
   begin("vertex shader inputs with gaps");
   IDirect3DVertexShader9 *vs = NULL;
   IDirect3DPixelShader9 *ps = NULL;
   IDirect3DVertexDeclaration9 *declaration = NULL;
   OK(IDirect3DDevice9_CreateVertexShader(dev, vs_code, &vs));
   OK(IDirect3DDevice9_CreatePixelShader(dev, ps_code, &ps));
   OK(IDirect3DDevice9_CreateVertexDeclaration(dev, elements, &declaration));
   if (!vs || !ps || !declaration) return;
   clear(0);
   OK(IDirect3DDevice9_BeginScene(dev));
   OK(IDirect3DDevice9_SetVertexDeclaration(dev, declaration));
   OK(IDirect3DDevice9_SetVertexShader(dev, vs));
   OK(IDirect3DDevice9_SetPixelShader(dev, ps));
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0])));
   OK(IDirect3DDevice9_SetVertexShader(dev, NULL));
   OK(IDirect3DDevice9_SetPixelShader(dev, NULL));
   rect(0, 0, 50, 50, .5f, 0xff00ff00);
   OK(IDirect3DDevice9_EndScene(dev));
   fetch();
   is(200, 200, 0xff6699);
   is(20, 20, 0x00ff00);
   IDirect3DVertexDeclaration9_Release(declaration);
   IDirect3DPixelShader9_Release(ps);
   IDirect3DVertexShader9_Release(vs);
}

static unsigned random_below(unsigned n)
{
   static unsigned seed = 1;
   seed = seed * 1664525 + 1013904223;
   return (seed >> 8) % n;
}

/* Fills dynamic buffers piece by piece, in all the ways that programs use, and draws from the pieces.
 * Every piece covers a few cells of the picture with one of 16 colors. Some programs lock a large
 * buffer as a whole for a few indices, and set D3DLOCK_DISCARD together with D3DLOCK_NOOVERWRITE.
 * The driver only sends the GPU what a draw needs of it, so nothing may be missing or outdated. */
static void stream_checks(void)
{
   enum { CELL = 8, ACROSS = SIDE / CELL, CELLS = ACROSS * ACROSS, COLORS = 16, NOTHING = 0xffff };
   static const WORD corner[6] = {0, 1, 2, 2, 1, 3};
   static Screen quads[CELLS * COLORS * 4];
   static unsigned short model[CELLS];
   begin("dynamic buffers");
   for (unsigned i = 0; i < CELLS * COLORS * 4; i++) {
      const unsigned cell = i / 4 % CELLS, color = i / 4 / CELLS;
      quads[i] = (Screen){.x = (cell % ACROSS + (i & 1)) * CELL - 0.5f, .y = (cell / ACROSS + (i >> 1 & 1)) * CELL - 0.5f,
                          .z = 0.5f, .w = 1, .color = 0xff000000 | color * 16 << 16 | (255 - color * 16) << 8 | (color & 3) * 80};
   }
   IDirect3DVertexBuffer9 *fixed;
   void *data;
   OK(IDirect3DDevice9_CreateVertexBuffer(dev, sizeof(quads), D3DUSAGE_WRITEONLY, FVF_SCREEN, D3DPOOL_MANAGED, &fixed, NULL));
   OK(IDirect3DVertexBuffer9_Lock(fixed, 0, 0, &data, 0));
   memcpy(data, quads, sizeof(quads));
   IDirect3DVertexBuffer9_Unlock(fixed);
   defaults();
   rs(D3DRS_ZENABLE, FALSE);
   OK(IDirect3DDevice9_SetFVF(dev, FVF_SCREEN));
   OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
   OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));

   for (unsigned kind = 0; kind < 4; kind++) {
      const int indices = kind < 2;
      const unsigned piece = indices ? 6 * sizeof(WORD) : 6 * sizeof(Screen); /* Bytes of a cell */
      const unsigned room = (kind & 1 ? 32 * 1024 : 4 * 1024 * 1024) / piece;
      unsigned short *written = malloc(room * sizeof(*written)); /* Cell and color, or NOTHING */
      IDirect3DVertexBuffer9 *vb = NULL;
      IDirect3DIndexBuffer9 *ib = NULL;
      unsigned next = 0, last = 0, wrong = 0;
      if (indices) {
         OK(IDirect3DDevice9_CreateIndexBuffer(dev, room * piece, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                               D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, NULL));
         OK(IDirect3DDevice9_SetIndices(dev, ib));
      } else
         OK(IDirect3DDevice9_CreateVertexBuffer(dev, room * piece, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                                FVF_SCREEN, D3DPOOL_DEFAULT, &vb, NULL));
      OK(IDirect3DDevice9_SetStreamSource(dev, 0, indices ? fixed : vb, 0, sizeof(Screen)));
      memset(written, 0xff, room * sizeof(*written));
      for (unsigned frame = 0; frame < 24 && wrong < 3; frame++) {
         clear(0);
         memset(model, 0xff, sizeof(model));
         OK(IDirect3DDevice9_BeginScene(dev));
         for (unsigned draw = 0; draw < 150; draw++) {
            unsigned n = 1 + random_below(12), at = last;
            /* Most draws add something. The others repeat what is there, in front of or behind the last piece. */
            const unsigned way = random_below(8);
            if (way < 6) {
               at = way == 5 ? random_below(room - n) : next;
               DWORD flags = way < 3 ? D3DLOCK_NOOVERWRITE | D3DLOCK_DISCARD : way < 5 ? D3DLOCK_NOOVERWRITE : 0;
               if (at + n > room || !random_below(10)) {
                  flags = D3DLOCK_DISCARD;
                  at = random_below(2) ? 0 : random_below(room - n);
               }
               /* After D3DLOCK_DISCARD, the earlier pieces are gone, even if this driver still has them. */
               if (flags & D3DLOCK_DISCARD) memset(written, 0xff, room * sizeof(*written));
               const int all = way & 1 || flags == D3DLOCK_DISCARD;
               const unsigned offset = all ? 0 : at * piece, bytes = all ? 0 : n * piece;
               const HRESULT hr = indices ? IDirect3DIndexBuffer9_Lock(ib, offset, bytes, &data, flags)
                                          : IDirect3DVertexBuffer9_Lock(vb, offset, bytes, &data, flags);
               if (FAILED(hr)) { OK(hr); break; }
               unsigned char *to = (unsigned char *)data + (all ? at * piece : 0);
               const unsigned color = random_below(COLORS);
               for (unsigned i = 0; i < n; i++) {
                  const unsigned quad = color * CELLS + random_below(CELLS);
                  written[at + i] = (unsigned short)quad;
                  for (unsigned k = 0; k < 6; k++)
                     if (indices) ((WORD *)to)[i * 6 + k] = (WORD)(quad * 4 + corner[k]);
                     else ((Screen *)to)[i * 6 + k] = quads[quad * 4 + corner[k]];
               }
               if (indices) IDirect3DIndexBuffer9_Unlock(ib);
               else IDirect3DVertexBuffer9_Unlock(vb);
               last = at;
               next = at + n;
            } else if (way == 7)
               for (unsigned tries = 0; tries < 50; tries++) {
                  const unsigned look = random_below(room);
                  if (written[look] != NOTHING) { at = look; break; }
               }
            for (unsigned i = 0; i < n; i++)
               if (at + i >= room || written[at + i] == NOTHING) n = i;
            if (!n) continue;
            for (unsigned i = 0; i < n; i++) model[written[at + i] % CELLS] = written[at + i] / CELLS;
            const HRESULT hr = indices ? IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, CELLS * COLORS * 4, at * 6, n * 2)
                                       : IDirect3DDevice9_DrawPrimitive(dev, D3DPT_TRIANGLELIST, at * 6, n * 2);
            if (FAILED(hr)) OK(hr);
         }
         OK(IDirect3DDevice9_EndScene(dev));
         fetch();
         unsigned bad = 0, where = 0;
         for (unsigned i = 0; i < CELLS; i++) {
            const DWORD want = model[i] == NOTHING ? 0 : quads[(model[i] * CELLS + i) * 4].color & 0xffffff;
            if ((pixel_of(copy, i % ACROSS * CELL + 4, i / ACROSS * CELL + 4) & 0xffffff) != want && !bad++) where = i;
         }
         expect(!bad, "%s buffer of %u KB, frame %u: %u wrong cells, the first one is %u", indices ? "index" : "vertex",
                room * piece / 1024, frame, bad, where);
         wrong += bad != 0;
      }
      IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0);
      IDirect3DDevice9_SetIndices(dev, NULL);
      if (vb) IDirect3DVertexBuffer9_Release(vb);
      if (ib) IDirect3DIndexBuffer9_Release(ib);
      free(written);
   }
   IDirect3DVertexBuffer9_Release(fixed);
}

static void pump(void)
{
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

static void present_checks(void)
{
   begin("present");
   static const DWORD colors[3] = {0xffff0000, 0xff00ff00, 0xff336699};
   for (int i = 0; i < 3; i++) {
      clear(colors[i]);
      OK(IDirect3DDevice9_BeginScene(dev));
      rect(100, 100, 150, 150, 0, 0xffffffff);
      OK(IDirect3DDevice9_EndScene(dev));
      OK(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL));
      pump();
      Sleep(100);
      POINT p = {20, 20};
      ClientToScreen(window, &p);
      HDC screen = GetDC(NULL);
      const COLORREF a = GetPixel(screen, p.x, p.y), b = GetPixel(screen, p.x + 100, p.y + 100);
      ReleaseDC(NULL, screen);
      same(RGB(GetBValue(a), GetGValue(a), GetRValue(a)), colors[i] & 0xffffff, 3, "screen", p.x, p.y);
      same(b, 0xffffff, 3, "screen", p.x + 100, p.y + 100);
   }
}

static void speed(void)
{
   begin("speed");
   enum { GRID = 100 };
   static Model v[GRID * GRID];
   static WORD index[(GRID - 1) * (GRID - 1) * 6];
   IDirect3DVertexBuffer9 *vb;
   IDirect3DIndexBuffer9 *ib;
   void *data;
   int n = 0;
   for (int y = 0; y < GRID; y++) for (int x = 0; x < GRID; x++)
      v[y * GRID + x] = (Model){x / 50.0f - 1, y / 50.0f - 1, .5f, 0xff000000 | (x * 2) << 16 | (y * 2) << 8, 0, 0};
   for (int y = 0; y < GRID - 1; y++) for (int x = 0; x < GRID - 1; x++) {
      const WORD i = y * GRID + x;
      const WORD q[6] = {i, i + 1, i + GRID, i + GRID, i + 1, i + GRID + 1};
      memcpy(&index[n], q, sizeof(q));
      n += 6;
   }
   if (FAILED(IDirect3DDevice9_CreateVertexBuffer(dev, sizeof(v), 0, FVF_MODEL, D3DPOOL_MANAGED, &vb, NULL)) ||
       FAILED(IDirect3DDevice9_CreateIndexBuffer(dev, sizeof(index), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, NULL))) {
      expect(0, "buffers");
      return;
   }
   IDirect3DVertexBuffer9_Lock(vb, 0, 0, &data, 0);
   memcpy(data, v, sizeof(v));
   IDirect3DVertexBuffer9_Unlock(vb);
   IDirect3DIndexBuffer9_Lock(ib, 0, 0, &data, 0);
   memcpy(data, index, sizeof(index));
   IDirect3DIndexBuffer9_Unlock(ib);
   IDirect3DDevice9_SetFVF(dev, FVF_MODEL);
   IDirect3DDevice9_SetStreamSource(dev, 0, vb, 0, sizeof(Model));
   IDirect3DDevice9_SetIndices(dev, ib);
   const DWORD start = GetTickCount();
   int frames = 0;
   while (GetTickCount() - start < 4000) {
      clear(0xff000000);
      IDirect3DDevice9_BeginScene(dev);
      IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, GRID * GRID, 0, n / 3);
      IDirect3DDevice9_EndScene(dev);
      if (FAILED(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL))) break;
      frames++;
      pump();
   }
   printf("  %d triangles: %.0f frames per second\n", n / 3, frames * 1000.0 / (GetTickCount() - start));
   IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0);
   IDirect3DDevice9_SetIndices(dev, NULL);
   IDirect3DVertexBuffer9_Release(vb);
   IDirect3DIndexBuffer9_Release(ib);
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
   char name[MAX_PATH] = "";
   HMODULE m = NULL;
   void *at = e->ExceptionRecord->ExceptionAddress;
#ifdef _WIN64
   void **frame = (void **)e->ContextRecord->Rbp;
#else
   void **frame = (void **)e->ContextRecord->Ebp;
#endif
   printf("CRASH %08lx in \"%s\"\n", e->ExceptionRecord->ExceptionCode, step);
   for (int i = 0; i < 12 && at; i++) {
      m = NULL;
      GetModuleHandleExA(6, (LPCSTR)at, &m);
      if (m) GetModuleFileNameA(m, name, sizeof(name));
      printf("  %s+%lx\n", m ? strrchr(name, '\\') + 1 : "?", (unsigned long)((BYTE *)at - (BYTE *)m));
      if (IsBadReadPtr(frame, 8)) break;
      at = frame[1];
      frame = (void **)frame[0];
   }
   fflush(stdout);
   ExitProcess(3);
}

static DWORD WINAPI watchdog(void *unused)
{
   Sleep(45000);
   printf("TIMEOUT in \"%s\"\n", step);
   fflush(stdout);
   ExitProcess(4);
}

int main(int argc, char **argv)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* No crash dialog to close by hand */
   SetUnhandledExceptionFilter(crashed);
   CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
   d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (!d3d) return printf("no Direct3D 9\n"), 2;
   step = "caps";
   print_caps();
   if (argc > 1) return failures != 0;
   WNDCLASSA wc = {0};
   wc.lpfnWndProc = DefWindowProcA;
   wc.hInstance = GetModuleHandleA(NULL);
   wc.lpszClassName = "d3d9-check";
   RegisterClassA(&wc);
   RECT r = {0, 0, SIDE, SIDE};
   AdjustWindowRect(&r, WS_CAPTION, FALSE);
   window = CreateWindowExA(WS_EX_TOPMOST, "d3d9-check", "d3d9-check", WS_CAPTION, 60, 60,
                            r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
   /* Aero fades new windows in, which changes the colors that the present checks read. */
   HRESULT (WINAPI *set_attribute)(HWND, DWORD, const void *, DWORD) =
      (void *)GetProcAddress(LoadLibraryA("dwmapi.dll"), "DwmSetWindowAttribute");
   const BOOL no_transitions = TRUE;
   if (set_attribute) set_attribute(window, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &no_transitions, sizeof(no_transitions));
   ShowWindow(window, SW_SHOW);
   pump();
   begin("create device");
   if (SUCCEEDED(open_device())) {
      draw_checks();
      deleted_shader_checks();
      defaults();
      input_checks();
      defaults();
      format_checks();
      defaults();
      filter_checks();
      defaults();
      bump_checks();
      defaults();
      srgb_checks();
      defaults();
      tile_checks();
      defaults();
      stream_checks();
      defaults();
      present_checks();
      speed();
      begin("reset");
      if (SUCCEEDED(open_device())) {
         draw_checks();
         present_checks();
      }
      IDirect3DSurface9_Release(back);
      IDirect3DSurface9_Release(copy);
      begin("release");
      const ULONG left = IDirect3DDevice9_Release(dev);
      expect(!left, "%lu references left", left);
   }
   IDirect3D9_Release(d3d);
   printf("%d checks, %d failures\n", checks, failures);
   return failures != 0;
}
