// MS-PL. Hardware check of the motion compensation streams (IGFX_EXEC_VIDEO), without Direct3D.
// Random macroblocks of every kind, compared with the CPU sample by sample.
//   mpeg-hw.exe [frames for the speed test]
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include "../common/igfx_shared.h"
#include "mpeg2-random.h"

enum { PAST = 1, FUTURE, TARGET, RESIDUAL, BUFFERS }; // Allocation list slots
enum { MAX_WORDS = 8192 };

static D3DKMT_HANDLE device;
static D3DKMT_CREATECONTEXT ctx;
static D3DKMT_HANDLE bo[BUFFERS];
static UINT32 words[MAX_WORDS + 8];
static int width, height, pitch;
static struct frame cpu[BUFFERS];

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
    check("Lock", D3DKMTLock(&l));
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

static void submit(const IGFX_EXEC_VIDEO* v, unsigned count)
{
    IGFX_EXEC_COMMAND head = {IGFX_RENDER_MAGIC, IGFX_EXEC_VIDEO_VERSION, count, 0};
    D3DKMT_RENDER r = {0};
    BYTE* out = ctx.pCommandBuffer;
    unsigned i;
    r.hContext = ctx.hContext;
    r.CommandLength = sizeof(head) + count * 4 + sizeof(*v);
    r.AllocationCount = BUFFERS;
    memcpy(out, &head, sizeof(head));
    memcpy(out + sizeof(head), words, count * 4);
    memcpy(out + sizeof(head) + count * 4, v, sizeof(*v));
    memset(ctx.pAllocationList, 0, BUFFERS * sizeof(*ctx.pAllocationList));
    for (i = 1; i < BUFFERS; ++i)
    {
        ctx.pAllocationList[i].hAllocation = bo[i];
        ctx.pAllocationList[i].WriteOperation = i == TARGET;
    }
    check("Render", D3DKMTRender(&r));
    ctx.pCommandBuffer = r.pNewCommandBuffer;
    ctx.CommandBufferSize = r.NewCommandBufferSize;
    ctx.pAllocationList = r.pNewAllocationList;
    ctx.AllocationListSize = r.NewAllocationListSize;
}

static IGFX_EXEC_PLANES planes(unsigned buffer)
{
    IGFX_EXEC_PLANES p = {buffer, {0, pitch * (height + height / 2), pitch * height}};
    return p;
}

static void upload(unsigned slot)
{
    BYTE* p = lock(bo[slot], 0);
    const IGFX_EXEC_PLANES at = planes(slot);
    int i, y;
    for (i = 0; i < 3; ++i)
        for (y = 0; y < height >> !!i; ++y)
            memcpy(p + at.Offset[i] + y * pitch, cpu[slot].plane[i] + y * cpu[slot].pitch, width >> !!i);
    unlock(bo[slot]);
}

// Smooth ramps with noise on top, so that a wrong position or rounding shows
static void fill(unsigned slot)
{
    int i, x, y;
    for (i = 0; i < 3; ++i)
        for (y = 0; y < height >> !!i; ++y)
            for (x = 0; x < width >> !!i; ++x)
                cpu[slot].plane[i][y * cpu[slot].pitch + x] = (BYTE)(x * 3 + y * 5 + slot * 40 + rnd(64));
}

static int compare(const char* name)
{
    const BYTE* p = lock(bo[TARGET], 1);
    const IGFX_EXEC_PLANES at = planes(TARGET);
    int i, x, y, bad = 0, off = 0;
    for (i = 0; i < 3; ++i)
        for (y = 0; y < height >> !!i; ++y)
            for (x = 0; x < width >> !!i; ++x)
            {
                const int got = p[at.Offset[i] + y * pitch + x], want = cpu[TARGET].plane[i][y * cpu[TARGET].pitch + x];
                if (got == want) continue;
                if (abs(got - want) > off) off = abs(got - want);
                if (bad++ < 4) printf("  %c %d,%d got %d want %d\n", "YUV"[i], x, y, got, want);
            }
    unlock(bo[TARGET]);
    printf("%s %s %dx%d", bad ? "FAIL" : "PASS", name, width, height);
    if (bad) printf(", %d samples differ, by up to %d", bad, off);
    puts("");
    return bad != 0;
}

static unsigned encode(const struct kind* k, const struct macroblock* m, UINT32* w)
{
    const int split = k->structure == FRAME ? m->motion != MOTION_FRAME : m->motion == MOTION_16X8;
    int i, n = 2;
    if (m->type & MB_INTRA)
    {
        w[0] = GEN3_MPEG_INTRA | (m->fieldDct ? GEN3_MPEG_FIELD_DCT : 0);
        return 1;
    }
    w[0] = GEN3_MPEG_MACROBLOCK | (split ? 4 : 2);
    w[1] = m->type | m->fieldDct << 5 | m->motion << 8 | m->select[0][0] << 12 | m->select[0][1] << 13 |
           m->select[1][0] << 14 | m->select[1][1] << 15 | m->pattern << 16;
    for (i = 0; i < 2 + 2 * split; ++i)
        w[n++] = (m->mv[i / 2][i & 1][0] & 0xffff) | (UINT32)m->mv[i / 2][i & 1][1] << 16;
    return n;
}

