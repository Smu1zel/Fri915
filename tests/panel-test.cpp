// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Checks panel/timings.h: the formulas against the numbers of VESA, and that everything the size
// and position settings make is a signal that the driver takes.
// cl /nologo /W4 /O2 /EHsc panel-test.cpp
#include <windows.h>
#include <stdio.h>
#include "../panel/timings.h"

static int Checks, Failures;
static void Check(bool Ok, const char* What, double a = 0, double b = 0, double c = 0)
{
    ++Checks;
    if (!Ok && ++Failures <= 30) printf("FAIL %s (%g, %g, %g)\n", What, a, b, c);
}

static void Compare(const char* What, const IGFX_TIMING& t, const IGFX_TIMING& e, int Tolerance = 0)
{
    const bool Same = abs((int)t.ClockKHz - (int)e.ClockKHz) <= Tolerance && !memcmp(&t.HActive, &e.HActive, 16) && t.Flags == e.Flags;
    Check(Same, What, t.ClockKHz, t.HTotal, t.VTotal);
    if (!Same) printf("  %u: %u %u %u %u, %u %u %u %u, flags %u\n", t.ClockKHz, t.HActive, t.HSyncStart, t.HSyncEnd, t.HTotal, t.VActive, t.VSyncStart, t.VSyncEnd, t.VTotal, t.Flags);
}

