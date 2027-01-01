/* MS-PL. Short Direct3D 8 test: clear, transformed and untransformed triangles, a
 * managed texture, vertex shaders, pixel readback, presenting, and the removal of the
 * device, after which Windows unloads the driver. */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d8.h>

static int failures, checks;
static void expect(int ok, const char *what, unsigned long value)
{
   checks++;
   if (!ok) { failures++; printf("FAIL %s: %08lx\n", what, value); }
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), #call, hr_); } while (0)

static IDirect3DDevice8 *dev;
static IDirect3DSurface8 *back, *copy;

static void is(int x, int y, DWORD want)
{
   D3DLOCKED_RECT l;
   OK(IDirect3DDevice8_CopyRects(dev, back, NULL, 0, copy, NULL));
   const HRESULT hr = IDirect3DSurface8_LockRect(copy, &l, NULL, D3DLOCK_READONLY);
   expect(SUCCEEDED(hr), "lock", hr);
   if (FAILED(hr)) return;
   const DWORD got = ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x];
   IDirect3DSurface8_UnlockRect(copy);
   int ok = 1;
   for (int s = 0; s < 24; s += 8) ok = ok && abs((int)(got >> s & 255) - (int)(want >> s & 255)) <= 3;
   if (!ok) printf("  at %d,%d wanted %06lx\n", x, y, want);
   expect(ok, "pixel", got);
}

/* Ends the test when the driver does not return. Windows unloads the driver together with the device, and
 * holds a lock during that. ExitProcess would wait for the same lock. */
static DWORD WINAPI watchdog(void *unused)
{
   Sleep(30000);
   printf("FAIL the test did not end within 30 seconds\n");
   fflush(stdout);
   TerminateProcess(GetCurrentProcess(), 3);
   return 0;
}

/* Draws with several vertex shaders, each of which has its own declaration. The runtime never deletes some
 * of these declarations, so the driver has to do it when it removes the device. */
static void shaders(IDirect3D8 *d3d, HWND w, D3DPRESENT_PARAMETERS *pp)
{
   /* vs.1.1: mov oPos, v0; mov oD0, v1 */
   static const DWORD code[] = {0xfffe0101, 0x00000001, 0xc00f0000, 0x90e40000, 0x00000001, 0xd00f0000, 0x90e40001, 0x0000ffff};
   static const DWORD decl[4][5] = {
      {0x20000000, 0x40030000, 0x40040001, 0xffffffff}, /* v0 float4, v1 color */
      {0x20000000, 0x40030000, 0x40040001, 0x40010002, 0xffffffff}, /* and v2 float2 */
      {0x20000000, 0x40030000, 0x40040001, 0x40020002, 0xffffffff}, /* and v2 float3 */
      {0x20000000, 0x40030000, 0x40040001, 0x40000002, 0xffffffff}, /* and v2 float1 */
   };
   static const struct { float x, y, z, w; DWORD c; float more[3]; } v[3] = {
      {-1, -1, 0, 1, 0xff3060c0}, {-1, 3, 0, 1, 0xff3060c0}, {3, -1, 0, 1, 0xff3060c0}};
   HRESULT hr = IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, pp, &dev);
   expect(SUCCEEDED(hr), "CreateDevice for shaders", hr);
   if (SUCCEEDED(hr)) {
      OK(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &back));
      OK(IDirect3DDevice8_CreateImageSurface(dev, 256, 256, D3DFMT_X8R8G8B8, &copy));
      IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
      for (int i = 0; i < 4; i++) {
         DWORD shader = 0;
         OK(IDirect3DDevice8_CreateVertexShader(dev, decl[i], code, &shader, 0));
         OK(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0));
         OK(IDirect3DDevice8_BeginScene(dev));
         OK(IDirect3DDevice8_SetVertexShader(dev, shader));
         OK(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0])));
         OK(IDirect3DDevice8_EndScene(dev));
         is(100, 100, 0x3060c0);
      }
      OK(IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL));
      IDirect3DSurface8_Release(back);
      IDirect3DSurface8_Release(copy);
      const ULONG left = IDirect3DDevice8_Release(dev);
      expect(!left, "references", left);
   }
}

int main(void)
{
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* No crash dialog to close by hand */
   CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
   IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
   if (!d3d) return printf("no Direct3D 8\n"), 2;
   D3DCAPS8 c;
   OK(IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &c));
   printf("Direct3D 8: vs %lx ps %lx texture %lu\n", c.VertexShaderVersion & 0xffff, c.PixelShaderVersion & 0xffff, c.MaxTextureWidth);
   HWND w = CreateWindowExA(WS_EX_TOPMOST, "static", "d3d8-check", WS_CAPTION | WS_VISIBLE, 80, 80, 280, 300, 0, 0, 0, 0);
   D3DPRESENT_PARAMETERS pp = {0};
   pp.BackBufferWidth = pp.BackBufferHeight = 256;
   pp.BackBufferFormat = D3DFMT_X8R8G8B8;
   pp.SwapEffect = D3DSWAPEFFECT_COPY;
   pp.Windowed = TRUE;
   pp.EnableAutoDepthStencil = TRUE;
   pp.AutoDepthStencilFormat = D3DFMT_D16;
   HRESULT hr = IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
   expect(SUCCEEDED(hr), "CreateDevice", hr);
   if (SUCCEEDED(hr)) {
      OK(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &back));
      OK(IDirect3DDevice8_CreateImageSurface(dev, 256, 256, D3DFMT_X8R8G8B8, &copy));
      OK(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff204060, 1, 0));
      is(5, 5, 0x204060);
      OK(IDirect3DDevice8_BeginScene(dev));
      IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
      IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
      const struct { float x, y, z, w; DWORD c; float u, v; } s[3] = {
         {-.5f, -.5f, 0, 1, 0xffff8000, 0, 0}, {511.5f, -.5f, 0, 1, 0xffff8000, 2, 0}, {-.5f, 127.5f, 0, 1, 0xffff8000, 0, 1}};
      OK(IDirect3DDevice8_SetVertexShader(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1));
      OK(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, s, sizeof(s[0])));
      is(20, 20, 0xff8000);
      is(20, 200, 0x204060);
      IDirect3DTexture8 *tex = NULL;
      D3DLOCKED_RECT l;
      OK(IDirect3DDevice8_CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex));
      if (tex && SUCCEEDED(IDirect3DTexture8_LockRect(tex, 0, &l, NULL, 0))) {
         for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = 0xff00ff00;
         IDirect3DTexture8_UnlockRect(tex, 0);
         IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex);
         IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
         OK(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, s, sizeof(s[0])));
         is(20, 20, 0x00ff00);
      }
      OK(IDirect3DDevice8_EndScene(dev));
      OK(IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL));
      POINT p = {20, 20};
      ClientToScreen(w, &p);
      Sleep(600); /* Aero fades new windows in */
      HDC dc = GetDC(NULL);
      const COLORREF got = GetPixel(dc, p.x, p.y);
      ReleaseDC(NULL, dc);
      expect(GetGValue(got) > 250 && GetRValue(got) < 5, "screen", got);
      IDirect3DDevice8_SetTexture(dev, 0, NULL);
      if (tex) IDirect3DTexture8_Release(tex);
      IDirect3DSurface8_Release(back);
      IDirect3DSurface8_Release(copy);
      const ULONG left = IDirect3DDevice8_Release(dev);
      expect(!left, "references", left);
   }
   for (int i = 0; i < 3; i++) shaders(d3d, w, &pp);
   IDirect3D8_Release(d3d);
   printf("Direct3D 8: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
