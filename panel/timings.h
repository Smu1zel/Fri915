// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Signals for a size and a refresh rate, after the VESA formulas and the usual tables, and what
// the size and position settings do to a signal. No Windows calls, see tests/panel-test.cpp.
#pragma once
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "../common/igfx_shared.h"

enum METHOD { METHOD_AUTO, METHOD_CVT, METHOD_REDUCED, METHOD_GTF, METHOD_MANUAL };

inline bool IsInterlaced(const IGFX_TIMING& t) { return (t.Flags & IGFX_TIMING_INTERLACED) != 0; }
// Counts the fields of an interlaced signal and not the whole frames, as Windows and monitors do
inline double RefreshOf(const IGFX_TIMING& t) { return t.HTotal && t.VTotal ? t.ClockKHz * (IsInterlaced(t) ? 2000.0 : 1000.0) / t.HTotal / t.VTotal : 0; }
inline double LineRateOf(const IGFX_TIMING& t) { return t.HTotal ? (double)t.ClockKHz / t.HTotal : 0; }
inline unsigned WidthOf(const IGFX_TIMING& t) { return t.HActive - t.Left - t.Right; }
inline unsigned HeightOf(const IGFX_TIMING& t) { return t.VActive - t.Top - t.Bottom; }

// Everything after the active part, in pixels and lines
inline IGFX_TIMING MakeTiming(double ClockKHz, unsigned w, unsigned HFront, unsigned HSync, unsigned HBack,
                              unsigned h, unsigned VFront, unsigned VSync, unsigned VBack, bool HPositive, bool VPositive)
{
    IGFX_TIMING t = {};
    t.ClockKHz = (UINT32)(ClockKHz + 0.5);
    t.Flags = (HPositive ? IGFX_TIMING_HSYNC_POSITIVE : 0) | (VPositive ? IGFX_TIMING_VSYNC_POSITIVE : 0);
    t.HActive = (UINT16)w;
    t.HSyncStart = (UINT16)(w + HFront);
    t.HSyncEnd = (UINT16)(t.HSyncStart + HSync);
    t.HTotal = (UINT16)(t.HSyncEnd + HBack);
    t.VActive = (UINT16)h;
    t.VSyncStart = (UINT16)(h + VFront);
    t.VSyncEnd = (UINT16)(t.VSyncStart + VSync);
    t.VTotal = (UINT16)(t.VSyncEnd + VBack);
    return t;
}

// The lines of the vertical sync tell a monitor the shape of the picture.
inline unsigned CvtSync(unsigned w, unsigned h)
{
    static const struct { unsigned x, y, Lines; } Shapes[] = { { 4, 3, 4 }, { 16, 9, 5 }, { 16, 10, 6 }, { 5, 4, 7 }, { 15, 9, 7 } };
    for (const auto& s : Shapes) if (h * s.x / s.y / 8 * 8 == w) return s.Lines;
    return 10;
}

// VESA coordinated video timings. VSync has a value of its own only for one field of an interlaced picture,
// which has another shape than the whole.
inline IGFX_TIMING CvtTiming(unsigned w, unsigned h, double Hz, bool Reduced, unsigned VSync = 0)
{
    if (!VSync) VSync = CvtSync(w, h);
    if (Reduced)
    {
        const double Line = (1e6 / Hz - 460) / h; // Microseconds, with 460 for the vertical blanking
        unsigned Blank = (unsigned)(460 / Line) + 1;
        if (Blank < 3 + VSync + 6) Blank = 3 + VSync + 6;
        const double Clock = floor(Hz * (h + Blank) * (w + 160) / 250000) * 250;
        return MakeTiming(Clock, w, 48, 32, 80, h, 3, VSync, Blank - 3 - VSync, true, false);
    }
    const double Line = (1e6 / Hz - 550) / (h + 3);
    unsigned Back = (unsigned)(550 / Line) + 1; // With the sync
    if (Back < VSync + 6) Back = VSync + 6;
    double Duty = 30 - 0.3 * Line;
    if (Duty < 20) Duty = 20;
    const unsigned HBlank = (unsigned)(w * Duty / (100 - Duty) / 16) * 16, Total = w + HBlank, HSync = Total * 8 / 100 / 8 * 8;
    const double Clock = floor(Total / Line * 4) * 250;
    return MakeTiming(Clock, w, HBlank / 2 - HSync, HSync, HBlank / 2, h, 3, VSync, Back - VSync, false, true);
}

