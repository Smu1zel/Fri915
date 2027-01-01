/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_hw.cxx

Abstract:

    Generation-agnostic Intel GPU detection, PCI config reading, fallback
    VESA/CEA mode table for EDID-less displays, and generation backend dispatch.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "intel_hw.hxx"
#include "gen3/gen3_hw.hxx"
#include "gen3/gen3_tv.hxx"
#include "gen3/gen3_sdvo.hxx"
#include "gen4/gen4_hw.hxx"
#include "gen4/gen4_dp.hxx"
#include "gen5/gen5_hw.hxx"

#pragma code_seg("PAGE")

static const INTEL_CHIP_INFO g_IntelChipTable[] =
{
    // Columns: device, generation, mobile, Pineview, GTT BAR, graphics-address HWS, DPLL multiplier, panel, TV encoder, name.
    // Every Gen 3 part exposes the GTT through its own PCI BAR (BAR 3).

    // Gen 3 (GMA 900 / 915 family)
    { PCI_DEVICE_ID_INTEL_915G,   INTEL_GEN_3, FALSE, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE, "Intel GMA 900 (915G/GV)" },
    { PCI_DEVICE_ID_INTEL_E7221,  INTEL_GEN_3, FALSE, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE, "Intel GMA 900 (E7221)" },
    { PCI_DEVICE_ID_INTEL_915GM,  INTEL_GEN_3, TRUE,  FALSE, TRUE, FALSE, FALSE, TRUE,  TRUE,  "Intel GMA 900 (915GM)" },

    // Gen 3 (GMA 950 / 945 family)
    { PCI_DEVICE_ID_INTEL_945G,   INTEL_GEN_3, FALSE, FALSE, TRUE, FALSE, TRUE,  FALSE, FALSE, "Intel GMA 950 (945G)" },
    { PCI_DEVICE_ID_INTEL_945GM,  INTEL_GEN_3, TRUE,  FALSE, TRUE, FALSE, TRUE,  TRUE,  TRUE,  "Intel GMA 950 (945GM)" },
    { PCI_DEVICE_ID_INTEL_945GME, INTEL_GEN_3, TRUE,  FALSE, TRUE, FALSE, TRUE,  TRUE,  TRUE,  "Intel GMA 950 (945GME)" },

    // Gen 3.5 (G33 family / Pineview). HWS_PGA takes a GTT offset, not a physical address.
    { PCI_DEVICE_ID_INTEL_G33_D,  INTEL_GEN_3, FALSE, FALSE, TRUE, TRUE,  TRUE,  FALSE, FALSE, "Intel GMA 3100 (G33)" },
    { PCI_DEVICE_ID_INTEL_Q35_D,  INTEL_GEN_3, FALSE, FALSE, TRUE, TRUE,  TRUE,  FALSE, FALSE, "Intel GMA 3100 (Q35)" },
    { PCI_DEVICE_ID_INTEL_Q33_D,  INTEL_GEN_3, FALSE, FALSE, TRUE, TRUE,  TRUE,  FALSE, FALSE, "Intel GMA 3100 (Q33)" },
    { PCI_DEVICE_ID_INTEL_PNV_D,  INTEL_GEN_3, FALSE, TRUE,  TRUE, TRUE,  TRUE,  TRUE,  FALSE, "Intel GMA 3150 (Pineview Desktop)" },
    { PCI_DEVICE_ID_INTEL_PNV_M,  INTEL_GEN_3, TRUE,  TRUE,  TRUE, TRUE,  TRUE,  TRUE,  FALSE, "Intel GMA 3150 (Pineview Mobile)" },

    // Gen 4 (965 family). The page table is in the same BAR as the registers. The mobile chips do have a TV
    // encoder, but nothing drives it yet.
    { PCI_DEVICE_ID_INTEL_946GZ,  INTEL_GEN_4, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, "Intel GMA 3000 (946GZ)" },
    { PCI_DEVICE_ID_INTEL_Q965,   INTEL_GEN_4, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, "Intel GMA 3000 (Q965)" },
    { PCI_DEVICE_ID_INTEL_G965,   INTEL_GEN_4, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, "Intel GMA X3000 (G965)" },
    { PCI_DEVICE_ID_INTEL_G35,    INTEL_GEN_4, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, "Intel GMA X3500 (G35)" },
    { PCI_DEVICE_ID_INTEL_GM965,  INTEL_GEN_4, TRUE,  FALSE, FALSE, FALSE, TRUE, TRUE,  FALSE, "Intel GMA X3100 (GM965)" },
    { PCI_DEVICE_ID_INTEL_GME965, INTEL_GEN_4, TRUE,  FALSE, FALSE, FALSE, TRUE, TRUE,  FALSE, "Intel GMA X3100 (GME965)" },

    // The 4 series, see IntelIs4Series
    { PCI_DEVICE_ID_INTEL_4_E,    INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (4 series)" },
    { PCI_DEVICE_ID_INTEL_Q45,    INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (Q43/Q45)" },
    { PCI_DEVICE_ID_INTEL_G45,    INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (G43/G45)" },
    { PCI_DEVICE_ID_INTEL_G41,    INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (G41)" },
    { PCI_DEVICE_ID_INTEL_B43,    INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (B43)" },
    { PCI_DEVICE_ID_INTEL_B43_2,  INTEL_GEN_4, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel GMA X4500 (B43)" },
    { PCI_DEVICE_ID_INTEL_GM45,   INTEL_GEN_4, TRUE,  FALSE, FALSE, TRUE,  TRUE, TRUE,  FALSE, "Intel GMA 4500MHD (GM45)" },

    // Gen 5 (HD Graphics of the first Core processors, Westmere). Registers and page table as on the 4 series.
    { PCI_DEVICE_ID_INTEL_ILK_D,  INTEL_GEN_5, FALSE, FALSE, FALSE, TRUE,  TRUE, FALSE, FALSE, "Intel HD Graphics (Westmere)" },
    { PCI_DEVICE_ID_INTEL_ILK_M,  INTEL_GEN_5, TRUE,  FALSE, FALSE, TRUE,  TRUE, TRUE,  FALSE, "Intel HD Graphics (Westmere Mobile)" },
};

// Standard VESA DMT / CEA modes at 60 Hz. A display without an EDID is offered all of them,
// because some TVs take only one: the user picks it once and Windows remembers it.
// 1024x768 stays the default. With an EDID the first few accompany the monitor's own modes.
#define INTEL_COMMON_MODES 4

static const INTEL_DISPLAY_TIMING g_StandardModes[] =
{
    // PixelClk, HAct, HSyncS, HSyncE, HTot, VAct, VSyncS, VSyncE, VTot, HPos,  VPos,  Pref
    {  25175,     640,   656,    752,   800,  480,   490,    492,   525, FALSE, FALSE, FALSE },
    {  40000,     800,   840,    968,  1056,  600,   601,    605,   628, TRUE,  TRUE,  FALSE },
    {  65000,    1024,  1048,   1184,  1344,  768,   771,    777,   806, FALSE, FALSE, TRUE  },
    {  74250,    1280,  1390,   1430,  1650,  720,   725,    730,   750, TRUE,  TRUE,  FALSE },
    {  79500,    1280,  1344,   1472,  1664,  768,   771,    778,   798, FALSE, TRUE,  FALSE },
    {  83500,    1280,  1352,   1480,  1680,  800,   803,    809,   831, FALSE, TRUE,  FALSE },
    { 108000,    1280,  1376,   1488,  1800,  960,   961,    964,  1000, TRUE,  TRUE,  FALSE },
    { 108000,    1280,  1328,   1440,  1688, 1024,  1025,   1028,  1066, TRUE,  TRUE,  FALSE },
    {  85500,    1360,  1424,   1536,  1792,  768,   771,    777,   795, TRUE,  TRUE,  FALSE },
    { 121750,    1400,  1488,   1632,  1864, 1050,  1053,   1057,  1089, FALSE, TRUE,  FALSE },
    { 106500,    1440,  1520,   1672,  1904,  900,   903,    909,   934, FALSE, TRUE,  FALSE },
    { 108000,    1600,  1624,   1704,  1800,  900,   901,    904,  1000, TRUE,  TRUE,  FALSE },
    { 162000,    1600,  1664,   1856,  2160, 1200,  1201,   1204,  1250, TRUE,  TRUE,  FALSE },
    { 146250,    1680,  1784,   1960,  2240, 1050,  1053,   1059,  1089, FALSE, TRUE,  FALSE },
    { 148500,    1920,  2008,   2052,  2200, 1080,  1084,   1089,  1125, TRUE,  TRUE,  FALSE },
    { 154000,    1920,  1968,   2000,  2080, 1200,  1203,   1209,  1235, TRUE,  FALSE, FALSE },
};

C_ASSERT(INTEL_MAX_MODES - IGFX_CUSTOM_MODES > RTL_NUMBER_OF(g_StandardModes));

const INTEL_DISPLAY_TIMING* IntelHwFindMode(_In_ const INTEL_MODES* Modes, _In_ ULONG Width, _In_ ULONG Height)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING* m = &Modes->List[i];
        if (m->HActive == Width && m->VActive == Height) return m;
    }
    return NULL;
}

const INTEL_DISPLAY_TIMING* IntelHwPreferredMode(_In_ const INTEL_MODES* Modes)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        if (Modes->List[i].Preferred) return &Modes->List[i];
    }
    return &Modes->List[0];
}

const INTEL_DISPLAY_TIMING* IntelHwFindSignal(_In_ const INTEL_MODES* Modes, _In_ ULONG Width, _In_ ULONG Height, _In_ ULONG HTotal, _In_ ULONG VTotal, _In_ ULONG ClockKHz, _In_ BOOLEAN Interlaced)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING* m = &Modes->List[i];
        if (m->HActive == Width && m->VActive == Height && m->HTotal == HTotal && m->VTotal == VTotal &&
            m->PixelClockKHz == ClockKHz && m->Interlaced == Interlaced) return m;
    }
    return IntelHwFindMode(Modes, Width, Height);
}

