// MS-PL. Shows whether a fullscreen program draws into the picture that is still on the screen.
// Every frame starts red and is green when it is presented, so the monitor may only show green.
// Software cannot read what the monitor gets: look at it, take photos, or use PiKVM.
// flip-check [interval: 0 or 1] [back buffers] [seconds] [width] [height] [layers] [bits: 32 or 16]
// Layers are blended over the whole screen in every frame, so more of them make the GPU slower.
// Without VSync the frame rate should then fall evenly and not in steps of the refresh rate.
// flip-check ddraw [back buffers] [bits: 32 or 16] [seconds]: the same with DirectDraw, about 290 frames
// per second. Finished frames are green, blue and yellow in turn. Any red is a fault, and so is a
// screen that keeps one color, because then it is stuck on one buffer.
// flip-check contents: do programs find the right frame in the back buffer and the front buffer?
// flip-check pace: do frames come evenly when a program waits for the frame before, as many games do?
// The program goes on after sleep, a locked screen or Ctrl+Alt+Del, as games do. It counts these as losses.
// gcc -O2 -Wall -static flip-check.c -o flip-check.exe -ld3d9 -lddraw -ldxguid -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/igfx_shared.h"
#include "screen.h"

// What the kernel driver did to keep programs out of the visible picture
static IGFX_ADAPTER_STATS stats(void)
{
    typedef struct { HDC dc; UINT adapter; LUID luid; UINT source; } OPEN;
    typedef struct { UINT adapter, type; void* data; UINT size; } QUERY;
    typedef struct { UINT adapter; } CLOSE;
    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    LONG (WINAPI *open)(OPEN*) = (void*)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
    LONG (WINAPI *query)(QUERY*) = (void*)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    LONG (WINAPI *close)(CLOSE*) = (void*)GetProcAddress(gdi, "D3DKMTCloseAdapter");
    IGFX_ADAPTER_STATS s = {{0}};
    OPEN o = {main_screen()};
    if (open && query && close && !open(&o))
    {
        QUERY q = {o.adapter, 0 /* KMTQAITYPE_UMDRIVERPRIVATE */, &s, sizeof(s)};
        CLOSE c = {o.adapter};
        query(&q);
        close(&c);
    }
    DeleteDC(o.dc);
    return s;
}
static void finish(IDirect3DDevice9* dev, IDirect3DQuery9* query)
{
    IDirect3DQuery9_Issue(query, D3DISSUE_END);
    while (IDirect3DQuery9_GetData(query, NULL, 0, D3DGETDATA_FLUSH) == S_FALSE) SwitchToThread();
}

struct vertex { float x, y, z, w; D3DCOLOR color; };

static void blend(IDirect3DDevice9* dev, int layers, float w, float h)
{
    const D3DCOLOR c = D3DCOLOR_ARGB(2, 0, 160, 0);
    const struct vertex quad[4] = {{0, 0, 0, 1, c}, {w, 0, 0, 1, c}, {0, h, 0, 1, c}, {w, h, 0, 1, c}};
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_BeginScene(dev);
    while (layers--) IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
    IDirect3DDevice9_EndScene(dev);
}

static D3DCOLOR frame_color(int n) { return 0xff000000 | ((n * 53 + 20) & 255) << 16 | ((n * 97 + 40) & 255) << 8 | ((n * 31 + 60) & 255); }

