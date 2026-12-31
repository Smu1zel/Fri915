/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_decoder.cxx

Abstract:

    The ring of the bitstream engine of the 4 series. See gen4_decoder.hxx for how it works together with the
    main ring.

Environment:

    Kernel mode only

Notes:

    The registers follow the G45 programmer's reference manual, volume 1a. The order in which the ring starts,
    and the bit of the interrupt, are those of intel_ringbuffer.c in Linux 2.6.39. Volume 2, part 2 of the manual of
    February 2010 (IHD-OS-022810-R1V2PT2) asks for a timer that finds out when damaged data has stopped the engine.

--*/

#include "bdd.hxx"
#include "gen4_hw.hxx"
#include "gen4_decoder.hxx"
#include "igfx_shared.h"

// One page with the status of the engine, and one with the ring. Both lie behind the main ring.
#define DECODER_STATUS GEN4_GTT_DECODER_OFFSET
#define DECODER_RING (GEN4_GTT_DECODER_OFFSET + PAGE_SIZE)
#define DECODER_BYTES (2u * PAGE_SIZE)
#define DECODER_DONE 0x40u // In the status page: the number of the last stream that is done

// All streams take the same space, so none of them ever crosses the end of the ring.
#define DECODER_WORDS 16u
static_assert(INTEL_DECODER_STREAMS * DECODER_WORDS * sizeof(ULONG) < PAGE_SIZE, "The ring of the decoder never fills up");
static_assert(DECODER_RING + PAGE_SIZE <= GEN3_GTT_CURSOR_OFFSET, "GTT layout below the VidMm segment");

// How often the timer looks, and how often the engine may stay at the same place. It reads the largest slice that a
// program can hand over in less than that, and Windows would reset the whole chip after two seconds.
#define DECODER_WATCH_MS 100
#define DECODER_PATIENCE 4u

static KDEFERRED_ROUTINE Watch;

// Starts the engine at the beginning of its ring, up to the tail. It has to be off.
static VOID StartEngine(_In_ const INTEL_HW_DEVICE* Dev)
{
    IntelWrite32(Dev, GEN4_REG_DECODER_HEAD, 0);
    IntelWrite32(Dev, GEN4_REG_DECODER_TAIL, 0);
    IntelWrite32(Dev, GEN4_REG_DECODER_HWS_PGA, DECODER_STATUS);
    IntelPostingRead32(Dev, GEN4_REG_DECODER_HWS_PGA);
    IntelWrite32(Dev, GEN4_REG_DECODER_START, DECODER_RING);
    if (IntelRead32(Dev, GEN4_REG_DECODER_HEAD) & GEN3_RING_HEAD_ADDR_MASK) IntelWrite32(Dev, GEN4_REG_DECODER_HEAD, 0);
    IntelWrite32(Dev, GEN4_REG_DECODER_CTL, GEN3_RING_VALID); // One page
    IntelPostingRead32(Dev, GEN4_REG_DECODER_CTL);
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
    IntelWrite32(Dev, GEN4_REG_DECODER_TAIL, Dev->Decoder.Tail);
}

// The timer only starts again while Watched is set, and the flag changes only under this lock. Code that holds a spin lock
// must not be paged.
static VOID StopWatching(_Inout_ INTEL_HW_DEVICE* Dev)
{
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    Dev->Decoder.Watched = FALSE;
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
}

#pragma code_seg("PAGE")

VOID Gen4DecoderInit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    RtlZeroMemory(&Dev->Decoder, sizeof(Dev->Decoder));
    if (!IntelIs4Series(Dev)) return;
    PHYSICAL_ADDRESS Low, High, Boundary;
    Low.QuadPart = Boundary.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    volatile ULONG* Memory = (volatile ULONG*)MmAllocateContiguousMemorySpecifyCache(DECODER_BYTES, Low, High, Boundary, MmNonCached);
    if (Memory == NULL)
    {
        IGFX_LOG_WARN("No memory for the ring of the bitstream engine. No H.264 and VC-1");
        return;
    }
    RtlZeroMemory((PVOID)Memory, DECODER_BYTES);
    volatile ULONG* Entries = &Dev->GttBase[GEN4_GTT_DECODER_OFFSET >> PAGE_SHIFT];
    for (ULONG i = 0; i < DECODER_BYTES >> PAGE_SHIFT; ++i)
    {
        const PHYSICAL_ADDRESS Page = MmGetPhysicalAddress((PUCHAR)Memory + i * PAGE_SIZE);
        WRITE_REGISTER_ULONG(&Entries[i], Gen3PteAddress(Page.QuadPart) | GEN3_GTT_PTE_VALID);
    }
    (VOID)READ_REGISTER_ULONG(&Entries[0]);
    KeInitializeTimer(&Dev->Decoder.Timer);
    KeInitializeDpc(&Dev->Decoder.Dpc, Watch, Dev);
    Dev->Decoder.Memory = Memory;
}

