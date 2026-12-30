// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// The way of a picture from a pipe in the processor to the ports in the chipset: the link (FDI), the PLL
// and the transcoder. Each pipe has its own.
#ifndef _GEN5_LINK_HXX_
#define _GEN5_LINK_HXX_

#include "../intel_hw.hxx"
#include "gen5_timing.hxx"

// Input clocks of the chipset. Only while no pipe runs. Spread: the PLL of the panel wants the spread spectrum one.
VOID Gen5ReferenceClock(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Spread);

// Mode set order: ClockOn, (pipe on), Train, PllOn, TranscoderOn, (ports).
VOID Gen5LinkClockOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const GEN5_LINK* Link);
BOOLEAN Gen5LinkTrain(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const GEN5_LINK* Link);
// Panel: its port has to be on before the PLL, and the value for it is in Dev->PanelPort.
VOID Gen5PllOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Dpll, _In_ ULONG Divisors, _In_ BOOLEAN Panel);
// Copies the timing of the pipe. Digital: DVI always gets 8 bits for each color.
VOID Gen5TranscoderOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ BOOLEAN Digital);

// All of it, whoever turned it on. The ports and the pipe are off already.
VOID Gen5LinkOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB);

#endif
