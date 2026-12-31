// Checks kmd/hw/gen3/gen3_timing.hxx on the build PC: the clock of every mode on every chip, panel
// scaling (also that of kmd/hw/gen4/gen4_timing.hxx), and the FIFO levels.
// cl /nologo /W4 /O2 /EHsc timing-test.cpp
#include <windows.h>
#include <math.h>
#include <stdio.h>
struct INTEL_DISPLAY_TIMING
{
    ULONG PixelClockKHz, HActive, HSyncStart, HSyncEnd, HTotal, VActive, VSyncStart, VSyncEnd, VTotal;
    USHORT Left, Right, Top, Bottom;
    BOOLEAN Interlaced;
};
#include "../common/igfx_shared.h"
#include "../kmd/hw/gen4/gen4_timing.hxx"
#include "../kmd/hw/gen3/gen3_dimming.hxx"

static int checks, failures;
static void Check(bool ok, const char* what, ULONG a, ULONG b, ULONG c)
{
    ++checks;
    if (!ok && ++failures <= 20) printf("FAIL %s: %lu %lu %lu\n", what, a, b, c);
}

// The chip's own view: decode the registers again, with formulas written down separately.
static double Dot(bool pineview, bool lvds, ULONG dpll, ULONG fp)
{
    ULONG n = fp >> 16 & 0xff, m1 = fp >> 8 & 0x3f, m2 = fp & 0xff, p1 = 0;
    const ULONG bits = pineview ? dpll >> 15 & 0x1ff : dpll >> 16 & 0xff;
    for (ULONG i = 0; i < 9; ++i) if (bits & 1u << i) { p1 = i + 1; break; }
    const ULONG p2 = lvds ? (dpll >> 24 & 1 ? 7 : 14) : (dpll >> 24 & 1 ? 5 : 10);
    if (!p1) return 0;
    if (pineview)
    {
        ULONG shift = 0;
        while (shift < 8 && !(n >> shift & 1)) ++shift;
        return 96000.0 * (m2 + 2) / shift / (p1 * p2);
    }
    return 96000.0 * (5 * (m1 + 2) + m2 + 2) / (n + 2) / (p1 * p2);
}

