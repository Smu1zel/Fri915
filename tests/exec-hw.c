// MS-PL. Hardware check of the general command stream path (IGFX_EXEC_COMMAND).
// Draws two overlapping textured quads with a depth buffer and compares every
// pixel. Also confirms that the kernel refuses unsafe streams.
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/igfx_shared.h"

enum { SIDE = 128, PITCH = SIDE * 4, TEX = 64 };
enum { COLOR = 1, DEPTH, VERTEX, TEXTURE, BUFFERS }; // Allocation list slots
static UINT32 background = 0xff102030u;

static D3DKMT_HANDLE device;
static D3DKMT_CREATECONTEXT ctx;
static D3DKMT_HANDLE bo[BUFFERS];
static UINT32 words[1024];
static IGFX_EXEC_RELOC relocs[32];
static unsigned count, relocCount;

static void check(const char* step, NTSTATUS status)
{
    if (!status) return;
    printf("FAIL %s: NTSTATUS %08lx\n", step, (ULONG)status);
    ExitProcess(1);
}

static D3DKMT_HANDLE create(unsigned bytes, unsigned stride)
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
    ca.hDevice = device;
    ca.NumAllocations = 1;
    ca.pAllocationInfo = &info;
    check("CreateAllocation", D3DKMTCreateAllocation(&ca));
    return info.hAllocation;
}

static void* lock(D3DKMT_HANDLE h, int readOnly)
{
    D3DKMT_LOCK l = {0};
    l.hDevice = device;
    l.hAllocation = h;
    l.Flags.LockEntire = 1;
    l.Flags.ReadOnly = readOnly;
    check("Lock", D3DKMTLock(&l)); // Waits for the GPU to finish with the allocation
    return l.pData;
}

