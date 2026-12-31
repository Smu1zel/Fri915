/* MS-PL. Tests the parts of Direct3D 9 that need Gen 4 or later: shader model 3.0, several render
 * targets, instancing, occlusion and time queries, floating-point formats, shadow maps, and ATI1/ATI2 textures.
 * Each test draws a picture, reads it back, and compares it with the expected colors.
 * The shaders are in sm3-shaders.hlsl. Run sm3-shaders.ps1 after changing them.
 * Build: gcc -O2 -Wall -static sm3-check.c -o sm3-check.exe -ld3d9 -lgdi32 */
#define COBJMACROS
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>
#include "sm3-shaders.h"

enum { SIDE = 256 };
#define FOURCC(name) ((D3DFORMAT)MAKEFOURCC((name)[0], (name)[1], (name)[2], (name)[3]))

static IDirect3D9 *d3d;
static IDirect3DDevice9 *dev;
static IDirect3DSurface9 *back, *copy;
static IDirect3DVertexDeclaration9 *plain;
static int failures, checks;
static const char *step = "start";

typedef struct { float x, y, z; DWORD color; float u, v; } Vertex;

static void expect(int ok, const char *format, ...)
{
   checks++;
   if (ok) return;
   failures++;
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

/* What the current picture shows at a place */
static void fetch(void) { OK(IDirect3DDevice9_GetRenderTargetData(dev, back, copy)); }
static void is(int x, int y, DWORD want)
{
   D3DLOCKED_RECT l;
   if (FAILED(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY))) {
      expect(0, "lock");
      return;
   }
   const DWORD got = *(DWORD *)((BYTE *)l.pBits + y * l.Pitch + x * 4);
   IDirect3DSurface9_UnlockRect(copy);
   int ok = 1;
   for (int s = 0; s < 24; s += 8) ok = ok && abs((int)(got >> s & 255) - (int)(want >> s & 255)) <= 2;
   expect(ok, "%d,%d is %06lx instead of %06lx", x, y, got & 0xffffff, want);
}

static void rs(D3DRENDERSTATETYPE s, DWORD v) { OK(IDirect3DDevice9_SetRenderState(dev, s, v)); }
static void ss(DWORD n, D3DSAMPLERSTATETYPE s, DWORD v) { OK(IDirect3DDevice9_SetSamplerState(dev, n, s, v)); }
static void clear(DWORD color) { OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, color, 1, 0)); }

/* Pixels of a target of this size are the unit of vs_plain and the others. */
static void size(float w, float h)
{
   const float c[4] = {2 / w, -2 / h, -1 - 1 / w, 1 + 1 / h};
   OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, c, 1));
}

static void rect(float x0, float y0, float x1, float y1, float z, DWORD c)
{
   const Vertex v[4] = {{x0, y0, z, c, 0, 0}, {x1, y0, z, c, 1, 0}, {x0, y1, z, c, 0, 1}, {x1, y1, z, c, 1, 1}};
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
}

/* Shaders stay until the device goes. */
static IDirect3DVertexShader9 *vs(const DWORD *code)
{
   IDirect3DVertexShader9 *s = NULL;
   OK(IDirect3DDevice9_CreateVertexShader(dev, code, &s));
   OK(IDirect3DDevice9_SetVertexShader(dev, s));
   if (s) IDirect3DVertexShader9_Release(s);
   return s;
}
static IDirect3DPixelShader9 *ps(const DWORD *code)
{
   IDirect3DPixelShader9 *s = NULL;
   OK(IDirect3DDevice9_CreatePixelShader(dev, code, &s));
   OK(IDirect3DDevice9_SetPixelShader(dev, s));
   if (s) IDirect3DPixelShader9_Release(s);
   return s;
}
static void ps_constant(float x, float y, float z, float w)
{
   const float c[4] = {x, y, z, w};
   OK(IDirect3DDevice9_SetPixelShaderConstantF(dev, 1, c, 1));
}

static void defaults(void)
{
   for (DWORD i = 1; i < 4; i++) IDirect3DDevice9_SetRenderTarget(dev, i, NULL);
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, NULL));
   OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
   OK(IDirect3DDevice9_SetTexture(dev, D3DVERTEXTEXTURESAMPLER0, NULL));
   OK(IDirect3DDevice9_SetVertexDeclaration(dev, plain));
   rs(D3DRS_CULLMODE, D3DCULL_NONE);
   rs(D3DRS_LIGHTING, FALSE);
   rs(D3DRS_ZENABLE, FALSE);
   rs(D3DRS_ALPHABLENDENABLE, FALSE);
   const D3DSAMPLERSTATETYPE filter[3] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER};
   for (int i = 0; i < 3; i++) ss(0, filter[i], i < 2 ? D3DTEXF_POINT : D3DTEXF_NONE);
   ss(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
   ss(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
   size(SIDE, SIDE);
   vs(vs_plain);
   ps(ps_color);
   ps_constant(1, 1, 1, 1);
}

static BOOL has(DWORD usage, D3DRESOURCETYPE type, D3DFORMAT f)
{
   return IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, usage, type, f) == D3D_OK;
}

