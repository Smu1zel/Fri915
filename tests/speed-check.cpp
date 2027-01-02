// SPDX-License-Identifier: MS-PL
// Measures how fast the installed driver draws, to compare it with another driver or another version on the same PC.
//   speed-check [d3d] [gl] [gdi] [video]      all of them without an argument, in about a minute
// Each line has the name, the unit, the speed (the middle one of five rounds), the slowest and the fastest round, a pixel of the
// result, and how much of one processor the program needed. Two drivers should give nearly the same pixel. If they do not, one of
// them draws something else, and their speeds cannot be compared.
// After each measurement the test also looks at the picture that it left behind. If that is wrong, the line says so instead of giving a
// speed, and the test counts a failure, because a driver that leaves work out would only seem fast.
// It uses only public interfaces, so that it runs with every driver. Keep other programs closed, and keep the same screen mode.
// Build: g++ -O2 -static -o speed-check.exe speed-check.cpp -ld3d9 -ldxva2 -lopengl32 -lgdi32 -lmsimg32 -ldwmapi -lole32
#define _WIN32_WINNT 0x0601
#define INITGUID
#include <windows.h>
#include <d3d9.h>
#include <dwmapi.h>
#include <dxva2api.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <functional>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "speed-shaders.h"

static const int SIDE = 1024, QUADS = 16, GRID = 128, TEXTURE = 256, ROUNDS = 5;
static const double ROUND_MS = 200;
static int failures;
#define OK(call) do { const HRESULT hr_ = (call); if (FAILED(hr_)) { failures++; printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

static double milliseconds()
{
   LARGE_INTEGER f, t;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&t);
   return t.QuadPart * 1e3 / f.QuadPart;
}

static double processor_ms()
{
   FILETIME made, ended;
   ULARGE_INTEGER kernel, user;
   GetProcessTimes(GetCurrentProcess(), &made, &ended, (FILETIME *)&kernel, (FILETIME *)&user);
   return (kernel.QuadPart + user.QuadPart) / 1e4;
}

// Draw does Amount units of work. Finish waits until the graphics chip has done everything. Both belong to the measured time, because
// a driver may return from a call long before the work is done. Color reads a pixel after a single Draw. Right looks at the picture
// after the last round.
static void measure(const char *name, const char *unit, double amount, const std::function<void()> &draw,
                    const std::function<void()> &finish, const std::function<DWORD()> &color, const std::function<bool()> &right)
{
   draw(); // The first time includes the work of compiling shaders and moving textures.
   finish();
   const DWORD pixel = color ? color() : 0;
   int count = 1;
   for (;;) {
      const double start = milliseconds();
      for (int i = 0; i < count; i++) draw();
      finish();
      const double took = milliseconds() - start;
      if (took >= ROUND_MS / 2) {
         count = std::max(1, (int)(count * ROUND_MS / took));
         break;
      }
      count *= 2;
   }
   std::vector<double> speeds;
   const double begun = milliseconds(), busy = processor_ms();
   for (int round = 0; round < ROUNDS; round++) {
      const double start = milliseconds();
      for (int i = 0; i < count; i++) draw();
      finish();
      speeds.push_back(amount * count * 1e3 / (milliseconds() - start));
   }
   const double used = (processor_ms() - busy) * 100 / (milliseconds() - begun);
   if (!right()) {
      failures++;
      printf("%-28s|FAIL the picture is wrong, so the speed does not count\n", name);
      fflush(stdout);
      return;
   }
   std::sort(speeds.begin(), speeds.end());
   printf("%-28s|%-10s|%10.1f|%10.1f|%10.1f|%06lx|%3.0f%%\n", name, unit, speeds[ROUNDS / 2], speeds[0], speeds[ROUNDS - 1],
          pixel & 0xffffff, used);
   fflush(stdout);
}

static void handle_messages()
{
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

static HWND make_window(int w, int h)
{
   static HWND before;
   if (before) ShowWindow(before, SW_HIDE); // Nothing may cover the new one.
   WNDCLASSA c = {};
   c.style = CS_OWNDC;
   c.lpfnWndProc = DefWindowProcA;
   c.hInstance = GetModuleHandleA(NULL);
   c.lpszClassName = "speed-check";
   RegisterClassA(&c);
   const HWND window = CreateWindowExA(WS_EX_TOPMOST, c.lpszClassName, "speed-check", WS_POPUP | WS_VISIBLE, 0, 0, w, h, NULL, NULL,
                                       c.hInstance, NULL);
   before = window;
   handle_messages();
   return window;
}

// Whether the points of a window show these colors. With Aero it takes a moment until a picture is on the screen.
static bool on_screen(HWND window, const std::vector<std::pair<POINT, DWORD>> &points)
{
   const double start = milliseconds();
   for (;;) {
      handle_messages();
      Sleep(20);
      bool same = true;
      const HDC dc = GetDC(NULL);
      for (auto [p, want] : points) {
         ClientToScreen(window, &p);
         const COLORREF c = GetPixel(dc, p.x, p.y);
         // A screen with 16 bits rounds the colors.
         same = same && abs(GetRValue(c) - (int)(want >> 16 & 255)) <= 8 && abs(GetGValue(c) - (int)(want >> 8 & 255)) <= 8 &&
                abs(GetBValue(c) - (int)(want & 255)) <= 8;
      }
      ReleaseDC(NULL, dc);
      if (same || milliseconds() - start > 1000) return same;
   }
}

static const POINT WINDOW_POINTS[] = {{20, 20}, {320, 240}, {610, 30}, {150, 440}, {630, 470}};

// A picture with detail everywhere, so that no driver can treat it as a single color
static DWORD texel(int x, int y) { return 0xff000000 | (x * 7 & 255) << 16 | (y * 5 & 255) << 8 | ((x ^ y) & 255); }

struct LIT { float x, y, z, nx, ny, nz, u, v; };

// A bent sheet of GRID x GRID x 2 triangles between -1 and 1
static void make_grid(std::vector<LIT> &v, std::vector<WORD> &index)
{
   for (int y = 0; y <= GRID; y++)
      for (int x = 0; x <= GRID; x++) {
         const float fx = x * 2.f / GRID - 1, fy = y * 2.f / GRID - 1;
         v.push_back({fx, fy, 0.5f + 0.1f * sinf(fx * 3), -0.3f * cosf(fx * 3), 0, -0.95f, fx, fy});
      }
   for (int y = 0; y < GRID; y++)
      for (int x = 0; x < GRID; x++) {
         const WORD a = (WORD)(y * (GRID + 1) + x), b = (WORD)(a + GRID + 1);
         const WORD two[] = {a, b, (WORD)(a + 1), (WORD)(a + 1), b, (WORD)(b + 1)};
         index.insert(index.end(), two, two + 6);
      }
}

// ---- Direct3D 9 ----

static IDirect3DDevice9 *dev;
static IDirect3DSurface9 *target, *copied;
static IDirect3DQuery9 *fences[3];
static int fence;

static void wait_for(IDirect3DQuery9 *q)
{
   while (q->GetData(NULL, 0, D3DGETDATA_FLUSH) == S_FALSE) SwitchToThread();
}

// Like a game, the program stays at most three steps ahead of the chip.
static void step_done()
{
   fence = (fence + 1) % 3;
   wait_for(fences[fence]);
   fences[fence]->Issue(D3DISSUE_END);
}

static void d3d_finish()
{
   for (IDirect3DQuery9 *q : fences) wait_for(q);
}

static DWORD d3d_color()
{
   D3DLOCKED_RECT l;
   OK(dev->GetRenderTargetData(target, copied));
   if (FAILED(copied->LockRect(&l, NULL, D3DLOCK_READONLY))) return 0;
   const DWORD c = ((DWORD *)((BYTE *)l.pBits + 500 * l.Pitch))[500];
   copied->UnlockRect();
   return c;
}

static bool make_device(HWND window)
{
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (!d3d) return false;
   D3DADAPTER_IDENTIFIER9 id;
   d3d->GetAdapterIdentifier(0, 0, &id);
   D3DDISPLAYMODE mode;
   d3d->GetAdapterDisplayMode(0, &mode);
   printf("driver: %s, %s %u.%u.%u.%u, %ux%u %u Hz\n", id.Description, id.Driver, HIWORD(id.DriverVersion.HighPart),
          LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart), mode.Width,
          mode.Height, mode.RefreshRate);
   D3DPRESENT_PARAMETERS p = {};
   p.Windowed = TRUE;
   p.SwapEffect = D3DSWAPEFFECT_DISCARD;
   p.BackBufferFormat = D3DFMT_X8R8G8B8;
   p.BackBufferWidth = 640;
   p.BackBufferHeight = 480;
   p.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
   const HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &dev);
   if (FAILED(hr)) {
      failures++;
      printf("FAIL no Direct3D device: %08lx\n", hr);
      return false;
   }
   for (IDirect3DQuery9 *&q : fences) {
      OK(dev->CreateQuery(D3DQUERYTYPE_EVENT, &q));
      q->Issue(D3DISSUE_END);
   }
   return true;
}

