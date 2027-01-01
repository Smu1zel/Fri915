// MS-PL. Scheduled draw validation, independent of WDK handles.
#pragma once
#include "../../common/igfx_shared.h"
#include "intel_blt.hxx"

// Checks a batch of a program, which is in the language of the chip. Layout, if not NULL, receives the
// surface that it draws into.
typedef bool (*INTEL_BATCH_VALID)(const IGFX_BATCH_COMMAND& cmd, INTEL_BLT_SURFACE* layout);

#define INTEL_RENDER_BATCH 3u
#define INTEL_RENDER_EXEC 4u

inline void IntelBltAddWrite(INTEL_BLT& b, ULONG offset)
{
    for (ULONG i = 0; i < b.WriteCount && i < INTEL_BLT_MAX_WRITES; ++i)
        if (b.Writes[i] == offset) return;
    if (b.WriteCount < INTEL_BLT_MAX_WRITES) b.Writes[b.WriteCount] = offset;
    if (b.WriteCount <= INTEL_BLT_MAX_WRITES) ++b.WriteCount;
}

// Is it certain that this submission draws into the surface that starts at offset?
inline bool IntelBltSurelyWrites(const INTEL_BLT& b, ULONG offset)
{
    if (b.RenderOp != INTEL_RENDER_EXEC) return (b.RenderOp || b.Count) && b.Dst.Offset == offset;
    for (ULONG i = 0; i < b.WriteCount && i < INTEL_BLT_MAX_WRITES; ++i)
        if (b.Writes[i] == offset) return true;
    return false;
}

// May it do that? A stream can write to more surfaces than the list has room for.
inline bool IntelBltWrites(const INTEL_BLT& b, ULONG offset)
{
    return IntelBltSurelyWrites(b, offset) || (b.RenderOp == INTEL_RENDER_EXEC && b.WriteCount > INTEL_BLT_MAX_WRITES);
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

// Dst.Size holds page-rounded usable capacity, excluding both guard pages.
inline bool IntelRenderPlacementValid(ULONG base, ULONG limit, ULONG capacity)
{
    return capacity && capacity <= IGFX_TARGET_MAX_BYTES && !(capacity & 4095u) &&
           !(base & 4095u) && base <= limit && capacity + 2 * IGFX_RENDER_GUARD <= limit - base;
}

// Never reuse a prior placement if the new one is unresolved or invalid.
inline bool IntelRenderRelocate(INTEL_BLT& b, ULONG segment, ULONG high, ULONG low, ULONG limit)
{
    b.Dst.Offset = 0xffffffffu;
    if (segment != 1 || high || !IntelRenderPlacementValid(low, limit, b.Dst.Size)) return false;
    b.Dst.Offset = low + IGFX_RENDER_GUARD;
    return true;
}

inline bool IntelSubmissionValid(const INTEL_BLT& b, ULONG limit, INTEL_BATCH_VALID batchValid)
{
    if (!IntelBltValid(b, limit)) return false;
    if (!b.RenderOp) return true;
    if (b.Copy || b.Count || b.Dst.Offset < IGFX_RENDER_GUARD ||
        !IntelRenderPlacementValid(b.Dst.Offset - IGFX_RENDER_GUARD, limit, b.Dst.Size))
        return false;
    if (b.RenderOp == INTEL_RENDER_BATCH)
    {
        INTEL_BLT_SURFACE expected;
        return batchValid && batchValid(b.Batch, &expected) && expected.Width == b.Dst.Width &&
               expected.Height == b.Dst.Height && expected.Pitch == b.Dst.Pitch &&
               expected.Size <= b.Dst.Size &&
               (b.Batch.Version != 2 || b.Dst.Size == IGFX_RENDER_BYTES);
    }
    return IntelRenderOpValid(b.RenderOp) && b.Dst.Width == IGFX_SMOKE_SIDE &&
           b.Dst.Height == IGFX_SMOKE_SIDE && b.Dst.Pitch == IGFX_SMOKE_SIDE * 4 &&
           b.Dst.Size == IGFX_RENDER_BYTES;
}