int main()
{
    // From the VESA tables
    Compare("CVT 1920x1080 60", CvtTiming(1920, 1080, 60, false), { 173000, 2, 1920, 2048, 2248, 2576, 1080, 1083, 1088, 1120 });
    Compare("CVT 1024x768 60", CvtTiming(1024, 768, 60, false), { 63500, 2, 1024, 1072, 1176, 1328, 768, 771, 775, 798 });
    Compare("CVT 1280x1024 75", CvtTiming(1280, 1024, 75, false), { 138750, 2, 1280, 1368, 1504, 1728, 1024, 1027, 1034, 1072 });
    Compare("CVT 1680x1050 60", CvtTiming(1680, 1050, 60, false), { 146250, 2, 1680, 1784, 1960, 2240, 1050, 1053, 1059, 1089 });
    Compare("CVT reduced 1920x1080", CvtTiming(1920, 1080, 60, true), { 138500, 1, 1920, 1968, 2000, 2080, 1080, 1083, 1088, 1111 });
    Compare("CVT reduced 1920x1200", CvtTiming(1920, 1200, 60, true), { 154000, 1, 1920, 1968, 2000, 2080, 1200, 1203, 1209, 1235 });
    Compare("CVT reduced 1440x900", CvtTiming(1440, 900, 60, true), { 88750, 1, 1440, 1488, 1520, 1600, 900, 903, 909, 926 });
    Compare("GTF 1024x768 60", GtfTiming(1024, 768, 60), { 64110, 2, 1024, 1080, 1184, 1344, 768, 769, 772, 795 }, 5);
    Compare("GTF 1280x1024 60", GtfTiming(1280, 1024, 60), { 108880, 2, 1280, 1360, 1496, 1712, 1024, 1025, 1028, 1060 }, 5);
    Compare("GTF 800x600 75", GtfTiming(800, 600, 75), { 48910, 2, 800, 840, 920, 1040, 600, 601, 604, 627 }, 5);

    Check(Calculate(METHOD_AUTO, 1280, 720, 60, true).ClockKHz == 74250, "a known one");
    const IGFX_TIMING Ntsc = Calculate(METHOD_AUTO, 1280, 720, 59.94, true);
    Check(Ntsc.HTotal == 1650 && fabs(RefreshOf(Ntsc) - 59.94) < 0.001, "a little slower", RefreshOf(Ntsc));
    Check(fabs(RefreshOf(Calculate(METHOD_AUTO, 1920, 1080, 24, true)) - 24) < 0.01, "film");
    Check(fabs(RefreshOf(Calculate(METHOD_AUTO, 1920, 1080, 50, true)) - 50) < 0.01, "50 Hz");

    // Every size, rate and method: what is refused is refused for its clock, or 24 Hz that came out as less than 23.
    int Good = 0;
    static const double Rates[] = { 24, 50, 59.94, 60, 75, 85, 120 };
    for (unsigned w = 640; w <= 2048; w += 22) for (unsigned h = 480; h <= 1536; h += 33)
        for (double Hz : Rates) for (int m = METHOD_AUTO; m <= METHOD_GTF; ++m)
        {
            const IGFX_TIMING t = Calculate((METHOD)m, w, h, Hz, true);
            const bool Clock = t.ClockKHz >= 25000 && t.ClockKHz <= 200000 && RefreshOf(t) >= 23;
            Check((WhyNot(t, 200000) == NULL) == Clock, "possible signal", w, h, Hz);
            if (!Clock) continue;
            // VESA's clocks have steps of 0.25 MHz, and the shortest blanking is not in its first guess.
            Check(fabs(RefreshOf(t) / Hz - 1) < (m == METHOD_AUTO ? 0.0101 : 250.0 / t.ClockKHz + 10.0 / t.VTotal), "refresh rate", RefreshOf(t), Hz, w);
            ++Good;
            if ((w + h + m) % 5) continue;
            for (int Part = 60; Part <= 100; Part += 5) for (int By = -400; By <= 400; By += 97)
            {
                const IGFX_TIMING a = Adjust(t, Part, Part, By, By);
                Check(WhyNot(a, 200000) == NULL, "adjusted signal", w, Part, By);
                Check(a.HTotal == t.HTotal && a.VTotal == t.VTotal && a.ClockKHz == t.ClockKHz && a.HActive == t.HActive, "the signal is the same");
                if (Part == 100) Check(!a.Left && !a.Right && !a.Top && !a.Bottom, "no borders at 100 %");
            }
        }
    Check(Good > 5000, "enough of them", Good);

    const IGFX_TIMING t = *KnownTiming(1920, 1080, 60);
    IGFX_TIMING a = Adjust(t, 95, 95, 0, 0);
    Check(WidthOf(a) == 1824 && HeightOf(a) == 1026 && a.Left == 48 && a.Right == 48 && a.Top == 26 && a.Bottom == 28, "95 %", a.Left, a.Top);
    Check(SameTiming(Adjust(a, 0, 0, 0, 0), a) && SameTiming(Adjust(a, 100, 100, 0, 0), t), "back");
    a = Adjust(a, 0, 0, 10, -5);
    Check(a.Left == 58 && a.Right == 38 && a.Top == 21 && a.Bottom == 33 && a.HSyncStart == t.HSyncStart, "moved in the border");
    a = Adjust(a, 0, 0, 48, 0);
    Check(a.Left == 96 && a.Right == 0 && a.HSyncStart == t.HSyncStart - 10 && a.HSyncEnd - a.HSyncStart == 44, "and then by the sync", a.HSyncStart);
    a = Adjust(t, 0, 0, 0, 3);
    Check(a.VSyncStart == t.VSyncStart - 3, "down");

    IGFX_MONITOR_SETTINGS s = {};
    for (unsigned i = 0; i < IGFX_CUSTOM_MODES; ++i) Check(PutTiming(&s, -1, Calculate(METHOD_CVT, 800 + 40 * i, 600, 60, false)), "put");
    Check(!PutTiming(&s, -1, t) && s.Count == IGFX_CUSTOM_MODES, "full");
    Check(PutTiming(&s, 3, t) && s.Count == IGFX_CUSTOM_MODES && FindTiming(s, t) == IGFX_CUSTOM_MODES - 1, "replace");
    Check(PutTiming(&s, -1, Calculate(METHOD_REDUCED, 1920, 1080, 60, true)) && s.Count == IGFX_CUSTOM_MODES && FindTiming(s, t) < 0, "same for Windows");
    for (int i = 0; i < 8; ++i) RemoveTiming(&s, 0);
    RemoveTiming(&s, 0);
    Check(!s.Count && !s.Modes[0].HActive, "empty");
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
