/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_hw.cxx

Abstract:

    Intel Gen 3 (GMA 900 / 915G / 945G / G33 / Pineview) hardware backend.
    Handles PCI BAR discovery, MMIO/GTT mapping, VidMm GTT aperture paging,
    DPLL calculation, and Pipe A analog CRT modesetting.

Environment:

    Kernel mode only

Notes:

    Display modesetting sequences (DPLL latching, VGA blanking, core clock
    detection, and memory self-refresh) follow intel_display.c of Linux
    2.6.39, which has this license:

    Copyright (c) 2006-2007 Intel Corporation

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the next
    paragraph) shall be included in all copies or substantial portions of the
    Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Authors:
       Eric Anholt <eric@anholt.net>

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_blt.hxx"
#include "gen3_sdvo.hxx"
#include "gen3_tv.hxx"
#include "gen3_panel.hxx"
#include "gen3_timing.hxx"
#include "gen3_cursor.hxx"
#include "gen3_overlay_hw.hxx"
#include "gen3_gamma.hxx"
#include "gen3_dimming.hxx"
#include "gen3_power.hxx"
#include "intel_render.hxx"
#include "gen3_smoke.hxx"
#include "gen3_video.hxx"
#if DBG
#define GEN3_BACKING_SIZE (GEN3_RING_SIZE + PAGE_SIZE + sizeof(IGFX_SMOKE::Pixels))
#else
#define GEN3_BACKING_SIZE GEN3_RING_SIZE
#endif

static_assert(GEN3_GTT_RING_OFFSET + GEN3_BACKING_SIZE <= GEN3_GTT_CURSOR_OFFSET &&
              GEN3_GTT_CURSOR_OFFSET + GEN3_CURSOR_SIZE <= GEN3_GTT_HWS_OFFSET, "GTT layout below the VidMm segment");

static NTSTATUS Gen3GttMapPages(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ PMDL Mdl,
                                _In_ ULONG MdlPageOffset, _In_ ULONG PageCount, _In_ BOOLEAN Snooped);
static NTSTATUS Gen3GttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ ULONG PageCount);
static VOID Gen3ResetFlip(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ ULONG Offset);
static VOID Gen3DropCopy(_Inout_ INTEL_HW_DEVICE* Dev);
static VOID Gen3StartShadow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
static VOID Gen3ScaleFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN On);
static VOID Gen3StopShadow(_Inout_ INTEL_HW_DEVICE* Dev);
static VOID Gen3RestoreFront(_Inout_ INTEL_HW_DEVICE* Dev);
static VOID Gen3ForgetPictures(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Offset, _In_ ULONG Bytes, _In_ BOOLEAN Restore);
static BOOLEAN Gen3ShadowBusy(_Inout_ INTEL_HW_DEVICE* Dev);
static VOID Gen3LetGo(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
static VOID Gen3StopFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P);
static VOID Gen3ReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev);
#pragma code_seg("PAGE")

static __inline ULONG Gen3ShadowStart(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ShadowArea + 2 * Dev->ScaleSize;
}

static VOID Gen3SleepMs(_In_ ULONG Milliseconds)
{
    PAGED_CODE();

    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static NTSTATUS Gen3InitVidMmGtt(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Dev->ScratchPageMdl = NULL;
    Dev->ScratchPagePte = 0;
    Dev->VidMmApertureOffset = 0;
    Dev->VidMmApertureSize = 0;

    if ((Dev->GttBase == NULL) || (Dev->AperturePhys.QuadPart == 0) || (Dev->ApertureSize <= GEN3_GTT_VIDMM_BASE))
    {
        IGFX_LOG_ERR("Gen3InitVidMmGtt: GTT or Aperture not available for VidMm segment");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    ULONG MaxGttBytes = (ULONG)(Dev->GttSize / sizeof(ULONG)) * PAGE_SIZE;
    ULONG UsableAperture = (ULONG)min(Dev->ApertureSize, (SIZE_T)MaxGttBytes);
    if (UsableAperture <= GEN3_GTT_VIDMM_BASE)
    {
        IGFX_LOG_ERR("Gen3InitVidMmGtt: Usable aperture 0x%X too small", UsableAperture);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    // Allocate a single 4 KB scratch page below 4 GB for unmapped GTT entries. Windows zeroes it.
    PHYSICAL_ADDRESS LowAddr;
    PHYSICAL_ADDRESS HighAddr;
    PHYSICAL_ADDRESS SkipBytes;
    LowAddr.QuadPart = 0;
    HighAddr.QuadPart = 0xFFFFFFFFULL;
    SkipBytes.QuadPart = 0;

    PMDL Mdl = MmAllocatePagesForMdlEx(LowAddr,
                                       HighAddr,
                                       SkipBytes,
                                       PAGE_SIZE,
                                       MmWriteCombined,
                                       MM_ALLOCATE_FULLY_REQUIRED);
    if (Mdl == NULL)
    {
        IGFX_LOG_ERR("Gen3InitVidMmGtt: Failed to allocate 4 KB GTT scratch page");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Mdl);
    Dev->ScratchPageMdl = Mdl;
    Dev->ScratchPagePte = ((ULONG)(PfnArray[0] << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID;

    Dev->VidMmApertureOffset = GEN3_GTT_VIDMM_BASE;
    Dev->VidMmApertureSize   = UsableAperture - GEN3_GTT_VIDMM_BASE;

    // Initialize the VidMm GTT window to point to the zeroed scratch page
    ULONG StartPage = Dev->VidMmApertureOffset >> PAGE_SHIFT;
    ULONG NumPages  = Dev->VidMmApertureSize >> PAGE_SHIFT;

    // The end of a large aperture is for the private surfaces, see Gen3ReserveShadow.
    if (UsableAperture >= 256 * 1024 * 1024)
    {
        Dev->VidMmApertureSize -= 2 * GEN3_SHADOW_MAX;
        Dev->ShadowArea = Dev->VidMmApertureOffset + Dev->VidMmApertureSize;
    }
    for (ULONG i = 0; i < NumPages; ++i)
    {
        WRITE_REGISTER_ULONG(&Dev->GttBase[StartPage + i], Dev->ScratchPagePte);
    }
    (VOID)READ_REGISTER_ULONG(&Dev->GttBase[StartPage + NumPages - 1]);

    IGFX_LOG_INFO("Gen3: VidMm Aperture Segment ready: Offset=0x%08X Size=%u MB (ScratchPTE=0x%08X)",
                  Dev->VidMmApertureOffset,
                  Dev->VidMmApertureSize / (1024 * 1024),
                  Dev->ScratchPagePte);

    return STATUS_SUCCESS;
}

static NTSTATUS Gen3InitRingBuffer(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Dev->RingInitialized = FALSE;
    Dev->RingMdl = NULL;
    Dev->RingCpuBase = NULL;
    Dev->HwsCpuBase = NULL;
    Dev->RingTail = 0;
    KeInitializeSpinLock(&Dev->RingLock);
    Dev->SubmissionStopped = FALSE;
    Dev->IrqCount = 0;
    Dev->ReportedFence = Dev->ReportedPreempt = Dev->SubmittedFence = 0;

    if ((Dev->MmioBase == NULL) || (Dev->GttBase == NULL) || (Dev->AperturePhys.QuadPart == 0))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    // 1. Allocate 4 KB non-cached Hardware Status Page (HWS_PGA) below 4 GB
    PHYSICAL_ADDRESS LowAddr;
    PHYSICAL_ADDRESS HighAddr;
    PHYSICAL_ADDRESS BoundaryAddr;
    LowAddr.QuadPart = 0;
    HighAddr.QuadPart = 0xFFFFFFFFULL;
    BoundaryAddr.QuadPart = 0;

    Dev->HwsCpuBase = (volatile ULONG*)MmAllocateContiguousMemorySpecifyCache(
        PAGE_SIZE, LowAddr, HighAddr, BoundaryAddr, MmNonCached);
    if (Dev->HwsCpuBase == NULL)
    {
        IGFX_LOG_ERR("Gen3InitRingBuffer: Failed to allocate 4 KB HWS_PGA page");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory((PVOID)Dev->HwsCpuBase, PAGE_SIZE);
    Dev->HwsPhys = MmGetPhysicalAddress((PVOID)Dev->HwsCpuBase);
    Dev->HwsHwAddress = Dev->HwsPhys.LowPart;
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        // G33-class hardware fetches the status page through the GTT.
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT];
        WRITE_REGISTER_ULONG(Pte, Dev->HwsPhys.LowPart | GEN3_GTT_PTE_VALID);
        (VOID)READ_REGISTER_ULONG(Pte);
        Dev->HwsHwAddress = GEN3_GTT_HWS_OFFSET;
    }

    // 2. Allocate 64 KB PRB0 ringbuffer pages below 4 GB and map into BAR 3 GTT at +8 MB
    PHYSICAL_ADDRESS SkipBytes;
    SkipBytes.QuadPart = 0;
    Dev->RingMdl = MmAllocatePagesForMdlEx(LowAddr,
                                           HighAddr,
                                           SkipBytes,
                                           GEN3_BACKING_SIZE,
                                           MmWriteCombined,
                                           MM_ALLOCATE_FULLY_REQUIRED);
    if (Dev->RingMdl == NULL)
    {
        IGFX_LOG_ERR("Gen3InitRingBuffer: Failed to allocate 64 KB ringbuffer pages");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Dev->RingGttOffset = GEN3_GTT_RING_OFFSET;
    Dev->RingSize = GEN3_RING_SIZE;

    ULONG RingStartPage = Dev->RingGttOffset >> PAGE_SHIFT;
    ULONG RingNumPages  = GEN3_BACKING_SIZE >> PAGE_SHIFT;
    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Dev->RingMdl);
    for (ULONG i = 0; i < RingNumPages; ++i)
    {
        ULONG Pte = ((ULONG)(PfnArray[i] << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID;
        WRITE_REGISTER_ULONG(&Dev->GttBase[RingStartPage + i], Pte);
    }
    (VOID)READ_REGISTER_ULONG(&Dev->GttBase[RingStartPage + RingNumPages - 1]);

    // 3. Map ringbuffer through GMADR aperture as WriteCombined
    PHYSICAL_ADDRESS RingAperturePhys;
    RingAperturePhys.QuadPart = Dev->AperturePhys.QuadPart + Dev->RingGttOffset;
    Dev->RingCpuBase = (volatile ULONG*)MmMapIoSpace(RingAperturePhys, GEN3_BACKING_SIZE, MmWriteCombined);
    if (Dev->RingCpuBase == NULL)
    {
        IGFX_LOG_ERR("Gen3InitRingBuffer: MmMapIoSpace failed for ringbuffer");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory((PVOID)Dev->RingCpuBase, GEN3_BACKING_SIZE);
#if DBG
    Dev->SmokeBusy = 0;
    Dev->SmokeSequence = 0;
    volatile ULONG* batches = Dev->RingCpuBase + GEN3_RING_SIZE / sizeof(ULONG);
    Gen3BuildSmoke(batches, false);
    Gen3BuildSmoke(batches + GEN3_SMOKE_STRIDE / sizeof(ULONG), true);
    KeMemoryBarrier();
#endif

    Gen3ProgramRing(Dev);
    Dev->RingInitialized = TRUE;
    IGFX_LOG_INFO("Gen3: PRB0 ready GTT=%x HWS=%x CTL=%x IER=%x",
                  Dev->RingGttOffset, Dev->HwsHwAddress,
                  IntelRead32(Dev, INTEL_REG_PRB0_CTL), IntelRead32(Dev, INTEL_REG_IER));
    return STATUS_SUCCESS;
}

// Called during startup, after sleep and after a reset.
VOID Gen3ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    Gen3ReleaseRing(Dev); // The ring is off. This only forgets the held tail.
    Gen3DropCopy(Dev);
    Dev->RingTail = 0;
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

    IntelWrite32(Dev, INTEL_REG_HWS_PGA, Dev->HwsHwAddress);
    IntelPostingRead32(Dev, INTEL_REG_HWS_PGA);

    IntelWrite32(Dev, INTEL_REG_PRB0_START, Dev->RingGttOffset);
    ULONG RingCtl = ((Dev->RingSize - PAGE_SIZE) & 0x001FF000u) | GEN3_RING_VALID;
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, RingCtl);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

    // Laptops: finish writes to memory and deliver interrupts while the processor sleeps deeply.
    // Without this the fences could stay behind until something else wakes it.
    IntelWrite32(Dev, INTEL_REG_MI_ARB_STATE, GEN3_MI_ARB_C3_WRITES << GEN3_MASK_SHIFT | GEN3_MI_ARB_C3_WRITES);
    IntelWrite32(Dev, INTEL_REG_INSTPM, GEN3_INSTPM_AGPBUSY_DISABLE << GEN3_MASK_SHIFT);

    // Enable MI_USER_INTERRUPT in HWSTAM / IIR / IMR / IER.
    IntelWrite32(Dev, INTEL_REG_HWSTAM, 0xFFFFFFFFu);
    IntelWrite32(Dev, INTEL_REG_IIR, 0xFFFFFFFFu);
    Dev->MonitorIrq = FALSE; // Until Gen3WatchMonitors
    const ULONG Sources = GEN3_IRQ_USER_INTERRUPT | Gen3PipeEvents(Dev);
    IntelWrite32(Dev, INTEL_REG_IMR, ~Sources);
    IntelWrite32(Dev, INTEL_REG_IER, Sources);
    IntelPostingRead32(Dev, INTEL_REG_IER);
}

static VOID Gen3ReadState(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_GPU_STATE* State)
{
    PAGED_CODE();
    RtlZeroMemory(State, sizeof(*State));
    if (!Dev->RingInitialized || !Dev->Powered) return;
    State->Acthd = IntelRead32(Dev, INTEL_REG_ACTHD);
    State->Ipehr = IntelRead32(Dev, INTEL_REG_IPEHR);
    State->Ipeir = IntelRead32(Dev, INTEL_REG_IPEIR);
    State->InstDone = IntelRead32(Dev, INTEL_REG_INSTDONE);
    State->Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD);
    State->Tail = IntelRead32(Dev, INTEL_REG_PRB0_TAIL);
    State->Isr = IntelRead32(Dev, INTEL_REG_ISR);
    State->PageErrors = IntelRead32(Dev, INTEL_REG_PGTBL_ER);
    const ULONG Head = (State->Head & GEN3_RING_HEAD_ADDR_MASK) / sizeof(ULONG);
    for (ULONG i = 0; i < RTL_NUMBER_OF(State->Ring); ++i)
        State->Ring[i] = Dev->RingCpuBase[(Head + 4 - RTL_NUMBER_OF(State->Ring) + i) &
                                          (GEN3_RING_MASK / sizeof(ULONG))];
    for (ULONG i = 0; i + 4 < RTL_NUMBER_OF(State->Ring); ++i)
        if (State->Ring[i] == GEN3_MI_BATCH_BUFFER_START) State->BatchAddress = State->Ring[i + 1] & ~3u;
    if (!State->BatchAddress || State->BatchAddress > Dev->ApertureSize - sizeof(State->Batch)) return;
    PHYSICAL_ADDRESS Phys = Dev->AperturePhys;
    Phys.QuadPart += State->BatchAddress;
    volatile ULONG* Batch = (volatile ULONG*)MmMapIoSpace(Phys, sizeof(State->Batch), MmWriteCombined);
    if (!Batch) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(State->Batch); ++i) State->Batch[i] = Batch[i];
    MmUnmapIoSpace((PVOID)Batch, sizeof(State->Batch));
}

// CPU writes to system memory can linger in the host bridge, where the GPU does
// not see them. The bridge exposes a page whose writes drain them. Its address
// sits in bridge config space and is normally assigned by the BIOS.
VOID Gen3GetChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev, _Out_writes_(2) ULONG* Value)
{
    PAGED_CODE();

    Value[0] = Value[1] = 0;
    // Dxgkrnl only reads the display device's own config space.
#pragma warning(suppress : 4996)
    HalGetBusDataByOffset(PCIConfiguration, 0, 0, Value, Dev->ChipInfo->NeedsGfxHws ? 0x70 : 0x60,
                          Dev->ChipInfo->NeedsGfxHws ? 8 : 4);
}

// The BIOS should set the address again after sleep. Do it here if it has not.
VOID Gen3RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Now[2];
    Gen3GetChipsetFlush(Dev, Now);
    if (Dev->ChipsetFlushPage == NULL ||
        (Now[0] == Dev->SavedChipsetFlush[0] && Now[1] == Dev->SavedChipsetFlush[1])) return;
    IGFX_LOG_INFO("Chipset flush page %08X%08X after sleep, was %08X%08X", Now[1], Now[0],
                  Dev->SavedChipsetFlush[1], Dev->SavedChipsetFlush[0]);
    // The enable bit is in the low half, so that goes last.
    ULONG Value[2] = { Dev->SavedChipsetFlush[0], Dev->SavedChipsetFlush[1] };
    if (Dev->ChipInfo->NeedsGfxHws)
    {
#pragma warning(suppress : 4996)
        HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Value[1], 0x74, 4);
    }
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Value[0], Dev->ChipInfo->NeedsGfxHws ? 0x70 : 0x60, 4);
}

