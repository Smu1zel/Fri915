/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_link.cxx

Abstract:

    The way of a picture from a pipe of Gen 5 to the ports. The pipe sends it over a link of one to four
    lanes (FDI), which both sides first have to agree on. In the chipset a transcoder makes the
    signal for the port again, with the clock of a PLL.

Environment:

    Kernel mode only

Notes:

    The sequences follow intel_display.c of Linux 2.6.39 and 4.4, which has
    this license:

    Copyright (c) 2006-2007 Intel Corporation

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the next
    paragraph) shall be included in all copies or substantial portions of the
    Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Authors:
       Eric Anholt <eric@anholt.net>

--*/

#include "bdd.hxx"
#include "gen5_hw.hxx"
#include "gen5_link.hxx"

#pragma code_seg("PAGE")

static VOID Write(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Reg, _In_ ULONG Value, _In_ ULONG Microseconds)
{
    IntelWrite32(Dev, Reg, Value);
    IntelPostingRead32(Dev, Reg);
    if (Microseconds) KeStallExecutionProcessor(Microseconds);
}

VOID Gen5ReferenceClock(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Spread)
{
    PAGED_CODE();

    ULONG Value = IntelRead32(Dev, GEN5_REG_DREF);
    const ULONG Before = Value;
    // The BIOS knows whether the board has a clock chip for the plain one.
    if (!(Value & GEN5_DREF_PLAIN_MASK)) Value |= GEN5_DREF_PLAIN_ON;
    if (Spread) Value = (Value & ~GEN5_DREF_SSC_MASK) | GEN5_DREF_SSC_ON;
    if (Value != Before) Write(Dev, GEN5_REG_DREF, Value, 200);
    if (Spread && !(Value & GEN5_DREF_SSC1)) Write(Dev, GEN5_REG_DREF, Value |= GEN5_DREF_SSC1, 200);
    // The processor would only need one for a DisplayPort panel.
    if (Value & GEN5_DREF_CPU_MASK) Write(Dev, GEN5_REG_DREF, Value &= ~GEN5_DREF_CPU_MASK, 200);
    if (!Spread && (Value & (GEN5_DREF_SSC_MASK | GEN5_DREF_SSC1)))
        Write(Dev, GEN5_REG_DREF, Value &= ~(GEN5_DREF_SSC_MASK | GEN5_DREF_SSC1), 200);
    if (Value != Before) IGFX_LOG_INFO("Reference clock %08X, was %08X", Value, Before);
}

// Both sides have to know how many bits a color has.
static ULONG ReceiverBits(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Value)
{
    return (Value & ~GEN5_FDI_RX_BITS_MASK) |
           (IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_PIPEACONF)) & GEN5_PIPECONF_BITS_MASK) << GEN5_FDI_RX_BITS_SHIFT;
}

VOID Gen5LinkClockOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const GEN5_LINK* Link)
{
    PAGED_CODE();

    const ULONG Rx = Gen5Reg(PipeB, GEN5_REG_FDI_RX_CTL), Tx = Gen5Reg(PipeB, GEN5_REG_FDI_TX_CTL);
    ULONG Value = ReceiverBits(Dev, PipeB, IntelRead32(Dev, Rx) & ~GEN5_FDI_LANES_MASK) | (Link->Lanes - 1) << GEN5_FDI_LANES_SHIFT;
    Write(Dev, Rx, Value |= GEN5_FDI_RX_PLL, 200);
    Write(Dev, Rx, Value | GEN5_FDI_RX_PIXEL_CLOCK, 200);
    Value = IntelRead32(Dev, Tx);
    if (!(Value & GEN5_FDI_TX_PLL)) Write(Dev, Tx, Value | GEN5_FDI_TX_PLL, 100);
}

// Waits until the receiver has found this in the pattern.
static BOOLEAN WaitForLock(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Lock)
{
    const ULONG Iir = Gen5Reg(PipeB, GEN5_REG_FDI_RX_IIR);
    for (ULONG Try = 0; Try < 5; ++Try)
    {
        const ULONG Value = IntelRead32(Dev, Iir);
        if (Value & Lock)
        {
            IntelWrite32(Dev, Iir, Value | Lock);
            return TRUE;
        }
        KeStallExecutionProcessor(50);
    }
    return FALSE;
}

