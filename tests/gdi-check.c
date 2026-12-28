// MS-PL. Draws with GDI into a window and into a memory bitmap and compares them.
// The window goes through DxgkDdiRenderKm, the bitmap is software.
// gdi-check [off]: with "off" Aero is disabled and GDI draws on the screen itself.
// gcc -O2 -Wall -static gdi-check.c -o gdi-check.exe -lgdi32 -luser32 -lmsimg32 -ldwmapi
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 640, H = 480 };
static HWND window;
static HDC win, mem, read, src[2]; // src: a device bitmap and a memory bitmap, same pixels
static DWORD *memBits, *readBits, *srcBits;
static int checks, failures;
static BOOL gpu;     // Does the GPU draw the window? Else it is software too
static int anyAlpha; // The next picture may differ in alpha

static HDC bitmap(int w, int h, DWORD** bits)
{
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP b = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void**)bits, NULL, 0);
    SelectObject(dc, b);
    return dc;
}

static void compare(const char* name, int tolerance)
{
    int x, y, c, bad = 0, worst = 0, fx = 0, fy = 0, badA = 0, worstA = 0;
    DWORD got = 0, want = 0, gotA = 0, wantA = 0;
    GdiFlush();
    BitBlt(read, 0, 0, W, H, win, 0, 0, SRCCOPY);
    GdiFlush();
    for (y = 0; y < H; ++y)
        for (x = 0; x < W; ++x)
        {
            const DWORD a = readBits[y * W + x], b = memBits[y * W + x];
            int d = 0;
            for (c = 0; c < 24; c += 8)
            {
                const int e = abs((int)(a >> c & 255) - (int)(b >> c & 255));
                if (e > d) d = e;
            }
            const int ea = abs((int)(a >> 24) - (int)(b >> 24));
            if (ea > worstA) worstA = ea;
            if (ea > tolerance && !anyAlpha && !badA++) { gotA = a; wantA = b; }
            if (d > worst) worst = d;
            if (d > tolerance && !bad++) { fx = x; fy = y; got = a; want = b; }
        }
    ++checks;
    if (bad || badA) ++failures;
    printf("%s %-34s worst %d", bad || badA ? "FAIL" : "ok  ", name, worst);
    anyAlpha = 0;
    if (bad) printf(", %d pixels, first %d,%d got %06lx want %06lx", bad, fx, fy, got & 0xffffff, want & 0xffffff);
    if (badA) printf(", alpha worst %d, %d pixels, got %08lx want %08lx", worstA, badA, gotA, wantA);
    puts("");
    if (bad || badA) BitBlt(win, 0, 0, W, H, mem, 0, 0, SRCCOPY); // Start the next one equal
}

static DWORD alpha(int x, int y) { return (DWORD)((x + y * 2) % 256) << 24; }

// A known picture in both places
static void reset(void)
{
    int x, y;
    for (y = 0; y < H; ++y)
        for (x = 0; x < W; ++x)
            memBits[y * W + x] = alpha(x, y) | (x * 5 + y) % 256 << 16 | (y * 3 + x / 2) % 256 << 8 | ((x ^ y) * 7) % 256;
    BitBlt(win, 0, 0, W, H, mem, 0, 0, SRCCOPY);
}

#define BOTH(call) do { HDC dc = win; int s = 0; call; dc = mem; s = 1; call; (void)s; (void)dc; } while (0)

static void clip(int on)
{
    HRGN r = NULL;
    if (on)
    {
        HRGN h = CreateEllipticRgn(120, 60, 420, 300);
        r = CreateEllipticRgn(40, 30, 600, 440);
        CombineRgn(r, r, h, RGN_DIFF);
    }
    SelectClipRgn(win, r);
    SelectClipRgn(mem, r);
    if (r) DeleteObject(r);
}

