/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_panel.cxx

Abstract:

    Internal panel of laptops with a 915GM, 945GM, 945GME or Pineview. The panel takes a
    single timing, and the fitter scales smaller modes up to it. The BIOS knows the panel
    best, so its clock, port and power settings are kept whenever it has lit the panel.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_panel.hxx"
#include "gen3_sdvo.hxx"

#pragma code_seg("PAGE")

static VOID PanelSleepMs(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static __inline ULONG DutyMask(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo->IsPineview ? 0xFFFEu : 0xFFFFu; // Bit 0 is the polarity on Pineview
}

static VOID KeepBacklight(_Inout_ INTEL_HW_DEVICE* Dev)
{
    // The BIOS changes it for the brightness keys. It reads as dark while we have it off.
    const ULONG Value = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL);
    if (Value & DutyMask(Dev)) Dev->Backlight = Value;
    else if (!Dev->Backlight && Value >> 17) Dev->Backlight = Value | (Value >> 17) << 1; // Full
}

BOOLEAN Gen3PanelLit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS);
    const ULONG Dpll = IntelRead32(Dev, INTEL_REG_DPLL_B);
    IGFX_LOG_INFO("Panel before: LVDS=%08X PP=%08X/%08X PFIT=%08X BLC=%08X PIPEB=%08X DPLLB=%08X FPB0=%08X", Port,
                  IntelRead32(Dev, INTEL_REG_PP_CONTROL), IntelRead32(Dev, INTEL_REG_PP_STATUS),
                  IntelRead32(Dev, INTEL_REG_PFIT_CONTROL), IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL),
                  IntelRead32(Dev, INTEL_REG_PIPEBCONF), Dpll, IntelRead32(Dev, INTEL_REG_FPB0));
    if ((Port & (GEN3_LVDS_ENABLE | GEN3_LVDS_PIPE_B)) != (GEN3_LVDS_ENABLE | GEN3_LVDS_PIPE_B) ||
        !(IntelRead32(Dev, INTEL_REG_PIPEBCONF) & GEN3_PIPECONF_ENABLE) || !(Dpll & GEN3_DPLL_VCO_ENABLE) ||
        (Dpll & GEN3_DPLL_MODE_MASK) != GEN3_DPLL_MODE_LVDS)
        return FALSE;

    const ULONG HTotal = IntelRead32(Dev, INTEL_REG_HTOTAL_B), VTotal = IntelRead32(Dev, INTEL_REG_VTOTAL_B);
    const ULONG HSync = IntelRead32(Dev, INTEL_REG_HSYNC_B), VSync = IntelRead32(Dev, INTEL_REG_VSYNC_B);
    INTEL_DISPLAY_TIMING t;
    RtlZeroMemory(&t, sizeof(t));
    t.HActive = (HTotal & 0xFFF) + 1;
    t.HTotal = (HTotal >> 16 & 0x1FFF) + 1;
    t.HSyncStart = (HSync & 0x1FFF) + 1;
    t.HSyncEnd = (HSync >> 16 & 0x1FFF) + 1;
    t.VActive = (VTotal & 0xFFF) + 1;
    t.VTotal = (VTotal >> 16 & 0x1FFF) + 1;
    t.VSyncStart = (VSync & 0x1FFF) + 1;
    t.VSyncEnd = (VSync >> 16 & 0x1FFF) + 1;
    if (Port & GEN3_LVDS_BORDER)
    {
        // A smaller picture with borders. The same border follows on the other side.
        const ULONG HBlank = (IntelRead32(Dev, INTEL_REG_HBLANK_B) & 0x1FFF) + 1;
        const ULONG VBlank = (IntelRead32(Dev, INTEL_REG_VBLANK_B) & 0x1FFF) + 1;
        if (HBlank > t.HActive) t.HActive = 2 * HBlank - t.HActive;
        if (VBlank > t.VActive) t.VActive = 2 * VBlank - t.VActive;
        // Rounding may be off by a pixel or two, and the sync positions belong to the borders.
        INTEL_DISPLAY_TIMING Exact;
        UCHAR Edid[128];
        if (NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid)) && IntelHwParseEdid(Edid, &Exact)) t = Exact;
        else
        {
            const ULONG HWidth = t.HSyncEnd - t.HSyncStart, VWidth = t.VSyncEnd - t.VSyncStart;
            t.HActive &= ~7u;
            t.HSyncStart = t.HActive + (t.HTotal - t.HActive - HWidth) / 2;
            t.HSyncEnd = t.HSyncStart + HWidth;
            t.VSyncStart = t.VActive + (t.VTotal - t.VActive - VWidth) / 2;
            t.VSyncEnd = t.VSyncStart + VWidth;
        }
    }

    const ULONG Divisors = IntelRead32(Dev, Dpll & GEN3_DPLL_RATE_FPA1 ? INTEL_REG_FPB1 : INTEL_REG_FPB0);
    ULONG Clock = Gen3PanelClock(Dev->ChipInfo->IsPineview, Dpll, Divisors, GEN3_REFCLK_KHZ);
    if ((Dpll & GEN3_DPLL_REF_SEL_MASK) == GEN3_DPLL_REF_SEL_SSC)
    {
        // The spread spectrum input runs at 96 or 100 MHz. Take what is closer to 60 Hz.
        const ULONG Other = Gen3PanelClock(Dev->ChipInfo->IsPineview, Dpll, Divisors, GEN3_SSC_REFCLK_KHZ);
        const LONG Wanted = (LONG)(t.HTotal * t.VTotal * 60 / 1000);
        const LONG a = (LONG)Clock - Wanted, b = (LONG)Other - Wanted;
        if ((b < 0 ? -b : b) < (a < 0 ? -a : a)) Clock = Other;
    }
    t.PixelClockKHz = Clock;
    if (Clock < 20000 || Clock > 230000 || t.HActive < 640 || t.HActive > 2048 || t.VActive < 480 || t.VActive > 1536 ||
        t.HSyncStart < t.HActive || t.HSyncEnd <= t.HSyncStart || t.HSyncEnd > t.HTotal ||
        t.VSyncStart < t.VActive || t.VSyncEnd <= t.VSyncStart || t.VSyncEnd > t.VTotal)
    {
        IGFX_LOG_WARN("Panel timing of the BIOS makes no sense: %lux%lu of %lux%lu at %lu kHz",
                      t.HActive, t.VActive, t.HTotal, t.VTotal, Clock);
        return FALSE;
    }

    Dev->PanelTiming = t;
    Dev->PanelDpll = Dpll & ~GEN3_DPLL_RATE_FPA1;
    Dev->PanelDivisors = Divisors;
    Dev->PanelPort = Port & ~GEN3_LVDS_BORDER;
    Dev->PanelDither = (IntelRead32(Dev, INTEL_REG_PFIT_CONTROL) & GEN3_PFIT_DITHER) != 0 ||
                       (Port & GEN3_LVDS_24_BITS) != GEN3_LVDS_24_BITS;
    KeepBacklight(Dev);
    Dev->Panel = Dev->PipeB = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz, lit by the BIOS", t.HActive, t.VActive, Clock);
    return TRUE;
}

