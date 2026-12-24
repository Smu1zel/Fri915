/* MS-PL. Direct3D 11 at feature level 9, which Windows 7 runs on the Direct3D 9 driver.
 * The desktop compositor works the same way through Direct3D 10.1. */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d11.h>
#include <d3d10_1.h>
#include "d3d11-check.h"

static int failures, checks;
static void expect(int ok, const char *what, unsigned long value)
{
   checks++;
   if (!ok) { failures++; printf("FAIL %s: %08lx\n", what, value); }
   fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), #call, hr_); } while (0)

static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;

static ID3D11Texture2D *texture(UINT side, D3D11_USAGE usage, UINT bind, UINT cpu, const void *data)
{
   ID3D11Texture2D *t = NULL;
   D3D11_TEXTURE2D_DESC d = {side, side, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, usage, bind, cpu, 0};
   D3D11_SUBRESOURCE_DATA s = {data, side * 4, 0};
   const HRESULT hr = ID3D11Device_CreateTexture2D(dev, &d, data ? &s : NULL, &t);
   expect(SUCCEEDED(hr), "CreateTexture2D", hr);
   return t;
}

static DWORD pixel(ID3D11Texture2D *from, ID3D11Texture2D *staging, int x, int y)
{
   D3D11_MAPPED_SUBRESOURCE m;
   ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)from);
   const HRESULT hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m);
   expect(SUCCEEDED(hr), "Map", hr);
   if (FAILED(hr)) return 0xdeadbeef;
   const DWORD v = ((DWORD *)((BYTE *)m.pData + y * m.RowPitch))[x];
   ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)staging, 0);
   return v;
}

/* A swap chain in a window and on the whole screen. The compositor owns the screen the same way. */
static void swap_chain(void)
{
   const float colors[3][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
   const DWORD values[3] = {0xffff0000, 0xff00ff00, 0xff0000ff};
   IDXGIDevice *dxgi = NULL;
   IDXGIAdapter *adapter = NULL;
   IDXGIFactory *factory = NULL;
   IDXGISwapChain *chain = NULL;
   OK(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dxgi));
   OK(IDXGIDevice_GetAdapter(dxgi, &adapter));
   OK(IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory, (void **)&factory));
   const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
   HWND win = CreateWindowA("static", "d3d11-check", WS_POPUP | WS_VISIBLE, 0, 0, w, h, NULL, NULL, NULL, NULL);
   /* After recent input elsewhere, Windows leaves new windows behind the active one, and only
    * the active window may go fullscreen. The Alt key lifts that. */
   INPUT alt[2] = {{INPUT_KEYBOARD}, {INPUT_KEYBOARD}};
   alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU;
   alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
   SendInput(2, alt, sizeof(INPUT));
   SetForegroundWindow(win);
   DXGI_SWAP_CHAIN_DESC d = {{w, h, {60, 1}, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 0}, {1, 0},
                             DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, win, TRUE, DXGI_SWAP_EFFECT_DISCARD, 0};
   OK(IDXGIFactory_CreateSwapChain(factory, (IUnknown *)dev, &d, &chain));
   for (int full = 0; full < 2 && chain; full++) {
      if (full) OK(IDXGISwapChain_SetFullscreenState(chain, TRUE, NULL));
      OK(IDXGISwapChain_ResizeBuffers(chain, 2, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0));
      const DWORD start = GetTickCount();
      for (int i = 0; i < 60; i++) {
         MSG msg;
         while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
         ID3D11Texture2D *t = NULL;
         ID3D11RenderTargetView *view = NULL;
         OK(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&t));
         OK(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t, NULL, &view));
         ID3D11DeviceContext_ClearRenderTargetView(ctx, view, colors[i % 3]);
         ID3D11RenderTargetView_Release(view);
         ID3D11Texture2D_Release(t);
         const HRESULT hr = IDXGISwapChain_Present(chain, 1, 0);
         expect(hr == S_OK, full ? "fullscreen Present" : "windowed Present", hr);
         if (hr != S_OK) break;
      }
      printf("  %s: 60 presents in %lu ms\n", full ? "fullscreen" : "window", GetTickCount() - start);
      if (!full) {
         HDC dc = GetDC(NULL);
         const DWORD v = GetPixel(dc, w / 2, h / 2);
         ReleaseDC(NULL, dc);
         expect((v & 0xffffff) == 0xff0000 && values[59 % 3] == 0xff0000ff, "window content", v); /* COLORREF */
      }
   }
   if (chain) {
      BOOL full = FALSE;
      OK(IDXGISwapChain_GetFullscreenState(chain, &full, NULL));
      expect(full, "still fullscreen", full);
      OK(IDXGISwapChain_SetFullscreenState(chain, FALSE, NULL));
      IDXGISwapChain_Release(chain);
   }
   DestroyWindow(win);
   IDXGIFactory_Release(factory);
   IDXGIAdapter_Release(adapter);
   IDXGIDevice_Release(dxgi);
}

