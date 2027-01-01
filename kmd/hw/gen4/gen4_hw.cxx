/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_hw.cxx

Abstract:

    Intel Gen 4 hardware backend, for the 965 family (946GZ / G965 / Q965 / G35 / GM965 / GME965)
    and the 4 series (G41 / G43 / G45 / Q43 / Q45 / B43 / GM45): the display, the page table, the
    ring, and the blitter. Everything that needs the 3D pipeline is in gen4_render.cxx.

Environment:

    Kernel mode only

Notes:

    Display modesetting sequences (DPLL latching, VGA blanking, FIFO levels,
    clock gating) follow intel_display.c of Linux 2.6.39, which has this
    license:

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
#include "gen4_hw.hxx"
#include "gen4_regs.hxx"
#include "gen4_timing.hxx"
#include "gen4_panel.hxx"
#include "gen4_picture.hxx"
#include "gen4_cursor.hxx"
#include "gen4_decoder.hxx"
#include "gen4_dp.hxx"
#include "gen4_dvi.hxx"
#include "gen4_power.hxx"
#include "gen4_render.hxx"
#include "../gen3/gen3_blt.hxx"
#include "../gen3/gen3_sdvo.hxx"
#include "../gen3/gen3_timing.hxx"
#include "../intel_gamma.hxx"
#include "../intel_render.hxx"

static_assert(GEN3_GTT_RING_OFFSET + GEN3_RING_SIZE <= GEN3_GTT_CURSOR_OFFSET &&
              GEN3_GTT_CURSOR_OFFSET + GEN3_CURSOR_SIZE <= GEN3_GTT_HWS_OFFSET, "GTT layout below the VidMm segment");

#pragma code_seg("PAGE")

VOID Gen4SleepMs(_In_ ULONG Milliseconds)
{
    PAGED_CODE();

    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

// Vista turns down MM_ALLOCATE_FULLY_REQUIRED and may return fewer pages than asked for.
PMDL Gen4AllocatePages(_In_ SIZE_T Size, _In_ ULONG Flags)
{
    PAGED_CODE();

    PHYSICAL_ADDRESS Low, High, Skip;
    Low.QuadPart = Skip.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    PMDL Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Size, MmWriteCombined, Flags | MM_ALLOCATE_FULLY_REQUIRED);
    if (Mdl != NULL) return Mdl;
    Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Size, MmWriteCombined, Flags);
    if (Mdl != NULL && MmGetMdlByteCount(Mdl) < Size)
    {
        MmFreePagesFromMdl(Mdl);
        ExFreePool(Mdl);
        Mdl = NULL;
    }
    return Mdl;
}

NTSTATUS Gen4InitVidMmGtt(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Dev->ScratchPageMdl = NULL;
    Dev->ScratchPagePte = 0;
    Dev->VidMmApertureOffset = 0;
    Dev->VidMmApertureSize = 0;
    Dev->CommandAreaSize = 0;

    if ((Dev->GttBase == NULL) || (Dev->AperturePhys.QuadPart == 0) || (Dev->ApertureSize <= GEN3_GTT_VIDMM_BASE))
    {
        IGFX_LOG_ERR("Gen4InitVidMmGtt: GTT or Aperture not available for VidMm segment");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    ULONG MaxGttBytes = (ULONG)(Dev->GttSize / sizeof(ULONG)) * PAGE_SIZE;
    ULONG UsableAperture = (ULONG)min(Dev->ApertureSize, (SIZE_T)MaxGttBytes);
    if (UsableAperture <= GEN3_GTT_VIDMM_BASE)
    {
        IGFX_LOG_ERR("Gen4InitVidMmGtt: Usable aperture 0x%X too small", UsableAperture);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    // Allocate a single 4 KB scratch page below 4 GB for unmapped GTT entries. Windows zeroes it.
    PMDL Mdl = Gen4AllocatePages(PAGE_SIZE, 0);
    if (Mdl == NULL)
    {
        IGFX_LOG_ERR("Gen4InitVidMmGtt: Failed to allocate 4 KB GTT scratch page");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Mdl);
    Dev->ScratchPageMdl = Mdl;
    Dev->ScratchPagePte = ((ULONG)(PfnArray[0] << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID;

    Dev->VidMmApertureOffset = GEN3_GTT_VIDMM_BASE;
    Dev->VidMmApertureSize   = UsableAperture - GEN3_GTT_VIDMM_BASE;

    // The private surfaces need addresses, see Gen4ReserveShadow. Only the chip reads and writes them, so they can lie
    // behind the aperture if the page table goes on there. Otherwise they take the end of a large aperture.
    // Without them, fast programs wait for the screen.
    Dev->ShadowArea = 0;
    if (Dev->Ops->ReserveShadow != NULL)
    {
        if (MaxGttBytes >= UsableAperture + 2 * GEN3_SHADOW_MAX) Dev->ShadowArea = UsableAperture;
        else if (UsableAperture >= 256 * 1024 * 1024)
        {
            Dev->VidMmApertureSize -= 2 * GEN3_SHADOW_MAX;
            Dev->ShadowArea = Dev->VidMmApertureOffset + Dev->VidMmApertureSize;
        }
    }

    // Keep the end for command buffers, see IntelCommandSegment. There is room for 39 of them. More than that can wait for
    // their turn, because Windows maps a command buffer only shortly before it goes to the GPU. A small aperture has no
    // room to spare.
    if (Dev->VidMmApertureSize >= 128 * 1024 * 1024) Dev->CommandAreaSize = 8 * 1024 * 1024;

    // Point every page to the zeroed scratch page.
    for (ULONG i = Dev->VidMmApertureOffset >> PAGE_SHIFT; i < Gen4GttPages(Dev); ++i)
    {
        WRITE_REGISTER_ULONG(&Dev->GttBase[i], Dev->ScratchPagePte);
    }
    (VOID)READ_REGISTER_ULONG(&Dev->GttBase[Gen4GttPages(Dev) - 1]);

    IGFX_LOG_INFO("Gen4: VidMm Aperture Segment ready: Offset=0x%08X Size=%u MB (ScratchPTE=0x%08X)",
                  Dev->VidMmApertureOffset,
                  Dev->VidMmApertureSize / (1024 * 1024),
                  Dev->ScratchPagePte);
    if (Dev->ShadowArea) IGFX_LOG_INFO("Gen4: private surfaces at 0x%08X", Dev->ShadowArea);

    return STATUS_SUCCESS;
}

NTSTATUS Gen4InitRingBuffer(_Inout_ INTEL_HW_DEVICE* Dev, _In_ GEN4_PROGRAM_RING ProgramRing)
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

    // 1. The status page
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
        IGFX_LOG_ERR("Gen4InitRingBuffer: Failed to allocate 4 KB HWS_PGA page");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory((PVOID)Dev->HwsCpuBase, PAGE_SIZE);
    Dev->HwsPhys = MmGetPhysicalAddress((PVOID)Dev->HwsCpuBase);
    Dev->HwsHwAddress = Gen3PteAddress(Dev->HwsPhys.QuadPart);
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        // The 4 series finds it through the page table, like the G33 family.
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT];
        WRITE_REGISTER_ULONG(Pte, Dev->HwsHwAddress | GEN3_GTT_PTE_VALID);
        (VOID)READ_REGISTER_ULONG(Pte);
        Dev->HwsHwAddress = GEN3_GTT_HWS_OFFSET;
    }
    else
    {
        // Only for the writes of PIPE_CONTROL, which know no physical addresses
        WRITE_REGISTER_ULONG(&Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT], Dev->HwsHwAddress | GEN3_GTT_PTE_VALID);
        (VOID)READ_REGISTER_ULONG(&Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT]);
    }

    // 2. The ring, in the page table at +8 MB
    Dev->RingMdl = Gen4AllocatePages(GEN3_RING_SIZE, 0);
    if (Dev->RingMdl == NULL)
    {
        IGFX_LOG_ERR("Gen4InitRingBuffer: Failed to allocate 64 KB ringbuffer pages");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Dev->RingGttOffset = GEN3_GTT_RING_OFFSET;
    Dev->RingSize = GEN3_RING_SIZE;

    ULONG RingStartPage = Dev->RingGttOffset >> PAGE_SHIFT;
    ULONG RingNumPages  = GEN3_RING_SIZE >> PAGE_SHIFT;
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
    Dev->RingCpuBase = (volatile ULONG*)MmMapIoSpace(RingAperturePhys, GEN3_RING_SIZE, MmWriteCombined);
    if (Dev->RingCpuBase == NULL)
    {
        IGFX_LOG_ERR("Gen4InitRingBuffer: MmMapIoSpace failed for ringbuffer");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory((PVOID)Dev->RingCpuBase, GEN3_RING_SIZE);

    ProgramRing(Dev);
    Dev->RingInitialized = TRUE;
    IGFX_LOG_INFO("PRB0 ready GTT=%x HWS=%x CTL=%x", Dev->RingGttOffset, Dev->HwsHwAddress, IntelRead32(Dev, INTEL_REG_PRB0_CTL));
    return STATUS_SUCCESS;
}

// Called during startup, after sleep and after a reset.
VOID Gen4ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    Gen4EmptyRing(Dev);
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

    IntelWrite32(Dev, INTEL_REG_HWS_PGA, Dev->HwsHwAddress);
    IntelPostingRead32(Dev, INTEL_REG_HWS_PGA);

    IntelWrite32(Dev, INTEL_REG_PRB0_START, Dev->RingGttOffset);
    // The 4 series may take the head only now.
    if (IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK) IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
    const ULONG RingCtl = ((Dev->RingSize - PAGE_SIZE) & 0x001FF000u) | GEN3_RING_VALID;
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, RingCtl);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    IntelWrite32(Dev, GEN4_REG_MI_MODE, GEN4_MI_MODE_VS_TIMER << GEN3_MASK_SHIFT | GEN4_MI_MODE_VS_TIMER);
    IntelWrite32(Dev, INTEL_REG_CACHE_MODE_0, IntelIs4Series(Dev) ?
                     GEN4_CACHE_NO_PIPELINED_FLUSH << GEN3_MASK_SHIFT | GEN4_CACHE_NO_PIPELINED_FLUSH :
                     GEN4_CACHE_RC_OP_FLUSH << GEN3_MASK_SHIFT);

    Gen4DecoderOn(Dev);

    // Laptops: finish writes to memory while the processor sleeps deeply. Without this the fences
    // could stay behind until something else wakes it.
    if (!IntelIs4Series(Dev)) IntelWrite32(Dev, INTEL_REG_MI_ARB_STATE, GEN3_MI_ARB_C3_WRITES << GEN3_MASK_SHIFT | GEN3_MI_ARB_C3_WRITES);

    IntelWrite32(Dev, INTEL_REG_HWSTAM, GEN4_HWSTAM);
    IntelWrite32(Dev, INTEL_REG_IIR, 0xFFFFFFFFu);
    Dev->MonitorIrq = FALSE; // Until Gen3WatchMonitors
    const ULONG Sources = GEN3_IRQ_USER_INTERRUPT | Gen3PipeEvents(Dev) | (Dev->Decoder.Memory != NULL ? GEN4_IRQ_DECODER : 0);
    IntelWrite32(Dev, INTEL_REG_IMR, ~Sources);
    IntelWrite32(Dev, INTEL_REG_IER, Sources);
    IntelPostingRead32(Dev, INTEL_REG_IER);
}

