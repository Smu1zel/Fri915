/* Hardware mouse pointer.
 * pointer-check show N S  holds pointer type N on the screen for S seconds. The same image,
 *                         drawn by GDI, stands 96 pixels to its right on the same background.
 *                         Compare the two in a photo: screen captures leave the pointer out.
 * pointer-check stress    moves the pointer, changes its shape and switches modes.
 * cl /nologo /W4 /WX /MT /O2 pointer-check.c gdi32.lib user32.lib /link /SUBSYSTEM:CONSOLE,6.01 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define SIDE 64

static const char* const names[] = { "monochrome", "blended", "masked color", "arrow", "text beam", "wait" };
#define TYPES (sizeof(names) / sizeof(names[0]))

/* Quadrants: black, white / transparent, inverted */
static HCURSOR make_mono(void)
{
    BYTE and_mask[SIDE * SIDE / 8], xor_mask[SIDE * SIDE / 8];
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE / 8; ++x)
        {
            and_mask[y * SIDE / 8 + x] = y < SIDE / 2 ? 0 : 0xFF;
            xor_mask[y * SIDE / 8 + x] = x < SIDE / 16 ? 0 : 0xFF;
        }
    return CreateCursor(GetModuleHandle(NULL), 0, 0, SIDE, SIDE, and_mask, xor_mask);
}

/* blended: opaque red, half white / quarter blue, rising green. Icons hold plain, not premultiplied, color.
 * masked:  red, white / transparent, and XOR with 0x40C0FF, which only a true XOR gets right. */
static HCURSOR make_color(BOOL blended)
{
    BITMAPV5HEADER h = { sizeof(h) };
    h.bV5Width = SIDE;
    h.bV5Height = -SIDE;
    h.bV5Planes = 1;
    h.bV5BitCount = 32;
    h.bV5Compression = BI_BITFIELDS;
    h.bV5RedMask = 0xFF0000;
    h.bV5GreenMask = 0xFF00;
    h.bV5BlueMask = 0xFF;
    h.bV5AlphaMask = blended ? 0xFF000000 : 0;
    DWORD* bits;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&h, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
    ReleaseDC(NULL, dc);
    BYTE and_mask[SIDE * SIDE / 8] = { 0 };
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x)
        {
            const int quadrant = (y >= SIDE / 2) * 2 + (x >= SIDE / 2);
            DWORD value;
            if (blended)
            {
                static const DWORD fixed[] = { 0xFFFF0000, 0x80FFFFFF, 0x400000FF };
                value = quadrant < 3 ? fixed[quadrant] : (DWORD)((x - SIDE / 2) * 8) << 24 | 0x00FF00;
            }
            else
            {
                static const DWORD fixed[] = { 0xFF0000, 0xFFFFFF, 0x000000, 0x40C0FF };
                value = fixed[quadrant];
                if (quadrant >= 2) and_mask[(y * SIDE + x) / 8] |= 0x80 >> (x & 7);
            }
            bits[y * SIDE + x] = value;
        }
    ICONINFO info = { FALSE, 0, 0, CreateBitmap(SIDE, SIDE, 1, 1, and_mask), color };
    HCURSOR cursor = CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(color);
    return cursor;
}

static HCURSOR make(int type)
{
    switch (type)
    {
    case 0: return make_mono();
    case 1: return make_color(TRUE);
    case 2: return make_color(FALSE);
    case 3: return LoadCursor(NULL, IDC_ARROW);
    case 4: return LoadCursor(NULL, IDC_IBEAM);
    default: return LoadCursor(NULL, IDC_WAIT);
    }
}

static HCURSOR current;
static int origin_x = 200, origin_y = 200;

static void paint(HWND wnd, HDC dc)
{
    static const COLORREF bands[] = { RGB(128, 128, 128), RGB(32, 96, 160), RGB(240, 240, 240), RGB(0, 0, 0) };
    RECT r;
    GetClientRect(wnd, &r);
    for (int y = 0, i = 0; y < r.bottom; y += 16, ++i)
    {
        RECT band = { 0, y, r.right, y + 16 };
        HBRUSH brush = CreateSolidBrush(bands[i % 4]);
        FillRect(dc, &band, brush);
        DeleteObject(brush);
    }
    ICONINFO info;
    if (current && GetIconInfo(current, &info))
    {
        DrawIconEx(dc, origin_x + 96 - info.xHotspot, origin_y - info.yHotspot, current, 0, 0, 0, NULL, DI_NORMAL);
        DeleteObject(info.hbmMask);
        if (info.hbmColor) DeleteObject(info.hbmColor);
    }
}

static LRESULT CALLBACK proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        paint(wnd, BeginPaint(wnd, &ps));
        EndPaint(wnd, &ps);
        return 0;
    }
    if (msg == WM_SETCURSOR)
    {
        SetCursor(current);
        return TRUE;
    }
    return DefWindowProc(wnd, msg, wp, lp);
}