/* Returns whether the rest makes sense */
static BOOL caps(void)
{
   D3DCAPS9 c;
   begin("caps");
   OK(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &c));
   printf("  vs %lx ps %lx, %lu and %lu instructions, %lu targets\n", c.VertexShaderVersion & 0xffff, c.PixelShaderVersion & 0xffff,
          c.MaxVertexShader30InstructionSlots, c.MaxPixelShader30InstructionSlots, c.NumSimultaneousRTs);
   expect(c.VertexShaderVersion >= D3DVS_VERSION(3, 0) && c.PixelShaderVersion >= D3DPS_VERSION(3, 0), "no shader model 3.0");
   expect(c.NumSimultaneousRTs == 4, "%lu render targets", c.NumSimultaneousRTs);
   expect(c.PrimitiveMiscCaps & D3DPMISCCAPS_INDEPENDENTWRITEMASKS, "write masks");
   expect(c.PrimitiveMiscCaps & D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS, "different depths of targets");
   static const struct { const char *name; D3DFORMAT f; BOOL target; } f[] = {
      {"R16F", D3DFMT_R16F, 1}, {"G16R16F", D3DFMT_G16R16F, 1}, {"A16B16G16R16F", D3DFMT_A16B16G16R16F, 1},
      {"R32F", D3DFMT_R32F, 1}, {"G32R32F", D3DFMT_G32R32F, 1}, {"A32B32G32R32F", D3DFMT_A32B32G32R32F, 1},
      {"A2B10G10R10", D3DFMT_A2B10G10R10, 1}, {"A16B16G16R16", D3DFMT_A16B16G16R16, 0}, {"G16R16", D3DFMT_G16R16, 0},
   };
   for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
      const BOOL t = has(0, D3DRTYPE_TEXTURE, f[i].f), r = has(D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, f[i].f);
      printf("  %-14s texture %d vertex texture %d cube %d target %d filter %d blend %d\n", f[i].name, t,
             has(D3DUSAGE_QUERY_VERTEXTEXTURE, D3DRTYPE_TEXTURE, f[i].f), has(0, D3DRTYPE_CUBETEXTURE, f[i].f), r,
             has(D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE, f[i].f),
             has(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, D3DRTYPE_TEXTURE, f[i].f));
      expect(t && (r || !f[i].target), "%s", f[i].name);
   }
   static const char *const four[] = {"INTZ", "DF16", "DF24", "ATI1", "ATI2"};
   for (int i = 0; i < 5; i++)
      expect(has(i < 3 ? D3DUSAGE_DEPTHSTENCIL : 0, D3DRTYPE_TEXTURE, FOURCC(four[i])), "%s", four[i]);
   static const D3DFORMAT deep[] = {D3DFMT_D16, D3DFMT_D24X8, D3DFMT_D24S8};
   for (int i = 0; i < 3; i++) expect(has(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, deep[i]), "depth texture %d", deep[i]);
   expect(has(D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, FOURCC("NULL")), "NULL");
   return c.PixelShaderVersion >= D3DPS_VERSION(3, 0);
}

/* A texture of one level with these bytes, by way of system memory */
static IDirect3DTexture9 *texture(UINT w, UINT h, D3DFORMAT f, UINT row, UINT rows, const void *data, D3DPOOL pool)
{
   IDirect3DTexture9 *t = NULL;
   D3DLOCKED_RECT l;
   OK(IDirect3DDevice9_CreateTexture(dev, w, h, 1, pool == D3DPOOL_DEFAULT ? D3DUSAGE_DYNAMIC : 0, f, pool, &t, NULL));
   if (!t) return NULL;
   const HRESULT hr = IDirect3DTexture9_LockRect(t, 0, &l, NULL, pool == D3DPOOL_DEFAULT ? D3DLOCK_DISCARD : 0);
   expect(SUCCEEDED(hr), "lock of a texture: %08lx", hr);
   if (FAILED(hr)) return t;
   /* Programs write ATI1 and ATI2 without looking at the pitch. */
   const UINT pitch = f == FOURCC("ATI1") || f == FOURCC("ATI2") ? row : l.Pitch;
   for (UINT y = 0; y < rows; y++) memcpy((BYTE *)l.pBits + y * pitch, (const BYTE *)data + y * row, row);
   OK(IDirect3DTexture9_UnlockRect(t, 0));
   return t;
}

static void vertex_shaders(void)
{
   begin("vertex texture");
   defaults();
   const float height[4] = {0, 64, 0, 64};
   IDirect3DTexture9 *t = texture(4, 1, D3DFMT_R32F, 16, 1, height, D3DPOOL_MANAGED);
   OK(IDirect3DDevice9_SetTexture(dev, D3DVERTEXTEXTURESAMPLER0, (IDirect3DBaseTexture9 *)t));
   for (int i = 0; i < 2; i++) ss(D3DVERTEXTEXTURESAMPLER0, i ? D3DSAMP_MINFILTER : D3DSAMP_MAGFILTER, D3DTEXF_POINT);
   vs(vs_heights);
   clear(0);
   for (int i = 0; i < 4; i++) { /* All corners take the same texel. */
      const float u = (i + .5f) / 4, x = i * 64;
      const Vertex v[4] = {{x, 0, 0, ~0u, u, 0}, {x + 64, 0, 0, ~0u, u, 0}, {x, 64, 0, ~0u, u, 0}, {x + 64, 64, 0, ~0u, u, 0}};
      OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
   }
   fetch();
   for (int i = 0; i < 4; i++) {
      is(i * 64 + 32, 32, i & 1 ? 0 : 0xffffff);
      is(i * 64 + 32, 96, i & 1 ? 0xffffff : 0);
   }
   IDirect3DTexture9_Release(t);

   begin("vertex loop");
   defaults();
   vs(vs_loop);
   float table[16][4];
   for (int i = 0; i < 16; i++)
      for (int c = 0; c < 4; c++) table[i][c] = c == 3 ? 1 : (i + 1) * (c + 1) / 510.f;
   OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 16, table[0], 16));
   for (int n = 1; n <= 12; n += 11) {
      const int count[4] = {n, 0, 1, 0};
      OK(IDirect3DDevice9_SetVertexShaderConstantI(dev, 0, count, 1));
      rect(0, 0, SIDE, SIDE, 0, 0);
      fetch();
      const int sum = n * (n + 1) / 2;
      is(100, 100, (DWORD)(sum / 2.f + .5f) << 16 | (DWORD)min(sum, 255) << 8 | (DWORD)min(sum * 1.5f + .5f, 255));
   }

   begin("ten interpolators");
   defaults();
   vs(vs_many);
   ps(ps_many);
   rect(0, 0, SIDE, SIDE, 0, 0xff4080c0);
   fetch();
   is(3, 3, 0x4080c0);
   is(250, 250, 0x4080c0);
}

