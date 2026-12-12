// MS-PL. Windows 7 x86, run from a console on the SX280.
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <string.h>
#include "../common/igfx_shared.h"

static IGFX_SMOKE result;

static int checkPixels(void)
{
    unsigned i, covered = 0;
    if (!result.Completed) return 0;
    if (result.Operation == IGFX_SMOKE_FILL) {
        for (i = 0; i < 4096; ++i)
            if (result.Pixels[i] != IGFX_SMOKE_BLUE) return 0;
        return 1;
    }
    for (i = 0; i < 4096; ++i) {
        if (result.Pixels[i] != IGFX_SMOKE_BACKGROUND) {
            unsigned x = i % 64, y = i / 64;
            if (x < 5 || x > 58 || y < 5 || y > 58) return 0;
            ++covered;
        }
    }
    printf("Triangle coverage %u pixels (expected about 1352)\n", covered);
    return covered >= 1300 && covered <= 1404 &&
           ((result.Pixels[16 * 64 + 32] >> 16) & 255) > 160 &&
           ((result.Pixels[52 * 64 + 50] >> 8) & 255) > 160 &&
           (result.Pixels[52 * 64 + 14] & 255) > 160;
}

static LRESULT CALLBACK preview(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BITMAPINFO info = {0};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 64;
        info.bmiHeader.biHeight = -64;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, 64, 64,
                      result.Pixels, &info, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int showPixels(int pass)
{
    WNDCLASSA wc = {0};
    MSG msg;
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    RECT r = {0, 0, 384, 384};
    wc.lpfnWndProc = preview;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = "Fri915Smoke";
    AdjustWindowRect(&r, style, FALSE);
    if (!RegisterClassA(&wc) || !CreateWindowA(wc.lpszClassName,
        pass ? "Fri915 GPU readback - PASS" : "Fri915 GPU readback - FAIL",
        style, CW_USEDEFAULT, CW_USEDEFAULT, r.right-r.left, r.bottom-r.top,
        NULL, NULL, wc.hInstance, NULL)) return 1;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) DispatchMessageA(&msg);
    return pass ? 0 : 2;
}

int main(int argc, char** argv)
{
    D3DKMT_OPENADAPTERFROMHDC open = {0};
    D3DKMT_CLOSEADAPTER close = {0};
    D3DKMT_QUERYADAPTERINFO query = {0};
    IGFX_ADAPTER_INFO info = {0};
    D3DKMT_ESCAPE escape = {0};
    NTSTATUS status;
    int pass;
    if (argc != 2 || (strcmp(argv[1], "fill") && strcmp(argv[1], "triangle"))) {
        puts("Usage: smoke.exe fill | triangle");
        return 1;
    }
    result.Magic = IGFX_SMOKE_MAGIC;
    result.Operation = !strcmp(argv[1], "fill") ? IGFX_SMOKE_FILL : IGFX_SMOKE_TRIANGLE;
    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    if (!open.hDc) return 1;
    status = D3DKMTOpenAdapterFromHdc(&open);
    DeleteDC(open.hDc);
    if (status) { printf("OpenAdapter failed 0x%08lx\n", status); return 1; }
    close.hAdapter = query.hAdapter = escape.hAdapter = open.hAdapter;
    query.Type = KMTQAITYPE_UMDRIVERPRIVATE;
    query.pPrivateDriverData = &info;
    query.PrivateDriverDataSize = sizeof(info);
    status = D3DKMTQueryAdapterInfo(&query);
    if (status || info.VendorId != 0x8086 || info.DeviceId != 0x2582 || info.Generation != 3) {
        printf("Expected Fri915 on 8086:2582, query 0x%08lx, got %04x:%04x\n",
               status, info.VendorId, info.DeviceId);
        (void)D3DKMTCloseAdapter(&close);
        return 1;
    }
    escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    escape.Flags.HardwareAccess = 1;
    escape.pPrivateDriverData = &result;
    escape.PrivateDriverDataSize = sizeof(result);
    printf("Submitting %s on 8086:2582\n", argv[1]);
    fflush(stdout);
    status = D3DKMTEscape(&escape);
    (void)D3DKMTCloseAdapter(&close);
    if (status) { printf("Escape failed 0x%08lx\n", status); return 1; }
    pass = checkPixels();
    printf("%s token=%u corner=%08x center=%08x\n", pass ? "PASS" : "FAIL",
           result.Completed, result.Pixels[0], result.Pixels[32*64+32]);
    return showPixels(pass);
}
