/* MS-PL. Short DirectDraw 7 and Direct3D 7 test: which devices exist, surface fills and
 * blits, a triangle with depth and texture, readback, and a blit to the desktop. */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

static int failures, checks, hal;
static void expect(int ok, const char *what, unsigned long value)
{
   checks++;
   if (!ok) { failures++; printf("FAIL %s: %08lx\n", what, value); }
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), #call, hr_); } while (0)

static HRESULT CALLBACK device(char *text, char *name, D3DDEVICEDESC7 *d, void *ctx)
{
   printf("  device: %s, textures up to %lu\n", name, d->dwMaxTextureWidth);
   if (IsEqualGUID(&d->deviceGUID, &IID_IDirect3DHALDevice)) hal |= 1;
   if (IsEqualGUID(&d->deviceGUID, &IID_IDirect3DTnLHalDevice)) hal |= 2;
   return D3DENUMRET_OK;
}

static DDPIXELFORMAT zformat;
static HRESULT CALLBACK depth(DDPIXELFORMAT *f, void *ctx)
{
   if (!zformat.dwSize || f->dwZBufferBitDepth == 16) zformat = *f;
   return D3DENUMRET_OK;
}

static DWORD pixel(IDirectDrawSurface7 *s, int x, int y)
{
   DDSURFACEDESC2 d = {sizeof(d)};
   const HRESULT hr = IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
   expect(SUCCEEDED(hr), "Lock", hr);
   if (FAILED(hr)) return 0xdeadbeef;
   const DWORD v = ((DWORD *)((BYTE *)d.lpSurface + y * d.lPitch))[x];
   IDirectDrawSurface7_Unlock(s, NULL);
   return v & 0xffffff;
}

/* Texels in the color of the key let the background through, or are transparent and
 * black with blending. A texture without a key shows everything. */
