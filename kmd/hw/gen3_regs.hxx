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
#define GEN3_GTT_FB_OFFSET              (8u * 1024u * 1024u)   // Place driver FB at 8 MB in aperture (above BIOS stolen)
#define GEN3_GTT_FB_MAX_SIZE            (8u * 1024u * 1024u)   // 8 MB covers up to 1920x1080x32 or 1360x768x32 easily

// DPLL_A / DPLL_B control bits (Gen 3 / 915G)
#define GEN3_DPLL_VCO_ENABLE            (1u << 31)
#define GEN3_DPLL_VGA_MODE_DIS          (1u << 28)
#define GEN3_DPLL_MODE_DAC_SERIAL       (1u << 26)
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
#define GEN3_DISPPLANE_BGRX888          (6u << 26)
#define GEN3_DISPPLANE_SEL_PIPE_A       (0u << 24)
#define GEN3_DISPPLANE_SEL_PIPE_B       (1u << 24)

// ADPA (Analog CRT port) bits
#define GEN3_ADPA_DAC_ENABLE            (1u << 31)
#define GEN3_ADPA_PIPE_SELECT_A         (0u << 30)
#define GEN3_ADPA_PIPE_SELECT_B         (1u << 30)
#define GEN3_ADPA_USE_VGA_HVPOLARITY    (1u << 15)
#define GEN3_ADPA_VSYNC_CNTL_DIS        (1u << 11)
#define GEN3_ADPA_HSYNC_CNTL_DIS        (1u << 10)
#define GEN3_ADPA_VSYNC_ACTIVE_HIGH     (1u << 4)
#define GEN3_ADPA_HSYNC_ACTIVE_HIGH     (1u << 3)

// VGACNTRL bits
#define GEN3_VGA_DISP_DISABLE           (1u << 31)

// PGTBL_CTL bits
#define GEN3_PGTBL_ENABLED              (1u << 0)

#endif // _GEN3_REGS_HXX_