static VOID Gen3InitChipsetFlush(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Value[2];
    Dev->ChipsetFlushPage = NULL;
    Gen3GetChipsetFlush(Dev, Value);
    if ((Value[0] & 1) && (Value[0] & ~(PAGE_SIZE - 1)))
    {
        PHYSICAL_ADDRESS Phys;
        Phys.LowPart = Value[0] & ~(PAGE_SIZE - 1);
        Phys.HighPart = (LONG)Value[1];
        Dev->ChipsetFlushPage = (volatile ULONG*)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);
    }
    IGFX_LOG_INFO("Chipset flush page %08X%08X mapped=%p", Value[1], Value[0], Dev->ChipsetFlushPage);
    if (Dev->ChipsetFlushPage == NULL)
        IGFX_LOG_ERR("The BIOS has set up no chipset flush page. The GPU may miss the latest writes");
}

// Pipe A sends at most 90 % of this many pixels per second one by one, else in pairs.
static VOID Gen3InitCoreClock(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (IntelIs915Mobile(Dev))
    {
        // Set by the BIOS, in the configuration space of the graphics (GCFGC)
        Dev->CoreClockKHz = Dev->Gcfgc & 0x80 ? 133000 : (Dev->Gcfgc & 0x70) == 0x40 ? 333000 : 190000;
    }
    else if (!Dev->ChipInfo->HasDpllMultiplier) Dev->CoreClockKHz = 333000;
    else Dev->CoreClockKHz = Dev->ChipInfo->IsMobile ? 200000 : 400000;
    IGFX_LOG_INFO("Display core clock %lu MHz", Dev->CoreClockKHz / 1000);
}

// Two pictures at once need two ports. A panel needs pipe B, and only a TV is used with it. A socket
// for a TV is not used where there is DVI and VGA.
static VOID Gen3InitPipes(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Dvi = IntelHasDvi(Dev);
    if (!Dvi && Dev->Tv == INTEL_TV_NOWHERE && Gen3TvFind(Dev)) Dev->Tv = INTEL_TV_CHIP;
    const ULONG Tv = Dev->Tv != INTEL_TV_NOWHERE ? INTEL_PORT_TV : 0;
    Dev->TvCable = INTEL_TV_SVIDEO; // Until one is found
    Dev->MonitorPorts[0] = Dev->Panel ? INTEL_PORT_PANEL : Dvi ? INTEL_PORT_DVI : Tv ? Tv : INTEL_PORT_VGA;
    Dev->MonitorPorts[1] = Dev->Panel ? Tv : Dvi || Tv ? INTEL_PORT_VGA : 0;
    Dev->PipeCount = Dev->MonitorPorts[1] ? 2 : 1;
    for (ULONG i = 0; i < INTEL_MAX_PIPES; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        P->Index = i;
        P->PipeB = !i == !!Dev->Panel;
        P->PlaneBase = i * GEN3_PLANE_B;
        Gen3GammaLinear(P->Gamma);
    }
    IGFX_LOG_INFO("%lu pipes, ports %lx and %lx", Dev->PipeCount, Dev->MonitorPorts[0], Dev->MonitorPorts[1]);
}

static NTSTATUS Gen3Init(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo)
{
    PAGED_CODE();

    if ((DeviceInfo->TranslatedResourceList == NULL) || (DeviceInfo->TranslatedResourceList->Count == 0))
    {
        IGFX_LOG_ERR("Gen3Init: Missing TranslatedResourceList");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    ULONG MemBarIndex = 0;
    const CM_FULL_RESOURCE_DESCRIPTOR* FullDesc = &DeviceInfo->TranslatedResourceList->List[0];
    const CM_PARTIAL_RESOURCE_LIST* PartialList = &FullDesc->PartialResourceList;

    for (ULONG i = 0; i < PartialList->Count; ++i)
    {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR* Desc = &PartialList->PartialDescriptors[i];
        if (Desc->Type != CmResourceTypeMemory)
        {
            continue;
        }

        IGFX_LOG_INFO("Gen3 Memory Resource #%lu: Phys=0x%08I64X Len=0x%08X",
                      MemBarIndex,
                      Desc->u.Memory.Start.QuadPart,
                      Desc->u.Memory.Length);

        if (MemBarIndex == 0)
        {
            Dev->MmioPhys = Desc->u.Memory.Start;
            Dev->MmioSize = Desc->u.Memory.Length;
        }
        else if (MemBarIndex == 1)
        {
            Dev->AperturePhys = Desc->u.Memory.Start;
            Dev->ApertureSize = Desc->u.Memory.Length;
        }
        else if ((MemBarIndex == 2) && Dev->ChipInfo->HasSeparateGttBar)
        {
            Dev->GttPhys = Desc->u.Memory.Start;
            Dev->GttSize = Desc->u.Memory.Length;
        }

        MemBarIndex++;
    }

    if ((Dev->MmioPhys.QuadPart == 0) || (Dev->MmioSize < GEN3_MMIO_SIZE))
    {
        IGFX_LOG_ERR("Gen3Init: Invalid MMIO BAR (Phys=0x%08I64X, Size=0x%IX)",
                     Dev->MmioPhys.QuadPart, Dev->MmioSize);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Dev->MmioBase = (volatile ULONG*)MmMapIoSpace(Dev->MmioPhys, Dev->MmioSize, MmNonCached);
    if (Dev->MmioBase == NULL)
    {
        IGFX_LOG_ERR("Gen3Init: MmMapIoSpace failed for MMIO");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Dev->ChipInfo->HasSeparateGttBar && (Dev->GttPhys.QuadPart != 0) && (Dev->GttSize > 0))
    {
        Dev->GttBase = (volatile ULONG*)MmMapIoSpace(Dev->GttPhys, Dev->GttSize, MmNonCached);
        if (Dev->GttBase == NULL)
        {
            IGFX_LOG_ERR("Gen3Init: MmMapIoSpace failed for separate GTT BAR");
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    IGFX_LOG_INFO("Gen3Init: Mapped MMIO=%p (0x%IX bytes), AperturePhys=0x%08I64X (0x%IX bytes), GTT=%p (0x%IX bytes)",
                  Dev->MmioBase, Dev->MmioSize,
                  Dev->AperturePhys.QuadPart, Dev->ApertureSize,
                  Dev->GttBase, Dev->GttSize);

    Dev->StolenBase &= 0xFFF00000u;
    Dev->StolenSize = Dev->StolenBase ? Gen3StolenBytes(Dev->ChipInfo->NeedsGfxHws, Dev->Ggc) : 0;
    IGFX_LOG_INFO("Gen3Init: GGC=%04X, %lu MB kept by the BIOS at 0x%08X",
                  Dev->Ggc, Dev->StolenSize >> 20, Dev->StolenBase);

    NTSTATUS Status = Gen3InitVidMmGtt(Dev);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = Gen3PowerInit(Dev);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Gen3InitChipsetFlush(Dev);
    Gen3InitCoreClock(Dev);
    Gen3DetectOutput(Dev);
    Gen3InitPipes(Dev);
    Gen3CursorInit(Dev);
    Gen3OverlayInit(Dev);
    return Gen3InitRingBuffer(Dev);
}

static VOID Gen3Cleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase != NULL && Dev->Powered) // Whatever comes next does not expect it
    {
        Gen3StopSelfRefresh(Dev);
        Gen3PanelStopDimming(Dev);
    }
    Gen3OverlayCleanup(Dev); // Needs the ring
    Gen3CursorCleanup(Dev);
    Gen3PowerCleanup(Dev);

    // Disable GPU interrupts and stop PRB0
    if (Dev->MmioBase != NULL)
    {
        if (Dev->ChipInfo->HasDpllMultiplier) IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, 0);
        IntelWrite32(Dev, INTEL_REG_IER, 0);
        IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
        IntelWrite32(Dev, INTEL_REG_IIR, 0xFFFFFFFFu);
        IntelPostingRead32(Dev, INTEL_REG_IER);

        if (Dev->RingInitialized)
        {
            IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
            IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
            IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, 0);
            IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
            Gen3SleepMs(10);
        }
    }
    Dev->RingInitialized = FALSE;

    if (Dev->ChipsetFlushPage != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->ChipsetFlushPage, PAGE_SIZE);
        Dev->ChipsetFlushPage = NULL;
    }

    if (Dev->RingCpuBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->RingCpuBase, GEN3_BACKING_SIZE);
        Dev->RingCpuBase = NULL;
    }

    if (Dev->RingMdl != NULL)
    {
        if (Dev->GttBase != NULL)
        {
            ULONG RingStartPage = Dev->RingGttOffset >> PAGE_SHIFT;
            ULONG RingNumPages  = GEN3_BACKING_SIZE >> PAGE_SHIFT;
            for (ULONG i = 0; i < RingNumPages; ++i)
            {
                WRITE_REGISTER_ULONG(&Dev->GttBase[RingStartPage + i], Dev->ScratchPagePte);
            }
            (VOID)READ_REGISTER_ULONG(&Dev->GttBase[RingStartPage + RingNumPages - 1]);
        }
        MmFreePagesFromMdl(Dev->RingMdl);
        ExFreePool(Dev->RingMdl);
        Dev->RingMdl = NULL;
    }

    if (Dev->HwsCpuBase != NULL)
    {
        if (Dev->MmioBase != NULL)
        {
            IntelWrite32(Dev, INTEL_REG_HWS_PGA, 0);
            IntelPostingRead32(Dev, INTEL_REG_HWS_PGA);
        }
        if (Dev->ChipInfo->NeedsGfxHws && (Dev->GttBase != NULL))
        {
            volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT];
            WRITE_REGISTER_ULONG(Pte, Dev->ScratchPagePte);
            (VOID)READ_REGISTER_ULONG(Pte);
        }
        MmFreeContiguousMemorySpecifyCache((PVOID)Dev->HwsCpuBase, PAGE_SIZE, MmNonCached);
        Dev->HwsCpuBase = NULL;
    }

    if (Dev->ScratchPageMdl != NULL)
    {
        if (Dev->MmioBase != NULL)
        {
            IntelWrite32(Dev, INTEL_REG_DSPABASE, 0);
            if (Dev->PipeCount > 1) IntelWrite32(Dev, INTEL_REG_DSPBBASE, 0);
            IntelPostingRead32(Dev, INTEL_REG_DSPABASE);
            Gen3SleepMs(20);
        }

        if ((Dev->GttBase != NULL) && (Dev->VidMmApertureSize > 0))
        {
            ULONG StartPage = Dev->VidMmApertureOffset >> PAGE_SHIFT;
            ULONG NumPages  = (Dev->VidMmApertureSize + (Dev->ShadowArea ? 2 * GEN3_SHADOW_MAX : 0)) >> PAGE_SHIFT;
            for (ULONG i = 0; i < NumPages; ++i)
            {
                WRITE_REGISTER_ULONG(&Dev->GttBase[StartPage + i], 0);
            }
            (VOID)READ_REGISTER_ULONG(&Dev->GttBase[StartPage + NumPages - 1]);
        }

        if (Dev->ScaleMdl != NULL)
        {
            MmUnmapLockedPages(Dev->ScaleCpuBase, Dev->ScaleMdl);
            MmFreePagesFromMdl(Dev->ScaleMdl);
            ExFreePool(Dev->ScaleMdl);
            Dev->ScaleMdl = NULL;
            Dev->ScaleSize = 0;
        }

        if (Dev->ShadowMdl != NULL)
        {
            MmFreePagesFromMdl(Dev->ShadowMdl);
            ExFreePool(Dev->ShadowMdl);
            Dev->ShadowMdl = NULL;
            Dev->ShadowSize = 0;
        }

        MmFreePagesFromMdl(Dev->ScratchPageMdl);
        ExFreePool(Dev->ScratchPageMdl);
        Dev->ScratchPageMdl = NULL;
        Dev->ScratchPagePte = 0;
    }

    if (Dev->GttBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->GttBase, Dev->GttSize);
        Dev->GttBase = NULL;
    }

    if (Dev->MmioBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->MmioBase, Dev->MmioSize);
        Dev->MmioBase = NULL;
    }
}