BOOLEAN IntelHwSameMode(_In_ const INTEL_DISPLAY_TIMING* a, _In_ const INTEL_DISPLAY_TIMING* b)
{
    PAGED_CODE();
    return a->HActive == b->HActive && a->VActive == b->VActive && a->HTotal == b->HTotal && a->VTotal == b->VTotal &&
           a->PixelClockKHz == b->PixelClockKHz && a->Interlaced == b->Interlaced &&
           a->ScreenWidth == b->ScreenWidth && a->ScreenHeight == b->ScreenHeight;
}

static BOOLEAN HasSameMode(_In_ const INTEL_MODES* Modes, _In_ const INTEL_DISPLAY_TIMING* Mode)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Modes->Count; ++i)
        if (IntelHwSameMode(&Modes->List[i], Mode)) return TRUE;
    return FALSE;
}

// Of all signals that a monitor knows for a size, the one that others most likely take as well
static const INTEL_DISPLAY_TIMING* SafestSignal(_In_ const INTEL_MODES* Modes, _In_ ULONG Width, _In_ ULONG Height)
{
    PAGED_CODE();

    const INTEL_DISPLAY_TIMING* Best = NULL;
    ULONG BestOff = 0;
    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING* m = &Modes->List[i];
        if (m->HActive != Width || m->VActive != Height) continue;
        const ULONG Hz = IntelHwRefreshRate(m), Off = (Hz > 60 ? Hz - 60 : 60 - Hz) + (m->Interlaced ? 500 : 0) + (m->Custom ? 1000 : 0);
        if (Best && Off >= BestOff) continue;
        Best = m;
        BestOff = Off;
    }
    return Best;
}

