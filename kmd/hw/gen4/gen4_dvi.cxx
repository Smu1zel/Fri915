/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_dvi.cxx

Abstract:

    The DVI and HDMI ports of the 4 series. Unlike the chips before it, it sends the signal by itself
    and needs no encoder on the SDVO link, though boards may still have one. HDMI monitors get a DVI
    signal, without sound. The DisplayPort outputs are only turned off.

Environment:

    Kernel mode only

Notes:

    Detection and setup follow intel_display.c, intel_hdmi.c and intel_dp.c of Linux 2.6.39, which
    have this license:

    Copyright 2006 Dave Airlie <airlied@linux.ie>
    Copyright (c) 2006-2009 Intel Corporation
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
#include "gen4_hw.hxx"
#include "gen4_regs.hxx"
#include "gen4_dvi.hxx"
#include "../gen3/gen3_sdvo.hxx"

#pragma code_seg("PAGE")

static const struct { ULONG Port, Pins; } g_DviPorts[] =
{
    { INTEL_REG_SDVOB, INTEL_REG_GPIOE },
    { INTEL_REG_SDVOC, INTEL_REG_GPIOD },
};

BOOLEAN Gen4MayHaveEncoder(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    // An encoder at the second port shows up at the first one too.
    return !IntelIs4Series(Dev) || (IntelRead32(Dev, INTEL_REG_SDVOB) & GEN4_PORT_DETECTED);
}

VOID Gen4UseDviPort(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port)
{
    PAGED_CODE();

    Gen3ForgetSdvo(Dev);
    Dev->SdvoPort = Port;
    Dev->DviPins = Port == INTEL_REG_SDVOB ? INTEL_REG_GPIOE : INTEL_REG_GPIOD;
}

BOOLEAN Gen4FindDviPort(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Port)
{
    PAGED_CODE();

    *Port = 0;
    if (!IntelIs4Series(Dev)) return FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_DviPorts); ++i)
    {
        if (!(IntelRead32(Dev, g_DviPorts[i].Port) & GEN4_PORT_DETECTED) ||
            (Gen4MayHaveEncoder(Dev) && Gen3HasEncoder(Dev, g_DviPorts[i].Port))) continue;
        IGFX_LOG_INFO("The board has a DVI, HDMI or DisplayPort socket at port %c", i ? 'C' : 'B');
        if (!*Port) *Port = g_DviPorts[i].Port;
        Gen4UseDviPort(Dev, g_DviPorts[i].Port);
        if (!Gen3HasDigitalMonitor(Dev, g_DviPorts[i].Pins)) continue;
        IGFX_LOG_INFO("DVI or HDMI monitor at port %c", i ? 'C' : 'B');
        *Port = g_DviPorts[i].Port;
        return TRUE;
    }
    Gen3ForgetSdvo(Dev);
    return FALSE;
}

// The first write does not always stick.
static VOID WritePort(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Value)
{
    PAGED_CODE();

    for (ULONG i = 0; i < 2; ++i)
    {
        IntelWrite32(Dev, Dev->SdvoPort, Value);
        IntelPostingRead32(Dev, Dev->SdvoPort);
    }
}

VOID Gen4DviProgram(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    WritePort(Dev, GEN4_PORT_TMDS | GEN3_SDVO_BORDER_ENABLE | (PipeB ? GEN3_SDVO_PIPE_B : 0) |
                       (Timing->HSyncPositive ? GEN4_SDVO_HSYNC_ACTIVE_HIGH : 0) |
                       (Timing->VSyncPositive ? GEN4_SDVO_VSYNC_ACTIVE_HIGH : 0));
}

VOID Gen4DviEnable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->DviPins) WritePort(Dev, IntelRead32(Dev, Dev->SdvoPort) | GEN3_SDVO_ENABLE);
    else Gen3SdvoEnable(Dev);
}

VOID Gen4DisplayPortOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const ULONG Ports[] = { GEN4_REG_DP_B, GEN4_REG_DP_C, GEN4_REG_DP_D };
    if (!IntelIs4Series(Dev)) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Ports); ++i)
    {
        ULONG Value = IntelRead32(Dev, Ports[i]);
        if (!(Value & GEN4_DP_ENABLE)) continue;
        // The link has to be idle for a frame first.
        Value = (Value & ~GEN4_DP_PATTERN_MASK) | GEN4_DP_PATTERN_IDLE;
        IntelWrite32(Dev, Ports[i], Value);
        IntelPostingRead32(Dev, Ports[i]);
        LARGE_INTEGER Interval;
        Interval.QuadPart = -10000LL * 17;
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        IntelWrite32(Dev, Ports[i], Value & ~GEN4_DP_ENABLE);
        IntelPostingRead32(Dev, Ports[i]);
        IGFX_LOG_WARN("DisplayPort %c is off now, it is not supported", 'B' + (CHAR)i);
    }
}