static VOID Gen3DumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL)
    {
        return;
    }

    IGFX_LOG_INFO("=== Gen3 Hardware State Dump (%s) ===", Dev->ChipInfo->Name);
    IGFX_LOG_INFO("  PGTBL_CTL  = 0x%08X   VGACNTRL   = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_PGTBL_CTL),
                  IntelRead32(Dev, INTEL_REG_VGACNTRL));
    IGFX_LOG_INFO("  ADPA       = 0x%08X   SDVOB = 0x%08X   SDVOC = 0x%08X   LVDS = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_ADPA), IntelRead32(Dev, INTEL_REG_SDVOB),
                  IntelRead32(Dev, INTEL_REG_SDVOC), IntelRead32(Dev, INTEL_REG_LVDS));
    if (IntelHasTvEncoder(Dev))
        IGFX_LOG_INFO("  TV_CTL     = 0x%08X   TV_DAC = 0x%08X", IntelRead32(Dev, INTEL_REG_TV_CTL), IntelRead32(Dev, INTEL_REG_TV_DAC));
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        IGFX_LOG_INFO("  Picture %lu on pipe %c, ports %lx", i, P->PipeB ? 'B' : 'A', P->Ports);
        IGFX_LOG_INFO("  DPLL       = 0x%08X   FP0        = 0x%08X   PIPECONF = 0x%08X   PIPESRC = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_FPA0)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC)));
        IGFX_LOG_INFO("  HTOTAL     = 0x%08X   VTOTAL     = 0x%08X   PIPESTAT = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT)));
        IGFX_LOG_INFO("  DSPCNTR    = 0x%08X   DSPSTRIDE  = 0x%08X   DSPBASE  = 0x%08X",
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)),
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE)),
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPABASE)));
        IGFX_LOG_INFO("  CURCNTR    = 0x%08X   CURBASE    = 0x%08X   CURPOS   = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURACNTR)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURABASE)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURAPOS)));
    }
}

static __inline bool Gen3PipeRuns(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)) & GEN3_PIPECONF_ENABLE) != 0;
}

static VOID Gen3SetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(GEN3_GAMMA_ENTRIES) const ULONG* Entries)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Entries != P->Gamma) RtlCopyMemory(P->Gamma, Entries, sizeof(P->Gamma));
    Gen3WritePalette(Dev, P);
}

// Two monitors with one picture share the palette too. The first one with a curve decides.
static const UINT8* Gen3CurveOf(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    PAGED_CODE();

    for (ULONG i = 0; i < INTEL_MAX_MONITORS; ++i)
        if ((P->Ports & Dev->MonitorPorts[i]) && Dev->Colors[i].Gamma) return Dev->Colors[i].Curve;
    return NULL;
}

static VOID Gen3ShowColors(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    if (Dev->Pipes[Pipe].ModeSet) Gen3WritePalette(Dev, &Dev->Pipes[Pipe]);
}

VOID Gen3WritePalette(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    PAGED_CODE();

    // Without its clock the palette cannot be written. The next mode change does it.
    if (Dev->MmioBase == NULL || !Dev->Powered || !Gen3PipeRuns(Dev, P)) return;
    ExAcquireFastMutex(&Dev->PaletteMutex);
    const ULONG Step = Dev->Panel && P->PipeB ? Dev->DimStep : 0;
    const UINT8* Curve = Gen3CurveOf(Dev, P);
    for (ULONG i = 0; i < GEN3_GAMMA_ENTRIES; ++i)
    {
        const ULONG Entry = Curve ? Gen3CurveEntry(P->Gamma[i], Curve) : P->Gamma[i];
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PALETTE_A) + i * 4, Step ? Gen3DimEntry(Entry, Step) : Entry);
    }
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PALETTE_A));
    ExReleaseFastMutex(&Dev->PaletteMutex);
}

static VOID Gen3SelfRefreshOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->ChipInfo->IsPineview)
        IntelWrite32(Dev, INTEL_REG_DSPFW3, IntelRead32(Dev, INTEL_REG_DSPFW3) & ~GEN3_DSPFW3_SELF_REFRESH);
    else if (IntelIs945(Dev)) IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, GEN3_FW_BLC_SELF_ENABLE_MASK);
    else if (IntelIs915Mobile(Dev)) IntelWrite32(Dev, INTEL_REG_INSTPM, GEN3_INSTPM_SELF_REFRESH << GEN3_MASK_SHIFT);
}

VOID Gen3StopSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->SelfRefresh) return;
    Dev->SelfRefresh = FALSE;
    Gen3SelfRefreshOff(Dev);
    IntelPostingRead32(Dev, Dev->ChipInfo->IsPineview ? INTEL_REG_DSPFW3 : INTEL_REG_FW_BLC_SELF);
}

// Memory can only sleep while the FIFO of a single plane bridges the time until it is awake again.
static VOID Gen3StartSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const INTEL_PIPE* P = NULL;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        if (!Dev->Pipes[i].WireKHz) continue;
        if (P != NULL) return;
        P = &Dev->Pipes[i];
    }
    // The TV encoder takes its pixels at times of its own. The FIFO of the 945GM is for plane A.
    if (P == NULL || !P->ModeSet || P->PlaneWaits || (P->Ports & INTEL_PORT_TV) || (!Dev->ChipInfo->IsPineview && P->PlaneBase)) return;
    ExAcquireFastMutex(&Dev->OverlayMutex);
    const ULONG Conf = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF));
    if (!Dev->OverlayOn && (Conf & GEN3_PIPECONF_ENABLE) && !(Conf & GEN3_PIPECONF_DOUBLE_WIDE) &&
        (IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE))
    {
        ULONG Level = 0, Pointer = 0;
        if (Dev->ChipInfo->IsPineview)
        {
            // Shorter lines need another division of the FIFO.
            if (P->ScreenWidth * P->WireBytes >= 4096 && Gen3PineviewSleepLevels(P->WireKHz, P->WireBytes, &Level, &Pointer))
            {
                IntelWrite32(Dev, INTEL_REG_DSPFW1, (IntelRead32(Dev, INTEL_REG_DSPFW1) & ~GEN3_DSPFW1_SLEEP_MASK) | Level << GEN3_DSPFW1_SLEEP_SHIFT);
                const ULONG Value = (IntelRead32(Dev, INTEL_REG_DSPFW3) & ~GEN3_DSPFW3_POINTER_MASK) | Pointer << GEN3_DSPFW3_POINTER_SHIFT;
                IntelWrite32(Dev, INTEL_REG_DSPFW3, Value);
                IntelWrite32(Dev, INTEL_REG_DSPFW3, Value | GEN3_DSPFW3_SELF_REFRESH);
                IntelPostingRead32(Dev, INTEL_REG_DSPFW3);
            }
        }
        else if ((Level = Gen3SleepLevel(P->ScreenWidth, P->WireBytes)) != 0)
        {
            IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, GEN3_FW_BLC_SELF_LEVEL | Level);
            IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, GEN3_FW_BLC_SELF_ENABLE_MASK | GEN3_FW_BLC_SELF_ENABLE);
            IntelPostingRead32(Dev, INTEL_REG_FW_BLC_SELF);
        }
        if (Level)
        {
            Dev->SelfRefresh = TRUE;
            IGFX_LOG_INFO("Memory self-refresh on, levels %lu and %lu", Level, Pointer);
        }
    }
    ExReleaseFastMutex(&Dev->OverlayMutex);
}

static ULONG Gen3SavingCan(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Mobile945 = IntelIs945(Dev) && Dev->ChipInfo->IsMobile;
    return (Dev->ChipInfo->IsPineview || Mobile945 ? IGFX_SAVE_SELF_REFRESH : 0) |
           (Mobile945 && Gen3PanelHasBacklight(Dev) ? IGFX_SAVE_DIMMING : 0);
}

static ULONG Gen3SavePower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Battery)
{
    PAGED_CODE();

    const ULONG Wanted = Dev->Powered ? Dev->Saving.Features & Gen3SavingCan(Dev) : Dev->Saving.Features;
    if (!Dev->Powered) return Wanted ? 2000 : 0;
    if (!(Wanted & IGFX_SAVE_SELF_REFRESH)) Gen3StopSelfRefresh(Dev);
    else if (!Dev->SelfRefresh) Gen3StartSelfRefresh(Dev);
    const BOOLEAN Dims = Gen3PanelDim(Dev, Battery && (Wanted & IGFX_SAVE_DIMMING));
    return !Wanted ? 0 : Dims ? 250 : 2000;
}

// How early the display asks for memory. The BIOS set this up for its own mode, and too late
// a request makes the picture flicker. Memory self-refresh was tuned for that mode as well.
static VOID Gen3SetFifo(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Gen3SelfRefreshOff(Dev); // Also if the BIOS turned it on. See Gen3StartSelfRefresh.
    // Has a much larger FIFO, whose levels do not depend on the mode.
    if (Dev->ChipInfo->IsPineview) return;
    const ULONG Split = IntelRead32(Dev, INTEL_REG_DSPARB), Before = IntelRead32(Dev, INTEL_REG_FW_BLC);
    const INTEL_PIPE* A = &Dev->Pipes[0];
    const INTEL_PIPE* B = &Dev->Pipes[1];
    const ULONG Levels = Gen3FifoLevels(Split, A->WireKHz, A->WireBytes, B->WireKHz, B->WireBytes);
    IntelWrite32(Dev, INTEL_REG_FW_BLC, Levels);
    IntelWrite32(Dev, INTEL_REG_FW_BLC2, GEN3_FW_BLC2_CURSOR);
    IntelPostingRead32(Dev, INTEL_REG_FW_BLC2);
    IGFX_LOG_INFO("Display FIFO: DSPARB=%08X FW_BLC=%08X, was %08X", Split, Levels, Before);
}

static BOOLEAN Gen3IsScaled(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* t)
{
    return Dev->Fixed && (t->HActive != Dev->FixedTiming.HActive || t->VActive != Dev->FixedTiming.VActive);
}

// Does the pipe already run with this mode? Where the picture lies does not matter.
static BOOLEAN Gen3HasMode(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* t)
{
    const INTEL_DISPLAY_TIMING* m = &P->Mode;
    return P->ModeSet && Dev->Powered &&
           m->PixelClockKHz == t->PixelClockKHz &&
           m->HActive == t->HActive && m->HSyncStart == t->HSyncStart && m->HSyncEnd == t->HSyncEnd && m->HTotal == t->HTotal &&
           m->VActive == t->VActive && m->VSyncStart == t->VSyncStart && m->VSyncEnd == t->VSyncEnd && m->VTotal == t->VTotal &&
           m->HSyncPositive == t->HSyncPositive && m->VSyncPositive == t->VSyncPositive &&
           m->Left == t->Left && m->Right == t->Right && m->Top == t->Top && m->Bottom == t->Bottom &&
           m->Pitch == t->Pitch && m->BitsPerPixel == t->BitsPerPixel && Gen3PipeRuns(Dev, P) &&
           (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A)) & GEN3_DPLL_VCO_ENABLE) &&
           IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC)) ==
               (((P->ScreenWidth - 1) << 16) | (P->ScreenHeight - 1));
}

#define GEN3_ALL_PORTS (INTEL_PORT_VGA | INTEL_PORT_DVI | INTEL_PORT_PANEL | INTEL_PORT_TV)

// No signal at these ports
static VOID Gen3DarkPorts(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports)
{
    PAGED_CODE();

    if (Ports & (Dev->Tv == INTEL_TV_SDVO ? INTEL_PORT_TV : INTEL_PORT_DVI)) Gen3SdvoDisable(Dev);
    if ((Ports & INTEL_PORT_TV) && Dev->Tv != INTEL_TV_SDVO) Gen3TvDisable(Dev);
    if (Ports & INTEL_PORT_PANEL) Gen3PanelDark(Dev);
    if (Ports & INTEL_PORT_VGA)
    {
        const ULONG Adpa = IntelRead32(Dev, INTEL_REG_ADPA);
        if (Adpa & GEN3_ADPA_DAC_ENABLE)
        {
            IntelWrite32(Dev, INTEL_REG_ADPA, Adpa & ~GEN3_ADPA_DAC_ENABLE);
            IntelPostingRead32(Dev, INTEL_REG_ADPA);
        }
    }
    Dev->PortsOn &= ~Ports;
}

static VOID Gen3PlaneOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PlaneBase)
{
    PAGED_CODE();

    const ULONG Value = IntelRead32(Dev, PlaneBase + INTEL_REG_DSPACNTR);
    if (!(Value & GEN3_DISPPLANE_ENABLE)) return;
    IntelWrite32(Dev, PlaneBase + INTEL_REG_DSPACNTR, Value & ~GEN3_DISPPLANE_ENABLE);
    // This write makes it happen
    IntelWrite32(Dev, PlaneBase + INTEL_REG_DSPABASE, IntelRead32(Dev, PlaneBase + INTEL_REG_DSPABASE));
    IntelPostingRead32(Dev, PlaneBase + INTEL_REG_DSPABASE);
    Gen3SleepMs(20);
}

static BOOLEAN Gen3PipeOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    const ULONG Conf = PipeB ? INTEL_REG_PIPEBCONF : INTEL_REG_PIPEACONF;
    const ULONG Value = IntelRead32(Dev, Conf);
    if (!(Value & GEN3_PIPECONF_ENABLE)) return FALSE;
    IntelWrite32(Dev, Conf, Value & ~GEN3_PIPECONF_ENABLE);
    IntelPostingRead32(Dev, Conf);
    Gen3SleepMs(20);
    return TRUE;
}

// After its plane
static VOID Gen3PipeAndClockOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    if (!Gen3PipeOff(Dev, PipeB)) return;
    const ULONG Dpll = PipeB ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A;
    IntelWrite32(Dev, Dpll, IntelRead32(Dev, Dpll) & ~GEN3_DPLL_VCO_ENABLE);
    IntelPostingRead32(Dev, Dpll);
}

