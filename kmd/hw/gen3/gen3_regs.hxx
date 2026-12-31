/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_regs.hxx

Abstract:

    Intel Gen 3 (915G / 945G / G33 / Pineview) specific register bitfields
    and hardware constants.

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

#ifndef _GEN3_REGS_HXX_
#define _GEN3_REGS_HXX_

#include "../intel_regs_common.hxx"

// 915G / Gen 3 MMIO & GTT constants
#define GEN3_MMIO_SIZE                  (512 * 1024)
#define GEN3_GTT_PTE_VALID              (1u << 0)
#define GEN3_GTT_PTE_SNOOPED            (3u << 1)              // Coherent with the CPU caches
#define GEN3_GTT_RING_OFFSET            (8u * 1024u * 1024u)   // 64 KB PRB0 ringbuffer at +8 MB (above BIOS stolen)
#define GEN3_RING_SIZE                  (64u * 1024u)
#define GEN3_RING_MASK                  (GEN3_RING_SIZE - 1u)
#define GEN3_GTT_VIDMM_BASE             (9u * 1024u * 1024u)   // VidMm aperture segment starts at +9 MB
#define GEN3_GTT_HWS_OFFSET             (GEN3_GTT_VIDMM_BASE - 4096u) // Status page on G33-class parts
#define GEN3_CURSOR_PIPE_SIZE           (64u * 1024u)          // Mouse pointer images of one pipe
#define GEN3_CURSOR_SIZE                (INTEL_MAX_PIPES * GEN3_CURSOR_PIPE_SIZE)
#define GEN3_GTT_CURSOR_OFFSET          (GEN3_GTT_VIDMM_BASE - 192u * 1024u) // G33-class parts
#define GEN3_GTT_OVERLAY_OFFSET         (GEN3_GTT_VIDMM_BASE - 64u * 1024u) // Settings of the overlay, one page, same parts
#define GEN3_PIPEDSL_LINE_MASK          0x00000FFFu

// Address of a page in its page table entry. 64-bit Windows also hands out pages above 4 GB:
// their address bits 35:32 are in bits 7:4, which only the G33 family has.
constexpr ULONG Gen3PteAddress(ULONGLONG Phys)
{
    return (ULONG)(Phys & 0xFFFFF000ull) | (ULONG)(Phys >> 28 & 0xF0);
}

static_assert(Gen3PteAddress(0xFFFFF000ull) == 0xFFFFF000u && Gen3PteAddress(0x100000000ull) == 0x10u &&
              Gen3PteAddress(0xF23456000ull) == 0x234560F0u, "Page table entries");

// Memory that the BIOS keeps for graphics, from the GMCH graphics control register. The page
// table of the G33 family is not part of it.
static __inline ULONG Gen3StolenBytes(_In_ BOOLEAN G33, _In_ USHORT Ggc)
{
    switch (Ggc >> 4 & (G33 ? 0xF : 0x7))
    {
        case 1:  return 1u << 20;
        case 2:  return 4u << 20;
        case 3:  return 8u << 20;
        case 4:  return 16u << 20;
        case 5:  return 32u << 20;
        case 6:  return 48u << 20;
        case 7:  return 64u << 20;
        case 8:  return 128u << 20;
        case 9:  return 256u << 20;
        default: return 0;
    }
}

// PRB0 Ringbuffer Control / Head / Tail masks
// Reset of the graphics, a byte in their configuration space. ACTIVE only exists before the G33.
#define GEN3_PCI_RESET                  0xC0
#define GEN3_PCI_RESET_REQUEST          0x01
#define GEN3_PCI_RESET_ACTIVE           0x02

#define GEN3_RING_VALID                 (1u << 0)
#define GEN3_RING_HEAD_ADDR_MASK        0x001FFFFCu
#define GEN3_RING_TAIL_ADDR_MASK        0x001FFFF8u

// Hardware Status Page (HWS) dword slot for DMA completion fences
#define GEN3_HWS_FENCE_INDEX            0x20u
#define GEN3_HWS_PREEMPT_INDEX          0x22u   // 0x21 belongs to the debug smoke test
#define GEN3_HWS_COPY_INDEX             0x23u   // Last picture copied for the screen
#define GEN3_HWS_OVERLAY_INDEX          0x24u   // Last switch of the overlay
#define GEN3_SHADOW_MAX                 (10u * 1024u * 1024u)  // Room for one such picture, 1920x1200x32