static void key_checks(IDirectDraw7 *dd, IDirect3DDevice7 *dev, IDirectDrawSurface7 *target)
{
   static const struct { const char *name; DWORD bits, a, r, g, b, key, other, color; } all[] = {
      {"R5G6B5", 16, 0, 0xf800, 0x07e0, 0x001f, 0xf81f, 0x07e0, 0x00ff00},
      {"X1R5G5B5", 16, 0, 0x7c00, 0x03e0, 0x001f, 0x3def, 0x7c00, 0xff0000},
      {"A1R5G5B5", 16, 0x8000, 0x7c00, 0x03e0, 0x001f, 0x801f, 0xfc00, 0xff0000},
      {"A4R4G4B4", 16, 0xf000, 0x0f00, 0x00f0, 0x000f, 0xf0f0, 0xff00, 0xff0000},
      {"X8R8G8B8", 32, 0, 0xff0000, 0xff00, 0xff, 0x123456, 0x123457, 0x123457},
      {"A8R8G8B8", 32, 0xff000000, 0xff0000, 0xff00, 0xff, 0xff123456, 0xff123556, 0x123556},
   };
   for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
      IDirectDrawSurface7 *t = NULL;
      DDSURFACEDESC2 d = {sizeof(d)}, l = {sizeof(l)};
      d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
      d.dwWidth = d.dwHeight = 16;
      d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
      d.ddpfPixelFormat.dwSize = sizeof(d.ddpfPixelFormat);
      d.ddpfPixelFormat.dwFlags = DDPF_RGB | (all[i].a ? DDPF_ALPHAPIXELS : 0);
      d.ddpfPixelFormat.dwRGBBitCount = all[i].bits;
      d.ddpfPixelFormat.dwRBitMask = all[i].r;
      d.ddpfPixelFormat.dwGBitMask = all[i].g;
      d.ddpfPixelFormat.dwBBitMask = all[i].b;
      d.ddpfPixelFormat.dwRGBAlphaBitMask = all[i].a;
      if (FAILED(IDirectDraw7_CreateSurface(dd, &d, &t, NULL))) {
         printf("  no %s texture\n", all[i].name);
         continue;
      }
      OK(IDirectDrawSurface7_Lock(t, NULL, &l, DDLOCK_WAIT | DDLOCK_WRITEONLY, NULL));
      for (int y = 0; y < 16; y++)
         for (int x = 0; x < 16; x++) {
            const DWORD c = x < 8 ? all[i].key : all[i].other;
            memcpy((BYTE *)l.lpSurface + y * l.lPitch + x * all[i].bits / 8, &c, all[i].bits / 8);
         }
      OK(IDirectDrawSurface7_Unlock(t, NULL));
      for (int mode = 0; mode < 4; mode++) { /* no key, off, on, blended */
         static const char *const modes[] = {"without a key", "key off", "key on", "key blended"};
         const DWORD left = mode < 2 ? ~0u : mode == 2 ? 0x204060 : 0;
         DDCOLORKEY key = {all[i].key, all[i].key};
         char what[64];
         if (mode == 1) OK(IDirectDrawSurface7_SetColorKey(t, DDCKEY_SRCBLT, &key));
         OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff204060, 1, 0));
         OK(IDirect3DDevice7_BeginScene(dev));
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, FALSE);
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_COLORKEYENABLE, mode != 1);
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_COLORKEYBLENDENABLE, mode == 3);
         IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
         IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
         OK(IDirect3DDevice7_SetTexture(dev, 0, t));
         struct { float x, y, z, w; DWORD c; float u, v; } q[4] = {
            {-.5f, -.5f, 0, 1, ~0u, 0, 0}, {63.5f, -.5f, 0, 1, ~0u, 1, 0}, {-.5f, 63.5f, 0, 1, ~0u, 0, 1}, {63.5f, 63.5f, 0, 1, ~0u, 1, 1}};
         OK(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, q, 4, 0));
         OK(IDirect3DDevice7_SetTexture(dev, 0, NULL));
         OK(IDirect3DDevice7_EndScene(dev));
         const DWORD keyed = pixel(target, 10, 20), plain = pixel(target, 50, 20);
         sprintf(what, "%s %s, keyed half", all[i].name, modes[mode]);
         expect(left == ~0u ? keyed != 0x204060 && keyed : keyed == left, what, keyed);
         sprintf(what, "%s %s, other half", all[i].name, modes[mode]);
         expect(plain == all[i].color, what, plain);
      }
      IDirectDrawSurface7_Release(t);
   }
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_COLORKEYENABLE, FALSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_COLORKEYBLENDENABLE, FALSE);
}

/* Meshes drawn in parts of several sizes, from memory that ends right behind the vertices and from a
 * vertex buffer in system memory. The runtime collects the parts and reports the vertices of all of
 * them for each one, counted from its first vertex, so more than there are. */
