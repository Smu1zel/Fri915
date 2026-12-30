/* Checks what the Windows 7 desktop compositor (DWM) draws with this driver.
 *
 *   gcc -O2 -o aero-check.exe aero-check.c -ldwmapi -lgdi32 -luser32 -lwinmm
 *
 * Composition has to be on. With it on, reading the screen DC returns the
 * composed picture, so windows, transparency, blur and thumbnails can be
 * compared with what they should look like. */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <mmsystem.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>

static int checks, failures;
#define SHOW(rgb) (unsigned)(GetRValue(rgb) << 16 | GetGValue(rgb) << 8 | GetBValue(rgb))

static void check(int ok, const char *what)
{
    ++checks;
    if (!ok) { ++failures; printf("FAIL %s\n", what); }
}

static DWORD WINAPI watchdog(void *arg)
{
    (void)arg;
    Sleep(60000);
    printf("FAIL still running after 60 s\n");
    fflush(stdout);
    ExitProcess(3);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    const LONG_PTR data = GetWindowLongPtr(w, GWLP_USERDATA);
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        if (data == -1) /* black and white halves */
        {
            RECT h = r;
            h.right /= 2;
            FillRect(dc, &h, (HBRUSH)GetStockObject(BLACK_BRUSH));
            h.left = h.right; h.right = r.right;
            FillRect(dc, &h, (HBRUSH)GetStockObject(WHITE_BRUSH));
        }
        else
        {
            HBRUSH brush = CreateSolidBrush((COLORREF)data);
            FillRect(dc, &r, brush);
            DeleteObject(brush);
        }
        EndPaint(w, &ps);
        return 0;
    }
    return DefWindowProcA(w, m, a, b);
}

static void pump(void)
{
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

/* Wait until what was drawn so far is on the screen. */
static void settle(int frames)
{
    for (int i = 0; i < frames; ++i) { pump(); GdiFlush(); DwmFlush(); }
}

static HWND window(LONG_PTR data, int x, int y, int cx, int cy, DWORD ex)
{
    HWND w = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | ex, "aero-check", "", WS_POPUP,
                             x, y, cx, cy, NULL, NULL, GetModuleHandleA(NULL), NULL);
    BOOL off = TRUE;
    SetWindowLongPtr(w, GWLP_USERDATA, data);
    DwmSetWindowAttribute(w, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    if (ex & WS_EX_LAYERED) SetLayeredWindowAttributes(w, 0, 128, LWA_ALPHA);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    UpdateWindow(w);
    return w;
}

static COLORREF screen(int x, int y)
{
    HDC dc = GetDC(NULL);
    const COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(NULL, dc);
    return c;
}

static int apart(int a, int b) { return abs(a - b); }
static void is(int x, int y, COLORREF want, int slack, const char *what)
{
    const COLORREF c = screen(x, y);
    char text[200];
    snprintf(text, sizeof(text), "%s: %06x at %d,%d instead of %06x", what, SHOW(c), x, y, SHOW(want));
    check(c != CLR_INVALID && apart(GetRValue(c), GetRValue(want)) <= slack &&
          apart(GetGValue(c), GetGValue(want)) <= slack && apart(GetBValue(c), GetBValue(want)) <= slack, text);
}

static LONGLONG now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static double seconds(LONGLONG from)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (double)(now() - from) / f.QuadPart;
}

static void frames(const char *what, HWND w, int n, void (*step)(HWND, int))
{
    LONGLONG worst = 0, start;
    settle(3);
    start = now();
    for (int i = 0; i < n; ++i)
    {
        const LONGLONG t = now();
        step(w, i);
        settle(1);
        if (now() - t > worst) worst = now() - t;
    }
    {
        LARGE_INTEGER f;
        const double rate = n / seconds(start);
        char text[120];
        QueryPerformanceFrequency(&f);
        printf("%s: %.1f frames/s, slowest frame %.1f ms\n", what, rate, 1000.0 * worst / f.QuadPart);
        snprintf(text, sizeof(text), "%s: %.1f frames/s", what, rate);
        check(rate > 20 && rate < 75, text);
    }
}