static void test_d3d(HWND window)
{
   struct SCREEN { float x, y, z, w; DWORD color; float u, v; };
   const DWORD SCREEN_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, LIT_FVF = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
   IDirect3DSurface9 *depth, *back, *other;
   OK(dev->GetRenderTarget(0, &back));
   OK(dev->CreateRenderTarget(SIDE, SIDE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
   OK(dev->CreateRenderTarget(SIDE, SIDE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &other, NULL));
   OK(dev->CreateOffscreenPlainSurface(SIDE, SIDE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copied, NULL));
   OK(dev->CreateDepthStencilSurface(SIDE, SIDE, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &depth, NULL));
   OK(dev->SetRenderTarget(0, target));
   OK(dev->SetDepthStencilSurface(depth));

   // Quads over the whole target, each in another color
   IDirect3DVertexBuffer9 *quads, *mesh, *moving;
   IDirect3DIndexBuffer9 *order;
   void *data;
   std::vector<SCREEN> s;
   for (int i = 0; i < QUADS; i++) {
      const DWORD c = 0x40000000 | (i * 15) << 16 | (255 - i * 9) << 8 | (i * 3 + 40);
      const float z = 0.9f, u = SIDE / (float)TEXTURE;
      const SCREEN q[] = {{-.5f, -.5f, z, 1, c, 0, 0},         {SIDE - .5f, -.5f, z, 1, c, u, 0}, {-.5f, SIDE - .5f, z, 1, c, 0, u},
                          {SIDE - .5f, -.5f, z, 1, c, u, 0}, {SIDE - .5f, SIDE - .5f, z, 1, c, u, u}, {-.5f, SIDE - .5f, z, 1, c, 0, u}};
      s.insert(s.end(), q, q + 6);
   }
   const UINT size = (UINT)(s.size() * sizeof(SCREEN));
   OK(dev->CreateVertexBuffer(size, D3DUSAGE_WRITEONLY, SCREEN_FVF, D3DPOOL_DEFAULT, &quads, NULL));
   OK(quads->Lock(0, 0, &data, 0));
   memcpy(data, s.data(), size);
   quads->Unlock();

   std::vector<LIT> v;
   std::vector<WORD> index;
   make_grid(v, index);
   OK(dev->CreateVertexBuffer((UINT)(v.size() * sizeof(LIT)), D3DUSAGE_WRITEONLY, LIT_FVF, D3DPOOL_DEFAULT, &mesh, NULL));
   OK(mesh->Lock(0, 0, &data, 0));
   memcpy(data, v.data(), v.size() * sizeof(LIT));
   mesh->Unlock();
   OK(dev->CreateIndexBuffer((UINT)index.size() * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &order, NULL));
   OK(order->Lock(0, 0, &data, 0));
   memcpy(data, index.data(), index.size() * 2);
   order->Unlock();
   OK(dev->CreateVertexBuffer((UINT)(v.size() * sizeof(LIT)), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, LIT_FVF, D3DPOOL_DEFAULT, &moving, NULL));

   IDirect3DTexture9 *textures[4], *live;
   for (IDirect3DTexture9 *&t : textures) {
      OK(dev->CreateTexture(TEXTURE, TEXTURE, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL));
      for (UINT level = 0; level < t->GetLevelCount(); level++) {
         D3DLOCKED_RECT l;
         OK(t->LockRect(level, &l, NULL, 0));
         for (int y = 0; y < TEXTURE >> level; y++)
            for (int x = 0; x < TEXTURE >> level; x++) ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = texel(x << level, y << level);
         t->UnlockRect(level);
      }
   }
   std::vector<DWORD> upload(512 * 512);
   for (int i = 0; i < 512 * 512; i++) upload[i] = texel(i % 512, i / 512);
   OK(dev->CreateTexture(512, 512, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &live, NULL));

   // The shaders are for shader model 3, which Gen 3 does not have. Their measurements are left out there.
   D3DCAPS9 caps;
   OK(dev->GetDeviceCaps(&caps));
   const bool model3 = caps.VertexShaderVersion >= D3DVS_VERSION(3, 0) && caps.PixelShaderVersion >= D3DPS_VERSION(3, 0);
   IDirect3DVertexShader9 *lit = NULL;
   IDirect3DPixelShader9 *plain = NULL, *work = NULL, *blur = NULL;
   if (model3) {
      OK(dev->CreateVertexShader(vs_lit, &lit));
      OK(dev->CreatePixelShader(ps_plain, &plain));
      OK(dev->CreatePixelShader(ps_work, &work));
      OK(dev->CreatePixelShader(ps_blur, &blur));
   } else
      printf("no shader model 3: three measurements are left out, and \"new states\" does not change the shader\n");
   static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
                                                {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
                                                {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
   IDirect3DVertexDeclaration9 *layout;
   OK(dev->CreateVertexDeclaration(elements, &layout));

   OK(dev->BeginScene());
   dev->SetRenderState(D3DRS_LIGHTING, FALSE);
   dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
   dev->SetRenderState(D3DRS_ZENABLE, FALSE);
   dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
   dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
   for (int i = 0; i < 4; i++) {
      dev->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
      dev->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
      dev->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
      dev->SetTextureStageState(i, D3DTSS_TEXCOORDINDEX, 0);
      dev->SetTextureStageState(i, D3DTSS_COLOROP, i ? D3DTOP_ADDSMOOTH : D3DTOP_MODULATE);
      dev->SetTextureStageState(i, D3DTSS_COLORARG1, D3DTA_TEXTURE);
      dev->SetTextureStageState(i, D3DTSS_COLORARG2, D3DTA_CURRENT);
      dev->SetTextureStageState(i, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); // That of the vertices
   }
   const auto colors_only = [] {
      for (int i = 0; i < 4; i++) dev->SetTexture(i, NULL);
      dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
      dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
   };
   const auto with_textures = [&](int count) {
      for (int i = 0; i < count; i++) {
         dev->SetTexture(i, textures[i]);
         dev->SetTextureStageState(i, D3DTSS_COLOROP, i ? D3DTOP_ADDSMOOTH : D3DTOP_MODULATE);
      }
      if (count < 4) dev->SetTextureStageState(count, D3DTSS_COLOROP, D3DTOP_DISABLE);
   };
   // Shows tells whether the pixel that d3d_color reads changes. Before draws something first, which is not measured.
   const auto run = [](const char *name, const char *unit, double amount, const std::function<void()> &draw, bool shows = true,
                       const std::function<void()> &before = [] {}) {
      dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff102030, 1, 0);
      const DWORD empty = d3d_color();
      before();
      measure(name, unit, amount, [&] { draw(); step_done(); }, d3d_finish, d3d_color, [&] { return (d3d_color() != empty) == shows; });
   };
   const double area = SIDE * (double)SIDE * QUADS / 1e6;
   const std::function<void()> cover = [&] { dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, QUADS * 2); };
   dev->SetFVF(SCREEN_FVF);
   dev->SetStreamSource(0, quads, 0, sizeof(SCREEN));

   colors_only();
   run("d3d fill", "Mpixel/s", area, cover);
   dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
   run("d3d blend", "Mpixel/s", area, cover);
   dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
   dev->SetRenderState(D3DRS_ZENABLE, TRUE);
   run("d3d fill with depth", "Mpixel/s", area, [&] {
      dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
      cover();
   });
   run("d3d hidden pixels", "Mpixel/s", area, [&] {
      dev->Clear(0, NULL, D3DCLEAR_ZBUFFER, 0, 0.5f, 0);
      cover();
   }, false);
   dev->SetRenderState(D3DRS_ZENABLE, FALSE);
   run("d3d clear color and depth", "Mpixel/s", SIDE * (double)SIDE * 8 / 1e6, [] {
      for (int i = 0; i < 8; i++) dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff405060 + i, 1, 0);
   });
   with_textures(1);
   run("d3d texture", "Mpixel/s", area, cover);
   // The same picture with more texels per pixel
   const auto scaled = [&](const char *name, float x, float y) {
      std::vector<SCREEN> more(s);
      for (SCREEN &p : more) p.u *= x, p.v *= y;
      IDirect3DVertexBuffer9 *b;
      OK(dev->CreateVertexBuffer(size, D3DUSAGE_WRITEONLY, SCREEN_FVF, D3DPOOL_DEFAULT, &b, NULL));
      OK(b->Lock(0, 0, &data, 0));
      memcpy(data, more.data(), size);
      b->Unlock();
      dev->SetStreamSource(0, b, 0, sizeof(SCREEN));
      run(name, "Mpixel/s", area, cover);
      dev->SetStreamSource(0, quads, 0, sizeof(SCREEN));
      b->Release();
   };
   // A surface that is seen from the side, with eight times as many texels from left to right as from top to
   // bottom. The chip chooses between the two filters by the shorter direction, which is not reduced in size
   // here. Intel's driver therefore uses D3DSAMP_MAGFILTER and takes a single sample if that is set to
   // D3DTEXF_LINEAR, whereas Fri915 filters with all samples in either case. Both filters are set, so that all
   // drivers do the same work.
   dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
   dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_ANISOTROPIC);
   dev->SetSamplerState(0, D3DSAMP_MAXANISOTROPY, 16);
   scaled("d3d texture, anisotropic", 8, 1);
   dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
   dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
   with_textures(4);
   run("d3d four textures", "Mpixel/s", area, cover);
   scaled("d3d four textures, mipmaps", 1.2f, 1.2f); // Between two mipmaps, as most textures in games
   if (model3) {
      dev->SetPixelShader(blur);
      run("d3d shader, nine samples", "Mpixel/s", area, cover);
      dev->SetPixelShader(work);
      run("d3d shader, arithmetic", "Mpixel/s", area, cover);
      dev->SetPixelShader(NULL);
   }

   // Many small triangles in a quarter of the target
   const D3DVIEWPORT9 all = {0, 0, SIDE, SIDE, 0, 1}, small = {384, 384, 256, 256, 0, 1};
   D3DMATRIX one = {};
   one._11 = one._22 = one._33 = one._44 = 1;
   for (D3DTRANSFORMSTATETYPE t : {D3DTS_VIEW, D3DTS_PROJECTION, D3DTS_WORLD}) dev->SetTransform(t, &one);
   D3DLIGHT9 light = {};
   light.Type = D3DLIGHT_DIRECTIONAL;
   light.Diffuse = {1, 0.8f, 0.6f, 1};
   light.Direction = {0.2f, 0.1f, 1};
   D3DMATERIAL9 material = {};
   material.Diffuse = {1, 1, 1, 1};
   dev->SetLight(0, &light);
   dev->LightEnable(0, TRUE);
   dev->SetMaterial(&material);
   dev->SetViewport(&small);
   dev->SetFVF(LIT_FVF);
   dev->SetIndices(order);
   dev->SetStreamSource(0, mesh, 0, sizeof(LIT));
   dev->SetRenderState(D3DRS_ZENABLE, TRUE);
   dev->SetRenderState(D3DRS_LIGHTING, TRUE);
   with_textures(1);
   const double triangles = GRID * GRID * 2 / 1e6;
   const std::function<void()> sheet = [&] {
      dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, (UINT)v.size(), 0, GRID * GRID * 2);
   };
   run("d3d small lit triangles", "Mtri/s", triangles * 4, [&] { for (int i = 0; i < 4; i++) sheet(); });
   dev->SetRenderState(D3DRS_LIGHTING, FALSE);
   dev->SetVertexShader(lit);
   dev->SetVertexDeclaration(layout);
   dev->SetPixelShader(plain);
   const float constants[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, // Place
                              0, 0, -2, .4f, 2, 0, -2, .3f, 0, 2, -1, .2f, -2, -2, -1, .3f};
   dev->SetVertexShaderConstantF(0, constants, 8);
   if (model3) run("d3d shader, vertices", "Mtri/s", triangles * 4, [&] { for (int i = 0; i < 4; i++) sheet(); });
   dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
   run("d3d culled triangles", "Mtri/s", triangles * 4, [&] { for (int i = 0; i < 4; i++) sheet(); }, false);
   dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
   dev->SetVertexShader(NULL);
   dev->SetPixelShader(NULL);
   dev->SetFVF(LIT_FVF);

   // What the driver itself costs: each draw has only twelve triangles.
   const auto piece = [&](int i) { dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, (UINT)v.size(), (i + 800) * 36, 12); };
   run("d3d small draws", "draws/s", 1000, [&] { for (int i = 0; i < 1000; i++) piece(i); });
   run("d3d small draws, moved", "draws/s", 1000, [&] {
      D3DMATRIX m = one;
      for (int i = 0; i < 1000; i++) {
         m._41 = (i & 31) / 1000.f;
         dev->SetTransform(D3DTS_WORLD, &m);
         piece(i);
      }
   });
   dev->SetTransform(D3DTS_WORLD, &one);
   run("d3d small draws, new states", "draws/s", 1000, [&] {
      for (int i = 0; i < 1000; i++) {
         dev->SetTexture(0, textures[i & 3]);
         dev->SetRenderState(D3DRS_ALPHABLENDENABLE, i & 1);
         dev->SetPixelShader(i & 2 ? blur : NULL);
         piece(i);
      }
   });
   dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
   dev->SetPixelShader(NULL);
   with_textures(1);

   // What goes from the processor to the chip and back
   const double bytes = v.size() * sizeof(LIT) / 1e6;
   dev->SetStreamSource(0, moving, 0, sizeof(LIT));
   run("d3d new vertices", "MB/s", bytes, [&] {
      if (SUCCEEDED(moving->Lock(0, 0, &data, D3DLOCK_DISCARD))) {
         memcpy(data, v.data(), v.size() * sizeof(LIT));
         moving->Unlock();
      }
      sheet();
   });
   dev->SetViewport(&all);
   dev->SetRenderState(D3DRS_ZENABLE, FALSE);
   dev->SetFVF(SCREEN_FVF);
   dev->SetStreamSource(0, quads, 0, sizeof(SCREEN));
   colors_only();
   std::vector<SCREEN> tiles;
   for (int i = 0; i < 1000; i++)
      for (int k = 0; k < 6; k++) {
         SCREEN p = s[i % QUADS * 6 + k];
         p.x = (p.x > 0 ? 16 : 0) + i % 40 * 20 + 90 - .5f;
         p.y = (p.y > 0 ? 16 : 0) + i / 40 * 20 + 250 - .5f;
         tiles.push_back(p);
      }
   run("d3d vertices of the program", "draws/s", 1000, [&] {
      for (int i = 0; i < 1000; i++) dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, &tiles[i * 6], sizeof(SCREEN));
   });
   dev->SetStreamSource(0, quads, 0, sizeof(SCREEN));
   with_textures(1);
   dev->SetTexture(0, live);
   run("d3d new texture", "MB/s", 512 * 512 * 4 / 1e6, [&] {
      D3DLOCKED_RECT l;
      if (SUCCEEDED(live->LockRect(0, &l, NULL, D3DLOCK_DISCARD))) {
         for (int y = 0; y < 512; y++) memcpy((BYTE *)l.pBits + y * l.Pitch, &upload[y * 512], 2048);
         live->UnlockRect(0);
      }
      dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
   });
   colors_only();
   run("d3d read back", "MB/s", SIDE * SIDE * 4 / 1e6, [] { d3d_color(); }, false);
   const RECT half = {0, 0, SIDE / 2, SIDE / 2};
   run("d3d stretched copy", "Mpixel/s", SIDE * (double)SIDE * 8 / 1e6, [&] {
      for (int i = 0; i < 4; i++) {
         dev->StretchRect(target, &half, other, NULL, D3DTEXF_LINEAR);
         dev->StretchRect(other, &half, target, NULL, D3DTEXF_LINEAR);
      }
   }, true, [] { dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2); });
   dev->EndScene();

   OK(dev->SetRenderTarget(0, back));
   OK(dev->SetDepthStencilSurface(NULL));
   const auto show = [&] {
      dev->BeginScene();
      dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
      dev->EndScene();
      dev->Present(NULL, NULL, NULL, NULL);
   };
   // The last picture has to arrive on the screen. Another color than before shows that this one does.
   const auto arrives = [&] {
      std::vector<std::pair<POINT, DWORD>> points;
      dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xff3060c0, 1, 0);
      dev->Present(NULL, NULL, NULL, NULL);
      for (const POINT p : WINDOW_POINTS) points.push_back({p, 0x3060c0});
      if (!on_screen(window, points)) return false;
      show();
      for (auto &p : points) p.second = 0x00ff28; // The first of the quads, without a texture
      return on_screen(window, points);
   };
   measure("d3d pictures in a window", "pictures/s", 1, show, [] { step_done(); d3d_finish(); }, nullptr, arrives);
}

