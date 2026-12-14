// MS-PL. Validation for the two fixed scheduled draws, independent of WDK handles.
#pragma once
#include "../../common/igfx_shared.h"
#include "intel_blt.hxx"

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
    return IntelRenderOpValid(b.RenderOp) && !b.Copy && !b.Count &&
           b.Dst.Width == IGFX_SMOKE_SIDE && b.Dst.Height == IGFX_SMOKE_SIDE &&
           b.Dst.Pitch == IGFX_SMOKE_SIDE * 4 && b.Dst.Size == IGFX_RENDER_BYTES &&
           b.Dst.Offset >= IGFX_RENDER_GUARD &&
           IntelRenderPlacementValid(b.Dst.Offset - IGFX_RENDER_GUARD, limit);
}