static void fills(void)
{
    static const struct { DWORD rop; const char* name; } rops[] = {
        {PATCOPY, "PATCOPY"}, {PATINVERT, "PATINVERT"}, {DSTINVERT, "DSTINVERT"}, {0x00A50065, "PDxn"},
        {0x00A000C9, "PATAND"}, {0x00FA0089, "PATOR"}, {BLACKNESS, "BLACKNESS"}, {WHITENESS, "WHITENESS"},
        {0x000500A9, "DPon"}, {0x00500325, "PDna"}
    };
    unsigned i;
    int n;
    for (n = 0; n < 2; ++n)
        for (i = 0; i < ARRAYSIZE(rops); ++i)
        {
            char name[64];
            HBRUSH b = CreateSolidBrush(RGB(0x35, 0xc9, 0x7e));
            reset();
            clip(n);
            SelectObject(win, b);
            SelectObject(mem, b);
            BOTH(PatBlt(dc, 13, 21, 500, 401, rops[i].rop));
            clip(0);
            sprintf(name, "fill %s%s", rops[i].name, n ? ", clipped" : "");
            compare(name, 0);
            SelectObject(win, GetStockObject(NULL_BRUSH));
            SelectObject(mem, GetStockObject(NULL_BRUSH));
            DeleteObject(b);
        }
}

static void copies(void)
{
    static const struct { DWORD rop; const char* name; } rops[] = {
        {SRCCOPY, "SRCCOPY"}, {SRCINVERT, "SRCINVERT"}, {SRCAND, "SRCAND"}, {SRCPAINT, "SRCPAINT"},
        {NOTSRCCOPY, "NOTSRCCOPY"}, {SRCERASE, "SRCERASE"}, {0x00220326, "DSna"}, {0x00990066, "DSxn"}
    };
    static const int moves[][2] = {{7, 0}, {-7, 0}, {0, 9}, {0, -9}, {11, 5}, {-11, 5}, {11, -5}, {-11, -5}, {150, 90}};
    char name[64];
    unsigned i;
    int n;
    for (n = 0; n < 2; ++n)
        for (i = 0; i < ARRAYSIZE(rops); ++i)
        {
            reset();
            clip(n);
            BOTH(BitBlt(dc, 31, 17, 200, 180, src[s], 5, 9, rops[i].rop));
            clip(0);
            sprintf(name, "copy %s%s", rops[i].name, n ? ", clipped" : "");
            compare(name, 0);
        }
    reset();
    BOTH(BitBlt(dc, 300, 100, 200, 180, srcBits ? src[1] : 0, 5, 9, SRCCOPY));
    compare("copy from memory", 0);
    for (n = 0; n < 2; ++n)
        for (i = 0; i < ARRAYSIZE(moves); ++i)
        {
            const int dx = moves[i][0], dy = moves[i][1];
            reset();
            clip(n);
            BOTH(BitBlt(dc, 160 + dx, 100 + dy, 300, 250, dc, 160, 100, SRCCOPY));
            clip(0);
            sprintf(name, "move by %d,%d%s", dx, dy, n ? ", clipped" : "");
            compare(name, 0);
        }
}

static void stretches(void)
{
    static const int sizes[][2] = {{256, 256}, {512, 384}, {128, 128}, {64, 85}, {301, 77}, {600, 400}, {255, 257}};
    char name[64];
    unsigned i;
    SetStretchBltMode(win, COLORONCOLOR);
    SetStretchBltMode(mem, COLORONCOLOR);
    for (i = 0; i < ARRAYSIZE(sizes); ++i)
    {
        const int w = sizes[i][0], h = sizes[i][1];
        reset();
        BOTH(StretchBlt(dc, 10, 12, w, h, src[s], 0, 0, 256, 256, SRCCOPY));
        sprintf(name, "stretch 256x256 to %dx%d", w, h);
        compare(name, 0);
    }
    reset();
    BOTH(StretchBlt(dc, 20, 20, 400, 300, src[s], 0, 0, 40, 30, SRCCOPY));
    compare("stretch 40x30 by 10", 0);
}

