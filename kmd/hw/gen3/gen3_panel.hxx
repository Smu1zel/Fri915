// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Internal panel of laptops (LVDS). On Gen 3 only pipe B can drive it.
#ifndef _GEN3_PANEL_HXX_
#define _GEN3_PANEL_HXX_

#include "../intel_hw.hxx"
#include "gen3_timing.hxx"

// Uses the panel if the BIOS has lit it. The clock and the port are then kept as they are.
BOOLEAN Gen3PanelLit(_Inout_ INTEL_HW_DEVICE* Dev);
// For a dark panel that answers with an EDID.
BOOLEAN Gen3PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(128) const UCHAR* Edid);
// Temporarily powers a dark panel (with BIOS delays) to read its EDID on hot-swap.
BOOLEAN Gen3PanelWakeEdid(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

// Lets the display registers be written while the panel has power. Mobile chips only.
VOID Gen3PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev);

// Mode set order: Dark, (pipe off, PLL divisors), Port, (PLL, timings), Fit, (pipe on), Power.
VOID Gen3PanelDark(_Inout_ INTEL_HW_DEVICE* Dev); // Also when this driver does not use the panel
VOID Gen3PanelPort(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Border);
VOID Gen3PanelFit(_In_ const INTEL_HW_DEVICE* Dev, _In_ const GEN3_PANEL_FIT* Fit);
VOID Gen3PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On); // With the backlight

// Backlight brightness control (0..100) for DXGK_BRIGHTNESS_INTERFACE.
BOOLEAN  Gen3PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev);
NTSTATUS Gen3PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
NTSTATUS Gen3PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);
ULONG    Gen3PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev);

// Dimming by content, see gen3_dimming.hxx. One step, or back to normal if it is not allowed or
// not possible now. FALSE: nothing to do for a while. 945GM only.
BOOLEAN  Gen3PanelDim(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Allowed);
VOID     Gen3PanelStopDimming(_Inout_ INTEL_HW_DEVICE* Dev); // At once

#endif