VOID Gen4ReadState(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_GPU_STATE* State)
{
    PAGED_CODE();

    RtlZeroMemory(State, sizeof(*State));
    if (!Dev->RingInitialized || !Dev->Powered) return;
    State->Acthd = IntelRead32(Dev, GEN4_REG_ACTHD);
    State->Ipehr = IntelRead32(Dev, GEN4_REG_IPEHR);
    State->Ipeir = IntelRead32(Dev, GEN4_REG_IPEIR);
    State->InstDone = IntelRead32(Dev, GEN4_REG_INSTDONE);
    State->Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD);
    State->Tail = IntelRead32(Dev, INTEL_REG_PRB0_TAIL);
    if (Dev->ChipInfo->Generation == INTEL_GEN_4) State->Isr = IntelRead32(Dev, INTEL_REG_ISR); // Later chips have it elsewhere
    State->PageErrors = IntelRead32(Dev, INTEL_REG_PGTBL_ER);
    if (Dev->Decoder.Memory != NULL)
    {
        State->DecoderHead = IntelRead32(Dev, GEN4_REG_DECODER_HEAD);
        State->DecoderTail = IntelRead32(Dev, GEN4_REG_DECODER_TAIL);
        State->DecoderActhd = IntelRead32(Dev, GEN4_REG_DECODER_ACTHD);
        State->DecoderIpehr = IntelRead32(Dev, GEN4_REG_DECODER_IPEHR);
        State->DecoderIpeir = IntelRead32(Dev, GEN4_REG_DECODER_IPEIR);
        State->DecoderWaits = Dev->Decoder.Count;
    }
    const ULONG Head = (State->Head & GEN3_RING_HEAD_ADDR_MASK) / sizeof(ULONG);
    for (ULONG i = 0; i < RTL_NUMBER_OF(State->Ring); ++i)
        State->Ring[i] = Dev->RingCpuBase[(Head + 4 - RTL_NUMBER_OF(State->Ring) + i) &
                                          (GEN3_RING_MASK / sizeof(ULONG))];
    for (ULONG i = 0; i + 4 < RTL_NUMBER_OF(State->Ring); ++i)
        if (State->Ring[i] == (GEN3_MI_BATCH_BUFFER_START | GEN4_MI_BATCH_NON_SECURE)) State->BatchAddress = State->Ring[i + 1] & ~3u;
    if (!State->BatchAddress || State->BatchAddress > Dev->ApertureSize - sizeof(State->Batch)) return;
    PHYSICAL_ADDRESS Phys = Dev->AperturePhys;
    Phys.QuadPart += State->BatchAddress;
    volatile ULONG* Batch = (volatile ULONG*)MmMapIoSpace(Phys, sizeof(State->Batch), MmWriteCombined);
    if (!Batch) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(State->Batch); ++i) State->Batch[i] = Batch[i];
    MmUnmapIoSpace((PVOID)Batch, sizeof(State->Batch));
}

// With two channels the memory controller takes more address bits into account than the number 6 to choose
// between them. The GPU knows that when it writes tiles, and a processor that reads them has to know it too.
static VOID Gen4DetectSwizzle(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG X = IGFX_SWIZZLE_NONE, Y = IGFX_SWIZZLE_NONE;
    if (Dev->ChipInfo->IsMobile)
    {
        const ULONG Dcc = IntelRead32(Dev, GEN4_REG_DCC);
        if (Dcc == 0xFFFFFFFFu || (IntelIs4Series(Dev) && !(IntelRead32(Dev, GEN4_REG_DCC2) & GEN4_DCC2_NOT_ENHANCED))) X = Y = IGFX_SWIZZLE_UNKNOWN;
        else if ((Dcc & GEN4_DCC_CHANNELS_MASK) == GEN4_DCC_INTERLEAVED)
        {
            const bool Plain = (Dcc & GEN4_DCC_XOR_DISABLE) != 0;
            const bool Bit11 = !Plain && !(Dcc & GEN4_DCC_XOR_BIT_17);
            X = Plain ? IGFX_SWIZZLE_9_10 : Bit11 ? IGFX_SWIZZLE_9_10_11 : IGFX_SWIZZLE_UNKNOWN;
            Y = Plain ? IGFX_SWIZZLE_9 : Bit11 ? IGFX_SWIZZLE_9_11 : IGFX_SWIZZLE_UNKNOWN;
        }
    }
    else
    {
        // The end of the last row in both channels
        const ULONG First = IntelRead32(Dev, GEN4_REG_C0DRB3 & ~3u) >> 16, Second = IntelRead32(Dev, GEN4_REG_C1DRB3 & ~3u) >> 16;
        if (First == Second)
        {
            X = IGFX_SWIZZLE_9_10;
            Y = IGFX_SWIZZLE_9;
        }
        IGFX_LOG_INFO("Memory rows end at %04X and %04X", First, Second);
    }
    Dev->Swizzle = X | Y << 4;
    IGFX_LOG_INFO("Bit 6 of tiles: X %lu, Y %lu", X, Y);
}

// CPU writes to system memory can linger in the host bridge, where the GPU does
// not see them. The bridge exposes a page whose writes drain them. Its address
// sits in bridge config space and is normally assigned by the BIOS.
VOID Gen4GetChipsetFlush(_Out_writes_(2) ULONG* Value)
{
    PAGED_CODE();

    Value[0] = Value[1] = 0;
    // Dxgkrnl only reads the display device's own config space.
#pragma warning(suppress : 4996)
    HalGetBusDataByOffset(PCIConfiguration, 0, 0, Value, 0x70, 8);
}

// The BIOS should set the address again after sleep. Do it here if it has not.
VOID Gen4RestoreChipsetFlush(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Now[2];
    Gen4GetChipsetFlush(Now);
    if (Dev->ChipsetFlushPage == NULL ||
        (Now[0] == Dev->SavedChipsetFlush[0] && Now[1] == Dev->SavedChipsetFlush[1])) return;
    IGFX_LOG_INFO("Chipset flush page %08X%08X after sleep, was %08X%08X", Now[1], Now[0],
                  Dev->SavedChipsetFlush[1], Dev->SavedChipsetFlush[0]);
    // The enable bit is in the low half, so that goes last.
    ULONG Value[2] = { Dev->SavedChipsetFlush[0], Dev->SavedChipsetFlush[1] };
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Value[1], 0x74, 4);
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Value[0], 0x70, 4);
}

static ULONG Gen4ReadConfig(_In_ ULONG Device, _In_ ULONG Function, _In_ ULONG Offset)
{
    PAGED_CODE();

    ULONG Value = 0;
    PCI_SLOT_NUMBER Slot;
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = Device;
    Slot.u.bits.FunctionNumber = Function;
#pragma warning(suppress : 4996)
    return HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Value, Offset, sizeof(Value)) == sizeof(Value) ? Value : 0xFFFFFFFFu;
}

// Marks the pages of a 64 KB block that a range of addresses touches.
static __inline VOID Gen4TakePages(_Inout_ ULONG* Taken, _In_ ULONG Block, _In_ ULONG Address, _In_ ULONG Pages)
{
    Address &= ~(PAGE_SIZE - 1);
    for (ULONG i = 0; i < Pages; ++i, Address += PAGE_SIZE)
        if ((Address & 0xFFFF0000u) == Block) *Taken |= 1u << (Address >> PAGE_SHIFT & 15);
}

// For a 965 whose BIOS leaves the flush page to the driver. The chipset has
// windows of its own close together, in a block that no device is moved to. This takes a page there that
// is not part of them or of a device, and where nothing answers. Zero if there is none.
static ULONG Gen4FindFlushPage()
{
    PAGED_CODE();

    const ULONG Port = Gen4ReadConfig(0, 0, GEN4_PCI_EPBAR);
    if (!(Port & 1) || Port == 0xFFFFFFFFu || Port < 0xF0000000u || Gen4ReadConfig(0, 0, GEN4_PCI_EPBAR + 4)) return 0;
    const ULONG Block = Port & 0xFFFF0000u;
    ULONG Taken = 0;
    Gen4TakePages(&Taken, Block, Port, 1);
    Gen4TakePages(&Taken, Block, Gen4ReadConfig(0, 0, GEN4_PCI_MCHBAR), 4);
    Gen4TakePages(&Taken, Block, Gen4ReadConfig(0, 0, GEN4_PCI_DMIBAR), 1);
    Gen4TakePages(&Taken, Block, Gen4ReadConfig(31, 0, GEN4_PCI_RCBA), 4);
    for (ULONG Device = 0; Device < PCI_MAX_DEVICES; ++Device)
        for (ULONG Function = 0; Function < PCI_MAX_FUNCTION; ++Function)
        {
            if ((Gen4ReadConfig(Device, Function, 0) & 0xFFFF) == 0xFFFF) continue;
            const ULONG Bars = (Gen4ReadConfig(Device, Function, 0xC) >> 16 & 0x7F) ? 2 : 6; // A bridge has two.
            for (ULONG i = 0; i < Bars; ++i)
            {
                const ULONG Bar = Gen4ReadConfig(Device, Function, 0x10 + i * 4);
                if (!(Bar & 1)) Gen4TakePages(&Taken, Block, Bar, 1);
            }
        }

    for (ULONG i = 1; i < 16; ++i)
    {
        const ULONG Index = ((Port >> PAGE_SHIFT) + i) & 15;
        if (Taken >> Index & 1) continue;
        PHYSICAL_ADDRESS Phys;
        Phys.QuadPart = Block | Index << PAGE_SHIFT;
        volatile ULONG* const Map = (volatile ULONG*)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);
        if (Map == NULL) return 0;
        BOOLEAN Free = TRUE;
        for (ULONG j = 0; Free && j < PAGE_SIZE / sizeof(ULONG); j += 16) Free = READ_REGISTER_ULONG(&Map[j]) == 0xFFFFFFFFu;
        MmUnmapIoSpace((PVOID)Map, PAGE_SIZE);
        if (Free) return Phys.LowPart;
    }
    return 0;
}

// Is there memory that the page table does not reach?
BOOLEAN Gen4MemoryBeyond(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    PPHYSICAL_MEMORY_RANGE const Ranges = MmGetPhysicalMemoryRanges();
    if (Ranges == NULL) return !Dev->ChipInfo->NeedsGfxHws;
    BOOLEAN Beyond = FALSE;
    for (ULONG i = 0; Ranges[i].NumberOfBytes.QuadPart != 0; ++i)
        if ((ULONGLONG)(Ranges[i].BaseAddress.QuadPart + Ranges[i].NumberOfBytes.QuadPart - 1) > IntelHighestAddress(Dev)) Beyond = TRUE;
    ExFreePool(Ranges);
    return Beyond;
}

static VOID Gen4InitChipsetFlush(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Value[2];
    Dev->ChipsetFlushPage = NULL;
    Gen4GetChipsetFlush(Value);
    const ULONG Page = (Value[0] & 1) || IntelIs4Series(Dev) ? 0 : Gen4FindFlushPage(); // The 4 series has no such register.
    if (Page)
    {
        // The enable bit is in the low half, so that goes last.
        ULONG Wanted[2] = { Page | 1, 0 };
#pragma warning(suppress : 4996)
        HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Wanted[1], 0x74, 4);
#pragma warning(suppress : 4996)
        HalSetBusDataByOffset(PCIConfiguration, 0, 0, &Wanted[0], 0x70, 4);
        Gen4GetChipsetFlush(Value);
        IGFX_LOG_INFO("The BIOS has set up no chipset flush page, wanted %08X", Page);
    }
    if ((Value[0] & 1) && (Value[0] & ~(PAGE_SIZE - 1)))
    {
        PHYSICAL_ADDRESS Phys;
        Phys.LowPart = Value[0] & ~(PAGE_SIZE - 1);
        Phys.HighPart = (LONG)Value[1];
        Dev->ChipsetFlushPage = (volatile ULONG*)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);
    }
    IGFX_LOG_INFO("Chipset flush page %08X%08X mapped=%p", Value[1], Value[0], Dev->ChipsetFlushPage);
    if (Dev->ChipsetFlushPage == NULL && !IntelIs4Series(Dev))
        IGFX_LOG_ERR("There is no chipset flush page. The GPU may miss the latest writes");
}