// Gen 3 Interrupt Bits (IER / IIR / IMR / ISR)
#define GEN3_IRQ_USER_INTERRUPT         (1u << 1)
#define GEN3_IRQ_HOTPLUG                (1u << 17)
#define GEN3_IRQ_PIPE_A_EVENT           (1u << 6)
#define GEN3_IRQ_PIPE_B_EVENT           (1u << 4)

// INSTPM and MI_ARB_STATE: the high half selects the bits that a write changes
#define GEN3_INSTPM_SELF_REFRESH        (1u << 12)  // 915GM only
#define GEN3_INSTPM_AGPBUSY_DISABLE     (1u << 11)
#define GEN3_MI_ARB_C3_WRITES           (1u << 11)
#define GEN3_MASK_SHIFT                 16
#define GEN3_FW_BLC_SELF_ENABLE_MASK    (1u << 31)  // 945: selects bit 15, the enable
#define GEN3_FW_BLC2_CURSOR             0x00000102u // Level 2, bursts of 8
#define GEN3_FW_BLC_SELF_ENABLE         (1u << 15)
#define GEN3_FW_BLC_SELF_LEVEL          (1u << 16)  // Selects the level in the low half
#define GEN3_DSPFW3_SELF_REFRESH        (1u << 30)  // Pineview
#define GEN3_DSPFW3_POINTER_SHIFT       24
#define GEN3_DSPFW3_POINTER_MASK        (0x3Fu << 24)
#define GEN3_DSPFW1_SLEEP_SHIFT         23
#define GEN3_DSPFW1_SLEEP_MASK          (0x1FFu << 23)

// PIPEASTAT: enables in the high half, write-one-to-clear status in the low half
#define GEN3_PIPESTAT_VBLANK_ENABLE     (1u << 17)
#define GEN3_PIPESTAT_VBLANK_STATUS     (1u << 1)
#define GEN3_PIPESTAT_STATUS_MASK       0x0000FFFFu

// Sensing of monitors, 945 and later. The status bits are cleared by writing ones.
#define GEN3_HOTPLUG_SDVOB              (1u << 26)
#define GEN3_HOTPLUG_SDVOC              (1u << 25)
#define GEN3_HOTPLUG_DVIB               (1u << 29)  // 4 series: the ports that need no encoder
#define GEN3_HOTPLUG_DVIC               (1u << 28)
#define GEN3_HOTPLUG_DVI_LIVE           (7u << 27)  // In the status: something is there, whichever port it is
#define GEN3_HOTPLUG_VGA                (1u << 9)
#define GEN3_HOTPLUG_VGA_SENSE          (1u << 3)   // Look for a monitor now. Goes back to 0 when done.
#define GEN3_HOTPLUG_VGA_SEEN           (3u << 8)   // In the status: what it found
#define GEN3_HOTPLUG_VGA_SETTINGS       (1u << 8 | 1u << 5) // Longer pulses, compare with half the voltage

// GPIO bit-bang control. Lines are open drain: drive low or release.
#define GEN3_GPIO_CLOCK_DIR_MASK        (1u << 0)
#define GEN3_GPIO_CLOCK_DIR_OUT         (1u << 1)
#define GEN3_GPIO_CLOCK_VAL_MASK        (1u << 2)
#define GEN3_GPIO_CLOCK_VAL_IN          (1u << 4)
#define GEN3_GPIO_DATA_DIR_MASK         (1u << 8)
#define GEN3_GPIO_DATA_DIR_OUT          (1u << 9)
#define GEN3_GPIO_DATA_VAL_MASK         (1u << 10)
#define GEN3_GPIO_DATA_VAL_IN           (1u << 12)
#define GEN3_GPIO_PULLUP_DISABLE        ((1u << 5) | (1u << 13))

