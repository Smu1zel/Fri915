// MS-PL. Host checks for the driver-private scheduled draw format.
#include <cassert>
#include <cstdio>
#include <cstring>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
typedef unsigned short UINT16;
typedef unsigned char UINT8;
typedef int INT32;
typedef unsigned short USHORT;
typedef unsigned char UCHAR, BOOLEAN;
typedef unsigned long long ULONGLONG;
typedef long LONG;
struct RECT { LONG left, top, right, bottom; };
#include "../kmd/hw/intel_render.hxx"
#include "../kmd/hw/gen3/gen3_batch.hxx"
#include "../kmd/hw/gen3/gen3_smoke.hxx"

// Check both paths on every capture, including legal payload variability.
static void checkBatch(const IGFX_BATCH_COMMAND& cmd)
{
    const bool triangle = cmd.Usage == IGFX_BATCH_RENDER;
    IGFX_BATCH_COMMAND test = cmd;
    INTEL_BLT_SURFACE layout;
    assert(Gen3BatchValid(cmd, &layout));
    test.Version = 2;
    assert(Gen3BatchValid(test, NULL) == (layout.Width == 64 && layout.Height == 64 && cmd.Count <= 65));
    test.Version = 4;
    assert(!Gen3BatchValid(test, NULL));
    for (unsigned n = 0; n <= IGFX_BATCH_MAX_WORDS + 1; ++n)
    {
        test = cmd;
        test.Count = n;
        // Clear the tail so a truncated packet must fail on its own bounds.
        for (unsigned j = n; j < IGFX_BATCH_MAX_WORDS; ++j) test.Words[j] = 0;
        // A prefix ending on a complete triangle is itself a valid draw.
        assert(Gen3BatchValid(test, NULL) == (n == cmd.Count ||
               (triangle && n >= 65 && n < cmd.Count && (n - 65) % 13 == 0)));
        test = cmd;
        test.RelocWord = n;
        assert(Gen3BatchValid(test, NULL) == (n == cmd.RelocWord));
    }
    test = cmd;
    test.Count = 0xffffffff;
    assert(!Gen3BatchValid(test, NULL));
    test = cmd;
    test.Usage = triangle ? IGFX_BATCH_FILL : IGFX_BATCH_RENDER;
    assert(!Gen3BatchValid(test, NULL));
    for (unsigned i = 0; i < IGFX_BATCH_MAX_WORDS; ++i)
    {
        // Extent changes can be legal. Exercise those explicitly below.
        if (i == (triangle ? 50u : 3u)) continue;
        const unsigned lane = triangle && i >= 52 && i < cmd.Count ? (i-52)%13 : 0;
        const bool color = triangle ? lane && lane%4 == 0 : i == 5;
        const bool xy = lane%4 == 1 || lane%4 == 2;
        const unsigned maxBits = Gen3CoordLimit(lane%4 == 1 ? layout.Width : layout.Height);
        for (unsigned bit = 0; bit < 32; ++bit)
        {
            test = cmd;
            test.Words[i] ^= 1u << bit;
            assert(Gen3BatchValid(test, NULL) == (color || (xy && test.Words[i] <= maxBits)));
        }
    }
    test = cmd;
    test.Words[triangle ? 50 : 3] = 0xffffffff;
    assert(!Gen3BatchValid(test, NULL));
    test.Words[triangle ? 50 : 3] = 0;
    assert(!Gen3BatchValid(test, NULL));
    if (!triangle) return;
    test = cmd;
    while (test.Count < IGFX_BATCH_MAX_WORDS)
    {
        memcpy(test.Words + test.Count, cmd.Words + 52, 13 * sizeof(UINT32));
        test.Count += 13;
        assert(Gen3BatchValid(test, NULL));
    }
    test.Words[test.Count - 13] = 0x7f00000a;
    assert(!Gen3BatchValid(test, NULL));
    for (unsigned width = 0; width < 16; ++width)
    {
        test = cmd;
        test.Words[18] = 0x00802440 | (width << 19);
        assert(Gen3BatchValid(test, NULL) == (width == 1 || width == 2));
    }
    test = cmd;
    test.Words[53] = 0x7fc00000;
    assert(!Gen3BatchValid(test, NULL));
    test.Words[53] = Gen3CoordLimit(layout.Width) + 1;
    assert(!Gen3BatchValid(test, NULL));
    test.Words[53] = Gen3CoordLimit(layout.Width);
    test.Words[54] = 0;
    test.Words[56] = 0x12345678;
    assert(Gen3BatchValid(test, NULL));
    // Same packet sizes, wrong state order.
    test.Words[2] = cmd.Words[4];
    test.Words[4] = cmd.Words[2];
    assert(!Gen3BatchValid(test, NULL));
}