// A pipe whose picture is gone while the other one goes on
static VOID Gen3HaltPipe(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Picture %lu stops, ports %lx", P->Index, P->Ports);
    P->ModeSet = P->Unused = FALSE;
    Gen3StopSelfRefresh(Dev);
    Gen3CursorAllow(Dev, P, FALSE);
    Gen3OverlayAllow(Dev, P, FALSE);
    Gen3DarkPorts(Dev, P->Ports);
    P->Ports = 0;
    if (Dev->ShadowPipe == P->Index) Gen3ReleaseShadow(Dev); // As long as its flips still happen
    Gen3PlaneOff(Dev, P->PlaneBase);
    P->PlaneWaits = FALSE;
    Gen3StopFlips(Dev, P); // There will be no more interrupts
    Gen3PipeAndClockOff(Dev, P->PipeB);
    P->WireKHz = 0;
    Gen3SetFifo(Dev);
}

static VOID Gen3StopPipe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet || !Dev->Powered) return;
    const INTEL_PIPE* Other = Dev->PipeCount > 1 ? &Dev->Pipes[1 - Pipe] : NULL;
    if (Other && Other->ModeSet && !Other->Unused)
    {
        Gen3HaltPipe(Dev, P);
        return;
    }
    // The last one goes on without a signal, so that its picture can be back soon.
    P->Unused = TRUE;
    Gen3SetOutput(Dev, P->Ports, FALSE);
}

static NTSTATUS Gen3SetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                            _In_    ULONG                       Pipe,
                            _In_    ULONG                       Ports,
                            _In_    const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev->MmioBase == NULL) || (Timing == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    INTEL_PIPE* Other = Dev->PipeCount > 1 ? &Dev->Pipes[1 - Pipe] : NULL;
    const BOOLEAN Panel = (Ports & INTEL_PORT_PANEL) != 0;
    const BOOLEAN Tv = (Ports & INTEL_PORT_TV) != 0;
    if ((Ports & ~GEN3_ALL_PORTS) || !Ports || (Panel && !(Dev->Panel && P->PipeB)) ||
        (Dev->Panel && (Ports & (INTEL_PORT_VGA | INTEL_PORT_DVI))) || ((Ports & INTEL_PORT_DVI) && !IntelHasDvi(Dev)) ||
        (Tv && Dev->Tv == INTEL_TV_NOWHERE) || ((Ports & (Ports - 1)) && !IntelCanClone(Dev)))
    {
        IGFX_LOG_ERR("Gen3SetMode: no ports %lx here", Ports);
        return STATUS_NOT_SUPPORTED;
    }

    // Windows commits the same mode again when it shows the UAC prompt or the logon screen, for
    // example. Setting it anew would leave the monitor without a signal for a moment.
    if (P->Ports == Ports && Gen3HasMode(Dev, P, Timing) && (!Tv || Dev->TvLit == Dev->TvCable))
    {
        P->Unused = FALSE;
        P->PlaneWaits = !(IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE);
        Gen3SetOutput(Dev, Ports, TRUE);
        Gen3CursorAllow(Dev, P, TRUE);
        Gen3OverlayAllow(Dev, P, TRUE);
        IGFX_LOG_INFO("Gen3SetMode: %lux%lu is already set", Timing->HActive, Timing->VActive);
        return STATUS_SUCCESS;
    }

    // A panel gets its own timing in every mode, and the fitter fills it. Desktop chips have no
    // fitter. With a fixed timing the 3D engine scales the picture, see Gen3EmitCopy. A TV encoder
    // scales by itself, and one on the SDVO link has its own idea of the timing.
    const BOOLEAN ChipTv = Tv && Dev->Tv == INTEL_TV_CHIP, SdvoTv = Tv && !ChipTv;
    INTEL_DISPLAY_TIMING TvLink = {};
    if (SdvoTv)
    {
        Gen3DarkPorts(Dev, INTEL_PORT_TV);
        if (!Gen3SdvoTvTiming(Dev, Timing, &TvLink)) return STATUS_NOT_SUPPORTED;
    }
    const INTEL_DISPLAY_TIMING* Link = SdvoTv ? &TvLink : Panel ? &Dev->PanelTiming : Dev->Fixed ? &Dev->FixedTiming : Timing;
    if (Dev->Fixed && (Timing->HActive > Link->HActive || Timing->VActive > Link->VActive)) return STATUS_NOT_SUPPORTED;
    const BOOLEAN Scaled = Gen3IsScaled(Dev, Timing);
    const ULONG ScreenWidth = Scaled ? Link->HActive : Timing->HActive;
    const ULONG ScreenHeight = Scaled ? Link->VActive : Timing->VActive;
    const ULONG ScreenPitch = Scaled ? Link->Pitch : Timing->Pitch;
    const ULONG ScreenBits = Scaled ? 32 : Timing->BitsPerPixel;
    GEN3_PIPE_TIMING Wire = Gen3PipeTiming(*Link);
    GEN3_PANEL_FIT Fit = {};
    if (Panel)
    {
        if (Timing->HActive > Link->HActive || Timing->VActive > Link->VActive) return STATUS_NOT_SUPPORTED;
        Fit = Gen3FitPanel(Timing->HActive, Timing->VActive, &Wire);
    }

    const BOOLEAN Pineview = Dev->ChipInfo->IsPineview;
    const BOOLEAN BiosClock = Panel && Dev->PanelDpll;
    const BOOLEAN Sdvo = SdvoTv || (Ports & INTEL_PORT_DVI);
    // The encoder in the chip takes pixels at this rate until it has enough of them.
    const ULONG WireKHz = ChipTv ? Gen3TvClock(Dev) : Link->PixelClockKHz;
    // Pipe B cannot send pixels in pairs.
    const BOOLEAN TooFast = WireKHz > Dev->CoreClockKHz * 9 / 10;
    const BOOLEAN DoubleWide = !P->PipeB && TooFast;
    if (TooFast && !Panel && (P->PipeB || ChipTv)) return STATUS_NOT_SUPPORTED;
    const ULONG Multiplier = Sdvo ? Gen3SdvoMultiplier(Link->PixelClockKHz) : 1;
    const ULONG ClockKHz = WireKHz * Multiplier;
    GEN3_PLL Pll = {};
    if (SdvoTv) Pll = Gen3TvInputPll(ClockKHz);
    else if (!BiosClock &&
        !Gen3FindPll(Gen3PllLimits(Pineview, Panel, (Dev->PanelPort & GEN3_LVDS_CLOCK_B) != 0, ClockKHz),
                     ClockKHz, &Pll))
    {
        IGFX_LOG_ERR("Gen3SetMode: Failed to find DPLL parameters for %lu kHz", ClockKHz);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Gen3SetMode: picture %lu, ports %lx", Pipe, Ports);
    IGFX_LOG_INFO("Gen3SetMode: %lux%lu (clk=%lu kHz -> actual=%lu kHz, N=%lu M1=%lu M2=%lu P1=%lu P2=%lu, stride=%lu, off=0x%X)",
                  Timing->HActive, Timing->VActive,
                  WireKHz, BiosClock ? WireKHz : Pll.DotKHz,
                  Pll.N, Pll.M1, Pll.M2, Pll.P1, Pll.P2,
                  Timing->Pitch, Timing->FbOffset);

    Gen3StopSelfRefresh(Dev); // Two pictures need memory at all times

    // A port shows one picture. The other pipe stops if it has nothing left to do.
    if (Other && Other->ModeSet)
    {
        if (Other->Unused || !(Other->Ports & ~Ports)) Gen3HaltPipe(Dev, Other);
        else
        {
            Gen3DarkPorts(Dev, Other->Ports & Ports);
            Other->Ports &= ~Ports;
        }
    }

    P->ModeSet = P->Unused = FALSE;
    Gen3CursorAllow(Dev, P, FALSE);
    Gen3OverlayAllow(Dev, P, FALSE);

    // The BIOS may have lit any port from either pipe. Only the other picture keeps its own.
    const ULONG OtherPorts = Other && Other->ModeSet ? Other->Ports : 0;
    Gen3DarkPorts(Dev, GEN3_ALL_PORTS & ~OtherPorts);

    // 1. Disable the plane, then the pipe before reprogramming DPLL and timings
    Gen3PlaneOff(Dev, P->PlaneBase);
    if (Gen3PipeOff(Dev, P->PipeB)) Gen3LetGo(Dev, P);

    // Stop whatever else the BIOS left on.
    if (!OtherPorts) Gen3PlaneOff(Dev, GEN3_PLANE_B - P->PlaneBase);

    // 3. Ensure legacy VGA display is disabled. The sequencer must blank first.
    ULONG VgaCntrl = IntelRead32(Dev, INTEL_REG_VGACNTRL);
    if (!(VgaCntrl & GEN3_VGA_DISP_DISABLE))
    {
        WRITE_PORT_UCHAR((PUCHAR)0x3C4, 1);
        const UCHAR Sr1 = READ_PORT_UCHAR((PUCHAR)0x3C5);
        WRITE_PORT_UCHAR((PUCHAR)0x3C5, (UCHAR)(Sr1 | 0x20));
        KeStallExecutionProcessor(300);
    }
    IntelWrite32(Dev, INTEL_REG_VGACNTRL, VgaCntrl | GEN3_VGA_DISP_DISABLE);
    IntelPostingRead32(Dev, INTEL_REG_VGACNTRL);

    if (!OtherPorts) Gen3PipeAndClockOff(Dev, !P->PipeB);

    // 4. Program the FP0 / FP1 divisors
    const ULONG FpVal = BiosClock ? Dev->PanelDivisors : Gen3PllDivisors(Pineview, Pll);
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_FPA0), FpVal);
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_FPA1), FpVal);

    // 5. Program the DPLL and wait 150 us for PLL warmup
    ULONG P1Shift = Dev->ChipInfo->IsPineview ? GEN3_DPLL_P1_DIV_SHIFT_PNV : GEN3_DPLL_P1_DIV_SHIFT;
    ULONG DpllVal = GEN3_DPLL_VCO_ENABLE
                  | GEN3_DPLL_VGA_MODE_DIS
                  | (SdvoTv ? GEN3_DPLL_REF_SEL_TVCLKIN : GEN3_DPLL_REF_SEL_DREFCLK);
    if (BiosClock) DpllVal |= Dev->PanelDpll;
    else DpllVal |= (Panel ? GEN3_DPLL_MODE_LVDS : GEN3_DPLL_MODE_DAC_SERIAL)
                  | ((Pll.P2 == 5 || Pll.P2 == 7) ? GEN3_DPLL_P2_FAST : 0)
                  | ((1u << (Pll.P1 - 1)) << P1Shift);
    if (Sdvo)
    {
        DpllVal |= GEN3_DPLL_SDVO_HIGH_SPEED;
        if (Dev->ChipInfo->HasDpllMultiplier) DpllVal |= (Multiplier - 1) << GEN3_DPLL_SDVO_MULTIPLIER_SHIFT;
    }

    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A), DpllVal & ~GEN3_DPLL_VCO_ENABLE);
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A));
    KeStallExecutionProcessor(150);

    // The PLL works differently for a panel, so its port has to be on first.
    if (Panel) Gen3PanelPort(Dev, Fit.Border);

    // The pixel multiplier only latches while the PLL runs, so write the value
    // again. Otherwise the previous mode's multiplier stays and the refresh rate is wrong.
    for (ULONG Pass = 0; Pass < 2; ++Pass)
    {
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A), DpllVal);
        IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A));
        KeStallExecutionProcessor(150);
    }

    // 6. Program the horizontal & vertical timings of the pipe
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A), ((Wire.HTotal - 1) << 16) | (Wire.HActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HBLANK_A), ((Wire.HBlankEnd - 1) << 16) | (Wire.HBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A),  ((Wire.HSyncEnd - 1) << 16) | (Wire.HSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A), ((Wire.VTotal - 1) << 16) | (Wire.VActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VBLANK_A), ((Wire.VBlankEnd - 1) << 16) | (Wire.VBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A),  ((Wire.VSyncEnd - 1) << 16) | (Wire.VSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC), ((ScreenWidth - 1) << 16) | (ScreenHeight - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_BCLRPAT_A), 0); // Black

    // The encoder needs its timings before the link starts.
    const INTEL_DISPLAY_TIMING Whole = Gen3WholeTiming(*Link);
    if (Sdvo) Gen3SdvoProgram(Dev, P->PipeB, SdvoTv ? Timing : &Whole, Multiplier);
    if (ChipTv) Gen3TvProgram(Dev, P->PipeB, Timing);
    if (Panel) Gen3PanelFit(Dev, &Fit);
    P->WireKHz = WireKHz;
    P->WireBytes = ScreenBits / 8;
    Gen3SetFifo(Dev);

    // 7. Enable the pipe
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF),
                 GEN3_PIPECONF_ENABLE | (DoubleWide ? GEN3_PIPECONF_DOUBLE_WIDE : 0));
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF));
    Gen3SleepMs(5);

    // 8. Program the analog port with mode sync polarities, unless the other picture is there.
    ULONG AdpaVal = (Ports & INTEL_PORT_VGA ? GEN3_ADPA_DAC_ENABLE : 0) |
                    (P->PipeB && !Panel ? GEN3_ADPA_PIPE_SELECT_B : GEN3_ADPA_PIPE_SELECT_A);
    if (Link->HSyncPositive)
    {
        AdpaVal |= GEN3_ADPA_HSYNC_ACTIVE_HIGH;
    }
    if (Link->VSyncPositive)
    {
        AdpaVal |= GEN3_ADPA_VSYNC_ACTIVE_HIGH;
    }
    if (!(OtherPorts & INTEL_PORT_VGA))
    {
        IntelWrite32(Dev, INTEL_REG_ADPA, AdpaVal);
        IntelPostingRead32(Dev, INTEL_REG_ADPA);
    }

    // 9. Program the primary plane (linear). The memory at FbOffset is not the picture yet, so the
    // plane stays black until SetVidPnSourceAddress.
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE), ScreenPitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASIZE), ((ScreenHeight - 1) << 16) | (ScreenWidth - 1));
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPAPOS), 0);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR),
                 GEN3_DISPPLANE_GAMMA_ENABLE |
                     (P->PipeB ? GEN3_DISPPLANE_SEL_PIPE_B : GEN3_DISPPLANE_SEL_PIPE_A) |
                     (ScreenBits == 16 ? GEN3_DISPPLANE_BGRX565 : GEN3_DISPPLANE_BGRX888));
    LARGE_INTEGER Frequency;
    KeQueryPerformanceCounter(&Frequency);
    P->HActive = Timing->HActive;
    P->VActive = Timing->VActive;
    P->ScanLines = Wire.VBlankStart;
    P->VBlankTicks = Frequency.QuadPart * (Wire.VBlankEnd - Wire.VBlankStart) * Wire.HTotal /
                       ((LONGLONG)Link->PixelClockKHz * 1000);
    P->ScanPitch = Timing->Pitch;
    P->ScanBits = Timing->BitsPerPixel;
    const GEN3_PLACE Place = Gen3PlacePicture(Timing->HActive, Timing->VActive, ScreenWidth, ScreenHeight);
    P->PlaceX = Place.X;
    P->PlaceY = Place.Y;
    P->PlaceWidth = Place.Width;
    P->PlaceHeight = Place.Height;
    P->ScreenWidth = ScreenWidth;
    P->ScreenHeight = ScreenHeight;
    Gen3ScaleFlips(Dev, P, FALSE);
    Gen3ResetFlip(Dev, P, Timing->FbOffset);
    if (Dev->ShadowPipe == Pipe) Gen3ReleaseShadow(Dev); // Made for the old mode
    if (Scaled)
    {
        // The plane is off. What the last mode left there would show beside the picture.
        for (ULONG Waited = 0; Waited < 100 && Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] != Dev->CopySequence; ++Waited) Gen3SleepMs(1);
        RtlZeroMemory(Dev->ScaleCpuBase, 2 * Dev->ScaleSize);
        Gen3ScaleFlips(Dev, P, TRUE);
        Gen3ResetFlip(Dev, P, Timing->FbOffset);
        IGFX_LOG_INFO("Scaled to %lux%lu at %lu,%lu on %lux%lu", Place.Width, Place.Height, Place.X, Place.Y, ScreenWidth, ScreenHeight);
    }
    Dev->ShadowFailed = FALSE;

    if (Sdvo) Gen3SdvoEnable(Dev);
    if (ChipTv) Gen3TvEnable(Dev);
    if (Panel) Gen3PanelPower(Dev, TRUE);
    Dev->PortsOn |= Ports;
    P->Ports = Ports;
    P->Mode = *Timing;
    P->ModeSet = TRUE;
    P->PlaneWaits = TRUE;
    Gen3WritePalette(Dev, P); // While the plane is still black
    if (OtherPorts) Gen3WritePalette(Dev, Other); // It may have lost a monitor.
    Gen3CursorAllow(Dev, P, TRUE);
    Gen3OverlayAllow(Dev, P, TRUE);
    Gen3DumpState(Dev);
    return STATUS_SUCCESS;
}