BOOLEAN Gen3PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(128) const UCHAR* Edid)
{
    PAGED_CODE();

    INTEL_DISPLAY_TIMING t;
    if (!IntelHwParseEdid(Edid, &t)) return FALSE;
    ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS) & ~(GEN3_LVDS_BORDER | GEN3_LVDS_HSYNC_NEGATIVE | GEN3_LVDS_VSYNC_NEGATIVE);
    // Without any setting a fast panel needs both channels. Pineview has only one.
    if (!Port && t.PixelClockKHz >= 112000 && !Dev->ChipInfo->IsPineview) Port |= GEN3_LVDS_CHANNEL_B;
    if (!t.HSyncPositive) Port |= GEN3_LVDS_HSYNC_NEGATIVE;
    if (!t.VSyncPositive) Port |= GEN3_LVDS_VSYNC_NEGATIVE;
    Dev->PanelTiming = t;
    Dev->PanelDpll = Dev->PanelDivisors = 0;
    Dev->PanelPort = Port | GEN3_LVDS_ENABLE | GEN3_LVDS_PIPE_B | GEN3_LVDS_CHANNEL_A;
    Dev->PanelDither = (Port & GEN3_LVDS_24_BITS) != GEN3_LVDS_24_BITS;
    KeepBacklight(Dev);
    Dev->Panel = Dev->PipeB = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz from its EDID", t.HActive, t.VActive, t.PixelClockKHz);
    return TRUE;
}