static void pump(DWORD ms)
{
    const DWORD end = GetTickCount() + ms;
    do
    {
        MSG msg;
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&msg);
        Sleep(1);
    } while ((LONG)(end - GetTickCount()) > 0);
}

static int checks, failures;
static void check(BOOL ok, const char* what)
{
    ++checks;
    if (!ok)
    {
        ++failures;
        printf("FAIL %s\n", what);
    }
}

static double now(void)
{
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}

static BOOL at(int x, int y)
{
    POINT p = { -1, -1 };
    const BOOL set = SetCursorPos(x, y);
    /* Windows 10 now and then returns the old position for a moment, mostly after a mode switch */
    for (int i = 0; set && i < 20; ++i, Sleep(1))
        if (GetCursorPos(&p) && p.x == x && p.y == y) return TRUE;
    printf("  sent to %d,%d, found at %ld,%ld, SetCursorPos %d, screen %dx%d\n", x, y, p.x, p.y, set,
           GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    return FALSE;
}

static void stress(void)
{
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HCURSOR cursors[TYPES];
    for (int i = 0; i < (int)TYPES; ++i)
    {
        cursors[i] = make(i);
        check(cursors[i] != NULL, names[i]);
    }

    int moves = 0;
    double start = now();
    while (now() - start < 3e6)
    {
        SetCursorPos(rand() % width, rand() % height);
        ++moves;
    }
    printf("move          %6.1f us\n", (now() - start) / moves);

    int shapes = 0;
    start = now();
    while (now() - start < 3e6)
    {
        SetCursor(cursors[shapes++ % TYPES]);
        if (shapes % 16 == 0) SetCursorPos(rand() % width, rand() % height);
    }
    printf("change shape  %6.1f us\n", (now() - start) / shapes);

    /* Every edge and corner with every shape */
    const int right = width - 1, bottom = height - 1;
    const POINT edges[] = { {0,0}, {width/2,0}, {right,0}, {right,height/2}, {right,bottom}, {width/2,bottom}, {0,bottom}, {0,height/2} };
    BOOL ok = TRUE;
    for (int i = 0; i < (int)TYPES; ++i)
        for (int e = 0; e < 8; ++e)
        {
            SetCursor(current = cursors[i]);
            ok = at(edges[e].x, edges[e].y) && ok;
            pump(20);
        }
    check(ok, "screen edges");

    /* Other modes, and the way back */
    static const POINT modes[] = { {1024,768}, {800,600}, {640,480} };
    for (int m = 0; m < 3; ++m)
    {
        DEVMODE mode = { 0 };
        mode.dmSize = sizeof(mode);
        mode.dmPelsWidth = modes[m].x;
        mode.dmPelsHeight = modes[m].y;
        mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        const LONG result = ChangeDisplaySettings(&mode, CDS_FULLSCREEN);
        if (result == DISP_CHANGE_BADMODE) continue; /* Not offered on this monitor */
        check(result == DISP_CHANGE_SUCCESSFUL, "mode switch");
        ok = TRUE;
        for (int i = 0; i < 60; ++i)
        {
            SetCursor(cursors[i % TYPES]);
            ok = at(i * modes[m].x / 60, i * modes[m].y / 60) && ok;
            pump(10);
        }
        check(ok, "move in another mode");
        ChangeDisplaySettings(NULL, 0);
        pump(500);
    }
    check(GetSystemMetrics(SM_CXSCREEN) == width && GetSystemMetrics(SM_CYSCREEN) == height, "back in the desktop mode");

    for (int i = 0; i < 3; ++i) DestroyCursor(cursors[i]);
}

int main(int argc, char** argv)
{
    const BOOL show = argc > 1 && !strcmp(argv[1], "show");
    const int type = argc > 2 ? atoi(argv[2]) : 0;
    const int seconds = argc > 3 ? atoi(argv[3]) : 5;
    if (argc > 5) origin_x = atoi(argv[4]), origin_y = atoi(argv[5]);
    if (type < 0 || type >= (int)TYPES) return 1;

    POINT before;
    GetCursorPos(&before);
    current = make(show ? type : 3);
    WNDCLASS wc = { 0 };
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = "pointer-check";
    RegisterClass(&wc);
    HWND wnd = CreateWindowEx(WS_EX_TOPMOST, wc.lpszClassName, wc.lpszClassName, WS_POPUP | WS_VISIBLE, 0, 0,
                              GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL,
                              wc.hInstance, NULL);
    SetForegroundWindow(wnd);
    pump(300);
    if (show)
    {
        SetCursorPos(origin_x, origin_y);
        SetCursor(current);
        printf("%s\n", names[type]);
        fflush(stdout);
        pump(seconds * 1000);
    }
    else
    {
        stress();
        printf("%d checks, %d failures\n", checks, failures);
    }
    DestroyWindow(wnd);
    SetCursorPos(before.x, before.y);
    return failures != 0;
}