// Decodes one picture on both sides.
static void decode(const struct kind* k, int queue)
{
    static struct macroblock m;
    const int field = k->structure != FRAME, rows = field ? height / 32 : height / 16;
    const int intra8 = k->coding == 1;
    struct picture p = {k->structure, k->second && k->coding == 2, &cpu[PAST], &cpu[FUTURE], &cpu[TARGET]};
    IGFX_EXEC_VIDEO v = {width / 16, height / 16, pitch, k->structure | k->coding << IGFX_VIDEO_TYPE_SHIFT |
                         (intra8 ? IGFX_VIDEO_INTRA8 : 0), planes(TARGET), planes(PAST), planes(FUTURE), RESIDUAL, 0};
    BYTE* residual = lock(bo[RESIDUAL], 0);
    unsigned n = 0, used = 0, start = 0;
    int x, y;
    // Set when the first field of the frame is the top one
    if (!field || (k->structure == TOP) != k->second) v.Flags |= IGFX_VIDEO_TOP_FIRST;
    if (k->coding == 1) v.Forward = v.Backward = planes(TARGET);
    if (k->coding == 2) v.Backward = planes(k->second ? TARGET : PAST);
    for (y = 0; y < rows; ++y)
        for (x = 0; x < width / 16; ++x)
        {
            used += randomMacroblock(k, &m, x, y, width, height, residual + used);
            if (n > MAX_WORDS - 6)
            {
                submit(&v, n);
                v.ResidualOffset = start;
                n = 0;
            }
            if (!n)
            {
                words[n++] = GEN3_MPEG_SET_ORIGIN;
                words[n++] = x << 8 | y;
            }
            n += encode(k, &m, words + n);
            start = used;
            if (!queue) decodeMacroblock(&p, &m, x, y);
        }
    unlock(bo[RESIDUAL]);
    submit(&v, n);
}

static void resize(int w, int h, int p)
{
    int i, j;
    width = w; height = h; pitch = p;
    for (i = PAST; i <= TARGET; ++i)
    {
        cpu[i].width = w; cpu[i].height = h; cpu[i].pitch = w;
        for (j = 0; j < 3; ++j) cpu[i].plane[j] = realloc(cpu[i].plane[j], w * h);
        bo[i] = create(p * h * 2, p);
    }
    bo[RESIDUAL] = create(w * h * 3, 4096);
}

int main(int argc, char** argv)
{
    static const int sizes[][3] = {{352, 288, 384}, {720, 576, 768}, {1920, 1088, 1984}};
    D3DKMT_OPENADAPTERFROMHDC open = {0};
    D3DKMT_CREATEDEVICE cd = {0};
    IGFX_ADAPTER_INFO info = {0};
    D3DKMT_QUERYADAPTERINFO q = {0};
    int s, i, bad = 0;
    unsigned k;
    setvbuf(stdout, NULL, _IONBF, 0);
    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    check("OpenAdapter", D3DKMTOpenAdapterFromHdc(&open));
    q.hAdapter = open.hAdapter;
    q.Type = KMTQAITYPE_UMDRIVERPRIVATE;
    q.pPrivateDriverData = &info;
    q.PrivateDriverDataSize = sizeof(info);
    check("QueryAdapterInfo", D3DKMTQueryAdapterInfo(&q));
    if (!(info.Features & IGFX_FEATURE_VIDEO)) { puts("The kernel driver has no motion compensation."); return 1; }
    cd.hAdapter = open.hAdapter;
    check("CreateDevice", D3DKMTCreateDevice(&cd));
    device = ctx.hDevice = cd.hDevice;
    ctx.EngineAffinity = 1;
    check("CreateContext", D3DKMTCreateContext(&ctx));
    for (s = 0; s < 3; ++s)
    {
        resize(sizes[s][0], sizes[s][1], sizes[s][2]);
        for (k = 0; k < ARRAYSIZE(kinds); ++k)
        {
            for (i = PAST; i <= TARGET; ++i) { fill(i); upload(i); }
            decode(&kinds[k], 0);
            bad += compare(kinds[k].name);
        }
    }
    if (argc > 1)
    {
        // The same picture over and over, to see how long the hardware takes
        LARGE_INTEGER f, t0, t1;
        const int frames = atoi(argv[1]);
        IGFX_EXEC_VIDEO v = {width / 16, height / 16, pitch, IGFX_VIDEO_FRAME | 3 << IGFX_VIDEO_TYPE_SHIFT |
                             IGFX_VIDEO_TOP_FIRST, planes(TARGET), planes(PAST), planes(FUTURE), RESIDUAL, 0};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        for (i = 0; i < frames; ++i)
        {
            int at = 0;
            while (at < width / 16 * height / 16)
            {
                unsigned n = 2;
                words[0] = GEN3_MPEG_SET_ORIGIN;
                words[1] = at % (width / 16) << 8 | at / (width / 16);
                for (; at < width / 16 * height / 16 && n <= MAX_WORDS - 4; ++at)
                {
                    words[n++] = GEN3_MPEG_MACROBLOCK | 2;
                    words[n++] = 0x206;
                    words[n++] = 0x00010001;
                    words[n++] = 0x00010001;
                }
                submit(&v, n);
            }
        }
        lock(bo[TARGET], 1);
        unlock(bo[TARGET]);
        QueryPerformanceCounter(&t1);
        printf("%d bidirectional pictures of %dx%d in %.1f ms\n", frames, width, height,
               (t1.QuadPart - t0.QuadPart) * 1e3 / f.QuadPart);
    }
    printf("%s, %d of %d pictures differ\n", bad ? "FAIL" : "PASS all", bad, (int)ARRAYSIZE(kinds) * 3);
    return bad != 0;
}
