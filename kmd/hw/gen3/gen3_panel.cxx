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

Notes:

    LVDS dual-channel detection and backlight PWM/legacy handling follow
    intel_lvds.c and intel_panel.c of Linux 2.6.39, which have this license:

    Copyright (c) 2006-2010 Intel Corporation
    Copyright (c) 2006 Dave Airlie <airlied@linux.ie>

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the next
    paragraph) shall be included in all copies or substantial portions of the
    Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Authors:
       Eric Anholt <eric@anholt.net>
       Dave Airlie <airlied@linux.ie>
       Jesse Barnes <jesse.barnes@intel.com>
       Chris Wilson <chris@chris-wilson.co.uk>

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_panel.hxx"
#include "gen3_dimming.hxx"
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

static __inline BOOLEAN IsBacklightInverted(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl)
{
    return Dev->ChipInfo->IsPineview && (Ctl & GEN3_BLC_PNV_POLARITY) != 0;
}

static __inline BOOLEAN IsBacklightLegacy(_In_ ULONG Ctl)
{
    return (Ctl & GEN3_BLC_LEGACY_MODE) != 0;
}

static __inline ULONG PwmMax(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl)
{
    return Dev->ChipInfo->IsPineview ? (Ctl >> 17) : ((Ctl >> 16) & ~1u);
}

static __inline ULONG BacklightMax(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl)
{
    return PwmMax(Dev, Ctl);
}

static UCHAR ReadLbb(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    UCHAR Lbb = 0xFF;
    ULONG BytesRead = 0;
    if (Dev->DxgkInterface.DxgkCbReadDeviceSpace != NULL &&
        NT_SUCCESS(Dev->DxgkInterface.DxgkCbReadDeviceSpace(
            Dev->DxgkInterface.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &Lbb, GEN3_PCI_LBB, sizeof(Lbb), &BytesRead)) &&
        BytesRead == sizeof(Lbb))
    {
        return Lbb;
    }
    return 0xFF;
}

static VOID WriteLbb(_In_ const INTEL_HW_DEVICE* Dev, _In_ UCHAR Lbb)
{
    PAGED_CODE();

    ULONG BytesWritten = 0;
    if (Dev->DxgkInterface.DxgkCbWriteDeviceSpace != NULL &&
        NT_SUCCESS(Dev->DxgkInterface.DxgkCbWriteDeviceSpace(
            Dev->DxgkInterface.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &Lbb, GEN3_PCI_LBB, sizeof(Lbb), &BytesWritten)) &&
        BytesWritten == sizeof(Lbb))
    {
        return;
    }
    PCI_SLOT_NUMBER Slot;
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 2;
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Lbb, GEN3_PCI_LBB, sizeof(Lbb));
}

static ULONG ReadBacklightLevel(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl)
{
    PAGED_CODE();

    const ULONG Pwm = PwmMax(Dev, Ctl);
    if (!Pwm) return 0;
    ULONG RawDuty = Dev->ChipInfo->IsPineview ? ((Ctl & 0xFFFEu) >> 1) : (Ctl & 0xFFFFu);
    if (IsBacklightLegacy(Ctl) && !Dev->ChipInfo->IsPineview) RawDuty &= ~1u;
    return IsBacklightInverted(Dev, Ctl)
        ? (RawDuty >= Pwm ? 0 : Pwm - RawDuty)
        : (RawDuty > Pwm ? Pwm : RawDuty);
}

static VOID WriteBacklightLevel(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Level)
{
    PAGED_CODE();

    ULONG Ctl = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL);
    if (!PwmMax(Dev, Ctl) && Dev->BacklightCtl) Ctl = Dev->BacklightCtl;
    const ULONG Pwm = PwmMax(Dev, Ctl);
    if (!Pwm) return;

    ULONG Duty = Level > Pwm ? Pwm : Level;
    if (IsBacklightLegacy(Ctl))
    {
        // Modulate BLC_PWM_CTL directly; only touch PCI LBB (0xF4) if it was left at zero.
        if (Duty > 0 && ReadLbb(Dev) == 0) WriteLbb(Dev, 0xFF);
        if (!Dev->ChipInfo->IsPineview) Duty &= ~1u;
    }

    const ULONG RawDuty = IsBacklightInverted(Dev, Ctl) ? (Pwm - Duty) : Duty;
    const ULONG Field = Dev->ChipInfo->IsPineview ? ((RawDuty << 1) & 0xFFFEu) : (RawDuty & 0xFFFFu);
    IntelWrite32(Dev, INTEL_REG_BLC_PWM_CTL, (Ctl & ~DutyMask(Dev)) | Field);
    IntelPostingRead32(Dev, INTEL_REG_BLC_PWM_CTL);
}

// Keep a small minimum floor for slider 0% so users cannot accidentally black out the screen;
// Gen3PanelPower(FALSE) still writes true 0 to turn the backlight completely off.
static ULONG LevelFromPercent(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl, _In_ UCHAR Percent)
{
    const ULONG Max = BacklightMax(Dev, Ctl);
    if (!Max) return 0;
    const ULONG Floor = max(1u, Max / 20u);
    if (Percent >= 100) return Max;
    return Floor + (ULONG)((ULONGLONG)(Max - Floor) * Percent / 100u);
}