static void pixel_shaders(void)
{
   begin("position, side and slope");
   defaults();
   ps(ps_place);
   clear(0);
   const Vertex v[6] = {{0, 0, 0, 0, 0, 0}, {256, 0, 0, 0, 4, 0}, {0, 128, 0, 0, 0, 0},
                        {0, 128, 0, 0, 0, 0}, {0, 256, 0, 0, 0, 0}, {256, 128, 0, 0, 8, 0}};
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, v, sizeof(v[0])));
   fetch();
   is(10, 10, 0xff8080); /* 4 / 256 * 32 = .5 */
   is(140, 10, 0x408080);
   is(10, 140, 0xffbfff);
   is(127, 10, 0xff8080);
   is(128, 10, 0x408080);

   begin("dynamic loop");
   defaults();
   const DWORD texel = 0xff201008;
   IDirect3DTexture9 *t = texture(1, 1, D3DFMT_A8R8G8B8, 4, 1, &texel, D3DPOOL_MANAGED);
   OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
   ps(ps_rounds);
   rect(0, 0, SIDE, SIDE, 0, 0);
   fetch();
   for (int i = 0; i < 8; i++) is(i * 32 + 16, 99, (2 * i) << 16 | i << 8 | i / 2);
   IDirect3DTexture9_Release(t);

   begin("700 instructions");
   defaults();
   ps(ps_long);
   ps_constant(.002f, .001f, 0, 0);
   rect(0, 0, SIDE, SIDE, 0, 0xff80a0c0);
   fetch();
   float a[3] = {128 / 255.f, 160 / 255.f, 192 / 255.f};
   for (int i = 0; i < 700; i++) {
      const float s = i % 2 ? 1 : -1, b[3] = {a[1] * 1.01f + s * .002f, a[2] * .99f + s * .001f, a[0]};
      memcpy(a, b, sizeof(a));
   }
   is(77, 77, (DWORD)(a[0] * 255 + .5f) << 16 | (DWORD)(a[1] * 255 + .5f) << 8 | (DWORD)(a[2] * 255 + .5f));
}

/* From -2 to 2 across the picture. Outside of -1 to 1 the outer texels go on. */
static void mirror_once(void)
{
   begin("mirror once");
   defaults();
   const DWORD row[4] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
   IDirect3DTexture9 *t = texture(4, 1, D3DFMT_A8R8G8B8, 16, 1, row, D3DPOOL_MANAGED);
   OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
   ps(ps_image);
   ss(0, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRRORONCE);
   const Vertex v[4] = {{0, 0, 0, 0, -2, 0}, {SIDE, 0, 0, 0, 2, 0}, {0, SIDE, 0, 0, -2, 1}, {SIDE, SIDE, 0, 0, 2, 1}};
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
   fetch();
   for (int i = 0; i < 16; i++) {
      const int n = i < 8 ? 7 - i : i - 8;
      is(i * 16 + 8, 50, row[min(n, 3)] & 0xffffff);
   }
   IDirect3DTexture9_Release(t);
}

