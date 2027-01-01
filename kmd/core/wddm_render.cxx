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
#include "intel_exec.hxx"
#include "intel_gdi.hxx"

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

// Largest side of a surface. Keeps the size of one with 32 bits per pixel below 4 GB.
#define IGFX_MAX_SIDE 32767u

#pragma code_seg("PAGE")

// Must windows live in system memory instead of a texture?
//
// One that is larger than a texture, 2048 on Gen 3, always does. If it had a texture before, the
// compositor of Windows 7 goes on showing the old area only, so it must not have had one. While both
// monitors together are larger than a texture, any window can become so. Then none gets one, and Windows
// asks again for all of them when a monitor comes or goes, also for the background.
// The textures of Gen 4 are large enough for any two monitors.
BOOLEAN BASIC_DISPLAY_DRIVER::AreMemoryWindows()
{
    PAGED_CODE();

    if (ChildCount() < 2 || IntelHasStateStreams(&m_HwDevice)) return FALSE;
    ULONG SumX = 0, SumY = 0;
    for (ULONG i = 0; i < m_HwDevice.PipeCount; ++i)
    {
        if (!TargetsOf(i)) continue;
        const CURRENT_BDD_MODE& Mode = m_CurrentModes[i];
        const BOOLEAN Turned = TurnsOf(Mode.Rotation) & 1;
        SumX += Turned ? Mode.SrcModeHeight : Mode.SrcModeWidth;
        SumY += Turned ? Mode.SrcModeWidth : Mode.SrcModeHeight;
    }
    return SumX > INTEL_BLT_STRETCH_SIDE || SumY > INTEL_BLT_STRETCH_SIDE;
}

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
        static LONG samples = 0; // Every window resize gets here
        if (InterlockedIncrement(&samples) <= 8)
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
            if (Data->Width > IGFX_MAX_SIDE || Data->Height > IGFX_MAX_SIDE) return STATUS_INVALID_PARAMETER;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            Priv->Pitch = IgfxPitch(Priv->Width * (Priv->BitsPerPixel / 8));
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 1;
            Priv->RefreshNumerator = Data->RefreshRate.Numerator;
            Priv->RefreshDenominator = Data->RefreshRate.Denominator;
            break;
        }
        case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
        {
            const D3DKMDT_SHADOWSURFACEDATA* Data = pArgs->pCreateShadowSurfaceData;
            if (Data->Width > IGFX_MAX_SIDE || Data->Height > IGFX_MAX_SIDE) return STATUS_INVALID_PARAMETER;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            Priv->Pitch = IgfxPitch(Priv->Width * (Priv->BitsPerPixel / 8));
            Priv->Size = AlignUp(Priv->Pitch * Priv->Height, PAGE_SIZE);
            Priv->IsPrimary = 0;
            pArgs->pCreateShadowSurfaceData->Pitch = Priv->Pitch;
            break;
        }
        case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
        {
            const D3DKMDT_STAGINGSURFACEDATA* Data = pArgs->pCreateStagingSurfaceData;
            if (Data->Width > IGFX_MAX_SIDE || Data->Height > IGFX_MAX_SIDE) return STATUS_INVALID_PARAMETER;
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
            if (Data->Width > IGFX_MAX_SIDE || Data->Height > IGFX_MAX_SIDE) return STATUS_INVALID_PARAMETER;
            if (Data->Type == D3DKMDT_GDISURFACE_TEXTURE && AreMemoryWindows()) return STATUS_NOT_SUPPORTED;
            Priv->GdiType = (UINT32)Data->Type;
            Priv->Width = Data->Width;
            Priv->Height = Data->Height;
            Priv->Format = (UINT32)Data->Format;
            Priv->BitsPerPixel = GetBppForD3dFormat(Data->Format);
            // Only the GPU works with textures: GDI draws into them, and the compositor and DirectX open them. The user-mode
            // driver learns from Tiled how they are laid out. Windows itself reads and writes all other types.
            if (Data->Type == D3DKMDT_GDISURFACE_TEXTURE && IntelHasTiledWindows(&m_HwDevice))
                Priv->Pitch = IntelWindowTilePitch(Priv->Width, Priv->Height, Priv->BitsPerPixel);
            if (Priv->Pitch)
            {
                Priv->Tiled = 1;
                Priv->Size = Priv->Pitch * AlignUp(Priv->Height, INTEL_TILE_ROWS);
                pArgs->pCreateGdiSurfaceData->Pitch = Priv->Pitch;
                break;
            }
            // cdd.dll refuses staging buffers whose pitch is not the plain row size, but goes on using them.
            Priv->Pitch = Data->Type == D3DKMDT_GDISURFACE_TEXTURE ?
                          IgfxPitch(Priv->Width * (Priv->BitsPerPixel / 8)) :
                          AlignUp(Priv->Width * (Priv->BitsPerPixel / 8), 64);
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
            // Windows does not destroy any of them after a failure.
            while (i--) delete (IGFX_ALLOCATION*)pCreateAllocation->pAllocationInfo[i].hAllocation;
            return STATUS_NO_MEMORY;
        }
        RtlZeroMemory(Alloc, sizeof(*Alloc));
        BOOLEAN Overlay = FALSE;
        ULONG Tiled = 0;

        if ((pInfo->pPrivateDriverData != NULL) &&
            (pInfo->PrivateDriverDataSize >= IGFX_ALLOC_PRIVDATA_MIN_SIZE))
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
                if (pInfo->PrivateDriverDataSize >= FIELD_OFFSET(IGFX_ALLOCATION_PRIVDATA, Overlay)) Alloc->GdiType = Priv->GdiType;
                if (pInfo->PrivateDriverDataSize >= FIELD_OFFSET(IGFX_ALLOCATION_PRIVDATA, Tiled)) Overlay = Priv->Overlay != 0;
                if (pInfo->PrivateDriverDataSize >= sizeof(*Priv)) Tiled = Priv->Tiled;
                if (Alloc->IsPrimary &&
                    (pInfo->PrivateDriverDataSize >= FIELD_OFFSET(IGFX_ALLOCATION_PRIVDATA, GdiType)))
                {
                    Alloc->RefreshRate.Numerator = Priv->RefreshNumerator;
                    Alloc->RefreshRate.Denominator = Priv->RefreshDenominator;
                }
            }
        }

        // The display reads a primary by itself, with a pitch that came from the program.
        if (Alloc->IsPrimary &&
            (!Alloc->Pitch || (Alloc->Pitch & 63) || Alloc->Pitch > 8192 ||
             (ULONGLONG)Alloc->Width * (Alloc->BitsPerPixel / 8) > Alloc->Pitch ||
             (ULONGLONG)Alloc->Pitch * Alloc->Height > Alloc->Size))
        {
            IGFX_LOG_ERR("CreateAllocation: refused a primary of %lux%lu, pitch %lu, size %lu", Alloc->Width,
                         Alloc->Height, Alloc->Pitch, Alloc->Size);
            delete Alloc;
            while (i--) delete (IGFX_ALLOCATION*)pCreateAllocation->pAllocationInfo[i].hAllocation;
            return STATUS_INVALID_PARAMETER;
        }

        // GDI commands and presents rely on this layout, which may come from a program as well.
        if (Tiled)
        {
            if (Tiled != 1 || !IntelHasTiledWindows(&m_HwDevice) || Alloc->IsPrimary || Overlay ||
                (Alloc->GdiType && Alloc->GdiType != D3DKMDT_GDISURFACE_TEXTURE) ||
                (Alloc->BitsPerPixel != 32 && Alloc->BitsPerPixel != 16 && Alloc->BitsPerPixel != 8) ||
                !IntelTilesValid(Alloc->Width, Alloc->Height, Alloc->BitsPerPixel / 8, Alloc->Pitch, Alloc->Size))
            {
                IGFX_LOG_ERR("CreateAllocation: refused tiles for %lux%lu, %lu bits, GDI type %lu, pitch %lu, size %lu", Alloc->Width,
                             Alloc->Height, Alloc->BitsPerPixel, Alloc->GdiType, Alloc->Pitch, Alloc->Size);
                delete Alloc;
                while (i--) delete (IGFX_ALLOCATION*)pCreateAllocation->pAllocationInfo[i].hAllocation;
                return STATUS_INVALID_PARAMETER;
            }
            Alloc->Tiled = TRUE;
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
        pInfo->PreferredSegment.SegmentId0 = INTEL_SEGMENT_SURFACES;
        // Small ones go to the other end, so that they do not break up the space for large ones.
        pInfo->PreferredSegment.Direction0 = !Alloc->IsPrimary && Alloc->Size < 1024 * 1024 && IntelHasStateStreams(&m_HwDevice);
        pInfo->SupportedReadSegmentSet = 1;  // Segment 1 (GTT Aperture)
        pInfo->SupportedWriteSegmentSet = 1; // Segment 1 (GTT Aperture)
        pInfo->EvictionSegmentSet = 0;
        pInfo->MaximumRenamingListLength = 0;
        pInfo->pAllocationUsageHint = NULL;
        pInfo->Flags.Value = 0;
        pInfo->Flags.CpuVisible = 1;
        if (Overlay && !Alloc->IsPrimary) pInfo->Flags.Overlay = 1;
        // The CPU reads and writes these all the time. The rest stays write-combined.
        if (!Alloc->IsPrimary && IntelCanSnoop(&m_HwDevice) && (Alloc->GdiType == D3DKMDT_GDISURFACE_STAGING_CPUVISIBLE ||
                                  Alloc->GdiType == D3DKMDT_GDISURFACE_EXISTINGSYSMEM))
        {
            pInfo->Flags.Cached = 1;
            if (Alloc->GdiType == D3DKMDT_GDISURFACE_EXISTINGSYSMEM) pInfo->Flags.ExistingSysMem = 1;
        }
        if (Alloc->GdiType)
        {
            static LONG samples = 0;
            if (InterlockedIncrement(&samples) <= 24)
                IGFX_LOG_INFO("CreateAllocation(GDI type %lu): %lux%lu format=%u pitch=%lu tiled=%u flags=%x", Alloc->GdiType,
                              Alloc->Width, Alloc->Height, Alloc->Format, Alloc->Pitch, Alloc->Tiled, pInfo->Flags.Value);
        }

        if (Alloc->IsPrimary)
        {
            IGFX_LOG_INFO("CreateAllocation(Primary): %lux%lu pitch=%lu size=%lu refresh=%u/%u",
                          Alloc->Width, Alloc->Height, Alloc->Pitch, Alloc->Size,
                          Alloc->RefreshRate.Numerator, Alloc->RefreshRate.Denominator);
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

    BOOLEAN Primary = FALSE;
    for (UINT i = 0; i < pDestroyAllocation->NumAllocations; ++i)
    {
        IGFX_ALLOCATION* Alloc = (IGFX_ALLOCATION*)pDestroyAllocation->pAllocationList[i];
        if (Alloc != NULL)
        {
            Primary |= Alloc->IsPrimary;
            delete Alloc;
        }
    }
    if (Primary) IntelHwReleaseShadow(&m_HwDevice); // The fullscreen program has ended, or changes its buffers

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
    // The compositor keeps the current mode, and Windows then wants this exact fraction.
    pDescribeAllocation->RefreshRate = Alloc->RefreshRate;
    if (Alloc->RefreshRate.Denominator == 0)
    {
        pDescribeAllocation->RefreshRate.Numerator = 60;
        pDescribeAllocation->RefreshRate.Denominator = 1;
    }
    pDescribeAllocation->PrivateDriverFormatAttribute = 0;

    return STATUS_SUCCESS;
}

// Take over what the user-mode driver and Windows say about a surface. All of it comes from a
// program and is checked against the allocation.
static NTSTATUS SetOverlaySource(_Inout_ INTEL_OVERLAY* Shown, _In_ const INTEL_HW_DEVICE* Dev, _In_ HANDLE hAllocation,
                                 _In_ PHYSICAL_ADDRESS Address, _In_ UINT SegmentId,
                                 _In_opt_ const VOID* PrivateData, _In_ UINT PrivateBytes)
{
    PAGED_CODE();

    const IGFX_ALLOCATION* Alloc = (const IGFX_ALLOCATION*)hAllocation;
    if (PrivateData != NULL && PrivateBytes >= sizeof(IGFX_OVERLAY)) RtlCopyMemory(&Shown->Info, PrivateData, sizeof(IGFX_OVERLAY));
    if (Alloc == NULL || SegmentId != 1 || Address.HighPart != 0 || Address.LowPart >= Dev->VidMmApertureSize ||
        Alloc->Size > Dev->VidMmApertureSize - Address.LowPart || !IntelHwOverlayValid(Dev, &Shown->Info, Alloc->Size))
    {
        IGFX_LOG_ERR("Overlay refused: format %lu, %lux%lu, pitch %lu, segment %u, offset %08X", Shown->Info.Format,
                     Shown->Info.Width, Shown->Info.Height, Shown->Info.Pitch, SegmentId, Address.LowPart);
        return STATUS_INVALID_PARAMETER;
    }
    Shown->Offset = Dev->VidMmApertureOffset + Address.LowPart;
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::CreateOverlay(_Inout_ DXGKARG_CREATEOVERLAY* pCreateOverlay)
{
    PAGED_CODE();

    if (pCreateOverlay == NULL || pCreateOverlay->VidPnSourceId >= m_HwDevice.PipeCount) return STATUS_INVALID_PARAMETER;
    if (m_Overlay != NULL) return STATUS_NOT_SUPPORTED; // It may be on the other screen
    IGFX_OVERLAY_OBJECT* Overlay = new (BDD_POOL_TYPE::NonPaged) IGFX_OVERLAY_OBJECT;
    if (Overlay == NULL) return STATUS_NO_MEMORY;
    RtlZeroMemory(Overlay, sizeof(*Overlay));
    Overlay->Adapter = this;
    Overlay->Shown.Pipe = pCreateOverlay->VidPnSourceId;
    const NTSTATUS Status = UpdateOverlay(Overlay, &pCreateOverlay->OverlayInfo);
    if (!NT_SUCCESS(Status))
    {
        IntelHwSetOverlay(&m_HwDevice, NULL);
        delete Overlay;
        return Status;
    }
    pCreateOverlay->hOverlay = m_Overlay = Overlay;
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::UpdateOverlay(_Inout_ IGFX_OVERLAY_OBJECT* Overlay, _In_ CONST DXGK_OVERLAYINFO* Info)
{
    PAGED_CODE();

    INTEL_OVERLAY Shown = Overlay->Shown;
    Shown.Src = Info->SrcRect;
    Shown.Dst = Info->DstRect;
    const NTSTATUS Status = SetOverlaySource(&Shown, &m_HwDevice, Info->hAllocation, Info->PhysicalAddress,
                                             Info->SegmentId, Info->pPrivateDriverData, Info->PrivateDriverDataSize);
    if (!NT_SUCCESS(Status)) return Status;
    Overlay->Shown = Shown;
    return IntelHwSetOverlay(&m_HwDevice, &Shown);
}

NTSTATUS BASIC_DISPLAY_DRIVER::FlipOverlay(_Inout_ IGFX_OVERLAY_OBJECT* Overlay, _In_ CONST DXGKARG_FLIPOVERLAY* pFlipOverlay)
{
    PAGED_CODE();

    INTEL_OVERLAY Shown = Overlay->Shown;
    const NTSTATUS Status = SetOverlaySource(&Shown, &m_HwDevice, pFlipOverlay->hSource, pFlipOverlay->SrcPhysicalAddress,
                                             pFlipOverlay->SrcSegmentId, pFlipOverlay->pPrivateDriverData,
                                             pFlipOverlay->PrivateDriverDataSize);
    if (!NT_SUCCESS(Status)) return Status;
    Overlay->Shown = Shown;
    return IntelHwSetOverlay(&m_HwDevice, &Shown);
}

NTSTATUS BASIC_DISPLAY_DRIVER::DestroyOverlay(_In_ IGFX_OVERLAY_OBJECT* Overlay)
{
    PAGED_CODE();

    IntelHwSetOverlay(&m_HwDevice, NULL);
    m_Overlay = NULL;
    delete Overlay;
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
    pCreateContext->ContextInfo.DmaBufferSize = IntelDmaBufferSize(&m_HwDevice);
    pCreateContext->ContextInfo.DmaBufferSegmentSet = 1u << (IntelCommandSegment(&m_HwDevice) - 1);
    pCreateContext->ContextInfo.DmaBufferPrivateDataSize = sizeof(INTEL_BLT);
    pCreateContext->ContextInfo.AllocationListSize = IntelMaxBuffers(&m_HwDevice);
    pCreateContext->ContextInfo.PatchLocationListSize = IntelMaxRelocs(&m_HwDevice);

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

static bool DescribeBltSurface(const DXGK_ALLOCATIONLIST& entry, INTEL_BLT_SURFACE& s, ULONG limit, bool source)
{
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)entry.hDeviceSpecificAllocation;
    if (!a) return false;
    if (a->BitsPerPixel == 16 && a->Format == D3DDDIFMT_R5G6B5)
        s.Map = INTEL_MAP_RGB565;
    else if (source && a->BitsPerPixel == 16 &&
             (a->Format == D3DDDIFMT_X1R5G5B5 || a->Format == D3DDDIFMT_A1R5G5B5))
        s.Map = INTEL_MAP_ARGB1555;
    else if (a->BitsPerPixel != 32 ||
             (a->Format != D3DDDIFMT_X8R8G8B8 && a->Format != D3DDDIFMT_A8R8G8B8))
        return false;
    s.Width = a->Width;
    s.Height = a->Height;
    s.Size = a->Size;
    s.Pitch = a->Pitch;
    s.Tiled = a->Tiled;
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

// Lets the backend write a stream for a copy that the blitter cannot do. The buffers of a present are the same as
// those of a list of GDI commands, so the rest of the way through the scheduler is the same as well.
NTSTATUS BASIC_DISPLAY_DRIVER::PresentByStream(_Inout_ DXGKARG_PRESENT* p, _In_ const INTEL_GDI_PRESENT& Copy)
{
    PAGED_CODE();

    DXGKARG_RENDER args = {};
    args.pDmaBuffer = p->pDmaBuffer;
    args.DmaSize = p->DmaSize;
    args.pDmaBufferPrivateData = p->pDmaBufferPrivateData;
    args.DmaBufferPrivateDataSize = p->DmaBufferPrivateDataSize;
    args.pAllocationList = p->pAllocationList;
    args.AllocationListSize = DXGK_PRESENT_MAX_INDEX + 1;
    args.pPatchLocationListOut = p->pPatchLocationListOut;
    args.PatchLocationListOutSize = p->PatchLocationListOutSize;
    args.MultipassOffset = p->MultipassOffset;
    args.DmaBufferSegmentId = p->DmaBufferSegmentId;
    args.DmaBufferPhysicalAddress = p->DmaBufferPhysicalAddress;
    INTEL_GDI_STREAM stream;
    NTSTATUS status = m_HwDevice.Ops->RenderPresent(&m_HwDevice, &args, &Copy, &stream);
    if (!NT_SUCCESS(status)) return status;
    status = RecordStream(&args, stream);
    p->pDmaBuffer = args.pDmaBuffer;
    p->pDmaBufferPrivateData = args.pDmaBufferPrivateData;
    p->pPatchLocationListOut = args.pPatchLocationListOut;
    p->MultipassOffset = args.MultipassOffset;
    return status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Present(_In_ HANDLE hContext, _Inout_ DXGKARG_PRESENT* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hContext);
    if (!p) return STATUS_INVALID_PARAMETER;
    if (p->Flags.Flip)
    {
        for (ULONG i = 0; i < m_HwDevice.PipeCount; ++i)
            if (m_HwDevice.Pipes[i].Flip.ShadowWanted) IntelHwReserveShadow(&m_HwDevice, i);
        return STATUS_SUCCESS;
    }
    if (p->Flags.Blt == p->Flags.ColorFill || p->Flags.LinearToSrgb ||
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
    if (!DescribeBltSurface(dst, b->Dst, limit, false))
        return STATUS_GRAPHICS_CANNOTCOLORCONVERT;
    // Only the screen is ever turned.
    const BOOLEAN toScreen = ((const IGFX_ALLOCATION*)dst.hDeviceSpecificAllocation)->IsPrimary;
    const IGFX_ALLOCATION* screen = (const IGFX_ALLOCATION*)
        (toScreen || !b->Copy ? dst : p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX]).hDeviceSpecificAllocation;
    const ULONG screenSource = screen && screen->IsPrimary && screen->SourcePlusOne ? screen->SourcePlusOne - 1 : 0;
    const ULONG turn = p->Flags.Rotate ? TurnsOf(m_CurrentModes[screenSource].Rotation) : 0;
    b->Turn = toScreen ? turn : 0;
    RECT d = p->DstRect;
    RECT s = p->SrcRect;
    ULONG backWidth = 0, backHeight = 0;
    if (b->Copy)
    {
        const DXGK_ALLOCATIONLIST& src = p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX];
        if (!DescribeBltSurface(src, b->Src, limit, true))
            return STATUS_GRAPHICS_CANNOTCOLORCONVERT;
        if (src.hDeviceSpecificAllocation == dst.hDeviceSpecificAllocation)
            return STATUS_ILLEGAL_INSTRUCTION;
        const IGFX_ALLOCATION* from = (const IGFX_ALLOCATION*)src.hDeviceSpecificAllocation;
        if (turn && from->IsPrimary)
        {
            // Windows reads the turned screen. The picture turns back, and what the target calls a
            // rectangle has to be found on the screen first.
            if (toScreen) return STATUS_ILLEGAL_INSTRUCTION;
            b->Turn = (4 - turn) & 3;
            backWidth = IntelBltWidth(*b);
            backHeight = IntelBltHeight(*b);
            s = IntelTurnRect(s, turn, b->Src.Width, b->Src.Height);
            d = IntelTurnRect(d, turn, backWidth, backHeight);
        }
        // The blitter copies pixels as they are. Anything else is drawn as a texture, and so is a large picture for a window if
        // that is faster.
        if (b->Turn || IntelPresentLarge(*b, s, d, p->SubRectCnt) || b->Src.Map != b->Dst.Map || (LONGLONG)s.right - s.left != (LONGLONG)d.right - d.left ||
            (LONGLONG)s.bottom - s.top != (LONGLONG)d.bottom - d.top)
        {
            if (!IntelHasStretch(&m_HwDevice)) return STATUS_ILLEGAL_INSTRUCTION;
            if (IntelHasPresentStreams(&m_HwDevice))
            {
                INTEL_GDI_PRESENT copy = {};
                copy.Dst = DXGK_PRESENT_DESTINATION_INDEX;
                copy.Src = DXGK_PRESENT_SOURCE_INDEX;
                copy.DstFormat = b->Dst.Map;
                copy.SrcFormat = b->Src.Map;
                copy.From = s;
                copy.To = IntelTurnRect(d, b->Turn, b->Dst.Width, b->Dst.Height);
                copy.Turn = b->Turn;
                copy.Rects = p->pDstSubRects;
                copy.Count = p->SubRectCnt;
                // When Windows reads the turned screen, the rectangles belong to the target, which is not turned.
                copy.RectTurn = backWidth ? 0 : b->Turn;
                return PresentByStream(p, copy);
            }
            b->Copy = INTEL_BLT_STRETCH;
            b->From = s;
            b->To = d;
            if (!IntelStretchValid(*b)) return STATUS_ILLEGAL_INSTRUCTION;
        }
    }

    const UINT first = p->MultipassOffset;
    const UINT count = min(p->SubRectCnt - first, INTEL_BLT_MAX_RECTS);
    for (UINT i = 0; i < count; ++i)
    {
        RECT r = p->pDstSubRects[first + i];
        if (r.left >= r.right || r.top >= r.bottom) continue;
        if (backWidth) r = IntelTurnRect(r, turn, backWidth, backHeight);
        if (r.left < 0 || r.top < 0 || (ULONG)r.right > IntelBltWidth(*b) ||
            (ULONG)r.bottom > IntelBltHeight(*b))
            return STATUS_INVALID_PARAMETER;
        INTEL_BLT_RECT& out = b->Rects[b->Count++];
        out.Left = r.left;
        out.Top = r.top;
        out.Right = r.right;
        out.Bottom = r.bottom;
        if (!b->Copy) out = IntelTurnRect(out, b->Turn, b->Dst.Width, b->Dst.Height);
        if (b->Copy == INTEL_BLT_STRETCH &&
            (r.left < d.left || r.top < d.top || r.right > d.right || r.bottom > d.bottom))
            return STATUS_INVALID_PARAMETER;
        if (b->Copy == INTEL_BLT_COPY)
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
    if (!b->Copy) b->Turn = 0; // A filled rectangle has been turned already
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
static bool PrepareRenderTarget(INTEL_BLT* b, const DXGK_ALLOCATIONLIST& entry, ULONG limit, INTEL_BATCH_VALID batchValid)
{
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)entry.hDeviceSpecificAllocation;
    if (!entry.WriteOperation || !a || a->IsPrimary || a->Tiled || a->BitsPerPixel != 32 ||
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
                               entry.PhysicalAddress.LowPart, limit) && IntelSubmissionValid(*b, limit, batchValid);
}

// Checks what a stream says about the picture that it copies, see IGFX_EXEC_PICTURE. The
// validator does not look at that, because the kernel may do the copy without the stream.
// Gen 3 needs a power of two for the pitch of tiles. With anyPitch, whole tiles are enough.
static bool DescribePicture(const IGFX_EXEC_PICTURE& from, const DXGKARG_RENDER* p, bool anyPitch, INTEL_BLT_PICTURE& out)
{
    if (from.Original >= p->AllocationListSize || from.Primary >= p->AllocationListSize ||
        from.Original == from.Primary || from.Tiled > 1) return false;
    const IGFX_ALLOCATION* o = (const IGFX_ALLOCATION*)p->pAllocationList[from.Original].hDeviceSpecificAllocation;
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)p->pAllocationList[from.Primary].hDeviceSpecificAllocation;
    if (!o || !a || o == a || !a->IsPrimary || !p->pAllocationList[from.Primary].WriteOperation) return false;
    if (a->BitsPerPixel != 32 && (a->BitsPerPixel != 16 || a->Format != D3DDDIFMT_R5G6B5)) return false;
    if (!a->Width || !a->Height || a->Width > INTEL_BLT_STRETCH_SIDE || a->Height > INTEL_BLT_STRETCH_SIDE) return false;
    const ULONG rows = from.Tiled ? (a->Height + 7) & ~7u : a->Height;
    if (from.Pitch < a->Width * (a->BitsPerPixel / 8) || from.Pitch > 8192 || (from.Pitch & 3) ||
        (from.Tiled && (from.Pitch < 512 || (from.Pitch & (anyPitch ? 511 : from.Pitch - 1)))) || from.Pitch * rows > o->Size) return false;
    out.Original = from.Original;
    out.Primary = from.Primary;
    out.Layout = from.Pitch | (from.Tiled ? INTEL_PICTURE_TILED : 0);
    out.Width = a->Width;
    out.Height = a->Height;
    out.Pitch = a->Pitch;
    out.Bits = a->BitsPerPixel;
    out.Pipe = a->SourcePlusOne - 1;
    out.Set = a->SourcePlusOne != 0; // Else the stream does the copy
    return true;
}

// With the same list for which every address of the stream is known now.
static void PlacePicture(INTEL_BLT_PICTURE& p, const DXGK_ALLOCATIONLIST* list, ULONG count)
{
    if (!p.Set) return;
    if (p.Original >= count || p.Primary >= count || list[p.Original].SegmentId != 1 || list[p.Primary].SegmentId != 1)
    {
        p.Set = 0; // The stream still does the copy
        return;
    }
    p.OriginalOffset = list[p.Original].PhysicalAddress.LowPart;
    p.PrimaryOffset = list[p.Primary].PhysicalAddress.LowPart;
}

// General command stream. User memory is read exactly once, into a kernel copy.
// Only that copy is validated and written to the DMA buffer.
NTSTATUS BASIC_DISPLAY_DRIVER::RenderExec(_Inout_ DXGKARG_RENDER* p)
{
    PAGED_CODE();
    IGFX_EXEC_COMMAND head;
    __try
    {
        RtlCopyMemory(&head, p->pCommand, sizeof(head));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return STATUS_INVALID_PARAMETER;
    }
    const bool isPicture = head.Version == IGFX_EXEC_PICTURE_VERSION && IntelHasPictures(&m_HwDevice);
    const bool isVideo = head.Version == IGFX_EXEC_VIDEO_VERSION && IntelHasVideo(&m_HwDevice);
    const bool hasTables = head.Version == IGFX_EXEC_STATE_VERSION && IntelHasStateStreams(&m_HwDevice);
    const bool isBitstream = head.Version == IGFX_EXEC_BITSTREAM_VERSION && IntelHasBitstream(&m_HwDevice);
    const ULONG maxWords = hasTables ? IGFX_EXEC_STATE_MAX_WORDS : isBitstream ? IGFX_EXEC_STATE_MAX_PART : IGFX_EXEC_MAX_WORDS;
    if (head.Magic != IGFX_RENDER_MAGIC ||
        (head.Version != IGFX_EXEC_VERSION && !isPicture && !isVideo && !hasTables && !isBitstream) ||
        !head.WordCount || head.WordCount > maxWords ||
        head.RelocCount > (hasTables || isBitstream ? IGFX_EXEC_STATE_MAX_RELOCS : IGFX_EXEC_MAX_RELOCS) ||
        !p->AllocationListSize || p->AllocationListSize > IntelMaxBuffers(&m_HwDevice) || (isVideo && head.RelocCount))
        return STATUS_INVALID_PARAMETER;
    const ULONG wordBytes = head.WordCount * sizeof(UINT32);
    const ULONG recordBytes = isPicture ? sizeof(IGFX_EXEC_PICTURE) : isVideo ? sizeof(IGFX_EXEC_VIDEO) :
                              hasTables ? sizeof(IGFX_EXEC_TABLES) : 0;
    if (p->CommandLength != sizeof(head) + wordBytes + head.RelocCount * sizeof(IGFX_EXEC_RELOC) + recordBytes)
        return STATUS_INVALID_PARAMETER;
    INTEL_STREAM stream = {};
    stream.Commands = head.WordCount;
    stream.RelocCount = head.RelocCount;
    stream.Bitstream = isBitstream;
    if (hasTables)
    {
        IGFX_EXEC_TABLES tables;
        __try
        {
            RtlCopyMemory(&tables, (const UCHAR*)p->pCommand + p->CommandLength - sizeof(tables), sizeof(tables));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (!tables.CommandWords || tables.CommandWords > head.WordCount || tables.CommandWords > IGFX_EXEC_STATE_MAX_PART ||
            head.WordCount - tables.CommandWords > IGFX_EXEC_STATE_MAX_PART)
            return STATUS_INVALID_PARAMETER;
        stream.Commands = tables.CommandWords;
        stream.StateWords = head.WordCount - tables.CommandWords;
    }
    m_HwDevice.Ops->LayoutStream(&stream, isVideo);
    const ULONG relocCount = stream.RelocCount;
    const ULONG relocBytes = relocCount * sizeof(IGFX_EXEC_RELOC);

    const ULONG streamBytes = stream.WordCount * sizeof(UINT32);
    // With a list of the addresses in the stream itself after it
    ULONG batchBytes = streamBytes + (hasTables ? relocCount * sizeof(UINT32) : 0);
    if (!p->pDmaBuffer || p->DmaSize < batchBytes || !p->pDmaBufferPrivateData ||
        p->DmaBufferPrivateDataSize < sizeof(INTEL_BLT) || !p->pPatchLocationListOut ||
        p->PatchLocationListOutSize < relocCount)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    const ULONG bufferBytes = p->AllocationListSize * sizeof(INTEL_EXEC_BUFFER);
    UCHAR* copy = (UCHAR*)ExAllocatePoolWithTag(PagedPool, batchBytes + relocBytes + bufferBytes, 'xEgI');
    if (!copy) return STATUS_NO_MEMORY;
    UINT32* words = (UINT32*)copy;
    UINT32* commands = words + stream.FirstWord;
    IGFX_EXEC_RELOC* relocs = (IGFX_EXEC_RELOC*)(copy + batchBytes);
    INTEL_EXEC_BUFFER* buffers = (INTEL_EXEC_BUFFER*)(copy + batchBytes + relocBytes);
    IGFX_EXEC_PICTURE pictureCopy = {};
    IGFX_EXEC_VIDEO video = {};
    INTEL_BLT_PICTURE picture = {};
    NTSTATUS status = STATUS_SUCCESS;
    __try
    {
        const UCHAR* source = (const UCHAR*)p->pCommand + sizeof(head);
        const ULONG commandBytes = stream.Commands * sizeof(UINT32);
        RtlCopyMemory(commands, source, commandBytes);
        if (stream.StateWords) RtlCopyMemory(words + stream.StateWord, source + commandBytes, wordBytes - commandBytes);
        if (isVideo) RtlCopyMemory(&video, source + wordBytes, recordBytes);
        else
        {
            RtlCopyMemory(relocs, source + wordBytes, relocBytes);
            RtlCopyMemory(&pictureCopy, source + wordBytes + relocBytes, recordBytes);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        status = STATUS_INVALID_PARAMETER;
    }
    // The tables do not follow the commands directly.
    for (UINT i = 0; hasTables && i < relocCount && NT_SUCCESS(status); ++i)
    {
        if (relocs[i].Word >= head.WordCount) status = STATUS_INVALID_PARAMETER;
        else if (relocs[i].Word >= stream.Commands) relocs[i].Word += stream.StateWord - stream.Commands;
    }
    if (NT_SUCCESS(status))
    {
        for (UINT i = 0; i < p->AllocationListSize; ++i)
        {
            const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)p->pAllocationList[i].hDeviceSpecificAllocation;
            buffers[i].Size = a ? a->Size : 0;
            buffers[i].Writable = p->pAllocationList[i].WriteOperation;
        }
        stream.Words = words;
        stream.Relocs = relocs;
        stream.Buffers = buffers;
        stream.BufferCount = p->AllocationListSize;
        stream.Video = isVideo ? &video : NULL;
        if (!m_HwDevice.Ops->FinishStream(&m_HwDevice, &stream))
        {
            const UINT32 bad = stream.BadWord;
            static LONG samples = 0;
            if (InterlockedIncrement(&samples) <= 32)
                IGFX_LOG_ERR("Rejected stream of %u words at word %u: %08X %08X %08X", stream.Commands, bad,
                             commands[bad], bad + 1 < stream.Commands ? commands[bad + 1] : 0,
                             bad + 2 < stream.Commands ? commands[bad + 2] : 0);
            status = STATUS_INVALID_PARAMETER;
        }
        else if (isPicture && !DescribePicture(pictureCopy, p, IntelHasStateStreams(&m_HwDevice), picture)) status = STATUS_INVALID_PARAMETER;
    }
    if (NT_SUCCESS(status))
    {
        INTEL_BLT* b = (INTEL_BLT*)p->pDmaBufferPrivateData;
        RtlZeroMemory(b, FIELD_OFFSET(INTEL_BLT, Rects)); // The rectangles are not used
        b->Magic = INTEL_BLT_MAGIC;
        b->RenderOp = INTEL_RENDER_EXEC;
        b->VideoState = isVideo ? stream.StateWord * sizeof(UINT32) : 0;
        b->Bitstream = isBitstream;

        D3DDDI_PATCHLOCATIONLIST* patch = p->pPatchLocationListOut;
        RtlZeroMemory(patch, relocCount * sizeof(*patch));
        // VidSch skips Patch when every address given here is still current.
        b->ExecReady = 1;
        UINT32* self = words + stream.WordCount;
        b->SelfAddress = IntelStreamAddress(&m_HwDevice, p->DmaBufferSegmentId, p->DmaBufferPhysicalAddress, 0, batchBytes);
        UINT patches = 0;
        for (UINT i = 0; i < relocCount; ++i)
        {
            const IGFX_EXEC_RELOC& reloc = relocs[i];
            if (reloc.Buffer == IGFX_EXEC_STATE)
            {
                self[b->SelfCount++] = reloc.Word;
                words[reloc.Word] = b->SelfAddress + stream.StateWord * sizeof(UINT32) + reloc.Offset;
                continue;
            }
            patch[patches].AllocationIndex = reloc.Buffer;
            patch[patches].SlotId = patches;
            patch[patches].AllocationOffset = reloc.Offset;
            patch[patches].PatchOffset = reloc.Word * sizeof(UINT32);
            ++patches;
            words[reloc.Word] = IgfxExecAddress(p->pAllocationList[reloc.Buffer], reloc.Offset,
                                                m_HwDevice.VidMmApertureOffset, m_HwDevice.VidMmApertureSize);
            if (!words[reloc.Word]) b->ExecReady = 0;
            // Without Patch this is the only list of what the stream draws into.
            else if (p->pAllocationList[reloc.Buffer].WriteOperation)
                IntelBltAddWrite(*b, p->pAllocationList[reloc.Buffer].PhysicalAddress.LowPart);
        }
        b->Count = patches;
        b->ExecBytes = batchBytes = streamBytes + b->SelfCount * sizeof(UINT32);
        b->Picture = picture;
        if (b->ExecReady) PlacePicture(b->Picture, p->pAllocationList, p->AllocationListSize); // Else Patch does it
        RtlCopyMemory(p->pDmaBuffer, words, batchBytes);

        p->pPatchLocationListOut = patch + patches;
        p->pDmaBuffer = (UCHAR*)p->pDmaBuffer + batchBytes;
        p->pDmaBufferPrivateData = b + 1;
        static LONG samples = 0;
        if (InterlockedIncrement(&samples) <= 8)
            IGFX_LOG_INFO("Render v%u words=%u relocs=%u+%u buffers=%u at %x ready=%u", head.Version, head.WordCount, patches,
                          b->SelfCount, p->AllocationListSize, b->SelfAddress, b->ExecReady);
    }
    ExFreePoolWithTag(copy, 'xEgI');
    return status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Render(_In_ HANDLE hContext, _Inout_ DXGKARG_RENDER* p)
{
    PAGED_CODE();
    // Every format starts with its magic and version. V1..V3 are the fixed probes below.
    if (hContext && p && p->pCommand && p->CommandLength > sizeof(IGFX_EXEC_COMMAND) &&
        !p->MultipassOffset && p->pAllocationList && !p->PatchLocationListInSize &&
        m_HwDevice.Ops && m_HwDevice.Ops->FinishStream)
    {
        ULONG version = 0;
        __try
        {
            version = ((const IGFX_EXEC_COMMAND*)p->pCommand)->Version;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (version == IGFX_EXEC_VERSION || version == IGFX_EXEC_PICTURE_VERSION || version == IGFX_EXEC_VIDEO_VERSION ||
            version == IGFX_EXEC_STATE_VERSION || version == IGFX_EXEC_BITSTREAM_VERSION)
            return RenderExec(p);
    }
    if (!hContext || !p || !p->pCommand ||
        (p->CommandLength != sizeof(IGFX_RENDER_COMMAND) && p->CommandLength != IGFX_BATCH_V2_BYTES &&
         p->CommandLength != sizeof(IGFX_BATCH_COMMAND)) ||
        p->MultipassOffset || !p->pAllocationList || p->AllocationListSize != 2 ||
        p->PatchLocationListInSize || !m_HwDevice.Ops || !m_HwDevice.Ops->BatchValid)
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
                   m_HwDevice.Ops->BatchValid(cmd, &layout)) : IntelRenderCommandValid(fixed)))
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
    if (!PrepareRenderTarget(b, p->pAllocationList[IGFX_RENDER_SLOT], m_HwDevice.VidMmApertureSize,
                             m_HwDevice.Ops->BatchValid))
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

// GDI drawing from the canonical display driver, a kernel component. The command
// buffer is an array of variable-size operations. MultipassOffset holds the DWORD
// offset of the current operation above its next subrectangle.
NTSTATUS BASIC_DISPLAY_DRIVER::RenderKm(_Inout_ DXGKARG_RENDER* p)
{
    PAGED_CODE();
    if (!p || !p->pCommand || !p->pAllocationList || !IntelHasGdi(&m_HwDevice))
        return STATUS_INVALID_PARAMETER;
    if (!p->pDmaBuffer || p->DmaSize < 4 * sizeof(ULONG) || !p->pDmaBufferPrivateData ||
        p->DmaBufferPrivateDataSize < sizeof(INTEL_BLT) || !p->pPatchLocationListOut)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    INTEL_GDI_STREAM stream;
    const NTSTATUS status = m_HwDevice.Ops->RenderGdi(&m_HwDevice, p, &stream);
    if (!NT_SUCCESS(status)) return status;
    static LONG samples = 0;
    if (InterlockedIncrement(&samples) <= 8)
        IGFX_LOG_INFO("RenderKm %u bytes -> %lu words, %lu relocs, full=%u", p->CommandLength, stream.Words,
                      stream.Relocs, stream.Full);
    return RecordStream(p, stream);
}

// Describes a stream of the driver's own for Patch and SubmitCommand, and moves the pointers behind it. If the
// buffer was too small for everything, Windows calls again with the place where the stream ended.
NTSTATUS BASIC_DISPLAY_DRIVER::RecordStream(_Inout_ DXGKARG_RENDER* p, _In_ const INTEL_GDI_STREAM& stream)
{
    PAGED_CODE();

    INTEL_BLT* b = (INTEL_BLT*)p->pDmaBufferPrivateData;
    RtlZeroMemory(b, sizeof(*b));
    b->Magic = INTEL_BLT_MAGIC;
    b->RenderOp = INTEL_RENDER_EXEC;
    b->Count = stream.Relocs; // Addresses, not rectangles
    b->ExecBytes = stream.Words * sizeof(ULONG);
    b->ExecReady = stream.Ready;
    b->SelfCount = stream.Selfs;
    b->SelfAddress = stream.SelfAddress;
    for (ULONG i = 0; stream.Ready && i < stream.Relocs; ++i)
    {
        const DXGK_ALLOCATIONLIST& entry = p->pAllocationList[p->pPatchLocationListOut[i].AllocationIndex];
        if (entry.WriteOperation) IntelBltAddWrite(*b, entry.PhysicalAddress.LowPart);
    }
    p->pPatchLocationListOut += stream.Relocs;
    p->pDmaBuffer = (ULONG*)p->pDmaBuffer + stream.Words;
    p->pDmaBufferPrivateData = b + 1;
    if (!stream.Full) return STATUS_SUCCESS;
    p->MultipassOffset = stream.Next;
    return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
}

NTSTATUS BASIC_DISPLAY_DRIVER::Escape(_In_ CONST DXGKARG_ESCAPE* pEscape)
{
    PAGED_CODE();

    if (pEscape->pPrivateDriverData != NULL && pEscape->PrivateDriverDataSize == sizeof(IGFX_DISPLAY) && m_Flags.DriverStarted &&
        ((IGFX_DISPLAY*)pEscape->pPrivateDriverData)->Magic == IGFX_DISPLAY_MAGIC)
        return DisplayEscape((IGFX_DISPLAY*)pEscape->pPrivateDriverData);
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
    return STATUS_NOT_SUPPORTED;
#endif
}

// Converts a range of pages in a segment to an offset in the aperture. Windows counts from the start of the segment.
// Returns zero, which is never in the window, if the range does not fit into the segment.
static ULONG SegmentPagesOffset(_In_ const INTEL_HW_DEVICE* Dev, _In_ UINT SegmentId, _In_ SIZE_T First, _In_ SIZE_T Count)
{
    const bool commands = Dev->CommandAreaSize && SegmentId == INTEL_SEGMENT_COMMANDS;
    if (!commands && SegmentId != INTEL_SEGMENT_SURFACES) return 0;
    const SIZE_T pages = (commands ? Dev->CommandAreaSize : IntelSurfaceAreaSize(Dev)) >> PAGE_SHIFT;
    if (First >= pages || Count > pages - First) return 0;
    return Dev->VidMmApertureOffset + (commands ? IntelSurfaceAreaSize(Dev) : 0) + (ULONG)(First << PAGE_SHIFT);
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
                IGFX_LOG_INFO("BuildPagingBuffer(MAP_APERTURE #%lu): SegPage=%Iu Pages=%Iu Coherent=%u",
                              s_MapLogCount,
                              pBuildPagingBuffer->MapApertureSegment.OffsetInPages,
                              pBuildPagingBuffer->MapApertureSegment.NumberOfPages,
                              pBuildPagingBuffer->MapApertureSegment.Flags.CacheCoherent);
            }
            const auto& range = pBuildPagingBuffer->MapApertureSegment;
            const ULONG ByteOffset = SegmentPagesOffset(&m_HwDevice, range.SegmentId, range.OffsetInPages, range.NumberOfPages);
            if (!ByteOffset) return STATUS_INVALID_PARAMETER;
            return IntelHwGttMapPages(&m_HwDevice,
                                      ByteOffset,
                                      pBuildPagingBuffer->MapApertureSegment.pMdl,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.MdlOffset,
                                      (ULONG)pBuildPagingBuffer->MapApertureSegment.NumberOfPages,
                                      pBuildPagingBuffer->MapApertureSegment.Flags.CacheCoherent != 0);
        }

        case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
        {
            const auto& range = pBuildPagingBuffer->UnmapApertureSegment;
            const ULONG ByteOffset = SegmentPagesOffset(&m_HwDevice, range.SegmentId, range.OffsetInPages, range.NumberOfPages);
            if (!ByteOffset) return STATUS_INVALID_PARAMETER;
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
    if (b && b->RenderOp == INTEL_RENDER_EXEC)
    {
        // A failure leaves ExecReady clear, and SubmitCommand then stops the queue.
        b->ExecReady = 0;
        b->WriteCount = 0;
        const UINT first = p->PatchLocationListSubmissionStart;
        const UINT length = p->PatchLocationListSubmissionLength;
        if (!p->pDmaBuffer || start > end || end > p->DmaBufferSize || end - start != b->ExecBytes ||
            !p->pAllocationList || length != b->Count || first > p->PatchLocationListSize ||
            length > p->PatchLocationListSize - first || (length && !p->pPatchLocationList))
        {
            IGFX_LOG_ERR("Invalid stream patch range for fence %u", p->SubmissionFenceId);
            return STATUS_SUCCESS;
        }
        for (UINT i = 0; i < length; ++i)
        {
            const D3DDDI_PATCHLOCATIONLIST& loc = p->pPatchLocationList[first + i];
            const ULONG address = loc.AllocationIndex < p->AllocationListSize ?
                IgfxExecAddress(p->pAllocationList[loc.AllocationIndex], loc.AllocationOffset,
                                m_HwDevice.VidMmApertureOffset, m_HwDevice.VidMmApertureSize) : 0;
            if (!address || (loc.PatchOffset & 3) || loc.PatchOffset >= b->ExecBytes - sizeof(ULONG))
            {
                IGFX_LOG_ERR("Invalid stream relocation %u for fence %u", i, p->SubmissionFenceId);
                return STATUS_SUCCESS;
            }
            *(volatile ULONG*)((UCHAR*)p->pDmaBuffer + start + loc.PatchOffset) = address;
            const DXGK_ALLOCATIONLIST& entry = p->pAllocationList[loc.AllocationIndex];
            if (entry.WriteOperation) IntelBltAddWrite(*b, entry.PhysicalAddress.LowPart);
        }
        PlacePicture(b->Picture, p->pAllocationList, p->AllocationListSize);
        const ULONG address = IntelStreamAddress(&m_HwDevice, p->DmaBufferSegmentId, p->DmaBufferPhysicalAddress, start, end - start);
        if (b->SelfCount && address != b->SelfAddress)
        {
            // The DMA buffer has moved, or nobody knew where it was.
            volatile ULONG* words = (volatile ULONG*)((UCHAR*)p->pDmaBuffer + start);
            const ULONG count = b->ExecBytes / sizeof(ULONG), list = count - b->SelfCount;
            for (ULONG i = list; address && i < count; ++i)
                if (words[i] < list) words[words[i]] += address - b->SelfAddress;
            static LONG moved = 0;
            if (InterlockedIncrement(&moved) <= 8) IGFX_LOG_INFO("Stream moved from %x to %x", b->SelfAddress, address);
            b->SelfAddress = address;
        }
        b->ExecReady = 1;
        return STATUS_SUCCESS;
    }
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
        INTEL_BLT* record = SubmissionRecord(p);
        b = record;
        const bool exec = b && b->Magic == INTEL_BLT_MAGIC && b->RenderOp == INTEL_RENDER_EXEC;
        bool valid;
        if (exec)
        {
            const ULONG start = p->DmaBufferSubmissionStartOffset, end = p->DmaBufferSubmissionEndOffset;
            const ULONG low = p->DmaBufferPhysicalAddress.LowPart;
            valid = b->ExecReady && start < end && end <= p->DmaBufferSize && end - start == b->ExecBytes &&
                    p->DmaBufferSegmentId == IntelCommandSegment(&m_HwDevice) && !p->DmaBufferPhysicalAddress.HighPart &&
                    low <= m_HwDevice.VidMmApertureSize && end <= m_HwDevice.VidMmApertureSize - low &&
                    !((low + start) & 7);
            record->ExecAddress = m_HwDevice.VidMmApertureOffset + low + start;
            // Tables start at a page of the stream, and that has to be one for the GPU as well.
            if (b->SelfCount && (b->ExecAddress != b->SelfAddress || (b->ExecAddress & (PAGE_SIZE - 1)))) valid = false;
        }
        else valid = !(!b || !IntelSubmissionValid(*b, m_HwDevice.VidMmApertureSize,
                m_HwDevice.Ops ? m_HwDevice.Ops->BatchValid : NULL) ||
            p->DmaBufferSubmissionEndOffset < p->DmaBufferSubmissionStartOffset ||
            p->DmaBufferSubmissionEndOffset > p->DmaBufferSize ||
            p->DmaBufferSubmissionEndOffset - p->DmaBufferSubmissionStartOffset != sizeof(IGFX_DMA_OFFSETS));
        if (!valid)
        {
            IGFX_LOG_ERR("Invalid submission fence=%u private=%u..%u",
                         p->SubmissionFenceId, p->DmaBufferPrivateDataSubmissionStartOffset,
                         p->DmaBufferPrivateDataSubmissionEndOffset);
            if (exec) IGFX_LOG_ERR("  stream at %x, its addresses are for %x", b->ExecAddress, b->SelfAddress);
            IGFX_LOG_ERR("  op=%lu ready=%lu bytes=%lu dma=%u..%u of %u at %u:%x flags=%x",
                         b ? b->RenderOp : 0, b ? b->ExecReady : 0, b ? b->ExecBytes : 0,
                         p->DmaBufferSubmissionStartOffset, p->DmaBufferSubmissionEndOffset, p->DmaBufferSize,
                         p->DmaBufferSegmentId, p->DmaBufferPhysicalAddress.LowPart, p->Flags.Value);
            KIRQL irql;
            KeAcquireSpinLock(&m_HwDevice.RingLock, &irql);
            m_HwDevice.SubmissionStopped = TRUE;
            KeReleaseSpinLock(&m_HwDevice.RingLock, irql);
            return STATUS_SUCCESS;
        }
        static ULONG logged = 0;
        static ULONG renderSamples = 0;
        if (exec)
        {
            static ULONG execSamples = 0;
            if (execSamples++ < 8)
                IGFX_LOG_INFO("PRB0 stream GTT=%x bytes=%lu fence=%u", b->ExecAddress, b->ExecBytes,
                              p->SubmissionFenceId);
        }
        else if (b->RenderOp && renderSamples++ < 24)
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
    if (!pPreemptCommand) return STATUS_INVALID_PARAMETER;
    static ULONG logged = 0;
    if (logged++ < 4) IGFX_LOG_INFO("Preempt request %u", pPreemptCommand->PreemptionFenceId);
    // Like SubmitCommand, leave a stalled queue to the watchdog.
    NTSTATUS status = IntelHwPreempt(&m_HwDevice, pPreemptCommand->PreemptionFenceId);
    if (!NT_SUCCESS(status))
        IGFX_LOG_ERR("Preemption %u not queued status=%x", pPreemptCommand->PreemptionFenceId, status);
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
    if (!m_HwDevice.Ops || !m_HwDevice.Ops->Reset) return STATUS_DEVICE_NOT_READY;
    return m_HwDevice.Ops->Reset(&m_HwDevice);
}

NTSTATUS BASIC_DISPLAY_DRIVER::RestartFromTimeout(VOID)
{
    // A failure stops Windows. Without a picture it can still be used from elsewhere.
    if (m_HwDevice.Ops && m_HwDevice.Ops->Restart) m_HwDevice.Ops->Restart(&m_HwDevice);
    return STATUS_SUCCESS;
}

extern "C" INTEL_GPU_STATE g_GpuState;
INTEL_GPU_STATE g_GpuState;

NTSTATUS BASIC_DISPLAY_DRIVER::CollectDbgInfo(_In_ CONST DXGKARG_COLLECTDBGINFO* pCollectDbgInfo)
{
    // Called before the reset. The state goes into the crash or watchdog dump, and stays
    // here for the debugger: dd igfxkmd!g_GpuState.
    if (!m_HwDevice.Ops || !m_HwDevice.Ops->ReadState || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_SUCCESS;
    m_HwDevice.Ops->ReadState(&m_HwDevice, &g_GpuState);
    IGFX_LOG_ERR("GPU stopped: ACTHD=%08X IPEHR=%08X IPEIR=%08X INSTDONE=%08X", g_GpuState.Acthd,
                 g_GpuState.Ipehr, g_GpuState.Ipeir, g_GpuState.InstDone);
    if (g_GpuState.DecoderWaits)
        IGFX_LOG_ERR("  waits for the bitstream engine: ACTHD=%08X IPEHR=%08X IPEIR=%08X head=%x tail=%x", g_GpuState.DecoderActhd,
                     g_GpuState.DecoderIpehr, g_GpuState.DecoderIpeir, g_GpuState.DecoderHead, g_GpuState.DecoderTail);
    if (pCollectDbgInfo && pCollectDbgInfo->pBuffer)
        RtlCopyMemory(pCollectDbgInfo->pBuffer, &g_GpuState,
                      min(pCollectDbgInfo->BufferSize, sizeof(g_GpuState)));
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetVidPnSourceAddress(_In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* pSetVidPnSourceAddress)
{
    if ((pSetVidPnSourceAddress == NULL) || (pSetVidPnSourceAddress->VidPnSourceId >= m_HwDevice.PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG ApertureOffset = m_HwDevice.VidMmApertureOffset + pSetVidPnSourceAddress->PrimaryAddress.LowPart;
    IGFX_ALLOCATION* Primary = (IGFX_ALLOCATION*)pSetVidPnSourceAddress->hAllocation;
    if (Primary) Primary->SourcePlusOne = pSetVidPnSourceAddress->VidPnSourceId + 1;
    ULONG Pitch = Primary && Primary->IsPrimary ? Primary->Pitch :
                  m_CurrentModes[pSetVidPnSourceAddress->VidPnSourceId].DispInfo.Pitch;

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

    const NTSTATUS Status = IntelHwSetPrimarySurface(&m_HwDevice, pSetVidPnSourceAddress->VidPnSourceId, ApertureOffset, Pitch,
                                                     pSetVidPnSourceAddress->Flags.FlipImmediate != 0);
    // Scale the picture right away. The next refresh would be one too late.
    if (m_HwDevice.Pipes[pSetVidPnSourceAddress->VidPnSourceId].Scaled) m_DxgkInterface.DxgkCbQueueDpc(m_DxgkInterface.DeviceHandle);
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::GetScanLine(_Inout_ DXGKARG_GETSCANLINE* pGetScanLine)
{
    if ((pGetScanLine == NULL) || (pGetScanLine->VidPnTargetId >= MAX_CHILDREN))
    {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG Source = 0;
    while (Source + 1 < m_HwDevice.PipeCount && !(TargetsOf(Source) & (1u << pGetScanLine->VidPnTargetId))) ++Source;
    ULONG ScanLine = IntelHwGetScanLine(&m_HwDevice, Source);
    ULONG VActive = m_CurrentModes[Source].DispInfo.Height;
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
        IntelHwEnableVSync(&m_HwDevice, EnableInterrupt);
    }
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetPalette(_In_ CONST DXGKARG_SETPALETTE* pSetPalette)
{
    UNREFERENCED_PARAMETER(pSetPalette);
    return STATUS_SUCCESS;
}

#pragma code_seg(pop)