int main()
{
    // Two fields of 1080i, which CEA-861 describes with 2 lines before the sync, 5 of sync, and 562.5 altogether
    const INTEL_DISPLAY_TIMING Fields = { 74250, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125, 0, 0, 0, 0, TRUE };
    const GEN3_PIPE_TIMING Two = Gen3PipeTiming(Fields);
    Check(Two.VTotal == 1124 && Two.VBlankEnd == 1124 && Two.VSyncStart == 1084 && Gen3FieldLines(Two, Two.VBlankStart) == 540, "two fields", Two.VTotal, Two.VBlankEnd, Two.VBlankStart);
    // The sync of a field starts 88 pixels after the picture, and that of the other field 1100 pixels later or earlier.
    Check(Gen4SyncShift(Two, FALSE) == 2008 - 1100 && Gen4SyncShift(Two, TRUE) == 1099, "second field", Gen4SyncShift(Two, FALSE), Gen4SyncShift(Two, TRUE), 0);
    INTEL_DISPLAY_TIMING Whole = Fields;
    Whole.Interlaced = FALSE;
    const GEN3_PIPE_TIMING One = Gen3PipeTiming(Whole);
    Check(One.VTotal == 1125 && One.VBlankEnd == 1125 && Gen3FieldLines(One, 1080) == 1080 && !Gen4SyncShift(One, FALSE) && !Gen4SyncShift(One, TRUE), "one field", One.VTotal, One.VBlankEnd, 0);

    for (int pineview = 0; pineview < 2; ++pineview)
        for (int kind = 0; kind < 3; ++kind) // DAC or SDVO, panel, panel with two channels
            for (ULONG khz = 25000; khz <= 210000; khz += 250)
            {
                if (kind == 1 && khz > 112000) continue;
                if (kind == 2 && (khz < 80000 || pineview)) continue;
                const GEN3_PLL_LIMITS l = Gen3PllLimits((BOOLEAN)pineview, kind != 0, kind == 2, khz);
                GEN3_PLL p;
                if (!Gen3FindPll(l, khz, &p)) { Check(false, "no clock", pineview, kind, khz); continue; }
                Check(p.VcoKHz >= l.VcoMin && p.VcoKHz <= l.VcoMax, "VCO", p.VcoKHz, kind, khz);
                Check(p.P1 * p.P2 >= l.PMin && p.P1 * p.P2 <= l.PMax && p.P1 >= 1 && p.P1 <= 8, "P", p.P1, p.P2, khz);
                const ULONG fp = Gen3PllDivisors((BOOLEAN)pineview, p);
                const ULONG dpll = 1u << (p.P1 - 1) << (pineview ? 15 : 16) | (p.P2 == 5 || p.P2 == 7 ? 1u << 24 : 0);
                const double got = Dot(pineview != 0, kind != 0, dpll, fp);
                Check(fabs(got - khz) <= khz * 0.0125, "clock off", khz, (ULONG)got, pineview * 10 + kind);
                if (pineview) Check((fp >> 16 & 0xff) >= 8 && !(fp >> 8 & 0xff), "Pineview divisors", fp, khz, 0);
                if (kind) Check(labs((long)Gen3PanelClock((BOOLEAN)pineview, dpll, fp, 96000) - (long)p.DotKHz) <= 1,
                                "read back", khz, p.DotKHz, Gen3PanelClock((BOOLEAN)pineview, dpll, fp, 96000));
            }
    GEN3_PLL none;
    Check(!Gen3FindPll(Gen3PllLimits(FALSE, FALSE, FALSE, 1000), 1000, &none), "too slow a clock", 0, 0, 0);
    Check(Gen3PanelClock(TRUE, 0, 0, 96000) == 0 && Gen3PanelClock(FALSE, 0, 0, 96000) == 0, "empty registers", 0, 0, 0);

    static const INTEL_DISPLAY_TIMING panels[] = {
        { 45000, 1024, 1072, 1104, 1200, 600, 603, 609, 625 },  // Netbook
        { 33300, 800, 840, 968, 1056, 480, 490, 492, 525 },
        { 65000, 1024, 1048, 1184, 1344, 768, 771, 777, 806 },
        { 71000, 1280, 1328, 1360, 1440, 800, 803, 809, 823 },
        { 76000, 1366, 1414, 1446, 1610, 768, 771, 776, 788 },
        { 162000, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250 },
    };
    static const ULONG modes[][2] = { {640,480}, {800,600}, {1024,768}, {1280,720}, {1280,768}, {1280,800}, {1024,600}, {1600,1200} };
    for (const auto& panel : panels)
        for (const auto& m : modes)
        {
            if (m[0] > panel.HActive || m[1] > panel.VActive) continue;
            GEN3_PIPE_TIMING t = Gen3PipeTiming(panel);
            const GEN3_PANEL_FIT f = Gen3FitPanel(m[0], m[1], IGFX_SCALE_ASPECT, &t);
            Check(t.HTotal == panel.HTotal && t.VTotal == panel.VTotal, "totals change", m[0], m[1], panel.HActive);
            Check(t.HActive <= t.HBlankStart && t.HBlankStart <= t.HSyncStart && t.HSyncStart < t.HSyncEnd &&
                  t.HSyncEnd <= t.HBlankEnd && t.HBlankEnd <= t.HTotal, "horizontal order", m[0], m[1], panel.HActive);
            Check(t.VActive <= t.VBlankStart && t.VBlankStart <= t.VSyncStart && t.VSyncStart < t.VSyncEnd &&
                  t.VSyncEnd <= t.VBlankEnd && t.VBlankEnd <= t.VTotal, "vertical order", m[0], m[1], panel.HActive);
            const bool native = m[0] == panel.HActive && m[1] == panel.VActive;
            Check(native ? !f.Control && !f.Border : f.Control || f.Border, "fitter", m[0], m[1], panel.HActive);
            const double want = (double)m[0] / m[1], got = (double)t.HActive / t.VActive;
            Check(fabs(got / want - 1) < 0.02, "shape of the picture", m[0], m[1], panel.HActive);
            Check(t.HActive == panel.HActive || t.VActive == panel.VActive, "fills one direction", m[0], m[1], panel.HActive);
            Check((f.Ratios >> 20) < 4096 && !(f.Ratios & 0xf000f) && (f.Ratios >> 20) == (f.Ratios >> 4 & 0xfff),
                  "ratios", f.Ratios, m[0], m[1]);

            GEN3_PIPE_TIMING s = Gen3PipeTiming(panel);
            const GEN3_PANEL_FIT full = Gen3FitPanel(m[0], m[1], IGFX_SCALE_STRETCH, &s);
            Check(s.HActive == panel.HActive && s.VActive == panel.VActive && !full.Border && !full.Ratios && (full.Control >> 31) == (native ? 0u : 1u),
                  "fills the panel", m[0], m[1], panel.HActive);
            for (int four = 0; four < 2; ++four)
            {
                GEN3_PIPE_TIMING c = Gen3PipeTiming(panel);
                const GEN3_PANEL_FIT middle = four ? Gen4FitPanel(m[0], m[1], IGFX_SCALE_CENTER, FALSE, &c) : Gen3FitPanel(m[0], m[1], IGFX_SCALE_CENTER, &c);
                Check(!middle.Control && !middle.Ratios && (middle.Border != 0) == !native && c.HActive == m[0] && c.VActive == m[1], "original size", m[0], m[1], panel.HActive);
                Check(c.HTotal == panel.HTotal && c.VTotal == panel.VTotal && c.HBlankEnd <= c.HTotal && c.VBlankEnd <= c.VTotal &&
                      c.HBlankStart <= c.HSyncStart && c.HSyncEnd <= c.HBlankEnd && c.VBlankStart <= c.VSyncStart && c.VSyncEnd <= c.VBlankEnd &&
                      c.HSyncEnd - c.HSyncStart == panel.HSyncEnd - panel.HSyncStart && c.VSyncEnd - c.VSyncStart == panel.VSyncEnd - panel.VSyncStart,
                      "order around a centered picture", m[0], m[1], panel.HActive);
                // Everything outside of blanking has to have the size of the panel.
                Check(c.HTotal - c.HBlankEnd + c.HBlankStart == panel.HActive && c.VTotal - c.VBlankEnd + c.VBlankStart == panel.VActive &&
                      labs((long)(c.HBlankStart - c.HActive) - (long)(c.HTotal - c.HBlankEnd)) <= 3 &&
                      labs((long)(c.VBlankStart - c.VActive) - (long)(c.VTotal - c.VBlankEnd)) <= 1, "borders on both sides", m[0], m[1], panel.HActive);
            }
        }

    for (const auto& s : modes)
        for (const auto& m : modes)
        {
            if (m[0] > s[0] || m[1] > s[1]) continue;
            const GEN3_PLACE p = Gen3PlacePicture(m[0], m[1], s[0], s[1], IGFX_SCALE_ASPECT);
            const GEN3_PLACE full = Gen3PlacePicture(m[0], m[1], s[0], s[1], IGFX_SCALE_STRETCH), c = Gen3PlacePicture(m[0], m[1], s[0], s[1], IGFX_SCALE_CENTER);
            Check(!full.X && !full.Y && full.Width == s[0] && full.Height == s[1], "whole screen", m[0], m[1], s[0]);
            Check(c.Width == m[0] && c.Height == m[1] && c.X == (s[0] - m[0]) / 2 && c.Y == (s[1] - m[1]) / 2, "original size on the screen", m[0], m[1], s[0]);
            Check(p.Width == s[0] || p.Height == s[1], "fills one direction of the screen", m[0], m[1], s[0]);
            Check(p.X + p.Width <= s[0] && p.Y + p.Height <= s[1] && s[0] - p.Width - 2 * p.X <= 1 && s[1] - p.Height - 2 * p.Y <= 1,
                  "in the middle of the screen", m[0], m[1], s[0]);
            Check(fabs((double)m[0] / m[1] * p.Height / p.Width - 1) < 0.02, "shape on the screen", m[0], m[1], s[0]);
            Check(Gen3PlacePoint(0, m[0], p.Width, p.X) == (LONG)p.X && Gen3PlacePoint((LONG)m[0], m[0], p.Width, p.X) == (LONG)(p.X + p.Width),
                  "ends of the picture", m[0], m[1], s[0]);
            for (LONG x = -100; x < (LONG)m[0] + 100; ++x)
                Check(Gen3PlacePoint(x, m[0], p.Width, p.X) == (LONG)p.X + (LONG)floor((double)x * p.Width / m[0] + 1e-9), "points", x, m[0], p.Width);
        }

    for (ULONG split = 0; split <= 127; ++split)
        for (ULONG khz = 25000; khz <= 210000; khz += 5000)
            for (ULONG bytes = 2; bytes <= 4; bytes += 2)
            {
                const ULONG v = Gen3FifoLevels(127u << 7 | split, khz, bytes, 0, 0), a = v & 0x3f, b = v >> 16 & 0x3f;
                Check(a >= 1 && b >= 1 && (v & ~0x3f003fu) == 0x01000100, "FIFO register", v, split, khz);
                Check(a == 1 || (split - a) * 64.0 >= khz / 1000 * bytes * 5.0, "FIFO too late", split, khz, a);
                const ULONG w = Gen3FifoLevels(127u << 7 | split, 0, 0, khz, bytes), d = w >> 16 & 0x3f;
                Check((w & 0x3f) >= 1 && d >= 1 && (w & ~0x3f003fu) == 0x01000100, "FIFO register", w, split, khz);
                Check(d == 1 || (127 - split - d) * 64.0 >= khz / 1000 * bytes * 5.0, "FIFO of plane B too late", split, khz, d);
            }

    // Memory sleeps: what the FIFO has left must last until it is awake.
    for (ULONG width = 640; width <= 2048; width += 8)
        for (ULONG bytes = 2; bytes <= 4; bytes += 2)
        {
            const ULONG level = Gen3SleepLevel(width, bytes);
            Check(level < 127 && (!level || (127 - level) * 64 >= width * bytes), "945GM sleep", width, bytes, level);
            Check(level || width * bytes > 126 * 64, "945GM sleeps when it can", width, bytes, level);
        }
    for (ULONG khz = 25000; khz <= 210000; khz += 250)
        for (ULONG bytes = 2; bytes <= 4; bytes += 2)
        {
            ULONG plane = 0, pointer = 0;
            const BOOLEAN can = Gen3PineviewSleepLevels(khz, bytes, &plane, &pointer);
            Check(can ? plane && plane < 512 && pointer && pointer < 64 : !plane && !pointer, "Pineview sleep levels", khz, plane, pointer);
            if (can) Check((512 - plane) * 64.0 / (khz / 1000.0 * bytes) >= 7.15 && (64 - pointer) * 64.0 / (khz / 1000.0 * 4) >= 7.15, "Pineview wakes up in time", khz, plane, pointer);
            Check(can || khz > 110000, "Pineview sleeps when it can", khz, bytes, 0);
        }

    // Dimming
    for (ULONG step = 0; step <= GEN3_DIM_STEPS; ++step)
    {
        const double light = Gen3DimLight(step) / 1000.0, right = pow((255.0 - step) / 255, 2.2);
        Check(fabs(light - right) < 0.002, "light", step, (ULONG)(light * 1000), (ULONG)(right * 1000));
        Check(!step || Gen3DimLight(step) < Gen3DimLight(step - 1), "each step is darker", step, 0, 0);
        const ULONG bend = 255 - step - step / 2;
        ULONG before = 0;
        for (ULONG v = 0; v < 256; ++v)
        {
            const ULONG c = Gen3DimColor(v, step);
            Check(c >= before && c <= 255 && c >= v, "colors in order", step, v, c);
            // What the eye gets, compared with the picture at full light
            const double seen = pow(c / 255.0, 2.2) * light, was = pow(v / 255.0, 2.2);
            if (v <= bend) Check(fabs(pow(seen, 1 / 2.2) - pow(was, 1 / 2.2)) < 0.0035, "same picture", step, v, c);
            before = c;
        }
        Check(Gen3DimColor(0, step) == 0 && Gen3DimColor(255, step) == 255, "ends", step, 0, 0);
        if (!step) for (ULONG v = 0; v < 256; ++v) Check(Gen3DimEntry(v * 0x010101u, 0) == v * 0x010101u, "nothing at step 0", v, 0, 0);
        Check(Gen3DimEntry(0x804020, step) == (Gen3DimColor(0x80, step) << 16 | Gen3DimColor(0x40, step) << 8 | Gen3DimColor(0x20, step)), "entry", step, 0, 0);
    }
    const ULONG pixels = 1280 * 800;
    for (ULONG strength = 0; strength < 3; ++strength)
    {
        const ULONG allowed = pixels / 1000 * g_Gen3DimLimits[strength].Lost, last = g_Gen3DimLimits[strength].Steps;
        ULONG dark[8] = {}, white[8] = {};
        white[7] = pixels;
        ULONG step = 0, ticks = 0;
        for (; ticks < 1000 && step != Gen3DimGoal(dark, pixels, strength, step); ++ticks) step = Gen3DimNext(step, Gen3DimGoal(dark, pixels, strength, step));
        Check(step == last && ticks == last, "dark picture", strength, step, ticks);
        for (ticks = 0; step && ticks < 1000; ++ticks) step = Gen3DimNext(step, Gen3DimGoal(white, pixels, strength, step));
        Check(!step && ticks <= 7, "white picture", strength, step, ticks);
        for (ULONG i = 0; i < 8; ++i)
        {
            ULONG some[8] = {};
            some[i] = allowed + allowed / 4; // Too many to come here, not enough to leave
            const ULONG goal = Gen3DimGoal(some, pixels, strength, 0);
            Check(goal == min((7 - i) * 8, last), "goal below the bright pixels", strength, i, goal);
            Check(Gen3DimGoal(some, pixels, strength, last) == last, "stays at the limit", strength, i, last);
            some[i] = allowed * 2;
            Check(Gen3DimGoal(some, pixels, strength, last) == goal, "goes back", strength, i, goal);
            for (step = 0; step <= last; ++step)
            {
                const ULONG next = Gen3DimNext(step, goal);
                Check(step == goal ? next == goal : step < goal ? next > step && next <= goal : next < step && next >= goal, "towards the goal", step, goal, next);
            }
        }
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