// ---- Video ----

static void test_video()
{
   IDirectXVideoProcessorService *service = NULL;
   if (FAILED(DXVA2CreateVideoService(dev, IID_IDirectXVideoProcessorService, (void **)&service))) {
      printf("no video processor service\n");
      return;
   }
   static const struct { const char *name; UINT w, h, outw, outh; bool interlaced; } kinds[] = {
      {"video 1080p to the screen", 1920, 1080, 1920, 1080, false},
      {"video 720p, enlarged", 1280, 720, 1920, 1080, false},
      {"video 576i, deinterlaced", 720, 576, 1920, 1080, true},
      {"video 1080i, deinterlaced", 1920, 1080, 1920, 1080, true}};
   for (const auto &k : kinds) {
      DXVA2_VideoDesc desc = {};
      desc.SampleWidth = k.w;
      desc.SampleHeight = k.h;
      desc.Format = (D3DFORMAT)MAKEFOURCC('N', 'V', '1', '2');
      desc.InputSampleFreq = {25, 1};
      desc.OutputFrameFreq = {k.interlaced ? 50u : 25u, 1};
      desc.SampleFormat.SampleFormat = k.interlaced ? DXVA2_SampleFieldInterleavedEvenFirst : DXVA2_SampleProgressiveFrame;
      desc.SampleFormat.NominalRange = DXVA2_NominalRange_16_235;
      desc.SampleFormat.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
      desc.SampleFormat.VideoChromaSubsampling = DXVA2_VideoChromaSubsampling_MPEG2;
      UINT count = 0;
      GUID *ids = NULL;
      DXVA2_VideoProcessorCaps caps = {};
      IDirectXVideoProcessor *processor = NULL;
      if (SUCCEEDED(service->GetVideoProcessorDeviceGuids(&desc, &count, &ids)))
         for (UINT i = 0; i < count && !processor; i++) {
            // The first one is the best, unless it is the one of Windows that uses the processor.
            if (ids[i] == DXVA2_VideoProcSoftwareDevice) continue;
            if (FAILED(service->GetVideoProcessorCaps(ids[i], &desc, D3DFMT_X8R8G8B8, &caps))) continue;
            if (SUCCEEDED(service->CreateVideoProcessor(ids[i], &desc, D3DFMT_X8R8G8B8, 0, &processor)))
               printf("%s: processor %08lx, %u pictures before and %u after\n", k.name, ids[i].Data1, caps.NumBackwardRefSamples,
                      caps.NumForwardRefSamples);
         }
      CoTaskMemFree(ids);
      if (!processor) {
         printf("%s: no processor in the chip\n", k.name);
         continue;
      }
      const int before = caps.NumBackwardRefSamples, samples = before + 1 + caps.NumForwardRefSamples;
      std::vector<IDirect3DSurface9 *> in(samples);
      IDirect3DSurface9 *out = NULL, *read = NULL;
      OK(service->CreateSurface(k.w, k.h, samples - 1, desc.Format, caps.InputPool, 0, DXVA2_VideoSoftwareRenderTarget, in.data(), NULL));
      OK(dev->CreateRenderTarget(k.outw, k.outh, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &out, NULL));
      OK(dev->CreateOffscreenPlainSurface(k.outw, k.outh, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &read, NULL));
      for (IDirect3DSurface9 *surface : in) {
         D3DLOCKED_RECT l;
         if (!surface || FAILED(surface->LockRect(&l, NULL, 0))) continue;
         for (UINT y = 0; y < k.h * 3 / 2; y++)
            for (UINT x = 0; x < k.w; x++)
               ((BYTE *)l.pBits)[y * l.Pitch + x] = y < k.h ? (BYTE)(40 + (x / 8 + y / 8) % 160) : (BYTE)(100 + x / 64);
         surface->UnlockRect();
      }
      std::vector<DXVA2_VideoSample> list(samples);
      const LONGLONG length = 400000;
      for (int i = 0; i < samples; i++) {
         list[i].Start = i * length;
         list[i].End = (i + 1) * length;
         list[i].SampleFormat = desc.SampleFormat;
         list[i].SrcSurface = in[i];
         SetRect(&list[i].SrcRect, 0, 0, k.w, k.h);
         SetRect(&list[i].DstRect, 0, 0, k.outw, k.outh);
         list[i].PlanarAlpha = DXVA2_Fixed32OpaqueAlpha();
      }
      DXVA2_VideoProcessBltParams p = {};
      SetRect(&p.TargetRect, 0, 0, k.outw, k.outh);
      p.ConstrictionSize = {(LONG)k.outw, (LONG)k.outh};
      p.BackgroundColor.Alpha = 0xffff;
      p.DestFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
      p.DestFormat.NominalRange = DXVA2_NominalRange_0_255;
      p.DestFormat.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
      DXVA2_ValueRange range;
      const struct { UINT id; DXVA2_Fixed32 *value; } amps[] = {{DXVA2_ProcAmp_Brightness, &p.ProcAmpValues.Brightness},
         {DXVA2_ProcAmp_Contrast, &p.ProcAmpValues.Contrast}, {DXVA2_ProcAmp_Hue, &p.ProcAmpValues.Hue},
         {DXVA2_ProcAmp_Saturation, &p.ProcAmpValues.Saturation}};
      for (const auto &a : amps)
         if (SUCCEEDED(processor->GetProcAmpRange(a.id, &range))) *a.value = range.DefaultValue;
      p.Alpha = DXVA2_Fixed32OpaqueAlpha();
      int field = 0;
      HRESULT result = S_OK;
      const auto color = [&]() -> DWORD {
         D3DLOCKED_RECT l;
         OK(dev->GetRenderTargetData(out, read));
         if (FAILED(read->LockRect(&l, NULL, D3DLOCK_READONLY))) return 0;
         const DWORD c = ((DWORD *)((BYTE *)l.pBits + 500 * l.Pitch))[500];
         read->UnlockRect();
         return c;
      };
      OK(dev->ColorFill(out, NULL, 0xffff00ff)); // The film has no such color.
      measure(k.name, k.interlaced ? "fields/s" : "pictures/s", 1, [&] {
         p.TargetFrame = list[before].Start + (k.interlaced ? length / 2 * (field++ & 1) : 0);
         const HRESULT hr = processor->VideoProcessBlt(out, &p, list.data(), samples, NULL);
         if (FAILED(hr)) result = hr;
         step_done();
      }, d3d_finish, color, [&] { return (color() & 0xffffff) != 0xff00ff; });
      OK(result);
      for (IDirect3DSurface9 *surface : in) if (surface) surface->Release();
      if (out) out->Release();
      if (read) read->Release();
      processor->Release();
   }
   service->Release();
}