VOID IntelHwSharedModes(_In_ const INTEL_MODES* First, _In_ const INTEL_MODES* Second, _Out_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    const INTEL_DISPLAY_TIMING* Own = IntelHwPreferredMode(First);
    const INTEL_DISPLAY_TIMING* Theirs = IntelHwPreferredMode(Second);
    ULONG best = 0, wanted = 0;
    Modes->Count = 0;
    for (ULONG i = 0; i < First->Count; ++i)
    {
        const INTEL_DISPLAY_TIMING* a = &First->List[i];
        if (!IntelHwFindMode(Second, a->HActive, a->VActive)) continue;
        // The second monitor may not take a signal that only the first one knows. If they have none in
        // common for this size, one stays on offer.
        if (!HasSameMode(Second, a))
        {
            BOOLEAN Common = FALSE;
            for (ULONG k = 0; k < First->Count && !Common; ++k)
                Common = First->List[k].HActive == a->HActive && First->List[k].VActive == a->VActive && HasSameMode(Second, &First->List[k]);
            if (Common || a != SafestSignal(First, a->HActive, a->VActive)) continue;
        }
        INTEL_DISPLAY_TIMING* m = &Modes->List[Modes->Count];
        *m = *a;
        m->Preferred = FALSE;
        // The size of the first monitor, else of the second, else 1024x768
        const ULONG rank = a->HActive == Own->HActive && a->VActive == Own->VActive ? 4 :
                           a->HActive == Theirs->HActive && a->VActive == Theirs->VActive ? 3 : a->HActive == 1024 && a->VActive == 768 ? 2 : 1;
        if (rank > best || (rank == best && a->Preferred))
        {
            best = rank;
            wanted = Modes->Count;
        }
        ++Modes->Count;
    }
    if (Modes->Count) Modes->List[wanted].Preferred = TRUE;
}
const INTEL_DISPLAY_TIMING* IntelHwFindStandardTiming(_In_ ULONG Width, _In_ ULONG Height)
{
    PAGED_CODE();

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_StandardModes); ++i)
    {
        if (g_StandardModes[i].HActive == Width && g_StandardModes[i].VActive == Height) return &g_StandardModes[i];
    }
    return NULL;
}

NTSTATUS IntelHwFixTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->FixTiming == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }
    return Dev->Ops->FixTiming(Dev, Timing);
}

BOOLEAN IntelHwWatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Initialized && Dev->Ops->WatchMonitors && Dev->Ops->WatchMonitors(Dev);
}

ULONG IntelHwSeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Initialized && Dev->Ops->SeenMonitors ? Dev->Ops->SeenMonitors(Dev) : 0;
}

BOOLEAN IntelHwFindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors)
{
    PAGED_CODE();
    RtlZeroMemory(Monitors, INTEL_MAX_MONITORS * sizeof(*Monitors));
    return Dev->Initialized && Dev->Ops->FindMonitors && Dev->Ops->FindMonitors(Dev, Monitors);
}

NTSTATUS IntelHwDdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();
    if (!Bus) return STATUS_GRAPHICS_I2C_NOT_SUPPORTED;
    if (!Dev->Powered) return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    return Gen4DpIsBus(Dev, Bus) ? Gen4DpDdcWrite(Dev, Data, Size) : Gen3DdcWrite(Dev, Bus, Data, Size);
}