// Software GDI of 64-bit Windows skips pixels with alpha 0, even if they have a color. The formula
// in the documentation adds the color, and so does 32-bit Windows.
static BOOL skipsEmptyPixels(void)
{
    static const BLENDFUNCTION f = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    DWORD *from, *to;
    HDC a = bitmap(1, 1, &from), b = bitmap(1, 1, &to);
    *from = 0x00ff00ff;
    *to = 0;
    GdiAlphaBlend(b, 0, 0, 1, 1, a, 0, 0, 1, 1, f);
    GdiFlush();
    const BOOL skips = !*to;
    DeleteDC(a);
    DeleteDC(b);
    return skips;
}

static void addEmptyPixels(int left, int top, int alpha)
{
    int x, y, c;
    GdiFlush();
    for (y = 0; y < 256; ++y)
        for (x = 0; x < 256; ++x)
        {
            const DWORD s = srcBits[y * 256 + x];
            DWORD* d = &memBits[(y + top) * W + x + left];
            if (s >> 24 || !PtVisible(mem, x + left, y + top)) continue;
            for (c = 0; c < 24; c += 8)
            {
                const DWORD sum = (*d >> c & 255) + ((s >> c & 255) * alpha + 127) / 255;
                *d = (*d & ~(255u << c)) | min(sum, 255) << c;
            }
        }
}

static void blends(void)
{
    const BOOL skips = gpu && skipsEmptyPixels(); // Else both are software
    static const BYTE alphas[] = {255, 200, 128, 1};
    char name[64];
    unsigned i;
    int n, per;
    for (n = 0; n < 2; ++n)
        for (per = 0; per < 2; ++per)
            for (i = 0; i < ARRAYSIZE(alphas); ++i)
            {
                const BLENDFUNCTION f = {AC_SRC_OVER, 0, alphas[i], per ? AC_SRC_ALPHA : 0};
                reset();
                clip(n);
                BOTH(GdiAlphaBlend(dc, 40, 50, 256, 256, src[s], 0, 0, 256, 256, f));
                if (per && skips) addEmptyPixels(40, 50, alphas[i]);
                clip(0);
                sprintf(name, "blend alpha %d%s%s", alphas[i], per ? ", per pixel" : "", n ? ", clipped" : "");
                compare(name, 2);
            }
    reset();
    BOTH(GdiTransparentBlt(dc, 40, 50, 256, 256, src[s], 0, 0, 256, 256, RGB(255, 0, 255)));
    anyAlpha = 1; // We copy it as the WDK says, software GDI clears it.
    compare("color key", 0);
    reset();
    BOTH(GdiTransparentBlt(dc, 40, 50, 384, 128, src[s], 0, 0, 256, 256, RGB(255, 0, 255)));
    anyAlpha = 1;
    compare("color key, stretched", 0);
}

