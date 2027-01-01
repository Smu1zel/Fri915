// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// The DVI and HDMI ports of the 4 series, without an encoder. INTEL_PORT_DVI is one of them, or an SDVO
// encoder. Dev->DviPins tells which. With Dev->Dp.There, the monitor at the port takes DisplayPort signals.
#ifndef _GEN4_DVI_HXX_
#define _GEN4_DVI_HXX_

#include "../intel_hw.hxx"

#define GEN4_DVI_MIN_KHZ 20000u
#define GEN4_DVI_MAX_KHZ 165000u

// Can there be an encoder at all? Always TRUE before the 4 series.
BOOLEAN Gen4MayHaveEncoder(_In_ const INTEL_HW_DEVICE* Dev);
// Uses the first port with a monitor. FALSE if there is none. Then Port is the one to use anyway, or 0.
BOOLEAN Gen4FindDviPort(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Port);
VOID Gen4UseDviPort(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port);

// Before the pipe is on, and after it. Program is only for a DVI or HDMI monitor without an encoder. Enable and
// Disable are for all kinds of monitors at INTEL_PORT_DVI. Set Standby when the monitor gets no signal for a
// while, so that it can save power.
VOID Gen4DviProgram(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing);
VOID Gen4DviEnable(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4DviDisable(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Standby);

#endif