// Some units of these chips lose work when their clock stops.
VOID Gen4InitClockGating(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (IntelIs4Series(Dev))
    {
        IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D1, 0);
        IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D2, GEN4_RENCLK2_DISABLE_VF | GEN4_RENCLK2_DISABLE_GS | GEN4_RENCLK2_DISABLE_CL);
        IntelWrite32(Dev, GEN4_REG_RAMCLK_GATE_D, 0);
        IntelWrite32(Dev, INTEL_REG_DSPCLK_GATE_D, GEN4_DSPCLK_DISABLE_VRH | GEN4_DSPCLK_DISABLE_OVR | GEN4_DSPCLK_DISABLE_OVC |
                                                       (Dev->ChipInfo->IsMobile ? GEN4_DSPCLK_DISABLE_DSS : 0));
        // Else the DVI ports report monitors that never came
        if (!Dev->ChipInfo->IsMobile)
            IntelWrite32(Dev, GEN4_REG_PEG_BAND_GAP,
                         (IntelRead32(Dev, GEN4_REG_PEG_BAND_GAP) & ~GEN4_PEG_BAND_GAP_MASK) | GEN4_PEG_BAND_GAP_VALUE);
        return;
    }
    if (Dev->ChipInfo->IsMobile)
    {
        IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D1, GEN4_RENCLK_DISABLE_RCC);
        IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D2, 0);
        IntelWrite32(Dev, INTEL_REG_DSPCLK_GATE_D, 0);
        IntelWrite32(Dev, GEN4_REG_RAMCLK_GATE_D, 0);
        IntelWrite32(Dev, GEN4_REG_DEUC, IntelRead32(Dev, GEN4_REG_DEUC) & 0xFFFF0000u);
        return;
    }
    IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D1, GEN4_RENCLK_DISABLE_RCZ | GEN4_RENCLK_DISABLE_RCC | GEN4_RENCLK_DISABLE_RCPB |
                                                    GEN4_RENCLK_DISABLE_ISC | GEN4_RENCLK_DISABLE_FBC);
    IntelWrite32(Dev, INTEL_REG_RENCLK_GATE_D2, 0);
}

// Is there a panel, and what drives DVI? An encoder that only has a TV is not used.
static VOID Gen4DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Display before: SDVOB=%08X SDVOC=%08X ADPA=%08X PIPEA=%08X PIPEB=%08X DPLLA=%08X DPLLB=%08X",
                  IntelRead32(Dev, INTEL_REG_SDVOB), IntelRead32(Dev, INTEL_REG_SDVOC), IntelRead32(Dev, INTEL_REG_ADPA),
                  IntelRead32(Dev, INTEL_REG_PIPEACONF), IntelRead32(Dev, INTEL_REG_PIPEBCONF),
                  IntelRead32(Dev, INTEL_REG_DPLL_A), IntelRead32(Dev, INTEL_REG_DPLL_B));

    // Release the pins from the hardware I2C engine before bit-banging them.
    IntelWrite32(Dev, INTEL_REG_GMBUS0, 0);

    if (Dev->ChipInfo->HasPanelPort && Gen4PanelLit(Dev)) return;
    const BOOLEAN DacOn = (IntelRead32(Dev, INTEL_REG_ADPA) & GEN3_ADPA_DAC_ENABLE) != 0;
    ULONG Encoder = ~0u, Port = 0; // What to use without a monitor
    if (!(Gen4MayHaveEncoder(Dev) && Gen3FindDviMonitor(Dev, &Encoder)) && !Gen4FindDviPort(Dev, &Port))
    {
        // Nothing is lit, for example after the monitor was off or another driver was replaced.
        if (Dev->ChipInfo->HasPanelPort && !DacOn && Gen4PanelFromEdid(Dev))
        {
            Gen3ForgetSdvo(Dev);
            return;
        }
        Gen3UseEncoder(Dev, Encoder);
    }
    if (Dev->Tv != INTEL_TV_NOWHERE) Gen3ForgetSdvo(Dev);
    if (!IntelHasDvi(Dev) && Port) Gen4UseDviPort(Dev, Port);
}

// Two pictures at once need two ports. A panel is alone.
static VOID Gen4InitPipes(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Dvi = IntelHasDvi(Dev);
    Dev->MonitorPorts[0] = Dev->Panel ? INTEL_PORT_PANEL : Dvi ? INTEL_PORT_DVI : INTEL_PORT_VGA;
    Dev->MonitorPorts[1] = !Dev->Panel && Dvi ? INTEL_PORT_VGA : 0;
    Dev->PipeCount = Dev->MonitorPorts[1] ? 2 : 1;
    for (ULONG i = 0; i < INTEL_MAX_PIPES; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        P->Index = i;
        P->PipeB = Dev->Panel && Gen4PanelOnPipeB(Dev) ? i == 0 : i != 0;
        P->PlaneBase = P->PipeB ? GEN3_PLANE_B : 0;
        IntelGammaLinear(P->Gamma);
    }
    IGFX_LOG_INFO("%lu pipes, ports %lx and %lx", Dev->PipeCount, Dev->MonitorPorts[0], Dev->MonitorPorts[1]);
}

VOID Gen4PageTableOn(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Control)
{
    PAGED_CODE();

    if (Dev->ChipInfo->NeedsGfxHws) // 4 series and Gen 5
        IntelWrite32(Dev, GEN4_REG_PGTBL_CTL2, IntelRead32(Dev, GEN4_REG_PGTBL_CTL2) & ~GEN4_PGTBL_PER_PROCESS);
    IntelWrite32(Dev, GEN4_REG_GFX_FLSH_CNTL, 0);
    IntelWrite32(Dev, INTEL_REG_PGTBL_CTL, Control);
    IntelPostingRead32(Dev, INTEL_REG_PGTBL_CTL);
    IntelWrite32(Dev, GEN4_REG_GFX_FLSH_CNTL, 0);
}

static __inline ULONG Gen4TableOffset(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelIs4Series(Dev) ? GEN4_GTT_BAR_OFFSET_4S : GEN4_GTT_BAR_OFFSET;
}

// The BIOS sets up the page table, and sometimes leaves it off.
static VOID Gen4InitPageTable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Control = IntelRead32(Dev, INTEL_REG_PGTBL_CTL);
    if (IntelIs4Series(Dev)) Control = Gen4TableControl(Control, Dev->Ggc);
    Dev->GttBase = Dev->MmioBase + Gen4TableOffset(Dev) / sizeof(ULONG);
    Dev->GttSize = IntelIs4Series(Dev) ? min(Gen4TableBytes(Control), Dev->MmioSize - GEN4_GTT_BAR_OFFSET_4S) : Gen4GttBytes(Control);
    Gen4PageTableOn(Dev, Control | GEN3_PGTBL_ENABLED);
    IGFX_LOG_INFO("Page table of %lu KB, PGTBL_CTL=%08X", (ULONG)(Dev->GttSize / 1024), Control);
}

NTSTATUS Gen4MapRegisters(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo, _In_ ULONG MinSize)
{
    PAGED_CODE();

    if ((DeviceInfo->TranslatedResourceList == NULL) || (DeviceInfo->TranslatedResourceList->Count == 0))
    {
        IGFX_LOG_ERR("Gen4Init: Missing TranslatedResourceList");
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

        IGFX_LOG_INFO("Gen4 Memory Resource #%lu: Phys=0x%08I64X Len=0x%08X",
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

        MemBarIndex++;
    }

    if ((Dev->MmioPhys.QuadPart == 0) || (Dev->MmioSize < MinSize))
    {
        IGFX_LOG_ERR("Gen4Init: Invalid MMIO BAR (Phys=0x%08I64X, Size=0x%IX)",
                     Dev->MmioPhys.QuadPart, Dev->MmioSize);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Dev->MmioBase = (volatile ULONG*)MmMapIoSpace(Dev->MmioPhys, Dev->MmioSize, MmNonCached);
    if (Dev->MmioBase == NULL)
    {
        IGFX_LOG_ERR("Gen4Init: MmMapIoSpace failed for MMIO");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS Gen4Init(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo)
{
    PAGED_CODE();

    NTSTATUS Status = Gen4MapRegisters(Dev, DeviceInfo, Gen4TableOffset(Dev) + GEN4_GTT_BAR_SIZE);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Gen4InitPageTable(Dev);

    IGFX_LOG_INFO("Gen4Init: Mapped MMIO=%p (0x%IX bytes), AperturePhys=0x%08I64X (0x%IX bytes), GTT=%p (0x%IX bytes)",
                  Dev->MmioBase, Dev->MmioSize,
                  Dev->AperturePhys.QuadPart, Dev->ApertureSize,
                  Dev->GttBase, Dev->GttSize);

    // The BIOS keeps the page table in the same memory, and a page for itself.
    Dev->StolenBase &= 0xFFF00000u;
    // The 4 series also keeps some of it for units that nobody has documented, so all of it stays unused.
    const ULONG Stolen = Dev->StolenBase && !IntelIs4Series(Dev) ? Gen3StolenBytes(FALSE, Dev->Ggc) : 0, Table = (ULONG)Dev->GttSize + PAGE_SIZE;
    Dev->StolenSize = Stolen > Table ? Stolen - Table : 0;
    IGFX_LOG_INFO("Gen4Init: GGC=%04X, %lu MB kept by the BIOS and usable at 0x%08X",
                  Dev->Ggc, Dev->StolenSize >> 20, Dev->StolenBase);

    Status = Gen4InitVidMmGtt(Dev);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = Gen4PowerInit(Dev);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Dev->MemoryBeyond = Gen4MemoryBeyond(Dev);
    if (Dev->MemoryBeyond) IGFX_LOG_WARN("There is memory above 4 GB, which this chip does not reach. No 3D");
    Gen4InitChipsetFlush(Dev);
    Gen4InitClockGating(Dev);
    Gen4DetectSwizzle(Dev);
    Dev->CoreClockKHz = Dev->ChipInfo->IsMobile ? 320000 : 400000;
    Gen4DetectOutput(Dev);
    Gen4InitPipes(Dev);
    Gen4CursorInit(Dev);
    Gen4DecoderInit(Dev);
    return Gen4InitRingBuffer(Dev, Gen4ProgramRing);
}

static VOID Gen4Cleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase != NULL) Gen4StopSelfRefresh(Dev);
    Gen4CursorCleanup(Dev);
    Gen4PowerCleanup(Dev);

    // Disable GPU interrupts
    if (Dev->MmioBase != NULL)
    {
        IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, 0);
        IntelWrite32(Dev, INTEL_REG_IER, 0);
        IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
        IntelWrite32(Dev, INTEL_REG_IIR, 0xFFFFFFFFu);
        IntelPostingRead32(Dev, INTEL_REG_IER);
    }
    Gen4DecoderCleanup(Dev);
    Gen4Release(Dev);
}

VOID Gen4Release(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase != NULL && Dev->RingInitialized)
    {
        IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
        IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
        IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, 0);
        IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
        Gen4SleepMs(10);
    }
    Dev->RingInitialized = FALSE;

    if (Dev->ChipsetFlushPage != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->ChipsetFlushPage, PAGE_SIZE);
        Dev->ChipsetFlushPage = NULL;
    }

    if (Dev->RingCpuBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->RingCpuBase, GEN3_RING_SIZE);
        Dev->RingCpuBase = NULL;
    }

    if (Dev->RingMdl != NULL)
    {
        if (Dev->GttBase != NULL)
        {
            ULONG RingStartPage = Dev->RingGttOffset >> PAGE_SHIFT;
            ULONG RingNumPages  = GEN3_RING_SIZE >> PAGE_SHIFT;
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
        if (Dev->ChipInfo->NeedsGfxHws && Dev->GttBase != NULL)
        {
            WRITE_REGISTER_ULONG(&Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT], Dev->ScratchPagePte);
            (VOID)READ_REGISTER_ULONG(&Dev->GttBase[GEN3_GTT_HWS_OFFSET >> PAGE_SHIFT]);
        }
        MmFreeContiguousMemorySpecifyCache((PVOID)Dev->HwsCpuBase, PAGE_SIZE, MmNonCached);
        Dev->HwsCpuBase = NULL;
    }

    if (Dev->ScratchPageMdl != NULL)
    {
        if (Dev->MmioBase != NULL)
        {
            for (ULONG Plane = 0; Plane <= GEN3_PLANE_B; Plane += GEN3_PLANE_B)
            {
                IntelWrite32(Dev, Plane + GEN4_REG_DSPALINOFF, 0);
                IntelWrite32(Dev, Plane + GEN4_REG_DSPASURF, 0);
            }
            IntelPostingRead32(Dev, GEN4_REG_DSPASURF);
            Gen4SleepMs(20);
        }

        if ((Dev->GttBase != NULL) && (Dev->VidMmApertureSize > 0))
        {
            for (ULONG i = Dev->VidMmApertureOffset >> PAGE_SHIFT; i < Gen4GttPages(Dev); ++i)
            {
                WRITE_REGISTER_ULONG(&Dev->GttBase[i], 0);
            }
            (VOID)READ_REGISTER_ULONG(&Dev->GttBase[Gen4GttPages(Dev) - 1]);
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

    Dev->GttBase = NULL; // Part of the registers
    if (Dev->MmioBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->MmioBase, Dev->MmioSize);
        Dev->MmioBase = NULL;
    }
}