static void text(void)
{
    static const struct { int quality; const char* name; } kinds[] = {
        {NONANTIALIASED_QUALITY, "plain"}, {ANTIALIASED_QUALITY, "antialiased"}, {CLEARTYPE_QUALITY, "ClearType"}
    };
    static const COLORREF colors[] = {RGB(0, 0, 0), RGB(255, 255, 255), RGB(200, 30, 90), RGB(0, 90, 255)};
    static const wchar_t line[] = L"The quick brown fox jumps over the lazy dog 0123456789";
    char name[64];
    unsigned i, c;
    int n, bg, y;
    for (i = 0; i < ARRAYSIZE(kinds); ++i)
        for (c = 0; c < ARRAYSIZE(colors); ++c)
            for (bg = 0; bg < 2; ++bg)
            {
                n = c & 1;
                HFONT f = CreateFontW(-17, 0, 0, 0, c == 2 ? 700 : 400, c == 3, 0, 0, DEFAULT_CHARSET, 0, 0,
                                      kinds[i].quality, 0, L"Segoe UI");
                reset();
                if (bg)
                {
                    RECT all = {0, 0, W, H};
                    HBRUSH b = CreateSolidBrush(c == 1 ? RGB(20, 40, 60) : RGB(240, 240, 240));
                    BOTH(FillRect(dc, &all, b));
                    DeleteObject(b);
                }
                clip(n);
                BOTH(SelectObject(dc, f); SetTextColor(dc, colors[c]); SetBkMode(dc, TRANSPARENT);
                     for (y = 0; y < 18; ++y) TextOutW(dc, 10 + y, 8 + y * 25, line, ARRAYSIZE(line) - 1));
                clip(0);
                // The WDK keeps the old alpha under smooth text. Software GDI clears it.
                GdiFlush();
                if (gpu && i && !bg)
                    for (y = 0; y < W * H; ++y) memBits[y] = (memBits[y] & 0xffffff) | alpha(y % W, y / W);
                sprintf(name, "%s text %06lx on %s%s", kinds[i].name, colors[c], bg ? "plain" : "picture",
                        n ? ", clipped" : "");
                compare(name, i ? 3 : 0);
                BOTH(SelectObject(dc, GetStockObject(SYSTEM_FONT)));
                DeleteObject(f);
            }
}

// Bitmaps wider than the screen, with drawing the CPU does. Windows gets new staging buffers for them
// and crashes in cdd.dll later if the driver gives those a pitch it does not like.
static void large(void)
{
    static const int widths[] = {512, 1024, 1500, 1536, 2048, 2560};
    const int h = 800;
    unsigned i;
    int x, y, n;
    for (i = 0; i < ARRAYSIZE(widths); ++i)
    {
        const int w = widths[i];
        DWORD *want, *got;
        char name[64];
        int bad = 0;
        HDC a = bitmap(w, h, &want), b = bitmap(w, h, &got), dev = CreateCompatibleDC(win), one;
        HBITMAP surface = CreateCompatibleBitmap(win, w, h), dot;
        SelectObject(dev, surface);
        for (y = 0; y < h; ++y)
            for (x = 0; x < w; ++x) want[y * w + x] = (x * 5 + y) % 256 << 16 | (y * 3) % 256 << 8 | (x ^ y) % 256;
        BitBlt(dev, 0, 0, w, h, a, 0, 0, SRCCOPY);
        for (n = 0; n < 2; ++n)
        {
            HDC dc = n ? a : dev;
            SelectObject(dc, GetStockObject(GRAY_BRUSH));
            Ellipse(dc, 3, 5, w - 7, h - 9);
            MoveToEx(dc, 0, 0, NULL);
            LineTo(dc, w, h);
        }
        BitBlt(b, 0, 0, w, h, dev, 0, 0, SRCCOPY);
        GdiFlush();
        for (y = 0; y < h * w; ++y) bad += ((want[y] ^ got[y]) & 0xffffff) != 0;
        // The next small one uses the same staging buffer
        one = CreateCompatibleDC(win);
        dot = CreateCompatibleBitmap(win, 1, 1);
        SelectObject(one, dot);
        SetPixel(one, 0, 0, RGB(1, 2, 3));
        bad += GetPixel(one, 0, 0) != RGB(1, 2, 3);
        ++checks;
        if (bad) ++failures;
        sprintf(name, "bitmap %dx%d", w, h);
        printf("%s %-34s %d pixels differ\n", bad ? "FAIL" : "ok  ", name, bad);
        DeleteDC(one);
        DeleteObject(dot);
        DeleteDC(dev);
        DeleteObject(surface);
        DeleteObject(SelectObject(a, CreateBitmap(1, 1, 1, 1, NULL)));
        DeleteObject(SelectObject(b, CreateBitmap(1, 1, 1, 1, NULL)));
        DeleteDC(a);
        DeleteDC(b);
    }
}
static void speed(void)
{
    LARGE_INTEGER f, a, b;
    HBRUSH brush = CreateSolidBrush(RGB(10, 200, 30));
    const BLENDFUNCTION blend = {AC_SRC_OVER, 0, 128, 0};
    RECT r = {0, 0, W, H};
    int i, t;
    static const char* names[] = {"fill 640x480", "copy 256x256", "scroll 600x440", "blend 256x256", "text line"};
    QueryPerformanceFrequency(&f);
    SetBkMode(win, TRANSPARENT);
    for (t = 0; t < 5; ++t)
    {
        const int count = t == 4 ? 4000 : 1000;
        GetPixel(win, 0, 0);
        QueryPerformanceCounter(&a);
        for (i = 0; i < count; ++i)
        {
            if (t == 0) FillRect(win, &r, brush);
            if (t == 1) BitBlt(win, i & 63, 0, 256, 256, src[0], 0, 0, SRCCOPY);
            if (t == 2) BitBlt(win, 0, 0, 600, 440, win, 3, 5, SRCCOPY);
            if (t == 3) GdiAlphaBlend(win, i & 63, 0, 256, 256, src[0], 0, 0, 256, 256, blend);
            if (t == 4) TextOutW(win, 5, i % 400, L"The quick brown fox jumps over", 30);
        }
        GetPixel(win, 0, 0); // Waits for all of it
        QueryPerformanceCounter(&b);
        printf("     %-16s %8.1f us each\n", names[t], (b.QuadPart - a.QuadPart) * 1e6 / f.QuadPart / count);
    }
    DeleteObject(brush);
}