// ---- OpenGL ----

#define PROCS(X) X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) X(PFNGLCOMPILESHADERPROC, glCompileShader) \
   X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
   X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGENFRAMEBUFFERSEXTPROC, glGenFramebuffersEXT) \
   X(PFNGLBINDFRAMEBUFFEREXTPROC, glBindFramebufferEXT) X(PFNGLFRAMEBUFFERTEXTURE2DEXTPROC, glFramebufferTexture2DEXT) \
   X(PFNGLCHECKFRAMEBUFFERSTATUSEXTPROC, glCheckFramebufferStatusEXT) X(PFNGLGENBUFFERSPROC, glGenBuffers) \
   X(PFNGLBINDBUFFERPROC, glBindBuffer) X(PFNGLBUFFERDATAPROC, glBufferData) X(PFNGLACTIVETEXTUREPROC, glActiveTexture) \
   X(PFNGLMULTITEXCOORD2FPROC, glMultiTexCoord2f)
#define DECLARE(type, name) static type p_##name;
PROCS(DECLARE)

static void test_gl(HWND window)
{
   const HDC dc = GetDC(window);
   PIXELFORMATDESCRIPTOR f = {sizeof(f), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24};
   f.cDepthBits = 24;
   SetPixelFormat(dc, ChoosePixelFormat(dc, &f), &f);
   const HGLRC context = wglCreateContext(dc);
   if (!context || !wglMakeCurrent(dc, context)) {
      failures++;
      printf("FAIL no OpenGL\n");
      return;
   }
   printf("OpenGL: %s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
#define LOAD(type, name) p_##name = (type)wglGetProcAddress(#name); if (!p_##name) { failures++; printf("FAIL no " #name "\n"); return; }
   PROCS(LOAD)
   typedef BOOL (WINAPI *INTERVAL)(int);
   const INTERVAL interval = (INTERVAL)wglGetProcAddress("wglSwapIntervalEXT");
   if (interval) interval(0);

   GLuint frame, picture, textures[4], buffers[2], live;
   std::vector<DWORD> texels(TEXTURE * TEXTURE), upload(512 * 512), pixels(SIDE * SIDE);
   glGenTextures(4, textures);
   for (GLuint t : textures) {
      glBindTexture(GL_TEXTURE_2D, t);
      for (int level = 0, side = TEXTURE; side; level++, side /= 2) {
         for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) texels[y * side + x] = texel(x << level, y << level);
         glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, side, side, 0, GL_BGRA, GL_UNSIGNED_BYTE, texels.data());
      }
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
   }
   for (int i = 0; i < 512 * 512; i++) upload[i] = texel(i % 512, i / 512);
   glGenTextures(1, &live);
   glBindTexture(GL_TEXTURE_2D, live);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_BGRA, GL_UNSIGNED_BYTE, upload.data());
   glGenTextures(1, &picture);
   glBindTexture(GL_TEXTURE_2D, picture);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIDE, SIDE, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
   p_glGenFramebuffersEXT(1, &frame);
   p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, frame);
   p_glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, picture, 0);
   if (p_glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) {
      failures++;
      printf("FAIL no frame buffer object\n");
      return;
   }
   const auto color = [&]() -> DWORD {
      DWORD c = 0;
      glReadPixels(500, 500, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &c);
      return c;
   };
   // Shows tells whether the pixel that color reads changes.
   const auto run = [&](const char *name, const char *unit, double amount, const std::function<void()> &draw, bool shows = true) {
      glClearColor(.06f, .12f, .18f, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      const DWORD empty = color();
      measure(name, unit, amount, [&] { draw(); glFlush(); }, [] { glFinish(); }, color, [&] { return (color() != empty) == shows; });
      if (const GLenum e = glGetError()) { failures++; printf("FAIL %s: error %04x\n", name, e); }
   };
   const auto cover = [](int textures, int quads = QUADS, float scale = 1) {
      static const float corner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
      glBegin(GL_QUADS);
      for (int i = 0; i < quads; i++) {
         glColor4ub(i * 15, 255 - i * 9, i * 3 + 40, 64);
         for (const float *c : corner) {
            for (int t = 0; t < textures; t++) p_glMultiTexCoord2f(GL_TEXTURE0 + t, c[0] * scale * SIDE / TEXTURE, c[1] * scale * SIDE / TEXTURE);
            glVertex2f(c[0] * 2 - 1, c[1] * 2 - 1);
         }
      }
      glEnd();
   };
   const double area = SIDE * (double)SIDE * QUADS / 1e6;
   glViewport(0, 0, SIDE, SIDE);
   glDisable(GL_DEPTH_TEST);
   glBindTexture(GL_TEXTURE_2D, textures[0]);
   run("gl fill", "Mpixel/s", area, [&] { cover(0); });
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   run("gl blend", "Mpixel/s", area, [&] { cover(0); });
   glDisable(GL_BLEND);
   glEnable(GL_TEXTURE_2D);
   run("gl texture", "Mpixel/s", area, [&] { cover(1); });
   for (int i = 1; i < 4; i++) {
      p_glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, textures[i]);
      glEnable(GL_TEXTURE_2D);
      glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
   }
   run("gl four textures", "Mpixel/s", area, [&] { cover(4); });
   run("gl four textures, mipmaps", "Mpixel/s", area, [&] { cover(4, QUADS, 1.2f); });
   for (int i = 3; i; i--) {
      p_glActiveTexture(GL_TEXTURE0 + i);
      glDisable(GL_TEXTURE_2D);
   }
   p_glActiveTexture(GL_TEXTURE0);

   const char *const vertex = "void main() { gl_Position = gl_Vertex; gl_TexCoord[0] = gl_MultiTexCoord0; }";
   const char *const work = "void main() { vec2 u = gl_TexCoord[0].xy; vec4 c = vec4(u, 1.0 - u);"
                            "for (int i = 0; i < 24; i++) c = c.yzwx * c * 0.5 + vec4(0.3, 0.2, 0.4, 0.1); gl_FragColor = c; }";
   const GLuint program = p_glCreateProgram(), vs = p_glCreateShader(GL_VERTEX_SHADER), fs = p_glCreateShader(GL_FRAGMENT_SHADER);
   p_glShaderSource(vs, 1, &vertex, NULL);
   p_glShaderSource(fs, 1, &work, NULL);
   p_glCompileShader(vs);
   p_glCompileShader(fs);
   p_glAttachShader(program, vs);
   p_glAttachShader(program, fs);
   p_glLinkProgram(program);
   GLint linked = 0;
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   if (!linked) { failures++; printf("FAIL the shader does not compile\n"); }
   p_glUseProgram(program);
   run("gl shader, arithmetic", "Mpixel/s", area, [&] { cover(1); });
   p_glUseProgram(0);

   std::vector<LIT> v;
   std::vector<WORD> index;
   make_grid(v, index);
   p_glGenBuffers(2, buffers);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
   p_glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(LIT), v.data(), GL_STATIC_DRAW);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, index.size() * 2, index.data(), GL_STATIC_DRAW);
   glVertexPointer(3, GL_FLOAT, sizeof(LIT), (void *)0);
   glNormalPointer(GL_FLOAT, sizeof(LIT), (void *)12);
   glTexCoordPointer(2, GL_FLOAT, sizeof(LIT), (void *)24);
   glEnableClientState(GL_VERTEX_ARRAY);
   glEnableClientState(GL_NORMAL_ARRAY);
   glEnableClientState(GL_TEXTURE_COORD_ARRAY);
   glViewport(384, 384, 256, 256);
   const float direction[] = {-.2f, -.1f, -1, 0};
   glLightfv(GL_LIGHT0, GL_POSITION, direction);
   glEnable(GL_LIGHT0);
   glEnable(GL_LIGHTING);
   const double triangles = GRID * GRID * 2 / 1e6;
   run("gl small lit triangles", "Mtri/s", triangles * 4, [&] {
      for (int i = 0; i < 4; i++) glDrawElements(GL_TRIANGLES, (GLsizei)index.size(), GL_UNSIGNED_SHORT, 0);
   });
   glDisable(GL_LIGHTING);
   glMatrixMode(GL_MODELVIEW);
   run("gl small draws, moved", "draws/s", 1000, [&] {
      for (int i = 0; i < 1000; i++) {
         glLoadIdentity();
         glTranslatef((i & 31) / 1000.f, 0, 0);
         glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, (void *)(size_t)((i + 800) * 72));
      }
   });
   glLoadIdentity();
   run("gl single vertices", "Mvertex/s", index.size() / 1e6, [&] {
      glBegin(GL_TRIANGLES);
      for (WORD i : index) {
         glTexCoord2fv(&v[i].u);
         glVertex3fv(&v[i].x);
      }
      glEnd();
   });
   glViewport(0, 0, SIDE, SIDE);
   glBindTexture(GL_TEXTURE_2D, live);
   glColor4f(1, 1, 1, 1);
   run("gl new texture", "MB/s", 512 * 512 * 4 / 1e6, [&] {
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_BGRA, GL_UNSIGNED_BYTE, upload.data());
      glRectf(-1, -1, 1, 1);
   });
   run("gl read back", "MB/s", SIDE * SIDE * 4 / 1e6, [&] { glReadPixels(0, 0, SIDE, SIDE, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data()); }, false);
   p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
   glViewport(0, 0, 640, 480);
   glBindTexture(GL_TEXTURE_2D, textures[0]);
   // The last picture has to arrive on the screen, and the one color before it as well.
   const auto arrives = [&] {
      std::vector<std::pair<POINT, DWORD>> points;
      glClearColor(.2f, .4f, .8f, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      SwapBuffers(dc);
      for (const POINT p : WINDOW_POINTS) points.push_back({p, 0x3366cc});
      if (!on_screen(window, points)) return false;
      cover(1, 1);
      for (auto &p : points) glReadPixels(p.first.x, 479 - p.first.y, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &p.second);
      SwapBuffers(dc);
      return on_screen(window, points);
   };
   measure("gl pictures in a window", "pictures/s", 1, [&] { cover(1, 1); SwapBuffers(dc); }, [] { glFinish(); }, nullptr, arrives);
   wglMakeCurrent(NULL, NULL);
   wglDeleteContext(context);
}

