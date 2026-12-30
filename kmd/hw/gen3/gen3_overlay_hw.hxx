/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_overlay_hw.hxx

Abstract:

    Hardware overlay of Gen 3. All of this runs at PASSIVE_LEVEL.

--*/

#ifndef _GEN3_OVERLAY_HW_HXX_
#define _GEN3_OVERLAY_HW_HXX_

#include "../intel_hw.hxx"

// Without memory for its settings there is no overlay.
VOID Gen3OverlayInit(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3OverlayCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

NTSTATUS Gen3SetOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay);

// Off while the pipe is reprogrammed or blanked, and before it stops. Windows' last request is kept.
VOID Gen3OverlayAllow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Allowed);

// The ring has stopped, and a reset of the chip follows.
VOID Gen3OverlayLost(_Inout_ INTEL_HW_DEVICE* Dev);

// In gen3_hw.cxx: send these commands behind all other work and wait until they are done.
BOOLEAN Gen3SwitchOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(Count) const ULONG* Packet, _In_ ULONG Count);

#endif // _GEN3_OVERLAY_HW_HXX_
