// MS-PL. Driver-private submission record. All offsets are Segment 1 relative.
#pragma once
#include "../../common/igfx_shared.h"

#define INTEL_BLT_MAGIC 0x314C5442u
#define INTEL_BLT_MAX_RECTS 128u

struct INTEL_BLT_SURFACE
{
    ULONG Offset, Size, Pitch, Width, Height;
};

struct INTEL_BLT_RECT
{
    ULONG Left, Top, Right, Bottom, SrcX, SrcY;
};

struct INTEL_BLT
{
    ULONG Magic, Copy, Color, Count;
    ULONG RenderOp; // Zero for Present. Otherwise a validated scheduled probe.
    INTEL_BLT_SURFACE Dst, Src;
    union {
        INTEL_BLT_RECT Rects[INTEL_BLT_MAX_RECTS];
        IGFX_BATCH_COMMAND Batch;
    };
};

inline bool IntelBltSurfaceValid(const INTEL_BLT_SURFACE& s, ULONG limit)
{
    return s.Width && s.Height && s.Width <= 0x7fff && s.Height <= 0x7fff &&
           s.Pitch >= s.Width * 4 && s.Pitch <= 0x7fff && !(s.Pitch & 3) &&
           (s.Height - 1) * s.Pitch + s.Width * 4 <= s.Size &&
           !(s.Offset & 3) && s.Offset <= limit && s.Size <= limit - s.Offset;
}

inline bool IntelBltValid(const INTEL_BLT& b, ULONG limit)
{
    if (b.Magic != INTEL_BLT_MAGIC || b.Copy > 1 || b.Count > INTEL_BLT_MAX_RECTS ||
        !IntelBltSurfaceValid(b.Dst, limit))
        return false;
    if (b.Copy && (!IntelBltSurfaceValid(b.Src, limit) ||
        (b.Src.Offset < b.Dst.Offset + b.Dst.Size && b.Dst.Offset < b.Src.Offset + b.Src.Size)))
        return false;
    for (ULONG i = 0; i < b.Count; ++i)
    {
        const INTEL_BLT_RECT& r = b.Rects[i];
        if (r.Left >= r.Right || r.Top >= r.Bottom ||
            r.Right > b.Dst.Width || r.Bottom > b.Dst.Height)
            return false;
        if (b.Copy && (r.SrcX > b.Src.Width || r.SrcY > b.Src.Height ||
            r.Right - r.Left > b.Src.Width - r.SrcX ||
            r.Bottom - r.Top > b.Src.Height - r.SrcY))
            return false;
    }
    return true;
}