static void copies(void)
{
   begin("copies");
   static const D3DVERTEXELEMENT9 e[] = {
      {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0}, {0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
      {1, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 1}, {1, 8, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0}, D3DDECL_END()};
   static const float corners[4][5] = {{0, 0, 0, 0, 0}, {12, 0, 0, 1, 0}, {0, 12, 0, 0, 1}, {12, 12, 0, 1, 1}};
   static const WORD order[6] = {0, 1, 2, 2, 1, 3};
   struct { float x, y; DWORD color; } each[256];
   IDirect3DVertexDeclaration9 *decl;
   void *p;
   for (int i = 0; i < 256; i++) {
      each[i].x = i % 16 * 16;
      each[i].y = i / 16 * 16;
      each[i].color = 0xff000000 | (i * 0x010307 & 0xffffff);
   }
   OK(IDirect3DDevice9_CreateVertexDeclaration(dev, e, &decl));
   for (int pool = 0; pool < 2; pool++) { /* The driver gets the system memory of the second kind itself. */
      IDirect3DVertexBuffer9 *a, *b;
      IDirect3DIndexBuffer9 *i;
      const D3DPOOL where = pool ? D3DPOOL_SYSTEMMEM : D3DPOOL_DEFAULT;
      defaults();
      OK(IDirect3DDevice9_CreateVertexBuffer(dev, sizeof(corners), 0, 0, where, &a, NULL));
      OK(IDirect3DDevice9_CreateVertexBuffer(dev, sizeof(each), 0, 0, where, &b, NULL));
      OK(IDirect3DDevice9_CreateIndexBuffer(dev, sizeof(order), 0, D3DFMT_INDEX16, where, &i, NULL));
      OK(IDirect3DVertexBuffer9_Lock(a, 0, 0, &p, 0));
      memcpy(p, corners, sizeof(corners));
      OK(IDirect3DVertexBuffer9_Unlock(a));
      OK(IDirect3DVertexBuffer9_Lock(b, 0, 0, &p, 0));
      memcpy(p, each, sizeof(each));
      OK(IDirect3DVertexBuffer9_Unlock(b));
      OK(IDirect3DIndexBuffer9_Lock(i, 0, 0, &p, 0));
      memcpy(p, order, sizeof(order));
      OK(IDirect3DIndexBuffer9_Unlock(i));
      vs(vs_copies);
      OK(IDirect3DDevice9_SetVertexDeclaration(dev, decl));
      OK(IDirect3DDevice9_SetStreamSource(dev, 0, a, 0, sizeof(corners[0])));
      OK(IDirect3DDevice9_SetStreamSource(dev, 1, b, 0, sizeof(each[0])));
      OK(IDirect3DDevice9_SetIndices(dev, i));
      for (int step_rate = 1; step_rate <= 2; step_rate++) {
         clear(0);
         OK(IDirect3DDevice9_SetStreamSourceFreq(dev, 0, D3DSTREAMSOURCE_INDEXEDDATA | 200));
         OK(IDirect3DDevice9_SetStreamSourceFreq(dev, 1, D3DSTREAMSOURCE_INSTANCEDATA | step_rate));
         OK(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2));
         fetch();
         for (int n = 0; n < 256; n += 5) is(n % 16 * 16 + 6, n / 16 * 16 + 6, n < 200 / step_rate ? each[n].color & 0xffffff : 0);
      }
      OK(IDirect3DDevice9_SetStreamSourceFreq(dev, 0, 1));
      OK(IDirect3DDevice9_SetStreamSourceFreq(dev, 1, 1));
      OK(IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0));
      OK(IDirect3DDevice9_SetStreamSource(dev, 1, NULL, 0, 0));
      OK(IDirect3DDevice9_SetIndices(dev, NULL));
      IDirect3DVertexBuffer9_Release(a);
      IDirect3DVertexBuffer9_Release(b);
      IDirect3DIndexBuffer9_Release(i);
   }
   IDirect3DVertexDeclaration9_Release(decl);
}

static IDirect3DTexture9 *target(UINT w, UINT h, DWORD usage, D3DFORMAT f, IDirect3DSurface9 **s)
{
   IDirect3DTexture9 *t = NULL;
   *s = NULL;
   const HRESULT hr = IDirect3DDevice9_CreateTexture(dev, w, h, 1, usage, f, D3DPOOL_DEFAULT, &t, NULL);
   expect(SUCCEEDED(hr), "target of format %d: %08lx", f, hr);
   if (t) OK(IDirect3DTexture9_GetSurfaceLevel(t, 0, s));
   return t;
}

/* Shows a texture over the whole picture */
static void show(IDirect3DTexture9 *t)
{
   size(SIDE, SIDE);
   vs(vs_plain);
   ps(ps_image);
   OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
   rect(0, 0, SIDE, SIDE, 0, ~0u);
   OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
}

static void several_targets(void)
{
   static const D3DFORMAT mixed[4] = {D3DFMT_A8R8G8B8, D3DFMT_A16B16G16R16F, D3DFMT_R5G6B5, D3DFMT_A32B32G32R32F};
   for (int kind = 0; kind < 2; kind++) {
      IDirect3DTexture9 *t[4];
      IDirect3DSurface9 *s[4];
      begin(kind ? "four targets of different formats" : "four targets");
      defaults();
      for (int i = 0; i < 4; i++) t[i] = target(64, 64, D3DUSAGE_RENDERTARGET, kind ? mixed[i] : D3DFMT_A8R8G8B8, &s[i]);
      for (int i = 0; i < 4; i++) OK(IDirect3DDevice9_SetRenderTarget(dev, i, s[i]));
      size(64, 64);
      clear(0xff404040);
      ps(ps_four);
      rect(0, 0, 32, 64, 0, ~0u);
      /* Target 1 without green, 2 only blue, 3 nothing */
      rs(D3DRS_COLORWRITEENABLE1, 0xd);
      rs(D3DRS_COLORWRITEENABLE2, D3DCOLORWRITEENABLE_BLUE);
      rs(D3DRS_COLORWRITEENABLE3, 0);
      rect(32, 0, 64, 64, 0, ~0u);
      for (int i = 0; i < 3; i++) rs(D3DRS_COLORWRITEENABLE1 + i, 0xf);
      /* The blend is the same for all of them. */
      rs(D3DRS_ALPHABLENDENABLE, TRUE);
      rs(D3DRS_SRCBLEND, D3DBLEND_ONE);
      rs(D3DRS_DESTBLEND, D3DBLEND_ONE);
      rect(0, 32, 32, 64, 0, 0xff808080);
      static const DWORD left[4] = {0xff0000, 0x00ff00, 0x0000ff, 0xffff00}, right[4] = {0xff0000, 0x004000, 0x4040ff, 0x404040};
      defaults();
      for (int i = 0; i < 4; i++) {
         show(t[i]);
         fetch();
         is(20, 20, left[i]);
         is(200, 20, right[i]);
         is(20, 200, left[i]); /* Twice as bright stays white in what is on the screen */
         IDirect3DSurface9_Release(s[i]);
         IDirect3DTexture9_Release(t[i]);
      }
   }
}