// On both sides, the sender first
static VOID Pattern(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Bits, _In_ ULONG TxBits, _In_ ULONG RxBits, _In_ ULONG Microseconds)
{
    const ULONG Tx = Gen5Reg(PipeB, GEN5_REG_FDI_TX_CTL), Rx = Gen5Reg(PipeB, GEN5_REG_FDI_RX_CTL);
    IntelWrite32(Dev, Tx, (IntelRead32(Dev, Tx) & ~GEN5_FDI_TRAIN_MASK) | Bits | TxBits);
    Write(Dev, Rx, (IntelRead32(Dev, Rx) & ~GEN5_FDI_TRAIN_MASK) | Bits | RxBits, Microseconds);
}

BOOLEAN Gen5LinkTrain(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const GEN5_LINK* Link)
{
    PAGED_CODE();

    IntelWrite32(Dev, Gen5Reg(PipeB, GEN5_REG_FDI_RX_TUSIZE), Link->DataM & GEN5_TU_MASK);
    const ULONG Imr = Gen5Reg(PipeB, GEN5_REG_FDI_RX_IMR), Tx = Gen5Reg(PipeB, GEN5_REG_FDI_TX_CTL);
    Write(Dev, Imr, IntelRead32(Dev, Imr) & ~(GEN5_FDI_SYMBOL_LOCK | GEN5_FDI_BIT_LOCK), 150);

    IntelWrite32(Dev, Tx, (IntelRead32(Dev, Tx) & ~GEN5_FDI_LANES_MASK) | (Link->Lanes - 1) << GEN5_FDI_LANES_SHIFT);
    Pattern(Dev, PipeB, GEN5_FDI_TRAIN_1, GEN5_FDI_ENABLE, GEN5_FDI_ENABLE, 150);
    const ULONG Chicken = PipeB ? GEN5_REG_FDI_CHICKEN_B : GEN5_REG_FDI_CHICKEN_A;
    IntelWrite32(Dev, Chicken, GEN5_FDI_CHICKEN_OVERRIDE);
    IntelWrite32(Dev, Chicken, GEN5_FDI_CHICKEN_OVERRIDE | GEN5_FDI_CHICKEN_ENABLE);
    const BOOLEAN Bits = WaitForLock(Dev, PipeB, GEN5_FDI_BIT_LOCK);

    Pattern(Dev, PipeB, GEN5_FDI_TRAIN_2, 0, 0, 150);
    const BOOLEAN Symbols = WaitForLock(Dev, PipeB, GEN5_FDI_SYMBOL_LOCK);
    // The caller goes on in any case, as Linux does.
    if (!Bits || !Symbols) IGFX_LOG_ERR("The link of pipe %c does not lock: bits %u, symbols %u", PipeB ? 'B' : 'A', Bits, Symbols);
    else IGFX_LOG_INFO("The link of pipe %c runs with %lu lanes and %lu bits per pixel", PipeB ? 'B' : 'A', Link->Lanes, Link->Bits);
    return Bits && Symbols;
}

VOID Gen5PllOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Dpll, _In_ ULONG Divisors, _In_ BOOLEAN Panel)
{
    PAGED_CODE();

    const ULONG Reg = Gen5DpllReg(PipeB), Fp = Gen5DivisorReg(PipeB);
    IntelWrite32(Dev, Fp, Divisors);
    IntelWrite32(Dev, Fp + 4, Divisors);
    Write(Dev, Reg, Dpll & ~GEN3_DPLL_VCO_ENABLE, 150);
    if (Panel) Write(Dev, GEN5_REG_LVDS, Dev->PanelPort, 0);
    Write(Dev, Reg, Dpll | GEN3_DPLL_VCO_ENABLE, 150);
    Write(Dev, Reg, Dpll | GEN3_DPLL_VCO_ENABLE, 200); // Some bits only take while it runs.
}