int main(int argc, char** argv)
{
    MSG m;
    int x, y;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && !strcmp(argv[1], "off")) { DwmEnableComposition(DWM_EC_DISABLECOMPOSITION); Sleep(1000); }
    BOOL aero = FALSE;
    DwmIsCompositionEnabled(&aero);
    window = CreateWindowExA(WS_EX_TOPMOST, "STATIC", "gdi-check", WS_POPUP | WS_VISIBLE, 200, 80, W, H, 0, 0, 0, 0);
    while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessage(&m);
    Sleep(600);
    // Over the text on purpose: under a software pointer Windows draws clipped ClearType twice.
    SetCursorPos(300, 120);
    win = GetDC(window);
    mem = bitmap(W, H, &memBits);
    read = bitmap(W, H, &readBits);
    src[1] = bitmap(256, 256, &srcBits);
    // Premultiplied colors, with areas in the color key
    for (y = 0; y < 256; ++y)
        for (x = 0; x < 256; ++x)
        {
            const DWORD a = (x + y) / 2, r = x * a / 255, g = y * a / 255, b = (x ^ y) * a / 255;
            srcBits[y * 256 + x] = x / 16 % 4 == 1 && y / 16 % 4 == 2 ? 0x00ff00ff : a << 24 | r << 16 | g << 8 | b;
        }
    src[0] = CreateCompatibleDC(win);
    SelectObject(src[0], CreateCompatibleBitmap(win, 256, 256));
    BitBlt(src[0], 0, 0, 256, 256, src[1], 0, 0, SRCCOPY);
    // With two monitors that are wider than a texture the driver leaves all windows in normal memory
    typedef BOOL (WINAPI *shared_fn)(HWND, HANDLE*, LUID*, ULONG*, ULONG*, ULONGLONG*);
    shared_fn shared = (shared_fn)(void*)GetProcAddress(GetModuleHandleA("user32.dll"), "DwmGetDxSharedSurface");
    HANDLE surface = NULL; LUID luid; ULONG format, flags; ULONGLONG id;
    gpu = aero && shared && shared(window, &surface, &luid, &format, &flags, &id);
    printf("Aero %s, the %s draws\n", aero ? "on" : "off", gpu ? "GPU" : "processor");
    reset();
    compare("picture", 0);
    fills();
    copies();
    stretches();
    blends();
    text();
    large();
    speed();
    ReleaseDC(window, win);
    DestroyWindow(window);
    printf("%s %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures != 0;
}