static DWORD WINAPI watchdog(void *p)
{
   Sleep(40000);
   puts("FAIL: still running after 40 seconds");
   fflush(stdout);
   ExitProcess(3);
}

int main(void)
{
   CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
   SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* No crash dialog to close by hand */
   HMODULE d10 = LoadLibraryA("d3d10_1.dll");
   __typeof__(&D3D10CreateDevice1) create10 = (void *)GetProcAddress(d10, "D3D10CreateDevice1");
   ID3D10Device1 *old = NULL;
   HRESULT hr = create10(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, D3D10_CREATE_DEVICE_BGRA_SUPPORT,
                         D3D10_FEATURE_LEVEL_9_1, D3D10_1_SDK_VERSION, &old);
   expect(SUCCEEDED(hr), "D3D10CreateDevice1 at 9_1", hr);
   if (old) ID3D10Device1_Release(old);

   const D3D_FEATURE_LEVEL want[3] = {D3D_FEATURE_LEVEL_9_3, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1};
   D3D_FEATURE_LEVEL level = 0;
   hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 3,
                          D3D11_SDK_VERSION, &dev, &level, &ctx);
   expect(SUCCEEDED(hr), "D3D11CreateDevice", hr);
   if (SUCCEEDED(hr)) {
      printf("Direct3D 11: feature level %x\n", level);
      DWORD image[16 * 16];
      for (int i = 0; i < 256; i++) image[i] = i % 16 < 8 ? 0xffff0000 : 0xff00ff00;
      ID3D11Texture2D *rt = texture(64, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, NULL);
      ID3D11Texture2D *back = texture(64, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, NULL);
      ID3D11Texture2D *tex = texture(16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, image);
      if (rt && back && tex) {
         ID3D11RenderTargetView *rtv = NULL;
         ID3D11ShaderResourceView *srv = NULL;
         ID3D11VertexShader *vs = NULL;
         ID3D11PixelShader *ps = NULL;
         ID3D11InputLayout *layout = NULL;
         ID3D11Buffer *vb = NULL;
         ID3D11RasterizerState *rast = NULL;
         const float blue[4] = {0, 0, 1, 1};
         OK(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)rt, NULL, &rtv));
         ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, blue);
         DWORD v = pixel(rt, back, 5, 5);
         expect(v == 0xff0000ff, "clear", v);
         OK(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)tex, NULL, &srv));
         OK(ID3D11Device_CreateVertexShader(dev, check_vs, sizeof(check_vs), NULL, &vs));
         OK(ID3D11Device_CreatePixelShader(dev, check_ps, sizeof(check_ps), NULL, &ps));
         const D3D11_INPUT_ELEMENT_DESC e[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0}};
         OK(ID3D11Device_CreateInputLayout(dev, e, 2, check_vs, sizeof(check_vs), &layout));
         const float quad[4][4] = {{-1, .5f, 0, 0}, {1, .5f, 1, 0}, {-1, -1, 0, 1}, {1, -1, 1, 1}};
         const D3D11_BUFFER_DESC bd = {sizeof(quad), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
         const D3D11_SUBRESOURCE_DATA sd = {quad, 0, 0};
         OK(ID3D11Device_CreateBuffer(dev, &bd, &sd, &vb));
         const D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE};
         OK(ID3D11Device_CreateRasterizerState(dev, &rd, &rast));
         const D3D11_VIEWPORT vp = {0, 0, 64, 64, 0, 1};
         const UINT stride = 16, offset = 0;
         ID3D11DeviceContext_RSSetState(ctx, rast);
         ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
         ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
         ID3D11DeviceContext_IASetInputLayout(ctx, layout);
         ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
         ID3D11DeviceContext_IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
         ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0);
         ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
         ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &srv);
         ID3D11DeviceContext_Draw(ctx, 4, 0);
         v = pixel(rt, back, 10, 15);
         expect(v == 0xff0000ff, "above the quad", v);
         v = pixel(rt, back, 10, 16);
         expect(v == 0xffff0000, "left half", v);
         v = pixel(rt, back, 50, 60);
         expect(v == 0xff00ff00, "right half", v);
      }
      ID3D11DeviceContext_ClearState(ctx);
      swap_chain();
      hr = ID3D11Device_GetDeviceRemovedReason(dev);
      expect(hr == S_OK, "device removed", hr);
      ID3D11DeviceContext_ClearState(ctx);
      ID3D11DeviceContext_Release(ctx);
      ID3D11Device_Release(dev);
   }
   printf("Direct3D 11: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