// The older formula, for CRT monitors
inline IGFX_TIMING GtfTiming(unsigned w, unsigned h, double Hz)
{
    const double Guess = (1e6 / Hz - 550) / (h + 1);
    const unsigned Back = (unsigned)(550 / Guess + 0.5), Lines = h + Back + 1;
    const double Line = 1e6 / Hz / Lines, Duty = 30 - 0.3 * Line;
    const unsigned HBlank = (unsigned)(w * Duty / (100 - Duty) / 16 + 0.5) * 16, Total = w + HBlank;
    unsigned HSync = (unsigned)(0.08 * Total / 8 + 0.5) * 8;
    if (HSync + 8 > HBlank / 2) HSync = HBlank / 2 - 8; // The blanking is that short at 24 Hz.
    return MakeTiming(Total / Line * 1000, w, HBlank / 2 - HSync, HSync, HBlank / 2, h, 1, 3, Back - 3, false, true);
}

// Two of these fields and one more line make a frame, so that the lines of the second field lie between
// those of the first one.
inline IGFX_TIMING FrameOf(IGFX_TIMING Field)
{
    Field.VActive *= 2;
    Field.VSyncStart *= 2;
    Field.VSyncEnd *= 2;
    Field.VTotal = Field.VTotal * 2 + 1;
    Field.Flags |= IGFX_TIMING_INTERLACED;
    return Field;
}

// What monitors and TVs know by heart. NULL if there is nothing.
inline const IGFX_TIMING* KnownTiming(unsigned w, unsigned h, double Hz, bool Interlaced = false)
{
    static const IGFX_TIMING List[] =
    {
        { 25175, 0, 640, 656, 752, 800, 480, 490, 492, 525 },
        { 31500, 0, 640, 664, 704, 832, 480, 489, 492, 520 },
        { 31500, 0, 640, 656, 720, 840, 480, 481, 484, 500 },
        { 36000, 0, 640, 696, 752, 832, 480, 481, 484, 509 },
        { 27000, 0, 720, 736, 798, 858, 480, 489, 495, 525 },
        { 27000, 0, 720, 732, 796, 864, 576, 581, 586, 625 },
        { 36000, 3, 800, 824, 896, 1024, 600, 601, 603, 625 },
        { 40000, 3, 800, 840, 968, 1056, 600, 601, 605, 628 },
        { 50000, 3, 800, 856, 976, 1040, 600, 637, 643, 666 },
        { 49500, 3, 800, 816, 896, 1056, 600, 601, 604, 625 },
        { 56250, 3, 800, 832, 896, 1048, 600, 601, 604, 631 },
        { 65000, 0, 1024, 1048, 1184, 1344, 768, 771, 777, 806 },
        { 75000, 0, 1024, 1048, 1184, 1328, 768, 771, 777, 806 },
        { 78750, 3, 1024, 1040, 1136, 1312, 768, 769, 772, 800 },
        { 94500, 3, 1024, 1072, 1168, 1376, 768, 769, 772, 808 },
        { 108000, 3, 1152, 1216, 1344, 1600, 864, 865, 868, 900 },
        { 74250, 3, 1280, 1390, 1430, 1650, 720, 725, 730, 750 },
        { 74250, 3, 1280, 1720, 1760, 1980, 720, 725, 730, 750 },
        { 108000, 3, 1280, 1376, 1488, 1800, 960, 961, 964, 1000 },
        { 108000, 3, 1280, 1328, 1440, 1688, 1024, 1025, 1028, 1066 },
        { 135000, 3, 1280, 1296, 1440, 1688, 1024, 1025, 1028, 1066 },
        { 157500, 3, 1280, 1344, 1504, 1728, 1024, 1025, 1028, 1072 },
        { 85500, 3, 1360, 1424, 1536, 1792, 768, 771, 777, 795 },
        { 85500, 3, 1366, 1436, 1579, 1792, 768, 771, 774, 798 },
        { 108000, 3, 1600, 1624, 1704, 1800, 900, 901, 904, 1000 },
        { 162000, 3, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250 },
        { 148500, 3, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125 },
        { 148500, 3, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125 },
        { 74250, 3, 1920, 2558, 2602, 2750, 1080, 1084, 1089, 1125 },
        { 74250, 3, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125 },
        { 74250, 3, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125 },
        { 74250, 3 | IGFX_TIMING_INTERLACED, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 },
        { 74250, 3 | IGFX_TIMING_INTERLACED, 1920, 2448, 2492, 2640, 1080, 1084, 1094, 1125 },
    };
    for (const IGFX_TIMING& t : List)
        if (t.HActive == w && t.VActive == h && IsInterlaced(t) == Interlaced && fabs(RefreshOf(t) - Hz) < 0.6) return &t;
    return NULL;
}

