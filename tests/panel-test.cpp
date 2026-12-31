// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Checks panel/timings.h: the formulas against the numbers of VESA, and that everything the size
// and position settings make is a signal that the driver takes. And panel/colors.h: no setting may
// hide the picture, and grey stays grey whatever the saturation.
// cl /nologo /W4 /O2 /EHsc panel-test.cpp
#include <windows.h>
#include <stdio.h>
#include "../panel/timings.h"
#include <initializer_list>
#include "../panel/colors.h"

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

static void Colors()
{
    const IGFX_COLOR_SETTINGS None = {}, Usual = MakeColors(0, 0, 100);
    Check(!memcmp(&None, &Usual, sizeof(None)), "no curve for the usual colors");
    for (int b = -100; b <= 100; b += 5) for (int k = -100; k <= 100; k += 5) for (int g = 30; g <= 300; g += 10)
    {
        const IGFX_COLOR_SETTINGS c = MakeColors(b, k, g);
        if (!b && !k && g == 100) continue;
        for (int Color = 0; Color < 3; ++Color)
        {
            Check(c.Sliders[Color].Brightness == b && c.Sliders[Color].Contrast == k && c.Sliders[Color].Gamma == (UINT32)g, "values", b, k, g);
            bool Rises = true;
            for (int i = 1; i < 256; ++i) Rises = Rises && c.Curve[Color][i] >= c.Curve[Color][i - 1];
            Check(Rises, "brighter stays brighter", b, k, g);
            Check(c.Curve[Color][255] - c.Curve[Color][0] >= 85, "still a picture", b, k, g);
        }
    }
    // One color alone leaves the other two as they are, but they need curves as well.
    for (int Color = 0; Color < 3; ++Color)
    {
        IGFX_COLOR_SLIDERS s[3] = { { 0, 0, 100 }, { 0, 0, 100 }, { 0, 0, 100 } };
        s[Color] = { 20, -30, 150 };
        const IGFX_COLOR_SETTINGS c = MakeColors(s), Alone = MakeColors(20, -30, 150);
        for (int k = 0; k < 3; ++k)
        {
            bool Right = SameSliders(c.Sliders[k], s[k]) && SameSliders(SlidersOf(c, k), s[k]);
            for (int i = 0; i < 256; ++i) Right = Right && c.Curve[k][i] == (k == Color ? Alone.Curve[k][i] : i);
            Check(Right, "one color", Color, k);
        }
        Check(ApplyColors(c, 0x406080) == ((UINT32)c.Curve[0][0x40] << 16 | (UINT32)c.Curve[1][0x60] << 8 | c.Curve[2][0x80]), "pixel", Color);
    }
    Check(SlidersOf(None, 1).Gamma == 100 && !SlidersOf(None, 1).Brightness, "sliders without curves");
    Check(MakeColors(0, 0, 220).Curve[0][64] == 136 && MakeColors(0, 0, 50).Curve[1][128] == 64, "gamma", MakeColors(0, 0, 220).Curve[0][64], MakeColors(0, 0, 50).Curve[1][128]);
    Check(MakeColors(50, 0, 100).Curve[2][100] == 151 && MakeColors(-50, 0, 100).Curve[0][100] == 49, "brightness", MakeColors(50, 0, 100).Curve[2][100]);
    Check(MakeColors(0, 50, 100).Curve[0][64] == 32 && MakeColors(0, -100, 100).Curve[1][0] == 64 && MakeColors(0, -100, 100).Curve[2][255] == 191, "contrast", MakeColors(0, 50, 100).Curve[0][64]);
    const IGFX_COLOR_SETTINGS Far = MakeColors(-5000, 5000, 100000);
    Check(Far.Sliders[0].Brightness == -100 && Far.Sliders[1].Contrast == 100 && Far.Sliders[2].Gamma == IGFX_GAMMA_MOST, "limits");

    // Colors of videos: grey only knows brightness and contrast, and the hue turns blue into green.
    Check(ApplyVideoColors(0, 100, 0, 100, 0x4080C0) == 0x4080C0 && ApplyVideoColors(0, 100, 0, 100, 0xFF0000) == 0xFF0000, "video as it is");
    Check(ApplyVideoColors(0, 50, 45, 200, 0x808080) == 0x404040 && ApplyVideoColors(100, 100, 0, 0, 0) == 0x747474, "grey video", ApplyVideoColors(100, 100, 0, 0, 0));
    Check(ApplyVideoColors(0, 100, 0, 0, 0xFF0000) == 0x4C4C4C && ApplyVideoColors(0, 0, 0, 100, 0xFFFFFF) == 0, "video without colors", ApplyVideoColors(0, 100, 0, 0, 0xFF0000));
    const UINT32 Turned = ApplyVideoColors(0, 100, 90, 100, 0x4040C0), Back = ApplyVideoColors(0, 100, -90, 100, 0x4040C0);
    Check((Turned >> 16) < (Back >> 16) && (Turned >> 8 & 255) > (Back >> 8 & 255), "hue", Turned, Back);
    Check(ApplyVideoColors(-100, 200, 90, 200, 0xFF00FF) <= 0xFFFFFF, "no color runs over");

    // Filters of videos: an even area stays, a small dot is noise and goes, and an edge only reacts to the sharpness.
    enum { W = 8, H = 4 };
    std::vector<UINT32> Dot(W * H, 0x808080), Edge(W * H, 0x404040);
    Dot[W + 4] = 0x8A8A8A;
    for (int i = 0; i < W * H; ++i) if (i % W >= W / 2) Edge[i] = 0xC0C0C0;
    Check(FilterVideo(Dot, W, H, 0, 0) == Dot && FilterVideo(Edge, W, H, 100, 0) == Edge, "video without a change");
    const std::vector<UINT32> Calm = FilterVideo(Dot, W, H, 100, 0), Sharp = FilterVideo(Edge, W, H, 0, 100);
    Check((Calm[W + 4] & 255) < 0x88 && Calm[0] == 0x808080, "noise", Calm[W + 4] & 255);
    Check((Sharp[W + 3] & 255) < 0x30 && (Sharp[W + 4] & 255) > 0xD0 && Sharp[W] == 0x404040, "sharpness", Sharp[W + 3] & 255, Sharp[W + 4] & 255);

    for (int p = 0; p <= 200; p += 10)
    {
        const COLOR_MATRIX m = SaturationMatrix(p);
        for (int Out = 0; Out < 3; ++Out) Check(fabs(m.m[0][Out] + m.m[1][Out] + m.m[2][Out] - 1) < 1e-5, "grey stays grey", p, Out);
        for (int i = 0; i < 5; ++i) Check(!m.m[i][3] == (i != 3) && !m.m[i][4] == (i != 4) && !m.m[3][i] == (i != 3) && !m.m[4][i] == (i != 4), "the rest is untouched", p, i);
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k)
        {
            if (p == 100) Check(m.m[i][k] == (i == k ? 1.0f : 0.0f), "nothing at 100 %", i, k);
            if (p == 0) Check(m.m[i][k] == m.m[i][0], "no color at 0 %", i, k);
        }
    }
    Check(StripColor(0) == 0 && StripColor(0.25) == 0x808080 && StripColor(0.4999) == 0xFFFFFF && StripColor(0.5) == 0xFF0000 && StripColor(0.8) == 0xFF00FF && StripColor(1) == 0x808080, "strip");
}