NTSTATUS IntelHwDdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();
    if (!Bus) return STATUS_GRAPHICS_I2C_NOT_SUPPORTED;
    if (!Dev->Powered) return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    return Gen4DpIsBus(Dev, Bus) ? Gen4DpDdcRead(Dev, Counted, Data, Size) : Gen3DdcRead(Dev, Bus, Counted, Data, Size);
}

static VOID SetupFixedModes(_In_ const INTEL_DISPLAY_TIMING* Fixed, _Out_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    Modes->List[0] = *Fixed;
    Modes->Count = 1;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_StandardModes); ++i)
    {
        const INTEL_DISPLAY_TIMING* s = &g_StandardModes[i];
        if (s->HActive > Fixed->HActive || s->VActive > Fixed->VActive ||
            (s->HActive == Fixed->HActive && s->VActive == Fixed->VActive)) continue;
        // The output keeps its clock and totals, so all modes have the same refresh rate.
        INTEL_DISPLAY_TIMING* m = &Modes->List[Modes->Count++];
        *m = *Fixed;
        m->HActive = s->HActive;
        m->VActive = s->VActive;
    }
    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        Modes->List[i].Pitch = IgfxPitch(Modes->List[i].HActive * 4);
        Modes->List[i].BitsPerPixel = 32;
        Modes->List[i].Preferred = i == 0;
    }
    IGFX_LOG_INFO("%lu display modes on a fixed %lux%lu", Modes->Count, Fixed->HActive, Fixed->VActive);
}

VOID IntelHwSetupModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_reads_opt_(INTEL_EDID_SIZE) const UCHAR* Edid, _Out_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    const BOOLEAN Panel = Dev->MonitorPorts[Monitor] == INTEL_PORT_PANEL;
    Modes->Native = FALSE;
    if (Dev->MonitorPorts[Monitor] == INTEL_PORT_TV)
    {
        Gen3TvModes(Dev, Modes);
        return;
    }
    if (Panel || Dev->Fixed)
    {
        SetupFixedModes(Panel ? &Dev->PanelTiming : &Dev->FixedTiming, Modes);
        return;
    }

    if (Edid)
    {
        IntelHwEdidModes(Dev, Monitor, Edid, g_StandardModes, INTEL_COMMON_MODES, Modes);
        return;
    }
    Modes->Count = RTL_NUMBER_OF(g_StandardModes);
    for (ULONG i = 0; i < Modes->Count; ++i)
    {
        Modes->List[i] = g_StandardModes[i];
        Modes->List[i].Pitch = IgfxPitch(Modes->List[i].HActive * 4);
        Modes->List[i].BitsPerPixel = 32;
    }
    IGFX_LOG_INFO("%lu display modes without EDID", Modes->Count);}

ULONG IntelHwMaxClock(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor)
{
    PAGED_CODE();
    // DisplayPort has neither the limits of the analog port nor those of an encoder, only those of the link
    // and of the display engine itself.
    if (Dev->MonitorPorts[Monitor] == INTEL_PORT_DVI && Dev->Dp.There) return min(Dev->Dp.MaxClockKHz, Dev->CoreClockKHz * 9 / 10);
    // Pipe B cannot send pixels in pairs. See Gen3SetMode.
    return min(210000, Dev->CoreClockKHz * 9 / 10 * (Dev->PipeCount > 1 ? 1 : 2));
}

BOOLEAN IntelHwCheckTiming(_In_ const IGFX_TIMING* t, _In_ ULONG MaxClockKHz)
{
    PAGED_CODE();

    // The registers have room for more, but not the messages to an SDVO encoder.
    if (t->ClockKHz < 25000 || t->ClockKHz > MaxClockKHz || t->HActive > 2048 || t->VActive > 1536 || t->HTotal > 4096 || t->VTotal > 4096 ||
        t->HSyncStart < t->HActive || t->HSyncEnd <= t->HSyncStart || t->HSyncEnd > t->HTotal || t->HTotal < t->HActive + 16 ||
        t->VSyncStart < t->VActive || t->VSyncEnd <= t->VSyncStart || t->VSyncEnd > t->VTotal || t->VTotal < t->VActive + 2 ||
        t->HSyncStart - t->HActive > 1023 || t->HSyncEnd - t->HSyncStart > 1023 ||
        t->VSyncStart - t->VActive > 255 || t->VSyncEnd - t->VSyncStart > 63 ||
        ((t->HActive | t->Left | t->Right) & 1) || (t->Flags & ~(IGFX_TIMING_HSYNC_POSITIVE | IGFX_TIMING_VSYNC_POSITIVE | IGFX_TIMING_INTERLACED)) ||
        t->Left + t->Right + 640 > t->HActive || t->Top + t->Bottom + 480 > t->VActive) return FALSE;
    const BOOLEAN Interlaced = (t->Flags & IGFX_TIMING_INTERLACED) != 0;
    if (Interlaced && (!(t->VTotal & 1) || ((t->VActive | t->Top | t->Bottom) & 1))) return FALSE;
    const ULONG MilliHz = (ULONG)((ULONGLONG)t->ClockKHz * (Interlaced ? 2000000 : 1000000) / ((ULONG)t->HTotal * t->VTotal));
    return MilliHz >= 23000 && MilliHz <= 240000;
}

