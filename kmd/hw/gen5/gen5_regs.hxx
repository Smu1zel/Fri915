/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_regs.hxx

Abstract:

    What Gen 5 (HD Graphics of the first Core processors, Westmere) has in other places than Gen 4, or
    not at all there. Everything else is the same and comes from gen4_regs.hxx. The graphics sit in the
    processor, and the ports in the chipset (Ibex Peak). A link of up to four lanes (FDI) connects
    the two. Registers from 0xC0000 on are those of the chipset.

Environment:

    Kernel mode only

Notes:

    Register offsets and bitfields cross-referenced with i915_reg.h of
    Linux 2.6.39 and 4.4, which has this license:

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

#ifndef _GEN5_REGS_HXX_
#define _GEN5_REGS_HXX_

#include "../gen4/gen4_regs.hxx"

// ---- Interrupts: of the display, of the engines and of the chipset. Each set has ISR, IMR, IIR and IER. ----

#define GEN5_REG_DEIMR                  0x44004
#define GEN5_REG_DEIIR                  0x44008
#define GEN5_REG_DEIER                  0x4400C
#define GEN5_DE_MASTER                  (1u << 31) // In DEIER. Off, nothing gets out.
#define GEN5_DE_PCH                     (1u << 21) // Something in SDEIIR
#define GEN5_DE_VBLANK_A                (1u << 7)
#define GEN5_DE_VBLANK_B                (1u << 15)
#define GEN5_REG_GTISR                  0x44010
#define GEN5_REG_GTIMR                  0x44014
#define GEN5_REG_GTIIR                  0x44018
#define GEN5_REG_GTIER                  0x4401C
#define GEN5_GT_NOTIFY                  (1u << 4)  // From PIPE_CONTROL
#define GEN5_REG_SDEISR                 0xC4000
#define GEN5_REG_SDEIMR                 0xC4004
#define GEN5_REG_SDEIIR                 0xC4008
#define GEN5_REG_SDEIER                 0xC400C
#define GEN5_SDE_VGA                    (1u << 11)
#define GEN5_SDE_PORT_D                 (1u << 10)
#define GEN5_SDE_PORT_C                 (1u << 9)
#define GEN5_SDE_PORT_B                 (1u << 8)
#define GEN5_SDE_MONITORS               (GEN5_SDE_VGA | GEN5_SDE_PORT_B | GEN5_SDE_PORT_C | GEN5_SDE_PORT_D)
#define GEN5_REG_PORT_HOTPLUG           0xC4030    // Status bits are cleared by writing ones
#define GEN5_HOTPLUG_D                  (1u << 20)
#define GEN5_HOTPLUG_C                  (1u << 12)
#define GEN5_HOTPLUG_B                  (1u << 4)

// ---- Settings of the chip ----

#define GEN5_REG_POWER_CONTEXT          0x02088    // Of the render engine, for its sleep
#define GEN5_REG_STANDBY                0x111B8
#define GEN5_STANDBY_EXIT               (1u << 23)
#define GEN5_STANDBY_STATE_MASK         (7u << 20) // Zero: awake
#define GEN5_REG_3D_CHICKEN2            0x0208C    // Selected like the bits of MI_MODE
#define GEN5_3D_CHICKEN2_WM_PIPELINED   (1u << 14)
#define GEN5_REG_CLOCK_GATE_3D_0        0x46020
#define GEN5_REG_CLOCK_GATE_3D_1        0x46024
#define GEN5_CLOCK_GATE_3D_0            (1u << 18 | 1u << 1)
#define GEN5_CLOCK_GATE_3D_1            (1u << 11)
#define GEN5_REG_DSPCLK_GATE_D          0x42020
#define GEN5_DSPCLK_GATE                (1u << 28 | 1u << 9 | 1u << 8 | 1u << 7 | 1u << 5)
#define GEN5_REG_PCH_DSPCLK_GATE_D      0xC2020
#define GEN5_PCH_DPLS_GATE_DISABLE      (1u << 29) // Else the panel sequencer gets stuck
#define GEN5_REG_CHICKEN1               0x42000
#define GEN5_CHICKEN1_FBCQ              (1u << 22) // Laptops
#define GEN5_REG_CHICKEN2               0x42004
#define GEN5_CHICKEN2                   (1u << 25 | 1u << 22 | 1u << 21)
#define GEN5_REG_FUSES                  0x42014
#define GEN5_FUSE_NO_EDP                (1u << 24)
#define GEN5_REG_DISP_ARB_CTL           0x45000
#define GEN5_DISP_ARB                   (1u << 15 | 1u << 13)
#define GEN5_REG_RESET                  0x12CA4    // Bit 0 goes back to zero when the part is done.
#define GEN5_RESET_REQUEST              (1u << 0)
#define GEN5_RESET_RENDER               (1u << 1)
#define GEN5_RESET_MEDIA                (3u << 1)

