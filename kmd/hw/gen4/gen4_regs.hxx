/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_regs.hxx

Abstract:

    What the Gen 4 chips have in other places than Gen 3, or not at all there. Everything else is
    the same and comes from gen3_regs.hxx. The 965 family is 946GZ, G965, Q965, G35, GM965 and
    GME965. The 4 series is everything after it, see IntelIs4Series.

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

// 4 series: a BAR of 4 MB with the page table in its second half, and settings that need a hint
#define GEN4_GTT_BAR_OFFSET_4S          (2048u * 1024u)
#define GEN4_PGTBL_SIZE_MASK            (7u << 1)
#define GEN4_REG_PGTBL_CTL2             0x020C4
#define GEN4_PGTBL_PER_PROCESS          (1u << 0)

// PGTBL_CTL with the size that the graphics control register names. The rest of the memory for the
// table belongs to the I/O virtualization.
static __inline ULONG Gen4TableControl(_In_ ULONG PgtblCtl, _In_ USHORT Ggc)
{
    ULONG Size;
    switch (Ggc >> 8 & 0xF)
    {
        case 0x1: case 0x9: Size = 3; break; // 1 MB
        case 0x3: case 0xC: Size = 4; break; // 2 MB
        case 0xA:           Size = 5; break; // 1.5 MB
        default:            return PgtblCtl;
    }
    return (PgtblCtl & ~GEN4_PGTBL_SIZE_MASK) | Size << 1;
}

