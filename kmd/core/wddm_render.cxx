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

#define IGFX_DMA_MAGIC      0x444D4131u // 'DMA1'
#define IGFX_MAX_BLT_RECTS  128

typedef enum _IGFX_DMA_OP
{
    IGFX_DMA_OP_NOP = 0,
    IGFX_DMA_OP_BLT = 1,
    IGFX_DMA_OP_COLORFILL = 2
} IGFX_DMA_OP;

typedef struct _IGFX_DMA_HEADER
{
    ULONG       Magic;
    IGFX_DMA_OP Op;
    ULONG       SrcAllocIndex;
    ULONG       DstAllocIndex;
    ULONG       SrcApertureOffset;
    ULONG       DstApertureOffset;
    ULONG       SrcSize;
    ULONG       DstSize;
    ULONG       SrcPitch;
    ULONG       DstPitch;
    ULONG       Bpp;
    ULONG       Color;
    RECT        DstRect;
    RECT        SrcRect;
    ULONG       SubRectCount;
    RECT        SubRects[IGFX_MAX_BLT_RECTS];
} IGFX_DMA_HEADER;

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
    pCreateContext->ContextInfo.DmaBufferPrivateDataSize = 64;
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

NTSTATUS BASIC_DISPLAY_DRIVER::Present(_In_ HANDLE hContext, _Inout_ DXGKARG_PRESENT* pPresent)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hContext);

    if (pPresent == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    // For flip-only presents, no DMA commands are required; SetVidPnSourceAddress performs the flip.
    if (pPresent->Flags.Flip)
    {
        return STATUS_SUCCESS;
    }

    if ((pPresent->pDmaBuffer != NULL) && (pPresent->DmaSize >= sizeof(IGFX_DMA_HEADER)))
    {
        IGFX_DMA_HEADER* Hdr = (IGFX_DMA_HEADER*)pPresent->pDmaBuffer;
        RtlZeroMemory(Hdr, sizeof(*Hdr));
        Hdr->Magic = IGFX_DMA_MAGIC;

        const IGFX_ALLOCATION* DstAlloc =
            (const IGFX_ALLOCATION*)pPresent->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation;
        const IGFX_ALLOCATION* SrcAlloc =
            (const IGFX_ALLOCATION*)pPresent->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation;

        Hdr->DstAllocIndex = DXGK_PRESENT_DESTINATION_INDEX;
        Hdr->SrcAllocIndex = DXGK_PRESENT_SOURCE_INDEX;
        // Pre-populate addresses from pAllocationList! In WDDM, dxgkrnl skips DxgkDdiPatch
        // whenever all referenced allocations are already resident at the same addresses.
        Hdr->DstApertureOffset = pPresent->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].PhysicalAddress.LowPart;
        Hdr->SrcApertureOffset = pPresent->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].PhysicalAddress.LowPart;
        Hdr->DstSize = (DstAlloc != NULL) ? DstAlloc->Size : 0;
        Hdr->SrcSize = (SrcAlloc != NULL) ? SrcAlloc->Size : 0;
        Hdr->DstPitch = (DstAlloc != NULL) ? DstAlloc->Pitch : 0;
        Hdr->SrcPitch = (SrcAlloc != NULL) ? SrcAlloc->Pitch : 0;
        Hdr->Bpp = (DstAlloc != NULL) ? DstAlloc->BitsPerPixel : 32;
        Hdr->DstRect = pPresent->DstRect;
        Hdr->SrcRect = pPresent->SrcRect;
        Hdr->Color = pPresent->Color;

        if (pPresent->Flags.ColorFill)
        {
            Hdr->Op = IGFX_DMA_OP_COLORFILL;
        }
        else if (pPresent->Flags.Blt)
        {
            Hdr->Op = IGFX_DMA_OP_BLT;
        }
        else
        {
            Hdr->Op = IGFX_DMA_OP_NOP;
        }

        static ULONG s_PresentLogCount = 0;
        if (s_PresentLogCount < 5)
        {
            s_PresentLogCount++;
            IGFX_LOG_INFO("Present(#%lu): Op=%d SubRects=%u DstPitch=%lu SrcPitch=%lu",
                          s_PresentLogCount, (int)Hdr->Op, pPresent->SubRectCnt, Hdr->DstPitch, Hdr->SrcPitch);
        }

        ULONG RectsToCopy = min(pPresent->SubRectCnt, (UINT)IGFX_MAX_BLT_RECTS);
        Hdr->SubRectCount = RectsToCopy;
        for (ULONG i = 0; i < RectsToCopy; ++i)
        {
            Hdr->SubRects[i] = pPresent->pDstSubRects[i];
        }

        pPresent->pDmaBuffer = (UCHAR*)pPresent->pDmaBuffer + sizeof(IGFX_DMA_HEADER);

        // Emit patch location entries for destination and source so VidMm guarantees
        // both allocations are resident in Segment 1 and patched in DxgkDdiPatch.
        if ((pPresent->pPatchLocationListOut != NULL) &&
            ((pPresent->pPatchLocationListOut + 2) <= pPresent->pPatchLocationListOut + pPresent->PatchLocationListOutSize))
        {
            D3DDDI_PATCHLOCATIONLIST* PatchOut = pPresent->pPatchLocationListOut;
            RtlZeroMemory(PatchOut, sizeof(D3DDDI_PATCHLOCATIONLIST) * 2);

            PatchOut[0].AllocationIndex = DXGK_PRESENT_DESTINATION_INDEX;
            PatchOut[0].SlotId = 0;
            PatchOut[0].PatchOffset = FIELD_OFFSET(IGFX_DMA_HEADER, DstApertureOffset);
            PatchOut[0].SplitOffset = 0;

            PatchOut[1].AllocationIndex = DXGK_PRESENT_SOURCE_INDEX;
            PatchOut[1].SlotId = 1;
            PatchOut[1].PatchOffset = FIELD_OFFSET(IGFX_DMA_HEADER, SrcApertureOffset);
            PatchOut[1].SplitOffset = 0;

            pPresent->pPatchLocationListOut += 2;
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Render(_In_ HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hContext);
    UNREFERENCED_PARAMETER(pRender);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Escape(_In_ CONST DXGKARG_ESCAPE* pEscape)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(pEscape);
    return STATUS_NOT_SUPPORTED;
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
            ULONG ByteOffset = m_HwDevice.VidMmApertureOffset +
                               (ULONG)(pBuildPagingBuffer->MapApertureSegment.OffsetInPages << PAGE_SHIFT);
            return IntelHwGttMapPages(&m_HwDevice,
                                      ByteOffset,
                                      pBuildPagingBuffer->MapApertureSegment.pMdl,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.MdlOffset,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.NumberOfPages);
        }

        case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
        {
            ULONG ByteOffset = m_HwDevice.VidMmApertureOffset +
                               (ULONG)(pBuildPagingBuffer->UnmapApertureSegment.OffsetInPages << PAGE_SHIFT);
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

NTSTATUS BASIC_DISPLAY_DRIVER::Patch(_In_ CONST DXGKARG_PATCH* pPatch)
{
    if ((pPatch == NULL) || (pPatch->pDmaBuffer == NULL))
    {
        return STATUS_SUCCESS;
    }

    if ((pPatch->DmaBufferSubmissionEndOffset - pPatch->DmaBufferSubmissionStartOffset) >= sizeof(IGFX_DMA_HEADER))
    {
        IGFX_DMA_HEADER* Hdr = (IGFX_DMA_HEADER*)((UCHAR*)pPatch->pDmaBuffer + pPatch->DmaBufferSubmissionStartOffset);
        if (Hdr->Magic == IGFX_DMA_MAGIC)
        {
            UINT DstSeg = 0;
            UINT SrcSeg = 0;
            if (Hdr->DstAllocIndex < pPatch->AllocationListSize)
            {
                DstSeg = pPatch->pAllocationList[Hdr->DstAllocIndex].SegmentId;
                Hdr->DstApertureOffset = pPatch->pAllocationList[Hdr->DstAllocIndex].PhysicalAddress.LowPart;
            }
            if (Hdr->SrcAllocIndex < pPatch->AllocationListSize)
            {
                SrcSeg = pPatch->pAllocationList[Hdr->SrcAllocIndex].SegmentId;
                Hdr->SrcApertureOffset = pPatch->pAllocationList[Hdr->SrcAllocIndex].PhysicalAddress.LowPart;
            }

            static ULONG s_PatchLogCount = 0;
            if (s_PatchLogCount < 5)
            {
                s_PatchLogCount++;
                IGFX_LOG_INFO("Patch(#%lu): Op=%d Dst(Seg=%u Off=0x%X Size=%lu) Src(Seg=%u Off=0x%X Size=%lu) Rect=(%ld,%ld-%ld,%ld)",
                              s_PatchLogCount, (int)Hdr->Op,
                              DstSeg, Hdr->DstApertureOffset, Hdr->DstSize,
                              SrcSeg, Hdr->SrcApertureOffset, Hdr->SrcSize,
                              (Hdr->SubRectCount > 0) ? Hdr->SubRects[0].left : 0,
                              (Hdr->SubRectCount > 0) ? Hdr->SubRects[0].top : 0,
                              (Hdr->SubRectCount > 0) ? Hdr->SubRects[0].right : 0,
                              (Hdr->SubRectCount > 0) ? Hdr->SubRects[0].bottom : 0);
            }
        }
    }

    return STATUS_SUCCESS;
}

typedef struct _IGFX_SYNC_FENCE_CTX
{
    BASIC_DISPLAY_DRIVER* Driver;
    UINT                  NodeOrdinal;
    UINT                  FenceId;
} IGFX_SYNC_FENCE_CTX;

static BOOLEAN SyncNotifyDmaCompleted(_In_ PVOID Context)
{
    IGFX_SYNC_FENCE_CTX* Ctx = (IGFX_SYNC_FENCE_CTX*)Context;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA NotifyData;
    RtlZeroMemory(&NotifyData, sizeof(NotifyData));
    NotifyData.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
    NotifyData.DmaCompleted.SubmissionFenceId = Ctx->FenceId;
    NotifyData.DmaCompleted.NodeOrdinal = Ctx->NodeOrdinal;

    Ctx->Driver->GetDxgkInterface()->DxgkCbNotifyInterrupt(
        Ctx->Driver->GetDxgkInterface()->DeviceHandle,
        &NotifyData);

    Ctx->Driver->GetDxgkInterface()->DxgkCbQueueDpc(
        Ctx->Driver->GetDxgkInterface()->DeviceHandle);

    return TRUE;
}

static VOID ExecuteCpuPresentDma(_In_ const INTEL_HW_DEVICE* Dev, _In_ const IGFX_DMA_HEADER* Hdr)
{
    if ((Dev->ApertureCpuBase == NULL) || (Hdr->DstPitch == 0) || (Hdr->Bpp == 0))
    {
        return;
    }

    ULONG BytesPerPixel = Hdr->Bpp / 8;
    if ((BytesPerPixel == 0) || (Hdr->DstApertureOffset >= Dev->ApertureCpuSize))
    {
        return;
    }

    UCHAR* DstBase = Dev->ApertureCpuBase + Hdr->DstApertureOffset;
    ULONG  DstMaxBytes = min(Hdr->DstSize, Dev->ApertureCpuSize - Hdr->DstApertureOffset);

    if (Hdr->Op == IGFX_DMA_OP_COLORFILL)
    {
        for (ULONG r = 0; r < Hdr->SubRectCount; ++r)
        {
            const RECT* Rc = &Hdr->SubRects[r];
            if ((Rc->right <= Rc->left) || (Rc->bottom <= Rc->top) || (Rc->left < 0) || (Rc->top < 0))
            {
                continue;
            }

            ULONG WidthPx = (ULONG)(Rc->right - Rc->left);
            for (LONG y = Rc->top; y < Rc->bottom; ++y)
            {
                ULONG RowOff = (ULONG)y * Hdr->DstPitch + (ULONG)Rc->left * BytesPerPixel;
                if ((RowOff + WidthPx * BytesPerPixel) > DstMaxBytes)
                {
                    break;
                }
                if (BytesPerPixel == 4)
                {
                    ULONG* Row = (ULONG*)(DstBase + RowOff);
                    for (ULONG x = 0; x < WidthPx; ++x)
                    {
                        Row[x] = Hdr->Color;
                    }
                }
                else
                {
                    RtlFillMemory(DstBase + RowOff, WidthPx * BytesPerPixel, (UCHAR)(Hdr->Color & 0xFF));
                }
            }
        }
    }
    else if ((Hdr->Op == IGFX_DMA_OP_BLT) && (Hdr->SrcPitch != 0) && (Hdr->SrcApertureOffset < Dev->ApertureCpuSize))
    {
        const UCHAR* SrcBase = Dev->ApertureCpuBase + Hdr->SrcApertureOffset;
        ULONG SrcMaxBytes = min(Hdr->SrcSize, Dev->ApertureCpuSize - Hdr->SrcApertureOffset);
        LONG DeltaX = Hdr->SrcRect.left - Hdr->DstRect.left;
        LONG DeltaY = Hdr->SrcRect.top - Hdr->DstRect.top;

        for (ULONG r = 0; r < Hdr->SubRectCount; ++r)
        {
            const RECT* Rc = &Hdr->SubRects[r];
            if ((Rc->right <= Rc->left) || (Rc->bottom <= Rc->top) || (Rc->left < 0) || (Rc->top < 0))
            {
                continue;
            }

            ULONG CopyBytes = (ULONG)(Rc->right - Rc->left) * BytesPerPixel;
            for (LONG y = Rc->top; y < Rc->bottom; ++y)
            {
                LONG SrcY = y + DeltaY;
                LONG SrcX = Rc->left + DeltaX;
                if ((SrcY < 0) || (SrcX < 0))
                {
                    continue;
                }

                ULONG DstOff = (ULONG)y * Hdr->DstPitch + (ULONG)Rc->left * BytesPerPixel;
                ULONG SrcOff = (ULONG)SrcY * Hdr->SrcPitch + (ULONG)SrcX * BytesPerPixel;
                if (((DstOff + CopyBytes) > DstMaxBytes) || ((SrcOff + CopyBytes) > SrcMaxBytes))
                {
                    continue;
                }

                RtlCopyMemory(DstBase + DstOff, SrcBase + SrcOff, CopyBytes);
            }
        }
    }
}

NTSTATUS BASIC_DISPLAY_DRIVER::SubmitCommand(_In_ CONST DXGKARG_SUBMITCOMMAND* pSubmitCommand)
{
    if (pSubmitCommand == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    // Milestone 2.2: Execute any CPU Present Blt/ColorFill packet from the persistently
    // mapped aperture window before completing the fence.
    if (!pSubmitCommand->Flags.Paging &&
        (m_HwDevice.ApertureCpuBase != NULL) &&
        (pSubmitCommand->DmaBufferSubmissionEndOffset > pSubmitCommand->DmaBufferSubmissionStartOffset) &&
        ((pSubmitCommand->DmaBufferSubmissionEndOffset - pSubmitCommand->DmaBufferSubmissionStartOffset) >= sizeof(IGFX_DMA_HEADER)))
    {
        ULONG DmaOff = pSubmitCommand->DmaBufferPhysicalAddress.LowPart + pSubmitCommand->DmaBufferSubmissionStartOffset;
        if ((DmaOff + sizeof(IGFX_DMA_HEADER)) <= m_HwDevice.ApertureCpuSize)
        {
            const IGFX_DMA_HEADER* Hdr = (const IGFX_DMA_HEADER*)(m_HwDevice.ApertureCpuBase + DmaOff);
            if (Hdr->Magic == IGFX_DMA_MAGIC)
            {
                static ULONG s_SubLogCount = 0;
                if (s_SubLogCount < 5)
                {
                    s_SubLogCount++;
                    IGFX_LOG_INFO("SubmitCommand(#%lu): DmaOff=0x%X Op=%d DstOff=0x%X SrcOff=0x%X",
                                  s_SubLogCount, DmaOff, (int)Hdr->Op, Hdr->DstApertureOffset, Hdr->SrcApertureOffset);
                }
                ExecuteCpuPresentDma(&m_HwDevice, Hdr);
            }
        }
    }

    // Milestone 2.3a: Submit a real GPU fence packet (MI_STORE_DWORD_INDEX + MI_USER_INTERRUPT)
    // to PRB0 so the GMA 900 command streamer executes it and raises a PCI IRQ on completion.
    NTSTATUS Status = IntelHwSubmitFence(&m_HwDevice, pSubmitCommand->SubmissionFenceId);
    if (NT_SUCCESS(Status))
    {
        return STATUS_SUCCESS;
    }

    // Fallback if ringbuffer is not initialized
    m_LastCompletedFence = pSubmitCommand->SubmissionFenceId;

    IGFX_SYNC_FENCE_CTX SyncCtx;
    SyncCtx.Driver = this;
    SyncCtx.NodeOrdinal = 0;
    SyncCtx.FenceId = pSubmitCommand->SubmissionFenceId;

    BOOLEAN SyncRet = FALSE;
    Status = m_DxgkInterface.DxgkCbSynchronizeExecution(
        m_DxgkInterface.DeviceHandle,
        SyncNotifyDmaCompleted,
        &SyncCtx,
        0,
        &SyncRet);

    if (!NT_SUCCESS(Status))
    {
        SyncNotifyDmaCompleted(&SyncCtx);
    }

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
    return STATUS_SUCCESS;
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