// ---- Pipes and planes, in the processor ----

#define GEN5_REG_VGACNTRL               0x41000
#define GEN5_REG_PALETTE_A              0x4A000
#define GEN5_PIPECONF_BITS_MASK         (7u << 5)
#define GEN5_PIPECONF_6_BITS            (2u << 5)  // For each color. 8 is zero.
#define GEN5_PIPECONF_DITHER            (1u << 4)
#define GEN5_PIPECONF_INTERLACED        (3u << 21) // With GEN4_REG_VSYNCSHIFT_A. The transcoder has the same bits.
#define GEN5_DISPPLANE_NO_TRICKLE       (1u << 14)
#define GEN5_REG_FIT_POS_A              0x68070
#define GEN5_REG_FIT_SIZE_A             0x68074    // Makes the other two take effect
#define GEN5_REG_FIT_CTL_A              0x68080
#define GEN5_FIT_PIPE_B                 0x800
#define GEN5_FIT_ENABLE                 (1u << 31)
#define GEN5_FIT_FILTER                 (1u << 23)
#define GEN5_REG_WM0_A                  0x45100
#define GEN5_REG_WM0_B                  0x45104
#define GEN5_WM0_PLANE_SHIFT            16
#define GEN5_REG_WM1_LP                 0x45108    // Levels for sleeping memory, not used
#define GEN5_REG_WM2_LP                 0x4510C
#define GEN5_REG_WM3_LP                 0x45110

// ---- The link. Pipe B has its registers 0x1000 later. ----

#define GEN5_REG_FDI_PLL_BIOS           0x46000    // Low byte + 2: clock of a lane, in units of 10 MHz
#define GEN5_REG_DATA_M                 0x60030
#define GEN5_REG_DATA_N                 0x60034
#define GEN5_REG_LINK_M                 0x60040
#define GEN5_REG_LINK_N                 0x60044
#define GEN5_TU_MASK                    0x7E000000u
#define GEN5_REG_FDI_TX_CTL             0x60100
#define GEN5_REG_FDI_RX_CTL             0xF000C
#define GEN5_FDI_ENABLE                 (1u << 31)
#define GEN5_FDI_TRAIN_MASK             (3u << 28)
#define GEN5_FDI_TRAIN_1                (0u << 28)
#define GEN5_FDI_TRAIN_2                (1u << 28)
#define GEN5_FDI_TRAIN_DONE             (3u << 28)
#define GEN5_FDI_LANES_MASK             (7u << 19)
#define GEN5_FDI_LANES_SHIFT            19
#define GEN5_FDI_TX_ENHANCED            (1u << 18)
#define GEN5_FDI_TX_PLL                 (1u << 14)
#define GEN5_FDI_RX_BITS_MASK           (7u << 16)
#define GEN5_FDI_RX_BITS_SHIFT          11         // From their place in PIPECONF
#define GEN5_FDI_RX_PLL                 (1u << 13)
#define GEN5_FDI_RX_ENHANCED            (1u << 6)
#define GEN5_FDI_RX_PIXEL_CLOCK         (1u << 4)  // From the link instead of the reference
#define GEN5_REG_FDI_RX_IIR             0xF0014
#define GEN5_REG_FDI_RX_IMR             0xF0018
#define GEN5_FDI_SYMBOL_LOCK            (1u << 9)
#define GEN5_FDI_BIT_LOCK               (1u << 8)
#define GEN5_REG_FDI_RX_TUSIZE          0xF0030
#define GEN5_REG_FDI_CHICKEN_A          0xC200C
#define GEN5_REG_FDI_CHICKEN_B          0xC2010
#define GEN5_FDI_CHICKEN_OVERRIDE       (1u << 1)
#define GEN5_FDI_CHICKEN_ENABLE         (1u << 0)

// ---- Clocks and transcoders, in the chipset. A transcoder sends what one pipe shows. ----

