// MS-PL. Scheduled draw validation, independent of WDK handles.
#pragma once
#include "../../common/igfx_shared.h"
#include "intel_blt.hxx"

#define INTEL_RENDER_BATCH 3u

inline bool IntelBatchValid(const IGFX_BATCH_COMMAND& cmd)
{
    if (cmd.Magic != IGFX_RENDER_MAGIC || cmd.Version != IGFX_BATCH_VERSION ||
        cmd.TargetIndex != IGFX_RENDER_SLOT) return false;
    const UINT32* w = cmd.Words;
    if (cmd.Usage == IGFX_BATCH_FILL)
    {
        // Full 64x64 XY_COLOR_BLT, ARGB8888, pitch 256. Only color varies.
        if (cmd.Count != 6 || cmd.RelocWord != 4 || w[0] != 0x54300004 ||
            w[1] != 0x03f00100 || w[2] || w[3] != 0x00400040 || w[4]) return false;
        for (ULONG i = 6; i < IGFX_BATCH_MAX_WORDS; ++i)
            if (w[i]) return false;
        return true;
    }
    if (cmd.Usage != IGFX_BATCH_RENDER || cmd.Count != 65 || cmd.RelocWord != 37)
        return false;

    // Exact allowlist for the captured 915G pass-through state. No textures,
    // external vertices, depth writes, indirect state or additional commands.
    // The single color base at word 37 must be zero until kernel relocation.
    static const UINT32 prefix[] = {
        0x02000001, 0x66014140, 0x7d990000, 0, 0x7d9a0000, 0, 0x7d980000, 0,
        0x76fac688, 0x6700a770, 0x7c880002, 0x7d070000, 0, 0x7d0407f6, 0, 0x04040000,
        0xffffffff, 0, 0x00882440, 0, 6, 0x6d830000, 0x7d970000, 0,
        0x6b800000, 0x7d880000, 0, 0x68000002, 0, 0x7d830000, 0, 0x7c800002,
        0x7d810001, 0, 0xffffffff, 0x7d8e0001, 0x03000100, 0, 0x7d850000, 0x10880300,
        0x7d050005, 0x190a3c00, 0, 0, 0x02203ca0, 0x01230000, 0, 0x7d800003,
        0x40000000, 0, 0x003f003f, 0, 0x7f00000b
    };
    static_assert(sizeof(prefix) / sizeof(*prefix) == 53, "Unexpected state length");
    for (ULONG i = 0; i < 53; ++i)
        if (w[i] != prefix[i]) return false;
    // Inline XYZ + packed diffuse. Compare positive IEEE bits without kernel FP.
    for (ULONG i = 53; i < 65; i += 4)
        if (w[i] > 0x42800000 || w[i+1] > 0x42800000 || w[i+2] != 0) return false;
    return true;
}

inline bool IntelRenderOpValid(ULONG op)
{
    return op == IGFX_SMOKE_FILL || op == IGFX_SMOKE_TRIANGLE;
}

inline bool IntelRenderCommandValid(const IGFX_RENDER_COMMAND& cmd)
{
    return cmd.Magic == IGFX_RENDER_MAGIC && cmd.Version == IGFX_RENDER_VERSION &&
           cmd.TargetIndex == IGFX_RENDER_SLOT && IntelRenderOpValid(cmd.Operation);
}

inline bool IntelRenderPlacementValid(ULONG base, ULONG limit)
{
    return !(base & 4095u) && base <= limit && IGFX_RENDER_ALLOCATION <= limit - base;
}

// Never reuse a prior placement if the new one is unresolved or invalid.
inline bool IntelRenderRelocate(INTEL_BLT& b, ULONG segment, ULONG high, ULONG low, ULONG limit)
{
    b.Dst.Offset = 0xffffffffu;
    if (segment != 1 || high || !IntelRenderPlacementValid(low, limit)) return false;
    b.Dst.Offset = low + IGFX_RENDER_GUARD;
    return true;
}

inline bool IntelSubmissionValid(const INTEL_BLT& b, ULONG limit)
{
    if (!IntelBltValid(b, limit)) return false;
    if (!b.RenderOp) return true;
    const bool valid = b.RenderOp == INTEL_RENDER_BATCH ? IntelBatchValid(b.Batch)
                                                        : IntelRenderOpValid(b.RenderOp);
    return valid && !b.Copy && !b.Count &&
           b.Dst.Width == IGFX_SMOKE_SIDE && b.Dst.Height == IGFX_SMOKE_SIDE &&
           b.Dst.Pitch == IGFX_SMOKE_SIDE * 4 && b.Dst.Size == IGFX_RENDER_BYTES &&
           b.Dst.Offset >= IGFX_RENDER_GUARD &&
           IntelRenderPlacementValid(b.Dst.Offset - IGFX_RENDER_GUARD, limit);
}