// With D3DSWAPEFFECT_FLIP and n back buffers, a program finds the frame from n + 1 presents ago.
static int contents(void)
{
    static const struct { int w, h, buffers, interval; } runs[] = {
        {1024, 768, 1, 0}, {1280, 720, 1, 0}, {1024, 768, 2, 0}, {640, 480, 1, 0}, {1024, 768, 1, 1}};
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9* dev = NULL;
    HWND wnd = CreateWindowA("STATIC", "flip-check", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, NULL, NULL);
    int checks = 0, failures = 0;
    unsigned i;
    for (i = 0; i < sizeof(runs) / sizeof(runs[0]); ++i)
    {
        D3DPRESENT_PARAMETERS pp = {0};
        IDirect3DSurface9 *back, *front;
        D3DLOCKED_RECT r;
        HRESULT hr;
        int n;
        pp.BackBufferWidth = runs[i].w;
        pp.BackBufferHeight = runs[i].h;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferCount = runs[i].buffers;
        pp.SwapEffect = D3DSWAPEFFECT_FLIP;
        pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
        pp.hDeviceWindow = wnd;
        pp.PresentationInterval = runs[i].interval ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
        hr = dev ? IDirect3DDevice9_Reset(dev, &pp)
                 : IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr))
        {
            printf("FAIL mode %dx%d: %08lx\n", runs[i].w, runs[i].h, hr);
            return 1;
        }
        for (n = 0; n < 40; ++n)
        {
            const int old = n - runs[i].buffers - 1;
            const D3DRECT half = {0, 0, runs[i].w / 2, runs[i].h};
            IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
            if (FAILED(IDirect3DSurface9_LockRect(back, &r, NULL, 0))) ++failures;
            else
            {
                const DWORD left = *(DWORD*)((char*)r.pBits + 100 * r.Pitch + 40) | 0xff000000;
                DWORD* right = (DWORD*)((char*)r.pBits + (runs[i].h - 1) * r.Pitch) + runs[i].w - 1;
                if (old >= 0 && (++checks, left != frame_color(old) || (*right | 0xff000000) != frame_color(old + 1)))
                {
                    ++failures;
                    printf("FAIL run %u frame %d finds %08lx and %08lx, not %08lx and %08lx\n", i, n, left, *right,
                           frame_color(old), frame_color(old + 1));
                }
                *right = 0; // The next clear must cover it
                IDirect3DSurface9_UnlockRect(back);
            }
            IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, frame_color(n + 1), 1, 0);
            IDirect3DDevice9_Clear(dev, 1, &half, D3DCLEAR_TARGET, frame_color(n), 1, 0);
            IDirect3DSurface9_Release(back);
            hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
            if (FAILED(hr)) ++failures, printf("FAIL present: %08lx\n", hr);
        }
        Sleep(100);
        IDirect3DDevice9_CreateOffscreenPlainSurface(dev, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                                                     D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &front, NULL);
        ++checks;
        hr = IDirect3DDevice9_GetFrontBufferData(dev, 0, front);
        if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DSurface9_LockRect(front, &r, NULL, D3DLOCK_READONLY)))
        {
            const DWORD seen = *(DWORD*)((char*)r.pBits + 100 * r.Pitch + 40) | 0xff000000;
            if (seen != frame_color(n - 1)) ++failures, printf("FAIL run %u front buffer %08lx, not %08lx\n", i, seen, frame_color(n - 1));
            IDirect3DSurface9_UnlockRect(front);
        }
        else ++failures, printf("FAIL front buffer: %08lx\n", hr);
        IDirect3DSurface9_Release(front);
    }
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    DestroyWindow(wnd);
    printf("contents: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

static double now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return t.QuadPart * 1e3 / f.QuadPart;
}

