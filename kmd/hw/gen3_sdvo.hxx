// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Display output selection for Gen 3: internal panel, analog VGA, or DVI through an SDVO encoder.
#ifndef _GEN3_SDVO_HXX_
#define _GEN3_SDVO_HXX_

#include "intel_hw.hxx"

// Find the panel or the DVI encoder. Call once after MMIO is mapped.
VOID Gen3DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev);

// Which monitors are at the two ports now? Not with a panel.
VOID Gen3LookAtPorts(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi);
// Of the internal panel, with the right checksum
NTSTATUS Gen3ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

// See IntelHwWatchMonitors and the one after it.
BOOLEAN Gen3WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG Gen3SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);

// SDVO needs a 100-200 MHz link clock, so slow modes repeat each pixel 2 or 4 times.
ULONG Gen3SdvoMultiplier(_In_ ULONG PixelClockKHz);

// Mode set order: Disable, (PLL and timings), Program, (pipe on), Enable.
VOID Gen3SdvoDisable(_Inout_ INTEL_HW_DEVICE* Dev);
NTSTATUS Gen3SdvoProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ ULONG Multiplier);
VOID Gen3SdvoEnable(_Inout_ INTEL_HW_DEVICE* Dev);

#endif