static VOID Gen4DumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL)
    {
        return;
    }

    IGFX_LOG_INFO("=== Gen4 Hardware State Dump (%s) ===", Dev->ChipInfo->Name);
    IGFX_LOG_INFO("  PGTBL_CTL  = 0x%08X   VGACNTRL   = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_PGTBL_CTL),
                  IntelRead32(Dev, INTEL_REG_VGACNTRL));
    IGFX_LOG_INFO("  ADPA       = 0x%08X   SDVOB = 0x%08X   SDVOC = 0x%08X   LVDS = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_ADPA), IntelRead32(Dev, INTEL_REG_SDVOB),
                  IntelRead32(Dev, INTEL_REG_SDVOC), IntelRead32(Dev, INTEL_REG_LVDS));
    if (Dev->Dp.Port) IGFX_LOG_INFO("  DisplayPort %05lX = 0x%08X", Dev->Dp.Port, IntelRead32(Dev, Dev->Dp.Port));
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        IGFX_LOG_INFO("  Picture %lu on pipe %c, ports %lx", i, P->PipeB ? 'B' : 'A', P->Ports);
        IGFX_LOG_INFO("  DPLL       = 0x%08X   DPLL_MD    = 0x%08X   FP0      = 0x%08X   PIPECONF = 0x%08X   PIPESRC = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A)),
                      IntelRead32(Dev, Gen4MultiplierReg(P)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_FPA0)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC)));
        IGFX_LOG_INFO("  HTOTAL     = 0x%08X   VTOTAL     = 0x%08X   PIPESTAT = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT)));
        IGFX_LOG_INFO("  DSPCNTR    = 0x%08X   DSPSTRIDE  = 0x%08X   DSPSURF  = 0x%08X + 0x%08X",
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)),
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE)),
                      IntelRead32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPASURF)),
                      IntelRead32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPALINOFF)));
        IGFX_LOG_INFO("  CURCNTR    = 0x%08X   CURBASE    = 0x%08X   CURPOS   = 0x%08X",
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURACNTR)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURABASE)),
                      IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURAPOS)));
    }
}

static VOID Gen4WritePalette(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P);

static VOID Gen4SetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(INTEL_GAMMA_ENTRIES) const ULONG* Entries)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Entries != P->Gamma) RtlCopyMemory(P->Gamma, Entries, sizeof(P->Gamma));
    Gen4WritePalette(Dev, P);
}

static VOID Gen4ShowColors(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    if (Dev->Pipes[Pipe].ModeSet) Gen4WritePalette(Dev, &Dev->Pipes[Pipe]);
}

static VOID Gen4WritePalette(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    PAGED_CODE();

    // Without its clock the palette cannot be written. The next mode change does it.
    if (Dev->MmioBase == NULL || !Dev->Powered || !Gen4PipeRuns(Dev, P)) return;
    ExAcquireFastMutex(&Dev->PaletteMutex);
    const UINT8 (*Curve)[INTEL_GAMMA_ENTRIES] = IntelHwCurvesOf(Dev, P);
    for (ULONG i = 0; i < INTEL_GAMMA_ENTRIES; ++i)
    {
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PALETTE_A) + i * 4,
                     Curve ? IntelCurveEntry(P->Gamma[i], Curve) : P->Gamma[i]);
    }
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PALETTE_A));
    ExReleaseFastMutex(&Dev->PaletteMutex);
}

// The desktop chips of the 965 family have something else at this address. See Gen4StartSelfRefresh.
static BOOLEAN Gen4HasSleepRegister(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return Dev->ChipInfo->Generation == INTEL_GEN_4 && (IntelIs4Series(Dev) || Dev->ChipInfo->IsMobile);
}

VOID Gen4StopSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Dev->SelfRefresh = FALSE;
    if (!Dev->Powered || !Gen4HasSleepRegister(Dev)) return; // Also for Gen 5
    // The BIOS may have turned it on as well.
    const ULONG Value = IntelRead32(Dev, INTEL_REG_FW_BLC_SELF);
    if (!(Value & GEN3_FW_BLC_SELF_ENABLE)) return;
    IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, Value & ~GEN3_FW_BLC_SELF_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_FW_BLC_SELF);
    // The chip only looks at this bit when a frame starts. A plane that is turned off before that may stay on.
    ULONG FrameMs = 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        if (!P->ModeSet) continue;
        const INTEL_DISPLAY_TIMING* Wire = Dev->Panel ? &Dev->PanelTiming : &P->Mode;
        if (Wire->PixelClockKHz) FrameMs = max(FrameMs, Wire->HTotal * Wire->VTotal / Wire->PixelClockKHz + 2);
    }
    Gen4SleepMs(FrameMs ? FrameMs : 45); // Without a known mode, enough for the slowest one with 24 frames per second
}

// Memory can only sleep while the FIFO of a single plane bridges the time until it is awake again. The
// processor has to be in a deep sleep of its own for that, so nothing gets slower. Only for the 4 series:
// Linux does not trust the desktop chips of the 965 family with this, and for the mobile ones the size of
// the FIFO in Linux differs from the one in Intel's manual.
static VOID Gen4StartSelfRefresh(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const INTEL_PIPE* P = NULL;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        if (!Dev->Pipes[i].ModeSet) continue;
        if (P != NULL) return;
        P = &Dev->Pipes[i];
    }
    if (P == NULL || P->PlaneWaits || P->Mode.Interlaced || !Gen4PipeRuns(Dev, P) ||
        !(IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE)) return;
    const INTEL_DISPLAY_TIMING* Wire = Dev->Panel ? &Dev->PanelTiming : &P->Mode;
    ULONG Plane, Pointer;
    if (!Gen4SleepLevels(Wire->PixelClockKHz, P->Mode.HActive, Wire->HTotal, &Plane, &Pointer)) return;
    // The levels first, because the chip may use them as soon as the bit is set.
    IntelWrite32(Dev, INTEL_REG_DSPFW1, (IntelRead32(Dev, INTEL_REG_DSPFW1) & ~GEN3_DSPFW1_SLEEP_MASK) | Plane << GEN3_DSPFW1_SLEEP_SHIFT);
    IntelWrite32(Dev, INTEL_REG_DSPFW3, Pointer << GEN3_DSPFW3_POINTER_SHIFT);
    IntelPostingRead32(Dev, INTEL_REG_DSPFW3);
    IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, IntelRead32(Dev, INTEL_REG_FW_BLC_SELF) | GEN3_FW_BLC_SELF_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_FW_BLC_SELF);
    Dev->SelfRefresh = TRUE;
    IGFX_LOG_INFO("Memory self-refresh on, levels %lu and %lu", Plane, Pointer);
}

static ULONG Gen4SavingCan(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return IntelIs4Series(Dev) ? IGFX_SAVE_SELF_REFRESH : 0;
}

// Everything else only turns self-refresh off. The next call turns it on again.
static ULONG Gen4SavePower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Battery)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(Battery);
    const BOOLEAN Wanted = (Dev->Saving.Features & Gen4SavingCan(Dev)) != 0;
    if (Dev->Powered)
    {
        if (!Wanted && Dev->SelfRefresh) Gen4StopSelfRefresh(Dev);
        else if (Wanted && !Dev->SelfRefresh) Gen4StartSelfRefresh(Dev);
    }
    return Wanted ? 2000 : 0;
}

// How early the display asks for memory. The BIOS set this up for its own mode, and memory
// self-refresh was tuned for that mode as well. P gets this mode, and Link is what the monitor sees.
// All three are NULL when only a pipe has stopped.
static VOID Gen4SetFifo(_In_ const INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_PIPE* P, _In_opt_ const INTEL_DISPLAY_TIMING* Timing,
                        _In_opt_ const INTEL_DISPLAY_TIMING* Link)
{
    PAGED_CODE();

    if (IntelIs4Series(Dev))
    {
        ULONG Plane[2] = { GEN4_LEVEL_SPARE, GEN4_LEVEL_SPARE }, Pointer[2] = { GEN4_LEVEL_SPARE, GEN4_LEVEL_SPARE };
        for (ULONG i = 0; i < Dev->PipeCount; ++i)
        {
            const INTEL_PIPE* q = &Dev->Pipes[i];
            if (q != P && !q->ModeSet) continue;
            const INTEL_DISPLAY_TIMING* Picture = q == P ? Timing : &q->Mode; // A panel is never the other one
            const INTEL_DISPLAY_TIMING* Wire = q == P ? Link : &q->Mode;
            const ULONG b = q->PipeB ? 1 : 0;
            Plane[b] = Gen4PlaneLevel(Wire->PixelClockKHz, Picture->HActive, Picture->BitsPerPixel / 8);
            Pointer[b] = Gen4PointerLevel(Wire->PixelClockKHz, Picture->HActive, Wire->HTotal);
        }
        IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, IntelRead32(Dev, INTEL_REG_FW_BLC_SELF) & ~GEN3_FW_BLC_SELF_ENABLE);
        IntelWrite32(Dev, INTEL_REG_DSPFW1, Pointer[1] << GEN4_DSPFW1_POINTER_B_SHIFT | Plane[1] << GEN4_DSPFW1_PLANE_B_SHIFT | Plane[0]);
        IntelWrite32(Dev, INTEL_REG_DSPFW2, (IntelRead32(Dev, INTEL_REG_DSPFW2) & ~GEN4_DSPFW2_POINTER_A_MASK) |
                                                Pointer[0] << GEN4_DSPFW2_POINTER_A_SHIFT);
        IntelWrite32(Dev, INTEL_REG_DSPFW3, 0);
        IntelPostingRead32(Dev, INTEL_REG_DSPFW3);
        return;
    }
    if (Dev->ChipInfo->IsMobile)
        IntelWrite32(Dev, INTEL_REG_FW_BLC_SELF, IntelRead32(Dev, INTEL_REG_FW_BLC_SELF) & ~GEN3_FW_BLC_SELF_ENABLE);
    IntelWrite32(Dev, INTEL_REG_DSPFW1, GEN4_DSPFW1);
    IntelWrite32(Dev, INTEL_REG_DSPFW2, GEN4_DSPFW2);
    IntelWrite32(Dev, INTEL_REG_DSPFW3, 0);
    IntelPostingRead32(Dev, INTEL_REG_DSPFW3);
}

