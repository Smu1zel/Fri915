// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Runs kmd/hw on the build PC. This comes before every source file and puts sim.cpp in place of
// Windows and the chip.
#pragma once
#include <stddef.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ntddk.h>
#ifndef FAR
#define FAR
#endif
#include <windef.h>
#include <winerror.h>
#include <wingdi.h>
#include <winddi.h>
#include <ntddvdeo.h>
#include <d3dkmddi.h>
#include <d3dkmthk.h>
#include <ntstrsafe.h>
#include <ntintsafe.h>
#include <dispmprt.h>

// Without core/bdd.hxx, whose operator new is not for programs.
ULONG SimRead(volatile ULONG* Address);
void SimWrite(volatile ULONG* Address, ULONG Value);
void SimReadBuffer(PULONG Address, PULONG Data, ULONG Count);
void SimPrint(const char* Format, ...);
void SimWait(LONGLONG Microseconds);
PVOID SimMap(PHYSICAL_ADDRESS Address, SIZE_T Size);
PMDL SimPages(SIZE_T Size);
LARGE_INTEGER SimCounter(LARGE_INTEGER* Frequency);
ULONG SimBridge(ULONG Slot, ULONG* Value, ULONG Offset, ULONG Length);
ULONG SimSetConfig(ULONG Slot, const void* Value, ULONG Offset, ULONG Length);
void SimSetTimer(PKDPC Dpc); // NULL stops it.

#undef DbgPrintEx
#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#undef READ_REGISTER_BUFFER_ULONG
#undef READ_PORT_UCHAR
#undef WRITE_PORT_UCHAR
#undef KeDelayExecutionThread
#undef KeStallExecutionProcessor
#undef KeQueryPerformanceCounter
#undef KeQueryInterruptTime
#undef KeGetCurrentIrql
#undef KeRaiseIrql
#undef KeLowerIrql
#undef KeInitializeSpinLock
#undef KeInitializeTimer
#undef KeInitializeDpc
#undef KeSetTimer
#undef KeCancelTimer
#undef KeFlushQueuedDpcs
#undef KeAcquireSpinLock
#undef KeReleaseSpinLock
#undef KeAcquireSpinLockAtDpcLevel
#undef KeReleaseSpinLockFromDpcLevel
#undef ExInitializeFastMutex
#undef ExAcquireFastMutex
#undef ExReleaseFastMutex
#undef MmMapIoSpace
#undef MmUnmapIoSpace
#undef MmAllocatePagesForMdlEx
#undef MmFreePagesFromMdl
#undef MmMapLockedPagesSpecifyCache
#undef MmUnmapLockedPages
#undef MmAllocateContiguousMemorySpecifyCache
#undef MmFreeContiguousMemorySpecifyCache
#undef MmGetPhysicalAddress
#undef MmGetPhysicalMemoryRanges
#undef ExAllocatePoolWithTag
#undef ExFreePoolWithTag
#undef ExFreePool
#undef HalGetBusDataByOffset
#undef HalSetBusDataByOffset

#define DbgPrintEx(Component, Level, ...) SimPrint(__VA_ARGS__)
#define READ_REGISTER_ULONG(Address) SimRead((volatile ULONG*)(Address))
#define WRITE_REGISTER_ULONG(Address, Value) SimWrite((volatile ULONG*)(Address), Value)
#define READ_REGISTER_BUFFER_ULONG SimReadBuffer
#define READ_PORT_UCHAR(Port) ((UCHAR)0)
#define WRITE_PORT_UCHAR(Port, Value) ((void)(Value))
#define KeDelayExecutionThread(Mode, Alertable, Interval) (SimWait(-(Interval)->QuadPart / 10), STATUS_SUCCESS)
#define KeStallExecutionProcessor(Microseconds) SimWait(Microseconds)
#define KeQueryPerformanceCounter SimCounter
#define KeQueryInterruptTime() ((ULONGLONG)SimCounter(NULL).QuadPart * 10)
#define KeGetCurrentIrql() ((KIRQL)PASSIVE_LEVEL)
#define KeRaiseIrql(New, Old) (*(Old) = PASSIVE_LEVEL)
#define KeLowerIrql(Old) ((void)(Old))
#define KeInitializeSpinLock(Lock) (*(Lock) = 0)
#define KeInitializeTimer(Timer) ((void)(Timer))
#define KeInitializeDpc(Dpc, Routine, Context) ((Dpc)->DeferredRoutine = (Routine), (Dpc)->DeferredContext = (Context))
#define KeSetTimer(Timer, Due, Dpc) SimSetTimer(Dpc)
#define KeCancelTimer(Timer) SimSetTimer(NULL)
#define KeFlushQueuedDpcs() ((void)0)
#define KeAcquireSpinLock(Lock, Old) (*(Old) = PASSIVE_LEVEL)
#define KeReleaseSpinLock(Lock, Old) ((void)(Old))
#define KeAcquireSpinLockAtDpcLevel(Lock) ((void)(Lock))
#define KeReleaseSpinLockFromDpcLevel(Lock) ((void)(Lock))
#define ExInitializeFastMutex(Mutex) ((void)(Mutex))
#define ExAcquireFastMutex(Mutex) ((void)(Mutex))
#define ExReleaseFastMutex(Mutex) ((void)(Mutex))
#define MmMapIoSpace(Address, Size, Cache) SimMap(Address, Size)
#define MmUnmapIoSpace(Address, Size) ((void)(Address))
#define MmAllocatePagesForMdlEx(Low, High, Skip, Size, Cache, Flags) SimPages(Size)
#define MmFreePagesFromMdl(Mdl) ((void)(Mdl))
#define MmMapLockedPagesSpecifyCache(Mdl, ...) calloc(1, MmGetMdlByteCount(Mdl))
#define MmUnmapLockedPages(Address, Mdl) free(Address)
#define MmAllocateContiguousMemorySpecifyCache(Size, ...) calloc(1, Size)
#define MmFreeContiguousMemorySpecifyCache(Address, ...) free(Address)
#define MmGetPhysicalAddress(Address) SimPhysical()
#define MmGetPhysicalMemoryRanges SimMemory
#define ExAllocatePoolWithTag(Type, Size, Tag) malloc(Size)
#define ExFreePoolWithTag(Address, Tag) free(Address)
#define ExFreePool(Address) free(Address)
#define HalGetBusDataByOffset(Type, Bus, Slot, Data, Offset, Length) SimBridge(Slot, (ULONG*)(Data), Offset, Length)
#define HalSetBusDataByOffset(Type, Bus, Slot, Data, Offset, Length) SimSetConfig(Slot, Data, Offset, Length)

PPHYSICAL_MEMORY_RANGE SimMemory();
inline PHYSICAL_ADDRESS SimPhysical()
{
    PHYSICAL_ADDRESS Address;
    Address.QuadPart = 0x01000000;
    return Address;
}
