// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Internal panel of laptops (LVDS) with a GM965 or GME965. Either pipe can drive it.
#ifndef _GEN4_PANEL_HXX_
#define _GEN4_PANEL_HXX_

#include "../intel_hw.hxx"
#include "gen4_timing.hxx"

// Uses the panel if the BIOS has lit it. The clock, the port and the pipe are then kept as they are.
BOOLEAN Gen4PanelLit(_Inout_ INTEL_HW_DEVICE* Dev);
// For a dark panel that answers with an EDID, if need be after it got power for that.
BOOLEAN Gen4PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev);
// Which pipe Dev->PanelPort is for
BOOLEAN Gen4PanelOnPipeB(_In_ const INTEL_HW_DEVICE* Dev);

// Lets the display registers be written while the panel has power. Mobile chips only.
VOID Gen4PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev);

// Mode set order: Dark, (pipe off, PLL divisors), Port, (PLL, timings), Fit, (pipe on), Power.
VOID Gen4PanelDark(_Inout_ INTEL_HW_DEVICE* Dev); // Also when this driver does not use the panel
VOID Gen4PanelPort(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Border);
VOID Gen4PanelFit(_In_ const INTEL_HW_DEVICE* Dev, _In_ const GEN3_PANEL_FIT* Fit);
VOID Gen4PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On); // With the backlight

// Backlight brightness control (0..100) for DXGK_BRIGHTNESS_INTERFACE.
BOOLEAN  Gen4PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev);
NTSTATUS Gen4PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
NTSTATUS Gen4PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);
ULONG    Gen4PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev);

#endif