// Gen 3 Memory Interface (MI) Instructions
#define GEN3_MI_INSTR(opcode, flags)    (((opcode) << 23) | (flags))
#define GEN3_MI_NOOP                    GEN3_MI_INSTR(0x00u, 0u)
#define GEN3_MI_USER_INTERRUPT          GEN3_MI_INSTR(0x02u, 0u)
#define GEN3_MI_FLUSH                   GEN3_MI_INSTR(0x04u, 0u)
#define GEN3_MI_STORE_DWORD_INDEX       GEN3_MI_INSTR(0x21u, 1u)
#define GEN3_MI_STORE_DWORD_INDEX_SHIFT 2u
#define GEN3_MI_BATCH_BUFFER_START      GEN3_MI_INSTR(0x31u, 2u << 6)
#define GEN3_MI_BATCH_BUFFER_END        GEN3_MI_INSTR(0x0Au, 0u)
#define GEN3_BATCH_NON_SECURE           1u
#define GEN3_MI_WAIT_FOR_OVERLAY        GEN3_MI_INSTR(0x03u, 1u << 16)
#define GEN3_MI_OVERLAY_CONTINUE        GEN3_MI_INSTR(0x11u, 0u << 21)
#define GEN3_MI_OVERLAY_ON              GEN3_MI_INSTR(0x11u, 1u << 21)
#define GEN3_MI_OVERLAY_OFF             GEN3_MI_INSTR(0x11u, 2u << 21)
#define GEN3_OVERLAY_LOAD_FILTER        1u          // In the address of the settings
#define GEN3_DOVSTA_LOADED              (1u << 31)  // The display has read the settings
#define GEN3_DOVSTA_UNDERRUN            (1u << 17)

// Linear XY blits, including the 32-bit alpha and RGB write enables.
#define GEN3_XY_COLOR_BLT32             0x54300004u
#define GEN3_XY_SRC_COPY_BLT32          0x54F00006u
#define GEN3_BR13_COLOR32               0x03F00000u
#define GEN3_BR13_COPY32                0x03CC0000u
#define GEN3_BR13_DEPTH32               (3u << 24)
#define GEN3_BR13_DEPTH16               (1u << 24) // RGB565
#define GEN3_XY_WRITE_ARGB              (3u << 20) // For 32 bits only

// DPLL_A / DPLL_B control bits (Gen 3 / 915G)
#define GEN3_DPLL_VCO_ENABLE            (1u << 31)
#define GEN3_DPLL_VGA_MODE_DIS          (1u << 28)
#define GEN3_DPLL_MODE_DAC_SERIAL       (1u << 26)
#define GEN3_DPLL_SDVO_HIGH_SPEED       (1u << 30)
#define GEN3_DPLL_SDVO_MULTIPLIER_SHIFT 4       // 945 and later. 915 uses the port register.
#define GEN3_DPLL_MODE_LVDS             (2u << 26)
#define GEN3_DPLL_MODE_MASK             (3u << 26)
#define GEN3_DPLL_P2_FAST               (1u << 24)  // 5 instead of 10, for a panel 7 instead of 14
#define GEN3_DPLL_P1_DIV_MASK           (0xFFu << 16)
#define GEN3_DPLL_P1_DIV_SHIFT          16
#define GEN3_DPLL_P1_DIV_SHIFT_PNV      15
#define GEN3_DPLL_REF_SEL_DREFCLK       (0u << 13)
#define GEN3_DPLL_REF_SEL_TVCLKIN        (2u << 13)  // From a TV encoder on the SDVO link
#define GEN3_DPLL_REF_SEL_MASK          (3u << 13)
#define GEN3_DPLL_REF_SEL_SSC           (3u << 13)
#define GEN3_DPLL_RATE_FPA1             (1u << 8)

// PIPEACONF / PIPEBCONF bits
#define GEN3_PIPECONF_ENABLE            (1u << 31)
#define GEN3_PIPECONF_DOUBLE_WIDE       (1u << 30)  // Two pixels per clock, pipe A only
#define GEN3_PIPECONF_INTERLACE_MASK    (7u << 21)
#define GEN3_PIPECONF_INTERLACED        (6u << 21)  // The field is told to the port

// DSPACNTR / DSPBCNTR bits
#define GEN3_DISPPLANE_ENABLE           (1u << 31)
#define GEN3_DISPPLANE_GAMMA_ENABLE     (1u << 30)
#define GEN3_DISPPLANE_BGRX565          (5u << 26)
#define GEN3_DISPPLANE_BGRX888          (6u << 26)
#define GEN3_DISPPLANE_SEL_PIPE_A       (0u << 24)
#define GEN3_DISPPLANE_SEL_PIPE_B       (1u << 24)
#define GEN3_PLANE_B                    (INTEL_REG_DSPBCNTR - INTEL_REG_DSPACNTR)

// CURACNTR modes, 64x64 with 32 bits per pixel. In the masked mode a top byte of 0 is
// transparent, 0xFF shows the color and all others invert the screen (tried on a Q35).
#define GEN3_CURSOR_MODE_MASKED         0x07u
#define GEN3_CURSOR_MODE_ARGB           0x27u
#define GEN3_CURSOR_GAMMA_ENABLE        (1u << 26)
#define GEN3_CURSOR_PIPE_B              (1u << 28)
#define GEN3_CURSOR_POS_SIGN            0x8000u
#define GEN3_CURSOR_OPAQUE              0xFF000000u
#define GEN3_CURSOR_INVERT              0x80000000u

