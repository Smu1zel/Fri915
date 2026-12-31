// MS-PL. Display clocks, laptop panel scaling and FIFO levels of Gen 3. No hardware access
// and no floating point, so tests/timing-test.cpp can check every chip on the build PC.
// The limits and formulas are those of intel_display.c and intel_lvds.c of Linux 2.6.39,
// which have this license:
//
// Copyright (c) 2006-2007 Intel Corporation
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
#pragma once

#define GEN3_REFCLK_KHZ 96000u
#define GEN3_SSC_REFCLK_KHZ 100000u // Spread spectrum input that many panels use

struct GEN3_PLL
{
    ULONG N, M1, M2, P1, P2;
    ULONG VcoKHz, DotKHz;
};

struct GEN3_PLL_LIMITS
{
    BOOLEAN Pineview;
    ULONG VcoMin, VcoMax, NMin, NMax, MMin, MMax, M1Min, M1Max, M2Min, M2Max, PMin, PMax, P2;
};

// Pineview has another PLL: one feedback divider and N as a power of two.
inline ULONG Gen3PllVco(BOOLEAN Pineview, ULONG RefKHz, ULONG N, ULONG M1, ULONG M2)
{
    const ULONG M = Pineview ? M2 + 2 : 5 * (M1 + 2) + (M2 + 2);
    const ULONG Divisor = Pineview ? N : N + 2;
    return Divisor ? RefKHz * M / Divisor : 0; // At most 100 MHz * 257
}

inline GEN3_PLL_LIMITS Gen3PllLimits(BOOLEAN Pineview, BOOLEAN Lvds, BOOLEAN DualChannel, ULONG TargetKHz)
{
    GEN3_PLL_LIMITS l = {};
    l.Pineview = Pineview;
    if (Pineview)
    {
        l.VcoMin = 1700000; l.VcoMax = 3500000;
        l.NMin = 3;   l.NMax = 6;
        l.MMin = 2;   l.MMax = 256;
        l.M2Min = 0;  l.M2Max = 254; // M1 is always zero
    }
    else
    {
        l.VcoMin = 1400000; l.VcoMax = 2800000;
        l.NMin = 1;   l.NMax = 6;
        l.MMin = 70;  l.MMax = 120;
        l.M1Min = 10; l.M1Max = 22;
        l.M2Min = 5;  l.M2Max = 9;
    }
    if (Lvds)
    {
        l.PMin = 7;
        l.PMax = Pineview ? 112 : 98;
        l.P2 = DualChannel && !Pineview ? 7 : 14;
    }
    else
    {
        l.PMin = 5;
        l.PMax = 80;
        l.P2 = TargetKHz < 200000 ? 10 : 5;
    }
    return l;
}

inline BOOLEAN Gen3FindPll(const GEN3_PLL_LIMITS& l, ULONG TargetKHz, GEN3_PLL* Best)
{
    *Best = {};
    if (TargetKHz < 20000 || TargetKHz > 400000) return FALSE;
    ULONG BestError = 0xFFFFFFFFu;
    for (ULONG N = l.NMin; N <= l.NMax; ++N)
        for (ULONG M1 = l.M1Min; M1 <= l.M1Max; ++M1)
            for (ULONG M2 = l.M2Min; M2 <= l.M2Max; ++M2)
            {
                if (!l.Pineview && M2 >= M1) continue;
                const ULONG M = l.Pineview ? M2 + 2 : 5 * (M1 + 2) + (M2 + 2);
                const ULONG Vco = Gen3PllVco(l.Pineview, GEN3_REFCLK_KHZ, N, M1, M2);
                if (M < l.MMin || M > l.MMax || Vco < l.VcoMin || Vco > l.VcoMax) continue;
                for (ULONG P1 = 1; P1 <= 8; ++P1)
                {
                    const ULONG P = P1 * l.P2, Dot = Vco / P;
                    if (P < l.PMin || P > l.PMax || Dot < 20000 || Dot > 400000) continue;
                    const ULONG Error = Dot > TargetKHz ? Dot - TargetKHz : TargetKHz - Dot;
                    if (Error >= BestError) continue;
                    BestError = Error;
                    *Best = { N, M1, M2, P1, l.P2, Vco, Dot };
                }
            }
    return BestError != 0xFFFFFFFFu;
}

// A TV encoder on the SDVO link sends its own clock, and the PLL has to repeat it as it is.
inline GEN3_PLL Gen3TvInputPll(ULONG ClockKHz)
{
    const ULONG Fast = ClockKHz >= 140500; // To stay in the range of the VCO
    const GEN3_PLL p = { Fast ? 6u : 3u, Fast ? 12u : 16u, 8, Fast ? 1u : 2u, 10, ClockKHz * (Fast ? 10 : 20), ClockKHz };
    return p;
}

inline ULONG Gen3PllDivisors(BOOLEAN Pineview, const GEN3_PLL& p)
{
    return (Pineview ? 1u << p.N : p.N) << 16 | p.M1 << 8 | p.M2;
}

