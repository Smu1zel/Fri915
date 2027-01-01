// MS-PL. Panel scaling, multipliers and backlight levels of Gen 4, and clocks and FIFO levels of
// its 4 series. No hardware access and no floating point, so tests/gen4-test.cpp can check them on
// the build PC. The 965 family has the PLL of the 945, see ../gen3/gen3_timing.hxx.
// The formulas are those of intel_lvds.c, intel_panel.c, and intel_display.c of Linux 2.6.39, and for
// Gen4SleepLevels those of intel_pm.c of Linux 4.14. All of these files have this license:
//
// Copyright (c) 2006-2010, 2012 Intel Corporation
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

// DPLL_MD: the encoder on the SDVO link gets each pixel this many times.
inline ULONG Gen4PixelMultiplier(ULONG Multiplier)
{
    return (Multiplier - 1) << 8;
}

// How many pixels later the vertical sync of the second field comes, so that it lies half a line after that
// of the first one. Zero for a progressive mode.
inline ULONG Gen4SyncShift(const GEN3_PIPE_TIMING& t, BOOLEAN Encoder)
{
    if (!t.Interlaced) return 0;
    if (Encoder) return (t.HTotal - 1) / 2;
    return t.HSyncStart - t.HTotal / 2 + (t.HSyncStart < t.HTotal / 2 ? t.HTotal : 0);
}

#define GEN4_PFIT_ENABLE (1u << 31)
#define GEN4_PFIT_PIPE_B (1u << 29)

// The fitter finds the ratio by itself and adds the bars, so the pipe keeps the timing of the panel. Only
// a picture that is not scaled needs borders of the pipe. The fitter is off for that and for a picture
// with the size of the panel.
inline GEN3_PANEL_FIT Gen4FitPanel(ULONG Width, ULONG Height, ULONG Scaling, BOOLEAN PipeB, GEN3_PIPE_TIMING* t)
{
    GEN3_PANEL_FIT f = {};
    if (Width == t->HActive && Height == t->VActive) return f;
    if (Scaling == IGFX_SCALE_CENTER) return Gen3CenterOnPanel(Width, Height, t);
    f.Control = GEN4_PFIT_ENABLE | (PipeB ? GEN4_PFIT_PIPE_B : 0); // Fills the panel
    const ULONG Wide = t->HActive * Height, High = Width * t->VActive;
    if (Scaling == IGFX_SCALE_STRETCH || Wide == High) return f;
    f.Control |= Wide > High ? 2u << 26 : 3u << 26; // Bars at the sides, or above and below
    return f;
}

// The backlight has a duty cycle in BLC_PWM_CTL. In the combination mode another factor of 8 bits
// comes on top of it, from the configuration space of the graphics.
inline ULONG Gen4LightMax(ULONG Ctl, BOOLEAN Combined)
{
    return (Ctl >> 16) * (Combined ? 0xFFu : 1u);
}

inline ULONG Gen4LightLevel(ULONG Ctl, BOOLEAN Combined, UCHAR Factor)
{
    const ULONG Duty = Ctl & 0xFFFF, Max = Gen4LightMax(Ctl, Combined);
    const ULONG Level = Combined ? (Duty & ~1u) * Factor : Duty;
    return Level > Max ? Max : Level;
}

struct GEN4_LIGHT
{
    ULONG Duty;
    UCHAR Factor; // Only for the combination mode
};

inline GEN4_LIGHT Gen4SplitLight(ULONG Ctl, BOOLEAN Combined, ULONG Level)
{
    const ULONG Max = Gen4LightMax(Ctl, Combined);
    if (Level > Max) Level = Max;
    GEN4_LIGHT l = { Level, 0xFF };
    if (!Combined || !Max) return l;
    l.Factor = (UCHAR)((ULONGLONG)Level * 0xFE / Max + 1);
    l.Duty = Level / l.Factor;
    if (l.Duty > Ctl >> 16) l.Duty = Ctl >> 16; // The factor is rounded
    return l;
}

// The PLL of the 4 series. The formula is that of Gen 3, but its parts have other limits, and they
// depend on what the clock is for.
enum GEN4_CLOCK { GEN4_CLOCK_MONITOR, GEN4_CLOCK_ENCODER, GEN4_CLOCK_PANEL, GEN4_CLOCK_PANEL_DUAL };

struct GEN4_PLL_LIMITS
{
    ULONG DotMin, DotMax, NMax, M1Min, PMin, PMax, P1Min, P1Max, P2;
};

inline GEN4_PLL_LIMITS Gen4PllLimits(GEN4_CLOCK Kind, ULONG TargetKHz)
{
    switch (Kind)
    {
        case GEN4_CLOCK_ENCODER:    return { 25000, 270000, 4, 17, 10, 30, 1, 3, 10 };
        case GEN4_CLOCK_PANEL:      return { 20000, 115000, 3, 17, 28, 112, 2, 8, 14 };
        case GEN4_CLOCK_PANEL_DUAL: return { 80000, 224000, 3, 17, 14, 42, 2, 6, 7 };
        default:                    return { 22000, 400000, 4, 16, 5, 80, 1, 8, TargetKHz < 165000 ? 10u : 5u };
    }
}

