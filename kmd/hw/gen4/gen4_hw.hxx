/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_hw.hxx

Abstract:

    Intel Gen 4 hardware backend interface declaration.

Environment:

    Kernel mode only

--*/

#ifndef _GEN4_HW_HXX_
#define _GEN4_HW_HXX_

#include "../intel_hw.hxx"
#include "../gen3/gen3_hw.hxx" // Gen3PipeReg and what goes with it: the pipes have the same registers
#include "gen4_regs.hxx"

const INTEL_HW_OPS* Gen4GetHwOps(VOID);

static __forceinline ULONG Gen4MultiplierReg(_In_ const INTEL_PIPE* P)
{
    return P->PipeB ? GEN4_REG_DPLL_B_MD : GEN4_REG_DPLL_A_MD;
}

// Shared with gen4_power.cxx. The ring starts empty, while nothing is submitted.
VOID Gen4ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);
// Refuse new work, and wait for a DPC that may be writing to the ring.
VOID Gen4StopSubmission(_Inout_ INTEL_HW_DEVICE* Dev);
// Start held work now. Needed whenever a pipe stops, as no interrupt would do it.
VOID Gen4ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev);

// The plane has to go first. Both wait until it has happened. FALSE: the pipe did not run.
VOID Gen4PlaneOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PlaneBase);
BOOLEAN Gen4PipeOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB);

// Chip settings that a sleep or a reset loses
VOID Gen4PageTableOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Control);
VOID Gen4InitClockGating(_In_ const INTEL_HW_DEVICE* Dev);
VOID Gen4GetChipsetFlush(_Out_writes_(2) ULONG* Value);
VOID Gen4RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev);

#endif // _GEN4_HW_HXX_
