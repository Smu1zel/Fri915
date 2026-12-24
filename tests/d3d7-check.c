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
