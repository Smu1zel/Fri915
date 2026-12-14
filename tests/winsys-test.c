// MS-PL. Win7 x86 D3DKMT probe. No Mesa, escape calls or user GPU addresses.
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <string.h>
#include "../common/igfx_shared.h"

typedef struct {
    D3DKMT_HANDLE adapter, device, bo[2];
    D3DKMT_CREATECONTEXT ctx;
} Session;

static int checked(const char *step, NTSTATUS status)
{
    if (!status) return 1;
    printf("FAIL %s NTSTATUS=0x%08lx\n", step, (ULONG)status);
    return 0;
}

static int openAdapter(Session *s)
{
    D3DKMT_OPENADAPTERFROMHDC open = {0};
    D3DKMT_QUERYADAPTERINFO query = {0};
    IGFX_ADAPTER_INFO info = {0};
    NTSTATUS status;
    open.hDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    if (!open.hDc) { printf("CreateDC failed: %lu\n", GetLastError()); return 0; }
    status = D3DKMTOpenAdapterFromHdc(&open);
    DeleteDC(open.hDc);
    if (!checked("OpenAdapterFromHdc", status)) return 0;
    s->adapter = query.hAdapter = open.hAdapter;
    query.Type = KMTQAITYPE_UMDRIVERPRIVATE;
    query.pPrivateDriverData = &info;
    query.PrivateDriverDataSize = sizeof(info);
    if (!checked("QueryAdapterInfo", D3DKMTQueryAdapterInfo(&query))) return 0;
    printf("Adapter %04x:%04x Gen %u aperture %u MiB\n",
           info.VendorId, info.DeviceId, info.Generation, info.ApertureSize >> 20);
    if (info.VendorId != 0x8086 || info.DeviceId != 0x2582 || info.Generation != 3 ||
        info.ApertureSize < 2 * IGFX_RENDER_ALLOCATION) {
        puts("Expected Fri915 on the local 915G display.");
        return 0;
    }
    puts("PASS adapter");
    return 1;
}

static int createBuffers(Session *s)
{
    D3DKMT_CREATEDEVICE device = {0};
    unsigned i;
    device.hAdapter = s->adapter;
    if (!checked("CreateDevice", D3DKMTCreateDevice(&device))) return 0;
    s->device = s->ctx.hDevice = device.hDevice;
    s->ctx.EngineAffinity = 1;
    s->ctx.ClientHint = D3DKMT_CLIENTHINT_OPENGL;
    if (!checked("CreateContext", D3DKMTCreateContext(&s->ctx))) return 0;
    printf("Context %x command bytes=%u allocations=%u patches=%u\n",
           s->ctx.hContext, s->ctx.CommandBufferSize, s->ctx.AllocationListSize,
           s->ctx.PatchLocationListSize);
    for (i = 0; i < 2; ++i) {
        D3DKMT_CREATEALLOCATION create = {0};
        D3DDDI_ALLOCATIONINFO ai = {0};
        IGFX_ALLOCATION_PRIVDATA priv = {IGFX_ALLOC_PRIVDATA_MAGIC, IGFX_SMOKE_SIDE,
            IGFX_RENDER_ALLOCATION / 256, 256, 32, D3DDDIFMT_A8R8G8B8,
            IGFX_RENDER_ALLOCATION, 0};
        ai.pPrivateDriverData = &priv;
        ai.PrivateDriverDataSize = sizeof(priv);
        create.hDevice = s->device;
        create.NumAllocations = 1;
        create.pAllocationInfo = &ai;
        if (!checked("CreateAllocation", D3DKMTCreateAllocation(&create))) return 0;
        s->bo[i] = ai.hAllocation;
        printf("BO %u handle=%x bytes=%u\n", i, ai.hAllocation, IGFX_RENDER_ALLOCATION);
    }
    return s->bo[0] && s->bo[1] && s->bo[0] != s->bo[1];
}

static UINT32 pattern(unsigned id, unsigned i)
{
    return 0x91500000u ^ (id << 24) ^ (i * 2654435761u);
}

static int pixels(UINT32 *data, unsigned id, int write, unsigned op)
{
    const unsigned first = IGFX_RENDER_GUARD / 4;
    unsigned i, covered = 0;
    UINT32 *image = data + first;
    for (i = 0; i < IGFX_RENDER_ALLOCATION / 4; ++i) {
        UINT32 expected = pattern(id, i);
        if (write) { data[i] = expected; continue; }
        if (op && i >= first && i < first + IGFX_RENDER_BYTES / 4) {
            if (op == IGFX_SMOKE_TRIANGLE) {
                unsigned x = (i - first) % 64, y = (i - first) / 64;
                if (data[i] != IGFX_SMOKE_BACKGROUND) {
                    if (x < 5 || x > 58 || y < 5 || y > 58) {
                        printf("Unexpected triangle pixel at %u,%u\n", x, y);
                        return 0;
                    }
                    ++covered;
                }
                continue;
            }
            expected = IGFX_SMOKE_BLUE;
        }
        if (data[i] != expected) {
            printf("BO %u byte %u expected=%08x actual=%08x\n", id, i * 4, expected, data[i]);
            return 0;
        }
    }
    if (op == IGFX_SMOKE_TRIANGLE) {
        printf("Triangle coverage=%u center=%08x\n", covered, image[32*64+32]);
        return covered == 1352 && ((image[16*64+32] >> 16) & 255) > 160 &&
               ((image[52*64+50] >> 8) & 255) > 160 && (image[52*64+14] & 255) > 160;
    }
    return 1;
}