static void indexed_checks(IDirect3D7 *d3d, IDirect3DDevice7 *dev, IDirectDrawSurface7 *target)
{
   enum { SIDE = 16, QUADS = SIDE * SIDE, CELL = 256 / SIDE };
   struct vertex { float x, y, z, w; DWORD c; float u, v; } *last;
   static const unsigned parts[] = {1, 2, 3, 12, 14, 50, 100, QUADS};
   SYSTEM_INFO s;
   GetSystemInfo(&s);
   const SIZE_T bytes = QUADS * 4 * sizeof(*last), pages = (bytes + s.dwPageSize - 1) / s.dwPageSize;
   BYTE *memory = VirtualAlloc(NULL, (pages + 1) * s.dwPageSize, MEM_RESERVE, PAGE_NOACCESS);
   expect(memory && VirtualAlloc(memory, pages * s.dwPageSize, MEM_COMMIT, PAGE_READWRITE), "VirtualAlloc", GetLastError());
   if (!memory) return;
   struct vertex *const v = (struct vertex *)(memory + pages * s.dwPageSize - bytes);
   static WORD index[QUADS * 6];
   for (unsigned q = 0; q < QUADS; q++) {
      static const WORD order[6] = {0, 1, 2, 2, 1, 3};
      for (unsigned i = 0; i < 6; i++) index[q * 6 + i] = q * 4 + order[i];
      for (unsigned i = 0; i < 4; i++) {
         const float x = (q % SIDE + (i & 1)) * CELL - .5f, y = (q / SIDE + (i >> 1)) * CELL - .5f;
         v[q * 4 + i] = (struct vertex){x, y, 0, 1, 0xff000000 | (q * 0x010300 + 0x40)};
      }
   }
   IDirect3DVertexBuffer7 *vb = NULL;
   const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
   D3DVERTEXBUFFERDESC vd = {sizeof(vd), D3DVBCAPS_SYSTEMMEMORY, fvf, QUADS * 4};
   void *copy = NULL;
   OK(IDirect3D7_CreateVertexBuffer(d3d, &vd, &vb, 0));
   if (vb) OK(IDirect3DVertexBuffer7_Lock(vb, DDLOCK_WAIT | DDLOCK_WRITEONLY, &copy, NULL));
   if (copy) memcpy(copy, v, bytes);
   if (vb) OK(IDirect3DVertexBuffer7_Unlock(vb));
   IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
   IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, FALSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
   IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
   for (unsigned p = 0; p < sizeof(parts) / sizeof(parts[0]) * 2; p++) {
      const unsigned part = parts[p / 2];
      if ((p & 1) && !vb) continue;
      OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xffffffff, 1, 0));
      OK(IDirect3DDevice7_BeginScene(dev));
      for (unsigned q = 0; q < QUADS; q += part) {
         const unsigned n = q + part > QUADS ? QUADS - q : part;
         if (p & 1) OK(IDirect3DDevice7_DrawIndexedPrimitiveVB(dev, D3DPT_TRIANGLELIST, vb, q * 4, n * 4, index, n * 6, 0));
         else OK(IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, fvf, v + q * 4, n * 4, index, n * 6, 0));
      }
      OK(IDirect3DDevice7_EndScene(dev));
      unsigned wrong = 0;
      for (unsigned q = 0; q < QUADS; q++)
         wrong += pixel(target, q % SIDE * CELL + CELL / 2, q / SIDE * CELL + CELL / 2) != ((q * 0x010300 + 0x40) & 0xffffff);
      char what[64];
      sprintf(what, "indexed mesh from %s in parts of %u, wrong parts", p & 1 ? "a buffer" : "memory", part);
      expect(!wrong, what, wrong);
   }
   if (vb) IDirect3DVertexBuffer7_Release(vb);
   VirtualFree(memory, 0, MEM_RELEASE);
}

