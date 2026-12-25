/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_regs.hxx

Abstract:

    Intel Gen 3 (915G / 945G / G33 / Pineview) specific register bitfields
    and hardware constants.

Environment:

    Kernel mode only

--*/

#ifndef _GEN3_REGS_HXX_
#define _GEN3_REGS_HXX_

#include "intel_regs_common.hxx"

// 915G / Gen 3 MMIO & GTT constants
#define GEN3_MMIO_SIZE                  (512 * 1024)
#define GEN3_GTT_PTE_VALID              (1u << 0)
#define GEN3_GTT_PTE_SNOOPED            (3u << 1)              // Coherent with the CPU caches
#define GEN3_GTT_RING_OFFSET            (8u * 1024u * 1024u)   // 64 KB PRB0 ringbuffer at +8 MB (above BIOS stolen)
#define GEN3_RING_SIZE                  (64u * 1024u)
#define GEN3_RING_MASK                  (GEN3_RING_SIZE - 1u)
#define GEN3_GTT_VIDMM_BASE             (9u * 1024u * 1024u)   // VidMm aperture segment starts at +9 MB
#define GEN3_GTT_HWS_OFFSET             (GEN3_GTT_VIDMM_BASE - 4096u) // Status page on G33-class parts
#define GEN3_CURSOR_SIZE                (64u * 1024u)          // Mouse pointer images
#define GEN3_GTT_CURSOR_OFFSET          (GEN3_GTT_VIDMM_BASE - 128u * 1024u) // G33-class parts
#define GEN3_PIPEDSL_LINE_MASK          0x00000FFFu

// PRB0 Ringbuffer Control / Head / Tail masks
#define GEN3_RING_VALID                 (1u << 0)
#define GEN3_RING_HEAD_ADDR_MASK        0x001FFFFCu
#define GEN3_RING_TAIL_ADDR_MASK        0x001FFFF8u

// Hardware Status Page (HWS) dword slot for DMA completion fences
#define GEN3_HWS_FENCE_INDEX            0x20u
#define GEN3_HWS_PREEMPT_INDEX          0x22u   // 0x21 belongs to the debug smoke test
#define GEN3_HWS_COPY_INDEX             0x23u   // Last picture copied for the screen
#define GEN3_SHADOW_MAX                 (10u * 1024u * 1024u)  // Room for one such picture, 1920x1200x32

// Gen 3 Interrupt Bits (IER / IIR / IMR / ISR)
#define GEN3_IRQ_USER_INTERRUPT         (1u << 1)
#define GEN3_IRQ_PIPE_A_EVENT           (1u << 6)

// PIPEASTAT: enables in the high half, write-one-to-clear status in the low half
#define GEN3_PIPESTAT_VBLANK_ENABLE     (1u << 17)
#define GEN3_PIPESTAT_VBLANK_STATUS     (1u << 1)
#define GEN3_PIPESTAT_STATUS_MASK       0x0000FFFFu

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
#define GEN3_DPLL_P2_DAC_DIV_10         (0u << 24)
#define GEN3_DPLL_P2_DAC_DIV_5          (1u << 24)
#define GEN3_DPLL_P1_DIV_MASK           (0xFFu << 16)
#define GEN3_DPLL_P1_DIV_SHIFT          16
#define GEN3_DPLL_P1_DIV_SHIFT_PNV      15
#define GEN3_DPLL_REF_SEL_DREFCLK       (0u << 13)

// FP divisor encoding (FPA0 / FPA1)
#define GEN3_FP_N_SHIFT                 16
#define GEN3_FP_M1_SHIFT                8
#define GEN3_FP_M2_SHIFT                0

// 915G / Gen 3 DAC DPLL limits (refclk = 96 MHz)
#define GEN3_REFCLK_KHZ                 96000
#define GEN3_DOT_MIN_KHZ                20000
#define GEN3_DOT_MAX_KHZ                400000
#define GEN3_VCO_MIN_KHZ                1400000
#define GEN3_VCO_MAX_KHZ                2800000
#define GEN3_N_MIN                      1
#define GEN3_N_MAX                      6
#define GEN3_M_MIN                      70
#define GEN3_M_MAX                      120
#define GEN3_M1_MIN                     10
#define GEN3_M1_MAX                     22
#define GEN3_M2_MIN                     5
#define GEN3_M2_MAX                     9
#define GEN3_P_MIN                      5
#define GEN3_P_MAX                      80
#define GEN3_P1_MIN                     1
#define GEN3_P1_MAX                     8
#define GEN3_P2_SLOW                    10
#define GEN3_P2_FAST                    5
#define GEN3_P2_SLOW_LIMIT_KHZ          200000

// PIPEACONF / PIPEBCONF bits
#define GEN3_PIPECONF_ENABLE            (1u << 31)
#define GEN3_PIPECONF_STATE             (1u << 30)

// DSPACNTR / DSPBCNTR bits
#define GEN3_DISPPLANE_ENABLE           (1u << 31)
#define GEN3_DISPPLANE_GAMMA_ENABLE     (1u << 30)
#define GEN3_DISPPLANE_BGRX565          (5u << 26)
#define GEN3_DISPPLANE_BGRX888          (6u << 26)
#define GEN3_DISPPLANE_SEL_PIPE_A       (0u << 24)
#define GEN3_DISPPLANE_SEL_PIPE_B       (1u << 24)

// CURACNTR modes, 64x64 with 32 bits per pixel. In the masked mode a top byte of 0 is
// transparent, 0xFF shows the color and all others invert the screen (tried on a Q35).
#define GEN3_CURSOR_MODE_MASKED         0x07u
#define GEN3_CURSOR_MODE_ARGB           0x27u
#define GEN3_CURSOR_GAMMA_ENABLE        (1u << 26)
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
#define GEN3_SDVO_PORT_MULTIPLY_SHIFT   23      // 915 only
#define GEN3_SDVO_PHASE_SELECT          (9u << 19)
#define GEN3_SDVO_BORDER_ENABLE         (1u << 7)
#define GEN3_SDVOB_PRESERVE             ((1u << 26) | (1u << 17) | (1u << 16) | (1u << 14))
#define GEN3_SDVOC_PRESERVE             ((1u << 26) | (1u << 17))

// VGACNTRL bits
#define GEN3_VGA_DISP_DISABLE           (1u << 31)

// PGTBL_CTL bits
#define GEN3_PGTBL_ENABLED              (1u << 0)

#endif // _GEN3_REGS_HXX_
