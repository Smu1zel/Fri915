/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_regs_common.hxx

Abstract:

    Generation-agnostic Intel PCI IDs and common display register offsets
    shared across Intel Gen 3 to Gen 5 display engines.

Environment:

    Kernel mode only

Notes:

    Register offsets cross-referenced with i915_reg.h of Linux 2.6.39,
    which has this license:

    Copyright 2003 Tungsten Graphics, Inc., Cedar Park, Texas.
    All Rights Reserved.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sub license,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the
    next paragraph) shall be included in all copies or substantial portions
    of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
    OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
    IN NO EVENT SHALL TUNGSTEN GRAPHICS AND/OR ITS SUPPLIERS BE LIABLE FOR
    ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
    TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
    SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

--*/

#ifndef _INTEL_REGS_COMMON_HXX_
#define _INTEL_REGS_COMMON_HXX_

#define INTEL_PCI_VENDOR_ID         0x8086

// Intel Gen 3 PCI Device IDs (Function 0 display controllers)
#define PCI_DEVICE_ID_INTEL_915G    0x2582
#define PCI_DEVICE_ID_INTEL_E7221   0x258A
#define PCI_DEVICE_ID_INTEL_915GM   0x2592
#define PCI_DEVICE_ID_INTEL_945G    0x2772
#define PCI_DEVICE_ID_INTEL_945GM   0x27A2
#define PCI_DEVICE_ID_INTEL_945GME  0x27AE
#define PCI_DEVICE_ID_INTEL_G33_D   0x29C2
#define PCI_DEVICE_ID_INTEL_Q35_D   0x29B2
#define PCI_DEVICE_ID_INTEL_Q33_D   0x29D2
#define PCI_DEVICE_ID_INTEL_PNV_D   0xA001
#define PCI_DEVICE_ID_INTEL_PNV_M   0xA011

// Intel Gen 4 PCI Device IDs, the same function
#define PCI_DEVICE_ID_INTEL_946GZ   0x2972
#define PCI_DEVICE_ID_INTEL_G35     0x2982
#define PCI_DEVICE_ID_INTEL_Q965    0x2992
#define PCI_DEVICE_ID_INTEL_G965    0x29A2
#define PCI_DEVICE_ID_INTEL_GM965   0x2A02
#define PCI_DEVICE_ID_INTEL_GME965  0x2A12
#define PCI_DEVICE_ID_INTEL_GM45    0x2A42
#define PCI_DEVICE_ID_INTEL_4_E     0x2E02 // Known only by its number
#define PCI_DEVICE_ID_INTEL_Q45     0x2E12
#define PCI_DEVICE_ID_INTEL_G45     0x2E22
#define PCI_DEVICE_ID_INTEL_G41     0x2E32
#define PCI_DEVICE_ID_INTEL_B43     0x2E42
#define PCI_DEVICE_ID_INTEL_B43_2   0x2E92

// Intel Gen 5 PCI Device IDs, the same function
#define PCI_DEVICE_ID_INTEL_ILK_D   0x0042
#define PCI_DEVICE_ID_INTEL_ILK_M   0x0046

// Common GTT / Page Table Control
#define INTEL_REG_PGTBL_CTL         0x02020

// Common Primary Render Ringbuffer (PRB0) & Hardware Status Page
#define INTEL_REG_PGTBL_ER          0x02024
#define INTEL_REG_PRB0_TAIL         0x02030
#define INTEL_REG_PRB0_HEAD         0x02034
#define INTEL_REG_PRB0_START        0x02038
#define INTEL_REG_PRB0_CTL          0x0203C
#define INTEL_REG_HWS_PGA           0x02080
#define INTEL_REG_IPEIR             0x02088
#define INTEL_REG_IPEHR             0x0208C
#define INTEL_REG_INSTDONE          0x02090

// Common Interrupt Control Registers (Gen 3 / Gen 4)
#define INTEL_REG_HWSTAM            0x02098
#define INTEL_REG_IER               0x020A0
#define INTEL_REG_IIR               0x020A4
#define INTEL_REG_IMR               0x020A8
#define INTEL_REG_ISR               0x020AC
#define INTEL_REG_INSTPM            0x020C0
#define INTEL_REG_ACTHD             0x020C8
#define INTEL_REG_FW_BLC            0x020D8
#define INTEL_REG_FW_BLC2           0x020DC
#define INTEL_REG_FW_BLC_SELF       0x020E0
#define INTEL_REG_MI_ARB_STATE      0x020E4
#define INTEL_REG_CACHE_MODE_0      0x02120

// Common Display Clocks (Pipe A / Pipe B)
#define INTEL_REG_DPLL_A            0x06014
#define INTEL_REG_DPLL_B            0x06018
#define INTEL_REG_FPA0              0x06040
#define INTEL_REG_FPA1              0x06044
#define INTEL_REG_FPB0              0x06048
#define INTEL_REG_FPB1              0x0604C