VOID Gen4DecoderCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->Decoder.Memory == NULL) return;
    Gen4DecoderOff(Dev);
    Gen4SleepMs(10);
    volatile ULONG* Entries = &Dev->GttBase[GEN4_GTT_DECODER_OFFSET >> PAGE_SHIFT];
    for (ULONG i = 0; i < DECODER_BYTES >> PAGE_SHIFT; ++i) WRITE_REGISTER_ULONG(&Entries[i], Dev->ScratchPagePte);
    (VOID)READ_REGISTER_ULONG(&Entries[0]);
    MmFreeContiguousMemorySpecifyCache((PVOID)Dev->Decoder.Memory, DECODER_BYTES, MmNonCached);
    Dev->Decoder.Memory = NULL;
}

VOID Gen4DecoderOff(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->Decoder.Memory == NULL) return;
    StopWatching(Dev);
    KeCancelTimer(&Dev->Decoder.Timer);
    KeFlushQueuedDpcs();
    IntelWrite32(Dev, GEN4_REG_DECODER_CTL, 0);
    IntelPostingRead32(Dev, GEN4_REG_DECODER_CTL);
}

VOID Gen4DecoderOn(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    INTEL_DECODER& d = Dev->Decoder;
    if (d.Memory == NULL) return;
    Gen4DecoderOff(Dev);
    // What it still had to do is lost. Its number counts as done, and the next one must be a new one.
    d.Tail = d.First = d.Count = 0;
    d.Memory[DECODER_DONE] = d.Sequence;
    StartEngine(Dev);
}

#pragma code_seg(push)
#pragma code_seg()

BOOLEAN Gen4DecoderHasRoom(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->Decoder.Memory != NULL && Dev->Decoder.Count < INTEL_DECODER_STREAMS;
}

// Writes a stream behind the others. The engine does not know of it until its tail changes.
static VOID Emit(_Inout_ INTEL_DECODER& d, _In_ const INTEL_DECODER_WAIT& Wait)
{
    const ULONG Part = Wait.Repaired ? 0 : IGFX_EXEC_BITSTREAM_START * sizeof(ULONG);
    const ULONG Words[DECODER_WORDS] =
    {
        GEN3_MI_BATCH_BUFFER_START | GEN4_MI_BATCH_NON_SECURE, Wait.Address + Part,
        GEN3_MI_FLUSH, GEN3_MI_NOOP, // Until everything that it wrote is in memory
        GEN3_MI_STORE_DWORD_INDEX, DECODER_DONE << GEN3_MI_STORE_DWORD_INDEX_SHIFT, Wait.Sequence, GEN3_MI_NOOP,
        GEN3_MI_USER_INTERRUPT, GEN3_MI_NOOP
    }; // The rest are more GEN3_MI_NOOP
    static_assert(GEN3_MI_NOOP == 0, "Zeros do nothing");
    for (ULONG i = 0; i < DECODER_WORDS; ++i) d.Memory[(PAGE_SIZE + d.Tail) / sizeof(ULONG) + i] = Words[i];
    d.Tail = (d.Tail + sizeof(Words)) & (PAGE_SIZE - 1);
}

VOID Gen4DecoderStart(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Address, _In_ ULONG Place)
{
    INTEL_DECODER& d = Dev->Decoder;
    INTEL_DECODER_WAIT& Wait = d.Waits[(d.First + d.Count++) % INTEL_DECODER_STREAMS];
    Wait.Sequence = ++d.Sequence;
    Wait.Place = Place;
    Wait.Address = Address;
    Wait.Repaired = FALSE;
    Emit(d, Wait);
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
    IntelWrite32(Dev, GEN4_REG_DECODER_TAIL, d.Tail);
}

