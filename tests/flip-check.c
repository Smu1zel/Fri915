// MS-PL. Shows whether a fullscreen program draws into the picture that is still on the screen.
// Every frame starts red and is green when it is presented, so the monitor may only show green.
// Software cannot read what the monitor gets: look at it, take photos, or use PiKVM.
// flip-check [interval: 0 or 1] [back buffers] [seconds] [width] [height]
// gcc -O2 -Wall -static flip-check.c -o flip-check.exe -ld3d9 -luser32
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>

static void finish(IDirect3DDevice9* dev, IDirect3DQuery9* query)
{
    IDirect3DQuery9_Issue(query, D3DISSUE_END);
    while (IDirect3DQuery9_GetData(query, NULL, 0, D3DGETDATA_FLUSH) == S_FALSE) SwitchToThread();
}

int main(int argc, char** argv)
{
    const int interval = argc > 1 ? atoi(argv[1]) : 0, buffers = argc > 2 ? atoi(argv[2]) : 1;
    const int seconds = argc > 3 ? atoi(argv[3]) : 5;
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9* dev = NULL;
    IDirect3DQuery9* query = NULL;
    HWND wnd;
    HRESULT hr;
    DWORD start;
    int frames = 0;
    pp.BackBufferWidth = argc > 4 ? atoi(argv[4]) : 1024;
    pp.BackBufferHeight = argc > 5 ? atoi(argv[5]) : 768;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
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
    start = GetTickCount();
    while (GetTickCount() - start < seconds * 1000u)
    {
        MSG m;
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 0, 0), 1, 0);
        finish(dev, query);
        Sleep(4);
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 160, 0), 1, 0);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        if (FAILED(hr)) break;
        ++frames;
    }
    printf("%s interval %d, %d back buffers: %.1f frames/s, last result %08lx\n", FAILED(hr) ? "FAIL" : "ran ",
           interval, buffers, frames * 1000.0 / (GetTickCount() - start), hr);
    IDirect3DQuery9_Release(query);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    DestroyWindow(wnd);
    return FAILED(hr);
}