// The clock of 60 Hz and 59.94 Hz differs, the rest does not.
inline IGFX_TIMING AtRefresh(IGFX_TIMING t, double Hz)
{
    t.ClockKHz = (UINT32)(Hz * t.HTotal * t.VTotal / (IsInterlaced(t) ? 2000 : 1000) + 0.5);
    return t;
}

// w and h are those of the whole signal, with the borders. For an interlaced one Hz counts the fields.
inline IGFX_TIMING Calculate(METHOD Method, unsigned w, unsigned h, double Hz, bool Digital, bool Interlaced = false)
{
    if (Interlaced)
    {
        const IGFX_TIMING* Known = Method == METHOD_AUTO ? KnownTiming(w, h, Hz, true) : NULL;
        if (Known) return Hz == floor(Hz) ? *Known : AtRefresh(*Known, Hz);
        const bool Reduced = Method == METHOD_REDUCED || (Method == METHOD_AUTO && Digital && fabs(Hz - 60) < 1);
        return AtRefresh(FrameOf(Method == METHOD_GTF ? GtfTiming(w, h / 2, Hz) : CvtTiming(w, h / 2, Hz, Reduced, CvtSync(w, h))), Hz);
    }
    if (Method == METHOD_GTF) return GtfTiming(w, h, Hz);
    if (Method == METHOD_CVT || Method == METHOD_REDUCED) return CvtTiming(w, h, Hz, Method == METHOD_REDUCED);
    // 60 Hz of a table often is 59.9 or 60.3.
    if (const IGFX_TIMING* Known = KnownTiming(w, h, Hz)) return Hz == floor(Hz) ? *Known : AtRefresh(*Known, Hz);
    // Only a CRT needs the long blanking. The formula makes 23.6 Hz of 24 Hz for some sizes.
    const IGFX_TIMING t = CvtTiming(w, h, Hz, Digital && fabs(Hz - 60) < 1);
    return fabs(RefreshOf(t) - Hz) > 0.005 * Hz ? AtRefresh(t, Hz) : t;
}

inline int Clamp(int v, int Low, int High) { return v > High ? High : v < Low ? Low : v; }

// Borders for a desktop with this part of the signal in percent. Zero leaves them as they are.
inline void Resize(UINT16 Active, UINT16* First, UINT16* Second, int Percent, int Smallest, int Step)
{
    if (!Percent) return;
    int Size = Active * Percent / 100 / Step * Step;
    if (Percent >= 100) Size = Active;
    if (Size < Smallest) Size = Smallest < Active ? Smallest : Active;
    const int Old = *First + *Second, New = Active - Size;
    const int a = Old ? New * *First / Old : New / 2;
    *First = (UINT16)(a & ~1);
    *Second = (UINT16)(New - *First);
}

// Moves the picture to the right or down. First into the border there, and then the sync does the
// rest. Digital monitors do not look at that.
inline void Move(int By, UINT16* First, UINT16* Second, int Active, UINT16* Start, UINT16* End, int Total, int Step)
{
    By = By / Step * Step;
    const int In = Clamp(By, -(int)*First, *Second);
    *First = (UINT16)(*First + In);
    *Second = (UINT16)(*Second - In);
    const int Width = *End - *Start, Lowest = Active + 1, Highest = Total - Width - 1;
    if (By == In || Highest < Lowest) return;
    *Start = (UINT16)Clamp(*Start - (By - In), Lowest, Highest);
    *End = (UINT16)(*Start + Width);
}

inline IGFX_TIMING Adjust(IGFX_TIMING t, int PercentX, int PercentY, int x, int y)
{
    Resize(t.HActive, &t.Left, &t.Right, PercentX, 640, 8);
    Resize(t.VActive, &t.Top, &t.Bottom, PercentY, 480, 2);
    Move(x, &t.Left, &t.Right, t.HActive, &t.HSyncStart, &t.HSyncEnd, t.HTotal, 2);
    // Both fields of an interlaced picture move by the same number of lines.
    Move(y, &t.Top, &t.Bottom, t.VActive, &t.VSyncStart, &t.VSyncEnd, t.VTotal, IsInterlaced(t) ? 2 : 1);
    if (IsInterlaced(t) && (t.VSyncStart & 1)) // Right behind the picture. One line later is still before the end.
    {
        ++t.VSyncStart;
        ++t.VSyncEnd;
    }
    return t;
}

