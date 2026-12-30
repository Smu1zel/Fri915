/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_regs.hxx

Abstract:

    What the first Gen 4 chips (946GZ, G965, Q965, G35, GM965 and GME965) have in other places
    than Gen 3, or not at all there. Everything else is the same and comes from gen3_regs.hxx.

Environment:

    Kernel mode only

Notes:

    Register offsets and bitfields cross-referenced with i915_reg.h of
    Linux 2.6.39, which has this license:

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

#ifndef _GEN4_REGS_HXX_
#define _GEN4_REGS_HXX_

#include "../intel_regs_common.hxx"
#include "../gen3/gen3_regs.hxx"

// One BAR has the registers in its first half and the page table in the second one. Entries look
// like those of the G33 family, see Gen3PteAddress.
#define GEN4_GTT_BAR_OFFSET             (512u * 1024u)
#define GEN4_GTT_BAR_SIZE               (512u * 1024u)

// How much of it the BIOS has set up, from PGTBL_CTL
static __inline ULONG Gen4GttBytes(_In_ ULONG PgtblCtl)
{
    switch (PgtblCtl >> 1 & 7)
    {
        case 1:  return 256u * 1024u;
        case 2:  return 128u * 1024u;
        default: return GEN4_GTT_BAR_SIZE; // Or more, which the BAR does not show
    }
}

// Errors and progress of the ring. 0x2088, where Gen 3 has IPEIR, holds a power context here.
#define GEN4_REG_IPEIR                  0x02064
#define GEN4_REG_IPEHR                  0x02068
#define GEN4_REG_INSTDONE               0x0206C
#define GEN4_REG_ACTHD                  0x02074
#define GEN4_REG_MI_MODE                0x0209C // The high half selects the bits that a write changes
#define GEN4_MI_MODE_VS_TIMER           (1u << 6)
#define GEN4_REG_GFX_FLSH_CNTL          0x02170 // A write makes changes of the page table visible
#define GEN4_HWSTAM                     0xFFFFEFFEu

// Clock gating
#define GEN4_REG_RAMCLK_GATE_D          0x06210
#define GEN4_REG_DEUC                   0x06214 // In the low half
#define GEN4_RENCLK_DISABLE_RCC         (1u << 29)
#define GEN4_RENCLK_DISABLE_RCPB        (1u << 28)
#define GEN4_RENCLK_DISABLE_ISC         (1u << 23)
#define GEN4_RENCLK_DISABLE_FBC         (1u << 16)
#define GEN4_RENCLK_DISABLE_RCZ         (1u << 30)

// The pixel multiplier of the SDVO link has a register of its own.
#define GEN4_REG_DPLL_A_MD              0x0601C
#define GEN4_REG_DPLL_B_MD              0x06020
#define GEN4_DPLL_LOAD_PULSE            (6u << 9)

// PIPECONF: the pipe stops some time after it was told to.
#define GEN4_PIPECONF_ACTIVE            (1u << 30)

// PIPESTAT: vertical blank starts
#define GEN4_PIPESTAT_VBLANK_ENABLE     (1u << 18)
#define GEN4_PIPESTAT_VBLANK_STATUS     (1u << 2)

// Planes. The surface address makes the other registers take effect, all at the next frame. It counts in
// steps of 128 KB for linear pictures, and the rest of an address goes into the other register.
#define GEN4_REG_DSPALINOFF             0x70184
#define GEN4_REG_DSPASURF               0x7019C
#define GEN4_REG_DSPATILEOFF            0x701A4
#define GEN4_SURFACE_MASK               0xFFFE0000u

// Entries left in the display FIFOs when they ask for more. The usual ones do for every mode.
#define GEN4_DSPFW1                     (1u << 23 | 8u << 16 | 8u << 8 | 8u)
#define GEN4_DSPFW2                     (8u << 8 | 8u)

// SDVO ports
#define GEN4_SDVO_VSYNC_ACTIVE_HIGH     (1u << 4)
#define GEN4_SDVO_HSYNC_ACTIVE_HIGH     (1u << 3)

// Laptop panel, from either pipe
#define GEN4_LVDS_DITHER                (1u << 25)
#define GEN4_REG_BLC_PWM_CTL2           0x61250
#define GEN4_BLC_COMBINATION            (1u << 30)

// The reset takes these parts of the chip.
#define GEN4_PCI_RESET_RENDER           (1u << 2)
#define GEN4_PCI_RESET_MEDIA            (3u << 2)
#define GEN4_PCI_RESET_PARTS            (3u << 2)

#endif // _GEN4_REGS_HXX_
