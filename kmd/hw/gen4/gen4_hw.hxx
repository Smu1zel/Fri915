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
// Lets the ring go on as far as nothing has to wait. With FlipLock held.
VOID Gen4StartRing(_Inout_ INTEL_HW_DEVICE* Dev);
// Forgets everything in the ring, and what it waited for. The ring has to be off.
VOID Gen4EmptyRing(_Inout_ INTEL_HW_DEVICE* Dev);
// Start held work now. Needed whenever a pipe stops, as no interrupt would do it.
VOID Gen4ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev);

// The plane has to go first. Both wait until it has happened. FALSE: the pipe did not run.
VOID Gen4PlaneOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PlaneBase);
BOOLEAN Gen4PipeOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB);

// Keeps memory awake. Has to happen before a plane, a pipe, or a FIFO level changes. Waits for a frame if
// memory was allowed to sleep. With the display locked, at PASSIVE_LEVEL.
VOID Gen4StopSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev);

// Chip settings that a sleep or a reset loses
VOID Gen4PageTableOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Control);
VOID Gen4InitClockGating(_In_ const INTEL_HW_DEVICE* Dev);
VOID Gen4GetChipsetFlush(_Out_writes_(2) ULONG* Value);
VOID Gen4RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev);

// Resets only the bitstream engine of the 4 series. The 3D engine has to be idle. Up to DISPATCH_LEVEL.
BOOLEAN Gen4ResetDecoder(_In_ const INTEL_HW_DEVICE* Dev);

// ---- Also for Gen 5, whose ring, planes and page table are those of the 4 series ----

VOID Gen4SleepMs(_In_ ULONG Milliseconds);
// Write-combined pages below 4 GB, all of them or none
PMDL Gen4AllocatePages(_In_ SIZE_T Size, _In_ ULONG Flags);
// Finds and maps the registers and the aperture
NTSTATUS Gen4MapRegisters(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo, _In_ ULONG MinSize);
NTSTATUS Gen4InitVidMmGtt(_Inout_ INTEL_HW_DEVICE* Dev);
typedef VOID (*GEN4_PROGRAM_RING)(_Inout_ INTEL_HW_DEVICE* Dev);
NTSTATUS Gen4InitRingBuffer(_Inout_ INTEL_HW_DEVICE* Dev, _In_ GEN4_PROGRAM_RING ProgramRing);
BOOLEAN Gen4MemoryBeyond(_In_ const INTEL_HW_DEVICE* Dev);
// The last part of the cleanup, when there are no more interrupts
VOID Gen4Release(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4ReadState(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_GPU_STATE* State);

// What tells Windows that work is done. Slot is a place in the status page.
#define GEN4_FENCE_WORDS 6u
struct GEN4_FENCE
{
    ULONG Words; // An even number
    VOID (*Emit)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_ ULONG Slot);
};
VOID Gen4RingEmit(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Dword);
NTSTATUS Gen4SubmitPacket(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt, _In_ ULONG FenceSlot,
                          _In_ const GEN4_FENCE* Fence);
ULONG Gen4ReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev);

static __inline bool Gen4PipeRuns(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)) & GEN3_PIPECONF_ENABLE) != 0;
}

static __inline BOOLEAN Gen4VBlankWanted(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return Dev->VSyncEnabled || P->Flip.Watch;
}

// Entries of the page table that the driver uses: those of the aperture, and of the private surfaces that may lie
// behind it. See Gen4InitVidMmGtt.
static __inline ULONG Gen4GttPages(_In_ const INTEL_HW_DEVICE* Dev)
{
    const SIZE_T End = max(Dev->ApertureSize, Dev->ShadowArea ? (SIZE_T)Dev->ShadowArea + 2 * GEN3_SHADOW_MAX : 0);
    return (ULONG)min(Dev->GttSize / sizeof(ULONG), End >> PAGE_SHIFT);
}

// Any pipe can hold the ring. It goes on when none of them does.
static __inline BOOLEAN Gen4RingHeld(_In_ const INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
        if (Dev->Pipes[i].Flip.Held) return TRUE;
    return FALSE;
}

// Flips. The interrupt handler takes this lock as well. Unhold, WatchFlips, WriteSurface, and ShowPicture need it held.
KIRQL Gen4LockFlip(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4UnlockFlip(_Inout_ INTEL_HW_DEVICE* Dev, _In_ KIRQL OldIrql);
VOID Gen4Unhold(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
VOID Gen4WriteSurface(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture);
// Keeps the interrupt on that tells what is on the screen
VOID Gen4WatchFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
// WriteSurface, and remembers when that takes effect
VOID Gen4ShowPicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture);
VOID Gen4LetGo(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
VOID Gen4ResetFlip(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ ULONG Offset);
VOID Gen4StopFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
VOID Gen4ShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible);
ULONG Gen4GetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);

NTSTATUS Gen4GttMapPages(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ PMDL Mdl, _In_ ULONG MdlPageOffset,
                         _In_ ULONG PageCount, _In_ BOOLEAN Snooped);
NTSTATUS Gen4GttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ ULONG PageCount);

#endif // _GEN4_HW_HXX_
