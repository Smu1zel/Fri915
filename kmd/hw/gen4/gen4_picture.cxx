/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_picture.cxx

Abstract:

    Private surfaces that fast fullscreen programs are shown from, and the copies into them. The decisions are made in
    gen3/gen3_flip.hxx. This file only carries them out. Gen 3 has its own version, because its blitter cannot read
    tiles and because it also scales pictures this way.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen4_hw.hxx"
#include "gen4_picture.hxx"
#include "../gen3/gen3_blt.hxx"

#pragma code_seg(push)
#pragma code_seg()
// Non-paged, because these run in the DPC, in the interrupt handler, or with a lock held

VOID Gen4DropCopies(_Inout_ INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].Flip.Copy.Offset = 0;
    if (Dev->HwsCpuBase != NULL) Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] = Dev->CopySequence;
}

VOID Gen4ShowCopies(_Inout_ INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        if (!P->Flip.Copy.Offset || !Gen3CopyDone(Dev, P)) continue;
        const GEN3_PICTURE Picture = P->Flip.Copy;
        P->Flip.Copy.Offset = 0;
        Gen4ShowPicture(Dev, P, Picture);
        if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
    }
}

static VOID Gen4StartShadow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    P->Flip.Shadow[0] = Dev->ShadowArea;
    P->Flip.Shadow[1] = Dev->ShadowArea + Dev->ShadowSize;
    P->Flip.ShadowWanted = FALSE;
    Gen4UnlockFlip(Dev, OldIrql);
}

// From now on the surfaces of Windows are shown directly.
static VOID Gen4StopShadow(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
    GEN3_FLIP& f = P->Flip;
    Gen4WatchFlips(Dev, P);
    f.Watch = max(f.Watch, 10u);
    f.Shadow[0] = f.Shadow[1] = f.Fast = 0;
    f.CopyWanted = f.ShadowWanted = FALSE;
    f.Copy.Offset = 0;
    if (f.Primary.Offset != f.Front.Offset) Gen4ShowPicture(Dev, P, f.Front);
    if (Gen3FlipCanRelease(f)) Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);
}

static BOOLEAN Gen4ShadowBusy(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    const INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
    const BOOLEAN Busy = !Gen3CopyDone(Dev, P) ||
        (Gen4PipeRuns(Dev, P) &&
         (Gen3OnDisplay(P->Flip, Dev->ShadowArea) || Gen3OnDisplay(P->Flip, Dev->ShadowArea + Dev->ShadowSize)));
    Gen4UnlockFlip(Dev, OldIrql);
    return Busy;
}

// With RingLock held. Copies the front picture to a private surface if that is wanted. Its fence
// tells the interrupt handler to show the copy. Restore: bring the front surface itself up to date.
static VOID Gen4EmitCopy(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Restore)
{
    GEN3_FLIP& f = P->Flip;
    if (!f.CopyWanted && !Restore) return;

    ULONG Packet[GEN4_PICTURE_WORDS + 8];
    const ULONG Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
    const ULONG Pad = Gen3WrapBytes(Dev->RingTail, sizeof(Packet));
    if (Head >= GEN3_RING_SIZE || Gen3FreeBytes(Head, Dev->RingTail) < sizeof(Packet) + Pad) return;

    KIRQL FlipIrql = Gen4LockFlip(Dev);
    // The other pipe may hold the ring. A copy would wait for that, and nobody expects it to.
    if (Restore && !f.Held && Gen3FlipTwin(f, f.Front.Surface))
        for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4Unhold(Dev, &Dev->Pipes[i]);
    const BOOLEAN Go = !Gen4RingHeld(Dev) && (Restore ? Gen3FlipRestore(f) : Gen3FlipCopy(f));
    const ULONG To = f.CopyTo;
    const GEN3_TWIN From = f.CopyFrom;
    const ULONG Sequence = Go ? ++Dev->CopySequence : 0;
    if (Go) P->CopySequence = Sequence;
    Gen4UnlockFlip(Dev, FlipIrql);
    if (!Go) return;

    Gen4EncodePicture(To, P->ScanPitch, From.Source, From.Layout, P->HActive, P->VActive, P->ScanBits == 16, Packet);
    ULONG* Next = Packet + GEN4_PICTURE_WORDS;
    *Next++ = GEN3_MI_FLUSH;
    *Next++ = GEN3_MI_NOOP;
    *Next++ = GEN3_MI_STORE_DWORD_INDEX;
    *Next++ = GEN3_HWS_COPY_INDEX << GEN3_MI_STORE_DWORD_INDEX_SHIFT;
    *Next++ = Sequence;
    *Next++ = GEN3_MI_NOOP;
    *Next++ = GEN3_MI_USER_INTERRUPT;
    *Next++ = GEN3_MI_NOOP;
    for (ULONG i = 0; i < Pad; i += 4) Gen4RingEmit(Dev, GEN3_MI_NOOP);
    for (ULONG i = 0; i < RTL_NUMBER_OF(Packet); ++i) Gen4RingEmit(Dev, Packet[i]);
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);

    FlipIrql = Gen4LockFlip(Dev);
    Dev->RingReady = Dev->RingTail;
    Gen4StartRing(Dev);
    Dev->Copies++;
    Gen4UnlockFlip(Dev, FlipIrql);
}

