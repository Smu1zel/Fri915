// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Display output selection for Gen 3: internal panel, analog VGA, or DVI through an SDVO encoder.
#ifndef _GEN3_SDVO_HXX_
#define _GEN3_SDVO_HXX_

#include "intel_hw.hxx"

// Choose the output to drive. Call once after MMIO is mapped.
VOID Gen3DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev);

NTSTATUS Gen3ReadEdid(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);
// Of the internal panel, with the right checksum
NTSTATUS Gen3ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

// SDVO needs a 100-200 MHz link clock, so slow modes repeat each pixel 2 or 4 times.
// See IntelHwWatchMonitors and the ones after it. FindOutput turns the old output off if it changes.
BOOLEAN Gen3WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG Gen3SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
BOOLEAN Gen3FindOutput(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid, _Out_ BOOLEAN* Changed);
ULONG Gen3SdvoMultiplier(_In_ ULONG PixelClockKHz);

// Mode set order: Disable, (PLL and timings), Program, (pipe on), Enable.
VOID Gen3SdvoDisable(_Inout_ INTEL_HW_DEVICE* Dev);
NTSTATUS Gen3SdvoProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ ULONG Multiplier);
VOID Gen3SdvoEnable(_Inout_ INTEL_HW_DEVICE* Dev);

#endif
