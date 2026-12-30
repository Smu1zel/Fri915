// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Composite video, S-Video and component video (YPbPr). They come from the TV encoder inside the
// 915GM and 945GM(E), or from an encoder on the SDVO link, see gen3_sdvo.cxx. The user has one
// socket for all three, and the load on its pins tells which cable is in it.
//
// The encoder inside the chip reads the picture of either pipe, scales it, makes two fields of it
// where the signal has them, and sets the pace: the pipe waits for it.
#ifndef _GEN3_TV_HXX_
#define _GEN3_TV_HXX_

#include "../intel_hw.hxx"

// Is there an encoder in the chip, with a socket on the board? Call once, before anything else.
BOOLEAN Gen3TvFind(_Inout_ INTEL_HW_DEVICE* Dev);

// Which cable has a TV at its end, INTEL_TV_*? Of either encoder. Dev->TvCable keeps the last one.
ULONG Gen3TvLook(_Inout_ INTEL_HW_DEVICE* Dev);

// What this TV can show with Dev->TvCable, TvFormat and TvComponent
VOID Gen3TvModes(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_MODES* Modes);

// Format, size, position and colors, for the next Program. FALSE if they cannot be used.
BOOLEAN Gen3TvSetPicture(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const IGFX_TV_SETTINGS* Settings);
ULONG Gen3TvControls(_Inout_ INTEL_HW_DEVICE* Dev); // IGFX_TV_*

// Index into g_Gen3TvStandards
ULONG Gen3TvStandard(_In_ const INTEL_HW_DEVICE* Dev);

// The encoder in the chip. Mode set order: Disable, (pipe off, PLL with this clock), Program,
// (pipe on), Enable.
ULONG Gen3TvClock(_In_ const INTEL_HW_DEVICE* Dev);
VOID Gen3TvDisable(_In_ INTEL_HW_DEVICE* Dev);
VOID Gen3TvProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing);
VOID Gen3TvEnable(_In_ INTEL_HW_DEVICE* Dev);

// Does the table that the video BIOS keeps about the board name a TV socket? TRUE if it says nothing.
BOOLEAN Gen3BiosHasTv(_In_reads_bytes_(Size) const UCHAR* Rom, _In_ ULONG Size);

#endif
