/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_edid.cxx

Abstract:

    What a monitor can show, from its EDID: detailed, established and standard timings, video modes
    of a CEA extension and timings of a VTB extension. The monitor's own timings come first. For
    the others VESA has a table, and a formula for sizes that are not in it.
    Leaves out what these chips cannot send: interlaced modes and sizes above 2048x1536.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "intel_hw.hxx"

#pragma code_seg("PAGE")

// The encoder has one link, which ends there.
#define DVI_MAX_KHZ 165000u
#define FIXED_MAX_KHZ 210000u // Panels, and screens with one signal

// VESA DMT, without those that IntelHwFindStandardTiming knows
static const INTEL_DISPLAY_TIMING g_MoreTimings[] =
{
    {  30240,  640,  704,  768,  864,  480,  483,  486,  525, FALSE, FALSE }, // 67 Hz, Apple
    {  31500,  640,  664,  704,  832,  480,  489,  492,  520, FALSE, FALSE }, // Called 72 Hz, but it is 72.8
    {  31500,  640,  656,  720,  840,  480,  481,  484,  500, FALSE, FALSE }, // 75 Hz
    {  36000,  640,  696,  752,  832,  480,  481,  484,  509, FALSE, FALSE }, // 85 Hz
    {  36000,  800,  824,  896, 1024,  600,  601,  603,  625, TRUE,  TRUE  }, // 56 Hz
    {  50000,  800,  856,  976, 1040,  600,  637,  643,  666, TRUE,  TRUE  }, // 72 Hz
    {  49500,  800,  816,  896, 1056,  600,  601,  604,  625, TRUE,  TRUE  }, // 75 Hz
    {  56250,  800,  832,  896, 1048,  600,  601,  604,  631, TRUE,  TRUE  }, // 85 Hz
    {  57284,  832,  864,  928, 1152,  624,  625,  628,  667, FALSE, FALSE }, // 75 Hz, Apple
    {  33750,  848,  864,  976, 1088,  480,  486,  494,  517, TRUE,  TRUE  },
    {  75000, 1024, 1048, 1184, 1328,  768,  771,  777,  806, FALSE, FALSE }, // 70 Hz
    {  78750, 1024, 1040, 1136, 1312,  768,  769,  772,  800, TRUE,  TRUE  }, // 75 Hz
    {  94500, 1024, 1072, 1168, 1376,  768,  769,  772,  808, TRUE,  TRUE  }, // 85 Hz
    { 108000, 1152, 1216, 1344, 1600,  864,  865,  868,  900, TRUE,  TRUE  }, // 75 Hz
    {  68250, 1280, 1328, 1360, 1440,  768,  771,  778,  790, TRUE,  FALSE }, // Reduced blanking
    { 102250, 1280, 1360, 1488, 1696,  768,  771,  778,  805, FALSE, TRUE  }, // 75 Hz
    { 117500, 1280, 1360, 1496, 1712,  768,  771,  778,  809, FALSE, TRUE  }, // 85 Hz
    { 106500, 1280, 1360, 1488, 1696,  800,  803,  809,  838, FALSE, TRUE  }, // 75 Hz
    { 122500, 1280, 1360, 1496, 1712,  800,  803,  809,  843, FALSE, TRUE  }, // 85 Hz
    { 148500, 1280, 1344, 1504, 1728,  960,  961,  964, 1011, TRUE,  TRUE  }, // 85 Hz
    { 135000, 1280, 1296, 1440, 1688, 1024, 1025, 1028, 1066, TRUE,  TRUE  }, // 75 Hz
    { 157500, 1280, 1344, 1504, 1728, 1024, 1025, 1028, 1072, TRUE,  TRUE  }, // 85 Hz
    {  85500, 1366, 1436, 1579, 1792,  768,  771,  774,  798, TRUE,  TRUE  },
    { 101000, 1400, 1448, 1480, 1560, 1050, 1053, 1057, 1080, TRUE,  FALSE }, // Reduced blanking
    { 156000, 1400, 1504, 1648, 1896, 1050, 1053, 1057, 1099, FALSE, TRUE  }, // 75 Hz
    { 179500, 1400, 1504, 1656, 1912, 1050, 1053, 1057, 1105, FALSE, TRUE  }, // 85 Hz
    {  88750, 1440, 1488, 1520, 1600,  900,  903,  909,  926, TRUE,  FALSE }, // Reduced blanking
    { 136750, 1440, 1536, 1688, 1936,  900,  903,  909,  942, FALSE, TRUE  }, // 75 Hz
    { 157000, 1440, 1544, 1696, 1952,  900,  903,  909,  948, FALSE, TRUE  }, // 85 Hz
    { 175500, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250, TRUE,  TRUE  }, // 65 Hz
    { 189000, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250, TRUE,  TRUE  }, // 70 Hz
    { 202500, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250, TRUE,  TRUE  }, // 75 Hz
    { 119000, 1680, 1728, 1760, 1840, 1050, 1053, 1059, 1080, TRUE,  FALSE }, // Reduced blanking
    { 187000, 1680, 1800, 1976, 2272, 1050, 1053, 1059, 1099, FALSE, TRUE  }, // 75 Hz
    { 204750, 1792, 1920, 2120, 2448, 1344, 1345, 1348, 1394, FALSE, TRUE  },
    { 193250, 1920, 2056, 2256, 2592, 1200, 1203, 1209, 1245, FALSE, TRUE  }, // Whole blanking
    { 162000, 2048, 2074, 2154, 2250, 1152, 1153, 1156, 1200, TRUE,  TRUE  },
};

