// MS-PL. Host checks for the driver-private scheduled draw format.
#include <cassert>
#include <cstdio>
#include <cstring>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
#include "../kmd/hw/intel_render.hxx"
#include "../kmd/hw/gen3_smoke.hxx"

int main()
{
    static_assert(sizeof(IGFX_RENDER_COMMAND) == 16, "Command ABI mismatch");
    const ULONG limit = 247u << 20;
    IGFX_RENDER_COMMAND cmd = {IGFX_RENDER_MAGIC, 1, IGFX_SMOKE_FILL, 1};
    assert(IntelRenderCommandValid(cmd));
    cmd.Operation = IGFX_SMOKE_TRIANGLE;
    assert(IntelRenderCommandValid(cmd));
    cmd.Operation = 3;
    assert(!IntelRenderCommandValid(cmd));
    cmd.Operation = 1;
    cmd.TargetIndex = 0;
    assert(!IntelRenderCommandValid(cmd));
    cmd.TargetIndex = 1;
    cmd.Version = 0;
    assert(!IntelRenderCommandValid(cmd));
    cmd.Version = 1;
    cmd.Magic = 0;
    assert(!IntelRenderCommandValid(cmd));

    INTEL_BLT b = {};
    b.Magic = INTEL_BLT_MAGIC;
    b.RenderOp = IGFX_SMOKE_TRIANGLE;
    b.Dst = {0, IGFX_RENDER_BYTES, 256, 64, 64};
    assert(!IntelSubmissionValid(b, limit));
    assert(IntelRenderRelocate(b, 1, 0, 0, limit));
    assert(IntelSubmissionValid(b, limit));
    const ULONG base = limit - IGFX_RENDER_ALLOCATION;
    assert(IntelRenderRelocate(b, 1, 0, base, limit));
    assert(IntelRenderRelocate(b, 1, 0, base, limit));
    assert(b.Dst.Offset == base + IGFX_RENDER_GUARD && IntelSubmissionValid(b, limit));
    ULONG output[GEN3_SMOKE_STRIDE/4], reference[GEN3_SMOKE_STRIDE/4];
    for (int triangle = 0; triangle <= 1; ++triangle)
    {
        ULONG target = GEN3_GTT_VIDMM_BASE + b.Dst.Offset;
        ULONG n = Gen3BuildDraw(output, triangle != 0, target);
        ULONG m = Gen3BuildSmoke(reference, triangle != 0);
        assert(n == (triangle ? 47u : 6u) && m == (triangle ? 48u : 8u));
        assert(reference[m-1] == GEN3_SMOKE_END);
        assert(output[4] == target && (!triangle || output[15] == target));
        reference[4] = target;
        if (triangle) reference[15] = target;
        assert(!memcmp(output, reference, n * sizeof(ULONG)));
    }
    assert(!IntelRenderRelocate(b, 1, 0, base + 4096, limit));
    assert(!IntelSubmissionValid(b, limit));
    assert(!IntelRenderRelocate(b, 1, 1, 0, limit));
    assert(!IntelRenderRelocate(b, 0, 0, 0, limit));
    assert(!IntelRenderRelocate(b, 1, 0, 1, limit));
    assert(!IntelRenderRelocate(b, 1, 0, 0xfffff000, limit));
    assert(IntelRenderRelocate(b, 1, 0, 0, limit));
    b.Dst.Pitch = 128;
    assert(!IntelSubmissionValid(b, limit));
    puts("PASS scheduled command, relocation, bounds and inline packet checks");
}