// After Gen3Reset. Windows sends work again and still counts on the mode.
static NTSTATUS Gen3Restart(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    NTSTATUS Status = STATUS_SUCCESS;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        if (!P->ResetMode) continue;
        P->ResetMode = FALSE;
        if (P->ModeSet) continue; // Windows was faster
        const INTEL_DISPLAY_TIMING Timing = P->Mode;
        const ULONG Ports = P->Ports;
        const BOOLEAN Unused = P->Unused;
        const NTSTATUS Set = Gen3SetMode(Dev, i, Ports, &Timing);
        if (!NT_SUCCESS(Set))
        {
            Status = Set;
            continue;
        }
        P->Unused = Unused;
        if (Ports & ~Dev->ResetPorts) Gen3SetOutput(Dev, Ports & ~Dev->ResetPorts, FALSE);
    }
    return Status;
}

static NTSTATUS Gen3SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate);

// Sets the mode anew while Windows goes on with its picture
static NTSTATUS Gen3SetAgain(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Ports, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    const INTEL_DISPLAY_TIMING Next = *Timing; // It may be P->Mode
    const BOOLEAN Visible = (IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE) != 0;
    const ULONG Offset = P->Flip.Front.Surface, Pitch = P->Flip.Front.Pitch;
    P->ModeSet = FALSE;
    const NTSTATUS Status = Gen3SetMode(Dev, Pipe, Ports, &Next);
    if (NT_SUCCESS(Status) && Visible) Gen3SetPrimarySurface(Dev, Pipe, Offset, Pitch, FALSE);
    return Status;
}

// Moves the picture without a new signal, so that the monitor stays on while the user looks for the
// right place. FALSE if this change needs more than that.
static BOOLEAN Gen3MovePicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if (Dev->Fixed || (P->Ports & ~(INTEL_PORT_VGA | INTEL_PORT_DVI))) return FALSE;
    const INTEL_DISPLAY_TIMING Was = Gen3WholeTiming(P->Mode), Whole = Gen3WholeTiming(*Timing);
    INTEL_DISPLAY_TIMING Same = P->Mode;
    Same.Left = Timing->Left;
    Same.Right = Timing->Right;
    Same.Top = Timing->Top;
    Same.Bottom = Timing->Bottom;
    Same.HSyncStart = Timing->HSyncStart;
    Same.HSyncEnd = Timing->HSyncEnd;
    Same.VSyncStart = Timing->VSyncStart;
    Same.VSyncEnd = Timing->VSyncEnd;
    if (!Gen3HasMode(Dev, P, &P->Mode) || Whole.HActive != Was.HActive || Whole.VActive != Was.VActive) return FALSE;
    // The encoder for DVI knows where the sync is in the whole signal.
    if ((P->Ports & INTEL_PORT_DVI) && (Whole.HSyncStart != Was.HSyncStart || Whole.HSyncEnd != Was.HSyncEnd ||
                                        Whole.VSyncStart != Was.VSyncStart || Whole.VSyncEnd != Was.VSyncEnd)) return FALSE;
    const INTEL_DISPLAY_TIMING Before = P->Mode;
    P->Mode = Same;
    const BOOLEAN Enough = Gen3HasMode(Dev, P, Timing);
    P->Mode = Before;
    if (!Enough) return FALSE;

    // In the upper half of the picture, so that no pulse is lost
    const GEN3_PIPE_TIMING Wire = Gen3PipeTiming(Same);
    for (ULONG Waited = 0; Waited < 50000; Waited += 50)
    {
        if ((IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK) < Same.VActive / 2) break;
        KeStallExecutionProcessor(50);
    }
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VBLANK_A), ((Wire.VBlankEnd - 1) << 16) | (Wire.VBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A),  ((Wire.VSyncEnd - 1) << 16) | (Wire.VSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HBLANK_A), ((Wire.HBlankEnd - 1) << 16) | (Wire.HBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A),  ((Wire.HSyncEnd - 1) << 16) | (Wire.HSyncStart - 1));
    // The pipe keeps its old timing until somebody writes this register, even with the same value.
    const ULONG Conf = Gen3PipeReg(P, INTEL_REG_PIPEACONF);
    IntelWrite32(Dev, Conf, IntelRead32(Dev, Conf));
    IntelPostingRead32(Dev, Conf);
    P->ScanLines = Wire.VBlankStart;
    P->Mode = Same;
    return TRUE;
}

static NTSTATUS Gen3Retime(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet || !Dev->Powered) return STATUS_DEVICE_NOT_READY;
    const INTEL_DISPLAY_TIMING Before = P->Mode;
    const ULONG Ports = P->Ports, Dark = Ports & ~Dev->PortsOn;
    const BOOLEAN Unused = P->Unused;
    if (Timing->HActive != Before.HActive || Timing->VActive != Before.VActive) return STATUS_INVALID_PARAMETER;
    INTEL_DISPLAY_TIMING Next = *Timing;
    Next.Pitch = Before.Pitch;
    Next.BitsPerPixel = Before.BitsPerPixel;
    Next.FbOffset = Before.FbOffset;
    if (Gen3MovePicture(Dev, P, &Next)) return STATUS_SUCCESS;
    const NTSTATUS Status = Gen3SetAgain(Dev, Pipe, Ports, &Next);
    if (!NT_SUCCESS(Status) && !NT_SUCCESS(Gen3SetAgain(Dev, Pipe, Ports, &Before))) return Status;
    P->Unused = Unused;
    if (Dark) Gen3SetOutput(Dev, Dark, FALSE);
    return Status;
}

static INTEL_MONITOR Gen3FindTv(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    INTEL_MONITOR Tv;
    RtlZeroMemory(&Tv, sizeof(Tv));
    Tv.Connected = Gen3TvLook(Dev) != INTEL_TV_NONE;
    Tv.Cable = Dev->TvCable;
    return Tv;
}

static BOOLEAN Gen3FindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL || !Dev->Powered) return FALSE;
    if (Dev->Panel)
    {
        Monitors[0].Connected = TRUE;
        Monitors[0].HasEdid = NT_SUCCESS(Gen3ReadPanelEdid(Dev, Monitors[0].Edid));
        if (Dev->PipeCount > 1) Monitors[1] = Gen3FindTv(Dev);
        return TRUE;
    }
    INTEL_MONITOR Vga, Dvi;
    Gen3LookAtPorts(Dev, &Vga, &Dvi);
    if (Dev->PipeCount > 1 && Dev->Tv != INTEL_TV_NOWHERE) Dvi = Gen3FindTv(Dev);
    if (!Vga.Connected && !Dvi.Connected) return FALSE;
    if (Dev->PipeCount > 1)
    {
        Monitors[0] = Dvi; // Or the TV
        Monitors[1] = Vga;
        return TRUE;
    }
    const BOOLEAN IsDvi = Dev->MonitorPorts[0] == INTEL_PORT_DVI;
    Monitors[0] = IsDvi ? Dvi : Vga;
    if (Monitors[0].HasEdid || !IntelHasDvi(Dev) || !(IsDvi ? Vga : Dvi).HasEdid) return Monitors[0].Connected;

    // Windows knows one output and may keep the mode, so the picture moves to the new monitor by itself.
    INTEL_PIPE* P = &Dev->Pipes[0];
    const ULONG Port = IsDvi ? INTEL_PORT_VGA : INTEL_PORT_DVI;
    Monitors[0] = IsDvi ? Vga : Dvi;
    Gen3SetOutput(Dev, Dev->MonitorPorts[0], FALSE);
    Dev->MonitorPorts[0] = Port;
    if (P->ModeSet) Gen3SetAgain(Dev, 0, Port, &P->Mode);

    return TRUE;
}

// For screens that only show one mode well. The surfaces stay, so a mode change cannot fail for want of memory.
static NTSTATUS Gen3FixTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    const ULONG Pitch = IgfxPitch(Timing->HActive * 4);
    const ULONG Size = (ULONG)ROUND_TO_PAGES(Pitch * Timing->VActive);
    if (Dev->Panel || Dev->Fixed || !Dev->ShadowArea || Size > GEN3_SHADOW_MAX) return STATUS_NOT_SUPPORTED;
    PHYSICAL_ADDRESS Low, High, Skip;
    Low.QuadPart = Skip.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    PMDL Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, 2 * Size, MmWriteCombined, MM_ALLOCATE_FULLY_REQUIRED);
    if (Mdl == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    Dev->ScaleCpuBase = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmWriteCombined, NULL, FALSE, NormalPagePriority);
    if (Dev->ScaleCpuBase == NULL)
    {
        MmFreePagesFromMdl(Mdl);
        ExFreePool(Mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Gen3GttMapPages(Dev, Dev->ShadowArea, Mdl, 0, (2 * Size) >> PAGE_SHIFT, FALSE);
    Dev->ScaleMdl = Mdl;
    Dev->ScaleSize = Size;
    Dev->FixedTiming = *Timing;
    Dev->FixedTiming.Pitch = Pitch;
    Dev->FixedTiming.BitsPerPixel = 32;
    Dev->Fixed = TRUE;
    // The private surfaces are for one picture. It goes where the monitor is.
    Dev->PipeCount = 1;
    INTEL_MONITOR Vga, Dvi;
    Gen3LookAtPorts(Dev, &Vga, &Dvi);
    Dev->MonitorPorts[0] = Dvi.HasEdid ? INTEL_PORT_DVI : INTEL_PORT_VGA;
    Dev->MonitorPorts[1] = 0;
    return STATUS_SUCCESS;
}

// A program flips faster than the screen. Get it two private surfaces of the screen's size.
static VOID Gen3ReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (P->Scaled || !P->ModeSet) return;
    ExAcquireFastMutex(&Dev->ShadowMutex);
    const ULONG Size = (ULONG)ROUND_TO_PAGES(P->ScanPitch * P->VActive);
    if (Dev->ShadowArea && !Dev->ShadowSize && !Dev->ShadowFailed && Dev->Powered && Size)
    {
        PHYSICAL_ADDRESS Low, High, Skip;
        Low.QuadPart = Skip.QuadPart = 0;
        High.QuadPart = 0xFFFFFFFFULL;
        PMDL Mdl = Size + Dev->ScaleSize > GEN3_SHADOW_MAX ? NULL :
                   MmAllocatePagesForMdlEx(Low, High, Skip, 2 * Size, MmWriteCombined,
                                           MM_ALLOCATE_FULLY_REQUIRED | MM_DONT_ZERO_ALLOCATION);
        if (Mdl != NULL)
        {
            Gen3GttMapPages(Dev, Gen3ShadowStart(Dev), Mdl, 0, (2 * Size) >> PAGE_SHIFT, FALSE);
            Dev->ShadowMdl = Mdl;
            Dev->ShadowSize = Size;
            Dev->ShadowPipe = Pipe;
            Gen3StartShadow(Dev, P);
        }
        else
        {
            Dev->ShadowFailed = TRUE;
        }
        IGFX_LOG_INFO("Private surfaces of 2 x %lu KB for fast flips: %s", Size / 1024, Mdl ? "ready" : "none");
    }
    ExReleaseFastMutex(&Dev->ShadowMutex);
}