// Consume the text output of mesa-fri915's offline Gallium capture.
static void checkCapture(const char* path)
{
    FILE* input = NULL;
    assert(fopen_s(&input, path, "r") == 0 && input);
    char line[256];
    unsigned packets = 0, sizes[16] = {}, target = 0;
    INTEL_BLT_SURFACE clear = {};
    while (fgets(line, sizeof(line), input))
    {
        IGFX_BATCH_COMMAND cmd = {};
        unsigned bo, bytes;
        if (sscanf_s(line, "alloc bo=%u bytes=%u", &bo, &bytes) == 2) {
            assert(bo && bo < 16 && bytes && bytes <= IGFX_TARGET_MAX_BYTES);
            sizes[bo] = bytes;
        }
        if (sscanf_s(line, "capture bo=%u words=%u reloc=%u usage=%u",
                     &bo, &cmd.Count, &cmd.RelocWord, &cmd.Usage) != 4) continue;
        cmd.Magic = IGFX_RENDER_MAGIC;
        cmd.Version = IGFX_BATCH_VERSION;
        cmd.TargetIndex = IGFX_RENDER_SLOT;
        assert(bo && bo < 16 && cmd.Count <= IGFX_BATCH_MAX_WORDS);
        for (UINT32 i = 0; i < cmd.Count; ++i)
            assert(fscanf_s(input, "%x", &cmd.Words[i]) == 1);
        assert(Gen3BatchValid(cmd, NULL));
        assert(cmd.Usage == (packets%2 ? IGFX_BATCH_RENDER : IGFX_BATCH_FILL));
        INTEL_BLT b = {};
        b.Magic = INTEL_BLT_MAGIC;
        b.RenderOp = INTEL_RENDER_BATCH;
        b.Batch = cmd;
        assert(Gen3BatchValid(cmd, &b.Dst));
        if (packets%2 == 0) {
            target = bo;
            clear = b.Dst;
        } else {
            assert(bo == target && clear.Width == b.Dst.Width && clear.Height == b.Dst.Height &&
                   clear.Pitch == b.Dst.Pitch);
        }
        assert(b.Dst.Size <= (sizes[bo] ? sizes[bo] : IGFX_RENDER_BYTES));
        b.Dst.Size = ((sizes[bo] ? sizes[bo] : IGFX_RENDER_BYTES) + 4095u) & ~4095u;
        const ULONG last = (247u << 20) - b.Dst.Size - 2*IGFX_RENDER_GUARD;
        assert(IntelRenderRelocate(b, 1, 0, last, 247u << 20));
        assert(IntelSubmissionValid(b, 247u << 20, Gen3BatchValid));
        assert(!IntelRenderRelocate(b, 1, 0, last+4096, 247u << 20));
        assert(IntelRenderRelocate(b, 1, 0, 0x4000000, 247u << 20));
        assert(IntelSubmissionValid(b, 247u << 20, Gen3BatchValid));
        const ULONG capacity = b.Dst.Size;
        b.Dst.Size = (clear.Size-1) & ~4095u;
        assert(!IntelSubmissionValid(b, 247u << 20, Gen3BatchValid));
        b.Dst.Size = capacity;
        b.Dst.Pitch += 64;
        assert(!IntelSubmissionValid(b, 247u << 20, Gen3BatchValid));
        b.Dst.Pitch -= 64;
        b.Batch.Words[cmd.RelocWord] = 0x800000;
        assert(!IntelSubmissionValid(b, 247u << 20, Gen3BatchValid));
        checkBatch(cmd);
        ++packets;
    }
    fclose(input);
    assert(packets && !(packets%2));
    puts("PASS Mesa capture, relocation and invalid packet rejection");
}

// Decides what has to wait until a flipped-out surface has left the screen.
static void checkWrites()
{
    INTEL_BLT b = {};
    assert(!IntelBltWrites(b, 0));
    b.Count = 1;
    b.Dst.Offset = 0x1000;
    assert(IntelBltWrites(b, 0x1000) && !IntelBltWrites(b, 0));
    b = {};
    b.RenderOp = INTEL_RENDER_EXEC;
    b.Count = 5; // Relocations
    assert(!IntelBltWrites(b, 0));
    for (ULONG i = 0; i < INTEL_BLT_MAX_WRITES; ++i)
        for (int again = 0; again < 3; ++again) IntelBltAddWrite(b, i * 4096);
    assert(b.WriteCount == INTEL_BLT_MAX_WRITES);
    for (ULONG i = 0; i < INTEL_BLT_MAX_WRITES; ++i) assert(IntelBltWrites(b, i * 4096));
    assert(!IntelBltWrites(b, 0x100000));
    for (ULONG i = 0; i < 3; ++i) IntelBltAddWrite(b, 0x200000 + i * 4096);
    assert(IntelBltWrites(b, 0x100000) && b.WriteCount == INTEL_BLT_MAX_WRITES + 1);
    puts("PASS written surfaces");
}

int main(int argc, char** argv)
{
    checkWrites();
    static_assert(sizeof(IGFX_BATCH_COMMAND) == 492, "Batch ABI mismatch");
    assert(Gen3CoordLimit(1) == 0x3f800000 && Gen3CoordLimit(321) == 0x43a08000 &&
           Gen3CoordLimit(1024) == 0x44800000);
    for (int i = 1; i < argc; ++i) checkCapture(argv[i]);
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
    assert(!IntelSubmissionValid(b, limit, Gen3BatchValid));
    assert(IntelRenderRelocate(b, 1, 0, 0, limit));
    assert(IntelSubmissionValid(b, limit, Gen3BatchValid));
    const ULONG base = limit - IGFX_RENDER_ALLOCATION;
    assert(IntelRenderRelocate(b, 1, 0, base, limit));
    assert(IntelRenderRelocate(b, 1, 0, base, limit));
    assert(b.Dst.Offset == base + IGFX_RENDER_GUARD && IntelSubmissionValid(b, limit, Gen3BatchValid));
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
    assert(!IntelSubmissionValid(b, limit, Gen3BatchValid));
    assert(!IntelRenderRelocate(b, 1, 1, 0, limit));
    assert(!IntelRenderRelocate(b, 0, 0, 0, limit));
    assert(!IntelRenderRelocate(b, 1, 0, 1, limit));
    assert(!IntelRenderRelocate(b, 1, 0, 0xfffff000, limit));
    assert(IntelRenderRelocate(b, 1, 0, 0, limit));
    b.Dst.Pitch = 128;
    assert(!IntelSubmissionValid(b, limit, Gen3BatchValid));
    puts("PASS scheduled command, relocation, bounds and inline packet checks");
}