static int accessBuffer(Session *s, unsigned id, int write, unsigned op)
{
    D3DKMT_LOCK lock = {0};
    D3DKMT_UNLOCK unlock = {0};
    DWORD start = GetTickCount();
    NTSTATUS status;
    int ok;
    lock.hDevice = s->device;
    lock.hAllocation = s->bo[id];
    lock.Flags.LockEntire = 1;
    lock.Flags.DonotWait = 1;
    if (write) lock.Flags.WriteOnly = 1;
    else lock.Flags.ReadOnly = 1;
    // A synchronized read lock observes VidSch completion for this allocation.
    for (;;) {
        status = D3DKMTLock(&lock);
        if ((ULONG)status != 0xc01e0102u || GetTickCount() - start >= 5000) break;
        Sleep(1);
    }
    if (!checked(write ? "Lock(write)" : "Lock(read)", status)) return 0;
    ok = lock.pData && pixels((UINT32*)lock.pData, id, write, op);
    unlock.hDevice = s->device;
    unlock.NumAllocations = 1;
    unlock.phAllocations = &s->bo[id];
    return checked("Unlock", D3DKMTUnlock(&unlock)) && ok;
}

static int submit(Session *s, unsigned id, unsigned op)
{
    D3DKMT_CREATECONTEXT *ctx = &s->ctx;
    D3DKMT_RENDER render = {0};
    IGFX_RENDER_COMMAND cmd = {IGFX_RENDER_MAGIC, IGFX_RENDER_VERSION, op, IGFX_RENDER_SLOT};
    if (!ctx->pCommandBuffer || ctx->CommandBufferSize < sizeof(cmd) ||
        !ctx->pAllocationList || ctx->AllocationListSize < 2) {
        puts("Context buffers unavailable or too small");
        return 0;
    }
    memcpy(ctx->pCommandBuffer, &cmd, sizeof(cmd));
    memset(ctx->pAllocationList, 0, 2 * sizeof(*ctx->pAllocationList));
    ctx->pAllocationList[IGFX_RENDER_SLOT].hAllocation = s->bo[id];
    ctx->pAllocationList[IGFX_RENDER_SLOT].WriteOperation = 1;
    render.hContext = ctx->hContext;
    render.CommandLength = sizeof(cmd);
    render.AllocationCount = 2;
    printf("Render op=%u target BO %u\n", op, id);
    if (!checked("Render", D3DKMTRender(&render))) return 0;
    ctx->pCommandBuffer = render.pNewCommandBuffer;
    ctx->CommandBufferSize = render.NewCommandBufferSize;
    ctx->pAllocationList = render.pNewAllocationList;
    ctx->AllocationListSize = render.NewAllocationListSize;
    return 1;
}

static int run(Session *s, const char *mode)
{
    int all = !strcmp(mode, "all");
    unsigned expected[2] = {0, 0}, i, op;
    if (!openAdapter(s)) return 0;
    if (!strcmp(mode, "adapter")) return 1;
    if (!createBuffers(s)) return 0;
    for (i = 0; i < 2; ++i)
        if (!accessBuffer(s, i, 1, 0)) return 0;
    for (i = 0; i < 2; ++i)
        if (!accessBuffer(s, i, 0, 0)) return 0;
    puts("PASS allocation (two patterns survived unlock/relock)");
    if (!strcmp(mode, "allocation")) return 1;
    for (op = IGFX_SMOKE_FILL; op <= IGFX_SMOKE_TRIANGLE; ++op) {
        const char *name = op == IGFX_SMOKE_FILL ? "fill" : "triangle";
        if (!all && strcmp(mode, name)) continue;
        for (i = 0; i < 2; ++i) {
            if (!submit(s, i, op)) return 0;
            expected[i] = op;
            if (!accessBuffer(s, i, 0, op) ||
                !accessBuffer(s, 1-i, 0, expected[1-i])) return 0;
        }
        printf("PASS %s (both targets, guards and peer checked)\n", name);
    }
    return 1;
}

static int cleanup(Session *s)
{
    int ok = 1;
    unsigned i;
    if (s->ctx.hContext) {
        D3DKMT_DESTROYCONTEXT c = {s->ctx.hContext};
        ok &= checked("DestroyContext", D3DKMTDestroyContext(&c));
    }
    for (i = 0; i < 2; ++i) {
        if (s->bo[i]) {
            D3DKMT_DESTROYALLOCATION a = {0};
            a.hDevice = s->device;
            a.AllocationCount = 1;
            a.phAllocationList = &s->bo[i];
            ok &= checked("DestroyAllocation", D3DKMTDestroyAllocation(&a));
        }
    }
    if (s->device) {
        D3DKMT_DESTROYDEVICE d = {s->device};
        ok &= checked("DestroyDevice", D3DKMTDestroyDevice(&d));
    }
    if (s->adapter) {
        D3DKMT_CLOSEADAPTER a = {s->adapter};
        ok &= checked("CloseAdapter", D3DKMTCloseAdapter(&a));
    }
    return ok;
}

int main(int argc, char **argv)
{
    Session s = {0};
    int ok;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2 || (strcmp(argv[1], "adapter") && strcmp(argv[1], "allocation") &&
        strcmp(argv[1], "fill") && strcmp(argv[1], "triangle") && strcmp(argv[1], "all"))) {
        puts("Usage: winsys-test.exe adapter | allocation | fill | triangle | all");
        return 2;
    }
    ok = run(&s, argv[1]);
    ok &= cleanup(&s);
    puts(ok ? "PASS including cleanup" : "FAIL");
    return ok ? 0 : 1;
}
