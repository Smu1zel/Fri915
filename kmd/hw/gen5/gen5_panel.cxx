/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_panel.cxx

Abstract:

    Internal panel of laptops with a Gen 5 processor. The panel takes a single timing, and the fitter
    scales smaller modes up to it. The BIOS knows the panel best, so its clock, port and power
    settings are kept whenever it has lit the panel. The port and the power are in the chipset.

Environment:

    Kernel mode only

Notes:

    LVDS dual-channel detection and the backlight follow intel_lvds.c and
    intel_panel.c of Linux 2.6.39 and 4.4, which have this license:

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
#include "gen5_hw.hxx"
#include "gen5_panel.hxx"
#include "gen5_timing.hxx"
#include "../gen3/gen3_sdvo.hxx"

#pragma code_seg("PAGE")

static BOOLEAN ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid)
{
    return NT_SUCCESS(Gen3ReadEdid(Dev, GEN5_REG_GPIO_PANEL, Edid));
}

// ---- Backlight. Dev->BacklightCtl has the highest level in its high half, like the register. ----

static ULONG LightFrom(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Level)
{
    const ULONG Max = Dev->BacklightCtl >> 16;
    if (Level > Max) Level = Max;
    return IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL1) & GEN5_BLC_PCH_INVERTED ? Max - Level : Level;
}

static VOID WriteLight(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Level)
{
    PAGED_CODE();

    if (!(Dev->BacklightCtl >> 16)) return;
    IntelWrite32(Dev, GEN5_REG_BLC_CPU_CTL, (IntelRead32(Dev, GEN5_REG_BLC_CPU_CTL) & 0xFFFF0000u) | LightFrom(Dev, Level));
    IntelPostingRead32(Dev, GEN5_REG_BLC_CPU_CTL);
}

// Both halves have to be off while the pipe or the highest level changes.
static VOID LightOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    WriteLight(Dev, 0);
    IntelWrite32(Dev, GEN5_REG_BLC_CPU_CTL2, IntelRead32(Dev, GEN5_REG_BLC_CPU_CTL2) & ~GEN5_BLC_ENABLE);
    IntelWrite32(Dev, GEN5_REG_BLC_PCH_CTL1, IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL1) & ~GEN5_BLC_ENABLE);
    IntelPostingRead32(Dev, GEN5_REG_BLC_PCH_CTL1);
}

static VOID LightOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Level)
{
    PAGED_CODE();

    if (!(Dev->BacklightCtl >> 16)) return;
    LightOff(Dev);
    const ULONG Pipe = Gen5PanelOnPipeB(Dev) ? GEN5_BLC_CPU_PIPE_B : 0;
    IntelWrite32(Dev, GEN5_REG_BLC_CPU_CTL2, Pipe);
    IntelPostingRead32(Dev, GEN5_REG_BLC_CPU_CTL2);
    IntelWrite32(Dev, GEN5_REG_BLC_CPU_CTL2, Pipe | GEN5_BLC_ENABLE);
    WriteLight(Dev, Level);
    IntelWrite32(Dev, GEN5_REG_BLC_PCH_CTL2, Dev->BacklightCtl & 0xFFFF0000u);
    const ULONG Control = IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL1) & GEN5_BLC_PCH_INVERTED;
    IntelWrite32(Dev, GEN5_REG_BLC_PCH_CTL1, Control);
    IntelPostingRead32(Dev, GEN5_REG_BLC_PCH_CTL1);
    IntelWrite32(Dev, GEN5_REG_BLC_PCH_CTL1, Control | GEN5_BLC_ENABLE);
    IntelPostingRead32(Dev, GEN5_REG_BLC_PCH_CTL1);
}

// Zero while it is off
static ULONG ReadLight(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Control = IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL1);
    if (!(Control & GEN5_BLC_ENABLE)) return 0;
    return LightFrom(Dev, IntelRead32(Dev, Control & GEN5_BLC_PCH_OVERRIDE ? GEN5_REG_BLC_PCH_CTL2 : GEN5_REG_BLC_CPU_CTL) & 0xFFFF);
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

    const ULONG Max = Dev->BacklightCtl >> 16;
    if (Max && Dev->BrightnessSet && !Dev->BacklightLevel) Dev->BacklightLevel = LevelFromPercent(Max, Dev->Brightness);
}