BOOLEAN Gen4DecoderHolds(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Place)
{
    INTEL_DECODER& d = Dev->Decoder;
    *Place = 0;
    if (d.Count == 0) return FALSE;
    const ULONG Done = d.Memory[DECODER_DONE];
    for (; d.Count != 0 && (LONG)(Done - d.Waits[d.First].Sequence) >= 0; --d.Count) d.First = (d.First + 1) % INTEL_DECODER_STREAMS;
    if (d.Count == 0) return FALSE;
    *Place = d.Waits[d.First].Place;
    return TRUE;
}

static VOID SetTimer(_Inout_ INTEL_DECODER& d)
{
    LARGE_INTEGER Due;
    Due.QuadPart = -10000LL * DECODER_WATCH_MS;
    KeSetTimer(&d.Timer, Due, &d.Dpc);
}

VOID Gen4DecoderWatch(_Inout_ INTEL_HW_DEVICE* Dev)
{
    INTEL_DECODER& d = Dev->Decoder;
    if (d.Watched) return;
    d.Watched = TRUE;
    d.Still = 0;
    SetTimer(d);
}

// The engine has stopped in the first stream of the queue. Runs the part of it that has no slices, and then the others
// once more, which the engine has not begun. With RingLock held. The main ring stands still meanwhile.
static VOID Repair(_Inout_ INTEL_HW_DEVICE* Dev)
{
    INTEL_DECODER& d = Dev->Decoder;
    IGFX_LOG_WARN("The bitstream engine has stopped: ACTHD=%08X IPEHR=%08X, %lu streams", d.SeenAddress,
                  IntelRead32(Dev, GEN4_REG_DECODER_IPEHR), d.Count);
    IntelWrite32(Dev, GEN4_REG_DECODER_CTL, 0);
    IntelPostingRead32(Dev, GEN4_REG_DECODER_CTL);
    // It may have finished just now. The next picture has to keep its slices then. If the reset fails, Windows resets the
    // whole chip after a while, and there is no second attempt here.
    ULONG Place;
    KIRQL OldIrql = Gen4LockFlip(Dev);
    if (Gen4DecoderHolds(Dev, &Place) && d.Waits[d.First].Sequence == d.SeenSequence) d.Waits[d.First].Repaired = TRUE;
    Gen4UnlockFlip(Dev, OldIrql);
    const BOOLEAN Ok = Gen4ResetDecoder(Dev);

    OldIrql = Gen4LockFlip(Dev);
    if (Ok)
    {
        d.Tail = 0;
        for (ULONG i = 0; i < d.Count; ++i) Emit(d, d.Waits[(d.First + i) % INTEL_DECODER_STREAMS]);
        KeMemoryBarrier();
        StartEngine(Dev);
    }
    Gen4UnlockFlip(Dev, OldIrql);
    if (!Ok) IGFX_LOG_ERR("The bitstream engine did not come out of the reset");
}

_Use_decl_annotations_ static VOID Watch(PKDPC Dpc, PVOID Context, PVOID Argument1, PVOID Argument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    INTEL_HW_DEVICE* Dev = (INTEL_HW_DEVICE*)Context;
    INTEL_DECODER& d = Dev->Decoder;
    KeAcquireSpinLockAtDpcLevel(&Dev->RingLock);
    if (d.Watched)
    {
        ULONG Place;
        const KIRQL OldIrql = Gen4LockFlip(Dev);
        d.Watched = Gen4DecoderHolds(Dev, &Place);
        const INTEL_DECODER_WAIT Wait = d.Waits[d.First];
        Gen4StartRing(Dev);
        // A reset might disturb the 3D engine. It has to be idle, with nothing left to do but what waits for this engine.
        const bool Idle = Place == Dev->RingStarted && (IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK) == Place;
        Gen4UnlockFlip(Dev, OldIrql);
        if (d.Watched)
        {
            const ULONG Address = IntelRead32(Dev, GEN4_REG_DECODER_ACTHD);
            d.Still = Idle && Wait.Sequence == d.SeenSequence && Address == d.SeenAddress ? d.Still + 1 : 0;
            d.SeenSequence = Wait.Sequence;
            d.SeenAddress = Address;
            if (d.Still >= DECODER_PATIENCE && !Wait.Repaired) Repair(Dev);
            SetTimer(d);
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Dev->RingLock);
}

#pragma code_seg(pop)