static void step_move(HWND w, int i)
{
    SetWindowPos(w, NULL, 100 + i * 4, 100 + i, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void step_size(HWND w, int i)
{
    SetWindowPos(w, NULL, 0, 0, 200 + i * 6, 150 + i * 3, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(w, NULL, FALSE);
    UpdateWindow(w);
}

static BOOL windows8(void)
{
    OSVERSIONINFOW v = {sizeof(v)};
    LONG (WINAPI *version)(OSVERSIONINFOW *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    return version && !version(&v) && (v.dwMajorVersion > 6 || (v.dwMajorVersion == 6 && v.dwMinorVersion >= 2));
}

int main(void)
{
    WNDCLASSA wc = {0};
    BOOL on = FALSE;
    const int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN);
    HWND a, b, c;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    DwmIsCompositionEnabled(&on);
    check(on, "composition is on");
    if (!on) { printf("%d checks, %d failures\n", checks, failures); return 1; }
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "aero-check";
    RegisterClassA(&wc);

    Sleep(500); /* The window of the test before may still fade out here. */

    /* Window contents, also after they change */
    a = window(RGB(200, 40, 220), 100, 100, 300, 200, 0);
    settle(4);
    is(101, 101, RGB(200, 40, 220), 0, "window corner");
    is(250, 200, RGB(200, 40, 220), 0, "window");
    is(398, 298, RGB(200, 40, 220), 0, "window end");
    SetWindowLongPtr(a, GWLP_USERDATA, RGB(10, 200, 30));
    InvalidateRect(a, NULL, FALSE);
    settle(4);
    is(250, 200, RGB(10, 200, 30), 0, "repainted window");

    /* Moving: every position arrives and nothing stays behind */
    frames("moving", a, 100, step_move);
    settle(3);
    is(500 + 100, 200 + 50, RGB(10, 200, 30), 0, "moved window");
    check(screen(110, 110) != RGB(10, 200, 30), "old position is cleared");
    frames("resizing", a, 60, step_size);
    settle(3);
    {
        RECT r;
        GetWindowRect(a, &r);
        if (r.right > sx) r.right = sx;
        is(r.right - 3, r.bottom - 3, RGB(10, 200, 30), 0, "resized window corner");
    }

    /* Transparency */
    SetWindowPos(a, NULL, 100, 100, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowLongPtr(a, GWLP_USERDATA, RGB(0, 0, 200));
    InvalidateRect(a, NULL, FALSE);
    b = window(RGB(240, 0, 0), 150, 150, 100, 100, WS_EX_LAYERED);
    settle(5);
    is(200, 200, RGB(120, 0, 100), 3, "half transparent window");
    is(300, 200, RGB(0, 0, 200), 0, "beside it");
    DestroyWindow(b);

    /* Blur: the edge between black and white becomes grey */
    SetWindowLongPtr(a, GWLP_USERDATA, -1);
    InvalidateRect(a, NULL, FALSE);
    b = window(RGB(0, 0, 0), 200, 150, 200, 200, 0);
    {
        DWM_BLURBEHIND bb = {DWM_BB_ENABLE, TRUE, NULL, FALSE};
        COLORREF left, edge, right;
        check(SUCCEEDED(DwmEnableBlurBehindWindow(b, &bb)), "DwmEnableBlurBehindWindow");
        InvalidateRect(b, NULL, FALSE);
        settle(6);
        is(120, 200, RGB(0, 0, 0), 0, "sharp black outside the blur");
        is(480, 200, RGB(255, 255, 255), 0, "sharp white outside the blur");
        left = screen(220, 250); edge = screen(300, 250); right = screen(380, 250);
        printf("glass: %06x %06x %06x\n", SHOW(left), SHOW(edge), SHOW(right));
        /* Since Windows 8 the glass is clear */
        if (!windows8())
            check(GetGValue(left) < GetGValue(edge) && GetGValue(edge) < GetGValue(right),
                  "glass goes from dark to light across the edge");
        check(GetGValue(right) - GetGValue(left) > 60, "glass shows what is behind it");
        {
            int between = 0;
            for (int x = 280; x < 320; ++x)
            {
                const int v = GetGValue(screen(x, 250));
                between += v > GetGValue(left) + 8 && v < GetGValue(right) - 8;
            }
            printf("the edge is spread over %d pixels\n", between);
            check(windows8() || between >= 8, "glass is blurred");
        }
    }
    DestroyWindow(b);

    /* Live thumbnail, shown at a smaller size */
    SetWindowLongPtr(a, GWLP_USERDATA, RGB(250, 180, 0));
    InvalidateRect(a, NULL, FALSE);
    b = window(RGB(30, 30, 30), 600, 100, 300, 300, 0);
    {
        HTHUMBNAIL t = NULL;
        DWM_THUMBNAIL_PROPERTIES p = {0};
        check(SUCCEEDED(DwmRegisterThumbnail(b, a, &t)), "DwmRegisterThumbnail");
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
        SetRect(&p.rcDestination, 20, 20, 220, 170);
        p.fVisible = TRUE;
        p.opacity = 255;
        check(SUCCEEDED(DwmUpdateThumbnailProperties(t, &p)), "DwmUpdateThumbnailProperties");
        settle(5);
        is(720, 190, RGB(250, 180, 0), 1, "thumbnail");
        is(880, 380, RGB(30, 30, 30), 0, "beside the thumbnail");
        SetWindowLongPtr(a, GWLP_USERDATA, RGB(0, 120, 250));
        InvalidateRect(a, NULL, FALSE);
        settle(5);
        is(720, 190, RGB(0, 120, 250), 1, "thumbnail follows its window");
        DwmUnregisterThumbnail(t);
    }
    DestroyWindow(b);

    /* Full screen size, and many windows on top of each other */
    SetWindowPos(a, NULL, 0, 0, sx, sy, SWP_NOZORDER | SWP_NOACTIVATE);
    settle(5);
    is(sx - 1, sy - 1, RGB(0, 120, 250), 0, "window as large as the screen");
    {
        HWND many[24];
        for (int i = 0; i < 24; ++i) many[i] = window(RGB(i * 10, 255 - i * 10, 90), 20 + i * 30, 20 + i * 20, 400, 200, 0);
        c = many[23];
        settle(5);
        for (int i = 0; i < 24; ++i) is(25 + i * 30, 25 + i * 20, RGB(i * 10, 255 - i * 10, 90), 0, "stacked window");
        frames("moving above 24 windows", c, 80, step_move);
        for (int i = 0; i < 24; ++i) DestroyWindow(many[i]);
    }
    /* Windows coming and going */
    for (int i = 0; i < 60; ++i)
    {
        b = window(RGB(255, i * 4, 0), 300, 200, 200 + i * 5, 200, 0);
        settle(1);
        DestroyWindow(b);
    }
    settle(4);
    is(350, 250, RGB(0, 120, 250), 0, "after 60 windows came and went");
    DestroyWindow(a);
    settle(3);
    DwmIsCompositionEnabled(&on);
    check(on, "composition is still on");
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
