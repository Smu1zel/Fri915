/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_overlay.cxx

Abstract:

    Hardware overlay. The display reads its settings from a page in memory. The ring switches
    the overlay on and off, and a register makes the display read the page again.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_overlay.hxx"
#include "gen3_overlay_hw.hxx"
#include "gen3_timing.hxx"

#pragma code_seg("PAGE")

static VOID OverlaySleepMs(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

VOID Gen3OverlayInit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    PHYSICAL_ADDRESS Low, High, Boundary;
    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    Boundary.QuadPart = 0;
    ULONG* Page = (ULONG*)MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmNonCached);
    Dev->OverlayDraft = (ULONG*)ExAllocatePoolWithTag(PagedPool, GEN3_OVERLAY_WORDS * sizeof(ULONG), 'OgfI');
    if (Page == NULL || Dev->OverlayDraft == NULL)
    {
        if (Page != NULL) MmFreeContiguousMemorySpecifyCache(Page, PAGE_SIZE, MmNonCached);
        if (Dev->OverlayDraft != NULL) ExFreePoolWithTag(Dev->OverlayDraft, 'OgfI');
        Dev->OverlayDraft = NULL;
        IGFX_LOG_WARN("No memory for the overlay");
        return;
    }
    RtlZeroMemory(Page, PAGE_SIZE);

    const ULONG Phys = MmGetPhysicalAddress(Page).LowPart;
    Dev->OverlayHwAddress = Phys;
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        // G33-class hardware reads the page through the GTT, older chips directly.
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_OVERLAY_OFFSET >> PAGE_SHIFT];
        WRITE_REGISTER_ULONG(Pte, Phys | GEN3_GTT_PTE_VALID);
        (VOID)READ_REGISTER_ULONG(Pte);
        Dev->OverlayHwAddress = GEN3_GTT_OVERLAY_OFFSET;
    }
    Dev->OverlayPage = Page;
    IGFX_LOG_INFO("Overlay settings at %08X, DOVSTA=%08X", Dev->OverlayHwAddress, IntelRead32(Dev, INTEL_REG_DOVSTA));
}

VOID Gen3OverlayCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->OverlayPage == NULL) return;
    Gen3SetOverlay(Dev, NULL);
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_OVERLAY_OFFSET >> PAGE_SHIFT];
        WRITE_REGISTER_ULONG(Pte, Dev->ScratchPagePte);
        (VOID)READ_REGISTER_ULONG(Pte);
    }
    MmFreeContiguousMemorySpecifyCache(Dev->OverlayPage, PAGE_SIZE, MmNonCached);
    ExFreePoolWithTag(Dev->OverlayDraft, 'OgfI');
    Dev->OverlayPage = Dev->OverlayDraft = NULL;
}

// The display reads the page at the start of a frame. Until then nobody may write to it.
static VOID WaitForLoad(_In_ const INTEL_HW_DEVICE* Dev)
{
    const ULONGLONG End = KeQueryInterruptTime() + 50 * 10000ULL; // Two frames even at 50 Hz
    while (!(IntelRead32(Dev, INTEL_REG_DOVSTA) & GEN3_DOVSTA_LOADED) && KeQueryInterruptTime() < End) OverlaySleepMs(1);
}

static VOID LoadPage(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Now)
{
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
    if (!Now) return;
    IntelWrite32(Dev, INTEL_REG_OVADD, Dev->OverlayHwAddress | GEN3_OVERLAY_LOAD_FILTER);
    IntelPostingRead32(Dev, INTEL_REG_OVADD);
}

// With OverlayMutex held
static VOID StopOverlay(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Dev->OverlayOn) return;
    // First without a picture, then completely. Each step takes effect at a new frame.
    WaitForLoad(Dev);
    Dev->OverlayPage[GEN3_OVERLAY_COMMAND] = 0;
    LoadPage(Dev, FALSE);
    const ULONG Address = Dev->OverlayHwAddress | GEN3_OVERLAY_LOAD_FILTER;
    const ULONG Packet[] = { GEN3_MI_OVERLAY_CONTINUE, Address, GEN3_MI_WAIT_FOR_OVERLAY,
                             GEN3_MI_OVERLAY_OFF, Address, GEN3_MI_WAIT_FOR_OVERLAY };
    if (!Gen3SwitchOverlay(Dev, Packet, RTL_NUMBER_OF(Packet))) IGFX_LOG_WARN("The overlay did not stop");
    Dev->OverlayOn = FALSE;
}