// ADPA (Analog CRT port) bits
#define GEN3_ADPA_DAC_ENABLE            (1u << 31)
#define GEN3_ADPA_PIPE_SELECT_A         (0u << 30)
#define GEN3_ADPA_PIPE_SELECT_B         (1u << 30)
#define GEN3_ADPA_USE_VGA_HVPOLARITY    (1u << 15)
#define GEN3_ADPA_VSYNC_CNTL_DIS        (1u << 11)
#define GEN3_ADPA_HSYNC_CNTL_DIS        (1u << 10)
#define GEN3_ADPA_VSYNC_ACTIVE_HIGH     (1u << 4)
#define GEN3_ADPA_HSYNC_ACTIVE_HIGH     (1u << 3)

// SDVOB / SDVOC port bits
#define GEN3_SDVO_ENABLE                (1u << 31)
#define GEN3_SDVO_PIPE_B                (1u << 30)
#define GEN3_SDVO_STALL                 (1u << 29)  // The encoder sets the pace
#define GEN3_SDVO_PORT_MULTIPLY_SHIFT   23      // 915 only
#define GEN3_SDVO_PHASE_SELECT          (9u << 19)
#define GEN3_SDVO_BORDER_ENABLE         (1u << 7)
#define GEN3_SDVOB_PRESERVE             ((1u << 26) | (1u << 17) | (1u << 16) | (1u << 14))
#define GEN3_SDVOC_PRESERVE             ((1u << 26) | (1u << 17))

// LVDS port. Before Gen 4 only pipe B can drive it.
#define GEN3_LVDS_ENABLE                (1u << 31)
#define GEN3_LVDS_PIPE_B                (1u << 30)
#define GEN3_LVDS_VSYNC_NEGATIVE        (1u << 21)
#define GEN3_LVDS_HSYNC_NEGATIVE        (1u << 20)
#define GEN3_LVDS_BORDER                (1u << 15)
#define GEN3_LVDS_CHANNEL_A             (3u << 8)
#define GEN3_LVDS_24_BITS               (3u << 6)
#define GEN3_LVDS_CHANNEL_B             (15u << 2)  // Clock and data of the second channel
#define GEN3_LVDS_CLOCK_B               (3u << 4)

// Panel power. Without the key the display registers of a lit panel cannot be written.
#define GEN3_PP_KEY                     0xABCD0000u
#define GEN3_PP_ON                      (1u << 0)
#define GEN3_PP_RESET                   (1u << 1)
#define GEN3_PP_STATUS_ON               (1u << 31)
#define GEN3_PP_STATUS_BUSY             (3u << 28)
#define GEN3_PFIT_DITHER                (1u << 3)   // From 8 to 6 bits per color

// Backlight PWM (BLC_PWM_CTL, 0x61254) and PCI config legacy brightness (LBB, 0xF4)
#define GEN3_BLC_LEGACY_MODE            (1u << 16)
#define GEN3_BLC_PNV_POLARITY           (1u << 0)   // Pineview: 1 = inverted (0 is brightest)
#define GEN3_PCI_LBB                    0xF4u

// 945GM: counts the bright pixels of pipe B, see gen3_dimming.hxx. Two counts of 16 bits in each
// register, in units of 16 pixels. They are new after a count went past its limit by the margin.
#define INTEL_REG_BRIGHT_CTL            0x61260
#define INTEL_REG_BRIGHT_LIMIT          0x61278
#define INTEL_REG_BRIGHT_COUNT          0x61298
#define INTEL_REG_BRIGHT_MARGIN         0x612A8
#define GEN3_BRIGHT_ENABLE              (1u << 31)
#define GEN3_BRIGHT_BUCKETS             0x00000FF0u
#define GEN3_BRIGHT_KEEP                0x3FFFF000u
#define GEN3_BRIGHT_UNIT                16u
#define GEN3_BRIGHT_MARGIN_MASK         0x003FFFFFu

// VGACNTRL bits
#define GEN3_VGA_DISP_DISABLE           (1u << 31)

// PGTBL_CTL bits
#define GEN3_PGTBL_ENABLED              (1u << 0)