VOID IntelHwAddCustomModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_ const IGFX_MONITOR_SETTINGS* Settings, _Inout_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    if (Dev->MonitorPorts[Monitor] == INTEL_PORT_TV) return;
    const INTEL_DISPLAY_TIMING* Only = Dev->MonitorPorts[Monitor] == INTEL_PORT_PANEL ? &Dev->PanelTiming : Dev->Fixed ? &Dev->FixedTiming : NULL;
    const ULONG MaxClock = IntelHwMaxClock(Dev, Monitor);
    const BOOLEAN Scale = Modes->Native && Settings->Scaling != IGFX_SCALE_MONITOR && IntelCanScale(Dev, Monitor);
    if (Scale) IntelHwScaleModes(Modes);
    for (ULONG i = 0; i < min(Settings->Count, IGFX_CUSTOM_MODES); ++i)
    {
        const IGFX_TIMING& t = Settings->Modes[i];
        if (!IntelHwCheckTiming(&t, MaxClock)) continue;
        INTEL_DISPLAY_TIMING m;
        RtlZeroMemory(&m, sizeof(m));
        m.HActive = t.HActive - t.Left - t.Right;
        m.VActive = t.VActive - t.Top - t.Bottom;
        if (Only)
        {
            const ULONG Width = m.HActive, Height = m.VActive;
            if (Width > Only->HActive || Height > Only->VActive || IntelHwFindMode(Modes, Width, Height)) continue;
            m = *Only;
            m.HActive = Width;
            m.VActive = Height;
            m.Preferred = FALSE;
        }
        else
        {
            m.PixelClockKHz = t.ClockKHz;
            m.HSyncStart = t.HSyncStart - t.Left;
            m.HSyncEnd = t.HSyncEnd - t.Left;
            m.HTotal = t.HTotal;
            m.VSyncStart = t.VSyncStart - t.Top;
            m.VSyncEnd = t.VSyncEnd - t.Top;
            m.VTotal = t.VTotal;
            m.HSyncPositive = (t.Flags & IGFX_TIMING_HSYNC_POSITIVE) != 0;
            m.VSyncPositive = (t.Flags & IGFX_TIMING_VSYNC_POSITIVE) != 0;
            m.Interlaced = (t.Flags & IGFX_TIMING_INTERLACED) != 0;
            m.Left = t.Left;
            m.Right = t.Right;
            m.Top = t.Top;
            m.Bottom = t.Bottom;
            // One with borders already has the size that the user wants on the screen. One with a refresh rate
            // that the monitor does not name for its own resolution keeps its signal too.
            if (Scale && !(t.Left | t.Right | t.Top | t.Bottom)) IntelHwScaleMode(Modes, &m);
        }
        m.Pitch = IgfxPitch(m.HActive * 4);
        m.BitsPerPixel = 32;
        m.Custom = TRUE;
        ULONG Slot = 0;
        while (Slot < Modes->Count && (Modes->List[Slot].HActive != m.HActive || Modes->List[Slot].VActive != m.VActive ||
                                       Modes->List[Slot].Interlaced != m.Interlaced ||
                                       IntelHwRefreshRate(&Modes->List[Slot]) != IntelHwRefreshRate(&m))) ++Slot;
        if (Slot == INTEL_MAX_MODES) break;
        if (Slot == Modes->Count) ++Modes->Count;
        else m.Preferred = Modes->List[Slot].Preferred;
        Modes->List[Slot] = m;
        IGFX_LOG_INFO("Custom mode %lux%lu @ %lu Hz%s, %lu kHz", m.HActive, m.VActive, IntelHwRefreshRate(&m), m.Interlaced ? ", interlaced" : "", m.PixelClockKHz);
    }
    // The mode of the screen itself needs no scaling. Without this value there, another choice does not
    // interrupt its picture.
    const UCHAR Scaling = (UCHAR)(Settings->Scaling == IGFX_SCALE_MONITOR ? IGFX_SCALE_ASPECT : Settings->Scaling);
    for (ULONG i = 0; i < Modes->Count; ++i)
        if (Only ? Modes->List[i].HActive != Only->HActive || Modes->List[i].VActive != Only->VActive : Modes->List[i].ScreenWidth != 0)
            Modes->List[i].Scaling = Scaling;
}

BOOLEAN IntelHwSetTv(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const IGFX_TV_SETTINGS* Settings)
{
    PAGED_CODE();
    return Gen3TvSetPicture(Dev, Settings);
}

ULONG IntelHwTvControls(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Initialized ? Gen3TvControls(Dev) : 0;
}