// Does the pipe already run with this mode? Where the picture lies does not matter.
static BOOLEAN Gen4HasMode(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* t)
{
    const INTEL_DISPLAY_TIMING* m = &P->Mode;
    if (P->Ports & INTEL_PORT_DVI)
    {
        // There may be another monitor at the socket now, which needs another kind of signal for the same mode.
        INTEL_DP_LINK Link;
        if (!Gen4DpFindLink(Dev, t->PixelClockKHz, &Link) ||
            RtlCompareMemory(&Link, &Dev->Dp.Link, sizeof(Link)) != sizeof(Link)) return FALSE;
    }
    return P->ModeSet && Dev->Powered &&
           m->PixelClockKHz == t->PixelClockKHz &&
           m->HActive == t->HActive && m->HSyncStart == t->HSyncStart && m->HSyncEnd == t->HSyncEnd && m->HTotal == t->HTotal &&
           m->VActive == t->VActive && m->VSyncStart == t->VSyncStart && m->VSyncEnd == t->VSyncEnd && m->VTotal == t->VTotal &&
           m->HSyncPositive == t->HSyncPositive && m->VSyncPositive == t->VSyncPositive &&
           m->Left == t->Left && m->Right == t->Right && m->Top == t->Top && m->Bottom == t->Bottom &&
           m->Pitch == t->Pitch && m->BitsPerPixel == t->BitsPerPixel && m->Scaling == t->Scaling && m->Interlaced == t->Interlaced &&
           m->ScreenWidth == t->ScreenWidth && m->ScreenHeight == t->ScreenHeight &&
           Gen4PipeRuns(Dev, P) &&
           (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_DPLL_A)) & GEN3_DPLL_VCO_ENABLE) &&
           IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC)) ==
               (((P->ScreenWidth - 1) << 16) | (P->ScreenHeight - 1));
}

#define GEN4_ALL_PORTS (INTEL_PORT_VGA | INTEL_PORT_DVI | INTEL_PORT_PANEL)

// No signal at these ports. Set Standby unless they get the next one right away.
static VOID Gen4DarkPorts(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN Standby)
{
    PAGED_CODE();

    if (Ports & INTEL_PORT_DVI) Gen4DviDisable(Dev, Standby);
    if (Ports & INTEL_PORT_PANEL) Gen4PanelDark(Dev);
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

VOID Gen4PlaneOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PlaneBase)
{
    PAGED_CODE();

    const ULONG Value = IntelRead32(Dev, PlaneBase + INTEL_REG_DSPACNTR);
    if (!(Value & GEN3_DISPPLANE_ENABLE)) return;
    IntelWrite32(Dev, PlaneBase + INTEL_REG_DSPACNTR, Value & ~GEN3_DISPPLANE_ENABLE);
    // This write makes it happen
    IntelWrite32(Dev, PlaneBase + GEN4_REG_DSPASURF, IntelRead32(Dev, PlaneBase + GEN4_REG_DSPASURF));
    IntelPostingRead32(Dev, PlaneBase + GEN4_REG_DSPASURF);
    Gen4SleepMs(20);
}

BOOLEAN Gen4PipeOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    const ULONG Conf = PipeB ? INTEL_REG_PIPEBCONF : INTEL_REG_PIPEACONF;
    const ULONG Value = IntelRead32(Dev, Conf);
    if (!(Value & GEN3_PIPECONF_ENABLE)) return FALSE;
    IntelWrite32(Dev, Conf, Value & ~(GEN3_PIPECONF_ENABLE | GEN4_PIPECONF_ACTIVE));
    IntelPostingRead32(Dev, Conf);
    // It still finishes its frame, and its clock must not stop before that.
    for (ULONG Waited = 0; Waited < 100; ++Waited)
    {
        if (!(IntelRead32(Dev, Conf) & GEN4_PIPECONF_ACTIVE)) return TRUE;
        Gen4SleepMs(1);
    }
    IGFX_LOG_WARN("Pipe %c does not stop", PipeB ? 'B' : 'A');
    return TRUE;
}

// After its plane
static VOID Gen4PipeAndClockOff(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    if (!Gen4PipeOff(Dev, PipeB)) return;
    const ULONG Dpll = PipeB ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A;
    IntelWrite32(Dev, Dpll, IntelRead32(Dev, Dpll) & ~GEN3_DPLL_VCO_ENABLE);
    IntelPostingRead32(Dev, Dpll);
}

// Turns the scaler on for a pipe with a monitor, or off if Control is zero. The chip has only one, which
// otherwise belongs to the panel of a laptop, see Gen4PanelFit. It may change only while its pipe is off. The
// BIOS may have used it as well.
static VOID Gen4ScalePicture(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ ULONG Control)
{
    PAGED_CODE();

    if (!IntelIs4Series(Dev)) return;
    const ULONG Value = IntelRead32(Dev, INTEL_REG_PFIT_CONTROL);
    const BOOLEAN Uses = (Value & GEN4_PFIT_ENABLE) && !(Value & GEN4_PFIT_PIPE_B) == !PipeB;
    if (Control ? Value == Control : !Uses) return;
    IntelWrite32(Dev, INTEL_REG_PFIT_CONTROL, Control);
    IntelPostingRead32(Dev, INTEL_REG_PFIT_CONTROL);
}

// A pipe whose picture is gone while the other one goes on
static VOID Gen4HaltPipe(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Picture %lu stops, ports %lx", P->Index, P->Ports);
    Gen4StopSelfRefresh(Dev);
    P->ModeSet = P->Unused = FALSE;
    Gen4CursorAllow(Dev, P, FALSE);
    Gen4DarkPorts(Dev, P->Ports, TRUE);
    P->Ports = 0;
    if (Dev->ShadowPipe == P->Index) Gen4ReleaseShadow(Dev); // As long as its flips still happen
    Gen4PlaneOff(Dev, P->PlaneBase);
    P->PlaneWaits = FALSE;
    Gen4StopFlips(Dev, P); // There will be no more interrupts
    Gen4PipeAndClockOff(Dev, P->PipeB);
    Gen4ScalePicture(Dev, P->PipeB, 0);
    Gen4SetFifo(Dev, NULL, NULL, NULL);
}

static VOID Gen4StopPipe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet || !Dev->Powered) return;
    const INTEL_PIPE* Other = Dev->PipeCount > 1 ? &Dev->Pipes[1 - Pipe] : NULL;
    if (Other && Other->ModeSet && !Other->Unused)
    {
        Gen4HaltPipe(Dev, P);
        return;
    }
    // The last one goes on without a signal, so that its picture can be back soon.
    P->Unused = TRUE;
    Gen4SetOutput(Dev, P->Ports, FALSE);
}

// Gen3SdvoProgram has told the encoder and set up the port as Gen 3 needs it. Here the port has other
// bits, and it takes the sync signals the way the pipe sends them.
static VOID Gen4SdvoPort(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    Gen3SdvoWritePort(Dev, Dev->SdvoPort,
                      GEN3_SDVO_BORDER_ENABLE | (PipeB ? GEN3_SDVO_PIPE_B : 0) |
                          (Timing->HSyncPositive ? GEN4_SDVO_HSYNC_ACTIVE_HIGH : 0) |
                          (Timing->VSyncPositive ? GEN4_SDVO_VSYNC_ACTIVE_HIGH : 0));
}

