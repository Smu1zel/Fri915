// MS-PL. Do the Direct3D and OpenGL drivers follow the settings for videos and 3D programs of the
// control panel? Needs an administrator, because the settings are for the whole computer.
//
// The video settings are changed for a few seconds and put back. The 3D settings are only set for
// this program, which starts itself again for every combination, because a driver reads them once.
// gcc -O2 -Wall -static settings-check.c -o settings-check.exe -ld3d9 -lopengl32 -lgdi32 -ladvapi32
#include <windows.h>
#include <d3d9.h>
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIDEO_KEY "SOFTWARE\\Fri915\\Video"
#define PROGRAM_KEY "SOFTWARE\\Fri915\\3D\\Programs\\settings-check.exe"
enum { PROGRAM, OFF, ON }; // VSync

static int checks, failures;

static void check(BOOL good, const char *what, double got, double wanted)
{
    ++checks;
    if (good) return;
    ++failures;
    printf("FAIL %s: %g instead of %g\n", what, got, wanted);
}

static HKEY open_key(const char *path)
{
    HKEY key = NULL;
    const LONG error = RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, NULL, &key, NULL);
    if (error) { printf("FAIL registry %ld. Run this as an administrator.\n", error); exit(1); }
    return key;
}

static void set(HKEY key, const char *name, int value) { RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value)); }

static HWND make_window(void)
{
    WNDCLASSA c = {.style = CS_OWNDC, .lpfnWndProc = DefWindowProcA, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "settings-check"};
    RegisterClassA(&c);
    return CreateWindowExA(WS_EX_TOPMOST, c.lpszClassName, "settings-check", WS_POPUP | WS_VISIBLE, 200, 200, 256, 256, NULL, NULL, c.hInstance, NULL);
}

static IDirect3DDevice9 *make_device(HWND window, UINT interval)
{
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS p = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = 256,
                               .BackBufferHeight = 256, .BackBufferFormat = D3DFMT_X8R8G8B8, .PresentationInterval = interval};
    IDirect3DDevice9 *dev = NULL;
    const HRESULT hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &dev) : E_FAIL;
    if (FAILED(hr)) { printf("FAIL no device, %08lx\n", hr); exit(1); }
    return dev;
}

// The middle of a surface that the GPU has drawn to
static DWORD read_pixel(IDirect3DDevice9 *dev, IDirect3DSurface9 *from)
{
    D3DSURFACE_DESC d;
    IDirect3DSurface9 *copy = NULL;
    D3DLOCKED_RECT r;
    DWORD pixel = 0;
    IDirect3DSurface9_GetDesc(from, &d);
    IDirect3DDevice9_CreateOffscreenPlainSurface(dev, d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &copy, NULL);
    IDirect3DDevice9_GetRenderTargetData(dev, from, copy);
    if (SUCCEEDED(IDirect3DSurface9_LockRect(copy, &r, NULL, D3DLOCK_READONLY))) {
        pixel = ((DWORD *)((BYTE *)r.pBits + r.Pitch * (d.Height / 2)))[d.Width / 2] & 0xffffff;
        IDirect3DSurface9_UnlockRect(copy);
    }
    IDirect3DSurface9_Release(copy);
    return pixel;
}

// ---- Videos ----

static int to_byte(double v) { return v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5); }