VOID Gen5TranscoderOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ BOOLEAN Digital)
{
    PAGED_CODE();

    // From the horizontal total to the vertical sync
    for (ULONG i = 0; i < 6; ++i)
        IntelWrite32(Dev, Gen5Reg(PipeB, GEN5_REG_TRANS_HTOTAL) + i * 4, IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_HTOTAL_A) + i * 4));
    IntelWrite32(Dev, Gen5Reg(PipeB, GEN5_REG_TRANS_VSYNCSHIFT), IntelRead32(Dev, Gen5Reg(PipeB, GEN4_REG_VSYNCSHIFT_A)));
    Pattern(Dev, PipeB, GEN5_FDI_TRAIN_DONE, GEN5_FDI_TX_ENHANCED, GEN5_FDI_RX_ENHANCED, 1000);

    const ULONG Reg = Gen5Reg(PipeB, GEN5_REG_TRANSCONF);
    const ULONG Pipe = IntelRead32(Dev, Gen5Reg(PipeB, INTEL_REG_PIPEACONF));
    const ULONG Bits = (Digital ? 0 : Pipe & GEN5_PIPECONF_BITS_MASK) | (Pipe & GEN5_TRANS_INTERLACE_MASK);
    const ULONG Keep = ~(GEN5_PIPECONF_BITS_MASK | GEN5_TRANS_INTERLACE_MASK | GEN5_TRANS_ACTIVE);
    Write(Dev, Reg, (IntelRead32(Dev, Reg) & Keep) | Bits | GEN5_TRANS_ENABLE, 0);
    for (ULONG Waited = 0; Waited < 100; ++Waited)
    {
        if (IntelRead32(Dev, Reg) & GEN5_TRANS_ACTIVE) return;
        Gen4SleepMs(1);
    }
    IGFX_LOG_ERR("Transcoder %c does not start", PipeB ? 'B' : 'A');
}

VOID Gen5LinkOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    const ULONG Rx = Gen5Reg(PipeB, GEN5_REG_FDI_RX_CTL), Tx = Gen5Reg(PipeB, GEN5_REG_FDI_TX_CTL);
    if ((IntelRead32(Dev, Rx) | IntelRead32(Dev, Tx)) & GEN5_FDI_ENABLE)
    {
        Write(Dev, Tx, IntelRead32(Dev, Tx) & ~GEN5_FDI_ENABLE, 0);
        Write(Dev, Rx, ReceiverBits(Dev, PipeB, IntelRead32(Dev, Rx)) & ~GEN5_FDI_ENABLE, 100);
        IntelWrite32(Dev, PipeB ? GEN5_REG_FDI_CHICKEN_B : GEN5_REG_FDI_CHICKEN_A, GEN5_FDI_CHICKEN_OVERRIDE);
        Pattern(Dev, PipeB, GEN5_FDI_TRAIN_1, 0, 0, 100); // For the next time
    }

    const ULONG Trans = Gen5Reg(PipeB, GEN5_REG_TRANSCONF), Conf = IntelRead32(Dev, Trans);
    if (Conf & GEN5_TRANS_ENABLE)
    {
        Write(Dev, Trans, Conf & ~(GEN5_TRANS_ENABLE | GEN5_TRANS_ACTIVE), 0);
        ULONG Waited = 0;
        for (; Waited < 50 && (IntelRead32(Dev, Trans) & GEN5_TRANS_ACTIVE); ++Waited) Gen4SleepMs(1);
        if (Waited == 50) IGFX_LOG_ERR("Transcoder %c does not stop", PipeB ? 'B' : 'A');
    }

    const ULONG Dpll = Gen5DpllReg(PipeB), Clock = IntelRead32(Dev, Dpll);
    if (Clock & GEN3_DPLL_VCO_ENABLE) Write(Dev, Dpll, Clock & ~GEN3_DPLL_VCO_ENABLE, 200);

    ULONG Value = IntelRead32(Dev, Rx);
    if (Value & GEN5_FDI_RX_PIXEL_CLOCK) Write(Dev, Rx, Value &= ~GEN5_FDI_RX_PIXEL_CLOCK, 0);
    const ULONG Sender = IntelRead32(Dev, Tx);
    if (Sender & GEN5_FDI_TX_PLL) Write(Dev, Tx, Sender & ~GEN5_FDI_TX_PLL, 100);
    if (Value & GEN5_FDI_RX_PLL) Write(Dev, Rx, Value & ~GEN5_FDI_RX_PLL, 100);
}
