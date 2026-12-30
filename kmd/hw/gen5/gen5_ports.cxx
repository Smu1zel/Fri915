/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_ports.cxx

Abstract:

    VGA, DVI and HDMI in the chipset next to a Gen 5 processor, and which monitors are there.

Environment:

    Kernel mode only

Notes:

    The sequences follow intel_crt.c, intel_hdmi.c and intel_dp.c of Linux
    2.6.39 and 4.4, which have this license:

    Copyright (c) 2006-2009 Intel Corporation
    Copyright 2006 Dave Airlie <airlied@linux.ie>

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
       Jesse Barnes <jesse.barnes@intel.com>
       Keith Packard <keithp@keithp.com>

--*/

#include "bdd.hxx"
#include "gen5_hw.hxx"
#include "gen5_ports.hxx"
#include "../gen3/gen3_sdvo.hxx"

#pragma code_seg("PAGE")

static const struct { ULONG Port, Pins, Dp, Event, Watch; } g_Ports[] =
{
    { GEN5_REG_HDMI_B, GEN5_REG_GPIO_B, GEN5_REG_DP_B, GEN5_SDE_PORT_B, GEN5_HOTPLUG_B },
    { GEN5_REG_HDMI_C, GEN5_REG_GPIO_C, GEN5_REG_DP_C, GEN5_SDE_PORT_C, GEN5_HOTPLUG_C },
    { GEN5_REG_HDMI_D, GEN5_REG_GPIO_D, GEN5_REG_DP_D, GEN5_SDE_PORT_D, GEN5_HOTPLUG_D },
};

static VOID Write(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Reg, _In_ ULONG Value)
{
    IntelWrite32(Dev, Reg, Value);
    IntelPostingRead32(Dev, Reg);
}

// The event of the port in use, zero without one. Watch turns its detection on.
static ULONG DviEvent(_In_ const INTEL_HW_DEVICE* Dev, _Out_ ULONG* Watch)
{
    *Watch = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Ports); ++i)
    {
        if (Dev->SdvoPort != g_Ports[i].Port) continue;
        *Watch = g_Ports[i].Watch;
        return g_Ports[i].Event;
    }
    return 0;
}

VOID Gen5FindDviPort(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Use = RTL_NUMBER_OF(g_Ports);
    Gen3ForgetSdvo(Dev);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Ports); ++i)
    {
        if (!(IntelRead32(Dev, g_Ports[i].Port) & GEN4_PORT_DETECTED)) continue;
        // The first port can also have a card with an encoder, which wants another signal.
        if (i == 0 && (Gen3Answers(Dev, g_Ports[i].Pins, 0x70) || Gen3Answers(Dev, g_Ports[i].Pins, 0x72)))
        {
            IGFX_LOG_WARN("There is an SDVO card, which is not supported with this chip");
            continue;
        }
        IGFX_LOG_INFO("The board has a DVI, HDMI or DisplayPort socket at port %c", 'B' + (CHAR)i);
        if (Use == RTL_NUMBER_OF(g_Ports)) Use = i;
        if (!Gen3HasDigitalMonitor(Dev, g_Ports[i].Pins)) continue;
        IGFX_LOG_INFO("DVI or HDMI monitor at port %c", 'B' + (CHAR)i);
        Use = i;
        break;
    }
    if (Use == RTL_NUMBER_OF(g_Ports)) return; // Only VGA
    Dev->SdvoPort = g_Ports[Use].Port;
    Dev->DviPins = g_Ports[Use].Pins;
}

BOOLEAN Gen5OnlyHasEdp(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    return Dev->ChipInfo->IsMobile && !(IntelRead32(Dev, GEN5_REG_LVDS) & GEN5_LVDS_DETECTED) &&
           (IntelRead32(Dev, GEN5_REG_DP_A) & GEN5_DP_DETECTED) && !(IntelRead32(Dev, GEN5_REG_FUSES) & GEN5_FUSE_NO_EDP);
}

VOID Gen5DviOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    const ULONG Value = GEN4_PORT_TMDS | (PipeB ? GEN3_SDVO_PIPE_B : 0) |
                        (Timing->HSyncPositive ? GEN4_SDVO_HSYNC_ACTIVE_HIGH : 0) |
                        (Timing->VSyncPositive ? GEN4_SDVO_VSYNC_ACTIVE_HIGH : 0);
    Write(Dev, Dev->SdvoPort, Value);
    // The first write does not always stick.
    for (ULONG i = 0; i < 2; ++i) Write(Dev, Dev->SdvoPort, Value | GEN3_SDVO_ENABLE);
}

VOID Gen5DviOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Ports); ++i)
    {
        const ULONG Port = g_Ports[i].Port;
        ULONG Value = IntelRead32(Dev, Port);
        if (!(Value & GEN3_SDVO_ENABLE)) continue;
        Write(Dev, Port, Value &= ~GEN3_SDVO_ENABLE);
        if (!(Value & GEN3_SDVO_PIPE_B)) continue;
        // A port that is off but still selects transcoder B keeps DisplayPort from using A. The selection
        // only changes while the port is on.
        Value &= ~GEN3_SDVO_PIPE_B;
        for (ULONG j = 0; j < 2; ++j) Write(Dev, Port, Value | GEN3_SDVO_ENABLE);
        Write(Dev, Port, Value);
    }
}