const INTEL_CHIP_INFO* IntelHwLookupChip(_In_ USHORT DeviceId)
{
    PAGED_CODE();

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_IntelChipTable); ++i)
    {
        if (g_IntelChipTable[i].DeviceId == DeviceId)
        {
            return &g_IntelChipTable[i];
        }
    }

    return NULL;
}

NTSTATUS IntelHwInitialize(_Inout_ INTEL_HW_DEVICE*         Dev,
                           _In_    const DXGKRNL_INTERFACE* DxgkInterface,
                           _In_    const DXGK_DEVICE_INFO*  DeviceInfo)
{
    PAGED_CODE();

    if ((Dev == NULL) || (DxgkInterface == NULL) || (DeviceInfo == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Dev, sizeof(*Dev));
    Dev->DxgkInterface = *DxgkInterface;
    KeInitializeSpinLock(&Dev->FlipLock);
    ExInitializeFastMutex(&Dev->ShadowMutex);
    ExInitializeFastMutex(&Dev->OverlayMutex);
    ExInitializeFastMutex(&Dev->PaletteMutex);
    ExInitializeFastMutex(&Dev->CursorMutex);
    Dev->PipeCount = 1;

    // Read standard PCI configuration header (first 64 bytes)
    PCI_COMMON_HEADER PciHeader;
    RtlZeroMemory(&PciHeader, sizeof(PciHeader));

    ULONG BytesRead = 0;
    NTSTATUS Status = DxgkInterface->DxgkCbReadDeviceSpace(
        DxgkInterface->DeviceHandle,
        DXGK_WHICHSPACE_CONFIG,
        &PciHeader,
        0,
        sizeof(PciHeader),
        &BytesRead);

    if (!NT_SUCCESS(Status) || (BytesRead < sizeof(PciHeader)))
    {
        IGFX_LOG_ERR("DxgkCbReadDeviceSpace(CONFIG) failed: 0x%08X (bytes=%lu)", Status, BytesRead);
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    }

    Dev->VendorId   = PciHeader.VendorID;
    Dev->DeviceId   = PciHeader.DeviceID;
    Dev->RevisionId = PciHeader.RevisionID;
    Dev->SubsysId   = ((ULONG)PciHeader.u.type0.SubSystemID << 16) | PciHeader.u.type0.SubVendorID;

    if (!NT_SUCCESS(DxgkInterface->DxgkCbReadDeviceSpace(DxgkInterface->DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                         &Dev->Gcfgc, 0xF0, sizeof(Dev->Gcfgc), &BytesRead)) ||
        BytesRead < sizeof(Dev->Gcfgc)) Dev->Gcfgc = 0;
    if (!NT_SUCCESS(DxgkInterface->DxgkCbReadDeviceSpace(DxgkInterface->DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                         &Dev->Ggc, 0x52, sizeof(Dev->Ggc), &BytesRead)) ||
        BytesRead < sizeof(Dev->Ggc)) Dev->Ggc = 0;
    if (!NT_SUCCESS(DxgkInterface->DxgkCbReadDeviceSpace(DxgkInterface->DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                         &Dev->StolenBase, 0x5C, sizeof(Dev->StolenBase), &BytesRead)) ||
        BytesRead < sizeof(Dev->StolenBase)) Dev->StolenBase = 0;

    IGFX_LOG_INFO("Probed PCI device VEN_%04X&DEV_%04X (Rev 0x%02X, Subsys 0x%08X)",
                  Dev->VendorId, Dev->DeviceId, Dev->RevisionId, Dev->SubsysId);

    if (Dev->VendorId != INTEL_PCI_VENDOR_ID)
    {
        IGFX_LOG_ERR("Unsupported PCI vendor 0x%04X (expected 0x%04X)", Dev->VendorId, INTEL_PCI_VENDOR_ID);
        return STATUS_GRAPHICS_DRIVER_MISMATCH;
    }

    Dev->ChipInfo = IntelHwLookupChip(Dev->DeviceId);
    if (Dev->ChipInfo == NULL)
    {
        IGFX_LOG_ERR("Unsupported Intel PCI Device ID 0x%04X", Dev->DeviceId);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Matched hardware: %s (Gen %d)", Dev->ChipInfo->Name, Dev->ChipInfo->Generation);

    switch (Dev->ChipInfo->Generation)
    {
        case INTEL_GEN_3:
            Dev->Ops = Gen3GetHwOps();
            break;

        case INTEL_GEN_4:
            Dev->Ops = Gen4GetHwOps();
            break;

        case INTEL_GEN_5:
            Dev->Ops = Gen5GetHwOps();
            break;

        default:
            IGFX_LOG_ERR("No backend ops registered for Intel Gen %d", Dev->ChipInfo->Generation);
            return STATUS_NOT_SUPPORTED;
    }

    if ((Dev->Ops == NULL) || (Dev->Ops->Init == NULL))
    {
        return STATUS_NOT_IMPLEMENTED;
    }

    Status = Dev->Ops->Init(Dev, DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        IGFX_LOG_ERR("Hardware backend Init failed: 0x%08X", Status);
        IntelHwCleanup(Dev);
        return Status;
    }

    Dev->Initialized = TRUE;
    return STATUS_SUCCESS;
}

VOID IntelHwCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev == NULL)
    {
        return;
    }

    if ((Dev->Ops != NULL) && (Dev->Ops->Cleanup != NULL))
    {
        Dev->Ops->Cleanup(Dev);
    }

    Dev->Initialized = FALSE;
}