// Common Pipe A Timing Registers
#define INTEL_REG_D_STATE           0x06104
#define INTEL_REG_DSPCLK_GATE_D     0x06200
#define INTEL_REG_RENCLK_GATE_D1    0x06204
#define INTEL_REG_RENCLK_GATE_D2    0x06208
#define INTEL_REG_OVADD             0x30000 // Address of the settings of the overlay
#define INTEL_REG_DOVSTA            0x30008
#define INTEL_REG_OGAMC5            0x30010 // Down to OGAMC0 at 0x30024
#define INTEL_REG_HTOTAL_A          0x60000
#define INTEL_REG_HBLANK_A          0x60004
#define INTEL_REG_HSYNC_A           0x60008
#define INTEL_REG_VTOTAL_A          0x6000C
#define INTEL_REG_VBLANK_A          0x60010
#define INTEL_REG_VSYNC_A           0x60014
#define INTEL_REG_PIPEASRC          0x6001C
#define INTEL_REG_BCLRPAT_A         0x60020 // Color of the borders

// Common Pipe B Timing Registers
#define INTEL_REG_HTOTAL_B          0x61000
#define INTEL_REG_HBLANK_B          0x61004
#define INTEL_REG_HSYNC_B           0x61008
#define INTEL_REG_VTOTAL_B          0x6100C
#define INTEL_REG_VBLANK_B          0x61010
#define INTEL_REG_VSYNC_B           0x61014
#define INTEL_REG_PIPEBSRC          0x6101C

// GPIO pair wired to the VGA DDC (EDID) bus
#define INTEL_REG_GPIOA             0x05010
// GPIO pair wired to the DDC bus of a laptop panel
#define INTEL_REG_GPIOC             0x05018
// GPIO pair wired to the monitor at the second DVI port of a 4 series chip
#define INTEL_REG_GPIOD             0x0501C
// GPIO pair wired to the SDVO encoder control bus, or to the monitor at the first of these ports
#define INTEL_REG_GPIOE             0x05020
#define INTEL_REG_GMBUS0            0x05100

// Common Analog CRT / VGA Display Port Control
#define INTEL_REG_ADPA              0x61100
#define INTEL_REG_HOTPLUG_EN        0x61110 // 945 and later
#define INTEL_REG_HOTPLUG_STAT      0x61114
#define INTEL_REG_SDVOB             0x61140
#define INTEL_REG_SDVOC             0x61160

// Laptop panel: port, power sequence, scaler and backlight
#define INTEL_REG_LVDS              0x61180
#define INTEL_REG_PP_STATUS         0x61200
#define INTEL_REG_PP_CONTROL        0x61204
#define INTEL_REG_PP_ON_DELAYS      0x61208
#define INTEL_REG_PP_OFF_DELAYS     0x6120C
#define INTEL_REG_PP_DIVISOR        0x61210
#define INTEL_REG_PFIT_CONTROL      0x61230
#define INTEL_REG_PFIT_RATIOS       0x61234
#define INTEL_REG_BLC_PWM_CTL       0x61254

// Common Pipe Configuration & Scanline Registers
#define INTEL_REG_PIPEADSL          0x70000
#define INTEL_REG_PIPEACONF         0x70008
#define INTEL_REG_PIPEASTAT         0x70024
#define INTEL_REG_PIPEBDSL          0x71000
#define INTEL_REG_PIPEBCONF         0x71008

// Colors of pipe A, 256 entries. Can be written only while its PLL runs.
#define INTEL_REG_PALETTE_A         0x0A000

// Common Primary Plane A / B Registers
#define INTEL_REG_DSPARB            0x70030
#define INTEL_REG_DSPFW1            0x70034 // Pineview
#define INTEL_REG_DSPFW2            0x70038
#define INTEL_REG_DSPFW3            0x7003C
#define INTEL_REG_CURACNTR          0x70080
#define INTEL_REG_CURABASE          0x70084
#define INTEL_REG_CURAPOS           0x70088
#define INTEL_REG_CURBCNTR          0x700C0
#define INTEL_REG_CURBBASE          0x700C4
#define INTEL_REG_DSPACNTR          0x70180
#define INTEL_REG_DSPABASE          0x70184
#define INTEL_REG_DSPASTRIDE        0x70188
#define INTEL_REG_DSPAPOS           0x7018C
#define INTEL_REG_DSPASIZE          0x70190
#define INTEL_REG_SWF1              0x70410
#define INTEL_REG_DSPBCNTR          0x71180
#define INTEL_REG_DSPBBASE          0x71184
#define INTEL_REG_DSPBSTRIDE        0x71188

// Legacy VGA Control
#define INTEL_REG_VGACNTRL          0x71400
#define INTEL_REG_SWF0              0x71410
#define INTEL_REG_SWF3              0x72414

#endif // _INTEL_REGS_COMMON_HXX_