// A small N makes the clock exact, and the chip prefers large values of the others.
inline BOOLEAN Gen4FindPll(GEN4_CLOCK Kind, ULONG TargetKHz, GEN3_PLL* Best)
{
    const GEN4_PLL_LIMITS l = Gen4PllLimits(Kind, TargetKHz);
    *Best = {};
    ULONG BestError = (TargetKHz >> 8) + (TargetKHz >> 9), NMax = l.NMax;
    BOOLEAN Found = FALSE;
    for (ULONG N = 1; N <= NMax; ++N)
        for (ULONG M1 = 23; M1 >= l.M1Min; --M1)
            for (ULONG M2 = 11; M2 >= 5; --M2)
            {
                const ULONG M = 5 * (M1 + 2) + (M2 + 2), Vco = Gen3PllVco(FALSE, GEN3_REFCLK_KHZ, N, M1, M2);
                if (M < 104 || M > 138 || Vco < 1750000 || Vco > 3500000) continue;
                for (ULONG P1 = l.P1Max; P1 >= l.P1Min; --P1)
                {
                    const ULONG P = P1 * l.P2, Dot = Vco / P;
                    if (P < l.PMin || P > l.PMax || Dot < l.DotMin || Dot > l.DotMax) continue;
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

// FIFO levels of the 4 series, in lines of 64 bytes: what a pipe shows while memory takes its time to
// answer. A pipe that is off gets GEN4_LEVEL_SPARE.
#define GEN4_LEVEL_SPARE 2u
#define GEN4_LEVEL_LATENCY_NS 5000u

inline ULONG Gen4PlaneLevel(ULONG ClockKHz, ULONG Width, ULONG Bytes)
{
    ULONG Need = ClockKHz * Bytes / 1000 * GEN4_LEVEL_LATENCY_NS / 1000;
    if (Width * 8 < 127 * 64) Need += 127 * 64 - Width * 8; // Short lines ask the page table more often
    const ULONG Level = (Need + 63) / 64 + GEN4_LEVEL_SPARE;
    return Level > 0x3F ? 0x3F : Level;
}

inline ULONG Gen4PointerLevel(ULONG ClockKHz, ULONG Width, ULONG HTotal)
{
    ULONG LineTime = HTotal * 1000 / ClockKHz; // Microseconds
    if (!LineTime) LineTime = 1;
    ULONG Need = (GEN4_LEVEL_LATENCY_NS / LineTime + 1000) / 1000 * 64 * 4;
    if (Width * 8 < 64 * 64) Need += 64 * 64 - Width * 8;
    const ULONG Level = (Need + 63) / 64 + GEN4_LEVEL_SPARE;
    return Level > 32 ? 32 : Level;
}

// The levels while memory sleeps between the lines of the picture. It needs longer to answer then, but a
// single picture has a FIFO of its own for this, with 511 lines. Linux 2.6.39 still allows only 63 of them,
// which is too few for anything above 1024x768, so these are the formulas of a later version. FALSE if the
// levels do not fit. Then memory has to stay awake.
#define GEN4_SLEEP_LATENCY_US 12u
#define GEN4_SLEEP_PLANE_MOST 511u
#define GEN4_SLEEP_POINTER_MOST 63u

// Short lines ask the page table more often, which takes time. In bytes for a FIFO with this many lines.
inline ULONG Gen4ShortLines(ULONG Fifo, ULONG LineBytes) { return LineBytes * 8 < Fifo * 64 ? Fifo * 64 - LineBytes * 8 : 0; }

inline BOOLEAN Gen4SleepLevels(ULONG ClockKHz, ULONG Width, ULONG HTotal, ULONG* Plane, ULONG* Pointer)
{
    *Plane = *Pointer = 0;
    if (!ClockKHz || !HTotal) return FALSE;
    // The chip may count every pixel as 32 bits here, whatever the picture has.
    const ULONG Bytes = 4, Side = 64;
    const ULONG Lines = GEN4_SLEEP_LATENCY_US * ClockKHz / (HTotal * 1000) + 1; // That pass while memory wakes up
    const ULONG Steady = (ClockKHz * Bytes / 100 * GEN4_SLEEP_LATENCY_US + 9) / 10, Whole = Lines * Width * Bytes;
    const ULONG Need = (Steady < Whole ? Steady : Whole) + Gen4ShortLines(GEN4_SLEEP_PLANE_MOST, Width * Bytes);
    const ULONG PointerNeed = Lines * Side * Bytes + Gen4ShortLines(GEN4_SLEEP_POINTER_MOST, Side * Bytes);
    const ULONG PlaneLevel = (Need + 63) / 64 + GEN4_LEVEL_SPARE, PointerLevel = (PointerNeed + 63) / 64 + GEN4_LEVEL_SPARE;
    if (PlaneLevel > GEN4_SLEEP_PLANE_MOST || PointerLevel > GEN4_SLEEP_POINTER_MOST) return FALSE;
    *Plane = PlaneLevel;
    *Pointer = PointerLevel;
    return TRUE;
}
