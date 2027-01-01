/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_blt.hxx

Abstract:

    Fills and copies of a present for the blitter of Gen 4 and 5. It takes the same commands as on Gen 3, but
    can also find its way through X tiles by itself.

Environment:

    Kernel mode only

--*/

#pragma once
#include "../gen3/gen3_blt.hxx"
#include "gen4_regs.hxx"

// Writes rectangle i of the record into the packet and returns how many words it takes. With tiles, the command says so
// for each side, and the pitch of that side counts DWORDs instead of bytes (G45 PRM, volume 1b, XY_SRC_COPY_BLT).
inline ULONG Gen4EncodeBlt(const INTEL_BLT& b, ULONG i, ULONG base, ULONG* packet)
{
    const ULONG words = Gen3EncodeBlt(b, i, base, packet);
    if (b.Dst.Tiled)
    {
        packet[0] |= GEN4_XY_TARGET_TILED;
        packet[1] = (packet[1] & 0xffff0000u) | b.Dst.Pitch / 4;
    }
    if (b.Copy && b.Src.Tiled)
    {
        packet[0] |= GEN4_XY_SOURCE_TILED;
        packet[6] = b.Src.Pitch / 4;
    }
    return words;
}