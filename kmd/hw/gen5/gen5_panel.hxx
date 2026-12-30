// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Internal panel of laptops (LVDS) with a Gen 5 processor. Panels at the DisplayPort of the processor (eDP) are
// not supported.
#ifndef _GEN5_PANEL_HXX_
#define _GEN5_PANEL_HXX_

#include "../intel_hw.hxx"

// Uses the panel if the BIOS has lit it. The clock, the port and the pipe are then kept as they are.
BOOLEAN Gen5PanelLit(_Inout_ INTEL_HW_DEVICE* Dev);
// For a dark panel that answers with an EDID, if need be after it got power for that.
BOOLEAN Gen5PanelFromEdid(_Inout_ INTEL_HW_DEVICE* Dev);
// What Dev->PanelPort says
BOOLEAN Gen5PanelOnPipeB(_In_ const INTEL_HW_DEVICE* Dev);
ULONG Gen5PanelBits(_In_ const INTEL_HW_DEVICE* Dev); // Of a pixel

// Lets the display registers be written while the panel has power. Mobile chips only.
VOID Gen5PanelUnlock(_In_ const INTEL_HW_DEVICE* Dev);

// Mode set order: Dark, (pipe off), (the port goes on with the PLL), Power.
VOID Gen5PanelDark(_Inout_ INTEL_HW_DEVICE* Dev); // Also when this driver does not use the panel
VOID Gen5PanelPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On); // With the backlight

// Backlight brightness control (0..100) for DXGK_BRIGHTNESS_INTERFACE.
BOOLEAN  Gen5PanelHasBacklight(_In_ const INTEL_HW_DEVICE* Dev);
NTSTATUS Gen5PanelGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
NTSTATUS Gen5PanelSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);
ULONG    Gen5PanelBacklightMark(_In_ const INTEL_HW_DEVICE* Dev);

#endif