VOID IntelHwDumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->DumpState != NULL))
    {
        Dev->Ops->DumpState(Dev);
    }
}

NTSTATUS IntelHwSetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                        _In_    ULONG                       Pipe,
                        _In_    ULONG                       Ports,
                        _In_    const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetMode == NULL) || (Timing == NULL) ||
        (Pipe >= Dev->PipeCount) || (Ports == 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Dev->Ops->SetMode(Dev, Pipe, Ports, Timing);
}

NTSTATUS IntelHwRetime(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->Retime == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_NOT_SUPPORTED;
    }
    return Dev->Ops->Retime(Dev, Pipe, Timing);
}

VOID IntelHwSetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->SetPower != NULL))
    {
        Dev->Ops->SetPower(Dev, On, KeepDisplay);
    }
}

VOID IntelHwSetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->SetOutput != NULL))
    {
        Dev->Ops->SetOutput(Dev, Ports, On);
    }
}

VOID IntelHwStopPipe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->StopPipe != NULL) && (Pipe < Dev->PipeCount))
    {
        Dev->Ops->StopPipe(Dev, Pipe);
    }
}

BOOLEAN IntelHwHasBacklight(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    return (Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) &&
           (Dev->Ops->HasBacklight != NULL) && Dev->Ops->HasBacklight(Dev);
}

NTSTATUS IntelHwGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness)
{
    PAGED_CODE();

    if ((Dev == NULL) || (Brightness == NULL) || !Dev->Initialized ||
        (Dev->Ops == NULL) || (Dev->Ops->GetBrightness == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }
    return Dev->Ops->GetBrightness(Dev, Brightness);
}

NTSTATUS IntelHwSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness)
{
    PAGED_CODE();

    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetBrightness == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }
    return Dev->Ops->SetBrightness(Dev, Brightness);
}

ULONG IntelHwBacklightMark(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Initialized && Dev->Ops->BacklightMark ? Dev->Ops->BacklightMark(Dev) : 0;
}

ULONG IntelHwSavingCan(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Initialized && Dev->Ops->SavingCan ? Dev->Ops->SavingCan(Dev) : 0;
}

ULONG IntelHwSavingNow(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return (Dev->SelfRefresh ? IGFX_SAVE_SELF_REFRESH : 0) | (Dev->DimWatch ? IGFX_SAVE_DIMMING : 0);
}

ULONG IntelHwSavePower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Battery)
{
    PAGED_CODE();
    return Dev->Initialized && Dev->Ops->SavePower ? Dev->Ops->SavePower(Dev, Battery) : 0;
}

NTSTATUS IntelHwSetOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay)
{
    PAGED_CODE();

    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetOverlay == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }
    return Dev->Ops->SetOverlay(Dev, Overlay);
}

BOOLEAN IntelHwOverlayValid(_In_ const INTEL_HW_DEVICE* Dev, _In_ const IGFX_OVERLAY* Overlay, _In_ ULONG Size)
{
    PAGED_CODE();

    return (Dev->Ops != NULL) && (Dev->Ops->OverlayValid != NULL) && Dev->Ops->OverlayValid(Overlay, Size);
}

VOID IntelHwReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->ReserveShadow != NULL) && (Pipe < Dev->PipeCount))
    {
        Dev->Ops->ReserveShadow(Dev, Pipe);
    }
}

VOID IntelHwReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->ReleaseShadow != NULL))
    {
        Dev->Ops->ReleaseShadow(Dev);
    }
}

#pragma code_seg(push)
#pragma code_seg()
// Non-paged hardware ops (may be called at DISPATCH_LEVEL or DIRQL, e.g., SetVidPnSourceAddress / GetScanLine / BuildPagingBuffer)

NTSTATUS IntelHwSetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            Pipe,
                                  _In_    ULONG            Offset,
                                  _In_    ULONG            Pitch,
                                  _In_    BOOLEAN          Immediate)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetPrimarySurface == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Dev->Ops->SetPrimarySurface(Dev, Pipe, Offset, Pitch, Immediate);
}

VOID IntelHwCopyPicture(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->CopyPicture != NULL))
    {
        Dev->Ops->CopyPicture(Dev);
    }
}

VOID IntelHwShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->ShowPrimary != NULL) && (Pipe < Dev->PipeCount))
    {
        Dev->Ops->ShowPrimary(Dev, Pipe, Visible);
    }
}

NTSTATUS IntelHwGttMapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                            _In_    ULONG            ApertureByteOffset,
                            _In_    PMDL             Mdl,
                            _In_    ULONG            MdlPageOffset,
                            _In_    ULONG            PageCount,
                            _In_    BOOLEAN          Snooped)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->GttMapPages == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Dev->Ops->GttMapPages(Dev, ApertureByteOffset, Mdl, MdlPageOffset, PageCount, Snooped);
}

