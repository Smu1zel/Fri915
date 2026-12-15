/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    wddm_render.cxx

Abstract:

    Full WDDM 1.1 VidMm (Aperture Segment / GTT paging) and VidSch
    (Device, Context, Present, Render, Patch, SubmitCommand, Fences)
    implementations for BASIC_DISPLAY_DRIVER.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "igfx_shared.h"
#include "intel_render.hxx"

// VidSch tracks relocations in DMA memory. The full command stays in
// driver-resident private data so SubmitCommand needs no CPU aperture VA.
struct IGFX_DMA_OFFSETS
{
    ULONG Dst, Src;
};

static ULONG AlignUp(_In_ ULONG Value, _In_ ULONG Alignment)
{
    return (Value + Alignment - 1) & ~(Alignment - 1);
}

static ULONG GetBppForD3dFormat(_In_ D3DDDIFORMAT Format)
{
    switch (Format)
    {
        case D3DDDIFMT_A8R8G8B8:
        case D3DDDIFMT_X8R8G8B8:
        case D3DDDIFMT_A8B8G8R8:
        case D3DDDIFMT_X8B8G8R8:
            return 32;
        case D3DDDIFMT_R5G6B5:
        case D3DDDIFMT_X1R5G5B5:
        case D3DDDIFMT_A1R5G5B5:
            return 16;
        case D3DDDIFMT_P8:
        case D3DDDIFMT_A8:
            return 8;
        default:
            return 32;
    }
}

#pragma code_seg("PAGE")