static void check_video(void)
{
    static const char *const names[4] = {"Brightness", "Contrast", "Hue", "Saturation"};
    static const int settings[][4] = {
        {0, 100, 0, 100}, {40, 100, 0, 100}, {-40, 100, 0, 100}, {0, 150, 0, 100}, {0, 50, 0, 100}, {0, 100, 90, 100},
        {0, 100, -45, 100}, {0, 100, 0, 0}, {0, 100, 0, 200}, {20, 80, 30, 120}, {500, 100, 0, 100}, {0, 100, 0, 100},
    };
    static const BYTE colors[][3] = {{16, 128, 128}, {235, 128, 128}, {126, 128, 128}, {90, 100, 160}, {150, 160, 90}};
    IDirect3DDevice9 *dev = make_device(make_window(), D3DPRESENT_INTERVAL_IMMEDIATE);
    IDirect3DSurface9 *yuv = NULL, *target = NULL;
    DWORD before[4], size[4], type;
    const HKEY key = open_key(VIDEO_KEY);
    for (int i = 0; i < 4; ++i) {
        size[i] = sizeof(before[i]);
        if (RegQueryValueExA(key, names[i], NULL, &type, (BYTE *)&before[i], &size[i]) || type != REG_DWORD) size[i] = 0;
    }
    IDirect3DDevice9_CreateOffscreenPlainSurface(dev, 64, 64, D3DFMT_YUY2, D3DPOOL_DEFAULT, &yuv, NULL);
    IDirect3DDevice9_CreateRenderTarget(dev, 64, 64, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL);
    if (!yuv || !target) { printf("FAIL no surfaces for videos\n"); exit(1); }
    for (unsigned s = 0; s < ARRAYSIZE(settings); ++s) {
        for (int i = 0; i < 4; ++i) set(key, names[i], settings[s][i]);
        Sleep(600); // The driver looks twice per second.
        for (unsigned c = 0; c < ARRAYSIZE(colors); ++c) {
            D3DLOCKED_RECT r;
            char text[80];
            const double light = settings[s][0] > 100 ? 0 : settings[s][0], contrast = settings[s][1] / 100.0; // Out of range: ignored
            const double turn = settings[s][2] * 3.14159265358979 / 180, strength = contrast * settings[s][3] / 100.0;
            const double y = ((colors[c][0] - 16) * contrast + light) * 255 / 219;
            const double cb = colors[c][1] - 128, cr = colors[c][2] - 128;
            const double u = (cb * cos(turn) + cr * sin(turn)) * strength * 255 / 224, v = (cr * cos(turn) - cb * sin(turn)) * strength * 255 / 224;
            const int wanted[3] = {to_byte(y + 1.402 * v), to_byte(y - 0.344136 * u - 0.714136 * v), to_byte(y + 1.772 * u)}; // BT.601
            if (FAILED(IDirect3DSurface9_LockRect(yuv, &r, NULL, 0))) { printf("FAIL lock\n"); exit(1); }
            for (int row = 0; row < 64; ++row)
                for (int i = 0; i < 32; ++i)
                    ((DWORD *)((BYTE *)r.pBits + row * r.Pitch))[i] = colors[c][0] | colors[c][1] << 8 | colors[c][0] << 16 | (DWORD)colors[c][2] << 24;
            IDirect3DSurface9_UnlockRect(yuv);
            IDirect3DDevice9_StretchRect(dev, yuv, NULL, target, NULL, D3DTEXF_NONE);
            const DWORD got = read_pixel(dev, target);
            for (int i = 0; i < 3; ++i) {
                const int value = got >> (16 - 8 * i) & 255;
                snprintf(text, sizeof(text), "setting %u, color %u, %s", s, c, i == 0 ? "red" : i == 1 ? "green" : "blue");
                check(abs(value - wanted[i]) <= 2, text, value, wanted[i]);
            }
        }
    }
    for (int i = 0; i < 4; ++i)
        if (size[i]) set(key, names[i], before[i]);
        else RegDeleteValueA(key, names[i]);
    RegCloseKey(key);
    IDirect3DDevice9_Release(dev);
}

// ---- 3D programs, in a process of their own ----

// The level that a texture is read from when it is eight times as small in one direction only.
// Every level has another brightness. Anisotropic filtering takes larger levels.
static int level_d3d(int asked)
{
    static const struct { float x, y, z, w, u, v; } quad[4] = {{0, 0, 0, 1, 0, 0}, {256, 0, 0, 1, 8, 0}, {0, 256, 0, 1, 0, 1}, {256, 256, 0, 1, 8, 1}};
    IDirect3DDevice9 *dev = make_device(make_window(), D3DPRESENT_INTERVAL_IMMEDIATE);
    IDirect3DTexture9 *t = NULL;
    IDirect3DSurface9 *target = NULL;
    IDirect3DDevice9_CreateTexture(dev, 256, 256, 0, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &t, NULL);
    for (int i = 0; i < 9; ++i) {
        D3DLOCKED_RECT r;
        IDirect3DTexture9_LockRect(t, i, &r, NULL, 0);
        for (int y = 0; y < 256 >> i; ++y)
            for (int x = 0; x < 256 >> i; ++x) ((DWORD *)((BYTE *)r.pBits + y * r.Pitch))[x] = 0x101010 * i;
        IDirect3DTexture9_UnlockRect(t, i);
    }
    IDirect3DDevice9_BeginScene(dev);
    IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)t);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, asked > 1 ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAXANISOTROPY, asked);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
    IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
    IDirect3DDevice9_EndScene(dev);
    IDirect3DDevice9_GetRenderTarget(dev, 0, &target);
    return ((read_pixel(dev, target) & 255) * 10 + 8) / 16; // In tenths
}

static HDC start_gl(void)
{
    const PIXELFORMATDESCRIPTOR p = {.nSize = sizeof(p), .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                     .iPixelType = PFD_TYPE_RGBA, .cColorBits = 32};
    const HDC dc = GetDC(make_window());
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p) || !wglMakeCurrent(dc, wglCreateContext(dc))) { printf("FAIL no OpenGL\n"); exit(1); }
    return dc;
}

