/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_panel.cxx

Abstract:

    Internal panel of laptops with a GM965 or GME965. The panel takes a single timing, and
    the fitter scales smaller modes up to it. The BIOS knows the panel best, so its clock,
    port and power settings are kept whenever it has lit the panel.

Environment:

    Kernel mode only

Notes:

    LVDS dual-channel detection and the backlight follow intel_lvds.c and
    intel_panel.c of Linux 2.6.39, which have this license:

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
#include "gen4_hw.hxx"
#include "gen4_regs.hxx"
#include "gen4_panel.hxx"
#include "gen4_timing.hxx"
#include "../gen3/gen3_sdvo.hxx"
#include "../gen3/gen3_timing.hxx"

#pragma code_seg("PAGE")

static VOID PanelSleepMs(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static UCHAR ReadFactor(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    UCHAR Factor = 0xFF;
    ULONG BytesRead = 0;
    if (!NT_SUCCESS(Dev->DxgkInterface.DxgkCbReadDeviceSpace(
            Dev->DxgkInterface.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &Factor, GEN3_PCI_LBB, sizeof(Factor), &BytesRead)) ||
        BytesRead != sizeof(Factor)) return 0xFF;
    return Factor;
}

static VOID WriteFactor(_In_ const INTEL_HW_DEVICE* Dev, _In_ UCHAR Factor)
{
    PAGED_CODE();

    ULONG BytesWritten = 0;
    if (!NT_SUCCESS(Dev->DxgkInterface.DxgkCbWriteDeviceSpace(
            Dev->DxgkInterface.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &Factor, GEN3_PCI_LBB, sizeof(Factor), &BytesWritten)) ||
        BytesWritten != sizeof(Factor)) IGFX_LOG_WARN("The brightness in the configuration space did not take");
}

static BOOLEAN IsCombined(_In_ const INTEL_HW_DEVICE* Dev)
{
    return (IntelRead32(Dev, GEN4_REG_BLC_PWM_CTL2) & GEN4_BLC_COMBINATION) != 0;
}

static ULONG ReadLight(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Ctl)
{
    PAGED_CODE();

    const BOOLEAN Combined = IsCombined(Dev);
    return Gen4LightLevel(Ctl, Combined, Combined ? ReadFactor(Dev) : 0xFF);
}

static VOID WriteLight(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Level)
{
    PAGED_CODE();

    ULONG Ctl = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL);
    if (!(Ctl >> 16)) Ctl = Dev->BacklightCtl;
    if (!(Ctl >> 16)) return;
    const BOOLEAN Combined = IsCombined(Dev);
    const GEN4_LIGHT Light = Gen4SplitLight(Ctl, Combined, Level);
    if (Combined) WriteFactor(Dev, Light.Factor);
    IntelWrite32(Dev, INTEL_REG_BLC_PWM_CTL, (Ctl & 0xFFFF0000u) | Light.Duty);
    IntelPostingRead32(Dev, INTEL_REG_BLC_PWM_CTL);
}

// 0 % still shows something, so that nobody can turn the screen black by accident.
static ULONG LevelFromPercent(_In_ ULONG Max, _In_ UCHAR Percent)
{
    if (!Max || Percent >= 100) return Max;
    const ULONG Floor = max(1u, Max / 20u);
    return Floor + (ULONG)((ULONGLONG)(Max - Floor) * Percent / 100u);
}

static UCHAR PercentFromLevel(_In_ ULONG Max, _In_ ULONG Level)
{
    if (!Max || Level >= Max) return 100;
    const ULONG Floor = max(1u, Max / 20u);
    if (Level <= Floor) return 0;
    return (UCHAR)(((ULONGLONG)(Level - Floor) * 100u + (Max - Floor) / 2u) / (Max - Floor));
}

// Windows may ask for a brightness while the chip sleeps. Its level can only be found afterwards.
static VOID FindLevel(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Max = Gen4LightMax(Dev->BacklightCtl, IsCombined(Dev));
    if (Max && Dev->BrightnessSet && !Dev->BacklightLevel) Dev->BacklightLevel = LevelFromPercent(Max, Dev->Brightness);
}

static VOID KeepBacklight(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Value = IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL);
    if (Value >> 16) Dev->BacklightCtl = Value & 0xFFFF0000u;
    const ULONG Max = Gen4LightMax(Dev->BacklightCtl, IsCombined(Dev));
    if (!Max) return;
    if (Dev->BrightnessSet && !Dev->BacklightLevel)
    {
        FindLevel(Dev);
        return;
    }
    const ULONG Level = Value >> 16 ? ReadLight(Dev, Value) : 0;
    if (Level) Dev->BacklightLevel = Level;
    else if (Dev->BacklightLevel) return;
    else Dev->BacklightLevel = Max;
    if (Dev->BrightnessSet) return;
    Dev->Brightness = PercentFromLevel(Max, Dev->BacklightLevel);
    Dev->BrightnessSet = TRUE;
}

