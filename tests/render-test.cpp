// MS-PL. Host checks for the driver-private scheduled draw format.
#include <cassert>
#include <cstdio>
#include <cstring>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
#include "../kmd/hw/intel_render.hxx"
#include "../kmd/hw/gen3_smoke.hxx"

// Check both paths on every capture, including legal payload variability.
static void checkBatch(const IGFX_BATCH_COMMAND& cmd)
{
    const bool triangle = cmd.Usage == IGFX_BATCH_RENDER;
    IGFX_BATCH_COMMAND test = cmd;
    for (unsigned n = 0; n <= IGFX_BATCH_MAX_WORDS + 1; ++n)
    {
        test = cmd;
        test.Count = n;
        // Clear the tail so a truncated packet must fail on its own bounds.
        for (unsigned j = n; j < IGFX_BATCH_MAX_WORDS; ++j) test.Words[j] = 0;
        assert(IntelBatchValid(test) == (n == cmd.Count));
        test = cmd;
        test.RelocWord = n;
        assert(IntelBatchValid(test) == (n == cmd.RelocWord));
    }
    test = cmd;
    test.Count = 0xffffffff;
    assert(!IntelBatchValid(test));
    test = cmd;
    test.Usage = triangle ? IGFX_BATCH_FILL : IGFX_BATCH_RENDER;
    assert(!IntelBatchValid(test));
    for (unsigned i = 0; i < IGFX_BATCH_MAX_WORDS; ++i)
    {
        const bool color = triangle ? (i >= 56 && i % 4 == 0) : i == 5;
        const bool xy = triangle && i >= 53 && (i % 4 == 1 || i % 4 == 2);
        for (unsigned bit = 0; bit < 32; ++bit)
        {
            test = cmd;
            test.Words[i] ^= 1u << bit;
            assert(IntelBatchValid(test) == (color || (xy && test.Words[i] <= 0x42800000)));
        }
    }
    if (!triangle) return;
    for (unsigned width = 0; width < 16; ++width)
    {
        test = cmd;
        test.Words[18] = 0x00802440 | (width << 19);
        assert(IntelBatchValid(test) == (width == 1 || width == 2));
    }
    test = cmd;
    test.Words[53] = 0x7fc00000;
    assert(!IntelBatchValid(test));
    test.Words[53] = 0x42800001;
    assert(!IntelBatchValid(test));
    test.Words[53] = 0x42800000;
    test.Words[54] = 0;
    test.Words[56] = 0x12345678;
    assert(IntelBatchValid(test));
    // Same packet sizes, wrong state order.
    test.Words[2] = cmd.Words[4];
    test.Words[4] = cmd.Words[2];
    assert(!IntelBatchValid(test));
}

// Consume the text output of mesa-fri915's offline Gallium capture.
static void checkCapture(const char* path)
{
    FILE* input = NULL;
    assert(fopen_s(&input, path, "r") == 0 && input);
    char line[256];
    unsigned packets = 0;
    while (fgets(line, sizeof(line), input))
    {
        IGFX_BATCH_COMMAND cmd = {};
        unsigned bo;
        if (sscanf_s(line, "capture bo=%u words=%u reloc=%u usage=%u",
                     &bo, &cmd.Count, &cmd.RelocWord, &cmd.Usage) != 4) continue;
        cmd.Magic = IGFX_RENDER_MAGIC;
        cmd.Version = IGFX_BATCH_VERSION;
        cmd.TargetIndex = IGFX_RENDER_SLOT;
        assert(bo && cmd.Count <= IGFX_BATCH_MAX_WORDS);
        for (UINT32 i = 0; i < cmd.Count; ++i)
            assert(fscanf_s(input, "%x", &cmd.Words[i]) == 1);
        assert(IntelBatchValid(cmd));
        assert(cmd.Usage == (packets ? IGFX_BATCH_RENDER : IGFX_BATCH_FILL));
        INTEL_BLT b = {};
        b.Magic = INTEL_BLT_MAGIC;
        b.RenderOp = INTEL_RENDER_BATCH;
        b.Batch = cmd;
        b.Dst = {0, IGFX_RENDER_BYTES, 256, 64, 64};
        assert(IntelRenderRelocate(b, 1, 0, 0x4000000, 247u << 20));
        assert(IntelSubmissionValid(b, 247u << 20));
        b.Batch.Words[cmd.RelocWord] = 0x800000;
        assert(!IntelSubmissionValid(b, 247u << 20));
        checkBatch(cmd);
        ++packets;
    }
    fclose(input);
    assert(packets == 2);
    puts("PASS Mesa capture, relocation and invalid packet rejection");
}

int main(int argc, char** argv)
{
    static_assert(sizeof(IGFX_BATCH_COMMAND) == 284, "Batch ABI mismatch");
    if (argc == 2) checkCapture(argv[1]);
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
