/* MS-PL. Does the driver bring a GPU back that has stopped?
 *
 *   hang-check slow          work that takes minutes. Windows gives up after two seconds.
 *   hang-check gl            an OpenGL frame that takes minutes, and the frames after it
 *   hang-check probe [n] [m] vertices of every kind, right and wrong ones. The kernel has to refuse the wrong
 *                            ones, and the GPU has to draw after each of the others.
 *   hang-check bits [seed]   changes every bit of a good stream, then several words at random, for a minute.
 *                            What the kernel accepts must not stop the GPU. Pixels may be wrong.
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

// Vertices of a triangle or line in every format that matters here. S1 is the size of a vertex, S2 has the
// texture coordinates and S4 the rest. A list without the element bit holds the vertices themselves.
typedef struct { const char* what; int good; UINT32 s1, s2, s4, head, data[12], words; } PROBE;
#define FMT 0xffffffff, 0x00902440
#define SIZE4 0x04040000, FMT
#define ABC {0x00010000, 0x00030002}, 2
static const PROBE probes[] = {
    {"triangle list, 3 vertices", 1, SIZE4, 0x7f820003, ABC},
    {"triangle list, 1", 0, SIZE4, 0x7f820001, ABC - 1},
    {"triangle list, 2", 0, SIZE4, 0x7f820002, ABC - 1},
    {"triangle list, 4", 0, SIZE4, 0x7f820004, ABC},
    {"triangle list in sequence, 3", 1, SIZE4, 0x7f800003, {0}, 1},
    {"triangle list in sequence, 2", 0, SIZE4, 0x7f800002, {0}, 1},
    {"triangle strip, 3", 1, SIZE4, 0x7f860003, ABC},
    {"triangle strip, 2", 0, SIZE4, 0x7f860002, ABC - 1},
    {"reversed triangle strip, 3", 1, SIZE4, 0x7f8a0003, ABC},
    {"reversed triangle strip, 1", 0, SIZE4, 0x7f8a0001, ABC - 1},
    {"triangle fan, 3", 1, SIZE4, 0x7f8e0003, ABC},
    {"triangle fan, 2", 0, SIZE4, 0x7f8e0002, ABC - 1},
    {"polygon, 3", 1, SIZE4, 0x7f920003, ABC},
    {"polygon, 2", 0, SIZE4, 0x7f920002, ABC - 1},
    {"line list, 2", 1, SIZE4, 0x7f960002, ABC - 1},
    {"line list, 1", 0, SIZE4, 0x7f960001, ABC - 1},
    {"line list, 3", 0, SIZE4, 0x7f960003, ABC},
    {"line strip, 2", 1, SIZE4, 0x7f9a0002, ABC - 1},
    {"line strip, 1", 0, SIZE4, 0x7f9a0001, ABC - 1},
    {"rectangle list, 3", 1, SIZE4, 0x7f9e0003, ABC},
    {"rectangle list, 2", 0, SIZE4, 0x7f9e0002, ABC - 1},
    {"point list, 1", 1, SIZE4, 0x7fa20001, ABC - 1},
    {"inline triangle", 1, SIZE4, 0x7f00000b, {0}, 12},
    {"inline triangle, one word short", 0, SIZE4, 0x7f00000a, {0}, 11},
    {"inline triangle, one vertex", 0, SIZE4, 0x7f000003, {0}, 4},
    {"vertices one word short", 0, 0x03040000, FMT, 0x7f820003, ABC},
    {"vertices three words short", 0, 0x01010000, FMT, 0x7f820003, ABC},
    {"vertices one word long", 0, 0x05050000, FMT, 0x7f820003, ABC},
    {"a coordinate that is not in the vertex", 0, 0x04040000, 0xfffffff0, 0x00902440, 0x7f820003, ABC},
    {"a coordinate that is", 1, 0x06060000, 0xfffffff0, 0x00902440, 0x7f820003, ABC},
    {"all kinds of coordinates", 1, 0x0f0f0000, 0xff543210, 0x009020c0, 0x7f820003, ABC},
    {"an unknown kind of coordinate", 0, 0x06060000, 0xfffffff6, 0x00902440, 0x7f820003, ABC},
    {"position, width, colors, offset and fog", 1, 0x09090000, 0xffffffff, 0x00903e84, 0x7f820003, ABC},
    {"position without depth", 1, 0x03030000, 0xffffffff, 0x00902100, 0x7f820003, ABC},
    {"no position", 0, 0x01010000, 0xffffffff, 0x00902400, 0x7f820003, ABC},
    {"an unknown kind of position", 0, 0x04040000, 0xffffffff, 0x00902540, 0x7f820003, ABC},
    {"an impossible vertex format", 0, 0x04040000, 0xffffffff, 0xffffffff, 0x7f820003, ABC},
};

static unsigned find(UINT32 word)
{
    unsigned i;
    for (i = 0; words[i] != word; ++i) {}
    return i;
}

static void change(DEVICE* d, const PROBE* p)
{
    unsigned s;
    build(d, 1, 1, 0xffffffff);
    s = find(0x04040000);
    words[s] = p->s1;
    words[s + 1] = p->s2;
    words[s + 3] = p->s4;
    count -= 4; // The two triangles
    EMIT(p->head);
    emit(p->words, p->data);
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

// Did the GPU get over this stream? If not, a new device and time, as six hangs within a minute stop Windows.
static int survives(DEVICE* d, int quiet)
{
    static unsigned n;
    const UINT32 color = 0xff000000 | ++n * 0x010305;
    if (draws(d, color) || (quiet && state(d) == D3DKMT_DEVICEEXECUTION_ACTIVE && draws(d, color))) return 1;
    printf("  this device is %s\n", states[state(d) & 7]);
    Sleep(12000);
    stop(d);
    start(d, SMALL);
    return 0;
}

#define TEXLD 0x15000000, 0x01100000, 0          // R0 from S0 at T8
#define MUL 0x03003c00, 0x01232801, 0x23000000   // R0 *= T8

// A clear, then a quad with a texture. The body of the shader ends up in R0.
static void rich(DEVICE* d, const UINT32* body, unsigned times)
{
    build(d, 1, 1, 0xffffffff);
    count -= 4;
    EMIT(0x7d000003, 1);
    address(VERTEX, 0); // Its contents do not matter
    EMIT(31 << 21 | 31 << 10 | 3 << 7, 31 << 21);
    EMIT(0x7d010003, 1, 0, 1 << 5, 0);
    EMIT(0x7d050000 | (3 * (4 + times) - 1), 0x190a3c00, 0, 0, 0x19180000, 0, 0, TEXLD); // DCL T8 (diffuse), DCL S0
    while (times--) emit(3, body);
    EMIT(0x02203c00, 0x01230000, 0); // MOV oC, R0
    EMIT(0x7d9c0005, 0x00010004, 0, 0, 0xff102030, 0, 0);
    EMIT(0x7f280005, 0x42800000, 0x42800000, 0, 0x42800000, 0, 0); // 64 by 64
    EMIT(0x7f820006, 0x00010000, 0x00000002, 0x00030002);
}

// One instruction, as often as given
typedef struct { const char* what; int good; UINT32 body[3]; unsigned times; } SHADER;
static const SHADER shaders[] = {
    {"a good shader", 1, {MUL}, 1},
    {"no channels to write", 1, {0x03000000, 0x01232801, 0x23000000}, 1},
    {"no channels to write, DP3", 1, {0x06000000, 0x01232801, 0x23000000}, 1},
    {"no operation", 1, {0, 0, 0}, 1},
    {"reserved bits", 0, {0x63003c00, 0x01232801, 0x23000000}, 1},
    {"instruction 1a", 0, {0x1a003c00, 0x01232801, 0x23000000}, 1},
    {"instruction 1f", 0, {0x1f003c00, 0x01232801, 0x23000000}, 1},
    {"into a coordinate", 0, {0x03083c00, 0x01232801, 0x23000000}, 1},
    {"into a constant", 0, {0x03103c00, 0x01232801, 0x23000000}, 1},
    {"into a sampler", 0, {0x03183c00, 0x01232801, 0x23000000}, 1},
    {"into color 1", 0, {0x03207c00, 0x01232801, 0x23000000}, 1},
    {"into depth", 1, {0x03283c00, 0x01232801, 0x23000000}, 1},
    {"into U0", 1, {0x03303c00, 0x01232801, 0x23000000}, 1},
    {"into U3", 0, {0x0330fc00, 0x01232801, 0x23000000}, 1},
    {"into U12", 0, {0x03333c00, 0x01232801, 0x23000000}, 1},
    {"into register type 7", 0, {0x03383c00, 0x01232801, 0x23000000}, 1},
    {"from a sampler", 1, {0x03003d80, 0x01232801, 0x23000000}, 1},
    {"from register type 7", 1, {0x03003f80, 0x01232801, 0x23000000}, 1},
    {"from R31", 1, {0x03003c7c, 0x01232801, 0x23000000}, 1},
    {"from T0, not declared", 1, {0x03003c80, 0x01232801, 0x23000000}, 1},
    {"from T15", 1, {0x03003cbc, 0x01232801, 0x23000000}, 1},
    {"a coordinate declared twice", 1, {0x190a3c00, 0, 0}, 1},
    {"a declaration without channels", 1, {0x19080000, 0, 0}, 1},
    {"a temporary declared", 0, {0x19003c00, 0, 0}, 1},
    {"a texture read into nothing", 0, {0x15080000, 0x01100000, 0}, 1},
    {"a texture read at a sampler", 1, {0x15000000, 0x03000000, 0}, 1},
    {"64 calculations", 1, {MUL}, 63},
    {"65 calculations", 0, {MUL}, 64},
    {"100 calculations", 0, {MUL}, 99},
    {"27 declarations", 1, {0x190a3c00, 0, 0}, 25},
    {"28 declarations", 0, {0x190a3c00, 0, 0}, 26},
    {"reserved bits, DP3 into R5", 0, {0x66014140, 0x01232801, 0x23000000}, 1},
    {"32 texture reads", 1, {TEXLD}, 31},
    {"33 texture reads", 0, {TEXLD}, 32},
    {"4 dependent texture reads", 1, {0x15000000, 0, 0}, 3},
    {"5 dependent texture reads", 1, {0x15000000, 0, 0}, 4},
    {"12 dependent texture reads", 1, {0x15000000, 0, 0}, 11},
};

static int probe(int from, int to)
{
    DEVICE d;
    int i;
    start(&d, SMALL);
    result(draws(&d, 0xff336699), "draws before");
    for (i = from; i < to && i < ARRAYSIZE(probes) + ARRAYSIZE(shaders); ++i)
    {
        NTSTATUS status;
        int alive;
        char text[160];
        const SHADER* s = i < ARRAYSIZE(probes) ? NULL : &shaders[i - ARRAYSIZE(probes)];
        if (s) rich(&d, s->body, s->times);
        else change(&d, &probes[i]);
        status = submit(&d);
        alive = survives(&d, 0);
        sprintf(text, "%2d %s: %s%s", i, s ? s->what : probes[i].what, status ? "refused" : "accepted", alive ? "" : ", HANG");
        result(alive && !status == (s ? s->good : probes[i].good), text);
    }
    stop(&d);
    printf("%s hang-check: %u failures\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}

static UINT32 next(UINT32* seed)
{
    *seed = *seed * 1664525 + 1013904223;
    return *seed >> 8;
}

static int bits(UINT32 seed)
{
    static const UINT32 mul[] = {MUL};
    DEVICE d;
    const DWORD t0 = GetTickCount();
    unsigned sent = 0, refused = 0, hangs = 0, total;
    start(&d, SMALL);
    result(draws(&d, 0xff336699), "draws before");
    rich(&d, mul, 1);
    total = count * 32;
    result(!submit(&d) && survives(&d, 0), "the unchanged stream");
    // Every single bit, then up to three changed words: other bits, words from elsewhere or anything
    for (; hangs < 4 && GetTickCount() - t0 < 55000; ++sent)
    {
        unsigned at[3], n = sent < total ? 1 : 1 + next(&seed) % 3, i;
        UINT32 good[3], bad[3];
        rich(&d, mul, 1);
        for (i = 0; i < n; ++i)
        {
            const UINT32 kind = next(&seed) % 3, r = next(&seed);
            at[i] = sent < total ? sent / 32 : next(&seed) % count;
            good[i] = words[at[i]];
            if (sent < total) words[at[i]] ^= 1u << sent % 32;
            else words[at[i]] = !kind ? good[i] ^ 1u << r % 32 : kind == 1 ? words[r % count] : r << 16 ^ next(&seed);
            bad[i] = words[at[i]];
        }
        if (submit(&d)) { ++refused; continue; }
        if (survives(&d, 1)) continue;
        ++hangs;
        printf("HANG stream %u:", sent);
        rich(&d, mul, 1); // Shows what the words belong to
        for (i = 0; i < n; ++i) printf(" word %u %08x instead of %08x after %08x", at[i], bad[i], good[i], at[i] ? words[at[i] - 1] : 0);
        puts("");
    }
    printf("%u streams, all %u bits: %s, %u refused, %u hangs\n", sent, total, sent < total ? "no" : "yes", refused, hangs);
    result(!hangs && sent >= total, "no hang");
    stop(&d);
    printf("%s hang-check: %u failures\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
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
    double waited;
    D3DKMT_DEVICEEXECUTION_STATE now;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(mode, "gl")) return glHang();
    if (strcmp(mode, "slow") && strcmp(mode, "probe") && strcmp(mode, "bits"))
    {
        puts("hang-check slow | gl | probe [from] [to] | bits [seed]");
        return 2;
    }

    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    must("OpenAdapter", D3DKMTOpenAdapterFromHdc(&open));
    adapter = open.hAdapter;
    if (*mode == 'p') return probe(n, argc > 3 ? atoi(argv[3]) : 1000);
    if (*mode == 'b') return bits(n);
    start(&victim, LARGE);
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

    build(&victim, 2500, 60, 0xff336699);
    printf("work without an end, %u words\n", count);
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
    } while (now == D3DKMT_DEVICEEXECUTION_ACTIVE && waited < 20);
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
