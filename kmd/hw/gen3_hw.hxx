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

#include "intel_hw.hxx"

const INTEL_HW_OPS* Gen3GetHwOps(VOID);

// Shared with gen3_power.cxx. The ring starts empty, while nothing is submitted.
VOID Gen3ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);

// Refuse new work, and wait for a copy that a DPC may be writing to the ring.
VOID Gen3StopSubmission(_Inout_ INTEL_HW_DEVICE* Dev);

// Start held work now. Needed whenever the pipe stops, as no interrupt would do it.
VOID Gen3ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3GetChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev, _Out_writes_(2) ULONG* Value);
VOID Gen3RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev);

#endif // _GEN3_HW_HXX_