static float half(WORD h)
{
   const int e = h >> 10 & 31, m = h & 1023;
   const float v = e ? ldexpf(1024 + m, e - 25) : ldexpf(m, -24);
   return h & 0x8000 ? -v : v;
}

static void float_formats(void)
{
   static const struct { const char *name; D3DFORMAT f; int bits, channels; } all[] = {
      {"R16F", D3DFMT_R16F, 16, 1}, {"G16R16F", D3DFMT_G16R16F, 16, 2}, {"A16B16G16R16F", D3DFMT_A16B16G16R16F, 16, 4},
      {"R32F", D3DFMT_R32F, 32, 1}, {"G32R32F", D3DFMT_G32R32F, 32, 2}, {"A32B32G32R32F", D3DFMT_A32B32G32R32F, 32, 4},
   };
   for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
      IDirect3DSurface9 *s, *memory = NULL;
      D3DLOCKED_RECT l;
      begin(all[i].name);
      defaults();
      /* The source has the same format and values outside 0 to 1. */
      static const float value[4] = {-3.5f, 1000, .25f, 2};
      BYTE texel[16];
      for (int c = 0; c < all[i].channels; c++) {
         static const WORD halves[4] = {0xc300, 0x63d0, 0x3400, 0x4000};
         if (all[i].bits == 16) memcpy(texel + 2 * c, &halves[c], 2);
         else memcpy(texel + 4 * c, &value[c], 4);
      }
      IDirect3DTexture9 *from = texture(1, 1, all[i].f, all[i].bits / 8 * all[i].channels, 1, texel, D3DPOOL_MANAGED);
      IDirect3DTexture9 *t = target(64, 64, D3DUSAGE_RENDERTARGET, all[i].f, &s);
      OK(IDirect3DDevice9_SetRenderTarget(dev, 0, s));
      size(64, 64);
      ps(ps_image);
      ps_constant(2, 2, 2, 2);
      OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)from));
      rect(0, 0, 64, 64, 0, ~0u);
      if (has(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, D3DRTYPE_TEXTURE, all[i].f)) {
         rs(D3DRS_ALPHABLENDENABLE, TRUE);
         rs(D3DRS_SRCBLEND, D3DBLEND_ONE);
         rs(D3DRS_DESTBLEND, D3DBLEND_ONE);
         ps_constant(1, 1, 1, 1);
         rect(0, 32, 64, 64, 0, ~0u);
      } else {
         printf("  no blending\n");
         ps_constant(3, 3, 3, 3);
         rect(0, 32, 64, 64, 0, ~0u);
      }
      OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, 64, 64, all[i].f, D3DPOOL_SYSTEMMEM, &memory, NULL));
      OK(IDirect3DDevice9_GetRenderTargetData(dev, s, memory));
      if (memory && SUCCEEDED(IDirect3DSurface9_LockRect(memory, &l, NULL, D3DLOCK_READONLY))) {
         for (int half_of = 0; half_of < 2; half_of++) {
            const BYTE *p = (const BYTE *)l.pBits + (half_of ? 50 : 10) * l.Pitch + 20 * all[i].channels * all[i].bits / 8;
            for (int c = 0; c < all[i].channels; c++) {
               const float got = all[i].bits == 16 ? half(((const WORD *)p)[c]) : ((const float *)p)[c];
               const float want = value[c] * (half_of ? 3 : 2);
               expect(fabsf(got - want) <= fabsf(want) / 900, "channel %d is %g instead of %g", c, got, want);
            }
         }
         IDirect3DSurface9_UnlockRect(memory);
      } else expect(0, "no copy in memory");
      if (memory) IDirect3DSurface9_Release(memory);
      IDirect3DSurface9_Release(s);
      IDirect3DTexture9_Release(t);
      IDirect3DTexture9_Release(from);

      if (all[i].bits == 16) { /* Half way between two texels */
         defaults();
         const WORD two[8] = {0, 0, 0, 0x3c00, 0x3c00, 0x3c00, 0x3c00, 0x3c00};
         BYTE row[16];
         for (int x = 0; x < 2; x++) memcpy(row + x * 2 * all[i].channels, two + 4 * x, 2 * all[i].channels);
         t = texture(2, 1, all[i].f, 4 * all[i].channels, 1, row, D3DPOOL_MANAGED);
         for (int k = 0; k < 2; k++) ss(0, k ? D3DSAMP_MINFILTER : D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
         show(t);
         fetch();
         const DWORD rest = all[i].channels == 1 ? 0xffff : all[i].channels == 2 ? 0xff : 0;
         is(128, 5, (0x808080 & ~rest) | rest);
         is(10, 5, rest);
         IDirect3DTexture9_Release(t);
      }
   }
}