// ---- GDI ----

static void test_gdi(HWND window, const char *how)
{
   const HDC dc = GetDC(window), memory = CreateCompatibleDC(dc), section = CreateCompatibleDC(dc);
   const HBITMAP bitmap = CreateCompatibleBitmap(dc, 512, 512);
   SelectObject(memory, bitmap);
   BITMAPINFO info = {};
   info.bmiHeader = {sizeof(BITMAPINFOHEADER), 512, -512, 1, 32, BI_RGB};
   DWORD *bits = NULL;
   SelectObject(section, CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0));
   for (int i = 0; i < 512 * 512; i++) bits[i] = texel(i % 512, i / 512);
   BitBlt(memory, 0, 0, 512, 512, section, 0, 0, SRCCOPY);
   const HBRUSH brushes[] = {CreateSolidBrush(RGB(200, 40, 80)), CreateSolidBrush(RGB(20, 140, 220))};
   SelectObject(dc, CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI"));
   SetBkMode(dc, TRANSPARENT);
   SetStretchBltMode(dc, COLORONCOLOR);
   SelectObject(dc, GetStockObject(DC_PEN));
   int n = 0;
   const auto pixel = [&]() -> DWORD {
      const COLORREF c = GetPixel(dc, 300, 300);
      return GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
   };
   // Everything in the window, to look at it
   enum { WIDTH = 1024, HEIGHT = 768 };
   const HDC reader = CreateCompatibleDC(dc);
   DWORD *seen = NULL;
   info.bmiHeader.biWidth = WIDTH;
   info.bmiHeader.biHeight = -HEIGHT;
   const HBITMAP all_of_it = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&seen, NULL, 0);
   SelectObject(reader, all_of_it);
   const DWORD BACKGROUND = 0xc82850, OTHER = 0x148cdc; // The two brushes
   const auto apart = [](DWORD a, DWORD b) {
      int most = 0;
      for (int c = 0; c < 24; c += 8) most = std::max(most, abs((int)(a >> c & 255) - (int)(b >> c & 255)));
      return most;
   };
   // Whether the pixels of a rectangle are what Want says, and every one around it is the background
   const auto picture_is = [&](const RECT &r, int tolerance, const std::function<DWORD(int, int)> &want) {
      BitBlt(reader, 0, 0, WIDTH, HEIGHT, dc, 0, 0, SRCCOPY);
      GdiFlush();
      for (int y = 0; y < HEIGHT; y++)
         for (int x = 0; x < WIDTH; x++) {
            const bool inside = x >= r.left && x < r.right && y >= r.top && y < r.bottom;
            if (apart(seen[y * WIDTH + x], inside ? want(x, y) : BACKGROUND) > (inside ? tolerance : 0)) return false;
         }
      return true;
   };
   // For text and lines, whose exact pixels are up to GDI: how many are not the background
   const auto changed = [&] {
      BitBlt(reader, 0, 0, WIDTH, HEIGHT, dc, 0, 0, SRCCOPY);
      GdiFlush();
      int count = 0;
      for (int i = 0; i < WIDTH * HEIGHT; i++) count += apart(seen[i], BACKGROUND) != 0;
      return count;
   };
   const auto run = [&](const char *name, const char *unit, double amount, const std::function<void()> &draw,
                        const std::function<bool()> &right) {
      char full[64];
      snprintf(full, sizeof(full), "gdi %s%s", name, how);
      const RECT all = {0, 0, 1024, 768};
      FillRect(dc, &all, brushes[0]);
      n = 0;
      measure(full, unit, amount, [&] { draw(); n++; GdiFlush(); }, [&] { GetPixel(dc, 300, 300); }, pixel, right); // Reading waits for the chip
   };
   const double area = 512 * 512 / 1e6;
   const RECT big = {100, 100, 612, 612};
   run("fill", "Mpixel/s", area * 8, [&] { for (int i = 0; i < 8; i++) FillRect(dc, &big, brushes[i & 1]); },
       [&] { return picture_is(big, 0, [&](int, int) { return OTHER; }); });
   run("small fills", "fills/s", 500, [&] {
      for (int i = 0; i < 500; i++) {
         const RECT r = {i % 50 * 20, i / 50 * 20 + 200, i % 50 * 20 + 16, i / 50 * 20 + 216};
         FillRect(dc, &r, brushes[(i + n) & 1]);
      }
   }, [&] {
      return picture_is({0, 200, 1000, 400}, 0, [&](int x, int y) {
         const int i = (y - 200) / 20 * 50 + x / 20;
         return x % 20 < 16 && (y - 200) % 20 < 16 && ((i + n - 1) & 1) ? OTHER : BACKGROUND;
      });
   });
   run("picture", "Mpixel/s", area * 8, [&] { for (int i = 0; i < 8; i++) BitBlt(dc, 100 + i, 100, 512, 512, memory, 0, 0, SRCCOPY); },
       [&] { // Each copy leaves its first column behind, except for the last one.
          return picture_is({100, 100, 619, 612}, 0, [&](int x, int y) { return texel(std::max(0, x - 107), y - 100); });
       });
   const auto scroll = [&] { for (int i = 0; i < 8; i++) BitBlt(dc, 100, 100, 512, 512, dc, 100, 101, SRCCOPY); };
   const auto pattern = [&] { // For the rows that move, and the one below them, which fills the gap
      BitBlt(dc, 100, 100, 512, 512, memory, 0, 0, SRCCOPY);
      BitBlt(dc, 100, 612, 512, 1, memory, 0, 0, SRCCOPY);
   };
   // While it is measured, the picture soon runs out of rows that differ. So a new pattern moves afterwards, nearly as often as
   // its rows last, and without a pause between the copies. A single copy that is missing leaves every row in the wrong place.
   run("scroll", "Mpixel/s", area * 8, [&] { if (!n) pattern(); scroll(); }, [&] {
      enum { TIMES = 50 };
      pattern();
      for (int i = 0; i < TIMES; i++) scroll();
      return picture_is({100, 100, 612, 613}, 0, [&](int x, int y) {
         const int from = y + TIMES * 8;
         return texel(x - 100, from < 612 ? from - 100 : 0);
      });
   });
   // What a program does when the user scrolls: it moves the old rows and paints the new ones. A driver may combine the copies above,
   // where nothing happens in between, but it has to do every one of these.
   enum { ROWS = 16 };
   int strips = 0;
   run("scroll and new rows", "Mpixel/s", area * 8, [&] {
      for (int i = 0; i < 8; i++, strips++) {
         BitBlt(dc, 100, 100, 512, 512 - ROWS, dc, 100, 100 + ROWS, SRCCOPY);
         BitBlt(dc, 100, 612 - ROWS, 512, ROWS, memory, 0, strips * ROWS % 512, SRCCOPY);
      }
   }, [&] {
      return picture_is(big, 0, [&](int x, int y) { return texel(x - 100, (strips * ROWS + y - 100) % 512); });
   });
   run("picture of the program", "Mpixel/s", area, [&] { BitBlt(dc, 100, 100, 512, 512, section, 0, 0, SRCCOPY); },
       [&] { return picture_is(big, 0, [&](int x, int y) { return texel(x - 100, y - 100); }); });
   run("stretched picture", "Mpixel/s", area * 4, [&] { for (int i = 0; i < 4; i++) StretchBlt(dc, 100, 100, 512, 512, memory, 0, 0, 200, 200, SRCCOPY); },
       [&] { // Drivers round the place in the picture differently, so a neighbor is right as well.
          return picture_is(big, 0, [&](int x, int y) {
             const DWORD got = seen[y * WIDTH + x] & 0xffffff;
             const int sx = (x - 100) * 200 / 512, sy = (y - 100) * 200 / 512;
             for (int i = 0; i < 9; i++) {
                const DWORD c = texel(std::max(0, sx + i % 3 - 1), std::max(0, sy + i / 3 - 1)) & 0xffffff;
                if (c == got) return c;
             }
             return ~got;
          });
       });
   const BLENDFUNCTION half = {AC_SRC_OVER, 0, 128, 0};
   run("see-through picture", "Mpixel/s", area * 4, [&] { for (int i = 0; i < 4; i++) AlphaBlend(dc, 100, 100, 512, 512, memory, 0, 0, 512, 512, half); },
       [&] { // After so many times only the picture is left.
          return picture_is(big, 4, [&](int x, int y) { return texel(x - 100, y - 100); });
       });
   static const char line[] = "The quick brown fox jumps over the lazy dog, and then over 1234567890 more of them.";
   run("text", "letters/s", 40 * (sizeof(line) - 1), [&] {
      for (int i = 0; i < 40; i++) {
         SetTextColor(dc, RGB(i * 6, 0, n & 255));
         ExtTextOutA(dc, 20, 20 + i * 17, 0, NULL, line, sizeof(line) - 1, NULL);
      }
   }, [&] { return changed() > 40 * (int)(sizeof(line) - 1) * 5; }); // A letter has more than five pixels.
   run("lines", "lines/s", 500, [&] {
      for (int i = 0; i < 500; i++) {
         SetDCPenColor(dc, RGB(i & 255, n & 255, 90));
         MoveToEx(dc, i * 2, 0, NULL);
         LineTo(dc, 1000 - i * 2, 700);
      }
   }, [&] { return changed() > 50000; }); // Most of them do not hide each other.
   DeleteDC(reader);
   DeleteObject(all_of_it);
   DeleteDC(memory);
   DeleteDC(section);
   DeleteObject(bitmap);
   for (HBRUSH b : brushes) DeleteObject(b);
}

int main(int argc, char **argv)
{
   const auto wanted = [&](const char *name) {
      for (int i = 1; i < argc; i++) if (!strcmp(argv[i], name)) return true;
      return argc < 2;
   };
   SetProcessDPIAware();
   SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
   SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
   const HWND window = make_window(640, 480);
   if (make_device(window)) {
      if (wanted("d3d")) test_d3d(window);
      if (wanted("video")) test_video();
   }
   if (wanted("gl")) test_gl(make_window(640, 480));
   if (wanted("gdi")) {
      const HWND large = make_window(1024, 768);
      BOOL aero = FALSE;
      DwmIsCompositionEnabled(&aero);
      if (aero) {
         test_gdi(large, ", Aero");
         DwmEnableComposition(DWM_EC_DISABLECOMPOSITION); // Comes back when the program ends
         Sleep(1500);
         handle_messages();
         SetWindowPos(large, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
         Sleep(300);
         handle_messages();
      }
      test_gdi(large, "");
   }
   printf("%d failures\n", failures);
   return failures != 0;
}