// The frame is sent in several packets. The driver must not mix up which of them it waits for.
static int pace(void)
{
    enum { LAYERS = 12, SKIP = 24, FRAMES = 52 }; // The driver first has to notice how fast the program is.
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9* dev = NULL;
    IDirect3DQuery9 *frame[2], *packet;
    HWND wnd = CreateWindowA("STATIC", "flip-check", WS_POPUP | WS_VISIBLE, 0, 0, 1024, 768, NULL, NULL, NULL, NULL);
    int packets, failures = 0;
    pp.BackBufferWidth = 1024;
    pp.BackBufferHeight = 768;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    pp.hDeviceWindow = wnd;
    if (FAILED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)) ||
        FAILED(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &frame[0])) ||
        FAILED(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &frame[1])) ||
        FAILED(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &packet)))
    {
        printf("FAIL device\n");
        return 1;
    }
    for (packets = 1; packets <= 12; ++packets)
    {
        double last = 0, first = 0, worst = 0, best = 1e9, mean;
        int n, i;
        for (n = 0; n < FRAMES; ++n)
        {
            double t;
            for (i = 0; i < packets; ++i)
            {
                blend(dev, LAYERS * (i + 1) / packets - LAYERS * i / packets, 1024, 768);
                IDirect3DQuery9_Issue(packet, D3DISSUE_END);
            }
            IDirect3DQuery9_Issue(frame[n & 1], D3DISSUE_END);
            if (n)
                while (IDirect3DQuery9_GetData(frame[~n & 1], NULL, 0, D3DGETDATA_FLUSH) == S_FALSE) SwitchToThread();
            IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
            t = now();
            if (n == SKIP) first = t;
            if (n > SKIP && t - last > worst) worst = t - last;
            if (n > SKIP && t - last < best) best = t - last;
            last = t;
        }
        mean = (last - first) / (FRAMES - SKIP - 1);
        if (worst > 1.5 * mean) ++failures;
        printf("%s %2d packets: %.1f ms per frame, from %.1f to %.1f\n", worst > 1.5 * mean ? "FAIL" : "ok  ", packets, mean, best, worst);
    }
    IDirect3DQuery9_Release(frame[0]);
    IDirect3DQuery9_Release(frame[1]);
    IDirect3DQuery9_Release(packet);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    DestroyWindow(wnd);
    printf("pace: 12 checks, %d failures\n", failures);
    return failures != 0;
}

// Windows took the screen away. Wait until it is ours again and set the mode again. That can fail too, because the
// lock screen may appear a moment after the PC wakes up.
static HRESULT recover(IDirect3DDevice9* dev, IDirect3DQuery9** query, D3DPRESENT_PARAMETERS* pp)
{
    HRESULT hr;
    IDirect3DQuery9_Release(*query);
    *query = NULL;
    for (;;)
    {
        MSG m;
        hr = IDirect3DDevice9_TestCooperativeLevel(dev);
        if (hr == D3DERR_DEVICENOTRESET) hr = IDirect3DDevice9_Reset(dev, pp);
        if (hr != D3DERR_DEVICELOST) break;
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
        Sleep(50);
    }
    return FAILED(hr) ? hr : IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, query);
}