inline ULONG Gen3LowestBit(ULONG v) // Counted from 1, zero if there is none
{
    ULONG n = 0;
    if (v) for (n = 1; !(v & 1); v >>= 1) ++n;
    return n;
}

// Dot clock of a PLL that the BIOS has set up for a panel, zero if that makes no sense.
inline ULONG Gen3PanelClock(BOOLEAN Pineview, ULONG Dpll, ULONG Fp, ULONG RefKHz)
{
    const ULONG P1 = Gen3LowestBit(Dpll >> (Pineview ? 15 : 16) & (Pineview ? 0x1FFu : 0xFFu));
    const ULONG P2 = Dpll & (1u << 24) ? 7 : 14;
    ULONG N = Fp >> 16 & 0x3F;
    if (Pineview)
    {
        N = Gen3LowestBit(Fp >> 16 & 0xFF);
        if (N) --N;
    }
    if (!P1 || (Pineview && !N)) return 0;
    return Gen3PllVco(Pineview, RefKHz, N, Fp >> 8 & 0x3F, Pineview ? Fp & 0xFF : Fp & 0x3F) / (P1 * P2);
}

// What the pipe sends. Blanking starts after the picture and its borders.
struct GEN3_PIPE_TIMING
{
    ULONG HActive, HBlankStart, HBlankEnd, HSyncStart, HSyncEnd, HTotal;
    ULONG VActive, VBlankStart, VBlankEnd, VSyncStart, VSyncEnd, VTotal;
    BOOLEAN Interlaced;
};

struct GEN3_PANEL_FIT
{
    ULONG Control, Ratios; // Of the panel fitter, zero if it is off
    BOOLEAN Border;
};

inline GEN3_PIPE_TIMING Gen3PipeTiming(const INTEL_DISPLAY_TIMING& t)
{
    // An interlaced pipe adds half a line to each of its two fields by itself.
    const ULONG Halves = t.Interlaced ? 1 : 0;
    return { t.HActive, t.HActive + t.Right, t.HTotal - t.Left, t.HSyncStart, t.HSyncEnd, t.HTotal,
             t.VActive, t.VActive + t.Bottom, t.VTotal - t.Top - Halves, t.VSyncStart, t.VSyncEnd, t.VTotal - Halves, t.Interlaced };
}

// How many of these lines the pipe sends before the picture begins again at the top. Its line counter and
// its vertical blank interrupt follow the fields.
inline ULONG Gen3FieldLines(const GEN3_PIPE_TIMING& t, ULONG Lines)
{
    return t.Interlaced ? Lines / 2 : Lines;
}

// As the monitor sees it. The borders are part of its picture.
inline INTEL_DISPLAY_TIMING Gen3WholeTiming(INTEL_DISPLAY_TIMING t)
{
    t.HActive += t.Left + t.Right;
    t.HSyncStart += t.Left;
    t.HSyncEnd += t.Left;
    t.VActive += t.Top + t.Bottom;
    t.VSyncStart += t.Top;
    t.VSyncEnd += t.Top;
    t.Left = t.Right = t.Top = t.Bottom = 0;
    return t;
}

inline void Gen3Center(ULONG Size, BOOLEAN Even, ULONG* Active, ULONG* BlankStart, ULONG* BlankEnd,
                       ULONG* SyncStart, ULONG* SyncEnd)
{
    const ULONG Sync = *SyncEnd - *SyncStart, Blank = *BlankEnd - *BlankStart;
    ULONG Border = (*Active - Size + 1) / 2;
    if (Even) Border += Border & 1;
    *Active = Size;
    *BlankStart = Size + Border;
    *BlankEnd = *BlankStart + Blank;
    *SyncStart = *BlankStart + (Blank - Sync + 1) / 2;
    *SyncEnd = *SyncStart + Sync;
}

// Pixel by pixel in the middle of the panel. The pipe adds the borders, and the fitter stays off.
inline GEN3_PANEL_FIT Gen3CenterOnPanel(ULONG Width, ULONG Height, GEN3_PIPE_TIMING* t)
{
    if (Width != t->HActive) Gen3Center(Width, TRUE, &t->HActive, &t->HBlankStart, &t->HBlankEnd, &t->HSyncStart, &t->HSyncEnd);
    if (Height != t->VActive) Gen3Center(Height, FALSE, &t->VActive, &t->VBlankStart, &t->VBlankEnd, &t->VSyncStart, &t->VSyncEnd);
    return { 0, 0, TRUE };
}