int main()
{
    Colors();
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

    // Interlaced ones, in the numbers of CEA-861 and in those of the VESA generator
    Compare("1080i 60", Calculate(METHOD_AUTO, 1920, 1080, 60, true, true), { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 });
    Compare("1080i 50", Calculate(METHOD_AUTO, 1920, 1080, 50, true, true), { 74250, 7, 1920, 2448, 2492, 2640, 1080, 1084, 1094, 1125 });
    Check(fabs(RefreshOf(Calculate(METHOD_AUTO, 1920, 1080, 59.94, true, true)) - 59.94) < 0.001, "1080i, a little slower");
    Check(RefreshOf(*KnownTiming(1920, 1080, 60, true)) == 60 && !IsInterlaced(*KnownTiming(1920, 1080, 60)) && !KnownTiming(1280, 720, 60, true), "each kind by itself");
    int Two = 0;
    for (unsigned w = 640; w <= 2048; w += 22) for (unsigned h = 480; h <= 1536; h += 34)
        for (double Hz : { 50.0, 59.94, 60.0, 87.0, 100.0 }) for (int m = METHOD_AUTO; m <= METHOD_GTF; ++m)
        {
            const IGFX_TIMING t = Calculate((METHOD)m, w, h, Hz, true, true);
            const bool Clock = t.ClockKHz >= 25000 && t.ClockKHz <= 200000;
            Check((WhyNot(t, 200000) == NULL) == Clock, "possible interlaced signal", w, h, Hz);
            if (!Clock) continue;
            ++Two;
            Check(IsInterlaced(t) && (t.VTotal & 1) && t.VActive == h && !(t.VSyncStart & 1) && !(t.VSyncEnd & 1), "two fields", w, h, t.VTotal);
            Check(fabs(RefreshOf(t) - Hz) < 0.01, "rate of the fields", RefreshOf(t), Hz);
            for (int By = -91; By <= 91; By += 13)
            {
                const IGFX_TIMING a = Adjust(t, 0, 90, 0, By);
                Check(WhyNot(a, 200000) == NULL && !((a.VSyncStart | a.VSyncEnd | a.Top | a.Bottom) & 1), "moved fields", w, h, By);
            }
        }
    Check(Two > 5000, "enough of them", Two);
    IGFX_TIMING Even = *KnownTiming(1920, 1080, 60, true);
    ++Even.VTotal;
    Check(WhyNot(Even, 200000) != NULL, "an even number of lines");
    Even = *KnownTiming(1920, 1080, 60, true);
    Even.Top = Even.Bottom = 5;
    Check(WhyNot(Even, 200000) != NULL, "borders of odd lines");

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
    Check(PutTiming(&s, 0, *KnownTiming(1920, 1080, 60, true)) && s.Count == IGFX_CUSTOM_MODES && KnownTiming(1920, 1080, 60, true), "not the same as an interlaced one");
    for (int i = 0; i < 8; ++i) RemoveTiming(&s, 0);
    RemoveTiming(&s, 0);
    Check(!s.Count && !s.Modes[0].HActive, "empty");
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