static void block_formats(void)
{
   /* One block each of 0 and of 1, twice. Both channels of ATI2 the other way round. */
   static const BYTE zero[8] = {0, 0}, one[8] = {255, 255};
   for (int kind = 1; kind <= 2; kind++)
      for (int pool = 0; pool < 2; pool++) {
         begin(kind == 1 ? "ATI1" : "ATI2");
         defaults();
         BYTE data[2][2][16];
         for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) {
               memcpy(data[0][0] + (y * 2 + x) * 8 * kind, x ^ y ? one : zero, 8);
               if (kind == 2) memcpy(data[0][0] + (y * 2 + x) * 16 + 8, x ? one : zero, 8);
            }
         IDirect3DTexture9 *t = texture(8, 8, FOURCC(kind == 1 ? "ATI1" : "ATI2"), 16 * kind, 2, data, pool ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED);
         show(t);
         fetch();
         D3DLOCKED_RECT l;
         IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY);
         for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) {
               const DWORD got = ((DWORD *)((BYTE *)l.pBits + (y * 128 + 64) * l.Pitch))[x * 128 + 64] & 0xffffff;
               const int a = x ^ y, b = x; /* First and second block */
               /* Which one is red differs between vendors, blue and the rest of ATI1 as well. */
               const int r = got >> 16 & 1, g = got >> 8 & 1;
               if (!pool) printf("  %d,%d %06lx\n", x, y, got);
               if (kind == 1) expect(r == a, "%d,%d is %06lx", x, y, got);
               else expect((r == a && g == b) || (r == b && g == a), "%d,%d is %06lx", x, y, got);
            }
         IDirect3DSurface9_UnlockRect(copy);
         if (t) IDirect3DTexture9_Release(t);
      }
}

static void shadows(void)
{
   static const char *const raw[3] = {"INTZ", "DF24", "DF16"};
   static const D3DFORMAT compared[3] = {D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D16};
   for (int i = 0; i < 6; i++) {
      const D3DFORMAT f = i < 3 ? FOURCC(raw[i]) : compared[i - 3];
      IDirect3DSurface9 *depth, *none = NULL;
      begin(i < 3 ? raw[i] : i == 3 ? "D24S8 compared" : i == 4 ? "D24X8 compared" : "D16 compared");
      defaults();
      IDirect3DTexture9 *t = target(64, 64, D3DUSAGE_DEPTHSTENCIL, f, &depth);
      if (!t) continue;
      const HRESULT hr = IDirect3DDevice9_CreateRenderTarget(dev, 64, 64, i & 1 ? FOURCC("NULL") : D3DFMT_A8R8G8B8, 0, 0, FALSE, &none, NULL);
      expect(SUCCEEDED(hr), "color target %08lx", hr);
      OK(IDirect3DDevice9_SetRenderTarget(dev, 0, none));
      OK(IDirect3DDevice9_SetDepthStencilSurface(dev, depth));
      OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_ZBUFFER, 0, 1, 0));
      size(64, 64);
      rs(D3DRS_ZENABLE, TRUE);
      rs(D3DRS_ZWRITEENABLE, TRUE);
      rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
      rect(0, 0, 32, 64, .25f, ~0u);
      rect(0, 0, 16, 64, .75f, ~0u); /* Behind it */
      defaults();
      if (i < 3) {
         show(t);
         fetch();
         is(20, 100, i ? 0x400000 : 0x404040); /* DF16 and DF24 only return the depth in the red channel. */
         is(200, 100, i ? 0xff0000 : 0xffffff);
      } else { /* The rectangle is nearer than the .5 of the shader. */
         ps(ps_shadow);
         OK(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t));
         rect(0, 0, SIDE, SIDE, 0, 0);
         OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
         fetch();
         is(20, 100, 0);
         is(200, 100, 0xffffff);
      }
      if (none) IDirect3DSurface9_Release(none);
      IDirect3DSurface9_Release(depth);
      IDirect3DTexture9_Release(t);
   }
}

static DWORD result(IDirect3DQuery9 *q)
{
   DWORD n = 0xdeadbeef;
   HRESULT hr;
   const DWORD start = GetTickCount();
   while ((hr = IDirect3DQuery9_GetData(q, &n, sizeof(n), D3DGETDATA_FLUSH)) == S_FALSE && GetTickCount() - start < 5000) Sleep(0);
   expect(hr == S_OK, "result %08lx", hr);
   return n;
}