// A panel always gets its own timing. The fitter enlarges smaller pictures as IGFX_SCALE_* says.
inline GEN3_PANEL_FIT Gen3FitPanel(ULONG Width, ULONG Height, ULONG Scaling, GEN3_PIPE_TIMING* t)
{
    const ULONG Bilinear = 1u << 31 | 1u << 10 | 1u << 6;
    GEN3_PANEL_FIT f = {};
    if (Width == t->HActive && Height == t->VActive) return f;
    if (Scaling == IGFX_SCALE_CENTER) return Gen3CenterOnPanel(Width, Height, t);
    const ULONG Wide = t->HActive * Height, High = Width * t->VActive;
    const ULONG FitWidth = High / Height & ~1u, FitHeight = Wide / Width;
    // Bars of a few pixels are not worth it, and rounding could push them past the end of a line.
    if (Scaling == IGFX_SCALE_STRETCH || Wide == High || (Wide > High ? t->HActive - FitWidth : t->VActive - FitHeight) <= 8)
    {
        f.Control = Bilinear | 1u << 9 | 1u << 5; // Both directions by themselves
        return f;
    }
    ULONG Ratio = 0;
    f.Border = TRUE;
    if (Wide > High) // Bars at the sides
    {
        if (Height != t->VActive) Ratio = Height * 4096 / t->VActive;
        Gen3Center(FitWidth, TRUE, &t->HActive, &t->HBlankStart, &t->HBlankEnd, &t->HSyncStart, &t->HSyncEnd);
    }
    else // Bars above and below
    {
        if (Width != t->HActive) Ratio = Width * 4096 / t->HActive;
        Gen3Center(FitHeight, FALSE, &t->VActive, &t->VBlankStart, &t->VBlankEnd, &t->VSyncStart, &t->VSyncEnd);
    }
    if (Ratio)
    {
        f.Control = Bilinear;
        f.Ratios = Ratio << 20 | Ratio << 4;
    }
    return f;
}

// Where a smaller picture lies on a screen whose timing never changes, as IGFX_SCALE_* says
struct GEN3_PLACE
{
    ULONG X, Y, Width, Height;
};

inline GEN3_PLACE Gen3PlacePicture(ULONG Width, ULONG Height, ULONG ScreenWidth, ULONG ScreenHeight, ULONG Scaling)
{
    GEN3_PLACE p = { 0, 0, ScreenWidth, ScreenHeight };
    if (Scaling == IGFX_SCALE_STRETCH) return p;
    if (Scaling == IGFX_SCALE_CENTER) return { (ScreenWidth - Width) / 2, (ScreenHeight - Height) / 2, Width, Height };
    const ULONG Wide = ScreenWidth * Height, High = Width * ScreenHeight;
    if (Wide > High) p.Width = High / Height & ~1u;
    else p.Height = Wide / Width & ~1u;
    if (ScreenWidth - p.Width + ScreenHeight - p.Height <= 8)
    {
        p.Width = ScreenWidth;
        p.Height = ScreenHeight;
    }
    p.X = (ScreenWidth - p.Width) / 2;
    p.Y = (ScreenHeight - p.Height) / 2;
    return p;
}

// A position in the picture, on the screen
inline LONG Gen3PlacePoint(LONG At, ULONG From, ULONG To, ULONG Start)
{
    const LONGLONG Product = (LONGLONG)At * To;
    return (LONG)Start + (LONG)((Product < 0 ? Product - (LONG)From + 1 : Product) / (LONG)From);
}

// Entries of 64 bytes left in a display FIFO when it asks for more. Memory may take 5 us.
inline ULONG Gen3FifoLevel(ULONG Entries, ULONG ClockKHz, ULONG BytesPerPixel)
{
    const ULONG Needed = (ClockKHz / 1000 * BytesPerPixel * 5 + 63) / 64 + 2;
    if (Entries <= Needed) return 1;
    return Entries - Needed > 0x3F ? 0x3F : Entries - Needed;
}

// Low half: plane A, high half: plane B, both with bursts of 8. A clock of 0 is a plane that is off.
inline ULONG Gen3FifoLevels(ULONG Dsparb, ULONG ClockA, ULONG BytesA, ULONG ClockB, ULONG BytesB)
{
    const ULONG A = Dsparb & 0x7F, C = Dsparb >> 7 & 0x7F;
    const ULONG B = C > A ? C - A : 0;
    return 1u << 24 | 1u << 8 | Gen3FifoLevel(B, ClockB, BytesB) << 16 | Gen3FifoLevel(A, ClockA, BytesA);
}

// The same for the 945GM while memory sleeps, with the whole FIFO for one plane. Memory needs up to
// 6 us to wake up, and a line of any picture takes longer than that. Zero if a line does not fit.
inline ULONG Gen3SleepLevel(ULONG Width, ULONG BytesPerPixel)
{
    const ULONG Entries = 127, Needed = (Width * BytesPerPixel + 63) / 64;
    return Needed < Entries ? Entries - Needed : 0;
}

// Pineview has 512 entries, and 64 for the pointer. FALSE if either could run empty.
inline BOOLEAN Gen3PineviewSleepLevels(ULONG ClockKHz, ULONG BytesPerPixel, ULONG* Plane, ULONG* Pointer)
{
    const ULONG Picture = (ClockKHz / 100 * BytesPerPixel * 72 / 100 + 63) / 64 + 10; // 7.2 us
    const ULONG Cursor = (ClockKHz / 100 * 4 * 72 / 100 + 63) / 64 + 10;
    if (Picture >= 512 || Cursor >= 64) return FALSE;
    *Plane = 512 - Picture;
    *Pointer = 64 - Cursor;
    return TRUE;
}