VOID Gen5DisplayPortOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Ports); ++i)
    {
        const ULONG Port = g_Ports[i].Dp;
        ULONG Value = IntelRead32(Dev, Port);
        if (!(Value & GEN4_DP_ENABLE)) continue;
        // The link has to be idle for a frame first.
        Write(Dev, Port, Value = (Value & ~GEN4_DP_PATTERN_MASK) | GEN4_DP_PATTERN_IDLE);
        Gen4SleepMs(17);
        Write(Dev, Port, Value &= ~GEN4_DP_ENABLE);
        if (Value & GEN5_DP_PIPE_B)
        {
            // The same as in Gen5DviOff
            Value &= ~(GEN5_DP_PIPE_B | GEN4_DP_PATTERN_MASK);
            Write(Dev, Port, Value | GEN4_DP_ENABLE);
            Write(Dev, Port, Value);
        }
        IGFX_LOG_WARN("DisplayPort %c is off now, it is not supported", 'B' + (CHAR)i);
    }
}

VOID Gen5VgaOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    Write(Dev, GEN5_REG_ADPA, GEN3_ADPA_DAC_ENABLE | GEN5_ADPA_WATCH | (PipeB ? GEN3_ADPA_PIPE_SELECT_B : GEN3_ADPA_PIPE_SELECT_A) |
                                  (Timing->HSyncPositive ? GEN3_ADPA_HSYNC_ACTIVE_HIGH : 0) |
                                  (Timing->VSyncPositive ? GEN3_ADPA_VSYNC_ACTIVE_HIGH : 0));
}

// Monitors go to standby when both sync signals stop.
VOID Gen5VgaOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Value = IntelRead32(Dev, GEN5_REG_ADPA);
    if (Value & GEN3_ADPA_DAC_ENABLE)
        Write(Dev, GEN5_REG_ADPA, (Value & GEN3_ADPA_PIPE_SELECT_B) | GEN5_ADPA_WATCH | GEN3_ADPA_HSYNC_CNTL_DIS | GEN3_ADPA_VSYNC_CNTL_DIS);
}

// ---- Which monitors are there ----

// The chipset measures the load on the analog pins now and then. It does so at once when asked, but
// not while it sends a picture.
static BOOLEAN SenseVga(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Before = IntelRead32(Dev, GEN5_REG_ADPA);
    BOOLEAN Done = TRUE;
    if (!(Before & GEN3_ADPA_DAC_ENABLE) || (Before & GEN5_ADPA_WATCH) != GEN5_ADPA_WATCH)
    {
        // It also reports a change, which is none.
        const ULONG Mask = IntelRead32(Dev, GEN5_REG_SDEIMR);
        Write(Dev, GEN5_REG_SDEIMR, Mask | GEN5_SDE_VGA);
        Write(Dev, GEN5_REG_ADPA, (Before & ~GEN3_ADPA_DAC_ENABLE) | GEN5_ADPA_WATCH | GEN5_ADPA_SENSE);
        Done = FALSE;
        for (ULONG Waited = 0; Waited < 1000 && !Done; Waited += 5)
        {
            Gen4SleepMs(5);
            Done = !(IntelRead32(Dev, GEN5_REG_ADPA) & GEN5_ADPA_SENSE);
        }
        Write(Dev, GEN5_REG_ADPA, (Before & ~GEN5_ADPA_SENSE) | GEN5_ADPA_WATCH);
        Write(Dev, GEN5_REG_SDEIIR, GEN5_SDE_VGA);
        Write(Dev, GEN5_REG_SDEIMR, Mask);
    }
    const ULONG Found = IntelRead32(Dev, GEN5_REG_ADPA);
    IGFX_LOG_INFO("Sensing VGA: %08X%s", Found, Done ? "" : ", no answer");
    return Done && (Found & GEN5_ADPA_MONITOR_MASK);
}

static BOOLEAN DviAttached(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Watch;
    return (IntelRead32(Dev, GEN5_REG_SDEISR) & DviEvent(Dev, &Watch)) != 0;
}

BOOLEAN Gen5FindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL || !Dev->Powered) return FALSE;
    if (Dev->Panel)
    {
        Monitors[0].Connected = TRUE;
        Monitors[0].HasEdid = NT_SUCCESS(Gen3ReadEdid(Dev, GEN5_REG_GPIO_PANEL, Monitors[0].Edid));
        return TRUE;
    }
    INTEL_MONITOR Vga, Dvi;
    Gen3LookAtPins(Dev, GEN5_REG_GPIO_VGA, DviAttached, SenseVga, &Vga, &Dvi);
    if (!Vga.Connected && !Dvi.Connected) return FALSE;
    if (Dev->PipeCount > 1)
    {
        Monitors[0] = Dvi;
        Monitors[1] = Vga;
        return TRUE;
    }
    Monitors[0] = Vga;
    return Vga.Connected;
}

BOOLEAN Gen5WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->Panel || !Dev->Powered) return FALSE;
    ULONG Watch;
    const ULONG Events = GEN5_SDE_VGA | DviEvent(Dev, &Watch);
    const ULONG Adpa = IntelRead32(Dev, GEN5_REG_ADPA);
    if ((Adpa & GEN5_ADPA_WATCH) != GEN5_ADPA_WATCH) Write(Dev, GEN5_REG_ADPA, Adpa | GEN5_ADPA_WATCH);
    Write(Dev, GEN5_REG_PORT_HOTPLUG, Watch);
    Write(Dev, GEN5_REG_SDEIIR, Events);
    // SDEIER is always open for these, because the interrupt handler changes it.
    Write(Dev, GEN5_REG_SDEIMR, ~Events);
    Dev->MonitorIrq = TRUE;
    Gen5MaskDisplay(Dev);
    IGFX_LOG_INFO("Waiting for monitors, %08X", Events);
    return TRUE;
}

// Only whether something answers on the pins
ULONG Gen5SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->Panel) return 0;
    return (Gen3Answers(Dev, GEN5_REG_GPIO_VGA, 0xA0) ? 1u : 0) | (Dev->DviPins && Gen3Answers(Dev, Dev->DviPins, 0xA0) ? 2u : 0);
}