static NTSTATUS Gen4SetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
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
    const BOOLEAN Sdvo = (Ports & INTEL_PORT_DVI) != 0;
    if ((Ports & ~GEN4_ALL_PORTS) || !Ports || (Dev->Panel ? Ports != INTEL_PORT_PANEL : Panel) || (Sdvo && !IntelHasDvi(Dev)) ||
        ((Ports & (Ports - 1)) && !IntelCanClone(Dev)))
    {
        IGFX_LOG_ERR("Gen4SetMode: no ports %lx here", Ports);
        return STATUS_NOT_SUPPORTED;
    }

    // Windows commits the same mode again when it shows the UAC prompt or the logon screen, for
    // example. Setting it anew would leave the monitor without a signal for a moment.
    if (P->Ports == Ports && Gen4HasMode(Dev, P, Timing))
    {
        P->Unused = FALSE;
        P->PlaneWaits = !(IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE);
        Gen4SetOutput(Dev, Ports, TRUE);
        Gen4CursorAllow(Dev, P, TRUE);
        IGFX_LOG_INFO("Gen4SetMode: %lux%lu is already set", Timing->HActive, Timing->VActive);
        return STATUS_SUCCESS;
    }

    // A panel gets its own timing in every mode, and the fitter fills it. For a monitor, the mode says it.
    const INTEL_DISPLAY_TIMING Signal = IntelHwSignalOf(*Timing);
    const INTEL_DISPLAY_TIMING* Link = Panel ? &Dev->PanelTiming : &Signal;
    const BOOLEAN Scaled = !Panel && Timing->ScreenWidth;
    if (Scaled && (Ports != INTEL_PORT_DVI || !IntelIs4Series(Dev) || Timing->Interlaced)) return STATUS_NOT_SUPPORTED;
    if (Timing->HActive > Link->HActive || Timing->VActive > Link->VActive) return STATUS_NOT_SUPPORTED;
    GEN3_PIPE_TIMING Wire = Gen3PipeTiming(*Link);
    GEN3_PANEL_FIT Fit = {};
    if (Panel) Fit = Gen4FitPanel(Timing->HActive, Timing->VActive, Timing->Scaling, Gen4PanelOnPipeB(Dev), &Wire);
    else if (Scaled) Fit = Gen4FitPanel(Timing->HActive, Timing->VActive, Timing->Scaling, P->PipeB, &Wire);
    const BOOLEAN BiosClock = Panel && Dev->PanelDpll;
    if (Link->PixelClockKHz > Dev->CoreClockKHz * 9 / 10 && !Panel) return STATUS_NOT_SUPPORTED;
    const BOOLEAN OwnPort = Sdvo && Dev->DviPins;
    INTEL_DP_LINK DpLink = {};
    if (OwnPort && !Gen4DpFindLink(Dev, Link->PixelClockKHz, &DpLink)) return STATUS_NOT_SUPPORTED;
    const BOOLEAN DisplayPort = DpLink.Lanes != 0;
    if (OwnPort && !DisplayPort && (Link->PixelClockKHz < GEN4_DVI_MIN_KHZ || Link->PixelClockKHz > GEN4_DVI_MAX_KHZ)) return STATUS_NOT_SUPPORTED;
    const BOOLEAN Encoder = Sdvo && !OwnPort;
    const ULONG Multiplier = Encoder ? Gen3SdvoMultiplier(Link->PixelClockKHz) : 1;
    const ULONG ClockKHz = Link->PixelClockKHz * Multiplier;
    const BOOLEAN DualChannel = (Dev->PanelPort & GEN3_LVDS_CLOCK_B) != 0;
    const GEN4_CLOCK Kind = Panel ? (DualChannel ? GEN4_CLOCK_PANEL_DUAL : GEN4_CLOCK_PANEL)
                                  : Ports == INTEL_PORT_DVI && !OwnPort ? GEN4_CLOCK_ENCODER : GEN4_CLOCK_MONITOR;
    GEN3_PLL Pll = {};
    if (DisplayPort) Pll = Gen4DpPll(&DpLink);
    else if (!BiosClock && !(IntelIs4Series(Dev) ? Gen4FindPll(Kind, ClockKHz, &Pll)
                                            : Gen3FindPll(Gen3PllLimits(FALSE, Panel, DualChannel, ClockKHz), ClockKHz, &Pll)))
    {
        IGFX_LOG_ERR("Gen4SetMode: Failed to find DPLL parameters for %lu kHz", ClockKHz);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Gen4SetMode: picture %lu, ports %lx", Pipe, Ports);
    IGFX_LOG_INFO("Gen4SetMode: %lux%lu (clk=%lu kHz x%lu -> actual=%lu kHz, N=%lu M1=%lu M2=%lu P1=%lu P2=%lu, stride=%lu, off=0x%X)",
                  Timing->HActive, Timing->VActive, Link->PixelClockKHz, Multiplier, BiosClock ? ClockKHz : Pll.DotKHz,
                  Pll.N, Pll.M1, Pll.M2, Pll.P1, Pll.P2, Timing->Pitch, Timing->FbOffset);

    Gen4StopSelfRefresh(Dev);

    // A port shows one picture. The other pipe stops if it has nothing left to do.
    if (Other && Other->ModeSet)
    {
        if (Other->Unused || !(Other->Ports & ~Ports)) Gen4HaltPipe(Dev, Other);
        else
        {
            Gen4DarkPorts(Dev, Other->Ports & Ports, FALSE);
            Other->Ports &= ~Ports;
        }
    }

    P->ModeSet = P->Unused = FALSE;
    Gen4CursorAllow(Dev, P, FALSE);

    // The BIOS may have lit any port from either pipe. Only the other picture keeps its own.
    const ULONG OtherPorts = Other && Other->ModeSet ? Other->Ports : 0;
    Gen4DarkPorts(Dev, GEN4_ALL_PORTS & ~OtherPorts, FALSE);

    // 1. Disable the plane, then the pipe before reprogramming DPLL and timings
    Gen4PlaneOff(Dev, P->PlaneBase);
    if (Gen4PipeOff(Dev, P->PipeB)) Gen4LetGo(Dev, P);

    // Stop whatever else the BIOS left on.
    if (!OtherPorts) Gen4PlaneOff(Dev, GEN3_PLANE_B - P->PlaneBase);

    // 2. Ensure legacy VGA display is disabled. The sequencer must blank first.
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

    if (!OtherPorts) Gen4PipeAndClockOff(Dev, !P->PipeB);

    // 3. Program the FP0 / FP1 divisors
    const ULONG FpVal = BiosClock ? Dev->PanelDivisors : Gen3PllDivisors(FALSE, Pll);
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_FPA0), FpVal);
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_FPA1), FpVal);

    // 4. Program the DPLL and wait 150 us for PLL warmup
    ULONG DpllVal = GEN3_DPLL_VCO_ENABLE | GEN3_DPLL_VGA_MODE_DIS;
    if (BiosClock) DpllVal |= Dev->PanelDpll;
    else DpllVal |= (Panel ? GEN3_DPLL_MODE_LVDS : GEN3_DPLL_MODE_DAC_SERIAL)
                  | GEN3_DPLL_REF_SEL_DREFCLK | GEN4_DPLL_LOAD_PULSE
                  | ((Pll.P2 == 5 || Pll.P2 == 7) ? GEN3_DPLL_P2_FAST : 0)
                  | ((1u << (Pll.P1 - 1)) << GEN3_DPLL_P1_DIV_SHIFT);
    if (Sdvo) DpllVal |= GEN3_DPLL_SDVO_HIGH_SPEED;
    const ULONG Dpll = Gen3PipeReg(P, INTEL_REG_DPLL_A);
    IntelWrite32(Dev, Dpll, DpllVal & ~GEN3_DPLL_VCO_ENABLE);
    IntelPostingRead32(Dev, Dpll);
    KeStallExecutionProcessor(150);

    // The PLL works differently for a panel, so its port has to be on first.
    if (Panel) Gen4PanelPort(Dev, Fit.Border);
    IntelWrite32(Dev, Dpll, DpllVal);
    IntelPostingRead32(Dev, Dpll);
    KeStallExecutionProcessor(150);
    // Takes effect only while the PLL runs
    IntelWrite32(Dev, Gen4MultiplierReg(P), Gen4PixelMultiplier(Multiplier));
    IntelPostingRead32(Dev, Gen4MultiplierReg(P));
    KeStallExecutionProcessor(150);

    // 5. Program the horizontal & vertical timings of the pipe
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A), ((Wire.HTotal - 1) << 16) | (Wire.HActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HBLANK_A), ((Wire.HBlankEnd - 1) << 16) | (Wire.HBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A),  ((Wire.HSyncEnd - 1) << 16) | (Wire.HSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A), ((Wire.VTotal - 1) << 16) | (Wire.VActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VBLANK_A), ((Wire.VBlankEnd - 1) << 16) | (Wire.VBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A),  ((Wire.VSyncEnd - 1) << 16) | (Wire.VSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, GEN4_REG_VSYNCSHIFT_A), Gen4SyncShift(Wire, Encoder));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC), ((Timing->HActive - 1) << 16) | (Timing->VActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_BCLRPAT_A), 0); // Black

    // The encoder needs its timings before the link starts.
    if (Sdvo) RtlZeroMemory(&Dev->Dp.Link, sizeof(Dev->Dp.Link));
    if (DisplayPort) Gen4DpProgram(Dev, P->PipeB, Link, &DpLink);
    else if (OwnPort) Gen4DviProgram(Dev, P->PipeB, Link);
    else if (Sdvo)
    {
        const INTEL_DISPLAY_TIMING Whole = Gen3WholeTiming(*Link);
        Gen3SdvoProgram(Dev, P->PipeB, &Whole, Multiplier);
        Gen4SdvoPort(Dev, P->PipeB, &Whole);
    }
    if (Panel) Gen4PanelFit(Dev, &Fit);
    else Gen4ScalePicture(Dev, P->PipeB, Fit.Control);
    Gen4SetFifo(Dev, P, Timing, Link);

    // 6. Enable the pipe
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF),
                 GEN3_PIPECONF_ENABLE | (!Wire.Interlaced ? 0 : Encoder ? GEN3_PIPECONF_INTERLACED : GEN4_PIPECONF_INTERLACED));
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF));
    Gen4SleepMs(5);

    // 7. Program the analog port with mode sync polarities, unless the other picture is there.
    if (!(OtherPorts & INTEL_PORT_VGA))
    {
        IntelWrite32(Dev, INTEL_REG_ADPA, (Ports & INTEL_PORT_VGA ? GEN3_ADPA_DAC_ENABLE : 0) |
                                              (P->PipeB ? GEN3_ADPA_PIPE_SELECT_B : GEN3_ADPA_PIPE_SELECT_A) |
                                              (Link->HSyncPositive ? GEN3_ADPA_HSYNC_ACTIVE_HIGH : 0) |
                                              (Link->VSyncPositive ? GEN3_ADPA_VSYNC_ACTIVE_HIGH : 0));
        IntelPostingRead32(Dev, INTEL_REG_ADPA);
    }

    // 8. Program the primary plane (linear). The memory at FbOffset is not the picture yet, so the
    // plane stays black until SetVidPnSourceAddress.
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE), Timing->Pitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASIZE), ((Timing->VActive - 1) << 16) | (Timing->HActive - 1));
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPAPOS), 0);
    IntelWrite32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPATILEOFF), 0);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR),
                 GEN3_DISPPLANE_GAMMA_ENABLE | (IntelIs4Series(Dev) ? GEN4_DISPPLANE_NO_TRICKLE : 0) |
                     (P->PipeB ? GEN3_DISPPLANE_SEL_PIPE_B : GEN3_DISPPLANE_SEL_PIPE_A) |
                     (Timing->BitsPerPixel == 16 ? GEN3_DISPPLANE_BGRX565 : GEN3_DISPPLANE_BGRX888));
    LARGE_INTEGER Frequency;
    KeQueryPerformanceCounter(&Frequency);
    P->HActive = Timing->HActive;
    P->VActive = Timing->VActive;
    P->ScanLines = Gen3FieldLines(Wire, Wire.VBlankStart);
    P->HalfRefresh = Frequency.QuadPart * Gen3FieldLines(Wire, Wire.VTotal) * Wire.HTotal / ((LONGLONG)Link->PixelClockKHz * 2000);
    P->ScanPitch = Timing->Pitch;
    P->ScanBits = Timing->BitsPerPixel;
    P->PlaceX = P->PlaceY = 0;
    P->PlaceWidth = P->ScreenWidth = Timing->HActive;
    P->PlaceHeight = P->ScreenHeight = Timing->VActive;
    Gen4ResetFlip(Dev, P, Timing->FbOffset);
    if (Dev->ShadowPipe == Pipe) Gen4ReleaseShadow(Dev); // Made for the old mode
    Dev->ShadowFailed = FALSE;

    if (Sdvo) Gen4DviEnable(Dev);
    if (Panel) Gen4PanelPower(Dev, TRUE);
    Dev->PortsOn |= Ports;
    P->Ports = Ports;
    P->Mode = *Timing;
    P->ModeSet = TRUE;
    P->PlaneWaits = TRUE;
    Gen4WritePalette(Dev, P); // While the plane is still black
    if (OtherPorts) Gen4WritePalette(Dev, Other); // It may have lost a monitor.
    Gen4CursorAllow(Dev, P, TRUE);
    Gen4DumpState(Dev);
    return STATUS_SUCCESS;
}

// After Gen4Reset. Windows sends work again and still counts on the mode.
static NTSTATUS Gen4Restart(_Inout_ INTEL_HW_DEVICE* Dev)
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
        const NTSTATUS Set = Gen4SetMode(Dev, i, Ports, &Timing);
        if (!NT_SUCCESS(Set))
        {
            Status = Set;
            continue;
        }
        P->Unused = Unused;
        if (Ports & ~Dev->ResetPorts) Gen4SetOutput(Dev, Ports & ~Dev->ResetPorts, FALSE);
    }
    return Status;
}

static NTSTATUS Gen4SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate);

// Sets the mode anew while Windows goes on with its picture
static NTSTATUS Gen4SetAgain(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Ports, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    const INTEL_DISPLAY_TIMING Next = *Timing; // It may be P->Mode
    const BOOLEAN Visible = (IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE) != 0;
    const ULONG Offset = P->Flip.Front.Surface, Pitch = P->Flip.Front.Pitch;
    P->ModeSet = FALSE;
    const NTSTATUS Status = Gen4SetMode(Dev, Pipe, Ports, &Next);
    if (NT_SUCCESS(Status) && Visible) Gen4SetPrimarySurface(Dev, Pipe, Offset, Pitch, FALSE);
    return Status;
}

// Moves the picture without a new signal, so that the monitor stays on while the user looks for the
// right place. FALSE if this change needs more than that.
static BOOLEAN Gen4MovePicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((P->Ports & ~(INTEL_PORT_VGA | INTEL_PORT_DVI)) || P->Mode.ScreenWidth || Timing->ScreenWidth) return FALSE;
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
    if (!Gen4HasMode(Dev, P, &P->Mode) || Whole.HActive != Was.HActive || Whole.VActive != Was.VActive) return FALSE;
    // An encoder for DVI knows where the sync is in the whole signal. The ports of the 4 series do not care.
    if ((P->Ports & INTEL_PORT_DVI) && !Dev->DviPins &&
        (Whole.HSyncStart != Was.HSyncStart || Whole.HSyncEnd != Was.HSyncEnd ||
         Whole.VSyncStart != Was.VSyncStart || Whole.VSyncEnd != Was.VSyncEnd)) return FALSE;
    const INTEL_DISPLAY_TIMING Before = P->Mode;
    P->Mode = Same;
    const BOOLEAN Enough = Gen4HasMode(Dev, P, Timing);
    P->Mode = Before;
    if (!Enough) return FALSE;

    Gen4StopSelfRefresh(Dev);
    // In the upper half of the picture, so that no pulse is lost
    const GEN3_PIPE_TIMING Wire = Gen3PipeTiming(Same);
    for (ULONG Waited = 0; Waited < 50000; Waited += 50)
    {
        if ((IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK) < Gen3FieldLines(Wire, Same.VActive) / 2) break;
        KeStallExecutionProcessor(50);
    }
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VBLANK_A), ((Wire.VBlankEnd - 1) << 16) | (Wire.VBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A),  ((Wire.VSyncEnd - 1) << 16) | (Wire.VSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HBLANK_A), ((Wire.HBlankEnd - 1) << 16) | (Wire.HBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A),  ((Wire.HSyncEnd - 1) << 16) | (Wire.HSyncStart - 1));
    // The pipe keeps its old timing until somebody writes this register, even with the same value.
    const ULONG Conf = Gen3PipeReg(P, INTEL_REG_PIPEACONF);
    IntelWrite32(Dev, Conf, IntelRead32(Dev, Conf) & ~GEN4_PIPECONF_ACTIVE);
    IntelPostingRead32(Dev, Conf);
    P->ScanLines = Gen3FieldLines(Wire, Wire.VBlankStart);
    P->Mode = Same;
    return TRUE;
}
static NTSTATUS Gen4Retime(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing)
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
    if (Gen4MovePicture(Dev, P, &Next)) return STATUS_SUCCESS;
    const NTSTATUS Status = Gen4SetAgain(Dev, Pipe, Ports, &Next);
    if (!NT_SUCCESS(Status) && !NT_SUCCESS(Gen4SetAgain(Dev, Pipe, Ports, &Before))) return Status;
    P->Unused = Unused;
    if (Dark) Gen4SetOutput(Dev, Dark, FALSE);
    return Status;
}

