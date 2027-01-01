// MS-PL. Draws with more textures than fit into the GPU's address space at once (256 MB on most of these chips).
// The draws read seven and eight textures of 16 MB in turn, and a frame uses all of them. Seven alone leave the
// driver below its limit, so it has to notice before the next draw that another eight do not fit as well. If it sends
// more than fits, Windows takes the device away, which looks like D3DERR_DEVICELOST without a reason.
//
// memory-check [seconds] [window] [mixed]: fullscreen unless told otherwise, because the surfaces on the screen cannot
// move and so make it harder to find room for the rest. With "mixed", the textures have sizes between 4 KB and 16 MB
// and the draws pick them at random. Then the address space breaks up into small gaps, as it does in 3DMark06.
// gcc -O2 -Wall -static memory-check.c -o memory-check.exe -ld3d9 -luser32
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LARGE = 24, MIXED = 224, STAGES = 8, SIDE = 2048, WIDTH = 1280, HEIGHT = 1024, TARGET = 512 };

static unsigned checks, failures, count = LARGE;
static BOOL mixed;

// Few large and many small textures
static void size_of(int texture, UINT *width, UINT *height)
{
   static const UINT sizes[16][2] = {{2048, 2048}, {2048, 1536}, {2560, 1024}, {1024, 1792}, {1024, 1280}, {1024, 448}, {512, 512}, {256, 448},
                                     {256, 256}, {128, 256}, {128, 128}, {64, 128}, {64, 64}, {64, 32}, {32, 32}, {32, 32}};
   *width = mixed ? sizes[texture % 16][0] : SIDE;
   *height = mixed ? sizes[texture % 16][1] : SIDE;
}

static unsigned next(void)
{
   static unsigned seed = 1;
   seed = seed * 1103515245u + 12345u;
   return seed >> 16;
}

static BOOL expect(BOOL good, const char *what, HRESULT hr)
{
   checks++;
   if (good) return TRUE;
   if (failures++ < 10) printf("FAIL %s: %08lx\n", what, hr);
   return FALSE;
}

static BOOL succeeded(HRESULT hr, const char *what) { return expect(SUCCEEDED(hr), what, hr); }

#define OK(call) succeeded(call, #call)

// The textures add up, and none of them may reach the limit of a channel.
static DWORD color_of(int texture) { return 0x000001u * (texture % 7 + 1) << 8 * (texture % 3); }

static void draw(IDirect3DDevice9 *dev, IDirect3DTexture9 **textures, const int *picks, int stages, float top, float bottom)
{
   struct { float x, y, z, w, u, v; } quad[4] = {
      {0, top, 0, 1, 0, 0}, {TARGET, top, 0, 1, 1, 0}, {0, bottom, 0, 1, 0, 1}, {TARGET, bottom, 0, 1, 1, 1}};
   for (int i = 0; i < STAGES; i++) {
      IDirect3DDevice9_SetTexture(dev, i, i < stages ? (IDirect3DBaseTexture9 *)textures[picks[i]] : NULL);
      IDirect3DDevice9_SetTextureStageState(dev, i, D3DTSS_COLOROP, i >= stages ? D3DTOP_DISABLE : i ? D3DTOP_ADD : D3DTOP_SELECTARG1);
   }
   OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0])));
}

int main(int argc, char **argv)
{
   const DWORD seconds = argc > 1 ? atoi(argv[1]) : 10;
   const BOOL windowed = argc > 2 && !strcmp(argv[2], "window");
   mixed = argc > 2 && !strcmp(argv[argc - 1], "mixed");
   if (mixed) count = MIXED;
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *dev = NULL;
   IDirect3DTexture9 *textures[MIXED] = {0};
   IDirect3DSurface9 *target = NULL, *back = NULL, *copy = NULL;
   D3DPRESENT_PARAMETERS pp = {WIDTH, HEIGHT, D3DFMT_X8R8G8B8, 2};
   HRESULT hr = E_FAIL;
   HWND wnd = CreateWindowA("STATIC", "memory-check", WS_POPUP | WS_VISIBLE, 0, 0, WIDTH, HEIGHT, NULL, NULL, NULL, NULL);
   int frames = 0, first = 0;
   pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
   pp.Windowed = windowed;
   pp.hDeviceWindow = wnd;
   pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
   if (d3d) hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
   if (!expect(SUCCEEDED(hr), "CreateDevice", hr)) return 1;
   OK(IDirect3DDevice9_GetRenderTarget(dev, 0, &back));
   OK(IDirect3DDevice9_CreateRenderTarget(dev, TARGET, TARGET, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
   OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, TARGET, TARGET, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
   for (unsigned i = 0; i < count; i++) {
      IDirect3DSurface9 *s = NULL;
      UINT width, height;
      size_of(i, &width, &height);
      if (!OK(IDirect3DDevice9_CreateTexture(dev, width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &textures[i], NULL))) return 1;
      OK(IDirect3DTexture9_GetSurfaceLevel(textures[i], 0, &s));
      OK(IDirect3DDevice9_SetRenderTarget(dev, 0, s));
      OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, color_of(i), 1, 0));
      IDirect3DSurface9_Release(s);
   }
   IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
   IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
   for (int i = 0; i < STAGES; i++) {
      IDirect3DDevice9_SetTextureStageState(dev, i, D3DTSS_TEXCOORDINDEX, 0);
      IDirect3DDevice9_SetTextureStageState(dev, i, D3DTSS_COLORARG1, D3DTA_TEXTURE);
      IDirect3DDevice9_SetTextureStageState(dev, i, D3DTSS_COLORARG2, D3DTA_CURRENT);
   }
   const DWORD start = GetTickCount();
   while (GetTickCount() - start < seconds * 1000 && !failures) {
      enum { DRAWS = 64 };
      static int picks[DRAWS][STAGES];
      const int draws = mixed ? DRAWS : 8;
      MSG m;
      while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
      IDirect3DDevice9_SetRenderTarget(dev, 0, target);
      // A different start and a different step in every frame, so that the parts differ as well
      const int step = frames % 11 + 5;
      OK(IDirect3DDevice9_BeginScene(dev));
      for (int i = 0; i < draws; i++) {
         for (int k = 0; k < STAGES; k++) picks[i][k] = (mixed ? next() : first + i * step + k) % count;
         draw(dev, textures, picks[i], STAGES - 1 + i % 2, (float)(i * TARGET / draws), (float)((i + 1) * TARGET / draws));
      }
      OK(IDirect3DDevice9_EndScene(dev));
      if (frames % 16 == 0 && OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy))) {
         D3DLOCKED_RECT l;
         if (OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY))) {
            for (int i = 0; i < draws; i++) {
               DWORD want = 0;
               for (int k = 0; k < STAGES - 1 + i % 2; k++) want += color_of(picks[i][k]);
               const DWORD got = ((DWORD *)((BYTE *)l.pBits + (i * TARGET / draws + 4) * l.Pitch))[100] & 0xffffff;
               if (!expect(got == want, "color", got)) printf("  frame %d, draw %d: %06lx instead of %06lx\n", frames, i, got, want);
            }
            IDirect3DSurface9_UnlockRect(copy);
         }
      }
      OK(IDirect3DDevice9_StretchRect(dev, target, NULL, back, NULL, D3DTEXF_NONE));
      OK(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL));
      first += 5;
      frames++;
   }
   printf("%d frames, %u checks, %u failures\n", frames, checks, failures);
   return failures != 0;
}