static int level_gl(int asked)
{
    static DWORD pixels[256 * 256];
    BYTE got[4] = {0};
    start_gl();
    for (int i = 0; i < 9; ++i) {
        for (int k = 0; k < 256 * 256; ++k) pixels[k] = 0x101010 * i;
        glTexImage2D(GL_TEXTURE_2D, i, GL_RGBA, 256 >> i, 256 >> i, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, asked);
    glEnable(GL_TEXTURE_2D);
    glBegin(GL_TRIANGLE_STRIP);
    glTexCoord2f(0, 0); glVertex2f(-1, -1);
    glTexCoord2f(8, 0); glVertex2f(1, -1);
    glTexCoord2f(0, 1); glVertex2f(-1, 1);
    glTexCoord2f(8, 1); glVertex2f(1, 1);
    glEnd();
    glReadPixels(128, 128, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
    return (got[0] * 10 + 8) / 16;
}

static double seconds(void)
{
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / f.QuadPart;
}

// Frames per second in percent of the refresh rate
static int rate(BOOL gl, int interval)
{
    const HDC screen = GetDC(NULL);
    const int hertz = GetDeviceCaps(screen, VREFRESH);
    IDirect3DDevice9 *dev = NULL;
    HDC dc = NULL;
    if (gl) {
        dc = start_gl();
        BOOL (WINAPI *swap)(int) = (void *)wglGetProcAddress("wglSwapIntervalEXT");
        if (swap) swap(interval);
    } else {
        dev = make_device(make_window(), interval ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE);
    }
    double start = 0, now;
    int frames = -10; // The first ones are not even.
    do {
        if (gl) {
            glClear(GL_COLOR_BUFFER_BIT);
            SwapBuffers(dc);
        } else {
            IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0);
            IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        }
        now = seconds();
        if (!frames++) start = now;
    } while (frames <= 0 || now - start < 1.5);
    return (int)(100 * (frames - 1) / (now - start) / hertz + 0.5);
}

static int run_again(const char *what, int argument)
{
    char path[MAX_PATH], line[MAX_PATH + 40];
    STARTUPINFOA start = {.cb = sizeof(start)};
    PROCESS_INFORMATION p;
    DWORD code = 0;
    GetModuleFileNameA(NULL, path, sizeof(path));
    snprintf(line, sizeof(line), "\"%s\" %s %d", path, what, argument);
    if (!CreateProcessA(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &start, &p)) return -1;
    WaitForSingleObject(p.hProcess, 30000);
    GetExitCodeProcess(p.hProcess, &code);
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    return (int)code - 1000; // So that a crash cannot look like a result
}

static void check_3d(void)
{
    // Setting, what the program asks for, and the level in tenths: from, to. Gen 3 filters up to four times.
    static const int levels[][4] = {{0, 1, 28, 31}, {0, 16, 0, 12}, {1, 16, 28, 31}, {2, 1, 15, 22}, {4, 1, 0, 12}, {16, 1, 0, 12}};
    // VSync, interval of the program, and the frame rate in percent of the refresh rate
    static const int rates[][4] = {{PROGRAM, 0, 150, 1000000}, {PROGRAM, 1, 80, 110}, {ON, 0, 80, 110}, {ON, 1, 80, 110}, {OFF, 0, 150, 1000000}, {OFF, 1, 0, 0}};
    const HKEY key = open_key(PROGRAM_KEY);
    char text[100];
    for (int gl = 0; gl < 2; ++gl) {
        set(key, "VSync", PROGRAM);
        for (unsigned i = 0; i < ARRAYSIZE(levels); ++i) {
            const int *l = levels[i];
            set(key, "Anisotropy", l[0]);
            const int got = run_again(gl ? "level-gl" : "level-d3d", l[1]);
            snprintf(text, sizeof(text), "%s, filter %d, program %d, level in tenths", gl ? "OpenGL" : "Direct3D", l[0], l[1]);
            printf("%s: %d\n", text, got);
            check(got >= l[2] && got <= l[3], text, got, l[2]);
        }
        set(key, "Anisotropy", 0);
        for (unsigned i = 0; i < ARRAYSIZE(rates); ++i) {
            const int *r = rates[i];
            // Direct3D waits by itself, and no driver can turn that off.
            const int low = r[2] ? r[2] : gl ? 150 : 80, high = r[3] ? r[3] : gl ? 1000000 : 110;
            set(key, "VSync", r[0]);
            const int got = run_again(gl ? "rate-gl" : "rate-d3d", r[1]);
            snprintf(text, sizeof(text), "%s, VSync %d, program %d, percent of the refresh rate", gl ? "OpenGL" : "Direct3D", r[0], r[1]);
            printf("%s: %d\n", text, got);
            check(got >= low && got <= high, text, got, low);
        }
    }
    RegCloseKey(key);
    RegDeleteKeyExA(HKEY_LOCAL_MACHINE, PROGRAM_KEY, KEY_WOW64_64KEY, 0);
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        const int argument = atoi(argv[2]);
        if (!strcmp(argv[1], "level-d3d")) return 1000 + level_d3d(argument);
        if (!strcmp(argv[1], "level-gl")) return 1000 + level_gl(argument);
        return 1000 + rate(!strcmp(argv[1], "rate-gl"), argument);
    }
    if (argc < 2 || !strcmp(argv[1], "video")) check_video();
    if (argc < 2 || !strcmp(argv[1], "3d")) check_3d();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}