static VOID Gen3ReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ExAcquireFastMutex(&Dev->ShadowMutex);
    if (Dev->ShadowSize && Dev->Powered)
    {
        Gen3RestoreFront(Dev);
        Gen3StopShadow(Dev);
        ULONG Waited = 0;
        while (Gen3ShadowBusy(Dev) && Waited < 100)
        {
            Gen3SleepMs(1);
            ++Waited;
        }
        if (Waited < 100)
        {
            IGFX_LOG_INFO("Private surfaces released, %lu copies and %lu waits so far", Dev->Copies, Dev->RingHolds);
            Gen3GttUnmapPages(Dev, Gen3ShadowStart(Dev), (2 * Dev->ShadowSize) >> PAGE_SHIFT);
            MmFreePagesFromMdl(Dev->ShadowMdl);
            ExFreePool(Dev->ShadowMdl);
            Dev->ShadowMdl = NULL;
            Dev->ShadowSize = 0;
        }
        else
        {
            IGFX_LOG_WARN("The private surfaces are still in use");
            INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
            if (Dev->ShadowSize >= ROUND_TO_PAGES(P->ScanPitch * P->VActive)) Gen3StartShadow(Dev, P);
        }
    }
    ExReleaseFastMutex(&Dev->ShadowMutex);
}

#pragma code_seg(push)
#pragma code_seg()
// Non-paged Gen 3 hardware ops

// The interrupt handler takes this lock as well.
static KIRQL Gen3LockFlip(_Inout_ INTEL_HW_DEVICE* Dev)
{
    KIRQL OldIrql;
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
    return OldIrql;
}

static VOID Gen3UnlockFlip(_Inout_ INTEL_HW_DEVICE* Dev, _In_ KIRQL OldIrql)
{
    KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    KeLowerIrql(OldIrql);
}

static __inline BOOLEAN Gen3VBlankWanted(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return Dev->VSyncEnabled || P->Flip.Watch;
}

// Any pipe can hold the ring. It goes on when none of them does.
static __inline BOOLEAN Gen3RingHeld(_In_ const INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
        if (Dev->Pipes[i].Flip.Held) return TRUE;
    return FALSE;
}

// With FlipLock held. The commands themselves are already in memory.
static VOID Gen3StartRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Gen3RingHeld(Dev)) IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, Dev->RingReady & GEN3_RING_TAIL_ADDR_MASK);
}

// With FlipLock held. What this pipe waited for has happened.
static VOID Gen3Unhold(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    if (!P->Flip.Held) return;
    P->Flip.Held = FALSE;
    Gen3StartRing(Dev);
}

static VOID Gen3LetGo(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    Gen3Unhold(Dev, P);
    Gen3UnlockFlip(Dev, OldIrql);
}

VOID Gen3StopSubmission(_Inout_ INTEL_HW_DEVICE* Dev)
{
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    Dev->SubmissionStopped = TRUE;
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
}

VOID Gen3ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3Unhold(Dev, &Dev->Pipes[i]);
    Gen3UnlockFlip(Dev, OldIrql);
}

// With FlipLock held
static VOID Gen3WatchFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    if (Gen3VBlankWanted(Dev, P)) return;
    // Nobody followed the flips until now. The last one is on the screen.
    P->Flip.Shown = P->Flip.Primary;
    P->Flip.Late = FALSE;
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT), GEN3_PIPESTAT_VBLANK_ENABLE | GEN3_PIPESTAT_VBLANK_STATUS);
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
}

// With FlipLock held
static VOID Gen3ShowPicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture)
{
    const ULONG Before = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    const ULONG Pitch = Gen3FlipPitch(P->Flip, Picture);
    if (Pitch) IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE), Pitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPABASE), Picture.Offset);
    IntelPostingRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPABASE));
    // Has this frame's switch already happened, with its interrupt still to come?
    // Then that interrupt must not report the new address.
    const ULONG After = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    BOOLEAN Late = (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT)) & GEN3_PIPESTAT_VBLANK_STATUS) != 0;
    if (!Late && (After + 1 >= P->ScanLines || After < Before))
        Late = KeQueryPerformanceCounter(NULL).QuadPart - P->VSyncTime > P->VBlankTicks;
    if (!Gen3VBlankWanted(Dev, P)) Late = FALSE;
    if (Late) Dev->LateFlips++;
    Gen3FlipWritten(P->Flip, Picture, Late != FALSE);
}

// The mode has changed. Nothing before it counts.
static VOID Gen3ResetFlip(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ ULONG Offset)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    Gen3FlipReset(P->Flip, Offset, P->ScanPitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPABASE), P->Flip.Primary.Offset);
    IntelPostingRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPABASE));
    Gen3Unhold(Dev, P);
    Gen3UnlockFlip(Dev, OldIrql);
}

// The plane is off, and stays so. Nothing may wait for it.
static VOID Gen3StopFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    GEN3_FLIP& f = P->Flip;
    Gen3FlipReset(f, f.Front.Surface, P->ScanPitch);
    f.Primary.Offset = f.Shown.Offset = ~0u;
    f.Watch = 0;
    f.ShadowWanted = FALSE;
    Gen3Unhold(Dev, P);
    Gen3UnlockFlip(Dev, OldIrql);
}

// The ring is off, and a copy in it is lost. The next interrupt asks for another one.
static VOID Gen3DropCopy(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].Flip.Copy.Offset = 0;
    Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] = Dev->CopySequence;
    Gen3UnlockFlip(Dev, OldIrql);
}

// Before Gen3ResetFlip, with the plane off
static VOID Gen3ScaleFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN On)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    if (On)
    {
        P->Flip.Shadow[0] = Dev->ShadowArea;
        P->Flip.Shadow[1] = Dev->ShadowArea + Dev->ScaleSize;
        P->Flip.Scaled = Dev->FixedTiming.Pitch;
    }
    else if (P->Flip.Scaled) P->Flip.Scaled = P->Flip.Shadow[0] = P->Flip.Shadow[1] = 0;
    P->Scaled = On;
    Gen3UnlockFlip(Dev, OldIrql);
}

static VOID Gen3StartShadow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    P->Flip.Shadow[0] = Gen3ShadowStart(Dev);
    P->Flip.Shadow[1] = Gen3ShadowStart(Dev) + Dev->ShadowSize;
    P->Flip.ShadowWanted = FALSE;
    Gen3UnlockFlip(Dev, OldIrql);
}

// From now on the surfaces of Windows are shown directly.
static VOID Gen3StopShadow(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
    GEN3_FLIP& f = P->Flip;
    Gen3WatchFlips(Dev, P);
    f.Watch = max(f.Watch, 10u);
    f.Shadow[0] = f.Shadow[1] = f.Fast = 0;
    f.CopyWanted = f.ShadowWanted = FALSE;
    f.Copy.Offset = 0;
    if (f.Primary.Offset != f.Front.Offset) Gen3ShowPicture(Dev, P, f.Front);
    if (Gen3FlipCanRelease(f)) Gen3Unhold(Dev, P);
    Gen3UnlockFlip(Dev, OldIrql);
}

// The last copy of this pipe, or a later one, is done.
static __inline BOOLEAN Gen3CopyDone(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    return (LONG)(Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] - P->CopySequence) >= 0;
}

static BOOLEAN Gen3ShadowBusy(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    const INTEL_PIPE* P = &Dev->Pipes[Dev->ShadowPipe];
    const BOOLEAN Busy = !Gen3CopyDone(Dev, P) ||
        (Gen3PipeRuns(Dev, P) &&
         (Gen3OnDisplay(P->Flip, Gen3ShadowStart(Dev)) || Gen3OnDisplay(P->Flip, Gen3ShadowStart(Dev) + Dev->ShadowSize)));
    Gen3UnlockFlip(Dev, OldIrql);
    return Busy;
}

static NTSTATUS Gen3SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                      _In_    ULONG            Pipe,
                                      _In_    ULONG            Offset,
                                      _In_    ULONG            Pitch,
                                      _In_    BOOLEAN          Immediate)
{
    if ((Dev->MmioBase == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Pitch == 0) Pitch = P->ScanPitch;
    const ULONG Control = Gen3PlaneReg(P, INTEL_REG_DSPACNTR), Base = Gen3PlaneReg(P, INTEL_REG_DSPABASE);
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    if (Immediate || P->Scaled) Gen3WatchFlips(Dev, P);
    // Takes effect together with the address
    const BOOLEAN Enable = P->PlaneWaits;
    if (Enable) IntelWrite32(Dev, Control, IntelRead32(Dev, Control) | GEN3_DISPPLANE_ENABLE);
    P->PlaneWaits = FALSE;
    if (Gen3FlipTo(P->Flip, Offset, Pitch, Immediate != FALSE, Pitch == P->ScanPitch))
        Gen3ShowPicture(Dev, P, P->Flip.Front);
    else if (Enable) IntelWrite32(Dev, Base, IntelRead32(Dev, Base));
    if (Gen3FlipCanRelease(P->Flip)) Gen3Unhold(Dev, P);
    Gen3UnlockFlip(Dev, OldIrql);

    return STATUS_SUCCESS;
}

static VOID Gen3ShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible)
{
    if (Dev->MmioBase == NULL) return;
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Visible && Dev->PipeCount > 1 && !P->ModeSet) return; // Stopped. Its plane has no pipe.
    P->PlaneWaits = FALSE;
    Gen3CursorAllow(Dev, P, Visible);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) Gen3OverlayAllow(Dev, P, Visible);
    const ULONG Address = Gen3PlaneReg(P, INTEL_REG_DSPACNTR), Base = Gen3PlaneReg(P, INTEL_REG_DSPABASE);
    const ULONG Control = IntelRead32(Dev, Address);
    const ULONG Wanted = Visible ? (Control | GEN3_DISPPLANE_ENABLE) : (Control & ~GEN3_DISPPLANE_ENABLE);
    if (Wanted == Control) return;
    // The address write makes the new state take effect at the next frame.
    IntelWrite32(Dev, Address, Wanted);
    IntelWrite32(Dev, Base, IntelRead32(Dev, Base));
    IntelPostingRead32(Dev, Base);
}

// Windows may still change the page table while the chip sleeps. Then the copy counts.
static volatile ULONG* Gen3Gtt(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->Powered ? Dev->GttBase : Dev->SavedGtt;
}