NTSTATUS BASIC_DISPLAY_DRIVER::GetStandardAllocationDriverData(
    _Inout_ DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA* pArgs)
{
    PAGED_CODE();

    if (pArgs == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    pArgs->AllocationPrivateDriverDataSize = sizeof(IGFX_ALLOCATION_PRIVDATA);
    pArgs->ResourcePrivateDriverDataSize = 0;

    if (pArgs->pAllocationPrivateDriverData == NULL)
    {
        IGFX_LOG_INFO("GetStandardAllocationDriverData(Type=%d, query size) -> %u",
                      (int)pArgs->StandardAllocationType, pArgs->AllocationPrivateDriverDataSize);
        return STATUS_SUCCESS;
    }

    IGFX_ALLOCATION_PRIVDATA* Priv = (IGFX_ALLOCATION_PRIVDATA*)pArgs->pAllocationPrivateDriverData;
    RtlZeroMemory(Priv, sizeof(*Priv));
    Priv->Magic = IGFX_ALLOC_PRIVDATA_MAGIC;

    switch (pArgs->StandardAllocationType)
    {
        case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE:
        {
            const D3DKMDT_SHAREDPRIMARYSURFACEDATA* Data = pArgs->pCreateSharedPrimarySurfaceData;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            Priv->Pitch = AlignUp(Priv->Width * (Priv->BitsPerPixel / 8), 64);
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 1;
            break;
        }
        case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
        {
            const D3DKMDT_SHADOWSURFACEDATA* Data = pArgs->pCreateShadowSurfaceData;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            Priv->Pitch = AlignUp(Priv->Width * (Priv->BitsPerPixel / 8), 64);
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 0;
            pArgs->pCreateShadowSurfaceData->Pitch = Priv->Pitch;
            break;
        }
        case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
        {
            const D3DKMDT_STAGINGSURFACEDATA* Data = pArgs->pCreateStagingSurfaceData;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)D3DDDIFMT_X8R8G8B8;
            Priv->BitsPerPixel = 32;
            Priv->Pitch = AlignUp(Priv->Width * 4, 64);
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 0;
            pArgs->pCreateStagingSurfaceData->Pitch = Priv->Pitch;
            break;
        }
        case D3DKMDT_STANDARDALLOCATION_GDISURFACE:
        {
            const D3DKMDT_GDISURFACEDATA* Data = pArgs->pCreateGdiSurfaceData;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            Priv->Pitch = AlignUp(Priv->Width * (Priv->BitsPerPixel / 8), 64);
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 0;
            pArgs->pCreateGdiSurfaceData->Pitch = Priv->Pitch;
            break;
        }
        default:
            IGFX_LOG_WARN("GetStandardAllocationDriverData: Unknown type %d", pArgs->StandardAllocationType);
            return STATUS_NOT_SUPPORTED;
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CreateAllocation(_Inout_ DXGKARG_CREATEALLOCATION* pCreateAllocation)
{
    PAGED_CODE();

    if (pCreateAllocation == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    for (UINT i = 0; i < pCreateAllocation->NumAllocations; ++i)
    {
        DXGK_ALLOCATIONINFO* pInfo = &pCreateAllocation->pAllocationInfo[i];
        IGFX_ALLOCATION* Alloc = new (BDD_POOL_TYPE::NonPaged) IGFX_ALLOCATION;
        if (Alloc == NULL)
        {
            return STATUS_NO_MEMORY;
        }
        RtlZeroMemory(Alloc, sizeof(*Alloc));

        if ((pInfo->pPrivateDriverData != NULL) &&
            (pInfo->PrivateDriverDataSize >= sizeof(IGFX_ALLOCATION_PRIVDATA)))
        {
            const IGFX_ALLOCATION_PRIVDATA* Priv = (const IGFX_ALLOCATION_PRIVDATA*)pInfo->pPrivateDriverData;
            if (Priv->Magic == IGFX_ALLOC_PRIVDATA_MAGIC)
            {
                Alloc->Width = Priv->Width;
                Alloc->Height = Priv->Height;
                Alloc->Pitch = Priv->Pitch;
                Alloc->BitsPerPixel = Priv->BitsPerPixel;
                Alloc->Format = (D3DDDIFORMAT)Priv->Format;
                Alloc->Size = AlignUp(max(Priv->Size, PAGE_SIZE), PAGE_SIZE);
                Alloc->IsPrimary = (Priv->IsPrimary != 0);
            }
        }

        if (Alloc->Size == 0)
        {
            Alloc->Width = 64;
            Alloc->Height = 64;
            Alloc->BitsPerPixel = 32;
            Alloc->Pitch = 256;
            Alloc->Format = D3DDDIFMT_A8R8G8B8;
            Alloc->Size = PAGE_SIZE * 4;
        }

        pInfo->hAllocation = Alloc;
        pInfo->Alignment = PAGE_SIZE;
        pInfo->Size = Alloc->Size;
        pInfo->PitchAlignedSize = 0;
        pInfo->HintedBank.Value = 0;
        pInfo->PreferredSegment.Value = 0;
        pInfo->PreferredSegment.SegmentId0 = 1;
        pInfo->PreferredSegment.Direction0 = 0;
        pInfo->SupportedReadSegmentSet = 1;  // Segment 1 (GTT Aperture)
        pInfo->SupportedWriteSegmentSet = 1; // Segment 1 (GTT Aperture)
        pInfo->EvictionSegmentSet = 0;
        pInfo->MaximumRenamingListLength = 0;
        pInfo->pAllocationUsageHint = NULL;
        pInfo->Flags.Value = 0;
        pInfo->Flags.CpuVisible = 1;

        if (Alloc->IsPrimary)
        {
            IGFX_LOG_INFO("CreateAllocation(Primary): %lux%lu pitch=%lu size=%lu",
                          Alloc->Width, Alloc->Height, Alloc->Pitch, Alloc->Size);
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::DestroyAllocation(_In_ CONST DXGKARG_DESTROYALLOCATION* pDestroyAllocation)
{
    PAGED_CODE();

    if (pDestroyAllocation == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    for (UINT i = 0; i < pDestroyAllocation->NumAllocations; ++i)
    {
        IGFX_ALLOCATION* Alloc = (IGFX_ALLOCATION*)pDestroyAllocation->pAllocationList[i];
        if (Alloc != NULL)
        {
            delete Alloc;
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::DescribeAllocation(_Inout_ DXGKARG_DESCRIBEALLOCATION* pDescribeAllocation)
{
    PAGED_CODE();

    if ((pDescribeAllocation == NULL) || (pDescribeAllocation->hAllocation == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    const IGFX_ALLOCATION* Alloc = (const IGFX_ALLOCATION*)pDescribeAllocation->hAllocation;
    pDescribeAllocation->Width = Alloc->Width;
    pDescribeAllocation->Height = Alloc->Height;
    pDescribeAllocation->Format = Alloc->Format;
    pDescribeAllocation->MultisampleMethod.NumSamples = 0;
    pDescribeAllocation->MultisampleMethod.NumQualityLevels = 0;
    pDescribeAllocation->RefreshRate.Numerator = 60;
    pDescribeAllocation->RefreshRate.Denominator = 1;
    pDescribeAllocation->PrivateDriverFormatAttribute = 0;

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CreateDevice(_Inout_ DXGKARG_CREATEDEVICE* pCreateDevice)
{
    PAGED_CODE();

    if (pCreateDevice == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    IGFX_DEVICE* Dev = new (BDD_POOL_TYPE::NonPaged) IGFX_DEVICE;
    if (Dev == NULL)
    {
        return STATUS_NO_MEMORY;
    }
    RtlZeroMemory(Dev, sizeof(*Dev));
    Dev->Adapter = this;
    Dev->hDxgkDevice = pCreateDevice->hDevice;
    Dev->Flags = pCreateDevice->Flags;

    IGFX_LOG_INFO("CreateDevice(hDxgkDevice=%p, SystemDevice=%u) -> %p",
                  pCreateDevice->hDevice, pCreateDevice->Flags.SystemDevice, Dev);

    pCreateDevice->hDevice = Dev;
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::DestroyDevice(_In_ HANDLE hDevice)
{
    PAGED_CODE();

    IGFX_DEVICE* Dev = (IGFX_DEVICE*)hDevice;
    if (Dev != NULL)
    {
        delete Dev;
    }
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::OpenAllocation(_In_ HANDLE hDevice, _In_ CONST DXGKARG_OPENALLOCATION* pOpenAllocation)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hDevice);

    if (pOpenAllocation == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    for (UINT i = 0; i < pOpenAllocation->NumAllocations; ++i)
    {
        DXGKARGCB_GETHANDLEDATA GetHandleData;
        RtlZeroMemory(&GetHandleData, sizeof(GetHandleData));
        GetHandleData.hObject = pOpenAllocation->pOpenAllocation[i].hAllocation;
        GetHandleData.Type = DXGK_HANDLE_ALLOCATION;
        GetHandleData.Flags.DeviceSpecific = 0;

        pOpenAllocation->pOpenAllocation[i].hDeviceSpecificAllocation =
            m_DxgkInterface.DxgkCbGetHandleData(&GetHandleData);
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CloseAllocation(_In_ HANDLE hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION* pCloseAllocation)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hDevice);
    UNREFERENCED_PARAMETER(pCloseAllocation);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CreateContext(_In_ HANDLE hDevice, _Inout_ DXGKARG_CREATECONTEXT* pCreateContext)
{
    PAGED_CODE();

    if ((hDevice == NULL) || (pCreateContext == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    IGFX_CONTEXT* Ctx = new (BDD_POOL_TYPE::NonPaged) IGFX_CONTEXT;
    if (Ctx == NULL)
    {
        return STATUS_NO_MEMORY;
    }
    RtlZeroMemory(Ctx, sizeof(*Ctx));
    Ctx->Device = (IGFX_DEVICE*)hDevice;
    Ctx->NodeOrdinal = pCreateContext->NodeOrdinal;
    Ctx->EngineAffinity = pCreateContext->EngineAffinity;

    IGFX_LOG_INFO("CreateContext(Node=%u, EngineAffinity=0x%X) -> %p",
                  pCreateContext->NodeOrdinal, pCreateContext->EngineAffinity, Ctx);

    pCreateContext->hContext = Ctx;
    pCreateContext->ContextInfo.DmaBufferSize = 64 * 1024;
    pCreateContext->ContextInfo.DmaBufferSegmentSet = 1;
    pCreateContext->ContextInfo.DmaBufferPrivateDataSize = sizeof(INTEL_BLT);
    pCreateContext->ContextInfo.AllocationListSize = 64;
    pCreateContext->ContextInfo.PatchLocationListSize = 64;

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::DestroyContext(_In_ HANDLE hContext)
{
    PAGED_CODE();

    IGFX_CONTEXT* Ctx = (IGFX_CONTEXT*)hContext;
    if (Ctx != NULL)
    {
        delete Ctx;
    }
    return STATUS_SUCCESS;
}

static bool DescribeBltSurface(const DXGK_ALLOCATIONLIST& entry, INTEL_BLT_SURFACE& s, ULONG limit)
{
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)entry.hDeviceSpecificAllocation;
    if (!a || a->BitsPerPixel != 32 ||
        (a->Format != D3DDDIFMT_X8R8G8B8 && a->Format != D3DDDIFMT_A8R8G8B8))
        return false;
    s.Width = a->Width;
    s.Height = a->Height;
    s.Size = a->Size;
    s.Pitch = a->Pitch;
    s.Offset = 0;
    if (!IntelBltSurfaceValid(s, limit))
        return false;
    // Nonresident allocations must be resolved by Patch before submission.
    if (!entry.SegmentId)
    {
        s.Offset = MAXULONG;
        return true;
    }
    s.Offset = entry.PhysicalAddress.LowPart;
    return entry.SegmentId == 1 && !entry.PhysicalAddress.HighPart && IntelBltSurfaceValid(s, limit);
}

NTSTATUS BASIC_DISPLAY_DRIVER::Present(_In_ HANDLE hContext, _Inout_ DXGKARG_PRESENT* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hContext);
    if (!p) return STATUS_INVALID_PARAMETER;
    if (p->Flags.Flip) return STATUS_SUCCESS;
    if (p->Flags.Blt == p->Flags.ColorFill || p->Flags.Rotate || p->Flags.LinearToSrgb ||
        p->Flags.SrcColorKey || p->Flags.DstColorKey)
        return STATUS_ILLEGAL_INSTRUCTION;

    const UINT patches = p->Flags.Blt ? 2 : 1;
    if (!p->pAllocationList || (p->SubRectCnt && !p->pDstSubRects) ||
        p->MultipassOffset > p->SubRectCnt)
        return STATUS_INVALID_PARAMETER;
    if (!p->pDmaBuffer || p->DmaSize < sizeof(IGFX_DMA_OFFSETS) ||
        !p->pDmaBufferPrivateData || p->DmaBufferPrivateDataSize < sizeof(INTEL_BLT) ||
        !p->pPatchLocationListOut || p->PatchLocationListOutSize < patches)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    INTEL_BLT* b = (INTEL_BLT*)p->pDmaBufferPrivateData;
    RtlZeroMemory(b, sizeof(*b));
    b->Magic = INTEL_BLT_MAGIC;
    b->Copy = p->Flags.Blt;
    b->Color = p->Color;
    const ULONG limit = m_HwDevice.VidMmApertureSize;
    const DXGK_ALLOCATIONLIST& dst = p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX];
    if (!DescribeBltSurface(dst, b->Dst, limit))
        return STATUS_GRAPHICS_CANNOTCOLORCONVERT;
    const RECT& d = p->DstRect;
    const RECT& s = p->SrcRect;
    if (b->Copy)
    {
        const DXGK_ALLOCATIONLIST& src = p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX];
        if (!DescribeBltSurface(src, b->Src, limit))
            return STATUS_GRAPHICS_CANNOTCOLORCONVERT;
        if (src.hDeviceSpecificAllocation == dst.hDeviceSpecificAllocation ||
            (LONGLONG)s.right - s.left != (LONGLONG)d.right - d.left ||
            (LONGLONG)s.bottom - s.top != (LONGLONG)d.bottom - d.top)
            return STATUS_ILLEGAL_INSTRUCTION;
    }

    const UINT first = p->MultipassOffset;
    const UINT count = min(p->SubRectCnt - first, INTEL_BLT_MAX_RECTS);
    for (UINT i = 0; i < count; ++i)
    {
        const RECT& r = p->pDstSubRects[first + i];
        if (r.left >= r.right || r.top >= r.bottom) continue;
        if (r.left < 0 || r.top < 0 || (ULONG)r.right > b->Dst.Width ||
            (ULONG)r.bottom > b->Dst.Height)
            return STATUS_INVALID_PARAMETER;
        INTEL_BLT_RECT& out = b->Rects[b->Count++];
        out.Left = r.left;
        out.Top = r.top;
        out.Right = r.right;
        out.Bottom = r.bottom;
        if (b->Copy)
        {
            LONGLONG x = (LONGLONG)r.left + s.left - d.left;
            LONGLONG y = (LONGLONG)r.top + s.top - d.top;
            if (x < 0 || y < 0 || x + r.right - r.left > b->Src.Width ||
                y + r.bottom - r.top > b->Src.Height)
                return STATUS_INVALID_PARAMETER;
            out.SrcX = (ULONG)x;
            out.SrcY = (ULONG)y;
        }
    }
    if (b->Dst.Offset != MAXULONG && b->Src.Offset != MAXULONG && !IntelBltValid(*b, limit))
        return STATUS_INVALID_PARAMETER;

    IGFX_DMA_OFFSETS* dma = (IGFX_DMA_OFFSETS*)p->pDmaBuffer;
    dma->Dst = b->Dst.Offset;
    dma->Src = b->Src.Offset;
    D3DDDI_PATCHLOCATIONLIST* list = p->pPatchLocationListOut;
    RtlZeroMemory(list, patches * sizeof(*list));
    list[0].AllocationIndex = DXGK_PRESENT_DESTINATION_INDEX;
    list[0].PatchOffset = FIELD_OFFSET(IGFX_DMA_OFFSETS, Dst);
    if (b->Copy)
    {
        list[1].AllocationIndex = DXGK_PRESENT_SOURCE_INDEX;
        list[1].SlotId = 1;
        list[1].PatchOffset = FIELD_OFFSET(IGFX_DMA_OFFSETS, Src);
    }
    p->pPatchLocationListOut += patches;
    p->pDmaBuffer = dma + 1;
    p->pDmaBufferPrivateData = b + 1;
    if (first + count < p->SubRectCnt)
    {
        p->MultipassOffset = first + count;
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    }
    return STATUS_SUCCESS;
}

// Validate the entire backing allocation, including both guard pages. Resolve
// relative to the allocation each time, never relative to an earlier patch.
static bool PrepareRenderTarget(INTEL_BLT* b, const DXGK_ALLOCATIONLIST& entry, ULONG limit)
{
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)entry.hDeviceSpecificAllocation;
    if (!entry.WriteOperation || !a || a->IsPrimary || a->BitsPerPixel != 32 ||
        a->Format != D3DDDIFMT_A8R8G8B8) return false;
    if (b->RenderOp == INTEL_RENDER_BATCH && b->Batch.Version == IGFX_BATCH_VERSION)
    {
        // V3 describes storage as 4 KiB rows. The packet supplies the actual
        // surface pitch. Check the snapshot against the real VidMm allocation
        // even when no placement has been assigned yet.
        if (a->Width != 1024 || a->Pitch != PAGE_SIZE || a->Height != a->Size / PAGE_SIZE ||
            a->Size <= 2 * IGFX_RENDER_GUARD ||
            !IntelRenderPlacementValid(0, limit, a->Size - 2 * IGFX_RENDER_GUARD) ||
            b->Dst.Size > a->Size - 2 * IGFX_RENDER_GUARD)
            return false;
        b->Dst.Size = a->Size - 2 * IGFX_RENDER_GUARD;
    }
    else
    {
        if (a->Size != IGFX_RENDER_ALLOCATION || a->Width != IGFX_SMOKE_SIDE ||
            a->Pitch != IGFX_SMOKE_SIDE * 4 || a->Height != IGFX_RENDER_ALLOCATION / (IGFX_SMOKE_SIDE * 4))
            return false;
        b->Dst.Width = b->Dst.Height = IGFX_SMOKE_SIDE;
        b->Dst.Pitch = a->Pitch;
        b->Dst.Size = IGFX_RENDER_BYTES;
    }
    if (!entry.SegmentId)
    {
        b->Dst.Offset = MAXULONG;
        return true;
    }
    return IntelRenderRelocate(*b, entry.SegmentId, entry.PhysicalAddress.HighPart,
                               entry.PhysicalAddress.LowPart, limit) && IntelSubmissionValid(*b, limit);
}

NTSTATUS BASIC_DISPLAY_DRIVER::Render(_In_ HANDLE hContext, _Inout_ DXGKARG_RENDER* p)
{
    PAGED_CODE();
    if (!hContext || !p || !p->pCommand ||
        (p->CommandLength != sizeof(IGFX_RENDER_COMMAND) && p->CommandLength != IGFX_BATCH_V2_BYTES &&
         p->CommandLength != sizeof(IGFX_BATCH_COMMAND)) ||
        p->MultipassOffset || !p->pAllocationList || p->AllocationListSize != 2 ||
        p->PatchLocationListInSize || m_HwDevice.DeviceId != PCI_DEVICE_ID_INTEL_915G)
        return STATUS_INVALID_PARAMETER;
    // Validate a single kernel copy, then retain only that copy in private data.
    IGFX_BATCH_COMMAND cmd = {};
    IGFX_RENDER_COMMAND fixed = {};
    INTEL_BLT_SURFACE layout = {};
    const bool batch = p->CommandLength != sizeof(fixed);
    __try
    {
        RtlCopyMemory(batch ? (void*)&cmd : (void*)&fixed, p->pCommand, p->CommandLength);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (p->pAllocationList[0].hDeviceSpecificAllocation ||
        !(batch ? (cmd.Version == (p->CommandLength == IGFX_BATCH_V2_BYTES ? 2u : IGFX_BATCH_VERSION) &&
                   IntelBatchValid(cmd, &layout)) : IntelRenderCommandValid(fixed)))
        return STATUS_INVALID_PARAMETER;
    if (!p->pDmaBuffer || p->DmaSize < sizeof(IGFX_DMA_OFFSETS) ||
        !p->pDmaBufferPrivateData || p->DmaBufferPrivateDataSize < sizeof(INTEL_BLT) ||
        !p->pPatchLocationListOut || !p->PatchLocationListOutSize)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    INTEL_BLT* b = (INTEL_BLT*)p->pDmaBufferPrivateData;
    RtlZeroMemory(b, sizeof(*b));
    b->Magic = INTEL_BLT_MAGIC;
    b->RenderOp = batch ? INTEL_RENDER_BATCH : fixed.Operation;
    if (batch)
    {
        b->Batch = cmd;
        b->Dst = layout;
    }
    if (!PrepareRenderTarget(b, p->pAllocationList[IGFX_RENDER_SLOT], m_HwDevice.VidMmApertureSize))
        return STATUS_INVALID_PARAMETER;
    IGFX_DMA_OFFSETS* dma = (IGFX_DMA_OFFSETS*)p->pDmaBuffer;
    dma->Dst = b->Dst.Offset;
    dma->Src = 0;
    D3DDDI_PATCHLOCATIONLIST* patch = p->pPatchLocationListOut;
    RtlZeroMemory(patch, sizeof(*patch));
    patch->AllocationIndex = IGFX_RENDER_SLOT;
    patch->AllocationOffset = IGFX_RENDER_GUARD;
    patch->PatchOffset = FIELD_OFFSET(IGFX_DMA_OFFSETS, Dst);
    p->pPatchLocationListOut = patch + 1;
    p->pDmaBuffer = dma + 1;
    p->pDmaBufferPrivateData = b + 1;
    if (batch)
    {
        static ULONG samples = 0;
        if (samples++ < 24)
            IGFX_LOG_INFO("Render v%u %lux%lu pitch=%lu words=%u reloc=%u initial offset=%x",
                          cmd.Version, b->Dst.Width, b->Dst.Height, b->Dst.Pitch,
                          cmd.Count, cmd.RelocWord, b->Dst.Offset);
    }
    else
        IGFX_LOG_INFO("Render op=%lu initial segment offset=%x", b->RenderOp, b->Dst.Offset);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Escape(_In_ CONST DXGKARG_ESCAPE* pEscape)
{
    PAGED_CODE();
#if DBG
    if (!pEscape || !pEscape->Flags.HardwareAccess || !pEscape->pPrivateDriverData ||
        pEscape->PrivateDriverDataSize != sizeof(IGFX_SMOKE) ||
        KeGetCurrentIrql() != PASSIVE_LEVEL || !m_HwDevice.Initialized ||
        !m_HwDevice.Ops || !m_HwDevice.Ops->Smoke)
        return STATUS_NOT_SUPPORTED;
    IGFX_SMOKE* request = (IGFX_SMOKE*)pEscape->pPrivateDriverData;
    const ULONG op = request->Operation;
    if (request->Magic != IGFX_SMOKE_MAGIC ||
        (op != IGFX_SMOKE_FILL && op != IGFX_SMOKE_TRIANGLE))
        return STATUS_INVALID_PARAMETER;
    request->Completed = 0;
    return m_HwDevice.Ops->Smoke(&m_HwDevice, op, request->Pixels, &request->Completed);
#else
    UNREFERENCED_PARAMETER(pEscape);
    return STATUS_NOT_SUPPORTED;
#endif
}

NTSTATUS BASIC_DISPLAY_DRIVER::BuildPagingBuffer(_Inout_ DXGKARG_BUILDPAGINGBUFFER* pBuildPagingBuffer)
{
    PAGED_CODE();

    if (pBuildPagingBuffer == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    switch (pBuildPagingBuffer->Operation)
    {
        case DXGK_OPERATION_MAP_APERTURE_SEGMENT:
        {
            static ULONG s_MapLogCount = 0;
            if (s_MapLogCount < 5)
            {
                s_MapLogCount++;
                IGFX_LOG_INFO("BuildPagingBuffer(MAP_APERTURE #%lu): SegPage=%Iu Pages=%Iu",
                              s_MapLogCount,
                              pBuildPagingBuffer->MapApertureSegment.OffsetInPages,
                              pBuildPagingBuffer->MapApertureSegment.NumberOfPages);
            }
            const auto& range = pBuildPagingBuffer->MapApertureSegment;
            const ULONG pages = m_HwDevice.VidMmApertureSize >> PAGE_SHIFT;
            if (range.OffsetInPages >= pages || range.NumberOfPages > pages - range.OffsetInPages)
                return STATUS_INVALID_PARAMETER;
            ULONG ByteOffset = m_HwDevice.VidMmApertureOffset +
                               (ULONG)(range.OffsetInPages << PAGE_SHIFT);
            return IntelHwGttMapPages(&m_HwDevice,
                                      ByteOffset,
                                      pBuildPagingBuffer->MapApertureSegment.pMdl,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.MdlOffset,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.NumberOfPages);
        }

        case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
        {
            const auto& range = pBuildPagingBuffer->UnmapApertureSegment;
            const ULONG pages = m_HwDevice.VidMmApertureSize >> PAGE_SHIFT;
            if (range.OffsetInPages >= pages || range.NumberOfPages > pages - range.OffsetInPages)
                return STATUS_INVALID_PARAMETER;
            ULONG ByteOffset = m_HwDevice.VidMmApertureOffset +
                               (ULONG)(range.OffsetInPages << PAGE_SHIFT);
            return IntelHwGttUnmapPages(&m_HwDevice,
                                        ByteOffset,
                                        (ULONG)pBuildPagingBuffer->UnmapApertureSegment.NumberOfPages);
        }

        case DXGK_OPERATION_FILL:
        case DXGK_OPERATION_TRANSFER:
        case DXGK_OPERATION_DISCARD_CONTENT:
            return STATUS_SUCCESS;

        default:
            IGFX_LOG_WARN("BuildPagingBuffer: Unhandled operation %d", pBuildPagingBuffer->Operation);
            return STATUS_SUCCESS;
    }
}

#pragma code_seg(push)
#pragma code_seg()
// Non-paged VidSch / Display / Interrupt routines (may execute at DISPATCH_LEVEL or DIRQL)

template<class T>
static INTEL_BLT* SubmissionRecord(const T* p)
{
    UINT start = p->DmaBufferPrivateDataSubmissionStartOffset;
    UINT end = p->DmaBufferPrivateDataSubmissionEndOffset;
    if (!p->pDmaBufferPrivateData || start > end || end > p->DmaBufferPrivateDataSize ||
        end - start != sizeof(INTEL_BLT) || (start & 3))
        return NULL;
    return (INTEL_BLT*)((UCHAR*)p->pDmaBufferPrivateData + start);
}

NTSTATUS BASIC_DISPLAY_DRIVER::Patch(_In_ CONST DXGKARG_PATCH* p)
{
    if (!p) return STATUS_INVALID_PARAMETER;
    if (p->Flags.Paging || p->Flags.NullRendering ||
        p->DmaBufferSubmissionStartOffset == p->DmaBufferSubmissionEndOffset)
        return STATUS_SUCCESS;

    INTEL_BLT* b = SubmissionRecord(p);
    UINT start = p->DmaBufferSubmissionStartOffset;
    UINT end = p->DmaBufferSubmissionEndOffset;
    bool validRange = p->pDmaBuffer && start <= end && end <= p->DmaBufferSize &&
                      end - start == sizeof(IGFX_DMA_OFFSETS) && p->pAllocationList;
    if (b && b->RenderOp)
    {
        // Render already validated the allocation. Only the placement can change.
        // Invalidate stale prepatch data first. On a scheduler inconsistency the
        // submit guard stops the queue without issuing an unsafe GPU write.
        b->Dst.Offset = MAXULONG;
        const UINT first = p->PatchLocationListSubmissionStart;
        const D3DDDI_PATCHLOCATIONLIST* loc =
            p->pPatchLocationList && p->PatchLocationListSubmissionLength == 1 &&
            first < p->PatchLocationListSize ? &p->pPatchLocationList[first] : NULL;
        if (!validRange || !loc || loc->AllocationIndex != IGFX_RENDER_SLOT ||
            loc->AllocationIndex >= p->AllocationListSize || loc->AllocationOffset != IGFX_RENDER_GUARD ||
            loc->PatchOffset != FIELD_OFFSET(IGFX_DMA_OFFSETS, Dst))
        {
            IGFX_LOG_ERR("Invalid Render relocation list for fence %u", p->SubmissionFenceId);
            return STATUS_SUCCESS;
        }
        const DXGK_ALLOCATIONLIST& target = p->pAllocationList[loc->AllocationIndex];
        if (!IntelRenderRelocate(*b, target.SegmentId, target.PhysicalAddress.HighPart,
                                 target.PhysicalAddress.LowPart, m_HwDevice.VidMmApertureSize))
        {
            IGFX_LOG_ERR("Invalid Render placement for fence %u", p->SubmissionFenceId);
            return STATUS_SUCCESS;
        }
        IGFX_DMA_OFFSETS* offsets = (IGFX_DMA_OFFSETS*)((UCHAR*)p->pDmaBuffer + start);
        offsets->Dst = b->Dst.Offset;
        offsets->Src = 0;
        static ULONG patchSamples = 0;
        if (patchSamples++ < 24) IGFX_LOG_INFO("Patch Render op=%lu segment offset=%x", b->RenderOp, b->Dst.Offset);
        return STATUS_SUCCESS;
    }
    if (!b || b->Magic != INTEL_BLT_MAGIC || !validRange ||
        p->AllocationListSize <= DXGK_PRESENT_DESTINATION_INDEX) return STATUS_INVALID_PARAMETER;
    const DXGK_ALLOCATIONLIST& dst = p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX];
    if (dst.SegmentId != 1 || dst.PhysicalAddress.HighPart) return STATUS_INVALID_PARAMETER;
    b->Dst.Offset = dst.PhysicalAddress.LowPart;
    if (b->Copy)
    {
        const DXGK_ALLOCATIONLIST& src = p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX];
        if (src.SegmentId != 1 || src.PhysicalAddress.HighPart) return STATUS_INVALID_PARAMETER;
        b->Src.Offset = src.PhysicalAddress.LowPart;
    }
    if (!IntelBltValid(*b, m_HwDevice.VidMmApertureSize)) return STATUS_INVALID_PARAMETER;
    IGFX_DMA_OFFSETS* dma = (IGFX_DMA_OFFSETS*)((UCHAR*)p->pDmaBuffer + start);
    dma->Dst = b->Dst.Offset;
    dma->Src = b->Src.Offset;
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SubmitCommand(_In_ CONST DXGKARG_SUBMITCOMMAND* p)
{
    if (!p) return STATUS_INVALID_PARAMETER;
    const INTEL_BLT* b = NULL;
    if (!p->Flags.Paging && !p->Flags.NullRendering && !p->Flags.Flip &&
        p->DmaBufferSubmissionEndOffset != p->DmaBufferSubmissionStartOffset)
    {
        b = SubmissionRecord(p);
        if (!b || !IntelSubmissionValid(*b, m_HwDevice.VidMmApertureSize) ||
            p->DmaBufferSubmissionEndOffset < p->DmaBufferSubmissionStartOffset ||
            p->DmaBufferSubmissionEndOffset > p->DmaBufferSize ||
            p->DmaBufferSubmissionEndOffset - p->DmaBufferSubmissionStartOffset != sizeof(IGFX_DMA_OFFSETS))
        {
            IGFX_LOG_ERR("Invalid submission fence=%u private=%u..%u",
                         p->SubmissionFenceId, p->DmaBufferPrivateDataSubmissionStartOffset,
                         p->DmaBufferPrivateDataSubmissionEndOffset);
            KIRQL irql;
            KeAcquireSpinLock(&m_HwDevice.RingLock, &irql);
            m_HwDevice.SubmissionStopped = TRUE;
            KeReleaseSpinLock(&m_HwDevice.RingLock, irql);
            return STATUS_SUCCESS;
        }
        static ULONG logged = 0;
        static ULONG renderSamples = 0;
        if (b->RenderOp && renderSamples++ < 24)
            IGFX_LOG_INFO("PRB0 Render op=%lu GTT=%x fence=%u", b->RenderOp,
                          m_HwDevice.VidMmApertureOffset + b->Dst.Offset, p->SubmissionFenceId);
        else if (!b->RenderOp && logged++ < 8)
            IGFX_LOG_INFO("PRB0 BLT copy=%lu rects=%lu dma=%x dst=%x src=%x fence=%u",
                          b->Copy, b->Count, p->DmaBufferPhysicalAddress.LowPart,
                          b->Dst.Offset, b->Src.Offset, p->SubmissionFenceId);
    }
    // A failing DDI return bugchecks VidSch. Leave a stalled queue outstanding
    // for watchdog recovery, never synthesize completion or bypass older work.
    NTSTATUS status = IntelHwSubmitBlt(&m_HwDevice, p->SubmissionFenceId, b);
    if (!NT_SUCCESS(status) && status != STATUS_DEVICE_NOT_READY)
        IGFX_LOG_ERR("PRB0 stopped at fence %u status=%x", p->SubmissionFenceId, status);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::PreemptCommand(_In_ CONST DXGKARG_PREEMPTCOMMAND* pPreemptCommand)
{
    UNREFERENCED_PARAMETER(pPreemptCommand);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::QueryCurrentFence(_Inout_ DXGKARG_QUERYCURRENTFENCE* pCurrentFence)
{
    if (pCurrentFence == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (m_HwDevice.RingInitialized)
    {
        pCurrentFence->CurrentFence = IntelHwReadCompletedFence(&m_HwDevice);
    }
    else
    {
        pCurrentFence->CurrentFence = m_LastCompletedFence;
    }
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::ResetFromTimeout(VOID)
{
    if (!m_HwDevice.Ops || !m_HwDevice.Ops->ResetRing) return STATUS_DEVICE_NOT_READY;
    return m_HwDevice.Ops->ResetRing(&m_HwDevice);
}

NTSTATUS BASIC_DISPLAY_DRIVER::RestartFromTimeout(VOID)
{
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CollectDbgInfo(_In_ CONST DXGKARG_COLLECTDBGINFO* pCollectDbgInfo)
{
    UNREFERENCED_PARAMETER(pCollectDbgInfo);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetVidPnSourceAddress(_In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* pSetVidPnSourceAddress)
{
    if ((pSetVidPnSourceAddress == NULL) || (pSetVidPnSourceAddress->VidPnSourceId >= MAX_VIEWS))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG ApertureOffset = m_HwDevice.VidMmApertureOffset + pSetVidPnSourceAddress->PrimaryAddress.LowPart;
    ULONG Pitch = m_CurrentModes[pSetVidPnSourceAddress->VidPnSourceId].DispInfo.Pitch;

    static ULONG s_FlipLogCount = 0;
    if (s_FlipLogCount < 5)
    {
        s_FlipLogCount++;
        IGFX_LOG_INFO("SetVidPnSourceAddress(#%lu): Seg=%u SegOff=0x%08X -> ApertureOff=0x%08X Pitch=%lu",
                      s_FlipLogCount,
                      pSetVidPnSourceAddress->PrimarySegment,
                      pSetVidPnSourceAddress->PrimaryAddress.LowPart,
                      ApertureOffset,
                      Pitch);
    }

    return IntelHwSetPrimarySurface(&m_HwDevice, pSetVidPnSourceAddress->VidPnSourceId, ApertureOffset, Pitch);
}

NTSTATUS BASIC_DISPLAY_DRIVER::GetScanLine(_Inout_ DXGKARG_GETSCANLINE* pGetScanLine)
{
    if ((pGetScanLine == NULL) || (pGetScanLine->VidPnTargetId >= MAX_CHILDREN))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG ScanLine = IntelHwGetScanLine(&m_HwDevice, 0);
    ULONG VActive = m_CurrentModes[0].DispInfo.Height;
    if (VActive == 0)
    {
        VActive = 768;
    }

    pGetScanLine->ScanLine = ScanLine;
    pGetScanLine->InVerticalBlank = (ScanLine >= VActive) ? TRUE : FALSE;
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::ControlInterrupt(_In_ CONST DXGK_INTERRUPT_TYPE InterruptType, _In_ BOOLEAN EnableInterrupt)
{
    if (InterruptType == DXGK_INTERRUPT_CRTC_VSYNC)
    {
        m_VSyncEnabled = EnableInterrupt;
    }
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetPalette(_In_ CONST DXGKARG_SETPALETTE* pSetPalette)
{
    UNREFERENCED_PARAMETER(pSetPalette);
    return STATUS_SUCCESS;
}

#pragma code_seg(pop)
