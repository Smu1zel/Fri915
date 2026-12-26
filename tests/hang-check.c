/* MS-PL. Does the driver bring a GPU back that has stopped?
 *
 *   hang-check slow          work that takes minutes. Windows gives up after two seconds.
 *   hang-check stream <n>    a stream that the kernel accepts but the 3D engine may not, see bad()
 *   hang-check gl            an OpenGL frame that takes minutes, and the frames after it
 *
 * Every hang makes the screen flicker. Windows stops the PC at the sixth one within a minute.
 * A Direct3D 9 device and an OpenGL context live through it, as those of other programs would.
 * cl /nologo /W3 /MT /O2 hang-check.c d3d9.lib opengl32.lib user32.lib gdi32.lib */
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <d3d9.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/igfx_shared.h"

enum { SMALL = 64, LARGE = 2048 };
enum { COLOR = 1, VERTEX, BUFFERS }; // Allocation list slots

typedef struct
{
    D3DKMT_HANDLE handle, bo[BUFFERS];
    D3DKMT_CREATECONTEXT ctx;
    unsigned side;
} DEVICE;

static D3DKMT_HANDLE adapter;
static UINT32 words[IGFX_EXEC_MAX_WORDS];
static IGFX_EXEC_RELOC relocs[8];
static unsigned count, relocCount, failures;