static BOOLEAN Gen4FindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL || !Dev->Powered) return FALSE;
    if (Dev->Panel)
    {
        Monitors[0].Connected = TRUE;
        Monitors[0].HasEdid = NT_SUCCESS(Gen3ReadPanelEdid(Dev, Monitors[0].Edid));
        return TRUE;
    }
    INTEL_MONITOR Vga, Dvi;
    if (Gen4DpLook(Dev))
    {
        Gen3LookAtVga(Dev, &Vga);
        Gen4DpReadMonitor(Dev, &Dvi);
        Gen3LogEdid("DisplayPort", &Dvi);
        Gen4DpKeepLink(Dev);
    }
    else
    {
        Gen3LookAtPorts(Dev, &Vga, &Dvi);
        // Now there is a DVI or HDMI monitor, or an adapter for one.
        if (Dvi.HasEdid) Dev->Dp.There = FALSE;
    }
    if (!Vga.Connected && !Dvi.Connected) return FALSE;
    if (Dev->PipeCount > 1)
    {
        Monitors[0] = Dvi;
        Monitors[1] = Vga;
        return TRUE;
    }
    Monitors[0] = Vga;
    return Vga.Connected;
}

static ULONG Gen4SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    // DisplayPort monitors do not answer on the pins of the others.
    const ULONG Seen = Gen3SeenMonitors(Dev);
    return Seen | (!(Seen & 2) && Gen4DpLook(Dev) ? 2 : 0);
}

#pragma code_seg(push)
#pragma code_seg()
// Non-paged Gen 4 hardware ops

// The interrupt handler takes this lock as well.
KIRQL Gen4LockFlip(_Inout_ INTEL_HW_DEVICE* Dev)
{
    KIRQL OldIrql;
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
    return OldIrql;
}

VOID Gen4UnlockFlip(_Inout_ INTEL_HW_DEVICE* Dev, _In_ KIRQL OldIrql)
{
    KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    KeLowerIrql(OldIrql);
}

// With FlipLock held. The commands themselves are already in memory. The ring goes on up to the first thing that
// has to wait, for a flip or for the bitstream engine. What was submitted before it must not wait with it, because
// Windows may not flip before that is done.
VOID Gen4StartRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const ULONG Started = Dev->RingStarted;
    ULONG Go = (Dev->RingReady - Started) & GEN3_RING_MASK, Place;
    if (Gen4RingHeld(Dev)) Go = min(Go, (Dev->RingHeldAt - Started) & GEN3_RING_MASK);
    if (Gen4DecoderHolds(Dev, &Place)) Go = min(Go, (Place - Started) & GEN3_RING_MASK);
    Dev->RingStarted = (Started + Go) & GEN3_RING_MASK;
    IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, Dev->RingStarted & GEN3_RING_TAIL_ADDR_MASK);
}

VOID Gen4EmptyRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].Flip.Held = FALSE;
    Gen4DropCopies(Dev);
    Dev->Decoder.Count = 0;
    Dev->RingTail = Dev->RingReady = Dev->RingStarted = Dev->RingHeldAt = 0;
    Gen4UnlockFlip(Dev, OldIrql);
}

// With FlipLock held. What this pipe waited for has happened.
VOID Gen4Unhold(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    if (!P->Flip.Held) return;
    P->Flip.Held = FALSE;
    Gen4StartRing(Dev);
}

VOID Gen4LetGo(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);
}

VOID Gen4StopSubmission(_Inout_ INTEL_HW_DEVICE* Dev)
{
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    Dev->SubmissionStopped = TRUE;
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
}

VOID Gen4ReleaseRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4Unhold(Dev, &Dev->Pipes[i]);
    Gen4UnlockFlip(Dev, OldIrql);
}

VOID Gen4WatchFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    if (Gen4VBlankWanted(Dev, P)) return;
    // Nobody followed the flips until now. The last one is on the screen.
    P->Flip.Shown = P->Flip.Primary;
    P->Flip.Late = FALSE;
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT), GEN4_PIPESTAT_VBLANK_ENABLE | GEN4_PIPESTAT_VBLANK_STATUS);
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
}

// With FlipLock held. Pitch and offset take effect together with the surface, which goes last.
VOID Gen4WriteSurface(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture)
{
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE), Picture.Pitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPALINOFF), Picture.Offset & ~GEN4_SURFACE_MASK);
    IntelWrite32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPASURF), Picture.Offset & GEN4_SURFACE_MASK);
    IntelPostingRead32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPASURF));
}

VOID Gen4ShowPicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture)
{
    const ULONG Before = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    Gen4WriteSurface(Dev, P, Picture);
    // Has this frame's switch already happened, with its interrupt still to come?
    // Then that interrupt must not report the new address. The one before it was almost a whole
    // refresh ago. Right after the blank the line counter can still be behind, but then the
    // interrupt of this blank has come already.
    const ULONG After = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    BOOLEAN Late = (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT)) & GEN4_PIPESTAT_VBLANK_STATUS) != 0;
    if (!Late && (After + 1 >= P->ScanLines || After < Before))
        Late = KeQueryPerformanceCounter(NULL).QuadPart - P->VSyncTime > P->HalfRefresh;
    if (!Gen4VBlankWanted(Dev, P)) Late = FALSE;
    if (Late) Dev->LateFlips++;
    Gen3FlipWritten(P->Flip, Picture, Late != FALSE);
}

// The mode has changed. Nothing before it counts.
VOID Gen4ResetFlip(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ ULONG Offset)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    Gen3FlipReset(P->Flip, Offset, P->ScanPitch);
    Gen4WriteSurface(Dev, P, P->Flip.Primary);
    Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);
}

// The plane is off, and stays so. Nothing may wait for it.
VOID Gen4StopFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    GEN3_FLIP& f = P->Flip;
    Gen3FlipReset(f, f.Front.Surface, P->ScanPitch);
    f.Primary.Offset = f.Shown.Offset = ~0u;
    f.Watch = 0;
    f.ShadowWanted = FALSE;
    Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);
}

static NTSTATUS Gen4SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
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
    const ULONG Control = Gen3PlaneReg(P, INTEL_REG_DSPACNTR);
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    if (Immediate) Gen4WatchFlips(Dev, P);
    // Takes effect together with the address
    if (P->PlaneWaits) IntelWrite32(Dev, Control, IntelRead32(Dev, Control) | GEN3_DISPPLANE_ENABLE);
    P->PlaneWaits = FALSE;
    if (Gen3FlipTo(P->Flip, Offset, Pitch, Immediate != FALSE, Pitch == P->ScanPitch)) Gen4ShowPicture(Dev, P, P->Flip.Front);
    if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);

    return STATUS_SUCCESS;
}

VOID Gen4ShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible)
{
    if (Dev->MmioBase == NULL) return;
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Visible && Dev->PipeCount > 1 && !P->ModeSet) return; // Stopped. Its plane has no pipe.
    P->PlaneWaits = FALSE;
    Gen4CursorAllow(Dev, P, Visible);
    const ULONG Address = Gen3PlaneReg(P, INTEL_REG_DSPACNTR), Base = Gen3PlaneReg(P, GEN4_REG_DSPASURF);
    const ULONG Control = IntelRead32(Dev, Address);
    const ULONG Wanted = Visible ? (Control | GEN3_DISPPLANE_ENABLE) : (Control & ~GEN3_DISPPLANE_ENABLE);
    if (Wanted == Control) return;
    Gen4StopSelfRefresh(Dev);
    // The address write makes the new state take effect at the next frame.
    IntelWrite32(Dev, Address, Wanted);
    IntelWrite32(Dev, Base, IntelRead32(Dev, Base));
    IntelPostingRead32(Dev, Base);
}

// Windows may still change the page table while the chip sleeps. Then the copy counts.
static volatile ULONG* Gen4Gtt(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->Powered ? Dev->GttBase : Dev->SavedGtt;
}