static VOID KeepBacklight(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Highest = IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL2) & 0xFFFF0000u;
    if (Highest) Dev->BacklightCtl = Highest;
    const ULONG Max = Dev->BacklightCtl >> 16;
    if (!Max) return;
    if (Dev->BrightnessSet && !Dev->BacklightLevel)
    {
        FindLevel(Dev);
        return;
    }
    const ULONG Level = Highest ? ReadLight(Dev) : 0;
    if (Level) Dev->BacklightLevel = Level;
    else if (Dev->BacklightLevel) return;
    else Dev->BacklightLevel = Max;
    if (Dev->BrightnessSet) return;
    Dev->Brightness = PercentFromLevel(Max, Dev->BacklightLevel);
    Dev->BrightnessSet = TRUE;
}

// ---- The panel ----

BOOLEAN Gen5PanelOnPipeB(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return (Dev->PanelPort & GEN3_LVDS_PIPE_B) != 0;
}

ULONG Gen5PanelBits(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return (Dev->PanelPort & GEN3_LVDS_24_BITS) == GEN3_LVDS_24_BITS ? 24 : 18;
}

BOOLEAN Gen5PanelLit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Port = IntelRead32(Dev, GEN5_REG_LVDS);
    const BOOLEAN PipeB = (Port & GEN3_LVDS_PIPE_B) != 0;
    const ULONG Dpll = IntelRead32(Dev, Gen5DpllReg(PipeB)), Conf = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_PIPEACONF));
    IGFX_LOG_INFO("Panel before: LVDS=%08X PP=%08X/%08X BLC=%08X/%08X %08X/%08X pipe %c: CONF=%08X DPLL=%08X FP0=%08X", Port,
                  IntelRead32(Dev, GEN5_REG_PP_CONTROL), IntelRead32(Dev, GEN5_REG_PP_STATUS),
                  IntelRead32(Dev, GEN5_REG_BLC_CPU_CTL2), IntelRead32(Dev, GEN5_REG_BLC_CPU_CTL),
                  IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL1), IntelRead32(Dev, GEN5_REG_BLC_PCH_CTL2),
                  PipeB ? 'B' : 'A', Conf, Dpll, IntelRead32(Dev, Gen5DivisorReg(PipeB)));
    if (!(Port & GEN3_LVDS_ENABLE) || !(Conf & GEN3_PIPECONF_ENABLE) || !(Dpll & GEN3_DPLL_VCO_ENABLE) ||
        (Dpll & GEN3_DPLL_MODE_MASK) != GEN3_DPLL_MODE_LVDS) return FALSE;

    const ULONG HTotal = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_HTOTAL_A)), VTotal = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_VTOTAL_A));
    const ULONG HSync = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_HSYNC_A)), VSync = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_VSYNC_A));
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

    const ULONG Divisors = IntelRead32(Dev, Gen5DivisorReg(PipeB) + (Dpll & GEN3_DPLL_RATE_FPA1 ? 4 : 0));
    ULONG Clock = Gen3PanelClock(FALSE, Dpll, Divisors, GEN5_REFCLK_KHZ);
    if ((Dpll & GEN3_DPLL_REF_SEL_MASK) == GEN3_DPLL_REF_SEL_SSC)
    {
        // The spread spectrum input runs at 100 or 120 MHz. Take what is closer to 60 Hz.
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
    KeepBacklight(Dev);
    Dev->Panel = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz, lit by the BIOS", t.HActive, t.VActive, Clock);
    return TRUE;
}

// Turns the panel on without its backlight and waits until the chip is done with that.
static VOID SwitchPanel(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On)
{
    PAGED_CODE();

    const ULONG Control = IntelRead32(Dev, GEN5_REG_PP_CONTROL) & GEN3_PP_RESET;
    IntelWrite32(Dev, GEN5_REG_PP_CONTROL, GEN3_PP_KEY | Control | (On ? GEN3_PP_ON : 0));
    IntelPostingRead32(Dev, GEN5_REG_PP_CONTROL);
    // The chip keeps the delays that the panel needs.
    ULONG Status = 0;
    for (ULONG Waited = 0; Waited < 1000; Waited += 5)
    {
        Status = IntelRead32(Dev, GEN5_REG_PP_STATUS);
        if (!(Status & GEN3_PP_STATUS_BUSY) && ((Status & GEN3_PP_STATUS_ON) != 0) == (On != FALSE)) return;
        Gen4SleepMs(5);
    }
    IGFX_LOG_WARN("Panel power %s takes too long, PP_STATUS=%08X", On ? "on" : "off", Status);
}