static void result(int ok, const char* what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static void must(const char* step, NTSTATUS status)
{
    if (!status) return;
    printf("FAIL %s: NTSTATUS %08lx\n", step, (ULONG)status);
    ExitProcess(1);
}

static D3DKMT_HANDLE create(DEVICE* d, unsigned bytes, unsigned stride)
{
    IGFX_ALLOCATION_PRIVDATA meta = {IGFX_ALLOC_PRIVDATA_MAGIC, 0, 0, 0, 32, D3DDDIFMT_A8R8G8B8};
    D3DDDI_ALLOCATIONINFO info = {0};
    D3DKMT_CREATEALLOCATION ca = {0};
    meta.Size = (bytes + 4095) & ~4095u;
    meta.Width = stride / 4;
    meta.Pitch = stride;
    meta.Height = bytes / stride;
    info.pPrivateDriverData = &meta;
    info.PrivateDriverDataSize = sizeof(meta);
    ca.hDevice = d->handle;
    ca.NumAllocations = 1;
    ca.pAllocationInfo = &info;
    must("CreateAllocation", D3DKMTCreateAllocation(&ca));
    return info.hAllocation;
}

static UINT32* lock(DEVICE* d, unsigned slot, NTSTATUS* status)
{
    D3DKMT_LOCK l = {0};
    l.hDevice = d->handle;
    l.hAllocation = d->bo[slot];
    l.Flags.LockEntire = 1;
    *status = D3DKMTLock(&l); // Waits for the GPU
    return *status ? NULL : l.pData;
}

static void unlock(DEVICE* d, unsigned slot)
{
    D3DKMT_UNLOCK u = {0};
    u.hDevice = d->handle;
    u.NumAllocations = 1;
    u.phAllocations = &d->bo[slot];
    D3DKMTUnlock(&u);
}

static void start(DEVICE* d, unsigned side)
{
    D3DKMT_CREATEDEVICE cd = {0};
    NTSTATUS status;
    float* v;
    int i;
    memset(d, 0, sizeof(*d));
    cd.hAdapter = adapter;
    must("CreateDevice", D3DKMTCreateDevice(&cd));
    d->handle = d->ctx.hDevice = cd.hDevice;
    d->ctx.EngineAffinity = 1;
    must("CreateContext", D3DKMTCreateContext(&d->ctx));
    d->side = side;
    d->bo[COLOR] = create(d, side * side * 4, side * 4);
    d->bo[VERTEX] = create(d, 4096, 4096);
    v = (float*)lock(d, VERTEX, &status);
    must("Lock", status);
    for (i = 0; i < 4; ++i, v += 4) // One quad over the whole target: XYZ and color
    {
        const UINT32 white = 0xffffffff;
        v[0] = (float)((i == 1 || i == 2) ? side : 0);
        v[1] = (float)(i >= 2 ? side : 0);
        v[2] = 0.5f;
        memcpy(&v[3], &white, 4);
    }
    unlock(d, VERTEX);
}

static void stop(DEVICE* d)
{
    D3DKMT_DESTROYDEVICE dd = {0};
    dd.hDevice = d->handle;
    must("DestroyDevice", D3DKMTDestroyDevice(&dd)); // With everything in it
}

static void emit(unsigned n, const UINT32* data)
{
    memcpy(words + count, data, n * 4);
    count += n;
}
#define EMIT(...) do { const UINT32 d_[] = {__VA_ARGS__}; emit(ARRAYSIZE(d_), d_); } while (0)

static void address(unsigned buffer, unsigned write)
{
    IGFX_EXEC_RELOC r = {count, buffer, 0, write};
    relocs[relocCount++] = r;
    words[count++] = 0;
}

static NTSTATUS submit(DEVICE* d)
{
    IGFX_EXEC_COMMAND head = {IGFX_RENDER_MAGIC, IGFX_EXEC_VERSION, count, relocCount};
    D3DKMT_RENDER r = {0};
    BYTE* out = d->ctx.pCommandBuffer;
    NTSTATUS status;
    unsigned i;
    r.hContext = d->ctx.hContext;
    r.CommandLength = sizeof(head) + count * 4 + relocCount * sizeof(relocs[0]);
    r.AllocationCount = BUFFERS;
    if (r.CommandLength > d->ctx.CommandBufferSize || BUFFERS > d->ctx.AllocationListSize)
    {
        printf("FAIL command buffer has only %u bytes\n", d->ctx.CommandBufferSize);
        ExitProcess(1);
    }
    memcpy(out, &head, sizeof(head));
    memcpy(out + sizeof(head), words, count * 4);
    memcpy(out + sizeof(head) + count * 4, relocs, relocCount * sizeof(relocs[0]));
    memset(d->ctx.pAllocationList, 0, BUFFERS * sizeof(*d->ctx.pAllocationList));
    for (i = 1; i < BUFFERS; ++i)
    {
        d->ctx.pAllocationList[i].hAllocation = d->bo[i];
        d->ctx.pAllocationList[i].WriteOperation = i == COLOR;
    }
    status = D3DKMTRender(&r);
    if (!status)
    {
        d->ctx.pCommandBuffer = r.pNewCommandBuffer;
        d->ctx.CommandBufferSize = r.NewCommandBufferSize;
        d->ctx.pAllocationList = r.pNewAllocationList;
        d->ctx.AllocationListSize = r.NewAllocationListSize;
    }
    return status;
}

// The quad, as often as asked, with a pixel shader of this many instructions
static void build(DEVICE* d, unsigned quads, unsigned instructions, UINT32 color)
{
    const unsigned side = d->side;
    unsigned i;
    count = relocCount = 0;
    EMIT(0x02000001, 0x66014140, 0x7d990000, 0, 0x7d9a0000, 0, 0x7d980000, 0, 0x76fac688, 0x6700a770,
         0x7c880002, 0x7d070000, 0);
    EMIT(0x7d0407f6);
    address(VERTEX, 0);
    // Four words: XYZ and color. No depth.
    EMIT(0x04040000, 0xffffffff, 0, 0x00902440, 0, 0x00000004);
    EMIT(0x6d830000, 0x7d970000, 0, 0x6b800000, 0x7d880000, 0, 0x68000002, 0x7d830000, 0, 0x7c800002);
    EMIT(0x7d8e0001, 0x03000000 | side * 4);
    address(COLOR, IGFX_EXEC_WRITE);
    EMIT(0x7d850000, 0x10880308);
    EMIT(0x7d060004, 1); // One constant, the color
    for (i = 0; i < 4; ++i)
    {
        const float f = (color >> (i == 3 ? 24 : 16 - i * 8) & 255) / 255.0f;
        UINT32 u;
        memcpy(&u, &f, 4);
        EMIT(u);
    }
    EMIT(0x7d050000 | (3 * (instructions + 2) - 1), 0x190a3c00, 0, 0); // DCL T8 (diffuse)
    EMIT(0x02003c00 | 2 << 7, 0x01230000, 0);                           // MOV R0, C0
    for (i = 1; i < instructions; ++i) EMIT(0x03003c00, 0x01232801, 0x23000000); // MUL R0, R0, T8
    EMIT(0x02203c00, 0x01230000, 0);                                    // MOV oC, R0
    EMIT(0x7d800003, 0x40000000, 0, (side - 1) << 16 | (side - 1), 0);
    while (quads)
    {
        const unsigned n = min(quads, 1000);
        EMIT(0x7f820000 | n * 6);
        for (i = 0; i < n; ++i) EMIT(0x00010000, 0x00000002, 0x00030002);
        quads -= n;
    }
}

// Accepted by the kernel, which does not look into shaders and vertex formats
static const char* bad(DEVICE* d, int n)
{
    unsigned i;
    build(d, 1, 1, 0xffffffff);
    for (i = 0; i < count && words[i] >> 16 != 0x7d05; ++i) {}
    switch (n)
    {
    case 0: words[i + 1] = 0x1f000000; return "an unknown shader instruction";
    case 1: words[i + 7] = 0x15000000; words[i + 8] = 0x0f000000; return "a texture read without a texture";
    case 2: words[i + 7] = 0x02003c00; return "a shader without a color";
    case 3: // S1: one word for each vertex, of which the format needs four
        for (i = 0; words[i] != 0x04040000; ++i) {}
        words[i] = 0x01010000;
        return "vertices that are too short";
    case 4:
        for (i = 0; words[i] != 0x00902440; ++i) {}
        words[i] = 0xffffffff;
        return "an impossible vertex format";
    case 5:
        words[count - 4] = 0x7f820001;
        count -= 2;
        return "a triangle list with one vertex";
    }
    return NULL;
}

static int draws(DEVICE* d, UINT32 color)
{
    NTSTATUS status;
    UINT32* p;
    unsigned i, wrong = 0;
    build(d, 2, 1, color);
    status = submit(d);
    if (!status && (p = lock(d, COLOR, &status)) != NULL)
    {
        for (i = 0; i < d->side * d->side; ++i)
            if (p[i] != color && !wrong++) printf("  pixel %u is %08x, not %08x\n", i, p[i], color);
        unlock(d, COLOR);
    }
    if (status) printf("  NTSTATUS %08lx\n", (ULONG)status);
    return !status && !wrong;
}

static D3DKMT_DEVICEEXECUTION_STATE state(DEVICE* d)
{
    D3DKMT_GETDEVICESTATE s = {0};
    s.hDevice = d->handle;
    s.StateType = D3DKMT_DEVICESTATE_EXECUTION;
    return D3DKMTGetDeviceState(&s) ? (D3DKMT_DEVICEEXECUTION_STATE)0 : s.ExecutionState;
}

static const char* const states[] = {"unknown", "active", "reset", "hung", "stopped", "out of memory", "page fault"};

static HWND window(int x)
{
    HWND w = CreateWindowA("STATIC", "hang-check", WS_POPUP | WS_VISIBLE, x, 40, SMALL, SMALL, NULL, NULL, NULL, NULL);
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    return w;
}

static int d3d9Draws(IDirect3DDevice9* dev, D3DCOLOR color)
{
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    D3DLOCKED_RECT r;
    int good = 0;
    HRESULT hr = IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, color, 1, 0);
    if (SUCCEEDED(hr)) hr = IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(hr)) hr = IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SMALL, SMALL, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL);
    if (SUCCEEDED(hr)) hr = IDirect3DDevice9_GetRenderTargetData(dev, back, copy);
    if (SUCCEEDED(hr)) hr = IDirect3DSurface9_LockRect(copy, &r, NULL, D3DLOCK_READONLY);
    if (SUCCEEDED(hr))
    {
        good = ((((UINT32*)r.pBits)[SMALL + 1] ^ color) & 0xffffff) == 0;
        IDirect3DSurface9_UnlockRect(copy);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
    }
    if (copy) IDirect3DSurface9_Release(copy);
    if (back) IDirect3DSurface9_Release(back);
    if (FAILED(hr)) printf("  Direct3D 9: %08lx\n", hr);
    return good && SUCCEEDED(hr);
}