static void pixel_counts(void)
{
   IDirect3DQuery9 *q[8] = {NULL};
   IDirect3DSurface9 *z;
   begin("pixel counts");
   defaults();
   for (int i = 0; i < 8; i++) {
      const HRESULT hr = IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_OCCLUSION, &q[i]);
      expect(SUCCEEDED(hr), "create %08lx", hr);
      if (FAILED(hr)) return;
   }
   OK(IDirect3DDevice9_CreateDepthStencilSurface(dev, SIDE, SIDE, D3DFMT_D24S8, 0, 0, FALSE, &z, NULL));
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, z));
   OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0));
   rs(D3DRS_ZENABLE, TRUE);
   rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
   rect(0, 0, 128, 256, .5f, ~0u); /* Not counted */
   OK(IDirect3DQuery9_Issue(q[0], D3DISSUE_BEGIN));
   rect(0, 0, 64, 64, .2f, ~0u);
   OK(IDirect3DQuery9_Issue(q[0], D3DISSUE_END));
   OK(IDirect3DQuery9_Issue(q[1], D3DISSUE_BEGIN));
   rect(0, 0, 128, 256, .8f, ~0u); /* Hidden */
   OK(IDirect3DQuery9_Issue(q[1], D3DISSUE_END));
   OK(IDirect3DQuery9_Issue(q[2], D3DISSUE_BEGIN));
   rect(100, 0, 200, 100, .8f, ~0u); /* 28 columns hidden */
   OK(IDirect3DQuery9_Issue(q[2], D3DISSUE_END));
   OK(IDirect3DQuery9_Issue(q[3], D3DISSUE_BEGIN));
   OK(IDirect3DQuery9_Issue(q[3], D3DISSUE_END));
   const DWORD want[4] = {4096, 0, 7200, 0};
   for (int i = 0; i < 4; i++) {
      const DWORD got = result(q[i]);
      expect(got == want[i], "count %d is %lu instead of %lu", i, got, want[i]);
   }

   /* One over the other, and with a clear in between, which does not count */
   begin("overlapping counts");
   rs(D3DRS_ZENABLE, FALSE);
   OK(IDirect3DQuery9_Issue(q[0], D3DISSUE_BEGIN));
   rect(0, 0, 10, 10, 0, ~0u);
   OK(IDirect3DQuery9_Issue(q[1], D3DISSUE_BEGIN));
   rect(0, 0, 20, 20, 0, ~0u);
   clear(0);
   OK(IDirect3DQuery9_Issue(q[0], D3DISSUE_END));
   rect(0, 0, 30, 30, 0, ~0u);
   OK(IDirect3DQuery9_Issue(q[1], D3DISSUE_END));
   DWORD a = result(q[0]), b = result(q[1]);
   expect(a == 500 && b == 1300, "%lu and %lu instead of 500 and 1300", a, b);

   /* Long enough for many streams of commands. The desktop and other programs draw in between. */
   for (int round = 0; round < 8; round++) {
      static const int draws[3] = {3000, 20000, 200};
      begin("counts over many streams");
      const int n = draws[round % 3];
      OK(IDirect3DQuery9_Issue(q[2], D3DISSUE_BEGIN));
      for (int i = 0; i < n; i++) {
         if (i == n / 2) OK(IDirect3DQuery9_Issue(q[3], D3DISSUE_BEGIN));
         rect(i % 200, 5, i % 200 + 4, 10, 0, i * 77);
         if (i % 1000 == 999) {
            OK(IDirect3DDevice9_EndScene(dev));
            OK(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL));
            OK(IDirect3DDevice9_BeginScene(dev));
            OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
         }
      }
      OK(IDirect3DQuery9_Issue(q[2], D3DISSUE_END));
      OK(IDirect3DQuery9_Issue(q[3], D3DISSUE_END));
      a = result(q[2]), b = result(q[3]);
      expect(a == 20 * n && b == 10 * n, "%d draws: %lu and %lu instead of %d and %d", n, a, b, 20 * n, 10 * n);
   }

   begin("many counts at once");
   int wrong = 0;
   for (int i = 0; i < 800; i++) {
      IDirect3DQuery9 *one = q[i % 8];
      if (i >= 8) wrong += result(one) != (i - 8) % 50 + 1;
      IDirect3DQuery9_Issue(one, D3DISSUE_BEGIN);
      rect(0, 0, i % 50 + 1, 1, 0, ~0u);
      IDirect3DQuery9_Issue(one, D3DISSUE_END);
   }
   expect(!wrong, "%d of 800 wrong", wrong);
   for (int i = 0; i < 8; i++) IDirect3DQuery9_Release(q[i]);
   OK(IDirect3DDevice9_SetDepthStencilSurface(dev, NULL));
   IDirect3DSurface9_Release(z);
}

/* Waits for a 64-bit result */
static UINT64 long_result(IDirect3DQuery9 *q)
{
   UINT64 n = 0;
   HRESULT hr;
   const DWORD start = GetTickCount();
   while ((hr = IDirect3DQuery9_GetData(q, &n, sizeof(n), D3DGETDATA_FLUSH)) == S_FALSE && GetTickCount() - start < 5000) Sleep(0);
   expect(hr == S_OK, "result %08lx", hr);
   return n;
}

static double seconds(void)
{
   LARGE_INTEGER now, frequency;
   QueryPerformanceCounter(&now);
   QueryPerformanceFrequency(&frequency);
   return (double)now.QuadPart / frequency.QuadPart;
}