static UCHAR PercentFromLevel(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl, _In_ ULONG Level)
{
    const ULONG Max = BacklightMax(Dev, Ctl);
    if (!Max || Level >= Max) return 100;
    const ULONG Floor = max(1u, Max / 20u);
    if (Level <= Floor) return 0;
    return (UCHAR)(((ULONGLONG)(Level - Floor) * 100u + (Max - Floor) / 2u) / (Max - Floor));
}

static VOID KeepBacklight(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Value = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL);
    if (PwmMax(Dev, Value)) Dev->BacklightCtl = Value & ~DutyMask(Dev);
    const ULONG Ctl = PwmMax(Dev, Value) ? Value : Dev->BacklightCtl;
    const ULONG Max = BacklightMax(Dev, Ctl);
    if (!Max) return;

    const ULONG Level = Dev->DimStep ? Dev->BacklightLevel : ReadBacklightLevel(Dev, Value);
    if (Level)
    {
        Dev->BacklightLevel = Level;
        if (!Dev->BrightnessSet)
        {
            Dev->Brightness = PercentFromLevel(Dev, Ctl, Level);
            Dev->BrightnessSet = TRUE;
        }
    }
    else if (!Dev->BacklightLevel)
    {
        Dev->BacklightLevel = Max;
        if (!Dev->BrightnessSet)
        {
            Dev->Brightness = 100;
            Dev->BrightnessSet = TRUE;
        }
    }
}

static VOID ApplyBacklight(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    WriteBacklightLevel(Dev, max(1u, Dev->BacklightLevel * Gen3DimLight(Dev->DimStep) / 1000));
    Dev->DimLevel = ReadBacklightLevel(Dev, IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL)); // It may take only even numbers.
}

// Everything but the light
static VOID EndDimming(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->DimWatch) IntelWrite32(Dev, INTEL_REG_BRIGHT_CTL, IntelRead32(Dev, INTEL_REG_BRIGHT_CTL) & GEN3_BRIGHT_KEEP);
    Dev->DimWatch = FALSE;
    if (!Dev->DimStep) return;
    Dev->DimStep = 0;
    Gen3WritePalette(Dev, &Dev->Pipes[0]);
}

VOID Gen3PanelStopDimming(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Dimmed = Dev->DimStep != 0;
    EndDimming(Dev);
    if (Dimmed && IntelIsPanelOn(Dev)) ApplyBacklight(Dev);
}

// The next counts come when one of them has left these.
static VOID WatchBrightPixels(_In_ const INTEL_HW_DEVICE* Dev, _In_reads_(GEN3_DIM_BUCKETS) const ULONG* Bright, _In_ ULONG Pixels)
{
    PAGED_CODE();

    const ULONG Margin = Pixels / 100 * 3 / GEN3_BRIGHT_UNIT;
    IntelWrite32(Dev, INTEL_REG_BRIGHT_MARGIN, (IntelRead32(Dev, INTEL_REG_BRIGHT_MARGIN) & ~GEN3_BRIGHT_MARGIN_MASK) | Margin);
    for (ULONG i = 0; i < GEN3_DIM_BUCKETS; i += 2)
    {
        ULONG Value = 0;
        for (ULONG k = 0; k < 2; ++k)
            Value |= max(Margin, min(0xFFFFu, Bright[i + k] / GEN3_BRIGHT_UNIT + Margin / 2)) << (16 * k);
        IntelWrite32(Dev, INTEL_REG_BRIGHT_LIMIT + i * 2, Value);
    }
}

