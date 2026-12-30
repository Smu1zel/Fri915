/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_hw.hxx

Abstract:

    Backend for Gen 5, the HD Graphics of Westmere (Clarkdale and Arrandale).

--*/

#ifndef _GEN5_HW_HXX_
#define _GEN5_HW_HXX_

#include "../intel_hw.hxx"
#include "../gen4/gen4_hw.hxx" // Ring, page table, planes and flips are the same.
#include "gen5_regs.hxx"

const INTEL_HW_OPS* Gen5GetHwOps(VOID);

static __forceinline ULONG Gen5DpllReg(_In_ BOOLEAN PipeB)
{
    return PipeB ? GEN5_REG_DPLL_B : GEN5_REG_DPLL_A;
}

static __forceinline ULONG Gen5DivisorReg(_In_ BOOLEAN PipeB)
{
    return PipeB ? GEN5_REG_FPB0 : GEN5_REG_FPA0; // The second one follows it.
}

// Of the link, the transcoder and the timing, given the one of pipe A
static __forceinline ULONG Gen5Reg(_In_ BOOLEAN PipeB, _In_ ULONG Reg)
{
    return PipeB ? Reg + 0x1000 : Reg;
}

// Shared with gen5_power.cxx. The ring starts empty, while nothing is submitted.
VOID Gen5ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen5InterruptsOff(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen5EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);
// Which interrupts of the display get through, after a change of Dev->MonitorIrq
VOID Gen5MaskDisplay(_Inout_ INTEL_HW_DEVICE* Dev);
// Settings that a sleep or a reset loses
VOID Gen5InitChip(_In_ const INTEL_HW_DEVICE* Dev);

// The pipe and everything after it, up to the ports. Those and the plane have to be off. FALSE: it did not run.
BOOLEAN Gen5PipeDown(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB);

#endif // _GEN5_HW_HXX_
