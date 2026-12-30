// MS-PL. Panel scaling, multipliers and backlight levels of Gen 4. No hardware access and no
// floating point, so tests/gen4-test.cpp can check them on the build PC. The PLL is the one of
// the 945, see ../gen3/gen3_timing.hxx.
// The formulas are those of intel_lvds.c and intel_panel.c of Linux 2.6.39, which have this license:
//
// Copyright (c) 2006-2010 Intel Corporation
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
#pragma once

// DPLL_MD: the encoder on the SDVO link gets each pixel this many times.
inline ULONG Gen4PixelMultiplier(ULONG Multiplier)
{
    return (Multiplier - 1) << 8;
}

// The fitter finds the ratio by itself and adds the bars, so the pipe always keeps the timing of
// the panel. Zero if the picture has the size of the panel.
inline ULONG Gen4FitPanel(ULONG Width, ULONG Height, ULONG PanelWidth, ULONG PanelHeight, BOOLEAN PipeB)
{
    if (Width == PanelWidth && Height == PanelHeight) return 0;
    const ULONG On = 1u << 31 | (PipeB ? 1u << 29 : 0);
    const ULONG Wide = PanelWidth * Height, High = Width * PanelHeight;
    if (Wide > High) return On | 2u << 26; // Bars at the sides
    if (Wide < High) return On | 3u << 26; // Bars above and below
    return On;                             // The same shape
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