BOOLEAN Gen3PanelDim(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Allowed)
{
    PAGED_CODE();

    const INTEL_PIPE* P = &Dev->Pipes[0];
    if (!Allowed && !Dev->DimWatch && !Dev->DimStep) return FALSE;
    const ULONG Pixels = min(P->HActive * P->VActive, Dev->PanelTiming.HActive * Dev->PanelTiming.VActive);
    const ULONG Ctl = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL), Level = ReadBacklightLevel(Dev, Ctl);
    // A film in the overlay does not get the brighter colors.
    if (!Allowed || !Dev->Panel || Dev->BacklightUnsure || !IntelIsPanelOn(Dev) || !P->ModeSet || P->Unused || P->PlaneWaits || Dev->OverlayOn ||
        !(IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE) || !Pixels || Pixels > 0x300000 ||
        Dev->Saving.Dimming >= RTL_NUMBER_OF(g_Gen3DimLimits))
    {
        Gen3PanelStopDimming(Dev);
        return FALSE;
    }
    // The firmware may have changed the brightness by itself.
    const BOOLEAN Changed = Level != 0 && Level != (Dev->DimStep ? Dev->DimLevel : Dev->BacklightLevel);
    if (Changed) Dev->BacklightLevel = Level;
    if (Dev->BacklightLevel < BacklightMax(Dev, Ctl) / 10)
    {
        Gen3PanelStopDimming(Dev); // Already hard to see
        return FALSE;
    }

    ULONG Bright[GEN3_DIM_BUCKETS] = {};
    if (!Dev->DimWatch)
    {
        // The first counts are there the next time.
        WatchBrightPixels(Dev, Bright, Pixels);
        IntelWrite32(Dev, INTEL_REG_BRIGHT_CTL,
                     (IntelRead32(Dev, INTEL_REG_BRIGHT_CTL) & GEN3_BRIGHT_KEEP) | GEN3_BRIGHT_ENABLE | GEN3_BRIGHT_BUCKETS);
        Dev->DimWatch = TRUE;
        return TRUE;
    }
    for (ULONG i = 0; i < GEN3_DIM_BUCKETS; i += 2)
    {
        const ULONG Value = IntelRead32(Dev, INTEL_REG_BRIGHT_COUNT + i * 2);
        Bright[i] = (Value & 0xFFFF) * GEN3_BRIGHT_UNIT;
        Bright[i + 1] = (Value >> 16) * GEN3_BRIGHT_UNIT;
    }
    WatchBrightPixels(Dev, Bright, Pixels);
    IntelWrite32(Dev, INTEL_REG_BRIGHT_CTL, IntelRead32(Dev, INTEL_REG_BRIGHT_CTL)); // Clears what it reported

    const ULONG Step = Gen3DimNext(Dev->DimStep, Gen3DimGoal(Bright, Pixels, Dev->Saving.Dimming, Dev->DimStep));
    if (Step == Dev->DimStep && !(Changed && Step)) return TRUE;
    if (Step != Dev->DimStep)
    {
        Dev->DimStep = Step;
        Gen3WritePalette(Dev, P);
    }
    ApplyBacklight(Dev);
    return TRUE;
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
    Dev->Panel = TRUE;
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
    Dev->Panel = TRUE;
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
        WriteBacklightLevel(Dev, 0);
        EndDimming(Dev);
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
    if (On && Dev->BacklightLevel) WriteBacklightLevel(Dev, Dev->BacklightLevel);
}

BOOLEAN Gen3PanelWakeEdid(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return FALSE;
    if (IntelRead32(Dev, INTEL_REG_PP_STATUS) & GEN3_PP_STATUS_ON) return FALSE;
    if (!IntelRead32(Dev, INTEL_REG_PP_ON_DELAYS)) return FALSE;

    // Power VDD only (keep backlight off) so the panel's EDID EEPROM can answer on GPIOC.
    Gen3PanelUnlock(Dev);
    const ULONG Control = IntelRead32(Dev, INTEL_REG_PP_CONTROL) & GEN3_PP_RESET;
    IntelWrite32(Dev, INTEL_REG_PP_CONTROL, GEN3_PP_KEY | Control | GEN3_PP_ON);
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
    for (ULONG Waited = 0; Waited < 1000; Waited += 5)
    {
        const ULONG Status = IntelRead32(Dev, INTEL_REG_PP_STATUS);
        if (!(Status & GEN3_PP_STATUS_BUSY) && (Status & GEN3_PP_STATUS_ON)) break;
        PanelSleepMs(5);
    }
    if (NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid))) return TRUE;

    IntelWrite32(Dev, INTEL_REG_PP_CONTROL, GEN3_PP_KEY | Control);
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
    return FALSE;
}

BOOLEAN Gen3PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    return Dev->Panel && (Dev->BacklightCtl != 0 || PwmMax(Dev, IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL)) != 0);
}

NTSTATUS Gen3PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen3PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    if (!Dev->BrightnessSet && Dev->Powered) KeepBacklight(Dev);
    *Brightness = Dev->Brightness;
    return STATUS_SUCCESS;
}

NTSTATUS Gen3PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen3PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    if (Brightness > 100) return STATUS_INVALID_PARAMETER;

    const ULONG Before = Dev->Powered ? IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL) : 0;
    const ULONG Ctl = Dev->Powered && PwmMax(Dev, Before) ? Before : Dev->BacklightCtl;
    const ULONG Level = LevelFromPercent(Dev, Ctl, Brightness);
    Dev->Brightness = Brightness;
    Dev->BrightnessSet = TRUE;
    Dev->BacklightLevel = Level;

    // Only write hardware while powered and the panel is lit; otherwise Gen3PanelPower(TRUE) applies it.
    if (Dev->Powered && IntelIsPanelOn(Dev))
    {
        ApplyBacklight(Dev);
    }
    const ULONG After = Dev->Powered ? IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL) : 0;
    IGFX_LOG_INFO("SetBrightness(%u%%): duty=%lu/%lu BLC=%08X->%08X LBB=%02X inv=%u leg=%u on=%u pwr=%u",
                  Brightness, Level, PwmMax(Dev, Ctl), Before, After, ReadLbb(Dev),
                  IsBacklightInverted(Dev, Ctl), IsBacklightLegacy(Ctl), IntelIsPanelOn(Dev), Dev->Powered);
    return STATUS_SUCCESS;
}

ULONG Gen3PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->Panel || !Dev->Powered) return 0;
    return (IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL) & 0xFFFF) << 8 | ReadLbb(Dev);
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