static __inline ULONG Gen4TableBytes(_In_ ULONG PgtblCtl)
{
    switch (PgtblCtl >> 1 & 7)
    {
        case 1:  return 256u * 1024u;
        case 2:  return 128u * 1024u;
        case 3:  return 1024u * 1024u;
        case 4:  return 2048u * 1024u;
        case 5:  return 1536u * 1024u;
        default: return 512u * 1024u;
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
// CACHE_MODE_0, selected like the bits of MI_MODE
#define GEN4_CACHE_RC_OP_FLUSH          (1u << 0)
#define GEN4_CACHE_NO_PIPELINED_FLUSH   (1u << 8) // 4 series: a flush in the pipeline can hang the render cache
#define GEN4_HWSTAM                     0xFFFFEFFEu

// 4 series: the bitstream engine for H.264 and VC-1, see gen4_decoder.hxx. Its ring works like the main one.
#define GEN4_REG_DECODER_TAIL           0x04030
#define GEN4_REG_DECODER_HEAD           0x04034
#define GEN4_REG_DECODER_START          0x04038
#define GEN4_REG_DECODER_CTL            0x0403C
#define GEN4_REG_DECODER_IPEIR          0x04064
#define GEN4_REG_DECODER_IPEHR          0x04068
#define GEN4_REG_DECODER_ACTHD          0x04074
#define GEN4_REG_DECODER_HWS_PGA        0x04080
#define GEN4_IRQ_DECODER                (1u << 25) // Its MI_USER_INTERRUPT, in IIR
#define GEN4_GTT_DECODER_OFFSET         (GEN3_GTT_RING_OFFSET + GEN3_RING_SIZE) // Two pages

// Commands around a stream of a program
#define GEN4_MI_FLUSH_PROGRAMS          (1u << 1) // In MI_FLUSH: forget shaders and state that the chip has cached
#define GEN4_MI_FLUSH_POINTERS          (1u << 5) // 4 series: and where the state was
#define GEN4_MI_BATCH_NON_SECURE        (1u << 8) // In MI_BATCH_BUFFER_START. Gen 3 has it in the address.
#define GEN4_PIPELINE_SELECT_3D         0x69040000u // 4 series
#define GEN4_PIPE_CONTROL_WRITE         0x7A004002u // Writes a QWORD when all before it is done
#define GEN4_PIPE_CONTROL_GTT           (1u << 2)
#define GEN4_HWS_SCRATCH_INDEX          0x40u     // In the status page. Nobody reads it.
#define GEN4_LATENCY_FLUSHES            12u
#define GEN4_XY_TARGET_TILED            (1u << 11)  // In the commands of the blitter. The pitch then counts DWORDs.
#define GEN4_XY_SOURCE_TILED            (1u << 15)  // The same for the source of XY_SRC_COPY_BLT
#define GEN4_STREAM_WORDS               26u       // All of them together, without the fence

// How the memory is built up, for the tiles
#define GEN4_REG_C0DRB3                 0x10206   // 16 bits each
#define GEN4_REG_C1DRB3                 0x10606
#define GEN4_REG_DCC                    0x10200   // Laptops
#define GEN4_DCC_CHANNELS_MASK          3u
#define GEN4_DCC_INTERLEAVED            2u
#define GEN4_DCC_XOR_BIT_17             (1u << 9)
#define GEN4_DCC_XOR_DISABLE            (1u << 10)
#define GEN4_REG_DCC2                   0x10204
#define GEN4_DCC2_NOT_ENHANCED          (1u << 20)

// Clock gating
#define GEN4_REG_RAMCLK_GATE_D          0x06210
#define GEN4_REG_DEUC                   0x06214 // In the low half
#define GEN4_RENCLK_DISABLE_RCC         (1u << 29)
#define GEN4_RENCLK_DISABLE_RCPB        (1u << 28)
#define GEN4_RENCLK_DISABLE_ISC         (1u << 23)
#define GEN4_RENCLK_DISABLE_FBC         (1u << 16)
#define GEN4_RENCLK_DISABLE_RCZ         (1u << 30)
// 4 series, the second register for rendering and the one for the display
#define GEN4_RENCLK2_DISABLE_VF         (1u << 9)
#define GEN4_RENCLK2_DISABLE_GS         (1u << 7)
#define GEN4_RENCLK2_DISABLE_CL         (1u << 6)
#define GEN4_DSPCLK_DISABLE_VRH         (1u << 28)
#define GEN4_DSPCLK_DISABLE_DSS         (1u << 18) // GM45
#define GEN4_DSPCLK_DISABLE_OVR         (1u << 3)
#define GEN4_DSPCLK_DISABLE_OVC         (1u << 2)
#define GEN4_REG_VDECCLK_GATE_D         0x0620C    // Only for the reset
#define GEN4_VDECCLK_DISABLE_VCP        (1u << 4)
#define GEN4_REG_PEG_BAND_GAP           0x14D68    // Desktop. In the low half byte.
#define GEN4_PEG_BAND_GAP_MASK          0xFu
#define GEN4_PEG_BAND_GAP_VALUE         0xDu

// The pixel multiplier of the SDVO link has a register of its own.
#define GEN4_REG_DPLL_A_MD              0x0601C
#define GEN4_REG_DPLL_B_MD              0x06020
#define GEN4_DPLL_LOAD_PULSE            (6u << 9)

// PIPECONF: the pipe stops some time after it was told to.
#define GEN4_PIPECONF_ACTIVE            (1u << 30)
// The second field starts as far into a line as this register says. An SDVO encoder is told the field instead.
#define GEN4_PIPECONF_INTERLACED        (5u << 21)
#define GEN4_REG_VSYNCSHIFT_A           0x60028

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
// The 4 series counts them for each mode, see Gen4PlaneLevel.
#define GEN4_DSPFW1_POINTER_B_SHIFT     16
#define GEN4_DSPFW1_PLANE_B_SHIFT       8
#define GEN4_DSPFW2_POINTER_A_SHIFT     8
#define GEN4_DSPFW2_POINTER_A_MASK      (0x3Fu << 8)

// DSPCNTR of the 4 series: ask memory for much at a time instead of a little all the time. Intel's manual
// demands this for the desktop chips, and memory could hardly sleep without it.
#define GEN4_DISPPLANE_NO_TRICKLE       (1u << 14)

// SDVO ports
#define GEN4_SDVO_VSYNC_ACTIVE_HIGH     (1u << 4)
#define GEN4_SDVO_HSYNC_ACTIVE_HIGH     (1u << 3)

// 4 series: the same ports without an encoder
#define GEN4_PORT_DETECTED              (1u << 2)   // The board has something at this port
#define GEN4_PORT_TMDS                  (2u << 10)  // Send what a DVI or HDMI monitor takes

// 4 series: DisplayPort. B and C share their sockets with the ports above. The sync bits are those of SDVO.
#define GEN4_REG_DP_B                   0x64100
#define GEN4_REG_DP_C                   0x64200
#define GEN4_REG_DP_D                   0x64300
#define GEN4_DP_ENABLE                  (1u << 31)
#define GEN4_DP_PIPE_B                  (1u << 30)
#define GEN4_DP_PATTERN_SHIFT           28          // 0 and 1 are the first and the second training pattern.
#define GEN4_DP_PATTERN_MASK            (3u << 28)
#define GEN4_DP_PATTERN_IDLE            (2u << 28)
#define GEN4_DP_PATTERN_NONE            (3u << 28)  // The picture
#define GEN4_DP_VOLTAGE_SHIFT           25
#define GEN4_DP_EMPHASIS_SHIFT          22
#define GEN4_DP_LANES_SHIFT             19          // Less one
#define GEN4_DP_ENHANCED                (1u << 18)  // Longer marks between the parts of a frame
#define GEN4_DP_CODE_SLOW               0x06        // What monitors call the two speeds of a lane
#define GEN4_DP_CODE_FAST               0x0A

// The AUX channel of a DisplayPort output, relative to its port register. Five data registers follow the control
// register, and the first byte of a message is in the top bits of the first one.
#define GEN4_DP_AUX_CONTROL             0x10
#define GEN4_AUX_BUSY                   (1u << 31)  // Set to send
#define GEN4_AUX_DONE                   (1u << 30)
#define GEN4_AUX_ERRORS                 (1u << 28 | 1u << 25)   // No answer in time, and an answer that is garbled
#define GEN4_AUX_CLEAR                  (GEN4_AUX_DONE | GEN4_AUX_ERRORS)
#define GEN4_AUX_SIZE_SHIFT             20
#define GEN4_AUX_SIZE_MASK              0x1Fu
#define GEN4_AUX_PRECHARGE              (5u << 16)
#define GEN4_REG_CLKCFG                 0x10C00
#define GEN4_CLKCFG_FSB_MASK            7u

// How a pipe fits into the link. Those of pipe B are 0x1000 further on.
#define GEN4_REG_DP_DATA_M_A            0x70050
#define GEN4_REG_DP_DATA_N_A            0x70054
#define GEN4_REG_DP_LINK_M_A            0x70060
#define GEN4_REG_DP_LINK_N_A            0x70064
#define GEN4_DP_UNIT_64                 (63u << 25) // The link carries the picture in units of 64 symbols.

// Laptop panel, from either pipe
#define GEN4_LVDS_DITHER                (1u << 25)
#define GEN4_REG_BLC_PWM_CTL2           0x61250
#define GEN4_BLC_COMBINATION            (1u << 30)

// The reset takes these parts of the chip.
#define GEN4_PCI_RESET_RENDER           (1u << 2)
#define GEN4_PCI_RESET_MEDIA            (3u << 2)
#define GEN4_PCI_RESET_PARTS            (3u << 2)

// Windows of the chipset, in the host bridge and (the last) in the LPC bridge. Bit 0 enables them.
#define GEN4_PCI_EPBAR                  0x40
#define GEN4_PCI_MCHBAR                 0x48
#define GEN4_PCI_DMIBAR                 0x68
#define GEN4_PCI_RCBA                   0xF0

#endif // _GEN4_REGS_HXX_
