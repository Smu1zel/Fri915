// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// The ports of the chipset next to a Gen 5 processor: VGA, and DVI or HDMI at port B, C or D. INTEL_PORT_DVI
// is one of the three, Dev->SdvoPort with the pins Dev->DviPins. DisplayPort is only turned off, and SDVO
// cards are not used.
#ifndef _GEN5_PORTS_HXX_
#define _GEN5_PORTS_HXX_

#include "../intel_hw.hxx"

#define GEN5_DVI_MIN_KHZ 25000u
#define GEN5_DVI_MAX_KHZ 165000u

// Uses the first port with a monitor, else the first one that the board has.
VOID Gen5FindDviPort(_Inout_ INTEL_HW_DEVICE* Dev);
// A laptop whose panel is at a DisplayPort in the processor
BOOLEAN Gen5OnlyHasEdp(_In_ const INTEL_HW_DEVICE* Dev);

// On after the transcoder, off before it. DviOff takes any of the ports, also when the BIOS has lit it.
VOID Gen5DviOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing);
VOID Gen5DviOff(_In_ const INTEL_HW_DEVICE* Dev);
VOID Gen5DisplayPortOff(_In_ const INTEL_HW_DEVICE* Dev);
VOID Gen5VgaOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing);
VOID Gen5VgaOff(_In_ const INTEL_HW_DEVICE* Dev);

BOOLEAN Gen5WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG Gen5SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
BOOLEAN Gen5FindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors);

#endif