VOID Gen4EmitCopies(_Inout_ INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4EmitCopy(Dev, &Dev->Pipes[i], FALSE);
}

VOID Gen4CopyPicture(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Dev->RingInitialized) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    if (!Dev->SubmissionStopped && Dev->Powered) Gen4EmitCopies(Dev);
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
}

// The front surface may have an old picture, see GEN3_TWIN. Copy the right one to it and
// wait for that and any other copy. Not for longer than a few frames.
static VOID Gen4RestoreFront(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Dev->RingInitialized) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    if (!Dev->SubmissionStopped && Dev->Powered)
        for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4EmitCopy(Dev, &Dev->Pipes[i], TRUE);
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
    LARGE_INTEGER Millisecond;
    Millisecond.QuadPart = -10000;
    for (ULONG Waited = 0; Waited < 100 && Dev->Powered && !Dev->SubmissionStopped &&
                           Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] != Dev->CopySequence; ++Waited)
        KeDelayExecutionThread(KernelMode, FALSE, &Millisecond);
}

VOID Gen4ForgetPictures(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Offset, _In_ ULONG Bytes, _In_ BOOLEAN Restore)
{
    BOOLEAN Wait = FALSE;
    KIRQL OldIrql = Gen4LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        GEN3_FLIP& f = Dev->Pipes[i].Flip;
        const GEN3_TWIN* Front = Gen3FlipTwin(f, f.Front.Surface);
        const BOOLEAN Needed = Front && Front->Source - Offset < Bytes && Front->Surface - Offset >= Bytes && !Gen3FlipLost(f);
        const BOOLEAN Busy = Dev->HwsCpuBase && !Gen3CopyDone(Dev, &Dev->Pipes[i]) &&
                             (f.CopyFrom.Source - Offset < Bytes || f.CopyTo - Offset < Bytes);
        if (Needed || Busy) Wait = TRUE;
    }
    Gen4UnlockFlip(Dev, OldIrql);
    if (Restore && Wait && KeGetCurrentIrql() < DISPATCH_LEVEL) Gen4RestoreFront(Dev);

    OldIrql = Gen4LockFlip(Dev);
    for (ULONG p = 0; p < Dev->PipeCount; ++p)
        for (ULONG i = 0; i < GEN3_FLIP_TWINS; ++i)
        {
            GEN3_TWIN& t = Dev->Pipes[p].Flip.Twins[i];
            if (t.Source - Offset < Bytes) t.Source = 0;
            if (t.Surface - Offset < Bytes) t.Surface = 0;
        }
    Gen4UnlockFlip(Dev, OldIrql);
}

#pragma code_seg(pop)
#pragma code_seg("PAGE")

VOID Gen4ReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet) return;
    ExAcquireFastMutex(&Dev->ShadowMutex);
    const ULONG Size = (ULONG)ROUND_TO_PAGES(P->ScanPitch * P->VActive);
    if (Dev->ShadowArea && !Dev->ShadowSize && !Dev->ShadowFailed && Dev->Powered && Size)
    {
        PMDL Mdl = Size > GEN3_SHADOW_MAX ? NULL : Gen4AllocatePages(2 * Size, MM_DONT_ZERO_ALLOCATION);
        if (Mdl != NULL)
        {
            Gen4GttMapPages(Dev, Dev->ShadowArea, Mdl, 0, (2 * Size) >> PAGE_SHIFT, FALSE);
            Dev->ShadowMdl = Mdl;
            Dev->ShadowSize = Size;
            Dev->ShadowPipe = Pipe;
            Gen4StartShadow(Dev, P);
        }
        else
        {
            Dev->ShadowFailed = TRUE;
        }
        IGFX_LOG_INFO("Private surfaces of 2 x %lu KB for fast flips: %s", Size / 1024, Mdl ? "ready" : "none");
    }
    ExReleaseFastMutex(&Dev->ShadowMutex);
}

VOID Gen4ReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ExAcquireFastMutex(&Dev->ShadowMutex);
    if (Dev->ShadowSize && Dev->Powered)
    {
        Gen4RestoreFront(Dev);
        Gen4StopShadow(Dev);
        ULONG Waited = 0;
        while (Gen4ShadowBusy(Dev) && Waited < 100)
        {
            Gen4SleepMs(1);
            ++Waited;
        }
        if (Waited < 100)
        {
            IGFX_LOG_INFO("Private surfaces released, %lu copies and %lu waits so far", Dev->Copies, Dev->RingHolds);
            Gen4GttUnmapPages(Dev, Dev->ShadowArea, (2 * Dev->ShadowSize) >> PAGE_SHIFT);
            MmFreePagesFromMdl(Dev->ShadowMdl);
            ExFreePool(Dev->ShadowMdl);
            Dev->ShadowMdl = NULL;
            Dev->ShadowSize = 0;
        }
        else
        {
            IGFX_LOG_WARN("The private surfaces are still in use");
            INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
            if (Dev->ShadowSize >= ROUND_TO_PAGES(P->ScanPitch * P->VActive)) Gen4StartShadow(Dev, P);
        }
    }
    ExReleaseFastMutex(&Dev->ShadowMutex);
}