// The same rules as IntelHwCheckTiming in the driver. NULL if the signal is possible.
inline const wchar_t* WhyNot(const IGFX_TIMING& t, UINT32 MaxClockKHz)
{
    if (t.Left + t.Right + 640 > t.HActive || t.Top + t.Bottom + 480 > t.VActive) return L"The resolution must be at least 640 x 480.";
    if (t.HActive > 2048 || t.VActive > 1536) return L"This graphics chip shows 2048 x 1536 pixels at most, with the borders.";
    if ((t.HActive | t.Left | t.Right) & 1) return L"The width and the borders at the left and right must be even numbers.";
    if (IsInterlaced(t) && ((t.VActive | t.Top | t.Bottom) & 1)) return L"The height and the borders at the top and bottom of an interlaced picture must be even numbers.";
    if (t.HTotal > 4096 || t.VTotal > 4096) return L"There can be 4096 pixels in a line and 4096 lines at most, with the blanking.";
    if (t.HSyncEnd <= t.HSyncStart || t.VSyncEnd <= t.VSyncStart) return L"The sync pulses need a width.";
    if (t.HSyncStart < t.HActive || t.VSyncStart < t.VActive || t.HSyncEnd > t.HTotal || t.VSyncEnd > t.VTotal ||
        t.HTotal < t.HActive + 16 || t.VTotal < t.VActive + 2) return L"The blanking is too short.";
    if (IsInterlaced(t) && !(t.VTotal & 1)) return L"An interlaced signal needs an odd number of lines, with the blanking.";
    if (t.HSyncStart - t.HActive > 1023 || t.HSyncEnd - t.HSyncStart > 1023) return L"The front porch and the sync pulse can have 1023 pixels at most.";
    if (t.VSyncStart - t.VActive > 255 || t.VSyncEnd - t.VSyncStart > 63) return L"The vertical front porch can have 255 lines, and the sync pulse 63.";
    if (t.ClockKHz < 25000) return L"The pixel clock must be at least 25 MHz. A higher refresh rate or more blanking raises it.";
    if (t.ClockKHz > MaxClockKHz) return L"The pixel clock is too high for this graphics chip. A lower refresh rate or reduced blanking helps.";
    const double Hz = RefreshOf(t);
    if (Hz < 23 || Hz > 240) return L"The refresh rate must be between 23 and 240 Hz.";
    return NULL;
}

inline bool SameTiming(const IGFX_TIMING& a, const IGFX_TIMING& b) { return !memcmp(&a, &b, sizeof(a)); }

// The one that makes this signal, or -1
inline int FindTiming(const IGFX_MONITOR_SETTINGS& s, const IGFX_TIMING& t)
{
    for (UINT32 i = 0; i < s.Count && i < IGFX_CUSTOM_MODES; ++i) if (SameTiming(s.Modes[i], t)) return (int)i;
    return -1;
}

inline void RemoveTiming(IGFX_MONITOR_SETTINGS* s, int Index)
{
    if (Index < 0 || Index >= (int)s->Count) return;
    for (UINT32 i = Index; i + 1 < s->Count; ++i) s->Modes[i] = s->Modes[i + 1];
    --s->Count;
    memset(&s->Modes[s->Count], 0, sizeof(s->Modes[0]));
}

// Windows knows a mode by its size, its refresh rate in whole Hz, and whether it is interlaced.
inline bool SameForWindows(const IGFX_TIMING& a, const IGFX_TIMING& b)
{
    return WidthOf(a) == WidthOf(b) && HeightOf(a) == HeightOf(b) && IsInterlaced(a) == IsInterlaced(b) && floor(RefreshOf(a) + 0.5) == floor(RefreshOf(b) + 0.5);
}

// In place of the one at Index, if it is not -1, and of one that Windows could not tell from it.
// FALSE if the list is full.
inline bool PutTiming(IGFX_MONITOR_SETTINGS* s, int Index, const IGFX_TIMING& t)
{
    RemoveTiming(s, Index);
    for (int i = (int)s->Count - 1; i >= 0; --i)
        if (SameForWindows(s->Modes[i], t)) RemoveTiming(s, i);
    if (s->Count == IGFX_CUSTOM_MODES) return false;
    s->Modes[s->Count++] = t;
    return true;
}