static NTSTATUS Gen3GttMapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                                _In_    ULONG            ApertureByteOffset,
                                _In_    PMDL             Mdl,
                                _In_    ULONG            MdlPageOffset,
                                _In_    ULONG            PageCount,
                                _In_    BOOLEAN          Snooped)
{
    if ((Dev->GttBase == NULL) || (Mdl == NULL) || (PageCount == 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG StartPage = ApertureByteOffset >> PAGE_SHIFT;
    ULONG MaxPages  = (ULONG)min(Dev->GttSize / sizeof(ULONG), Dev->ApertureSize >> PAGE_SHIFT);
    if ((StartPage >= MaxPages) || (PageCount > (MaxPages - StartPage)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Gen3ForgetPictures(Dev, ApertureByteOffset, PageCount << PAGE_SHIFT, FALSE);
    volatile ULONG* Gtt = Gen3Gtt(Dev);
    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Mdl);
    const ULONGLONG Limit = IntelHighestAddress(Dev);
    ULONG Unreachable = 0;
    for (ULONG i = 0; i < PageCount; ++i)
    {
        const ULONGLONG Phys = (ULONGLONG)PfnArray[MdlPageOffset + i] << PAGE_SHIFT;
        ULONG Pte = Gen3PteAddress(Phys) | GEN3_GTT_PTE_VALID | (Snooped ? GEN3_GTT_PTE_SNOOPED : 0);
        if (Phys > Limit)
        {
            // Out of reach. An empty page is wrong, but memory of someone else would be worse.
            Pte = Dev->ScratchPagePte;
            ++Unreachable;
        }
        WRITE_REGISTER_ULONG(&Gtt[StartPage + i], Pte);
    }
    if (Unreachable) IGFX_LOG_ERR("Gen3GttMapPages: %lu pages are out of reach", Unreachable);

    // Posting read to flush GTT writes
    (VOID)READ_REGISTER_ULONG(&Gtt[StartPage + PageCount - 1]);
    return STATUS_SUCCESS;
}

static NTSTATUS Gen3GttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            ApertureByteOffset,
                                  _In_    ULONG            PageCount)
{
    if ((Dev->GttBase == NULL) || (PageCount == 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG StartPage = ApertureByteOffset >> PAGE_SHIFT;
    ULONG MaxPages  = (ULONG)min(Dev->GttSize / sizeof(ULONG), Dev->ApertureSize >> PAGE_SHIFT);
    if ((StartPage >= MaxPages) || (PageCount > (MaxPages - StartPage)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Gen3ForgetPictures(Dev, ApertureByteOffset, PageCount << PAGE_SHIFT, TRUE);
    volatile ULONG* Gtt = Gen3Gtt(Dev);
    for (ULONG i = 0; i < PageCount; ++i)
    {
        WRITE_REGISTER_ULONG(&Gtt[StartPage + i], Dev->ScratchPagePte);
    }

    // Posting read to flush GTT writes
    (VOID)READ_REGISTER_ULONG(&Gtt[StartPage + PageCount - 1]);
    return STATUS_SUCCESS;
}

static ULONG Gen3GetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    if (Dev->MmioBase == NULL)
    {
        return 0;
    }

    const INTEL_PIPE* P = &Dev->Pipes[Pipe];
    const ULONG Line = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    // A panel has more lines than a picture that is scaled up to it.
    if (P->ScanLines == P->VActive || !P->ScanLines) return Line;
    return Line >= P->ScanLines ? P->VActive + Line - P->ScanLines : Line * P->VActive / P->ScanLines;
}

static __inline VOID Gen3RingEmit(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Dword)
{
    Dev->RingCpuBase[(Dev->RingTail & GEN3_RING_MASK) >> 2] = Dword;
    Dev->RingTail = (Dev->RingTail + 4u) & GEN3_RING_MASK;
}

// With RingLock held. Copy the front picture to a private surface if that is wanted. Its fence
// tells the interrupt handler to show the copy. Restore: bring the front surface itself up to date.
static VOID Gen3EmitCopy(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Restore)
{
    GEN3_FLIP& f = P->Flip;
    if (!f.CopyWanted && !Restore) return;

    ULONG Packet[GEN3_TWIN_WORDS + 8];
    const ULONG Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
    if (Head >= GEN3_RING_SIZE ||
        Gen3FreeBytes(Head, Dev->RingTail) < sizeof(Packet) + Gen3WrapBytes(Dev->RingTail, sizeof(Packet))) return;

    KIRQL FlipIrql = Gen3LockFlip(Dev);
    // The other pipe may hold the ring. A copy would wait for that, and nobody expects it to.
    if (Restore && !f.Held && Gen3FlipTwin(f, f.Front.Surface))
        for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3Unhold(Dev, &Dev->Pipes[i]);
    const BOOLEAN Go = !Gen3RingHeld(Dev) && (Restore ? Gen3FlipRestore(f) : Gen3FlipCopy(f));
    const ULONG To = f.CopyTo;
    const GEN3_TWIN From = f.CopyFrom;
    const ULONG Sequence = Go ? ++Dev->CopySequence : 0;
    if (Go) P->CopySequence = Sequence;
    Gen3UnlockFlip(Dev, FlipIrql);
    if (!Go) return;

    ULONG Count = GEN3_PICTURE_WORDS;
    if (P->Scaled)
    {
        Gen3EncodeScaled(To, Dev->FixedTiming.Pitch, P->ScreenWidth, P->ScreenHeight, P->PlaceX, P->PlaceY, P->PlaceWidth,
                         P->PlaceHeight, From.Source, From.Layout, P->HActive, P->VActive, P->ScanBits == 16, Packet);
        Count = GEN3_TWIN_WORDS;
    }
    else if (From.Source == From.Surface)
        Gen3EncodePicture(To, From.Source, P->ScanPitch, P->HActive, P->VActive, P->ScanBits == 16, Packet);
    else
    {
        Gen3EncodeTwin(To, P->ScanPitch, From.Source, From.Layout & ~GEN3_TWIN_TILED, (From.Layout & GEN3_TWIN_TILED) != 0,
                       P->HActive, P->VActive, P->ScanBits == 16, Packet);
        Count = GEN3_TWIN_WORDS;
    }
    ULONG* Next = Packet + Count;
    *Next++ = GEN3_MI_FLUSH;
    *Next++ = GEN3_MI_NOOP;
    *Next++ = GEN3_MI_STORE_DWORD_INDEX;
    *Next++ = GEN3_HWS_COPY_INDEX << GEN3_MI_STORE_DWORD_INDEX_SHIFT;
    *Next++ = Sequence;
    *Next++ = GEN3_MI_NOOP;
    *Next++ = GEN3_MI_USER_INTERRUPT;
    *Next++ = GEN3_MI_NOOP;
    Count += 8;
    const ULONG Pad = Gen3WrapBytes(Dev->RingTail, Count * sizeof(ULONG));
    for (ULONG i = 0; i < Pad; i += 4) Gen3RingEmit(Dev, GEN3_MI_NOOP);
    for (ULONG i = 0; i < Count; ++i) Gen3RingEmit(Dev, Packet[i]);
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);

    FlipIrql = Gen3LockFlip(Dev);
    Dev->RingReady = Dev->RingTail;
    Gen3StartRing(Dev);
    Dev->Copies++;
    Gen3UnlockFlip(Dev, FlipIrql);
}

static VOID Gen3CopyPicture(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Dev->RingInitialized) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    if (!Dev->SubmissionStopped && Dev->Powered)
        for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3EmitCopy(Dev, &Dev->Pipes[i], FALSE);
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
}

BOOLEAN Gen3SwitchOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(Count) const ULONG* Packet, _In_ ULONG Count)
{
    if (!Dev->RingInitialized) return FALSE;
    const ULONG Fence[] = { GEN3_MI_STORE_DWORD_INDEX, GEN3_HWS_OVERLAY_INDEX << GEN3_MI_STORE_DWORD_INDEX_SHIFT,
                            ++Dev->OverlaySequence, GEN3_MI_NOOP };
    const ULONGLONG End = KeQueryInterruptTime() + 500 * 10000ULL;
    BOOLEAN Sent = FALSE;
    while (!Sent && KeQueryInterruptTime() < End)
    {
        KIRQL OldIrql;
        KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
        if (Dev->SubmissionStopped || !Dev->Powered)
        {
            KeReleaseSpinLock(&Dev->RingLock, OldIrql);
            return FALSE;
        }
        const ULONG Bytes = (Count + RTL_NUMBER_OF(Fence)) * sizeof(ULONG);
        const ULONG Pad = Gen3WrapBytes(Dev->RingTail, Bytes);
        const ULONG Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
        Sent = Head < GEN3_RING_SIZE && Gen3FreeBytes(Head, Dev->RingTail) >= Bytes + Pad;
        if (Sent)
        {
            for (ULONG i = 0; i < Pad; i += 4) Gen3RingEmit(Dev, GEN3_MI_NOOP);
            for (ULONG i = 0; i < Count; ++i) Gen3RingEmit(Dev, Packet[i]);
            for (ULONG i = 0; i < RTL_NUMBER_OF(Fence); ++i) Gen3RingEmit(Dev, Fence[i]);
            KeMemoryBarrier();
            if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
            const KIRQL FlipIrql = Gen3LockFlip(Dev);
            Dev->RingReady = Dev->RingTail;
            Gen3StartRing(Dev);
            Gen3UnlockFlip(Dev, FlipIrql);
        }
        KeReleaseSpinLock(&Dev->RingLock, OldIrql);
        if (!Sent) Gen3SleepMs(1);
    }
    // A GPU that hangs is about to be reset, and that must not wait for us.
    while (Sent && !*(volatile BOOLEAN*)&Dev->SubmissionStopped && KeQueryInterruptTime() < End)
    {
        if (Dev->HwsCpuBase[GEN3_HWS_OVERLAY_INDEX] == Dev->OverlaySequence) return TRUE;
        Gen3SleepMs(1);
    }
    return FALSE;
}

// The front surface may have an old picture, see GEN3_TWIN. Copy the right one to it and
// wait for that and any other copy. Not for longer than a few frames.
static VOID Gen3RestoreFront(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (!Dev->RingInitialized) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    if (!Dev->SubmissionStopped && Dev->Powered)
        for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3EmitCopy(Dev, &Dev->Pipes[i], TRUE);
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
    for (ULONG Waited = 0; Waited < 100 && Dev->Powered && !Dev->SubmissionStopped &&
                           Dev->HwsCpuBase[GEN3_HWS_COPY_INDEX] != Dev->CopySequence; ++Waited)
        Gen3SleepMs(1);
}

// Windows takes these addresses away from a surface. Bytes of it may hold a picture that
// only the driver knows is still needed.
static VOID Gen3ForgetPictures(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Offset, _In_ ULONG Bytes, _In_ BOOLEAN Restore)
{
    BOOLEAN Wait = FALSE;
    KIRQL OldIrql = Gen3LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        GEN3_FLIP& f = Dev->Pipes[i].Flip;
        const GEN3_TWIN* Front = Gen3FlipTwin(f, f.Front.Surface);
        const BOOLEAN Needed = Front && Front->Source - Offset < Bytes && Front->Surface - Offset >= Bytes && !Gen3FlipLost(f);
        const BOOLEAN Busy = Dev->HwsCpuBase && !Gen3CopyDone(Dev, &Dev->Pipes[i]) &&
                             (f.CopyFrom.Source - Offset < Bytes || f.CopyTo - Offset < Bytes);
        if (Needed || Busy) Wait = TRUE;
    }
    Gen3UnlockFlip(Dev, OldIrql);
    if (Restore && Wait && KeGetCurrentIrql() < DISPATCH_LEVEL) Gen3RestoreFront(Dev);

    OldIrql = Gen3LockFlip(Dev);
    for (ULONG p = 0; p < Dev->PipeCount; ++p)
    {
        GEN3_FLIP& f = Dev->Pipes[p].Flip;
        if (Dev->Pipes[p].Scaled && f.Front.Surface - Offset < Bytes) f.CopyWanted = FALSE;
        for (ULONG i = 0; i < RTL_NUMBER_OF(f.Twins); ++i)
        {
            GEN3_TWIN& t = f.Twins[i];
            if (t.Source - Offset < Bytes) t.Source = 0;
            if (t.Surface - Offset < Bytes) t.Surface = 0;
        }
    }
    Gen3UnlockFlip(Dev, OldIrql);
}

// With FlipLock held, for Gen3FlipVBlank
static BOOLEAN Gen3GpuWaits(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    if (!P->Flip.Held && !P->Flip.WouldWait) return FALSE;
    const ULONG Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
    if (P->Flip.Held) return Head == (IntelRead32(Dev, INTEL_REG_PRB0_TAIL) & GEN3_RING_TAIL_ADDR_MASK);
    const ULONG Done = (Head - P->WouldWaitStart) & GEN3_RING_MASK;
    return Done && Done <= ((Dev->RingReady - P->WouldWaitStart) & GEN3_RING_MASK);
}

// Can this copy of a finished picture be left out? Everything else that draws into an original
// makes it useless.
static BOOLEAN Gen3SkipPicture(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_BLT* Blt)
{
    const ULONG Base = Dev->VidMmApertureOffset;
    const INTEL_BLT_PICTURE& p = Blt->Picture;
    BOOLEAN Skip = FALSE;
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    if (p.Set && p.Pipe < Dev->PipeCount)
    {
        INTEL_PIPE* P = &Dev->Pipes[p.Pipe];
        Skip = Gen3FlipSkip(P->Flip, Base + p.PrimaryOffset, Base + p.OriginalOffset, p.Layout,
                            p.Pitch == P->ScanPitch && p.Width == P->HActive && p.Height == P->VActive &&
                            p.Bits == P->ScanBits);
    }
    else
        for (ULONG n = 0; n < Dev->PipeCount; ++n)
        {
            GEN3_FLIP& f = Dev->Pipes[n].Flip;
            for (ULONG i = 0; i < RTL_NUMBER_OF(f.Twins); ++i)
                if (f.Twins[i].Surface && f.Twins[i].Source && IntelBltWrites(*Blt, f.Twins[i].Source - Base))
                    Gen3FlipSpoil(f, f.Twins[i].Source);
        }
    Gen3UnlockFlip(Dev, OldIrql);
    return Skip;
}

// With FlipLock held. Does this submission, which begins at Start, have to wait for this screen?
static BOOLEAN Gen3MustHold(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_opt_ const INTEL_BLT* Blt, _In_ ULONG Start, _In_ BOOLEAN Skip)
{
    GEN3_FLIP& f = P->Flip;
    if (!Blt || !f.Watch || f.Held) return FALSE;
    const ULONG Base = Dev->VidMmApertureOffset;
    if (f.Fast && IntelBltWrites(*Blt, f.Direct - Base) && Gen3FlipWouldWait(f)) P->WouldWaitStart = Start;
    if (Skip) return FALSE;
    const ULONG Visible[] = { f.Shown.Offset, f.Primary.Offset, f.Late ? f.LateShown.Offset : f.Shown.Offset };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Visible); ++i)
    {
        // Nobody else draws into the private surfaces.
        if (Visible[i] < Base || Visible[i] - Base >= Dev->VidMmApertureSize) continue;
        if (IntelBltWrites(*Blt, Visible[i] - Base) && Gen3PipeRuns(Dev, P) && Gen3FlipMustHold(f, Visible[i])) return TRUE;
    }
    return FALSE;
}