// The 965 family cannot read memory through the caches of the processor. Windows knows that from the
// flags of the segment, so Snooped is never set. See IntelCanSnoop.
NTSTATUS Gen4GttMapPages(_Inout_ INTEL_HW_DEVICE* Dev,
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
    ULONG MaxPages  = Gen4GttPages(Dev);
    if ((StartPage >= MaxPages) || (PageCount > (MaxPages - StartPage)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    UNREFERENCED_PARAMETER(Snooped);
    Gen4ForgetPictures(Dev, ApertureByteOffset, PageCount << PAGE_SHIFT, FALSE);
    volatile ULONG* Gtt = Gen4Gtt(Dev);
    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Mdl);
    const ULONGLONG Limit = IntelHighestAddress(Dev);
    ULONG Unreachable = 0;
    for (ULONG i = 0; i < PageCount; ++i)
    {
        const ULONGLONG Phys = (ULONGLONG)PfnArray[MdlPageOffset + i] << PAGE_SHIFT;
        ULONG Pte = Gen3PteAddress(Phys) | GEN3_GTT_PTE_VALID;
        if (Phys > Limit)
        {
            // Out of reach. An empty page is wrong, but memory of someone else would be worse.
            Pte = Dev->ScratchPagePte;
            ++Unreachable;
        }
        WRITE_REGISTER_ULONG(&Gtt[StartPage + i], Pte);
    }
    if (Unreachable) IGFX_LOG_ERR("Gen4GttMapPages: %lu pages are out of reach", Unreachable);

    // Posting read to flush GTT writes
    (VOID)READ_REGISTER_ULONG(&Gtt[StartPage + PageCount - 1]);
    return STATUS_SUCCESS;
}

NTSTATUS Gen4GttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            ApertureByteOffset,
                                  _In_    ULONG            PageCount)
{
    if ((Dev->GttBase == NULL) || (PageCount == 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG StartPage = ApertureByteOffset >> PAGE_SHIFT;
    ULONG MaxPages  = Gen4GttPages(Dev);
    if ((StartPage >= MaxPages) || (PageCount > (MaxPages - StartPage)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Gen4ForgetPictures(Dev, ApertureByteOffset, PageCount << PAGE_SHIFT, TRUE);
    volatile ULONG* Gtt = Gen4Gtt(Dev);
    for (ULONG i = 0; i < PageCount; ++i)
    {
        WRITE_REGISTER_ULONG(&Gtt[StartPage + i], Dev->ScratchPagePte);
    }

    // Posting read to flush GTT writes
    (VOID)READ_REGISTER_ULONG(&Gtt[StartPage + PageCount - 1]);
    return STATUS_SUCCESS;
}

ULONG Gen4GetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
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

VOID Gen4RingEmit(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Dword)
{
    Dev->RingCpuBase[(Dev->RingTail & GEN3_RING_MASK) >> 2] = Dword;
    Dev->RingTail = (Dev->RingTail + 4u) & GEN3_RING_MASK;
}

// With FlipLock held. Does this submission, which begins at Start, have to wait for this screen?
static BOOLEAN Gen4MustHold(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_opt_ const INTEL_BLT* Blt, _In_ ULONG Start, _In_ BOOLEAN Skip)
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
        if (IntelBltWrites(*Blt, Visible[i] - Base) && Gen4PipeRuns(Dev, P) && Gen3FlipMustHold(f, Visible[i])) return TRUE;
    }
    return FALSE;
}

// Starts a stream of a program, and waits until all that it drew is in memory. Streams that decode H.264 or VC-1 end
// in the media pipeline, and what follows expects the other one. What the chip remembers
// of other streams goes first. That takes a while, and the only way to wait for it are writes and
// many more flushes, as in Linux.
static VOID Gen4EmitStream(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Address)
{
    const ULONG Forget = GEN3_MI_FLUSH | GEN4_MI_FLUSH_PROGRAMS | (Dev->ChipInfo->NeedsGfxHws ? GEN4_MI_FLUSH_POINTERS : 0);
    Gen4RingEmit(Dev, Forget);
    for (ULONG i = 0; i < 2; ++i)
    {
        Gen4RingEmit(Dev, GEN4_PIPE_CONTROL_WRITE);
        Gen4RingEmit(Dev, (GEN3_GTT_HWS_OFFSET + GEN4_HWS_SCRATCH_INDEX * sizeof(ULONG)) | GEN4_PIPE_CONTROL_GTT);
        Gen4RingEmit(Dev, 0);
        Gen4RingEmit(Dev, 0);
        for (ULONG j = 0; i == 0 && j < GEN4_LATENCY_FLUSHES; ++j) Gen4RingEmit(Dev, GEN3_MI_FLUSH);
    }
    Gen4RingEmit(Dev, Forget);
    Gen4RingEmit(Dev, GEN3_MI_BATCH_BUFFER_START | GEN4_MI_BATCH_NON_SECURE);
    Gen4RingEmit(Dev, Address);
    Gen4RingEmit(Dev, GEN3_MI_FLUSH);
    Gen4RingEmit(Dev, Dev->Decoder.Memory != NULL ? GEN4_PIPELINE_SELECT_3D : GEN3_MI_NOOP);
}

// QWORD-aligned fence write to HWS_PGA + MI_USER_INTERRUPT
static VOID Gen4EmitFence(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_ ULONG FenceSlot)
{
    Gen4RingEmit(Dev, GEN3_MI_STORE_DWORD_INDEX);
    Gen4RingEmit(Dev, FenceSlot << GEN3_MI_STORE_DWORD_INDEX_SHIFT);
    Gen4RingEmit(Dev, FenceId);
    Gen4RingEmit(Dev, GEN3_MI_NOOP);
    Gen4RingEmit(Dev, GEN3_MI_USER_INTERRUPT);
    Gen4RingEmit(Dev, GEN3_MI_NOOP);
}

NTSTATUS Gen4SubmitPacket(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt, _In_ ULONG FenceSlot,
                          _In_ const GEN4_FENCE* Fence)
{
    if (!Dev->RingInitialized || (Dev->RingCpuBase == NULL) || (Dev->MmioBase == NULL))
    {
        return STATUS_DEVICE_NOT_READY;
    }
    bool Exec = Blt && Blt->RenderOp == INTEL_RENDER_EXEC;
    const bool Bitstream = Exec && Blt->Bitstream;
    // The core offers nothing of this kind here. If it comes anyway, then only its fence counts.
    if (Blt && !Exec && (Blt->RenderOp || Blt->Copy == INTEL_BLT_STRETCH))
    {
        IGFX_LOG_ERR("Gen4SubmitPacket: fence %lu wants something that only Gen 3 can do", FenceId);
        Blt = NULL;
    }

    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->RingLock, &OldIrql);
    if (FenceSlot == GEN3_HWS_FENCE_INDEX) Dev->SubmittedFence = FenceId;
    if (Dev->SubmissionStopped)
    {
        KeReleaseSpinLock(&Dev->RingLock, OldIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    // Before anything can draw into the pictures
    Gen4EmitCopies(Dev);
    const BOOLEAN Skip = Blt && Gen3SkipPicture(Dev, Blt);
    if (Skip) Exec = false; // Only its fence

    // Pad before wrapping so no instruction straddles the end of PRB0.
    // Gen3SubmissionBytes counts the fence of Gen 3 and 4.
    const ULONG Bytes = (Exec ? Gen3SubmissionBytes(NULL) + GEN4_STREAM_WORDS * sizeof(ULONG) : Gen3SubmissionBytes(Skip ? NULL : Blt)) +
                        (Fence->Words - GEN4_FENCE_WORDS) * sizeof(ULONG);
    const ULONG Pad = Gen3WrapBytes(Dev->RingTail, Bytes);
    for (ULONG Spin = 0; ; ++Spin)
    {
        const ULONG Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
        if (Head < GEN3_RING_SIZE && Gen3FreeBytes(Head, Dev->RingTail) >= Bytes + Pad && (!Bitstream || Gen4DecoderHasRoom(Dev))) break;
        if (Spin == 1000 && Gen4RingHeld(Dev))
        {
            Gen4ReleaseRing(Dev); // Held work fills the ring. Better a flash than a stop.
            Spin = 0;
        }
        if (Spin == 1000)
        {
            Dev->SubmissionStopped = TRUE;
            KeReleaseSpinLock(&Dev->RingLock, OldIrql);
            IGFX_LOG_ERR("PRB0 timeout head=%x tail=%x need=%lu fence=%lu", Head, Dev->RingTail, Bytes + Pad, FenceId);
            return STATUS_IO_TIMEOUT;
        }
        KeStallExecutionProcessor(1);
    }

    const ULONG Begin = Dev->RingTail;
    for (ULONG i = 0; i < Pad; i += 4) Gen4RingEmit(Dev, GEN3_MI_NOOP);
    const ULONG Start = Dev->RingTail;
    if (Bitstream || Skip) {} // It runs in the other ring, or not at all. This one gets its fence.
    else if (Exec) Gen4EmitStream(Dev, Blt->ExecAddress);
    else if (Blt && Blt->Count)
    {
        // The blitter takes the same commands as on Gen 3.
        for (ULONG i = 0; i < Blt->Count; ++i)
        {
            ULONG Packet[8];
            const ULONG n = Gen3EncodeBlt(*Blt, i, Dev->VidMmApertureOffset, Packet);
            for (ULONG j = 0; j < n; ++j) Gen4RingEmit(Dev, Packet[j]);
        }
        Gen4RingEmit(Dev, GEN3_MI_FLUSH);
        Gen4RingEmit(Dev, GEN3_MI_NOOP);
    }

    Fence->Emit(Dev, FenceId, FenceSlot);

    // Flush WriteCombined ringbuffer writes before advancing PRB0_TAIL
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);
    const KIRQL FlipIrql = Gen4LockFlip(Dev);
    Dev->RingReady = Dev->RingTail;
    if (Bitstream) Gen4DecoderStart(Dev, Blt->ExecAddress, Begin);
    if (!Gen4RingHeld(Dev)) Dev->RingHeldAt = Begin;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
        if (Gen4MustHold(Dev, &Dev->Pipes[i], Blt, Start, Skip)) Dev->RingHolds++;
    Gen4StartRing(Dev);
    Gen4UnlockFlip(Dev, FlipIrql);
    if (Bitstream) Gen4DecoderWatch(Dev);
    KeReleaseSpinLock(&Dev->RingLock, OldIrql);
    return STATUS_SUCCESS;
}

static const GEN4_FENCE g_Gen4Fence = { GEN4_FENCE_WORDS, Gen4EmitFence };

static NTSTATUS Gen4SubmitBlt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt)
{
    return Gen4SubmitPacket(Dev, FenceId, Blt, GEN3_HWS_FENCE_INDEX, &g_Gen4Fence);
}

// The ring drains in order, so once this marker lands every earlier submission has finished.
static NTSTATUS Gen4Preempt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId)
{
    return Gen4SubmitPacket(Dev, PreemptionFenceId, NULL, GEN3_HWS_PREEMPT_INDEX, &g_Gen4Fence);
}

VOID Gen4EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable)
{
    if (Dev->MmioBase == NULL) return;
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    Dev->VSyncEnabled = Enable;
    for (ULONG i = 0; i < Dev->PipeCount && Dev->Powered; ++i)
    {
        // While immediate flips are watched the source is on already, and a status must not get
        // lost. Without power it is set on the way up.
        const INTEL_PIPE* P = &Dev->Pipes[i];
        if (P->Flip.Watch) continue;
        // Also clears any status latched while the source was off.
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT),
                     (Enable ? GEN4_PIPESTAT_VBLANK_ENABLE : 0) | GEN4_PIPESTAT_VBLANK_STATUS);
        IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
    }
    Gen4UnlockFlip(Dev, OldIrql);
}

static BOOLEAN Gen4HandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents,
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
    Iir &= GEN3_IRQ_USER_INTERRUPT | Gen3PipeEvents(Dev) | (Dev->MonitorIrq ? GEN3_IRQ_HOTPLUG : 0) |
           (Dev->Decoder.Memory != NULL ? GEN4_IRQ_DECODER : 0);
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
        if ((Stat & GEN4_PIPESTAT_VBLANK_STATUS) && Gen4VBlankWanted(Dev, P))
        {
            if (Dev->VSyncEnabled) *OutEvents |= i ? INTEL_HW_EVENT_VSYNC2 : INTEL_HW_EVENT_VSYNC;
            P->VSyncTime = KeQueryPerformanceCounter(NULL).QuadPart;
            Action = Gen3FlipVBlank(P->Flip, Gen3GpuWaits(Dev, P) != FALSE);
            if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
        }
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT),
                     (Gen4VBlankWanted(Dev, P) ? GEN4_PIPESTAT_VBLANK_ENABLE : 0) | Stat);
        IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASTAT));
        if (Action == GEN3_FLIP_SHOW)
        {
            Gen4ShowPicture(Dev, P, P->Flip.Front);
            if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
        }
        if (Action == GEN3_FLIP_COPY) *OutEvents |= INTEL_HW_EVENT_COPY;
        KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    }
    IntelWrite32(Dev, INTEL_REG_IIR, Iir);
    IntelPostingRead32(Dev, INTEL_REG_IIR);

    if (Iir & GEN4_IRQ_DECODER)
    {
        // The main ring may have waited for this.
        KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
        Gen4StartRing(Dev);
        KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    }
    if (Iir & GEN3_IRQ_USER_INTERRUPT)
    {
        Dev->IrqCount++;
        KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
        Gen4ShowCopies(Dev);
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

ULONG Gen4ReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev)
{
    if ((Dev == NULL) || (Dev->HwsCpuBase == NULL))
    {
        return 0;
    }

    return Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX];
}

#pragma code_seg(pop)

// What is NULL has not been written for these chips.
static const INTEL_HW_OPS g_Gen4HwOps =
{
    Gen4Init,
    Gen4Cleanup,
    Gen4DumpState,
    Gen4SetMode,
    Gen4SetPrimarySurface,
    Gen4ShowPrimary,
    Gen4GttMapPages,
    Gen4GttUnmapPages,
    Gen4GetScanLine,
    Gen4SubmitBlt,
    Gen4HandleInterrupt,
    Gen4EnableVSync,
    Gen4ReadCompletedFence,
    Gen4Preempt,
#if DBG
    NULL, // Smoke
#endif
    Gen4Reset,
    Gen4Restart,
    Gen4ReadState,
    Gen4SetPointerShape,
    Gen4SetPointerPosition,
    Gen4CursorTurn,
    Gen4KillPointer,
    Gen4SetGamma,
    Gen4ShowColors,
    Gen4SetPower,
    Gen4SetOutput,
    Gen4StopPipe,
    Gen4CopyPicture,
    Gen4ReserveShadow,
    Gen4ReleaseShadow,
    NULL, // SetOverlay
    NULL, // FixTiming
    Gen4Retime,
    Gen3WatchMonitors,
    Gen4SeenMonitors,
    Gen4FindMonitors,
    Gen4PanelHasBacklight,
    Gen4PanelGetBrightness,
    Gen4PanelSetBrightness,
    Gen4PanelBacklightMark,
    Gen4SavingCan,
    Gen4SavePower,
    NULL, // BatchValid
    NULL, // OverlayValid
    Gen4LayoutStream,
    Gen4FinishStream,
    Gen4RenderGdi,
    Gen4RenderPresent
};

const INTEL_HW_OPS* Gen4GetHwOps(VOID)
{
    PAGED_CODE();
    return &g_Gen4HwOps;
}
