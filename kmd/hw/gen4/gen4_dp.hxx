// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// DisplayPort monitors on the 4 series. A DisplayPort socket belongs to the same port as a DVI or HDMI
// one, and a passive adapter turns one into the other. So INTEL_PORT_DVI is this socket for either kind of
// monitor, and Dev->Dp says which kind it is. See gen4_dvi.hxx for the other kind.
#ifndef _GEN4_DP_HXX_
#define _GEN4_DP_HXX_

#include "../intel_hw.hxx"
#include "../gen3/gen3_timing.hxx"
#include "gen4_regs.hxx"

// Asks the socket for a DisplayPort monitor, and learns what it can do. Dev->Dp.There stays TRUE while such
// a monitor is only off or unplugged. FALSE if none answers.
BOOLEAN Gen4DpLook(_Inout_ INTEL_HW_DEVICE* Dev);
// After that: the monitor and its EDID
VOID Gen4DpReadMonitor(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Monitor);
// After that as well: monitors lose the signal when they restart, and some ask for a new start of the link.
VOID Gen4DpKeepLink(_Inout_ INTEL_HW_DEVICE* Dev);

// The link for this pixel clock. Without a DisplayPort monitor, it is all zero. FALSE if none is fast enough.
BOOLEAN Gen4DpFindLink(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PixelClockKHz, _Out_ INTEL_DP_LINK* Link);
// The pipe runs with the clock of the link, and leaves out what the picture does not need.
GEN3_PLL Gen4DpPll(_In_ const INTEL_DP_LINK* Link);

// Mode set order: Off, (PLL and timings), Program, (pipe on), Enable.
VOID Gen4DpProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ const INTEL_DP_LINK* Link);
VOID Gen4DpEnable(_Inout_ INTEL_HW_DEVICE* Dev);
// Every DisplayPort output, also one that the BIOS has lit. Its pipe must not stop before the port.
VOID Gen4DpOff(_In_ const INTEL_HW_DEVICE* Dev);
// Standby for a monitor that gets no signal for a while. Enable wakes it.
VOID Gen4DpSleep(_Inout_ INTEL_HW_DEVICE* Dev);

// See IntelHwDdcWrite. Bus is that of Gen4DpReadMonitor.
static __inline bool Gen4DpIsBus(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Bus)
{
    return Dev->Dp.Port != 0 && Bus == Dev->Dp.Port + GEN4_DP_AUX_CONTROL;
}
NTSTATUS Gen4DpDdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size);
NTSTATUS Gen4DpDdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size);

#endif
