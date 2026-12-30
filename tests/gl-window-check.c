/* Checks that OpenGL frames arrive on the screen in the right place, with
 * desktop composition on or off, and measures how fast.
 *
 *   gl-window-check [off]     off turns composition off for the test
 *   gcc -O2 -o gl-window-check.exe gl-window-check.c -lopengl32 -ldwmapi -lgdi32 -luser32 */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <dwmapi.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    ++checks;
    if (!ok) { ++failures; printf("FAIL %s\n", what); }
}
static DWORD WINAPI watchdog(void *arg)
{
    (void)arg;
    Sleep(50000);
    printf("FAIL still running after 50 s\n");
    fflush(stdout);
    ExitProcess(3);
}
static void pump(void)
{
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

/* Four colours, red at the top left */
static void draw(HWND w, HDC dc, float shade)
{
    RECT r;
    GetClientRect(w, &r);
    glViewport(0, 0, r.right, r.bottom);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; ++i)
    {
        const float x = (float)(i & 1) - 1, y = i & 2 ? -1.0f : 0.0f;
        glColor3f(i == 0 || i == 3 ? shade : 0, i == 1 || i == 3 ? shade : 0, i == 2 ? shade : 0);
        glVertex2f(x, y); glVertex2f(x + 1, y); glVertex2f(x + 1, y + 1); glVertex2f(x, y + 1);
    }
    glEnd();
    SwapBuffers(dc);
}

/* A balloon in front of the window is not a fault. With composition off,
 * Windows also shows layered windows that are behind a presented one. */
static BOOL composed;
static BOOL covered(HWND w, POINT p)
{
    BOOL above = TRUE;
    for (HWND o = GetTopWindow(NULL); o; o = GetWindow(o, GW_HWNDNEXT))
    {
        RECT r;
        if (o == w) { above = FALSE; continue; }
        if (!above && (composed || !(GetWindowLongA(o, GWL_EXSTYLE) & WS_EX_LAYERED))) continue;
        if (IsWindowVisible(o) && GetWindowRect(o, &r) && PtInRect(&r, p)) return TRUE;
    }
    return FALSE;
}

static void look(HWND w, const char *what)
{
    static const COLORREF want[4] = {RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0)};
    RECT r;
    HDC dc;
    GetClientRect(w, &r);
    dc = GetDC(NULL);
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 2; ++k)
        {
            /* Next to the centre and next to the corner of the client area */
            POINT p = {i & 1 ? k ? r.right - 1 : r.right / 2 + 2 : k ? 0 : r.right / 2 - 3,
                       i & 2 ? k ? r.bottom - 1 : r.bottom / 2 + 2 : k ? 0 : r.bottom / 2 - 3};
            char text[160];
            COLORREF got;
            ClientToScreen(w, &p);
            if (covered(w, p))
            {
                printf("%s: something covers %ld,%ld\n", what, p.x, p.y);
                continue;
            }
            got = GetPixel(dc, p.x, p.y);
            snprintf(text, sizeof(text), "%s: %06lx instead of %06lx at %ld,%ld, part %d", what, got, want[i], p.x, p.y, i);
            check(got == want[i], text);
        }
    ReleaseDC(NULL, dc);
}

static void settle(HWND w, HDC dc)
{
    for (int i = 0; i < 4; ++i)
    {
        pump();
        draw(w, dc, 1);
        glFinish();
        if (composed) DwmFlush(); else Sleep(20);
    }
}

static double rate(HWND w, HDC dc, double seconds)
{
    LARGE_INTEGER f, start, now;
    int n = 0;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&start);
    do
    {
        pump();
        draw(w, dc, (n++ & 63) / 63.0f);
        QueryPerformanceCounter(&now);
    } while (now.QuadPart - start.QuadPart < seconds * f.QuadPart);
    return n * (double)f.QuadPart / (now.QuadPart - start.QuadPart);
}

int main(int argc, char **argv)
{
    static const int size[4][2] = {{320, 240}, {641, 361}, {200, 150}, {900, 500}};
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    WNDCLASSA wc = {CS_OWNDC, DefWindowProcA};
    BOOL off = TRUE;
    BOOL (WINAPI *interval)(int);
    HWND w;
    HDC dc;
    HGLRC rc;
    double r;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (argc > 1 && !strcmp(argv[1], "off"))
    {
        DwmEnableComposition(DWM_EC_DISABLECOMPOSITION); /* Until this program ends */
        Sleep(1000);
    }
    DwmIsCompositionEnabled(&composed);
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "gl-window-check";
    RegisterClassA(&wc);
    w = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "OpenGL", WS_OVERLAPPEDWINDOW, 60, 40, 400, 300, NULL, NULL, wc.hInstance, NULL);
    DwmSetWindowAttribute(w, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    const DWORD square = 1; /* DWMWCP_DONOTROUND: Windows 11 rounds the corners that this looks at */
    DwmSetWindowAttribute(w, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &square, sizeof(square));
    dc = GetDC(w);
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    rc = wglCreateContext(dc);
    check(rc && wglMakeCurrent(dc, rc), "context");
    if (!rc) return 1;
    printf("composition %s, %s\n", composed ? "on" : "off", (const char *)glGetString(GL_RENDERER));
    check(strstr((const char *)glGetString(GL_RENDERER), "i915") || strstr((const char *)glGetString(GL_RENDERER), "Mesa Intel"), "renderer");
    ShowWindow(w, SW_SHOWNOACTIVATE);
    for (int i = 0; i < 4; ++i)
    {
        RECT c = {0, 0, size[i][0], size[i][1]};
        char text[40];
        AdjustWindowRect(&c, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(w, NULL, 60 + i * 20, 40 + i * 15, c.right - c.left, c.bottom - c.top, SWP_NOZORDER | SWP_NOACTIVATE);
        settle(w, dc);
        sprintf(text, "%dx%d", size[i][0], size[i][1]);
        look(w, text);
    }
    interval = (BOOL (WINAPI *)(int))(void *)wglGetProcAddress("wglSwapIntervalEXT");
    check(interval != NULL, "wglSwapIntervalEXT");
    if (interval)
    {
        interval(1);
        r = rate(w, dc, 2);
        printf("900x500 with vsync: %.1f frames/s\n", r);
        /* What the monitor does. Windows rounds: 59 can be 59.94. */
        DEVMODEA mode = {0};
        mode.dmSize = sizeof(mode);
        EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &mode);
        const double hz = mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
        check(r > hz * 0.95 && r < hz * 1.05 + 1, "vsync rate");
        interval(0);
        r = rate(w, dc, 2);
        printf("900x500 without: %.1f frames/s\n", r);
        check(r > 30, "free rate");
    }
    settle(w, dc);
    look(w, "after the measurement");
    SetWindowPos(w, NULL, 200, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (composed) { DwmFlush(); DwmFlush(); look(w, "moved without drawing"); }
    check(glGetError() == GL_NO_ERROR, "glGetError");
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    DestroyWindow(w);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
