// MS-PL. Gen 3 linear XRGB/ARGB packet encoding.
#pragma once
#include "intel_blt.hxx"
#include "gen3_regs.hxx"

inline ULONG Gen3SubmissionBytes(const INTEL_BLT* b)
{
    // Six fence DWORDs, plus MI_FLUSH and padding for pixel work.
    return 24 + ((b && b->Count) ? 8 + b->Count * (b->Copy ? 32 : 24) : 0);
}

inline ULONG Gen3WrapBytes(ULONG tail, ULONG bytes)
{
    return tail + bytes > GEN3_RING_SIZE ? GEN3_RING_SIZE - tail : 0;
}

inline ULONG Gen3FreeBytes(ULONG head, ULONG tail)
{
    ULONG distance = head > tail ? head - tail : GEN3_RING_SIZE - tail + head;
    return distance > 8 ? distance - 8 : 0;
}

inline ULONG Gen3EncodeBlt(const INTEL_BLT& b, ULONG i, ULONG base, ULONG* packet)
{
    const INTEL_BLT_RECT& r = b.Rects[i];
    packet[0] = b.Copy ? GEN3_XY_SRC_COPY_BLT32 : GEN3_XY_COLOR_BLT32;
    packet[1] = (b.Copy ? GEN3_BR13_COPY32 : GEN3_BR13_COLOR32) | b.Dst.Pitch;
    packet[2] = (r.Top << 16) | r.Left;
    packet[3] = (r.Bottom << 16) | r.Right;
    packet[4] = base + b.Dst.Offset;
    if (!b.Copy)
    {
        packet[5] = b.Color;
        return 6;
    }
    packet[5] = (r.SrcY << 16) | r.SrcX;
    packet[6] = b.Src.Pitch;
    packet[7] = base + b.Src.Offset;
    return 8;
}