static void unlock(D3DKMT_HANDLE h)
{
    D3DKMT_UNLOCK u = {0};
    u.hDevice = device;
    u.NumAllocations = 1;
    u.phAllocations = &h;
    check("Unlock", D3DKMTUnlock(&u));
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

static NTSTATUS submit(void)
{
    IGFX_EXEC_COMMAND head = {IGFX_RENDER_MAGIC, IGFX_EXEC_VERSION, count, relocCount};
    D3DKMT_RENDER r = {0};
    BYTE* out = ctx.pCommandBuffer;
    NTSTATUS status;
    unsigned i;
    r.hContext = ctx.hContext;
    r.CommandLength = sizeof(head) + count * 4 + relocCount * sizeof(relocs[0]);
    r.AllocationCount = BUFFERS;
    if (r.CommandLength > ctx.CommandBufferSize || BUFFERS > ctx.AllocationListSize)
    {
        printf("FAIL command buffer %u bytes, %u allocations\n", ctx.CommandBufferSize, ctx.AllocationListSize);
        ExitProcess(1);
    }
    memcpy(out, &head, sizeof(head));
    memcpy(out + sizeof(head), words, count * 4);
    memcpy(out + sizeof(head) + count * 4, relocs, relocCount * sizeof(relocs[0]));
    memset(ctx.pAllocationList, 0, BUFFERS * sizeof(*ctx.pAllocationList));
    for (i = 1; i < BUFFERS; ++i)
    {
        ctx.pAllocationList[i].hAllocation = bo[i];
        ctx.pAllocationList[i].WriteOperation = i == COLOR || i == DEPTH;
    }
    status = D3DKMTRender(&r);
    if (!status)
    {
        ctx.pCommandBuffer = r.pNewCommandBuffer;
        ctx.CommandBufferSize = r.NewCommandBufferSize;
        ctx.pAllocationList = r.pNewAllocationList;
        ctx.AllocationListSize = r.NewAllocationListSize;
    }
    return status;
}

static UINT32 bits(float f) { UINT32 u; memcpy(&u, &f, 4); return u; }

static UINT32 texel(int x, int y)
{
    return 0xff000000u | (x * 4) << 16 | (y * 4) << 8 | ((x ^ y) & 8 ? 255 : 0);
}

static void build(void)
{
    count = relocCount = 0;
    EMIT(0x02000001, 0x66014140, 0x7d990000, 0, 0x7d9a0000, 0, 0x7d980000, 0, 0x76fac688, 0x6700a770,
         0x7c880002, 0x7d070000, 0);
    EMIT(0x7d0407f6);
    address(VERTEX, 0);
    // Six words: XYZ, color, one 2D coordinate. Depth test LESS and depth writes.
    EMIT(0x06060000, 0xfffffff0, 0, 0x00902440, 0, 0x000a000e);
    EMIT(0x6d830000, 0x7d970000, 0, 0x6b800000, 0x7d880000, 0, 0x68000002, 0x7d830000, 0, 0x7c800002);
    EMIT(0x7d8e0001, 0x03000000 | PITCH);
    address(COLOR, IGFX_EXEC_WRITE);
    EMIT(0x7d8e0001, 0x07000000 | PITCH);
    address(DEPTH, IGFX_EXEC_WRITE);
    EMIT(0x7d850000, 0x10880308); // ARGB8888 color, Z24 depth, half-pixel bias
    EMIT(0x7d000003, 1);
    address(TEXTURE, 0);
    EMIT((TEX - 1) << 21 | (TEX - 1) << 10 | 3 << 7, (TEX - 1) << 21);
    EMIT(0x7d010003, 1, 0, 1 << 5, 0); // Nearest, normalised coordinates, wrap
    EMIT(0x7d05000e,
         0x19080c00, 0, 0,                    // DCL T0.xy
         0x190a3c00, 0, 0,                    // DCL T8 (diffuse)
         0x19180000, 0, 0,                    // DCL S0
         0x15000000, 0x01000000, 0,           // TEXLD R0, S0, T0
         0x03203c00, 0x01232801, 0x23000000); // MUL oC, R0, T8
    EMIT(0x7d800003, 0x40000000, 0, (SIDE - 1) << 16 | (SIDE - 1), 0);
    // Clear color and depth with one rectangle.
    EMIT(0x7d9c0005, 0x00010007, background, 0xffffff, background, bits(1.0f), 0);
    EMIT(0x7f280005, bits(SIDE), bits(SIDE), 0, bits(SIDE), 0, 0);
    // Near quad first, then the far one, as one indexed list.
    EMIT(0x7f82000c, 0x00010000, 0x00000002, 0x00030002, 0x00050004, 0x00040006, 0x00070006);
}

static UINT32 farMask = 0xff00ff00; // Colour of the far quad

static int compare(const UINT32* p)
{
    int x, y, bad = 0;
    for (y = 0; y < SIDE; ++y)
        for (x = 0; x < SIDE; ++x)
        {
            const int nx = x - 16, ny = y - 16, fx = x - 48, fy = y - 48;
            UINT32 want = background, got = p[y * SIDE + x];
            if (nx >= 0 && nx < TEX && ny >= 0 && ny < TEX) want = texel(nx, ny);
            else if (fx >= 0 && fx < TEX && fy >= 0 && fy < TEX) want = texel(fx, fy) & farMask;
            if (got != want && bad++ < 5) printf("  pixel %d,%d got %08x want %08x\n", x, y, got, want);
        }
    return bad;
}

static void refuse(const char* what)
{
    const NTSTATUS status = submit();
    // Anything else means the device was lost instead.
    if ((ULONG)status != 0xc000000d)
    {
        printf("FAIL kernel returned %08lx for %s\n", (ULONG)status, what);
        ExitProcess(1);
    }
    printf("refused %s (%08lx)\n", what, (ULONG)status);
}

// Present by a GPU copy, as the OpenGL driver does, and read the screen back.
static int window(void)
{
    BOOL composed = FALSE;
    HRESULT (WINAPI *enabled)(BOOL*);
    D3DKMT_PRESENT p = {0};
    RECT r = {0, 0, SIDE, SIDE};
    POINT at = {0, 0};
    HDC screen;
    int x, y, bad = 0;
    HWND w;
    // Under Aero only the compositor may present like this. Off until this program ends.
    HRESULT (WINAPI *composition)(UINT) = (HRESULT (WINAPI*)(UINT))GetProcAddress(LoadLibraryA("dwmapi.dll"), "DwmEnableComposition");
    if (composition) composition(0);
    enabled = (HRESULT (WINAPI*)(BOOL*))GetProcAddress(LoadLibraryA("dwmapi.dll"), "DwmIsCompositionEnabled");
    if (enabled && SUCCEEDED(enabled(&composed)) && composed)
    {
        puts("The compositor stays on since Windows 8, window not tested");
        return 0;
    }
    w = CreateWindowExA(WS_EX_TOPMOST, "STATIC", "", WS_POPUP | WS_VISIBLE, 200, 150, SIDE, SIDE,
                             NULL, NULL, NULL, NULL);
    if (!w) { puts("FAIL window"); return 1; }
    // The desktop repaints after the switch. Let it finish.
    for (x = 0; x < 100; ++x)
    {
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        Sleep(10);
    }
    UpdateWindow(w);
    p.hContext = ctx.hContext;
    p.hWindow = w;
    p.hSource = bo[COLOR];
    p.SrcRect = p.DstRect = r; // Both relative to the window
    p.SubRectCnt = 1; // Zero is refused
    p.pSrcSubRects = &r;
    p.Flags.Blt = p.Flags.SrcRectValid = p.Flags.DstRectValid = 1;
    check("Present", D3DKMTPresent(&p));
    {
        D3DKMT_WAITFORIDLE idle = {0};
        idle.hDevice = device;
        check("WaitForIdle", D3DKMTWaitForIdle(&idle));
    }
    ClientToScreen(w, &at);
    screen = GetDC(NULL);
    for (y = 4; y < SIDE; y += 8)
        for (x = 4; x < SIDE; x += 8)
        {
            const int nx = x - 16, ny = y - 16, fx = x - 48, fy = y - 48;
            const COLORREF got = GetPixel(screen, at.x + x, at.y + y);
            UINT32 want = background;
            if (nx >= 0 && nx < TEX && ny >= 0 && ny < TEX) want = texel(nx, ny);
            else if (fx >= 0 && fx < TEX && fy >= 0 && fy < TEX) want = texel(fx, fy) & farMask;
            if (got != RGB(want >> 16 & 255, want >> 8 & 255, want & 255) && bad++ < 5)
                printf("  screen %d,%d got %06lx want %08x\n", x, y, got, want);
        }
    ReleaseDC(NULL, screen);
    DestroyWindow(w);
    printf("%s window at %ld,%ld, %d of 256 samples differ\n", bad ? "FAIL" : "PASS", at.x, at.y, bad);
    return bad;
}

int main(int argc, char** argv)
{
    const int frames = argc > 1 ? atoi(argv[1]) : 200;
    D3DKMT_OPENADAPTERFROMHDC open = {0};
    D3DKMT_CREATEDEVICE cd = {0};
    float* v;
    UINT32* p;
    LARGE_INTEGER f, t0, t1;
    int i, x, y, bad;
    setvbuf(stdout, NULL, _IONBF, 0);
    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    check("OpenAdapter", D3DKMTOpenAdapterFromHdc(&open));
    cd.hAdapter = open.hAdapter;
    check("CreateDevice", D3DKMTCreateDevice(&cd));
    device = ctx.hDevice = cd.hDevice;
    ctx.EngineAffinity = 1;
    check("CreateContext", D3DKMTCreateContext(&ctx));
    printf("command buffer %u bytes, %u allocations, %u patches\n", ctx.CommandBufferSize,
           ctx.AllocationListSize, ctx.PatchLocationListSize);
    bo[COLOR] = create(PITCH * SIDE, PITCH);
    bo[DEPTH] = create(PITCH * SIDE, PITCH);
    bo[VERTEX] = create(4096, 4096);
    bo[TEXTURE] = create(TEX * TEX * 4, TEX * 4);

    p = lock(bo[TEXTURE], 0);
    for (y = 0; y < TEX; ++y) for (x = 0; x < TEX; ++x) p[y * TEX + x] = texel(x, y);
    unlock(bo[TEXTURE]);
    v = lock(bo[VERTEX], 0);
    for (i = 0; i < 8; ++i, v += 6)
    {
        const int right = (i & 3) == 1 || (i & 3) == 2, low = (i & 3) >= 2, far_ = i >= 4;
        const UINT32 diffuse = far_ ? 0xff00ff00 : 0xffffffff;
        v[0] = (far_ ? 48.0f : 16.0f) + right * TEX;
        v[1] = (far_ ? 48.0f : 16.0f) + low * TEX;
        v[2] = far_ ? 0.75f : 0.25f;
        memcpy(&v[3], &diffuse, 4);
        v[4] = (float)right;
        v[5] = (float)low;
    }
    unlock(bo[VERTEX]);

    build();
    check("Render", submit());
    p = lock(bo[COLOR], 1);
    bad = compare(p);
    unlock(bo[COLOR]);
    printf("%s first frame, %d of %d pixels differ\n", bad ? "FAIL" : "PASS", bad, SIDE * SIDE);
    if (bad) return 1;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (i = bad = 0; i < frames && !bad; ++i)
    {
        // A different background each frame shows that this one really ran.
        background = 0xff000000u | (i + 1) * 0x010305u;
        build();
        check("Render", submit());
        if (i % 50 != 49 && i != frames - 1) continue;
        p = lock(bo[COLOR], 1);
        bad = compare(p);
        unlock(bo[COLOR]);
    }
    QueryPerformanceCounter(&t1);
    printf("%s %d frames in %.1f ms, %d pixels differ\n", bad ? "FAIL" : "PASS", frames,
           (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, bad);
    if (bad) return 1;

    build(); words[relocs[1].Word] = 0x00800000; refuse("a raw GPU address");
    build(); relocs[1].Buffer = TEXTURE; refuse("drawing into a read-only buffer");
    build(); EMIT(0x18800080, 0); refuse("a chained batch");
    build(); EMIT(0x11000001, 0x2030, 0); refuse("a register write");
    build(); EMIT(0x7f800003, 200); refuse("vertices past the buffer");
    build();
    check("Render after refusals", submit());
    p = lock(bo[COLOR], 1);
    bad = compare(p);
    unlock(bo[COLOR]);
    if (bad) { puts("FAIL frame after refusals"); return 1; }
    // Mesa streams vertices into a buffer that stays mapped while the GPU reads it.
    v = lock(bo[VERTEX], 0);
    if (lock(bo[VERTEX], 1) != (void*)v) { puts("FAIL nested lock moved the buffer"); return 1; }
    unlock(bo[VERTEX]);
    for (i = bad = 0; i < 100 && !bad; ++i)
    {
        background = 0xff000000u | (i + 1) * 0x050103u;
        // New vertex data without unlocking. The GPU is idle after the last compare.
        farMask = i & 1 ? 0xffff0000 : 0xff0000ff;
        for (x = 4; x < 8; ++x) memcpy(&v[x * 6 + 3], &farMask, 4);
        build();
        check("Render with a mapped vertex buffer", submit());
        p = lock(bo[COLOR], 1);
        bad = compare(p);
        unlock(bo[COLOR]);
    }
    unlock(bo[VERTEX]);
    printf("%s mapped vertex buffer, %d pixels differ\n", bad ? "FAIL" : "PASS", bad);
    if (bad) return 1;
    if (window()) return 1;
    puts("PASS all");
    return 0;
}