BOOLEAN Gen4PanelOnPipeB(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return (Dev->PanelPort & GEN3_LVDS_PIPE_B) != 0;
}

BOOLEAN Gen4PanelLit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS);
    INTEL_PIPE Pipe; // Only to find its registers
    RtlZeroMemory(&Pipe, sizeof(Pipe));
    Pipe.PipeB = (Port & GEN3_LVDS_PIPE_B) != 0;
    const INTEL_PIPE* P = &Pipe;
    const ULONG Dpll = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A)), Conf = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF));
    IGFX_LOG_INFO("Panel before: LVDS=%08X PP=%08X/%08X PFIT=%08X BLC=%08X/%08X pipe %c: CONF=%08X DPLL=%08X FP0=%08X", Port,
                  IntelRead32(Dev, INTEL_REG_PP_CONTROL), IntelRead32(Dev, INTEL_REG_PP_STATUS),
                  IntelRead32(Dev, INTEL_REG_PFIT_CONTROL), IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL),
                  IntelRead32(Dev, GEN4_REG_BLC_PWM_CTL2), P->PipeB ? 'B' : 'A', Conf, Dpll,
                  IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_FPA0)));
    if (!(Port & GEN3_LVDS_ENABLE) || !(Conf & GEN3_PIPECONF_ENABLE) || !(Dpll & GEN3_DPLL_VCO_ENABLE) ||
        (Dpll & GEN3_DPLL_MODE_MASK) != GEN3_DPLL_MODE_LVDS) return FALSE;

    const ULONG HTotal = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A)), VTotal = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A));
    const ULONG HSync = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A)), VSync = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A));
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
        // A smaller picture with borders. Only the panel itself knows its size then.
        INTEL_DISPLAY_TIMING Exact;
        UCHAR Edid[128];
        if (!NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid)) || !IntelHwParseEdid(Edid, &Exact)) return FALSE;
        t = Exact;
    }

    const ULONG Divisors = IntelRead32(Dev, Gen3PipeReg(P, Dpll & GEN3_DPLL_RATE_FPA1 ? INTEL_REG_FPA1 : INTEL_REG_FPA0));
    ULONG Clock = Gen3PanelClock(FALSE, Dpll, Divisors, GEN3_REFCLK_KHZ);
    if ((Dpll & GEN3_DPLL_REF_SEL_MASK) == GEN3_DPLL_REF_SEL_SSC)
    {
        // The spread spectrum input runs at 96 or 100 MHz. Take what is closer to 60 Hz.
        const ULONG Other = Gen3PanelClock(FALSE, Dpll, Divisors, GEN3_SSC_REFCLK_KHZ);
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
    if ((Port & GEN3_LVDS_24_BITS) != GEN3_LVDS_24_BITS) Dev->PanelPort |= GEN4_LVDS_DITHER;
    KeepBacklight(Dev);
    Dev->Panel = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz, lit by the BIOS", t.HActive, t.VActive, Clock);
    return TRUE;
}

// Turns the panel on without its backlight and waits until the chip is done with that.
static VOID SwitchPanel(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On)
{
    PAGED_CODE();

    const ULONG Control = IntelRead32(Dev, INTEL_REG_PP_CONTROL) & GEN3_PP_RESET;
    IntelWrite32(Dev, INTEL_REG_PP_CONTROL, GEN3_PP_KEY | Control | (On ? GEN3_PP_ON : 0));
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
    // The chip keeps the delays that the panel needs.
    ULONG Status = 0;
    for (ULONG Waited = 0; Waited < 1000; Waited += 5)
    {
        Status = IntelRead32(Dev, INTEL_REG_PP_STATUS);
        if (!(Status & GEN3_PP_STATUS_BUSY) && ((Status & GEN3_PP_STATUS_ON) != 0) == (On != FALSE)) return;
        PanelSleepMs(5);
    }
    IGFX_LOG_WARN("Panel power %s takes too long, PP_STATUS=%08X", On ? "on" : "off", Status);
}

