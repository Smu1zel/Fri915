// MS-PL. Clocks, the link to the chipset, scaling and FIFO levels of Gen 5. No hardware access and no
// floating point, so tests/gen5-test.cpp can check them on the build PC.
// The limits and formulas are those of intel_display.c, intel_panel.c and intel_pm.c of Linux 2.6.39
// and 4.4, which have this license:
//
// Copyright (c) 2006-2012 Intel Corporation
// Copyright (c) 2006 Dave Airlie <airlied@linux.ie>
//
// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice (including the next
// paragraph) shall be included in all copies or substantial portions of the
// Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
// DEALINGS IN THE SOFTWARE.
//
// Authors:
//    Eric Anholt <eric@anholt.net>
//    Dave Airlie <airlied@linux.ie>
//    Jesse Barnes <jesse.barnes@intel.com>
//    Chris Wilson <chris@chris-wilson.co.uk>
//    Eugeni Dodonov <eugeni.dodonov@intel.com>
#pragma once
#include "../gen3/gen3_timing.hxx"

#define GEN5_REFCLK_KHZ 120000u

// The formula of the PLL is that of Gen 3, but its parts have other limits.
enum GEN5_CLOCK { GEN5_CLOCK_MONITOR, GEN5_CLOCK_PANEL, GEN5_CLOCK_PANEL_DUAL };

struct GEN5_PLL_LIMITS
{
    ULONG NMax, MMax, PMin, PMax, P1Min, P1Max, P2;
};

inline GEN5_PLL_LIMITS Gen5PllLimits(GEN5_CLOCK Kind, ULONG TargetKHz)
{
    switch (Kind)
    {
        case GEN5_CLOCK_PANEL:      return { 3, 118, 28, 112, 2, 8, 14 };
        case GEN5_CLOCK_PANEL_DUAL: return { 3, 127, 14, 56, 2, 8, 7 };
        default:                    return { 5, 127, 5, 80, 1, 8, TargetKHz < 225000 ? 10u : 5u };
    }
}

// A small N makes the clock exact, and the chip prefers large values of the others.
inline BOOLEAN Gen5FindPll(GEN5_CLOCK Kind, ULONG TargetKHz, GEN3_PLL* Best)
{
    const GEN5_PLL_LIMITS l = Gen5PllLimits(Kind, TargetKHz);
    *Best = {};
    ULONG BestError = (TargetKHz >> 8) + (TargetKHz >> 9), NMax = l.NMax;
    BOOLEAN Found = FALSE;
    for (ULONG N = 1; N <= NMax; ++N)
        for (ULONG M1 = 22; M1 >= 12; --M1)
            for (ULONG M2 = 9; M2 >= 5; --M2)
            {
                const ULONG M = 5 * (M1 + 2) + (M2 + 2), Vco = Gen3PllVco(FALSE, GEN5_REFCLK_KHZ, N, M1, M2);
                if (M < 79 || M > l.MMax || Vco < 1760000 || Vco > 3510000) continue;
                for (ULONG P1 = l.P1Max; P1 >= l.P1Min; --P1)
                {
                    const ULONG P = P1 * l.P2, Dot = Vco / P;
                    if (P < l.PMin || P > l.PMax || Dot < 25000 || Dot > 350000) continue;
                    const ULONG Error = Dot > TargetKHz ? Dot - TargetKHz : TargetKHz - Dot;
                    if (Error >= BestError) continue;
                    BestError = Error;
                    *Best = { N, M1, M2, P1, l.P2, Vco, Dot };
                    NMax = N;
                    Found = TRUE;
                }
            }
    return Found;
}

// For FP0 and FP1. A small feedback divider needs another current.
inline ULONG Gen5PllDivisors(GEN5_CLOCK Kind, const GEN3_PLL& p)
{
    const ULONG M = 5 * (p.M1 + 2) + (p.M2 + 2), Factor = Kind == GEN5_CLOCK_PANEL_DUAL ? 25 : 21;
    return Gen3PllDivisors(FALSE, p) | (M < Factor * p.N ? 3u << 22 : 0);
}

// The link between processor and chipset. It has a clock of its own, and M / N tells the other side how
// much of it is picture.
struct GEN5_LINK
{
    ULONG Lanes, Bits; // For a pixel
    ULONG DataM, DataN, LinkM, LinkN;
};