static VOID ShowOverlay(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (Dev->OverlayPage == NULL) return;
    const INTEL_PIPE* P = &Dev->Pipes[Dev->Overlay.Pipe];
    if (Dev->OverlayPipe != P->Index) StopOverlay(Dev); // There is only one
    // The chip cannot do it while the pipe sends pixels in pairs. An interlaced picture would need other
    // settings for each field.
    const ULONG Pipe = Dev->Powered ? IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)) : 0;
    const BOOLEAN Possible = Dev->OverlayWanted && P->OverlayAllowed && (Pipe & GEN3_PIPECONF_ENABLE) &&
                             !(Pipe & (GEN3_PIPECONF_DOUBLE_WIDE | GEN3_PIPECONF_INTERLACE_MASK));
    GEN3_OVERLAY_SCREEN Screen = { P->ScreenWidth, P->ScreenHeight, 0, P->PipeB, P->ScanBits == 16 && !P->Scaled };
    if (Possible && (P->Ports & INTEL_PORT_PANEL) && P->HActive > 1024 && (IntelRead32(Dev, INTEL_REG_PFIT_CONTROL) & (1u << 31)))
        Screen.Ratio = IntelRead32(Dev, INTEL_REG_PFIT_RATIOS) >> 20;
    const INTEL_OVERLAY& o = Dev->Overlay;
    RECT Dst = o.Dst;
    if (P->Scaled)
    {
        Dst.left = Gen3PlacePoint(Dst.left, P->HActive, P->PlaceWidth, P->PlaceX);
        Dst.right = Gen3PlacePoint(Dst.right, P->HActive, P->PlaceWidth, P->PlaceX);
        Dst.top = Gen3PlacePoint(Dst.top, P->VActive, P->PlaceHeight, P->PlaceY);
        Dst.bottom = Gen3PlacePoint(Dst.bottom, P->VActive, P->PlaceHeight, P->PlaceY);
    }
    if (!Possible || !Gen3OverlayBuild(o.Info, o.Src, Dst, o.Offset, Screen, Dev->OverlayDraft))
    {
        StopOverlay(Dev);
        return;
    }

    if (!Dev->OverlayOn)
    {
        for (ULONG i = 0; i < GEN3_OVERLAY_WORDS; ++i) Dev->OverlayPage[i] = i == GEN3_OVERLAY_COMMAND ? 0 : Dev->OverlayDraft[i];
        LoadPage(Dev, FALSE);
        const ULONG Packet[] = { GEN3_MI_OVERLAY_ON, Dev->OverlayHwAddress | GEN3_OVERLAY_LOAD_FILTER,
                                 GEN3_MI_WAIT_FOR_OVERLAY, GEN3_MI_NOOP };
        Gen3StopSelfRefresh(Dev); // The FIFO is only for one plane then.
        Dev->OverlayOn = TRUE;
        Dev->OverlayPipe = P->Index;
        if (!Gen3SwitchOverlay(Dev, Packet, RTL_NUMBER_OF(Packet)))
        {
            // Too much work before it. The picture appears at the next change.
            IGFX_LOG_WARN("The overlay did not start, DOVSTA=%08X", IntelRead32(Dev, INTEL_REG_DOVSTA));
            Dev->OverlayOn = !Dev->SubmissionStopped;
            return;
        }
        IGFX_LOG_INFO("Overlay on: format %lu, %ldx%ld at %ld,%ld", o.Info.Format, o.Dst.right - o.Dst.left,
                      o.Dst.bottom - o.Dst.top, o.Dst.left, o.Dst.top);
    }
    WaitForLoad(Dev);
    if (IntelRead32(Dev, INTEL_REG_DOVSTA) & GEN3_DOVSTA_UNDERRUN && !Dev->OverlayUnderruns++)
        IGFX_LOG_WARN("The overlay gets its data too late");
    static const UCHAR Linear[] = { 0xC0, 0x80, 0x40, 0x20, 0x10, 0x08 };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Linear); ++i) IntelWrite32(Dev, INTEL_REG_OGAMC5 + 4 * i, Linear[i] * 0x010101u);
    RtlCopyMemory(Dev->OverlayPage, Dev->OverlayDraft, GEN3_OVERLAY_WORDS * sizeof(ULONG));
    LoadPage(Dev, TRUE);
    WaitForLoad(Dev); // Until then the display shows the surface that the program draws into next.
}

NTSTATUS Gen3SetOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay)
{
    PAGED_CODE();

    if (Dev->OverlayPage == NULL || (Overlay != NULL && Overlay->Pipe >= Dev->PipeCount)) return STATUS_NOT_SUPPORTED;
    ExAcquireFastMutex(&Dev->OverlayMutex);
    Dev->OverlayWanted = Overlay != NULL;
    if (Overlay != NULL) Dev->Overlay = *Overlay;
    ShowOverlay(Dev);
    ExReleaseFastMutex(&Dev->OverlayMutex);
    return Overlay != NULL && Dev->Powered && (IntelRead32(Dev, Gen3PipeReg(&Dev->Pipes[Overlay->Pipe], INTEL_REG_PIPEACONF)) &
                                                (GEN3_PIPECONF_DOUBLE_WIDE | GEN3_PIPECONF_INTERLACE_MASK)) ?
           STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
}

VOID Gen3OverlayAllow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Allowed)
{
    PAGED_CODE();

    if (Dev->OverlayPage == NULL) return;
    ExAcquireFastMutex(&Dev->OverlayMutex);
    if (P->OverlayAllowed != Allowed)
    {
        P->OverlayAllowed = Allowed;
        if (Dev->Overlay.Pipe == P->Index) ShowOverlay(Dev);
    }
    ExReleaseFastMutex(&Dev->OverlayMutex);
}

VOID Gen3OverlayLost(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ExAcquireFastMutex(&Dev->OverlayMutex);
    Dev->OverlayOn = FALSE;
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].OverlayAllowed = FALSE;
    ExReleaseFastMutex(&Dev->OverlayMutex);
}