BOOLEAN Gen4PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    UCHAR Edid[128];
    INTEL_DISPLAY_TIMING t;
    BOOLEAN Woken = FALSE, Found = NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid));
    // Without power a panel may not answer. Without delays there is none.
    if (!Found && !(IntelRead32(Dev, INTEL_REG_PP_STATUS) & GEN3_PP_STATUS_ON) && IntelRead32(Dev, INTEL_REG_PP_ON_DELAYS))
    {
        Gen4PanelUnlock(Dev);
        SwitchPanel(Dev, TRUE);
        Woken = TRUE;
        Found = NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid));
    }
    if (!Found || !IntelHwParseEdid(Edid, &t))
    {
        if (Woken) SwitchPanel(Dev, FALSE);
        return FALSE;
    }
    ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS) & ~(GEN3_LVDS_BORDER | GEN3_LVDS_HSYNC_NEGATIVE | GEN3_LVDS_VSYNC_NEGATIVE);
    // Without any setting a fast panel needs both channels.
    if (!Port && t.PixelClockKHz >= 112000) Port |= GEN3_LVDS_CHANNEL_B;
    if (!t.HSyncPositive) Port |= GEN3_LVDS_HSYNC_NEGATIVE;
    if (!t.VSyncPositive) Port |= GEN3_LVDS_VSYNC_NEGATIVE;
    if ((Port & GEN3_LVDS_24_BITS) != GEN3_LVDS_24_BITS) Port |= GEN4_LVDS_DITHER;
    Dev->PanelTiming = t;
    Dev->PanelDpll = Dev->PanelDivisors = 0;
    Dev->PanelPort = Port | GEN3_LVDS_ENABLE | GEN3_LVDS_PIPE_B | GEN3_LVDS_CHANNEL_A;
    KeepBacklight(Dev);
    Dev->Panel = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz from its EDID", t.HActive, t.VActive, t.PixelClockKHz);
    return TRUE;
}

VOID Gen4PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    IntelWrite32(Dev, INTEL_REG_PP_CONTROL,
                 GEN3_PP_KEY | (IntelRead32(Dev, INTEL_REG_PP_CONTROL) & (GEN3_PP_ON | GEN3_PP_RESET)));
    IntelPostingRead32(Dev, INTEL_REG_PP_CONTROL);
}

VOID Gen4PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!On)
    {
        KeepBacklight(Dev);
        WriteLight(Dev, 0);
    }
    SwitchPanel(Dev, On);
    if (On) FindLevel(Dev);
    if (On && Dev->BacklightLevel) WriteLight(Dev, Dev->BacklightLevel);
}

BOOLEAN Gen4PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Panel && Dev->BacklightCtl != 0;
}

NTSTATUS Gen4PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen4PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    *Brightness = Dev->Brightness;
    return STATUS_SUCCESS;
}

NTSTATUS Gen4PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen4PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    if (Brightness > 100) return STATUS_INVALID_PARAMETER;
    Dev->Brightness = Brightness;
    Dev->BrightnessSet = TRUE;
    if (!Dev->Powered)
    {
        Dev->BacklightLevel = 0; // See FindLevel. The next picture brings it.
        return STATUS_SUCCESS;
    }
    Dev->BacklightLevel = LevelFromPercent(Gen4LightMax(Dev->BacklightCtl, IsCombined(Dev)), Brightness);
    if (IntelIsPanelOn(Dev)) WriteLight(Dev, Dev->BacklightLevel); // Otherwise Gen4PanelPower does it
    IGFX_LOG_INFO("SetBrightness(%u%%): level %lu, BLC=%08X factor=%02X combined=%u", Brightness, Dev->BacklightLevel,
                  IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL), ReadFactor(Dev), IsCombined(Dev));
    return STATUS_SUCCESS;
}

ULONG Gen4PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->Panel || !Dev->Powered) return 0;
    return (IntelRead32(Dev, INTEL_REG_BLC_PWM_CTL) & 0xFFFF) << 8 | ReadFactor(Dev);
}

VOID Gen4PanelDark(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    Gen4PanelUnlock(Dev);
    const ULONG Port = IntelRead32(Dev, INTEL_REG_LVDS);
    const BOOLEAN Lit = (Port & GEN3_LVDS_ENABLE) || (IntelRead32(Dev, INTEL_REG_PP_STATUS) & GEN3_PP_STATUS_ON);
    if (Lit) Gen4PanelPower(Dev, FALSE);
    // The fitter may change only while the panel has no power. Without a panel it may belong to a monitor, see
    // Gen4ScalePicture.
    if (Lit || Dev->Panel) IntelWrite32(Dev, INTEL_REG_PFIT_CONTROL, 0);
    if (Port & GEN3_LVDS_ENABLE) IntelWrite32(Dev, INTEL_REG_LVDS, Port & ~GEN3_LVDS_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_LVDS);
}

VOID Gen4PanelPort(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Border)
{
    PAGED_CODE();

    IntelWrite32(Dev, INTEL_REG_LVDS, Dev->PanelPort | (Border ? GEN3_LVDS_BORDER : 0));
    IntelPostingRead32(Dev, INTEL_REG_LVDS);
}

VOID Gen4PanelFit(_In_ const INTEL_HW_DEVICE* Dev, _In_ const GEN3_PANEL_FIT* Fit)
{
    PAGED_CODE();

    IntelWrite32(Dev, INTEL_REG_PFIT_CONTROL, Fit->Control);
    IntelPostingRead32(Dev, INTEL_REG_PFIT_CONTROL);
}