// Modes of CEA-861 that these chips can send, by their numbers. Each timing is there once, also if it has
// several numbers for pixels of another shape. Not 720p at 24 to 30 Hz: the messages to an encoder have no
// room for its blanking. The interlaced modes with 480 and 576 lines are missing as well, because their
// pixel clock is below what the ports can do.
static const struct { UCHAR Vic[3]; INTEL_DISPLAY_TIMING Timing; BOOLEAN Interlaced; } g_VideoModes[] =
{
    { {  1 },         {  25175,  640,  656,  752,  800,  480,  490,  492,  525, FALSE, FALSE } },
    { {  2, 3 },      {  27000,  720,  736,  798,  858,  480,  489,  495,  525, FALSE, FALSE } },
    { {  4, 69 },     {  74250, 1280, 1390, 1430, 1650,  720,  725,  730,  750, TRUE,  TRUE  } },
    { {  5 },         {  74250, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125, TRUE,  TRUE  }, TRUE },
    { { 16, 76 },     { 148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
    { { 17, 18 },     {  27000,  720,  732,  796,  864,  576,  581,  586,  625, FALSE, FALSE } },
    { { 19, 68 },     {  74250, 1280, 1720, 1760, 1980,  720,  725,  730,  750, TRUE,  TRUE  } },
    { { 20 },         {  74250, 1920, 2448, 2492, 2640, 1080, 1084, 1094, 1125, TRUE,  TRUE  }, TRUE },
    { { 31, 75 },     { 148500, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
    { { 32, 72 },     {  74250, 1920, 2558, 2602, 2750, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
    { { 33, 73 },     {  74250, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
    { { 34, 74 },     {  74250, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
    { { 41, 70 },     { 148500, 1280, 1720, 1760, 1980,  720,  725,  730,  750, TRUE,  TRUE  } },
    { { 42, 43 },     {  54000,  720,  732,  796,  864,  576,  581,  586,  625, FALSE, FALSE } },
    { { 47, 71 },     { 148500, 1280, 1390, 1430, 1650,  720,  725,  730,  750, TRUE,  TRUE  } },
    { { 48, 49 },     {  54000,  720,  736,  798,  858,  480,  489,  495,  525, FALSE, FALSE } },
    { { 111, 112 },   { 148500, 1920, 2558, 2602, 2750, 1080, 1084, 1089, 1125, TRUE,  TRUE  } },
};

struct LISTED { USHORT Width, Height; UCHAR Hz; BOOLEAN Reduced; };

// Bytes 35 to 37 of the EDID, from the highest bit. Zero: a text mode or an interlaced one. Hz is rounded.
static const LISTED g_Established[] =
{
    { 0 }, { 0 }, { 640, 480, 60 }, { 640, 480, 67 }, { 640, 480, 73 }, { 640, 480, 75 }, { 800, 600, 56 }, { 800, 600, 60 },
    { 800, 600, 72 }, { 800, 600, 75 }, { 832, 624, 75 }, { 0 }, { 1024, 768, 60 }, { 1024, 768, 70 }, { 1024, 768, 75 }, { 1280, 1024, 75 },
    { 1152, 864, 75 }, // Apple has 870 lines there
};

// Descriptor F7, from byte 6
static const LISTED g_Established3[] =
{
    { 0 }, { 0 }, { 0 }, { 640, 480, 85 }, { 848, 480, 60 }, { 800, 600, 85 }, { 1024, 768, 85 }, { 1152, 864, 75 },
    { 1280, 768, 60, TRUE }, { 1280, 768, 60 }, { 1280, 768, 75 }, { 1280, 768, 85 }, { 1280, 960, 60 }, { 1280, 960, 85 }, { 1280, 1024, 60 }, { 1280, 1024, 85 },
    { 1360, 768, 60 }, { 1440, 900, 60, TRUE }, { 1440, 900, 60 }, { 1440, 900, 75 }, { 1440, 900, 85 }, { 1400, 1050, 60, TRUE }, { 1400, 1050, 60 }, { 1400, 1050, 75 },
    { 1400, 1050, 85 }, { 1680, 1050, 60, TRUE }, { 1680, 1050, 60 }, { 1680, 1050, 75 }, { 0 }, { 1600, 1200, 60 }, { 1600, 1200, 65 }, { 1600, 1200, 70 },
    { 1600, 1200, 75 }, { 0 }, { 1792, 1344, 60 }, { 0 }, { 0 }, { 0 }, { 1920, 1200, 60, TRUE }, { 1920, 1200, 60 },
};

// How often the picture begins at the top. For an interlaced mode this counts the fields and not the whole
// frames, because the data of monitors and the video standards name it that way.
ULONG IntelHwRefreshRate(_In_ const INTEL_DISPLAY_TIMING* t)
{
    PAGED_CODE();
    const ULONG Total = t->HTotal * t->VTotal;
    return (t->PixelClockKHz * (t->Interlaced ? 2000 : 1000) + Total / 2) / Total;
}

static __inline BOOLEAN IsReduced(_In_ const INTEL_DISPLAY_TIMING* t)
{
    return t->HTotal - t->HActive == 160;
}

// The usual blanking, or the reduced one of flat screens. NULL if there is no such timing.
static const INTEL_DISPLAY_TIMING* FindTiming(_In_ ULONG Width, _In_ ULONG Height, _In_ ULONG Hz, _In_ BOOLEAN Reduced)
{
    PAGED_CODE();

    const INTEL_DISPLAY_TIMING* s = Hz == 60 ? IntelHwFindStandardTiming(Width, Height) : NULL;
    if (s && IsReduced(s) == Reduced) return s;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_MoreTimings); ++i)
    {
        const INTEL_DISPLAY_TIMING* t = &g_MoreTimings[i];
        if (t->HActive == Width && t->VActive == Height && IntelHwRefreshRate(t) == Hz && IsReduced(t) == Reduced) return t;
    }
    return NULL;
}

// VESA CVT 1.1 with the usual blanking and no margins
static VOID MakeTiming(_In_ ULONG Width, _In_ ULONG Height, _In_ ULONG Hz, _Out_ INTEL_DISPLAY_TIMING* t)
{
    PAGED_CODE();

    RtlZeroMemory(t, sizeof(*t));
    const ULONG Sync = Height * 4 == Width * 3 ? 4 : Height * 16 == Width * 9 ? 5 : Height * 16 == Width * 10 ? 6 :
                       Height * 5 == Width * 4 || Height * 15 == Width * 9 ? 7 : 10;
    const ULONG LinePs = (ULONG)((1000000000000ULL / Hz - 550000000) / (Height + 3)); // Time of a line, 550 us for sync and what follows
    const ULONG Back = max(550000000 / LinePs + 1, Sync + 6);
    const ULONG Duty = LinePs / 10000 * 3 < 10000 ? 30000 - LinePs / 10000 * 3 : 20000; // Of blanking, in 1/1000 percent
    const ULONG Blank = (ULONG)((ULONGLONG)Width * Duty / (100000 - Duty)) / 16 * 16;
    t->HActive = Width;
    t->HTotal = Width + Blank;
    t->HSyncEnd = Width + Blank / 2;
    t->HSyncStart = t->HSyncEnd - t->HTotal * 8 / 100 / 8 * 8;
    t->VActive = Height;
    t->VSyncStart = Height + 3;
    t->VSyncEnd = t->VSyncStart + Sync;
    t->VTotal = Height + 3 + Back;
    t->PixelClockKHz = (ULONG)((ULONGLONG)t->HTotal * 1000000000 / LinePs) / 250 * 250;
    t->VSyncPositive = TRUE;
}

BOOLEAN IntelHwParseTiming(_In_reads_(18) const UCHAR* d, _Out_ INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_DISPLAY_TIMING m;
    RtlZeroMemory(&m, sizeof(m));
    m.PixelClockKHz = (d[0] | (d[1] << 8)) * 10u;
    const ULONG hblank = d[3] | ((d[4] & 0x0Fu) << 8);
    const ULONG vblank = d[6] | ((d[7] & 0x0Fu) << 8);
    m.HActive = d[2] | ((d[4] & 0xF0u) << 4);
    m.VActive = d[5] | ((d[7] & 0xF0u) << 4);
    m.HTotal = m.HActive + hblank;
    m.VTotal = m.VActive + vblank;
    m.HSyncStart = m.HActive + (d[8] | ((d[11] & 0xC0u) << 2));
    m.HSyncEnd = m.HSyncStart + (d[9] | ((d[11] & 0x30u) << 4));
    m.VSyncStart = m.VActive + ((d[10] >> 4) | ((d[11] & 0x0Cu) << 2));
    m.VSyncEnd = m.VSyncStart + ((d[10] & 0x0Fu) | ((d[11] & 0x03u) << 4));
    // Separate digital sync carries polarity bits. Analog descriptions do not.
    const BOOLEAN digital = (d[17] & 0x18) == 0x18;
    m.Interlaced = (d[17] & 0x80) != 0;
    if (m.Interlaced)
    {
        // The lines should be those of one field, but some monitors name those of the whole frame. The
        // shape tells them apart: no screen is that much wider than high.
        const ULONG Fields = m.HActive > m.VActive * 2 ? 2 : 1;
        m.VActive *= Fields;
        m.VSyncStart *= Fields;
        m.VSyncEnd *= Fields;
        m.VTotal = m.VTotal * Fields | 1; // The half line of each field has no place in these data.
    }
    m.VSyncPositive = !digital || (d[17] & 4);
    m.HSyncPositive = !digital || (d[17] & 2);
    m.Pitch = IgfxPitch(m.HActive * 4);
    m.BitsPerPixel = 32;
    m.Preferred = TRUE;

    // Reject reduced nonsense and anything beyond a linear Gen 3 plane. How fast the signal may be depends
    // on the port, so that is up to the caller.
    if ((m.Interlaced && (m.VActive & 1)) || (m.PixelClockKHz < 25000) ||
        (m.HActive < 640) || (m.HActive > 2048) || (m.VActive < 480) || (m.VActive > 1536) ||
        (m.HSyncEnd <= m.HSyncStart) || (m.HSyncEnd > m.HTotal) ||
        (m.VSyncEnd <= m.VSyncStart) || (m.VSyncEnd > m.VTotal))
    {
        IGFX_LOG_WARN("EDID detailed timing %lux%lu @ %lu kHz ignored", m.HActive, m.VActive, m.PixelClockKHz);
        RtlZeroMemory(Timing, sizeof(*Timing));
        return FALSE;
    }
    *Timing = m;
    return TRUE;
}

BOOLEAN IntelHwParseEdid(_In_reads_(128) const UCHAR* Edid, _Out_ INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();
    // The callers want the fixed signal of a screen, and nothing scales a picture into two fields.
    return IntelHwParseTiming(Edid + 54, Timing) && !Timing->Interlaced && Timing->PixelClockKHz <= FIXED_MAX_KHZ;
}

struct LIST
{
    INTEL_MODES* Modes;
    ULONG        MaxClock;
};

// The first timing with this size and refresh rate stays. FALSE only if this one is too fast.
static BOOLEAN AddMode(_Inout_ LIST* List, _In_ const INTEL_DISPLAY_TIMING* t)
{
    PAGED_CODE();

    if (t->PixelClockKHz > List->MaxClock) return FALSE;
    INTEL_MODES* Modes = List->Modes;
    for (ULONG i = 0; i < Modes->Count; ++i)
        if (Modes->List[i].HActive == t->HActive && Modes->List[i].VActive == t->VActive && Modes->List[i].Interlaced == t->Interlaced &&
            IntelHwRefreshRate(&Modes->List[i]) == IntelHwRefreshRate(t)) return TRUE;
    if (Modes->Count == INTEL_MAX_MODES - IGFX_CUSTOM_MODES) return TRUE;
    INTEL_DISPLAY_TIMING* m = &Modes->List[Modes->Count++];
    *m = *t;
    m->Pitch = IgfxPitch(m->HActive * 4);
    m->BitsPerPixel = 32;
    m->Preferred = FALSE;
    return TRUE;
}

static VOID AddListed(_Inout_ LIST* List, _In_ const LISTED* l)
{
    PAGED_CODE();

    if (!l->Width) return;
    const INTEL_DISPLAY_TIMING* t = FindTiming(l->Width, l->Height, l->Hz, l->Reduced);
    if (t && AddMode(List, t)) return;
    // Every flat screen takes both kinds of blanking.
    t = FindTiming(l->Width, l->Height, l->Hz, !l->Reduced);
    if (t) AddMode(List, t);
}

static VOID AddStandard(_Inout_ LIST* List, _In_reads_(2) const UCHAR* b, _In_ UCHAR Revision)
{
    PAGED_CODE();

    if (b[0] <= 1 && b[1] <= 1) return; // Not used
    ULONG Width = (b[0] + 31u) * 8, Height;
    const ULONG Hz = (b[1] & 63u) + 60;
    switch (b[1] >> 6)
    {
        case 0:  Height = Revision >= 3 ? Width * 10 / 16 : Width; break;
        case 1:  Height = Width * 3 / 4; break;
        case 2:  Height = Width * 4 / 5; break;
        default: Height = Width * 9 / 16; break;
    }
    // Sizes that do not fit into these two bytes
    if (Width == 1360 && Height == 765) Height = 768;
    if (Width == 1368 && Height == 769) { Width = 1366; Height = 768; }
    if (Width < 640 || Height < 480 || Width > 2048 || Height > 1536) return;
    const LISTED Known = { (USHORT)Width, (USHORT)Height, (UCHAR)Hz, FALSE };
    if (FindTiming(Width, Height, Hz, FALSE) || FindTiming(Width, Height, Hz, TRUE))
    {
        AddListed(List, &Known);
        return;
    }
    INTEL_DISPLAY_TIMING Made;
    MakeTiming(Width, Height & ~1u, Hz, &Made);
    AddMode(List, &Made);
}

static VOID AddDetailed(_Inout_ LIST* List, _In_reads_(18) const UCHAR* d)
{
    PAGED_CODE();

    INTEL_DISPLAY_TIMING t;
    if (IntelHwParseTiming(d, &t)) AddMode(List, &t);
}

static VOID AddVideoMode(_Inout_ LIST* List, _In_ UCHAR Vic)
{
    PAGED_CODE();

    if (Vic > 128 && Vic < 193) Vic &= 127; // Marked as a native one
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_VideoModes); ++i)
        for (ULONG k = 0; Vic && k < RTL_NUMBER_OF(g_VideoModes[i].Vic); ++k)
        {
            if (g_VideoModes[i].Vic[k] != Vic) continue;
            INTEL_DISPLAY_TIMING t = g_VideoModes[i].Timing;
            t.Interlaced = g_VideoModes[i].Interlaced;
            AddMode(List, &t);
        }
}

static VOID AddExtension(_Inout_ LIST* List, _In_reads_(128) const UCHAR* e, _In_ UCHAR Revision)
{
    PAGED_CODE();

    if (e[0] == 0x02) // CEA
    {
        const ULONG Detailed = e[2] >= 4 && e[2] < 127 ? e[2] : 0;
        for (ULONG d = Detailed; d && d + 18 <= 127 && (e[d] || e[d + 1]); d += 18) AddDetailed(List, e + d);
        for (ULONG b = 4; e[1] >= 3 && b < Detailed; b += 1 + (e[b] & 31))
            for (ULONG i = 1; e[b] >> 5 == 2 && i <= (e[b] & 31u) && b + i < Detailed; ++i) AddVideoMode(List, e[b + i]);
    }
    else if (e[0] == 0x10) // VTB: detailed timings, CVT codes of three bytes, standard timings
    {
        ULONG At = 5;
        for (ULONG i = 0; i < e[2] && At + 18 <= 127; ++i, At += 18) AddDetailed(List, e + At);
        At += e[3] * 3;
        for (ULONG i = 0; i < e[4] && At + 2 <= 127; ++i, At += 2) AddStandard(List, e + At, Revision);
    }
}

// Some CRTs name only a few modes and say that everything within their frequencies works.
static VOID AddRange(_Inout_ LIST* List, _In_reads_(18) const UCHAR* d)
{
    PAGED_CODE();

    const ULONG MinV = d[5] + ((d[4] & 3) == 3 ? 255 : 0), MaxV = d[6] + (d[4] & 2 ? 255 : 0);
    const ULONG MinH = d[7] + ((d[4] & 12) == 12 ? 255 : 0), MaxH = d[8] + (d[4] & 8 ? 255 : 0);
    const ULONG MaxClock = d[9] == 0 || d[9] == 255 ? 0xFFFFFFFF : d[9] * 10000u;
    ULONG Width = 0, Height = 0;
    for (ULONG i = 0; i < List->Modes->Count; ++i)
    {
        Width = max(Width, List->Modes->List[i].HActive);
        Height = max(Height, List->Modes->List[i].VActive);
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_MoreTimings); ++i)
    {
        const INTEL_DISPLAY_TIMING* t = &g_MoreTimings[i];
        const ULONG Hz = IntelHwRefreshRate(t), Lines = t->PixelClockKHz * 10 / t->HTotal; // In 100 Hz
        // Never a bigger picture than the monitor names itself
        if (t->HActive > Width || t->VActive > Height || IsReduced(t) || t->PixelClockKHz > MaxClock ||
            Hz < MinV || Hz > MaxV || Lines < MinH * 10 || Lines > MaxH * 10) continue;
        AddMode(List, t);
    }
}

// How far a mode is from the usual 60 Hz. Every progressive one is better than an interlaced one.
static ULONG From60(_In_ const INTEL_DISPLAY_TIMING* t)
{
    PAGED_CODE();
    const ULONG Hz = IntelHwRefreshRate(t);
    return (Hz > 60 ? Hz - 60 : 60 - Hz) + (t->Interlaced ? 1000 : 0);
}

// By size, and the best one of each size first, because IntelHwFindMode takes that
static BOOLEAN ComesBefore(_In_ const INTEL_DISPLAY_TIMING* a, _In_ const INTEL_DISPLAY_TIMING* b)
{
    PAGED_CODE();

    if (a->HActive != b->HActive) return a->HActive < b->HActive;
    if (a->VActive != b->VActive) return a->VActive < b->VActive;
    if (a->Preferred != b->Preferred) return a->Preferred;
    return From60(a) < From60(b);
}

static VOID SortModes(_Inout_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    for (ULONG i = 1; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING t = Modes->List[i];
        ULONG k = i;
        for (; k && ComesBefore(&t, &Modes->List[k - 1]); --k) Modes->List[k] = Modes->List[k - 1];
        Modes->List[k] = t;
    }
}

VOID IntelHwEdidModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_reads_(INTEL_EDID_SIZE) const UCHAR* Edid,
                      _In_reads_(CommonCount) const INTEL_DISPLAY_TIMING* Common, _In_ ULONG CommonCount, _Inout_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    LIST List = { Modes, IntelHwMaxClock(Dev, Monitor) };
    if (Dev->MonitorPorts[Monitor] == INTEL_PORT_DVI && !Dev->Dp.There) List.MaxClock = min(List.MaxClock, DVI_MAX_KHZ);
    const UCHAR Revision = Edid[19];
    const BOOLEAN Extended = IntelHwHasExtension(Edid);
    Modes->Count = 0;

    // The first one is the preferred one, if it can be sent. Many TVs name an interlaced mode first, but text
    // flickers with it, so the first progressive one counts.
    for (ULONG d = 54; d < 126; d += 18)
        if (Edid[d] || Edid[d + 1]) AddDetailed(&List, Edid + d);
    if (Extended) AddExtension(&List, Edid + 128, Revision);
    ULONG Best = 0;
    while (Best < Modes->Count && Modes->List[Best].Interlaced) ++Best;
    const BOOLEAN Named = Best < Modes->Count;
    if (!Named) Best = 0;

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Established); ++i)
        if (Edid[35 + i / 8] >> (7 - i % 8) & 1) AddListed(&List, &g_Established[i]);
    for (ULONG i = 38; i < 54; i += 2) AddStandard(&List, Edid + i, Revision);
    for (ULONG d = 54; d < 126; d += 18)
    {
        const UCHAR* e = Edid + d;
        if (e[0] || e[1] || e[2]) continue;
        if (e[3] == 0xFA)
            for (ULONG i = 5; i < 17; i += 2) AddStandard(&List, e + i, Revision);
        if (e[3] == 0xF7)
            for (ULONG i = 0; i < RTL_NUMBER_OF(g_Established3); ++i)
                if (e[6 + i / 8] >> (7 - i % 8) & 1) AddListed(&List, &g_Established3[i]);
    }
    for (ULONG d = 54; d < 126 && (Edid[24] & 1); d += 18)
        if (!Edid[d] && !Edid[d + 1] && !Edid[d + 2] && Edid[d + 3] == 0xFD) AddRange(&List, Edid + d);

    for (ULONG i = 1; i < Modes->Count && !Named; ++i)
    {
        const INTEL_DISPLAY_TIMING* a = &Modes->List[i];
        const INTEL_DISPLAY_TIMING* b = &Modes->List[Best];
        const ULONG Area = a->HActive * a->VActive, Most = b->HActive * b->VActive;
        const BOOLEAN Better = a->Interlaced != b->Interlaced ? b->Interlaced : Area > Most || (Area == Most && From60(a) < From60(b));
        if (Better) Best = i;
    }
    const BOOLEAN Any = Modes->Count != 0 && !Modes->List[Best].Interlaced;
    if (Any) Modes->List[Best].Preferred = TRUE;
    Modes->Native = Any && Named;

    // These are always there.
    for (ULONG i = 0; i < CommonCount; ++i)
    {
        AddMode(&List, &Common[i]);
        if (!Any && Common[i].Preferred) Modes->List[Modes->Count - 1].Preferred = TRUE;
    }

    SortModes(Modes);
    const INTEL_DISPLAY_TIMING* p = IntelHwPreferredMode(Modes);
    IGFX_LOG_INFO("EDID%s: %lu modes, preferred %lux%lu @ %lu kHz", Extended ? " with extension" : "", Modes->Count,
                  p->HActive, p->VActive, p->PixelClockKHz);
}

static BOOLEAN IsSmaller(_In_ const INTEL_DISPLAY_TIMING* t, _In_ const INTEL_DISPLAY_TIMING* Full)
{
    PAGED_CODE();
    return t->HActive <= Full->HActive && t->VActive <= Full->VActive && (t->HActive != Full->HActive || t->VActive != Full->VActive);
}

BOOLEAN IntelHwScaleMode(_In_ const INTEL_MODES* Modes, _Inout_ INTEL_DISPLAY_TIMING* Mode)
{
    PAGED_CODE();

    const INTEL_DISPLAY_TIMING* Own = IntelHwPreferredMode(Modes);
    if (Mode->Interlaced || !IsSmaller(Mode, Own)) return FALSE;
    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING* Full = &Modes->List[i];
        if (Full->HActive != Own->HActive || Full->VActive != Own->VActive || Full->Interlaced ||
            IntelHwRefreshRate(Full) != IntelHwRefreshRate(Mode)) continue;
        const ULONG Width = Mode->HActive, Height = Mode->VActive;
        *Mode = *Full;
        Mode->HActive = Width;
        Mode->VActive = Height;
        Mode->ScreenWidth = (USHORT)Full->HActive;
        Mode->ScreenHeight = (USHORT)Full->VActive;
        Mode->Preferred = FALSE;
        return TRUE;
    }
    return FALSE;
}

VOID IntelHwScaleModes(_Inout_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    // More refresh rates and sizes than any known monitor has. What is beyond that is left out.
    INTEL_DISPLAY_TIMING Full[8];
    struct { USHORT Width, Height; } Sizes[48];
    ULONG FullCount = 0, SizeCount = 0, Kept = 0;
    const INTEL_DISPLAY_TIMING Own = *IntelHwPreferredMode(Modes);
    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING t = Modes->List[i];
        if (!IsSmaller(&t, &Own))
        {
            // The scaler does not work with interlaced signals.
            if (t.HActive == Own.HActive && t.VActive == Own.VActive && !t.Interlaced && FullCount < RTL_NUMBER_OF(Full)) Full[FullCount++] = t;
            Modes->List[Kept++] = t;
            continue;
        }
        ULONG k = 0;
        while (k < SizeCount && (Sizes[k].Width != t.HActive || Sizes[k].Height != t.VActive)) ++k;
        if (k < SizeCount || SizeCount == RTL_NUMBER_OF(Sizes) || t.Interlaced) continue;
        Sizes[SizeCount].Width = (USHORT)t.HActive;
        Sizes[SizeCount++].Height = (USHORT)t.VActive;
    }
    Modes->Count = Kept;
    // The best refresh rate comes first, so every size has at least that one if there is no room for all.
    for (ULONG r = 0; r < FullCount; ++r)
        for (ULONG k = 0; k < SizeCount && Modes->Count < INTEL_MAX_MODES - IGFX_CUSTOM_MODES; ++k)
        {
            INTEL_DISPLAY_TIMING* m = &Modes->List[Modes->Count++];
            *m = Full[r];
            m->HActive = Sizes[k].Width;
            m->VActive = Sizes[k].Height;
            m->ScreenWidth = (USHORT)Own.HActive;
            m->ScreenHeight = (USHORT)Own.VActive;
            m->Pitch = IgfxPitch(m->HActive * 4);
            m->Preferred = FALSE;
        }
    SortModes(Modes);
    IGFX_LOG_INFO("%lu display modes, %lu sizes scaled to %lux%lu with %lu refresh rates", Modes->Count, SizeCount, Own.HActive, Own.VActive, FullCount);
}