// Blue with some red, and green in the upper half
static int glDraws(HDC dc, float red)
{
    unsigned char p[4] = {0}, q[4] = {0};
    int i, view[4];
    glGetIntegerv(GL_VIEWPORT, view);
    glClearColor(red, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0, 1, 0);
    for (i = 0; i < 8; ++i) glRectf(-1 + i / 4.0f, 0, -0.75f + i / 4.0f, 1);
    glReadPixels(5, 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glReadPixels(view[2] - 9, view[3] - 9, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, q);
    SwapBuffers(dc);
    i = p[0] == (unsigned char)(red * 255 + 0.5f) && !p[1] && p[2] == 255 && !q[0] && q[1] == 255 && !q[2];
    if (!i) printf("  OpenGL: %02x%02x%02x below, %02x%02x%02x above\n", p[0], p[1], p[2], q[0], q[1], q[2]);
    return i;
}

static HGLRC glStart(HDC dc)
{
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    HGLRC gl;
    if (!GetPixelFormat(dc)) SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    gl = wglCreateContext(dc);
    wglMakeCurrent(dc, gl);
    return gl;
}

typedef GLuint (APIENTRY* CREATE)(GLenum);
typedef void (APIENTRY* SOURCE)(GLuint, GLsizei, const char* const*, const GLint*);
typedef void (APIENTRY* OBJECT)(GLuint);
typedef GLuint (APIENTRY* PROGRAM)(void);
typedef void (APIENTRY* ATTACH)(GLuint, GLuint);

// The program itself hangs the GPU. It has to get over that without another hang.
static int glHang(void)
{
    static const char* const text = "void main() { vec4 c = gl_Color; for (int i = 0; i < 28; i++) c = c * c + gl_Color;"
                                    " gl_FragColor = c; }";
    HWND w = CreateWindowA("STATIC", "hang-check", WS_POPUP | WS_VISIBLE, 0, 0, 1280, 720, NULL, NULL, NULL, NULL);
    HDC dc = GetDC(w);
    LARGE_INTEGER f, t0, t1;
    GLuint shader, program;
    int i;
    QueryPerformanceFrequency(&f);
    glStart(dc);
    printf("OpenGL: %s\n", glGetString(GL_RENDERER));
    result(glDraws(dc, 0.2f), "OpenGL draws before the hang");
    shader = ((CREATE)wglGetProcAddress("glCreateShader"))(0x8B30);
    ((SOURCE)wglGetProcAddress("glShaderSource"))(shader, 1, &text, NULL);
    ((OBJECT)wglGetProcAddress("glCompileShader"))(shader);
    program = ((PROGRAM)wglGetProcAddress("glCreateProgram"))();
    ((ATTACH)wglGetProcAddress("glAttachShader"))(program, shader);
    ((OBJECT)wglGetProcAddress("glLinkProgram"))(program);
    ((OBJECT)wglGetProcAddress("glUseProgram"))(program);
    QueryPerformanceCounter(&t0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBegin(GL_QUADS);
    for (i = 0; i < 8000; ++i) { glVertex2i(-1, -1); glVertex2i(1, -1); glVertex2i(1, 1); glVertex2i(-1, 1); }
    glEnd();
    glFinish();
    glDisable(GL_BLEND);
    ((OBJECT)wglGetProcAddress("glUseProgram"))(0);
    printf("glGetError %x\n", glGetError());
    for (i = 0; i < 20; ++i)
    {
        const int good = glDraws(dc, 0.8f);
        QueryPerformanceCounter(&t1);
        if (good) break;
        Sleep(100);
    }
    printf("%.1f s after the start, %d frames lost\n", (double)(t1.QuadPart - t0.QuadPart) / f.QuadPart, i);
    result(i < 3, "it draws again");
    printf("%s hang-check: %u failures\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "";
    const int n = argc > 2 ? atoi(argv[2]) : 0;
    D3DKMT_OPENADAPTERFROMHDC open = {0};
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9* d3d;
    IDirect3DDevice9* dev = NULL;
    DEVICE victim, other, fresh;
    LARGE_INTEGER f, t0, t1;
    HWND w9, wgl;
    HDC dc;
    HGLRC gl;
    HRESULT hr;
    NTSTATUS status;
    const char* what = "work without an end";
    double waited;
    D3DKMT_DEVICEEXECUTION_STATE now;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(mode, "gl")) return glHang();
    if (strcmp(mode, "slow") && strcmp(mode, "stream")) { puts("hang-check slow | stream <n> | gl"); return 2; }

    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    must("OpenAdapter", D3DKMTOpenAdapterFromHdc(&open));
    adapter = open.hAdapter;
    start(&victim, *mode == 's' && mode[1] == 'l' ? LARGE : SMALL);
    start(&other, SMALL);
    result(draws(&victim, 0xff336699) && draws(&other, 0xffcc9966), "both devices draw before the hang");

    w9 = window(40);
    wgl = window(140);
    dc = GetDC(wgl);
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w9, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w9, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    result(SUCCEEDED(hr) && d3d9Draws(dev, 0xff102030), "Direct3D 9 draws before the hang");
    if (!dev) return 1;
    gl = glStart(dc);
    printf("OpenGL: %s\n", glGetString(GL_RENDERER));
    result(glDraws(dc, 0.2f), "OpenGL draws before the hang");

    if (victim.side == LARGE) build(&victim, 2500, 60, 0xff336699);
    else if (!(what = bad(&victim, n))) { puts("no such stream"); return 2; }
    printf("%s, %u words\n", what, count);
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    status = submit(&victim);
    if (status) { printf("refused by the kernel: %08lx\n", (ULONG)status); return 3; }
    do
    {
        Sleep(10);
        now = state(&victim);
        QueryPerformanceCounter(&t1);
        waited = (double)(t1.QuadPart - t0.QuadPart) / f.QuadPart;
    } while (now == D3DKMT_DEVICEEXECUTION_ACTIVE && waited < (victim.side == LARGE ? 20 : 6));
    printf("after %.1f s: this device is %s\n", waited, states[now < 7 ? now : 0]);
    if (now == D3DKMT_DEVICEEXECUTION_ACTIVE && draws(&victim, 0xff336699))
    {
        puts("The GPU did not stop");
        return failures != 0;
    }
    result(now != D3DKMT_DEVICEEXECUTION_ACTIVE, "Windows noticed");
    // Windows 10 says so before the reset, and that takes a new device away as well.
    QueryPerformanceCounter(&t0);
    do
    {
        now = state(&other);
        QueryPerformanceCounter(&t1);
        waited = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    } while (now == D3DKMT_DEVICEEXECUTION_ACTIVE && waited < 2000);
    printf("%.0f ms later the other device is %s\n", waited, states[now < 7 ? now : 0]);

    QueryPerformanceCounter(&t0);
    start(&fresh, SMALL);
    result(draws(&fresh, 0xff884422), "a new device draws");
    QueryPerformanceCounter(&t1);
    printf("  %.0f ms\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
    result(draws(&fresh, 0xff224488), "and again");
    stop(&fresh);
    stop(&victim);
    stop(&other);

    hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
    printf("Direct3D 9 after the hang: Present %08lx, TestCooperativeLevel %08lx\n", hr, IDirect3DDevice9_TestCooperativeLevel(dev));
    if (d3d9Draws(dev, 0xff405060)) puts("ok   Direct3D 9 goes on without a reset");
    else
    {
        int i;
        for (i = 0; i < 100 && FAILED(hr = IDirect3DDevice9_Reset(dev, &pp)); ++i) Sleep(20);
        printf("  Reset %08lx after %d ms\n", hr, i * 20);
        result(SUCCEEDED(hr) && d3d9Draws(dev, 0xff405060), "Direct3D 9 draws after Reset");
    }
    IDirect3DDevice9_Release(dev);
    dev = NULL;
    hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w9, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    result(SUCCEEDED(hr) && d3d9Draws(dev, 0xff708090), "a new Direct3D 9 device draws");
    if (dev) IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);

    puts("the old OpenGL context, which may lose the first frame:");
    glDraws(dc, 0.4f);
    result(glDraws(dc, 0.8f), "it draws the next one");
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(gl);
    gl = glStart(dc);
    result(gl && glDraws(dc, 0.6f), "a new OpenGL context draws");
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(gl);
    printf("%s hang-check: %u failures\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
