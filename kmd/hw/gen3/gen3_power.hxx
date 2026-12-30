/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_power.hxx

Abstract:

    Sleep, resume and monitor power of Gen 3.

--*/

#ifndef _GEN3_POWER_HXX_
#define _GEN3_POWER_HXX_

#include "../intel_hw.hxx"

// Allocates the room for the page table. Call once after the GTT is mapped.
NTSTATUS Gen3PowerInit(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen3PowerCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

// Powering up restores everything except the display mode, which Windows sets again.
VOID Gen3SetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);

// Bring a hung GPU back. Everything is as after sleep: no mode, and all submitted work counts as done.
NTSTATUS Gen3Reset(_Inout_ INTEL_HW_DEVICE* Dev);

// Monitor power at these ports. The pipe keeps running, so drawing and vertical blanks go on.
VOID Gen3SetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On);

#endif // _GEN3_POWER_HXX_