BOOLEAN Gen5PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Port = IntelRead32(Dev, GEN5_REG_LVDS);
    if (!(Port & GEN5_LVDS_DETECTED)) return FALSE; // The board has none.
    UCHAR Edid[128];
    INTEL_DISPLAY_TIMING t;
    BOOLEAN Woken = FALSE, Found = ReadPanelEdid(Dev, Edid);
    // Without power a panel may not answer. Without delays there is none.
    if (!Found && !(IntelRead32(Dev, GEN5_REG_PP_STATUS) & GEN3_PP_STATUS_ON) && IntelRead32(Dev, GEN5_REG_PP_ON_DELAYS))
    {
        Gen5PanelUnlock(Dev);
        SwitchPanel(Dev, TRUE);
        Woken = TRUE;
        Found = ReadPanelEdid(Dev, Edid);
    }
    if (!Found || !IntelHwParseEdid(Edid, &t))
    {
        if (Woken) SwitchPanel(Dev, FALSE);
        return FALSE;
    }
    // Without any setting a fast panel needs both channels.
    if (!(Port & ~GEN5_LVDS_DETECTED) && t.PixelClockKHz >= 112000) Port |= GEN3_LVDS_CHANNEL_B;
    Port &= ~(GEN3_LVDS_PIPE_B | GEN3_LVDS_BORDER | GEN3_LVDS_HSYNC_NEGATIVE | GEN3_LVDS_VSYNC_NEGATIVE);
    if (!t.HSyncPositive) Port |= GEN3_LVDS_HSYNC_NEGATIVE;
    if (!t.VSyncPositive) Port |= GEN3_LVDS_VSYNC_NEGATIVE;
    Dev->PanelTiming = t;
    Dev->PanelDpll = Dev->PanelDivisors = 0;
    Dev->PanelPort = Port | GEN3_LVDS_ENABLE | GEN3_LVDS_CHANNEL_A;
    KeepBacklight(Dev);
    Dev->Panel = TRUE;
    IGFX_LOG_INFO("Using the internal panel, %lux%lu at %lu kHz from its EDID", t.HActive, t.VActive, t.PixelClockKHz);
    return TRUE;
}

VOID Gen5PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    IntelWrite32(Dev, GEN5_REG_PP_CONTROL,
                 GEN3_PP_KEY | (IntelRead32(Dev, GEN5_REG_PP_CONTROL) & (GEN3_PP_ON | GEN3_PP_RESET)));
    IntelPostingRead32(Dev, GEN5_REG_PP_CONTROL);
}

VOID Gen5PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!On)
    {
        KeepBacklight(Dev);
        LightOff(Dev);
    }
    SwitchPanel(Dev, On);
    if (On) FindLevel(Dev);
    if (On && Dev->BacklightLevel) LightOn(Dev, Dev->BacklightLevel);
}

VOID Gen5PanelDark(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasPanelPort) return;
    Gen5PanelUnlock(Dev);
    const ULONG Port = IntelRead32(Dev, GEN5_REG_LVDS);
    if ((Port & GEN3_LVDS_ENABLE) || (IntelRead32(Dev, GEN5_REG_PP_STATUS) & GEN3_PP_STATUS_ON)) Gen5PanelPower(Dev, FALSE);
    if (Port & GEN3_LVDS_ENABLE) IntelWrite32(Dev, GEN5_REG_LVDS, Port & ~GEN3_LVDS_ENABLE);
    IntelPostingRead32(Dev, GEN5_REG_LVDS);
}

// ---- Brightness for Windows ----

BOOLEAN Gen5PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->Panel && Dev->BacklightCtl != 0;
}

NTSTATUS Gen5PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen5PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    *Brightness = Dev->Brightness;
    return STATUS_SUCCESS;
}

NTSTATUS Gen5PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness)
{
    PAGED_CODE();

    if (!Gen5PanelHasBacklight(Dev)) return STATUS_NOT_SUPPORTED;
    if (Brightness > 100) return STATUS_INVALID_PARAMETER;
    Dev->Brightness = Brightness;
    Dev->BrightnessSet = TRUE;
    if (!Dev->Powered)
    {
        Dev->BacklightLevel = 0; // See FindLevel. The next picture brings it.
        return STATUS_SUCCESS;
    }
    Dev->BacklightLevel = LevelFromPercent(Dev->BacklightCtl >> 16, Brightness);
    if (IntelIsPanelOn(Dev)) WriteLight(Dev, Dev->BacklightLevel); // Otherwise Gen5PanelPower does it
    IGFX_LOG_INFO("SetBrightness(%u%%): level %lu of %lu", Brightness, Dev->BacklightLevel, Dev->BacklightCtl >> 16);
    return STATUS_SUCCESS;
}

ULONG Gen5PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->Panel || !Dev->Powered) return 0;
    return IntelRead32(Dev, GEN5_REG_BLC_CPU_CTL) & 0xFFFF;
}
