/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_hw.hxx

Abstract:

    Intel Gen 3 hardware backend interface declaration.

Environment:

    Kernel mode only

--*/

#ifndef _GEN3_HW_HXX_
#define _GEN3_HW_HXX_

#include "../intel_hw.hxx"
#include "gen3_regs.hxx"

const INTEL_HW_OPS* Gen3GetHwOps(VOID);

// The register of this pipe, given the one of pipe A. For the clock, the timing, the status, the
// palette and the pointer.
static __forceinline ULONG Gen3PipeReg(_In_ const INTEL_PIPE* P, _In_ ULONG Reg)
{
    if (!P->PipeB) return Reg;
    if (Reg == INTEL_REG_DPLL_A) return INTEL_REG_DPLL_B;
    if (Reg == INTEL_REG_FPA0 || Reg == INTEL_REG_FPA1) return Reg + (INTEL_REG_FPB0 - INTEL_REG_FPA0);
    if (Reg < INTEL_REG_HTOTAL_A) return Reg + 0x800; // Palette
    if (Reg >= INTEL_REG_CURACNTR && Reg <= INTEL_REG_CURAPOS) return Reg + (INTEL_REG_CURBCNTR - INTEL_REG_CURACNTR);
    return Reg + (INTEL_REG_HTOTAL_B - INTEL_REG_HTOTAL_A);
}

// The same for the plane. Either plane can feed either pipe.
static __forceinline ULONG Gen3PlaneReg(_In_ const INTEL_PIPE* P, _In_ ULONG Reg)
{
    return Reg + P->PlaneBase;
}

static __forceinline ULONG Gen3PipeEvent(_In_ const INTEL_PIPE* P)
{
    return P->PipeB ? GEN3_IRQ_PIPE_B_EVENT : GEN3_IRQ_PIPE_A_EVENT;
}

static __forceinline ULONG Gen3PipeEvents(_In_ const INTEL_HW_DEVICE* Dev)
{
    ULONG Events = 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Events |= Gen3PipeEvent(&Dev->Pipes[i]);
    return Events;
}

// Shared with gen3_power.cxx. The ring starts empty, while nothing is submitted.
VOID Gen3ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);
// P->Gamma, then the curve of the monitor, and brighter colors while the panel is dimmed
VOID Gen3WritePalette(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P);
// Memory stays awake from now on. Before anything else needs it quickly, at PASSIVE_LEVEL.
VOID Gen3StopSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev);
// Refuse new work, and wait for a copy that a DPC may be writing to the ring.
VOID Gen3StopSubmission(_Inout_ INTEL_HW_DEVICE* Dev);

// Start held work now. Needed whenever a pipe stops, as no interrupt would do it.
VOID Gen3ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3GetChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev, _Out_writes_(2) ULONG* Value);
VOID Gen3RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev);

// ---- Copies of pictures for the screen, also for Gen 4 ----

// The last copy of this pipe, or a later one, is done.
static __inline BOOLEAN Gen3CopyDone(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return (LONG)(Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] - P->CopySequence) >= 0;
}

// With FlipLock held, for Gen3FlipVBlank
BOOLEAN Gen3GpuWaits(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P);
// Can this copy of a finished picture be left out? Everything else that draws into an original
// makes it useless. Takes FlipLock.
BOOLEAN Gen3SkipPicture(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_BLT* Blt);

#endif // _GEN3_HW_HXX_
