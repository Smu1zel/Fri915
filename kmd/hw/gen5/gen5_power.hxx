// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Sleep, resume, reset and monitor power of Gen 5. The room for the page table comes from Gen4PowerInit.
#ifndef _GEN5_POWER_HXX_
#define _GEN5_POWER_HXX_

#include "../gen4/gen4_power.hxx"

// Powering up restores everything except the display mode, which Windows sets again.
VOID Gen5SetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);

// Bring a hung GPU back. Everything is as after sleep: no mode, and all submitted work counts as done.
NTSTATUS Gen5Reset(_Inout_ INTEL_HW_DEVICE* Dev);

// Monitor power at these ports. The pipe keeps running, so drawing and vertical blanks go on.
VOID Gen5SetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On);

#endif // _GEN5_POWER_HXX_