NTSTATUS IntelHwGttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                              _In_    ULONG            ApertureByteOffset,
                              _In_    ULONG            PageCount)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->GttUnmapPages == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Dev->Ops->GttUnmapPages(Dev, ApertureByteOffset, PageCount);
}

ULONG IntelHwGetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->GetScanLine == NULL) || (Pipe >= Dev->PipeCount))
    {
        return 0;
    }

    return Dev->Ops->GetScanLine(Dev, Pipe);
}

NTSTATUS IntelHwSubmitBlt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SubmitBlt == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }

    return Dev->Ops->SubmitBlt(Dev, FenceId, Blt);
}

NTSTATUS IntelHwPreempt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->Preempt == NULL))
    {
        return STATUS_NOT_SUPPORTED;
    }

    return Dev->Ops->Preempt(Dev, PreemptionFenceId);
}

VOID IntelHwEnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->EnableVSync != NULL))
    {
        Dev->Ops->EnableVSync(Dev, Enable);
    }
}

NTSTATUS IntelHwSetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetPointerShape == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_NOT_SUPPORTED;
    }

    // Windows may send a new image while another thread turns the desktop. Both write the next image of the pointer,
    // and the new one has to be turned as well.
    ExAcquireFastMutex(&Dev->CursorMutex);
    const NTSTATUS Status = Dev->Ops->SetPointerShape(Dev, Pipe, Shape);
    ExReleaseFastMutex(&Dev->CursorMutex);
    return Status;
}

NTSTATUS IntelHwSetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->SetPointerPosition == NULL) || (Pipe >= Dev->PipeCount))
    {
        return Visible ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
    }

    return Dev->Ops->SetPointerPosition(Dev, Pipe, X, Y, Visible);
}

VOID IntelHwTurnPointer(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->TurnPointer != NULL) && (Pipe < Dev->PipeCount))
    {
        ExAcquireFastMutex(&Dev->CursorMutex); // See IntelHwSetPointerShape
        Dev->Ops->TurnPointer(Dev, Pipe, Turn);
        ExReleaseFastMutex(&Dev->CursorMutex);
    }
}

VOID IntelHwSetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(256) const ULONG* Entries)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->SetGamma != NULL) && (Pipe < Dev->PipeCount))
    {
        Dev->Ops->SetGamma(Dev, Pipe, Entries);
    }
}

BOOLEAN IntelHwSetColors(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_ const IGFX_COLOR_SETTINGS* Colors)
{
    PAGED_CODE();

    if (Monitor >= INTEL_MAX_MONITORS) return FALSE;
    const BOOLEAN Curves = Colors->Sliders[0].Gamma != 0; // All three colors have a curve, or none has.
    for (ULONG i = 0; i < IGFX_COLORS; ++i)
    {
        const IGFX_COLOR_SLIDERS* s = &Colors->Sliders[i];
        if (s->Brightness < -100 || s->Brightness > 100 || s->Contrast < -100 || s->Contrast > 100) return FALSE;
        if (Curves ? s->Gamma < IGFX_GAMMA_LEAST || s->Gamma > IGFX_GAMMA_MOST : s->Gamma != 0) return FALSE;
    }
    ExAcquireFastMutex(&Dev->PaletteMutex);
    Dev->Colors[Monitor] = *Colors;
    ExReleaseFastMutex(&Dev->PaletteMutex);
    if (Dev->Initialized && Dev->Ops != NULL && Dev->Ops->ShowColors != NULL)
        for (ULONG i = 0; i < Dev->PipeCount; ++i)
            if (Dev->Pipes[i].Ports & Dev->MonitorPorts[Monitor]) Dev->Ops->ShowColors(Dev, i);
    return TRUE;
}

// Two monitors with one picture share the palette too. The first one with curves decides.
const UINT8 (*IntelHwCurvesOf(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P))[256]
{
    PAGED_CODE();

    for (ULONG i = 0; i < INTEL_MAX_MONITORS; ++i)
        if ((P->Ports & Dev->MonitorPorts[i]) && Dev->Colors[i].Sliders[0].Gamma) return Dev->Colors[i].Curve;
    return NULL;
}

VOID IntelHwKillPointer(_In_ INTEL_HW_DEVICE* Dev)
{
    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->KillPointer != NULL))
    {
        Dev->Ops->KillPointer(Dev);
    }
}

BOOLEAN IntelHwHandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->HandleInterrupt == NULL))
    {
        return FALSE;
    }

    return Dev->Ops->HandleInterrupt(Dev, OutEvents, OutCompletedFence);
}

ULONG IntelHwReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev)
{
    if ((Dev == NULL) || !Dev->Initialized || (Dev->Ops == NULL) || (Dev->Ops->ReadCompletedFence == NULL))
    {
        return 0;
    }

    return Dev->Ops->ReadCompletedFence(Dev);
}

#pragma code_seg(pop)