VOID Gen3PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    IntelWrite32(Dev, INTEL_REG_PP_CONTROL,
                 GEN3_PP_KEY | (IntelRead32(Dev, INTEL_REG_PP_CONTROL) & (GEN3_PP_ON | GEN3_PP_RESET)));
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
}

VOID Gen3PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!On)
    {
        KeepBacklight(Dev);
        IntelWrite32(Dev, INTEL_REG_BLC_PWM_CTL, IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL) & ~DutyMask(Dev));
    }
    const ULONG Control = IntelRead32(Dev, INTEL_REG_PP_CONTROL) & GEN3_PP_RESET;
    IntelWrite32(Dev, INTEL_REG_PP_CONTROL, GEN3_PP_KEY | Control | (On ? GEN3_PP_ON : 0));
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
    // The chip keeps the delays that the panel needs. Wait until it is done.
    ULONG Status = 0, Waited = 0;
    for (; Waited < 1000; Waited += 5)
    {
        Status = IntelRead32(Dev, INTEL_REG_PP_STATUS);
        if (!(Status & GEN3_PP_STATUS_BUSY) && ((Status & GEN3_PP_STATUS_ON) != 0) == (On != FALSE)) break;
        PanelSleepMs(5);
    }
    if (Waited >= 1000) IGFX_LOG_WARN("Panel power %s takes too long, PP_STATUS=%08X", On ? "on" : "off", Status);
    if (On && Dev->Backlight) IntelWrite32(Dev, INTEL_REG_BLC_PWM_CTL, Dev->Backlight);
    IntelPostingRead32(Dev, INTEL_REG_BLC_PWM_CTL);
}

VOID Gen3PanelDark(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    Gen3PanelUnlock(Dev);
    const ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS);
    if (Port & GEN3_LVDS_ENABLE || IntelRead32(Dev, INTEL_REG_PP_STATUS) & GEN3_PP_STATUS_ON) Gen3PanelPower(Dev, FALSE);
    // The fitter may change only while the panel has no power.
    IntelWrite32(Dev, INTEL_REG_PFIT_CONTROL, 0);
    if (Port & GEN3_LVDS_ENABLE) IntelWrite32(Dev, INTEL_REG_LVDS, Port & ~GEN3_LVDS_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_LVDS);
}

VOID Gen3PanelPort(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Border)
{
    PAGED_CODE();

    IntelWrite32(Dev, INTEL_REG_LVDS, Dev->PanelPort | (Border ? GEN3_LVDS_BORDER : 0));
    IntelPostingRead32(Dev, INTEL_REG_LVDS);
}

VOID Gen3PanelFit(_In_ const INTEL_HW_DEVICE* Dev, _In_ const GEN3_PANEL_FIT* Fit)
{
    PAGED_CODE();

    IntelWrite32(Dev, INTEL_REG_PFIT_RATIOS, Fit->Ratios);
    IntelWrite32(Dev, INTEL_REG_PFIT_CONTROL, Fit->Control | (Dev->PanelDither ? GEN3_PFIT_DITHER : 0));
    IntelPostingRead32(Dev, INTEL_REG_PFIT_CONTROL);
}
