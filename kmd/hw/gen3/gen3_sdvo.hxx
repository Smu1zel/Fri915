// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Display output selection for Gen 3: internal panel, analog VGA, or DVI or a TV through an SDVO encoder.
#ifndef _GEN3_SDVO_HXX_
#define _GEN3_SDVO_HXX_

#include "../intel_hw.hxx"

// Find the panel or the encoder on the SDVO link. Call once after MMIO is mapped.
VOID Gen3DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev);

// Parts of that. Find returns FALSE if no DVI monitor answers. Then Encoder is the one to use anyway,
// and Use takes it, or none if there is none.
BOOLEAN Gen3FindDviMonitor(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Encoder);
VOID Gen3UseEncoder(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Encoder);
VOID Gen3ForgetSdvo(_Inout_ INTEL_HW_DEVICE* Dev);
// Does an encoder answer for SDVOB or SDVOC?
BOOLEAN Gen3HasEncoder(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port);
// Does a monitor with a digital EDID answer on these pins?
BOOLEAN Gen3HasDigitalMonitor(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins);
VOID Gen3SdvoWritePort(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port, _In_ ULONG Value);

// Which monitors are at the two ports now? Not with a panel.
VOID Gen3LookAtPorts(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi);
// Only VGA, because something else has already answered at the other port
VOID Gen3LookAtVga(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga);
// The same with other pins and other ways to sense a monitor. Those of DVI are Dev->DviPins. With NULL for
// DviAttached, it does not look at the DVI port.
typedef BOOLEAN (*GEN3_SENSE)(_In_ INTEL_HW_DEVICE* Dev);
VOID Gen3LookAtPins(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG AnalogPins, _In_opt_ GEN3_SENSE DviAttached, _In_ GEN3_SENSE VgaSensed,
                    _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi);
// Writes what was found to the log.
VOID Gen3LogEdid(_In_ PCSTR Name, _In_ const INTEL_MONITOR* Monitor);
// Does anything answer to this address? Takes a millisecond.
BOOLEAN Gen3Answers(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins, _In_ UCHAR Address);
// Both with the right checksum. The second one is that of the internal panel.
NTSTATUS Gen3ReadEdid(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins, _Out_writes_(128) UCHAR* Edid);
NTSTATUS Gen3ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

// See IntelHwDdcWrite.
NTSTATUS Gen3DdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size);
NTSTATUS Gen3DdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size);

// See IntelHwWatchMonitors and the one after it.
BOOLEAN Gen3WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG Gen3SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);

// SDVO needs a 100-200 MHz link clock, so slow modes repeat each pixel 2 or 4 times.
ULONG Gen3SdvoMultiplier(_In_ ULONG PixelClockKHz);

// The same for a card with TV outputs, see gen3_tv.hxx. Cable: what is connected now, INTEL_TV_*.
ULONG Gen3SdvoTvCable(_Inout_ INTEL_HW_DEVICE* Dev);
BOOLEAN Gen3SdvoKnowsTv(_Inout_ INTEL_HW_DEVICE* Dev); // The signal of Dev->TvFormat and TvComponent
ULONG Gen3SdvoTvControls(_Inout_ INTEL_HW_DEVICE* Dev); // IGFX_TV_*
// The encoder names the timing that it wants for this mode. FALSE if there is none.
BOOLEAN Gen3SdvoTvTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing, _Out_ INTEL_DISPLAY_TIMING* Link);
// No signal, but the link goes on. The pipe runs with a clock that comes from the encoder.
VOID Gen3SdvoTvOff(_Inout_ INTEL_HW_DEVICE* Dev);

// Mode set order: Disable, (for a TV its timing), (PLL and timings), Program, (pipe on), Enable.
// Timing is that of the monitor.
VOID Gen3SdvoDisable(_Inout_ INTEL_HW_DEVICE* Dev);
NTSTATUS Gen3SdvoProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ ULONG Multiplier);
VOID Gen3SdvoEnable(_Inout_ INTEL_HW_DEVICE* Dev);

#endif