static HRESULT fill(IDirectDrawSurface7* surface, DWORD color)
{
    DDBLTFX fx = {0};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = color;
    return IDirectDrawSurface7_Blt(surface, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}

static int ddraw(int buffers, int bits, int seconds)
{
    static const DWORD colors[2][4] = {{0x00c000, 0x0000ff, 0xffff00, 0xff0000}, {0x0600, 0x001f, 0xffe0, 0xf800}};
    const DWORD* color = colors[bits == 16];
    IDirectDraw7* dd;
    IDirectDrawSurface7 *front, *back;
    DDSURFACEDESC2 desc = {0};
    DDSCAPS2 caps = {DDSCAPS_BACKBUFFER};
    HWND wnd = CreateWindowA("STATIC", "flip-check", WS_POPUP | WS_VISIBLE, 0, 0, 1024, 768, NULL, NULL, NULL, NULL);
    IGFX_ADAPTER_STATS before, after;
    DWORD start;
    int n, i;
    HRESULT hr = DirectDrawCreateEx(NULL, (void**)&dd, &IID_IDirectDraw7, NULL);
    if (SUCCEEDED(hr)) hr = IDirectDraw7_SetCooperativeLevel(dd, wnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    if (SUCCEEDED(hr)) hr = IDirectDraw7_SetDisplayMode(dd, 1024, 768, bits, 0, 0);
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    desc.dwBackBufferCount = buffers;
    desc.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY | DDSCAPS_3DDEVICE;
    if (SUCCEEDED(hr)) hr = IDirectDraw7_CreateSurface(dd, &desc, &front, NULL);
    if (SUCCEEDED(hr)) hr = IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back);
    if (FAILED(hr))
    {
        printf("FAIL DirectDraw %08lx\n", hr);
        return 1;
    }
    before = stats();
    start = GetTickCount();
    for (n = 0; SUCCEEDED(hr) && GetTickCount() - start < seconds * 1000u; ++n)
    {
        MSG m;
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
        for (i = 0; i < (bits == 16 ? 12 : 6) && SUCCEEDED(hr); ++i) hr = fill(back, color[3]);
        if (SUCCEEDED(hr)) hr = fill(back, color[n % 3]);
        if (SUCCEEDED(hr)) hr = IDirectDrawSurface7_Flip(front, NULL, DDFLIP_NOVSYNC | DDFLIP_WAIT);
    }
    start = GetTickCount() - start;
    after = stats();
    printf("%s DirectDraw, %d back buffers, %d bits: %.1f frames/s, %.1f copies/s, %.1f waits/s, last result %08lx\n",
           FAILED(hr) ? "FAIL" : "ran ", buffers, bits, n * 1000.0 / start, (after.Copies - before.Copies) * 1000.0 / start,
           (after.Waits - before.Waits) * 1000.0 / start, hr);
    IDirectDrawSurface7_Release(front);
    IDirectDraw7_RestoreDisplayMode(dd);
    IDirectDraw7_Release(dd);
    DestroyWindow(wnd);
    return FAILED(hr);
}

int main(int argc, char** argv)
{
    if (argc > 1 && !strcmp(argv[1], "ddraw"))
        return ddraw(argc > 2 ? atoi(argv[2]) : 2, argc > 3 ? atoi(argv[3]) : 16, argc > 4 ? atoi(argv[4]) : 5);
    if (argc > 1 && !strcmp(argv[1], "pace")) return pace();
    if (argc > 1 && !strcmp(argv[1], "contents")) return contents();
    const int interval = argc > 1 ? atoi(argv[1]) : 0, buffers = argc > 2 ? atoi(argv[2]) : 1;
    const int seconds = argc > 3 ? atoi(argv[3]) : 5, layers = argc > 6 ? atoi(argv[6]) : 0, bits = argc > 7 ? atoi(argv[7]) : 32;
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9* dev = NULL;
    IDirect3DQuery9* query = NULL;
    HWND wnd;
    HRESULT hr;
    DWORD start, away = 0;
    int frames = 0, losses = 0;
    IGFX_ADAPTER_STATS before, after;
    pp.BackBufferWidth = argc > 4 ? atoi(argv[4]) : 1024;
    pp.BackBufferHeight = argc > 5 ? atoi(argv[5]) : 768;
    pp.BackBufferFormat = bits == 16 ? D3DFMT_R5G6B5 : D3DFMT_X8R8G8B8;
    pp.BackBufferCount = buffers;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = interval ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    wnd = CreateWindowA("STATIC", "flip-check", WS_POPUP | WS_VISIBLE, 0, 0, pp.BackBufferWidth, pp.BackBufferHeight,
                        NULL, NULL, NULL, NULL);
    pp.hDeviceWindow = wnd;
    hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)
             : E_FAIL;
    if (FAILED(hr) || FAILED(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &query)))
    {
        printf("FAIL device %08lx\n", hr);
        return 1;
    }
    ShowCursor(FALSE);
    before = stats();
    start = GetTickCount();
    while (GetTickCount() - start - away < seconds * 1000u)
    {
        MSG m;
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 0, 0), 1, 0);
        if (!layers)
        {
            finish(dev, query);
            Sleep(4);
        }
        else blend(dev, layers, (float)pp.BackBufferWidth, (float)pp.BackBufferHeight);
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 160, 0), 1, 0);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        if (hr == D3DERR_DEVICELOST)
        {
            const DWORD lost = GetTickCount();
            hr = recover(dev, &query, &pp);
            away += GetTickCount() - lost;
            ++losses;
            if (SUCCEEDED(hr)) continue;
        }
        if (FAILED(hr)) break;
        ++frames;
    }
    start = GetTickCount() - start - away;
    after = stats();
    printf("%s interval %d, %d back buffers, %d layers, %d bits: %.1f frames/s, %.1f copies/s, %.1f waits/s, %d losses, last result %08lx\n",
           FAILED(hr) ? "FAIL" : "ran ", interval, buffers, layers, bits, frames * 1000.0 / start,
           (after.Copies - before.Copies) * 1000.0 / start, (after.Waits - before.Waits) * 1000.0 / start, losses, hr);
    if (query) IDirect3DQuery9_Release(query);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    DestroyWindow(wnd);
    return FAILED(hr);
}