/* Only the 4 series has a clock with a known speed. */
static void times(void)
{
   enum { SMALL = 40, BIG = 160, STAMPS = 64 };
   static const D3DQUERYTYPE type[3] = {D3DQUERYTYPE_TIMESTAMP, D3DQUERYTYPE_TIMESTAMPDISJOINT, D3DQUERYTYPE_TIMESTAMPFREQ};
   static const DWORD bytes[3] = {sizeof(UINT64), sizeof(BOOL), sizeof(UINT64)};
   D3DADAPTER_IDENTIFIER9 id = {.DeviceId = 0};
   IDirect3DQuery9 *stamp[STAMPS] = {NULL}, *disjoint = NULL, *frequency = NULL, *q[3];
   begin("times");
   defaults();
   OK(IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id));
   const BOOL has_clock = (id.DeviceId & 0xff00) == 0x2e00 || id.DeviceId == 0x2a42;
   for (int i = 0; i < 3; i++) {
      const HRESULT hr = IDirect3DDevice9_CreateQuery(dev, type[i], &q[i]);
      expect(hr == (has_clock ? D3D_OK : D3DERR_NOTAVAILABLE), "create %d: %08lx", type[i], hr);
      if (FAILED(hr)) return;
      expect(IDirect3DQuery9_GetDataSize(q[i]) == bytes[i], "size %lu", IDirect3DQuery9_GetDataSize(q[i]));
   }
   stamp[0] = q[0], disjoint = q[1], frequency = q[2];
   for (int i = 1; i < STAMPS; i++) OK(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_TIMESTAMP, &stamp[i]));
   OK(IDirect3DQuery9_Issue(frequency, D3DISSUE_END));
   const double hz = (double)long_result(frequency);
   expect(hz == 1e9, "frequency %.0f", hz);

   /* Next to the clock of the processor */
   begin("speed of the clock");
   OK(IDirect3DQuery9_Issue(disjoint, D3DISSUE_BEGIN));
   double cpu[2], gpu[2];
   for (int i = 0; i < 2; i++) {
      if (i) Sleep(1000);
      rect(0, 0, 8, 8, 0, ~0u);
      OK(IDirect3DQuery9_Issue(stamp[i], D3DISSUE_END));
      gpu[i] = long_result(stamp[i]) / hz;
      cpu[i] = seconds();
   }
   OK(IDirect3DQuery9_Issue(disjoint, D3DISSUE_END));
   expect(!result(disjoint), "disjoint");
   const double ratio = (gpu[1] - gpu[0]) / (cpu[1] - cpu[0]);
   printf("  %.4f s here, %.4f s there\n", cpu[1] - cpu[0], gpu[1] - gpu[0]);
   expect(ratio > .98 && ratio < 1.02, "ratio %.4f", ratio);

   /* Large drawings one over the other. Four times as many take four times as long. */
   begin("time of drawings");
   IDirect3DTexture9 *t;
   IDirect3DSurface9 *large;
   OK(IDirect3DDevice9_CreateTexture(dev, 1024, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, NULL));
   OK(IDirect3DTexture9_GetSurfaceLevel(t, 0, &large));
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, large));
   size(1024, 1024);
   double took[2] = {1e9, 1e9};
   for (int round = 0; round < 6; round++) {
      const double start = seconds();
      OK(IDirect3DQuery9_Issue(stamp[0], D3DISSUE_END));
      for (int i = 0; i < (round & 1 ? BIG : SMALL); i++) rect(0, 0, 1024, 1024, 0, i * 77);
      OK(IDirect3DQuery9_Issue(stamp[1], D3DISSUE_END));
      const double end = long_result(stamp[1]) / hz, one = end - long_result(stamp[0]) / hz, all = seconds() - start;
      expect(one > 0 && one <= all * 1.01, "%.3f ms of %.3f ms", one * 1e3, all * 1e3);
      if (one < took[round & 1]) took[round & 1] = one; /* Other programs can only make it longer. */
   }
   printf("  %d drawings %.3f ms, %d drawings %.3f ms\n", SMALL, took[0] * 1e3, BIG, took[1] * 1e3);
   expect(took[1] / took[0] > 3.5 && took[1] / took[0] < 4.5, "ratio %.2f", took[1] / took[0]);
   OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
   IDirect3DSurface9_Release(large);
   IDirect3DTexture9_Release(t);
   size(SIDE, SIDE);

   begin("many times");
   int wrong = 0;
   for (int round = 0; round < 10; round++) {
      UINT64 before = 0;
      for (int i = 0; i < STAMPS; i++) {
         rect(0, 0, 100, 100, 0, i);
         IDirect3DQuery9_Issue(stamp[i], D3DISSUE_END);
      }
      for (int i = 0; i < STAMPS; i++) {
         const UINT64 now = long_result(stamp[i]);
         wrong += now <= before;
         before = now;
      }
   }
   expect(!wrong, "%d of %d not later than the one before", wrong, 10 * STAMPS);

   /* Ended without a beginning, and one that is given up in between */
   begin("disjoint alone");
   OK(IDirect3DQuery9_Issue(disjoint, D3DISSUE_END));
   expect(!result(disjoint), "disjoint");
   OK(IDirect3DQuery9_Issue(disjoint, D3DISSUE_BEGIN));
   for (int i = 0; i < STAMPS; i++) IDirect3DQuery9_Release(stamp[i]);
   IDirect3DQuery9_Release(disjoint);
   IDirect3DQuery9_Release(frequency);
}

static DWORD WINAPI watchdog(void *unused)
{
   Sleep(60000);
   printf("TIMEOUT in \"%s\"\n", step);
   fflush(stdout);
   ExitProcess(4);
}

int main(void)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
   CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
   d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (!d3d) return printf("no Direct3D 9\n"), 2;
   HWND window = CreateWindowA("static", "sm3-check", WS_POPUP | WS_VISIBLE, 60, 60, SIDE, SIDE, NULL, NULL, NULL, NULL);
   if (!caps()) return 1;
   begin("device");
   D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_COPY, .hDeviceWindow = window, .BackBufferWidth = SIDE,
                               .BackBufferHeight = SIDE, .BackBufferFormat = D3DFMT_X8R8G8B8, .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE};
   static const D3DVERTEXELEMENT9 e[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
      {0, 12, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0}, {0, 16, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
   const HRESULT hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
   if (FAILED(hr)) return printf("FAIL device %08lx\n", hr), 1;
   OK(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
   OK(IDirect3DDevice9_CreateVertexDeclaration(dev, e, &plain));
   OK(IDirect3DDevice9_BeginScene(dev));
   vertex_shaders();
   pixel_shaders();
   mirror_once();
   copies();
   several_targets();
   float_formats();
   block_formats();
   shadows();
   pixel_counts();
   times();
   begin("end");
   defaults();
   OK(IDirect3DDevice9_EndScene(dev));
   IDirect3DVertexDeclaration9_Release(plain);
   IDirect3DSurface9_Release(back);
   IDirect3DSurface9_Release(copy);
   IDirect3DDevice9_Release(dev);
   IDirect3D9_Release(d3d);
   printf("%d checks, %d failures\n", checks, failures);
   return failures != 0;
}