#define GEN5_REG_DREF                   0xC6200
#define GEN5_DREF_CPU_MASK              (3u << 13)
#define GEN5_DREF_SSC_MASK              (3u << 11)
#define GEN5_DREF_SSC_ON                (2u << 11)
#define GEN5_DREF_PLAIN_MASK            (3u << 9)
#define GEN5_DREF_PLAIN_ON              (2u << 9)
#define GEN5_DREF_SSC1                  (1u << 1)
#define GEN5_REG_DPLL_A                 0xC6014
#define GEN5_REG_DPLL_B                 0xC6018
#define GEN5_REG_FPA0                   0xC6040
#define GEN5_REG_FPB0                   0xC6048
#define GEN5_REG_TRANS_HTOTAL           0xE0000    // The same six as from INTEL_REG_HTOTAL_A
#define GEN5_REG_TRANS_VSYNCSHIFT       0xE0028
#define GEN5_REG_TRANSCONF              0xF0008
#define GEN5_TRANS_ENABLE               (1u << 31)
#define GEN5_TRANS_ACTIVE               (1u << 30)
#define GEN5_TRANS_INTERLACE_MASK       (7u << 21)

// ---- Ports, in the chipset ----

#define GEN5_REG_GPIO_VGA               0xC5010
#define GEN5_REG_GPIO_PANEL             0xC5018
#define GEN5_REG_GPIO_C                 0xC501C
#define GEN5_REG_GPIO_B                 0xC5020
#define GEN5_REG_GPIO_D                 0xC5024
#define GEN5_REG_GMBUS0                 0xC5100
#define GEN5_REG_ADPA                   0xE1100    // Bits as on Gen 3, and these
#define GEN5_ADPA_MONITOR_MASK          (3u << 24) // What it found
#define GEN5_ADPA_SENSE                 (1u << 16) // Look now. Goes back to 0 when done.
#define GEN5_ADPA_WATCH                 (1u << 23 | 1u << 22 | 1u << 21 | 1u << 20 | 1u << 18)
#define GEN5_REG_HDMI_B                 0xE1140    // Bits as on the 4 series
#define GEN5_REG_HDMI_C                 0xE1150
#define GEN5_REG_HDMI_D                 0xE1160
#define GEN5_REG_DP_A                   0x64000    // In the processor, for a panel (eDP)
#define GEN5_REG_DP_B                   0xE4100
#define GEN5_REG_DP_C                   0xE4200
#define GEN5_REG_DP_D                   0xE4300
#define GEN5_DP_DETECTED                (1u << 2)
#define GEN5_DP_PIPE_B                  (1u << 30)

// ---- Laptop panel. Bits as on Gen 3 ----

#define GEN5_REG_LVDS                   0xE1180
#define GEN5_LVDS_DETECTED              (1u << 1)
#define GEN5_REG_PP_STATUS              0xC7200
#define GEN5_REG_PP_CONTROL             0xC7204
#define GEN5_REG_PP_ON_DELAYS           0xC7208
#define GEN5_REG_PP_OFF_DELAYS          0xC720C
#define GEN5_REG_PP_DIVISOR             0xC7210
// The chipset makes the signal of the backlight. How bright it is comes from the processor.
#define GEN5_REG_BLC_CPU_CTL2           0x48250
#define GEN5_REG_BLC_CPU_CTL            0x48254    // Low half: level
#define GEN5_REG_BLC_PCH_CTL1           0xC8250
#define GEN5_REG_BLC_PCH_CTL2           0xC8254    // High half: the highest level
#define GEN5_BLC_ENABLE                 (1u << 31) // In both
#define GEN5_BLC_CPU_PIPE_B             (1u << 29)
#define GEN5_BLC_PCH_OVERRIDE           (1u << 30) // The level comes from the low half of CTL2 of the chipset.
#define GEN5_BLC_PCH_INVERTED           (1u << 29)

// ---- Fences. PIPE_CONTROL writes one and then tells about it. ----

#define GEN5_PIPE_CONTROL               0x7A000002u
#define GEN5_PIPE_CONTROL_QWORD         (1u << 14)
#define GEN5_PIPE_CONTROL_DEPTH_STALL   (1u << 13)
#define GEN5_PIPE_CONTROL_FLUSH         (1u << 12)
#define GEN5_PIPE_CONTROL_TEXTURES      (1u << 10)
#define GEN5_PIPE_CONTROL_NOTIFY        (1u << 8)
#define GEN5_HWS_SCRATCH_INDEX          0x100u     // Six lines of the status page, 128 bytes apart
#define GEN5_FENCE_FLUSHES              6u
#define GEN5_FENCE_WORDS                ((GEN5_FENCE_FLUSHES + 2u) * 4u)

#endif // _GEN5_REGS_HXX_