// TV encoder of the 915GM and 945GM(E)
#define INTEL_REG_TV_CTL                0x68000
#define INTEL_REG_TV_DAC                0x68004
#define INTEL_REG_TV_CSC_Y              0x68010
#define INTEL_REG_TV_CSC_Y2             0x68014
#define INTEL_REG_TV_CSC_U              0x68018
#define INTEL_REG_TV_CSC_U2             0x6801C
#define INTEL_REG_TV_CSC_V              0x68020
#define INTEL_REG_TV_CSC_V2             0x68024
#define INTEL_REG_TV_CLR_KNOBS          0x68028
#define INTEL_REG_TV_CLR_LEVEL          0x6802C
#define INTEL_REG_TV_H_CTL_1            0x68030
#define INTEL_REG_TV_H_CTL_2            0x68034
#define INTEL_REG_TV_H_CTL_3            0x68038
#define INTEL_REG_TV_V_CTL_1            0x6803C
#define INTEL_REG_TV_V_CTL_2            0x68040
#define INTEL_REG_TV_V_CTL_3            0x68044
#define INTEL_REG_TV_V_CTL_4            0x68048
#define INTEL_REG_TV_V_CTL_5            0x6804C
#define INTEL_REG_TV_V_CTL_6            0x68050
#define INTEL_REG_TV_V_CTL_7            0x68054
#define INTEL_REG_TV_SC_CTL_1           0x68060
#define INTEL_REG_TV_SC_CTL_2           0x68064
#define INTEL_REG_TV_SC_CTL_3           0x68068
#define INTEL_REG_TV_WIN_POS            0x68070
#define INTEL_REG_TV_WIN_SIZE           0x68074
#define INTEL_REG_TV_FILTER_CTL_1       0x68080
#define INTEL_REG_TV_H_LUMA             0x68100
#define INTEL_REG_TV_H_CHROMA           0x68200
#define INTEL_REG_TV_V_LUMA             0x68300
#define INTEL_REG_TV_V_CHROMA           0x68400

#define GEN3_TV_CTL_ENABLE              (1u << 31)
#define GEN3_TV_CTL_PIPE_B              (1u << 30)
#define GEN3_TV_CTL_COMPOSITE           (0u << 28)
#define GEN3_TV_CTL_SVIDEO              (1u << 28)
#define GEN3_TV_CTL_COMPONENT           (2u << 28)
#define GEN3_TV_CTL_3_LEVEL_SYNC        (1u << 21)
#define GEN3_TV_CTL_4_SAMPLES           (0u << 18)
#define GEN3_TV_CTL_2_SAMPLES           (1u << 18)
#define GEN3_TV_CTL_8_SAMPLES           (3u << 18)
#define GEN3_TV_CTL_PROGRESSIVE         (1u << 17)
#define GEN3_TV_CTL_PAL_BURST           (1u << 16)
#define GEN3_TV_CTL_FIXES_915           (3u << 10)
#define GEN3_TV_CTL_KEEP                0x00000FC8u // Of what the BIOS set
#define GEN3_TV_FUSE_MASK               (3u << 4)
#define GEN3_TV_FUSE_OFF                (2u << 4)
#define GEN3_TV_CTL_MEASURE             7u

#define GEN3_TV_DAC_CHANGED             (1u << 31) // Until the bit below is cleared
#define GEN3_TV_DAC_OPEN_A              (1u << 30) // Nothing on this pin
#define GEN3_TV_DAC_OPEN_B              (1u << 29)
#define GEN3_TV_DAC_OPEN_C              (1u << 28)
#define GEN3_TV_DAC_CHANGE_ENABLE       (1u << 27)
#define GEN3_TV_DAC_MEASURE_A           (1u << 26)
#define GEN3_TV_DAC_MEASURE_B           (1u << 25)
#define GEN3_TV_DAC_MEASURE_C           (1u << 24)
#define GEN3_TV_DAC_KEEP                0x00FFFF00u
#define GEN3_TV_DAC_OVERRIDE            (1u << 7)
#define GEN3_TV_DAC_700_MV              0x2Au

#define GEN3_TV_BURST_ENABLE            (1u << 31)
#define GEN3_TV_EQUAL_ENABLE            (1u << 31)
#define GEN3_TV_STEP1_ENABLE            (1u << 31)
#define GEN3_TV_STEP2_ENABLE            (1u << 30)
#define GEN3_TV_STEP3_ENABLE            (1u << 29)
#define GEN3_TV_CARRIER_RESET_SHIFT     24
#define GEN3_TV_FILTER_AUTO             (1u << 31)
#define GEN3_TV_FILTER_NO_VERTICAL      (1u << 29) // Needed for more than 1024 pixels in a line
#endif // _GEN3_REGS_HXX_