static NTSTATUS Gen3SubmitPacket(INTEL_HW_DEVICE* Dev, ULONG FenceId, const INTEL_BLT* Blt,
                                  ULONG smokeBatch, ULONG fenceSlot = GEN3_HWS_FENCE_INDEX)
{
    if (!Dev->RingInitialized || (Dev->RingCpuBase == NULL) || (Dev->MmioBase == NULL))
    {
        return STATUS_DEVICE_NOT_READY;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &oldIrql);
    if (!smokeBatch && fenceSlot == GEN3_HWS_FENCE_INDEX) Dev->SubmittedFence = FenceId;
    if (Dev->SubmissionStopped)
    {
        KeReleaseSpinLock(&Dev->RingLock, oldIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    // Before anything can draw into the pictures
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3EmitCopy(Dev, &Dev->Pipes[i], FALSE);

    // Pad before wrapping so no instruction straddles the end of PRB0.
    ULONG draw[GEN3_SMOKE_STRIDE / sizeof(ULONG)];
    ULONG count = 0;
    bool exec = Blt && Blt->RenderOp == INTEL_RENDER_EXEC;
    const BOOLEAN skip = Blt && Gen3SkipPicture(Dev, Blt);
    if (skip) exec = false; // Only its fence
    else if (Blt && Blt->RenderOp && !exec)
    {
        const ULONG target = Dev->VidMmApertureOffset + Blt->Dst.Offset;
        if (Blt->RenderOp == INTEL_RENDER_BATCH)
        {
            static_assert(sizeof(draw) >= (IGFX_BATCH_MAX_WORDS + 1) * sizeof(ULONG), "Draw storage");
            count = Blt->Batch.Count;
            RtlCopyMemory(draw, Blt->Batch.Words, count * sizeof(ULONG));
            draw[Blt->Batch.RelocWord] = target;
        }
        else
            count = Gen3BuildDraw(draw, Blt->RenderOp == IGFX_SMOKE_TRIANGLE, target);
        if (count & 1) draw[count++] = GEN3_MI_NOOP;
    }
    // For a scheduled draw reserve the exact stream, MI_FLUSH pair and six fence words.
    const ULONG bytes = smokeBatch ? 32u : exec ? 48u + (Blt->VideoState ? 4u * (GEN3_VIDEO_LOAD + GEN3_VIDEO_UNLOAD) : 0) : count ? count * 4u + 32u : Gen3SubmissionBytes(skip ? NULL : Blt);
    const ULONG pad = Gen3WrapBytes(Dev->RingTail, bytes);
    ULONG head = 0;
    for (ULONG spin = 0; ; ++spin)
    {
        head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
        if (head < GEN3_RING_SIZE && Gen3FreeBytes(head, Dev->RingTail) >= bytes + pad)
            break;
        if (spin == 1000 && Gen3RingHeld(Dev))
        {
            Gen3ReleaseRing(Dev); // Held work fills the ring. Better a flash than a stop.
            spin = 0;
        }
        if (spin == 1000)
        {
            Dev->SubmissionStopped = TRUE;
            KeReleaseSpinLock(&Dev->RingLock, oldIrql);
            IGFX_LOG_ERR("PRB0 timeout head=%x tail=%x need=%lu fence=%lu",
                         head, Dev->RingTail, bytes + pad, FenceId);
            return STATUS_IO_TIMEOUT;
        }
        KeStallExecutionProcessor(1);
    }

    for (ULONG i = 0; i < pad; i += 4)
        Gen3RingEmit(Dev, GEN3_MI_NOOP);
    const ULONG start = Dev->RingTail;
#if DBG
    if (smokeBatch)
    {
        // Four QWORDs, private status slot. Never signal a VidSch completion.
        Gen3RingEmit(Dev, GEN3_SMOKE_START);
        Gen3RingEmit(Dev, smokeBatch | 1u); // Gen3 non-secure batch
        Gen3RingEmit(Dev, GEN3_MI_FLUSH);
        Gen3RingEmit(Dev, GEN3_MI_NOOP);
        Gen3RingEmit(Dev, GEN3_MI_STORE_DWORD_INDEX);
        Gen3RingEmit(Dev, GEN3_SMOKE_HWS << GEN3_MI_STORE_DWORD_INDEX_SHIFT);
        Gen3RingEmit(Dev, FenceId);
        Gen3RingEmit(Dev, GEN3_MI_NOOP);
    }
    else
#endif
    {
        if (count)
        {
            for (ULONG i = 0; i < count; ++i)
                Gen3RingEmit(Dev, draw[i]);
        }
        else if (exec)
        {
            // Drop stale texture data, then run the stream without privileges.
            Gen3RingEmit(Dev, GEN3_MI_FLUSH | 1u);
            Gen3RingEmit(Dev, GEN3_MI_NOOP);
            if (Blt->VideoState)
            {
                UINT32 packet[GEN3_VIDEO_LOAD];
                const ULONG n = Gen3VideoLoad(Blt->ExecAddress + Blt->VideoState, packet);
                for (ULONG i = 0; i < n; ++i)
                    Gen3RingEmit(Dev, packet[i]);
            }
            Gen3RingEmit(Dev, GEN3_MI_BATCH_BUFFER_START);
            Gen3RingEmit(Dev, Blt->ExecAddress | GEN3_BATCH_NON_SECURE);
        }
        else if (!skip && Blt && Blt->Count && Blt->Copy == INTEL_BLT_STRETCH)
        {
            ULONG packet[GEN3_STRETCH_STATE];
            ULONG n = Gen3StretchState(*Blt, Dev->VidMmApertureOffset, packet);
            for (ULONG i = 0; ; ++i)
            {
                for (ULONG j = 0; j < n; ++j)
                    Gen3RingEmit(Dev, packet[j]);
                if (i == Blt->Count) break;
                n = Gen3EncodeStretch(*Blt, i, packet);
            }
        }
        else if (!skip && Blt && Blt->Count)
        {
            for (ULONG i = 0; i < Blt->Count; ++i)
            {
                ULONG packet[8];
                ULONG n = Gen3EncodeBlt(*Blt, i, Dev->VidMmApertureOffset, packet);
                for (ULONG j = 0; j < n; ++j)
                    Gen3RingEmit(Dev, packet[j]);
            }
        }
        if (count || exec || (!skip && Blt && Blt->Count))
        {
            Gen3RingEmit(Dev, GEN3_MI_FLUSH);
            Gen3RingEmit(Dev, GEN3_MI_NOOP);
        }
        if (exec && Blt->VideoState)
        {
            UINT32 packet[GEN3_VIDEO_UNLOAD];
            const ULONG n = Gen3VideoUnload(packet);
            for (ULONG i = 0; i < n; ++i)
                Gen3RingEmit(Dev, packet[i]);
        }

        // Emit QWORD-aligned fence write to HWS_PGA + MI_USER_INTERRUPT
        Gen3RingEmit(Dev, GEN3_MI_STORE_DWORD_INDEX);
        Gen3RingEmit(Dev, fenceSlot << GEN3_MI_STORE_DWORD_INDEX_SHIFT);
        Gen3RingEmit(Dev, FenceId);
        Gen3RingEmit(Dev, GEN3_MI_NOOP);
        Gen3RingEmit(Dev, GEN3_MI_USER_INTERRUPT);
        Gen3RingEmit(Dev, GEN3_MI_NOOP);
    }

    // Flush WriteCombined ringbuffer writes before advancing PRB0_TAIL
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
    const KIRQL flipIrql = Gen3LockFlip(Dev);
    Dev->RingReady = Dev->RingTail;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
        if (Gen3MustHold(Dev, &Dev->Pipes[i], Blt, start, skip)) Dev->RingHolds++;
    Gen3StartRing(Dev);
    INTEL_PIPE* first = &Dev->Pipes[0]; // The only one that can be scaled
    if (first->Scaled && Blt && IntelBltWrites(*Blt, first->Flip.Front.Surface - Dev->VidMmApertureOffset))
    {
        Gen3WatchFlips(Dev, first);
        Gen3FlipDrawn(first->Flip);
    }
    Gen3UnlockFlip(Dev, flipIrql);
    if (first->Scaled) Gen3EmitCopy(Dev, first, FALSE);
    KeReleaseSpinLock(&Dev->RingLock, oldIrql);

    return STATUS_SUCCESS;
}

static NTSTATUS Gen3SubmitBlt(INTEL_HW_DEVICE* Dev, ULONG FenceId, const INTEL_BLT* Blt)
{
    return Gen3SubmitPacket(Dev, FenceId, Blt, 0);
}

// Gen 3 cannot interrupt a running batch. The ring drains in order, so once this
// marker lands every earlier submission has finished.
static NTSTATUS Gen3Preempt(INTEL_HW_DEVICE* Dev, ULONG PreemptionFenceId)
{
    return Gen3SubmitPacket(Dev, PreemptionFenceId, NULL, 0, GEN3_HWS_PREEMPT_INDEX);
}

#if DBG
static NTSTATUS Gen3Smoke(INTEL_HW_DEVICE* Dev, ULONG op, UINT32* pixels, UINT32* completed)
{
    if (!Dev->RingInitialized || !Dev->HwsCpuBase || Dev->ChipInfo->Generation != INTEL_GEN_3)
        return STATUS_NOT_SUPPORTED;
    if (InterlockedCompareExchange(&Dev->SmokeBusy, 1, 0)) return STATUS_DEVICE_BUSY;

    const ULONG batch = GEN3_SMOKE_BATCH + (op == IGFX_SMOKE_TRIANGLE ? GEN3_SMOKE_STRIDE : 0);
    ULONG token = ++Dev->SmokeSequence;
    if (!token) token = ++Dev->SmokeSequence;
    IGFX_LOG_INFO("Smoke op=%lu batch=%x target=%x token=%lu", op, batch, GEN3_SMOKE_TARGET, token);
    NTSTATUS status = Gen3SubmitPacket(Dev, token, NULL, batch);
    if (NT_SUCCESS(status))
    {
        status = STATUS_IO_TIMEOUT;
        // The escape runs at PASSIVE_LEVEL. Never hold RingLock while waiting.
        for (ULONG retry = 0; retry < 100; ++retry)
        {
            if (Dev->HwsCpuBase[GEN3_SMOKE_HWS] == token)
            {
                KeMemoryBarrier();
                volatile ULONG* target = Dev->RingCpuBase + (GEN3_RING_SIZE + PAGE_SIZE) / sizeof(ULONG);
                for (ULONG i = 0; i < IGFX_SMOKE_SIDE * IGFX_SMOKE_SIDE; ++i)
                    pixels[i] = target[i];
                *completed = token;
                status = STATUS_SUCCESS;
                break;
            }
            Gen3SleepMs(1);
        }
    }
    IGFX_LOG_INFO("Smoke token=%lu status=%x head=%x tail=%x", token, status,
                  IntelRead32(Dev, INTEL_REG_PRB0_HEAD), IntelRead32(Dev, INTEL_REG_PRB0_TAIL));
    InterlockedExchange(&Dev->SmokeBusy, 0);
    return status;
}
#endif

VOID Gen3EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable)
{
    if (Dev->MmioBase == NULL) return;
    const KIRQL OldIrql = Gen3LockFlip(Dev);
    Dev->VSyncEnabled = Enable;
    for (ULONG i = 0; i < Dev->PipeCount && Dev->Powered; ++i)
    {
        // While immediate flips are watched the source is on already, and a status must not get
        // lost. Without power it is set on the way up.
        const INTEL_PIPE* P = &Dev->Pipes[i];
        if (P->Flip.Watch) continue;
        // Also clears any status latched while the source was off.
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT),
                     (Enable ? GEN3_PIPESTAT_VBLANK_ENABLE : 0) | GEN3_PIPESTAT_VBLANK_STATUS);
        IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
    }
    Gen3UnlockFlip(Dev, OldIrql);
}

static BOOLEAN Gen3HandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents,
                                   _Out_ ULONG* OutCompletedFence)
{
    *OutEvents = 0;
    *OutCompletedFence = 0;

    // Other devices on the same line may interrupt while the chip sleeps.
    if (!Dev->RingInitialized || !Dev->Powered || (Dev->MmioBase == NULL) || (Dev->HwsCpuBase == NULL))
    {
        return FALSE;
    }

    ULONG Iir = IntelRead32(Dev, INTEL_REG_IIR);
    Iir &= GEN3_IRQ_USER_INTERRUPT | Gen3PipeEvents(Dev) | (Dev->MonitorIrq ? GEN3_IRQ_HOTPLUG : 0);
    if (Iir == 0)
    {
        return FALSE;
    }

    if (Iir & GEN3_IRQ_HOTPLUG)
    {
        IntelWrite32(Dev, INTEL_REG_HOTPLUG_STAT, IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT));
        InterlockedExchange(&Dev->MonitorEvents, 1);
        *OutEvents |= INTEL_HW_EVENT_MONITOR;
    }

    // PIPESTAT feeds IIR, so clear it first or the event is latched again.
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        if (!(Iir & Gen3PipeEvent(P))) continue;
        GEN3_FLIP_ACTION Action = GEN3_FLIP_NOTHING;
        KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
        const ULONG Stat = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT)) & GEN3_PIPESTAT_STATUS_MASK;
        const BOOLEAN VBlank = (Stat & GEN3_PIPESTAT_VBLANK_STATUS) && Gen3VBlankWanted(Dev, P);
        if (VBlank)
        {
            if (Dev->VSyncEnabled) *OutEvents |= i ? INTEL_HW_EVENT_VSYNC2 : INTEL_HW_EVENT_VSYNC;
            P->VSyncTime = KeQueryPerformanceCounter(NULL).QuadPart;
            Action = Gen3FlipVBlank(P->Flip, Gen3GpuWaits(Dev, P) != FALSE);
            if (Gen3FlipCanRelease(P->Flip)) Gen3Unhold(Dev, P);
        }
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT),
                     (Gen3VBlankWanted(Dev, P) ? GEN3_PIPESTAT_VBLANK_ENABLE : 0) | Stat);
        IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
        if (Action == GEN3_FLIP_SHOW)
        {
            Gen3ShowPicture(Dev, P, P->Flip.Front);
            if (Gen3FlipCanRelease(P->Flip)) Gen3Unhold(Dev, P);
        }
        if (Action == GEN3_FLIP_COPY) *OutEvents |= INTEL_HW_EVENT_COPY;
        KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    }
    IntelWrite32(Dev, INTEL_REG_IIR, Iir);
    IntelPostingRead32(Dev, INTEL_REG_IIR);

    if (Iir & GEN3_IRQ_USER_INTERRUPT)
    {
        Dev->IrqCount++;
        KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
        for (ULONG i = 0; i < Dev->PipeCount; ++i)
        {
            INTEL_PIPE* P = &Dev->Pipes[i];
            if (!P->Flip.Copy.Offset || !Gen3CopyDone(Dev, P)) continue;
            const GEN3_PICTURE Picture = P->Flip.Copy;
            P->Flip.Copy.Offset = 0;
            if (P->Scaled) Gen3WatchFlips(Dev, P);
            Gen3ShowPicture(Dev, P, Picture);
            if (Gen3FlipCanRelease(P->Flip)) Gen3Unhold(Dev, P);
        }
        KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
        // Read the marker first. If it has landed, so has every fence before it.
        const ULONG Preempted = Dev->HwsCpuBase[GEN3_HWS_PREEMPT_INDEX];
        KeMemoryBarrier();
        const ULONG Fence = Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX];
        *OutCompletedFence = Fence;
        // Interrupts can coalesce, so a later one may find nothing new.
        if (Fence != Dev->ReportedFence)
        {
            Dev->ReportedFence = Fence;
            *OutEvents |= INTEL_HW_EVENT_FENCE;
        }
        if (Preempted != Dev->ReportedPreempt)
        {
            Dev->ReportedPreempt = Preempted;
            *OutEvents |= INTEL_HW_EVENT_PREEMPT;
        }
    }

    return TRUE;
}

static ULONG Gen3ReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev)
{
    if ((Dev == NULL) || (Dev->HwsCpuBase == NULL))
    {
        return 0;
    }

    return Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX];
}

#pragma code_seg(pop)

static const INTEL_HW_OPS g_Gen3HwOps =
{
    Gen3Init,
    Gen3Cleanup,
    Gen3DumpState,
    Gen3SetMode,
    Gen3SetPrimarySurface,
    Gen3ShowPrimary,
    Gen3GttMapPages,
    Gen3GttUnmapPages,
    Gen3GetScanLine,
    Gen3SubmitBlt,
    Gen3HandleInterrupt,
    Gen3EnableVSync,
    Gen3ReadCompletedFence,
    Gen3Preempt,
#if DBG
    Gen3Smoke,
#endif
    Gen3Reset,
    Gen3Restart,
    Gen3ReadState,
    Gen3SetPointerShape,
    Gen3SetPointerPosition,
    Gen3CursorTurn,
    Gen3KillPointer,
    Gen3SetGamma,
    Gen3ShowColors,
    Gen3SetPower,
    Gen3SetOutput,
    Gen3StopPipe,
    Gen3CopyPicture,
    Gen3ReserveShadow,
    Gen3ReleaseShadow,
    Gen3SetOverlay,
    Gen3FixTiming,
    Gen3Retime,
    Gen3WatchMonitors,
    Gen3SeenMonitors,
    Gen3FindMonitors,
    Gen3PanelHasBacklight,
    Gen3PanelGetBrightness,
    Gen3PanelSetBrightness,
    Gen3PanelBacklightMark,
    Gen3SavingCan,
    Gen3SavePower
};

const INTEL_HW_OPS* Gen3GetHwOps(VOID)
{
    PAGED_CODE();
    return &g_Gen3HwOps;
}