inline ULONG Gen5LaneClock(ULONG FdiPll)
{
    return FdiPll & 0xFF ? ((FdiPll & 0xFF) + 2) * 10000 : 270000; // The usual one if the BIOS says nothing
}

inline void Gen5Reduce(ULONG* M, ULONG* N)
{
    while (*M > 0xFFFFFF || *N > 0xFFFFFF)
    {
        *M >>= 1;
        *N >>= 1;
    }
}

// FALSE if four lanes are not enough. A picture that needs too much goes with fewer colors.
inline BOOLEAN Gen5FindLink(ULONG ClockKHz, ULONG Bits, ULONG LaneKHz, GEN5_LINK* l)
{
    *l = {};
    for (; Bits >= 18; Bits -= 6)
    {
        // 5 % more for its own needs
        const ULONG Need = ClockKHz * Bits / 20 * 21, Lane = LaneKHz * 8, Lanes = (Need + Lane - 1) / Lane;
        if (Lanes > 4) continue;
        l->Lanes = Lanes;
        l->Bits = Bits;
        l->DataM = ClockKHz * Bits;
        l->DataN = LaneKHz * Lanes * 8;
        l->LinkM = ClockKHz;
        l->LinkN = LaneKHz;
        Gen5Reduce(&l->DataM, &l->DataN);
        Gen5Reduce(&l->LinkM, &l->LinkN);
        l->DataM |= 63u << 25; // Packets of 64
        return Lanes != 0;
    }
    return FALSE;
}

// The fitter puts the picture into a window of the screen, and scales it if they differ in size.
struct GEN5_FIT
{
    BOOLEAN On;
    ULONG   Pos, Size;
};

inline GEN5_FIT Gen5Window(ULONG X, ULONG Y, ULONG Width, ULONG Height)
{
    return { TRUE, X << 16 | Y, Width << 16 | Height };
}

// A picture on a panel, as IGFX_SCALE_* says
inline GEN5_FIT Gen5FitPanel(ULONG Width, ULONG Height, ULONG PanelWidth, ULONG PanelHeight, ULONG Scaling)
{
    if (Width == PanelWidth && Height == PanelHeight) return {};
    if (Scaling == IGFX_SCALE_STRETCH) return Gen5Window(0, 0, PanelWidth, PanelHeight);
    if (Scaling == IGFX_SCALE_CENTER) return Gen5Window((PanelWidth - Width + 1) / 2, (PanelHeight - Height + 1) / 2, Width, Height);
    const ULONG Wide = PanelWidth * Height, High = Width * PanelHeight;
    if (Wide > High) // Bars at the sides
    {
        ULONG w = High / Height;
        w += w & 1;
        return Gen5Window((PanelWidth - w + 1) / 2, 0, w, PanelHeight);
    }
    if (Wide < High) // Bars above and below
    {
        ULONG h = Wide / Width;
        h += h & 1;
        return Gen5Window(0, (PanelHeight - h + 1) / 2, PanelWidth, h);
    }
    return Gen5Window(0, 0, PanelWidth, PanelHeight);
}

// FIFO levels in lines of 64 bytes: what a pipe shows while memory takes its time to answer. Each pipe
// has a FIFO of its own, with 128 lines for the plane and 32 for the pointer.
inline ULONG Gen5Lines(ULONG Bytes, ULONG Fifo, ULONG Width, ULONG Max)
{
    if (Width * 8 < Fifo * 64) Bytes += Fifo * 64 - Width * 8; // Short lines ask the page table more often
    const ULONG Level = (Bytes + 63) / 64 + 2;
    return Level > Max ? Max : Level;
}

inline ULONG Gen5PlaneLevel(ULONG ClockKHz, ULONG Width, ULONG Bytes)
{
    return Gen5Lines(ClockKHz * Bytes / 1000 * 700 / 1000, 128, Width, 64);
}

inline ULONG Gen5PointerLevel(ULONG ClockKHz, ULONG Width, ULONG HTotal)
{
    ULONG LineTime = HTotal * 1000 / ClockKHz; // Microseconds
    if (!LineTime) LineTime = 1;
    return Gen5Lines((1300 / LineTime + 1000) / 1000 * 64 * 4, 32, Width, 16);
}