int main(void)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* No crash dialog to close by hand */
   IDirectDraw7 *dd;
   IDirect3D7 *d3d;
   HRESULT hr = DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL);
   if (FAILED(hr)) return printf("no DirectDraw: %08lx\n", hr), 2;
   DDCAPS caps = {sizeof(caps)}, soft = {sizeof(soft)};
   OK(IDirectDraw7_GetCaps(dd, &caps, &soft));
   printf("DirectDraw: caps %08lx caps2 %08lx ddsCaps %08lx, %lu of %lu MB free\n", caps.dwCaps, caps.dwCaps2,
          caps.ddsCaps.dwCaps, caps.dwVidMemFree >> 20, caps.dwVidMemTotal >> 20);
   HWND w = CreateWindowExA(WS_EX_TOPMOST, "static", "d3d7-check", WS_CAPTION | WS_VISIBLE, 100, 100, 280, 300, 0, 0, 0, 0);
   OK(IDirectDraw7_SetCooperativeLevel(dd, w, DDSCL_NORMAL));
   OK(IDirectDraw7_QueryInterface(dd, &IID_IDirect3D7, (void **)&d3d));
   OK(IDirect3D7_EnumDevices(d3d, device, NULL));
   expect(hal == 3, "hardware devices", hal);

   IDirectDrawSurface7 *front = NULL, *target = NULL, *z = NULL;
   DDSURFACEDESC2 d = {sizeof(d)};
   d.dwFlags = DDSD_CAPS;
   d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
   OK(IDirectDraw7_CreateSurface(dd, &d, &front, NULL));
   IDirectDrawClipper *clip = NULL;
   OK(IDirectDraw7_CreateClipper(dd, 0, &clip, NULL));
   if (clip && front) {
      OK(IDirectDrawClipper_SetHWnd(clip, 0, w));
      OK(IDirectDrawSurface7_SetClipper(front, clip));
      IDirectDrawClipper_Release(clip);
   }
   d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
   d.dwWidth = d.dwHeight = 256;
   d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
   OK(IDirectDraw7_CreateSurface(dd, &d, &target, NULL));
   if (front && target && hal) {
      DDBLTFX fx = {sizeof(fx)};
      fx.dwFillColor = 0x204060;
      OK(IDirectDrawSurface7_Blt(target, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
      expect(pixel(target, 200, 200) == 0x204060, "fill", pixel(target, 200, 200));
      OK(IDirect3D7_EnumZBufferFormats(d3d, &IID_IDirect3DHALDevice, depth, NULL));
      d.dwFlags |= DDSD_PIXELFORMAT;
      d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
      d.ddpfPixelFormat = zformat;
      OK(IDirectDraw7_CreateSurface(dd, &d, &z, NULL));
      if (z) OK(IDirectDrawSurface7_AddAttachedSurface(target, z));
      IDirect3DDevice7 *dev = NULL;
      hr = IDirect3D7_CreateDevice(d3d, (hal & 2) ? &IID_IDirect3DTnLHalDevice : &IID_IDirect3DHALDevice, target, &dev);
      expect(SUCCEEDED(hr), "CreateDevice", hr);
      if (dev) {
         D3DVIEWPORT7 v = {0, 0, 256, 256, 0, 1};
         OK(IDirect3DDevice7_SetViewport(dev, &v));
         OK(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff102030, 1, 0));
         expect(pixel(target, 5, 5) == 0x102030, "clear", pixel(target, 5, 5));
         OK(IDirect3DDevice7_BeginScene(dev));
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
         IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
         struct { float x, y, z, w; DWORD c; } s[3] = {{0, 0, .25f, 1, 0xffff0000}, {512, 0, .25f, 1, 0xffff0000}, {0, 128, .25f, 1, 0xffff0000}};
         OK(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, s, 3, 0));
         struct { float x, y, z; DWORD c; } m[3] = {{-1, 3, .5f, 0xff00ff00}, {3, -1, .5f, 0xff00ff00}, {-1, -1, .5f, 0xff00ff00}};
         OK(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, m, 3, 0));
         OK(IDirect3DDevice7_EndScene(dev));
         expect(pixel(target, 20, 20) == 0xff0000, "near triangle", pixel(target, 20, 20));
         expect(pixel(target, 20, 200) == 0x00ff00, "far triangle", pixel(target, 20, 200));
         RECT r;
         GetClientRect(w, &r);
         MapWindowPoints(w, NULL, (POINT *)&r, 2);
         OK(IDirectDrawSurface7_Blt(front, &r, target, NULL, DDBLT_WAIT, NULL));
         Sleep(600); /* Aero fades new windows in */
         HDC dc = GetDC(NULL);
         const COLORREF got = GetPixel(dc, r.left + 20, r.bottom - 40);
         ReleaseDC(NULL, dc);
         expect(got == RGB(0, 255, 0), "screen", got);
         key_checks(dd, dev, target);
         indexed_checks(d3d, dev, target);
         IDirect3DDevice7_Release(dev);
      }
   }
   if (z) IDirectDrawSurface7_Release(z);
   if (target) IDirectDrawSurface7_Release(target);
   if (front) IDirectDrawSurface7_Release(front);
   IDirect3D7_Release(d3d);
   IDirectDraw7_Release(dd);
   printf("Direct3D 7: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
