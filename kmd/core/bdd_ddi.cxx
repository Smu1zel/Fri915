/******************************Module*Header*******************************\
* Module Name: BDD_DDI.cxx
*
* Basic Display Driver DDI entry points redirects
*
*
* Copyright (c) 2010 Microsoft Corporation
\**************************************************************************/

#include "BDD.hxx"

BOOLEAN g_IsVista;
BOOLEAN g_IsVistaFirst;


#pragma code_seg(push)
#pragma code_seg("INIT")
// BEGIN: Init Code

//
// Driver Entry point
//

extern "C"
NTSTATUS
DriverEntry(
    _In_  DRIVER_OBJECT*  pDriverObject,
    _In_  UNICODE_STRING* pRegistryPath)
{
    PAGED_CODE();


    RTL_OSVERSIONINFOW Windows = {sizeof(Windows)};
    if (NT_SUCCESS(RtlGetVersion(&Windows)) && Windows.dwMajorVersion == 6 && Windows.dwMinorVersion == 0)
    {
        g_IsVista = TRUE;
        g_IsVistaFirst = Windows.dwBuildNumber < 6001;
    }

    // Initialize Full WDDM 1.1 DDI function pointers and register with dxgkrnl
    DRIVER_INITIALIZATION_DATA InitialData = {0};

    // Vista turns down a version that it does not know.
    InitialData.Version = g_IsVistaFirst ? DXGKDDI_INTERFACE_VERSION_VISTA :
                          g_IsVista ? DXGKDDI_INTERFACE_VERSION_VISTA_SP1 : DXGKDDI_INTERFACE_VERSION;

    // PnP / Power / Interrupt / Child DDIs
    InitialData.DxgkDdiAddDevice                    = BddDdiAddDevice;
    InitialData.DxgkDdiStartDevice                  = BddDdiStartDevice;
    InitialData.DxgkDdiStopDevice                   = BddDdiStopDevice;
    InitialData.DxgkDdiResetDevice                  = BddDdiResetDevice;
    InitialData.DxgkDdiRemoveDevice                 = BddDdiRemoveDevice;
    InitialData.DxgkDdiDispatchIoRequest            = BddDdiDispatchIoRequest;
    InitialData.DxgkDdiInterruptRoutine             = BddDdiInterruptRoutine;
    InitialData.DxgkDdiDpcRoutine                   = BddDdiDpcRoutine;
    InitialData.DxgkDdiQueryChildRelations          = BddDdiQueryChildRelations;
    InitialData.DxgkDdiQueryChildStatus             = BddDdiQueryChildStatus;
    InitialData.DxgkDdiQueryDeviceDescriptor        = BddDdiQueryDeviceDescriptor;
    InitialData.DxgkDdiSetPowerState                = BddDdiSetPowerState;
    InitialData.DxgkDdiNotifyAcpiEvent              = BddDdiNotifyAcpiEvent;
    InitialData.DxgkDdiQueryInterface               = BddDdiQueryInterface;
    InitialData.DxgkDdiUnload                       = BddDdiUnload;

    // Adapter / VidMm / VidSch DDIs
    InitialData.DxgkDdiQueryAdapterInfo             = BddDdiQueryAdapterInfo;
    InitialData.DxgkDdiCreateDevice                 = BddDdiCreateDevice;
    InitialData.DxgkDdiDestroyDevice                = BddDdiDestroyDevice;
    InitialData.DxgkDdiCreateAllocation             = BddDdiCreateAllocation;
    InitialData.DxgkDdiDestroyAllocation            = BddDdiDestroyAllocation;
    InitialData.DxgkDdiDescribeAllocation           = BddDdiDescribeAllocation;
    InitialData.DxgkDdiGetStandardAllocationDriverData = BddDdiGetStandardAllocationDriverData;
    InitialData.DxgkDdiAcquireSwizzlingRange        = BddDdiAcquireSwizzlingRange;
    InitialData.DxgkDdiReleaseSwizzlingRange        = BddDdiReleaseSwizzlingRange;
    InitialData.DxgkDdiOpenAllocation               = BddDdiOpenAllocation;
    InitialData.DxgkDdiCloseAllocation              = BddDdiCloseAllocation;
    InitialData.DxgkDdiCreateContext                = BddDdiCreateContext;
    InitialData.DxgkDdiDestroyContext               = BddDdiDestroyContext;
    InitialData.DxgkDdiPresent                      = BddDdiPresent;
    InitialData.DxgkDdiRender                       = BddDdiRender;
    if (!g_IsVista) InitialData.DxgkDdiRenderKm     = BddDdiRenderKm;
    InitialData.DxgkDdiPatch                        = BddDdiPatch;
    InitialData.DxgkDdiSubmitCommand                = BddDdiSubmitCommand;
    InitialData.DxgkDdiPreemptCommand               = BddDdiPreemptCommand;
    InitialData.DxgkDdiBuildPagingBuffer            = BddDdiBuildPagingBuffer;
    InitialData.DxgkDdiQueryCurrentFence            = BddDdiQueryCurrentFence;
    InitialData.DxgkDdiResetFromTimeout             = BddDdiResetFromTimeout;
    InitialData.DxgkDdiRestartFromTimeout           = BddDdiRestartFromTimeout;
    InitialData.DxgkDdiEscape                       = BddDdiEscape;
    InitialData.DxgkDdiCollectDbgInfo               = BddDdiCollectDbgInfo;
    InitialData.DxgkDdiLinkDevice                   = BddDdiLinkDevice;
    InitialData.DxgkDdiSetDisplayPrivateDriverFormat = BddDdiSetDisplayPrivateDriverFormat;

    // Display / VidPN DDIs
    InitialData.DxgkDdiSetPalette                   = BddDdiSetPalette;
    InitialData.DxgkDdiCreateOverlay                = BddDdiCreateOverlay;
    InitialData.DxgkDdiUpdateOverlay                = BddDdiUpdateOverlay;
    InitialData.DxgkDdiFlipOverlay                  = BddDdiFlipOverlay;
    InitialData.DxgkDdiDestroyOverlay               = BddDdiDestroyOverlay;
    InitialData.DxgkDdiSetPointerPosition           = BddDdiSetPointerPosition;
    InitialData.DxgkDdiSetPointerShape              = BddDdiSetPointerShape;
    InitialData.DxgkDdiIsSupportedVidPn             = BddDdiIsSupportedVidPn;
    InitialData.DxgkDdiRecommendFunctionalVidPn     = BddDdiRecommendFunctionalVidPn;
    InitialData.DxgkDdiRecommendVidPnTopology       = BddDdiRecommendVidPnTopology;
    InitialData.DxgkDdiEnumVidPnCofuncModality      = BddDdiEnumVidPnCofuncModality;
    InitialData.DxgkDdiSetVidPnSourceAddress        = BddDdiSetVidPnSourceAddress;
    InitialData.DxgkDdiSetVidPnSourceVisibility     = BddDdiSetVidPnSourceVisibility;
    InitialData.DxgkDdiCommitVidPn                  = BddDdiCommitVidPn;
    InitialData.DxgkDdiUpdateActiveVidPnPresentPath = BddDdiUpdateActiveVidPnPresentPath;
    InitialData.DxgkDdiRecommendMonitorModes        = BddDdiRecommendMonitorModes;
    InitialData.DxgkDdiGetScanLine                  = BddDdiGetScanLine;
    InitialData.DxgkDdiStopCapture                  = BddDdiStopCapture;
    InitialData.DxgkDdiControlInterrupt             = BddDdiControlInterrupt;
    if (!g_IsVista) InitialData.DxgkDdiQueryVidPnHWCapability = BddDdiQueryVidPnHWCapability;

    NTSTATUS Status = DxgkInitialize(pDriverObject, pRegistryPath, &InitialData);
    IGFX_LOG_INFO("DriverEntry: DxgkInitialize(Version=0x%X, Size=%u) returned 0x%08X",
                  InitialData.Version, (UINT)sizeof(InitialData), Status);
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("DxgkInitialize failed with Status: 0x%I64x", Status);
        return Status;
    }

    return Status;
}
// END: Init Code
#pragma code_seg(pop)

#pragma code_seg(push)
#pragma code_seg("PAGE")

// Keeps the monitor thread away from the modes and the output until the function returns.
class DISPLAY_LOCK
{
public:
    explicit DISPLAY_LOCK(BASIC_DISPLAY_DRIVER* Driver) : m_Driver(Driver) { m_Driver->LockDisplay(); }
    ~DISPLAY_LOCK() { m_Driver->UnlockDisplay(); }
private:
    BASIC_DISPLAY_DRIVER* m_Driver;
};

//
// PnP DDIs
//

VOID
BddDdiUnload(VOID)
{
    PAGED_CODE();
}

NTSTATUS
BddDdiAddDevice(
    _In_ DEVICE_OBJECT* pPhysicalDeviceObject,
    _Outptr_ PVOID*  ppDeviceContext)
{
    PAGED_CODE();

    if ((pPhysicalDeviceObject == NULL) ||
        (ppDeviceContext == NULL))
    {
        BDD_LOG_ERROR2("One of pPhysicalDeviceObject (0x%I64x), ppDeviceContext (0x%I64x) is NULL",
                        pPhysicalDeviceObject, ppDeviceContext);
        return STATUS_INVALID_PARAMETER;
    }
    *ppDeviceContext = NULL;

    BASIC_DISPLAY_DRIVER* pBDD = new(BDD_POOL_TYPE::NonPaged) BASIC_DISPLAY_DRIVER(pPhysicalDeviceObject);
    if (pBDD == NULL)
    {
        BDD_LOG_LOW_RESOURCE0("pBDD failed to be allocated");
        return STATUS_NO_MEMORY;
    }

    *ppDeviceContext = pBDD;

    return STATUS_SUCCESS;
}

NTSTATUS
BddDdiRemoveDevice(
    _In_  VOID* pDeviceContext)
{
    PAGED_CODE();

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);

    if (pBDD)
    {
        delete pBDD;
        pBDD = NULL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
BddDdiStartDevice(
    _In_  VOID*              pDeviceContext,
    _In_  DXGK_START_INFO*   pDxgkStartInfo,
    _In_  DXGKRNL_INTERFACE* pDxgkInterface,
    _Out_ ULONG*             pNumberOfViews,
    _Out_ ULONG*             pNumberOfChildren)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->StartDevice(pDxgkStartInfo, pDxgkInterface, pNumberOfViews, pNumberOfChildren);
}

NTSTATUS
BddDdiStopDevice(
    _In_  VOID* pDeviceContext)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->StopDevice();
}


NTSTATUS
BddDdiDispatchIoRequest(
    _In_  VOID*                 pDeviceContext,
    _In_  ULONG                 VidPnSourceId,
    _In_  VIDEO_REQUEST_PACKET* pVideoRequestPacket)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->DispatchIoRequest(VidPnSourceId, pVideoRequestPacket);
}

static VOID
BddInterfaceRef(_In_ PVOID Context)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(Context);
}

static NTSTATUS
BddDdiGetPossibleBrightness(
    _In_  PVOID  Context,
    _In_  ULONG  BufferSize,
    _Out_ PUCHAR LevelCount,
    _Out_writes_bytes_to_(BufferSize, *LevelCount) PUCHAR BrightnessLevels)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(Context != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context);
    if (!pBDD->IsDriverActive()) return STATUS_UNSUCCESSFUL;
    return pBDD->GetPossibleBrightness(BufferSize, LevelCount, BrightnessLevels);
}

static NTSTATUS
BddDdiSetBrightness(
    _In_ PVOID Context,
    _In_ UCHAR Brightness)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(Context != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context);
    if (!pBDD->IsDriverActive()) return STATUS_UNSUCCESSFUL;
    return pBDD->SetBrightness(Brightness);
}

static NTSTATUS
BddDdiGetBrightness(
    _In_  PVOID  Context,
    _Out_ PUCHAR Brightness)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(Context != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context);
    if (!pBDD->IsDriverActive()) return STATUS_UNSUCCESSFUL;
    return pBDD->GetBrightness(Brightness);
}

static NTSTATUS
BddDdiI2CTransmitDataToDisplay(
    _In_ PVOID Context,
    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _In_ ULONG Address,
    _In_ ULONG DataLength,
    _In_reads_bytes_(DataLength) CONST VOID* Data)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(Context != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context);
    if (!pBDD->IsDriverActive()) return STATUS_UNSUCCESSFUL;
    return pBDD->SendToMonitor(TargetId, Address, Data, DataLength);
}

static NTSTATUS
BddDdiI2CReceiveDataFromDisplay(
    _In_ PVOID Context,
    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _In_ ULONG Address,
    _In_ ULONG Flags,
    _In_ ULONG DataLength,
    _Out_writes_bytes_(DataLength) PVOID Data)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(Context != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(Context);
    if (!pBDD->IsDriverActive()) return STATUS_UNSUCCESSFUL;
    return pBDD->ReceiveFromMonitor(TargetId, Address, Flags, Data, DataLength);
}

NTSTATUS
BddDdiQueryInterface(
    _In_ CONST PVOID      pDeviceContext,
    _In_ PQUERY_INTERFACE QueryInterface)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    // GUID_DEVINTERFACE_BRIGHTNESS {FDE5BBA4-B3F9-46FB-BDAA-0728CE3100B4}
    static const GUID kGuidBrightness = {
        0xFDE5BBA4u, 0xB3F9u, 0x46FBu, { 0xBD, 0xAA, 0x07, 0x28, 0xCE, 0x31, 0x00, 0xB4 }
    };

    // GUID_DEVINTERFACE_I2C {2564AA4F-DDDB-4495-B497-6AD4A84163D7}
    static const GUID kGuidI2c = {
        0x2564AA4Fu, 0xDDDBu, 0x4495u, { 0xB4, 0x97, 0x6A, 0xD4, 0xA8, 0x41, 0x63, 0xD7 }
    };

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    if (QueryInterface == NULL || QueryInterface->InterfaceType == NULL) return STATUS_NOT_SUPPORTED;

    // Windows asks for this one only once, before it starts the device.
    if (RtlCompareMemory(QueryInterface->InterfaceType, &kGuidI2c, sizeof(GUID)) == sizeof(GUID))
    {
        if (QueryInterface->Size < sizeof(DXGK_I2C_INTERFACE) || QueryInterface->Interface == NULL) return STATUS_NOT_SUPPORTED;
        DXGK_I2C_INTERFACE* pI2c = reinterpret_cast<DXGK_I2C_INTERFACE*>(QueryInterface->Interface);
        pI2c->Size                            = sizeof(DXGK_I2C_INTERFACE);
        pI2c->Version                         = DXGK_I2C_INTERFACE_VERSION_1;
        pI2c->Context                         = pBDD;
        pI2c->InterfaceReference              = BddInterfaceRef;
        pI2c->InterfaceDereference            = BddInterfaceRef;
        pI2c->DxgkDdiI2CTransmitDataToDisplay = BddDdiI2CTransmitDataToDisplay;
        pI2c->DxgkDdiI2CReceiveDataFromDisplay = BddDdiI2CReceiveDataFromDisplay;
        IGFX_LOG_INFO("QueryInterface(I2C) OK, version %u", QueryInterface->Version);
        return STATUS_SUCCESS;
    }

    if (!pBDD->IsDriverActive()) return STATUS_NOT_SUPPORTED;

    if (RtlCompareMemory(QueryInterface->InterfaceType, &kGuidBrightness, sizeof(GUID)) == sizeof(GUID))
    {
        if (QueryInterface->Version < DXGK_BRIGHTNESS_INTERFACE_VERSION_1 ||
            QueryInterface->Size < sizeof(DXGK_BRIGHTNESS_INTERFACE) ||
            QueryInterface->Interface == NULL)
        {
            return STATUS_NOT_SUPPORTED;
        }
        NTSTATUS Status = pBDD->QueryInterface(QueryInterface);
        if (!NT_SUCCESS(Status)) return Status;

        DXGK_BRIGHTNESS_INTERFACE* pBright = reinterpret_cast<DXGK_BRIGHTNESS_INTERFACE*>(QueryInterface->Interface);
        pBright->Size                  = sizeof(DXGK_BRIGHTNESS_INTERFACE);
        pBright->Version               = DXGK_BRIGHTNESS_INTERFACE_VERSION_1;
        pBright->Context               = pBDD;
        pBright->InterfaceReference    = BddInterfaceRef;
        pBright->InterfaceDereference  = BddInterfaceRef;
        pBright->GetPossibleBrightness = BddDdiGetPossibleBrightness;
        pBright->SetBrightness         = BddDdiSetBrightness;
        pBright->GetBrightness         = BddDdiGetBrightness;
        return STATUS_SUCCESS;
    }

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
BddDdiSetPowerState(
    _In_  VOID*              pDeviceContext,
    _In_  ULONG              HardwareUid,
    _In_  DEVICE_POWER_STATE DevicePowerState,
    _In_  POWER_ACTION       ActionType)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    if (!pBDD->IsDriverActive())
    {
        // If the driver isn't active, SetPowerState can still be called, however in BDD's case
        // this shouldn't do anything, as it could for instance be called on BDD Fallback after
        // Fallback has been stopped and BDD PnP is being started. Fallback doesn't have control
        // of the hardware in this case.
        return STATUS_SUCCESS;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->SetPowerState(HardwareUid, DevicePowerState, ActionType);
}

NTSTATUS
BddDdiQueryChildRelations(
    _In_                             VOID*                  pDeviceContext,
    _Out_writes_bytes_(ChildRelationsSize) DXGK_CHILD_DESCRIPTOR* pChildRelations,
    _In_                             ULONG                  ChildRelationsSize)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->QueryChildRelations(pChildRelations, ChildRelationsSize);
}

NTSTATUS
BddDdiQueryChildStatus(
    _In_    VOID*              pDeviceContext,
    _Inout_ DXGK_CHILD_STATUS* pChildStatus,
    _In_    BOOLEAN            NonDestructiveOnly)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->QueryChildStatus(pChildStatus, NonDestructiveOnly);
}

NTSTATUS
BddDdiQueryDeviceDescriptor(
    _In_  VOID*                     pDeviceContext,
    _In_  ULONG                     ChildUid,
    _Inout_ DXGK_DEVICE_DESCRIPTOR* pDeviceDescriptor)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    if (!pBDD->IsDriverActive())
    {
        // During stress testing of PnPStop, it is possible for BDD Fallback to get called to start then stop in quick succession.
        // The first call queues a worker thread item indicating that it now has a child device, the second queues a worker thread
        // item that it no longer has any child device. This function gets called based on the first worker thread item, but after
        // the driver has been stopped. Therefore instead of asserting like other functions, we only warn.
        BDD_LOG_WARNING1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->QueryDeviceDescriptor(ChildUid, pDeviceDescriptor);
}


//
// WDDM Display Only Driver DDIs
//

NTSTATUS
APIENTRY
BddDdiQueryAdapterInfo(
    _In_ CONST HANDLE                    hAdapter,
    _In_ CONST DXGKARG_QUERYADAPTERINFO* pQueryAdapterInfo)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    return pBDD->QueryAdapterInfo(pQueryAdapterInfo);
}

NTSTATUS
APIENTRY
BddDdiSetPointerPosition(
    _In_ CONST HANDLE                      hAdapter,
    _In_ CONST DXGKARG_SETPOINTERPOSITION* pSetPointerPosition)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->SetPointerPosition(pSetPointerPosition);
}

NTSTATUS
APIENTRY
BddDdiSetPointerShape(
    _In_ CONST HANDLE                   hAdapter,
    _In_ CONST DXGKARG_SETPOINTERSHAPE* pSetPointerShape)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->SetPointerShape(pSetPointerShape);
}


#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
NTSTATUS
APIENTRY
BddDdiPresentDisplayOnly(
    _In_ CONST HANDLE                       hAdapter,
    _In_ CONST DXGKARG_PRESENT_DISPLAYONLY* pPresentDisplayOnly)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->PresentDisplayOnly(pPresentDisplayOnly);
}

NTSTATUS
APIENTRY
BddDdiStopDeviceAndReleasePostDisplayOwnership(
    _In_  VOID*                          pDeviceContext,
    _In_  D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _Out_ DXGK_DISPLAY_INFORMATION*      DisplayInfo)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->StopDeviceAndReleasePostDisplayOwnership(TargetId, DisplayInfo);
}
#endif

NTSTATUS
APIENTRY
BddDdiIsSupportedVidPn(
    _In_ CONST HANDLE                 hAdapter,
    _Inout_ DXGKARG_ISSUPPORTEDVIDPN* pIsSupportedVidPn)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        // This path might hit because win32k/dxgport doesn't check that an adapter is active when taking the adapter lock.
        // The adapter lock is the main thing BDD Fallback relies on to not be called while it's inactive. It is still a rare
        // timing issue around PnpStart/Stop and isn't expected to have any effect on the stability of the system.
        BDD_LOG_WARNING1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->IsSupportedVidPn(pIsSupportedVidPn);
}

NTSTATUS
APIENTRY
BddDdiRecommendFunctionalVidPn(
    _In_ CONST HANDLE                                  hAdapter,
    _In_ CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN* CONST pRecommendFunctionalVidPn)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->RecommendFunctionalVidPn(pRecommendFunctionalVidPn);
}

NTSTATUS
APIENTRY
BddDdiRecommendVidPnTopology(
    _In_ CONST HANDLE                                 hAdapter,
    _In_ CONST DXGKARG_RECOMMENDVIDPNTOPOLOGY* CONST  pRecommendVidPnTopology)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->RecommendVidPnTopology(pRecommendVidPnTopology);
}

NTSTATUS
APIENTRY
BddDdiRecommendMonitorModes(
    _In_ CONST HANDLE                                hAdapter,
    _In_ CONST DXGKARG_RECOMMENDMONITORMODES* CONST  pRecommendMonitorModes)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->RecommendMonitorModes(pRecommendMonitorModes);
}

NTSTATUS
APIENTRY
BddDdiEnumVidPnCofuncModality(
    _In_ CONST HANDLE                                 hAdapter,
    _In_ CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY* CONST pEnumCofuncModality)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->EnumVidPnCofuncModality(pEnumCofuncModality);
}

NTSTATUS
APIENTRY
BddDdiSetVidPnSourceVisibility(
    _In_ CONST HANDLE                            hAdapter,
    _In_ CONST DXGKARG_SETVIDPNSOURCEVISIBILITY* pSetVidPnSourceVisibility)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->SetVidPnSourceVisibility(pSetVidPnSourceVisibility);
}

NTSTATUS
APIENTRY
BddDdiCommitVidPn(
    _In_ CONST HANDLE                     hAdapter,
    _In_ CONST DXGKARG_COMMITVIDPN* CONST pCommitVidPn)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    const DISPLAY_LOCK Lock(pBDD);
    return pBDD->CommitVidPn(pCommitVidPn);
}

NTSTATUS
APIENTRY
BddDdiUpdateActiveVidPnPresentPath(
    _In_ CONST HANDLE                                      hAdapter,
    _In_ CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH* CONST pUpdateActiveVidPnPresentPath)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->UpdateActiveVidPnPresentPath(pUpdateActiveVidPnPresentPath);
}

NTSTATUS
APIENTRY
BddDdiQueryVidPnHWCapability(
    _In_ CONST HANDLE                       hAdapter,
    _Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY* pVidPnHWCaps)
{
    PAGED_CODE();
    BDD_ASSERT_CHK(hAdapter != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return STATUS_UNSUCCESSFUL;
    }
    return pBDD->QueryVidPnHWCapability(pVidPnHWCaps);
}
//
// Full WDDM 1.1 Paged DDI wrappers
//

NTSTATUS APIENTRY BddDdiGetStandardAllocationDriverData(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA* pArgs)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->GetStandardAllocationDriverData(pArgs);
}

NTSTATUS APIENTRY BddDdiCreateAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEALLOCATION* pCreateAllocation)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->CreateAllocation(pCreateAllocation);
}

NTSTATUS APIENTRY BddDdiDestroyAllocation(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_DESTROYALLOCATION* pDestroyAllocation)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->DestroyAllocation(pDestroyAllocation);
}

NTSTATUS APIENTRY BddDdiDescribeAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_DESCRIBEALLOCATION* pDescribeAllocation)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->DescribeAllocation(pDescribeAllocation);
}

NTSTATUS APIENTRY BddDdiCreateDevice(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEDEVICE* pCreateDevice)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->CreateDevice(pCreateDevice);
}

NTSTATUS APIENTRY BddDdiDestroyDevice(_In_ CONST HANDLE hDevice)
{
    PAGED_CODE();
    IGFX_DEVICE* Dev = reinterpret_cast<IGFX_DEVICE*>(hDevice);
    return (Dev != NULL) ? Dev->Adapter->DestroyDevice(hDevice) : STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiOpenAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_OPENALLOCATION* pOpenAllocation)
{
    PAGED_CODE();
    IGFX_DEVICE* Dev = reinterpret_cast<IGFX_DEVICE*>(hDevice);
    return (Dev != NULL) ? Dev->Adapter->OpenAllocation(hDevice, pOpenAllocation) : STATUS_INVALID_PARAMETER;
}

NTSTATUS APIENTRY BddDdiCloseAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION* pCloseAllocation)
{
    PAGED_CODE();
    IGFX_DEVICE* Dev = reinterpret_cast<IGFX_DEVICE*>(hDevice);
    return (Dev != NULL) ? Dev->Adapter->CloseAllocation(hDevice, pCloseAllocation) : STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiCreateContext(_In_ CONST HANDLE hDevice, _Inout_ DXGKARG_CREATECONTEXT* pCreateContext)
{
    PAGED_CODE();
    IGFX_DEVICE* Dev = reinterpret_cast<IGFX_DEVICE*>(hDevice);
    return (Dev != NULL) ? Dev->Adapter->CreateContext(hDevice, pCreateContext) : STATUS_INVALID_PARAMETER;
}

NTSTATUS APIENTRY BddDdiDestroyContext(_In_ CONST HANDLE hContext)
{
    PAGED_CODE();
    IGFX_CONTEXT* Ctx = reinterpret_cast<IGFX_CONTEXT*>(hContext);
    return ((Ctx != NULL) && (Ctx->Device != NULL)) ? Ctx->Device->Adapter->DestroyContext(hContext) : STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiPresent(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_PRESENT* pPresent)
{
    PAGED_CODE();
    IGFX_CONTEXT* Ctx = reinterpret_cast<IGFX_CONTEXT*>(hContext);
    return ((Ctx != NULL) && (Ctx->Device != NULL)) ? Ctx->Device->Adapter->Present(hContext, pPresent) : STATUS_INVALID_PARAMETER;
}

NTSTATUS APIENTRY BddDdiRender(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender)
{
    PAGED_CODE();
    IGFX_CONTEXT* Ctx = reinterpret_cast<IGFX_CONTEXT*>(hContext);
    return ((Ctx != NULL) && (Ctx->Device != NULL)) ? Ctx->Device->Adapter->Render(hContext, pRender) : STATUS_INVALID_PARAMETER;
}

NTSTATUS APIENTRY BddDdiRenderKm(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender)
{
    PAGED_CODE();
    IGFX_CONTEXT* Ctx = reinterpret_cast<IGFX_CONTEXT*>(hContext);
    return ((Ctx != NULL) && (Ctx->Device != NULL)) ? Ctx->Device->Adapter->RenderKm(pRender) : STATUS_INVALID_PARAMETER;
}

NTSTATUS APIENTRY BddDdiEscape(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_ESCAPE* pEscape)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->Escape(pEscape);
}

NTSTATUS APIENTRY BddDdiBuildPagingBuffer(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_BUILDPAGINGBUFFER* pBuildPagingBuffer)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->BuildPagingBuffer(pBuildPagingBuffer);
}

NTSTATUS APIENTRY BddDdiAcquireSwizzlingRange(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_ACQUIRESWIZZLINGRANGE* pAcquireSwizzlingRange)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pAcquireSwizzlingRange);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiReleaseSwizzlingRange(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_RELEASESWIZZLINGRANGE* pReleaseSwizzlingRange)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pReleaseSwizzlingRange);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiStopCapture(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_STOPCAPTURE* pStopCapture)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pStopCapture);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiSetDisplayPrivateDriverFormat(_In_ CONST HANDLE hAdapter, _In_ DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT* CONST pSetDisplayPrivateDriverFormat)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pSetDisplayPrivateDriverFormat);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiCreateOverlay(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEOVERLAY* pCreateOverlay)
{
    PAGED_CODE();
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->CreateOverlay(pCreateOverlay);
}

NTSTATUS APIENTRY BddDdiUpdateOverlay(_In_ CONST HANDLE hOverlay, _In_ CONST DXGKARG_UPDATEOVERLAY* pUpdateOverlay)
{
    PAGED_CODE();
    IGFX_OVERLAY_OBJECT* Overlay = reinterpret_cast<IGFX_OVERLAY_OBJECT*>(hOverlay);
    return Overlay->Adapter->UpdateOverlay(Overlay, &pUpdateOverlay->OverlayInfo);
}

NTSTATUS APIENTRY BddDdiFlipOverlay(_In_ CONST HANDLE hOverlay, _In_ CONST DXGKARG_FLIPOVERLAY* pFlipOverlay)
{
    PAGED_CODE();
    IGFX_OVERLAY_OBJECT* Overlay = reinterpret_cast<IGFX_OVERLAY_OBJECT*>(hOverlay);
    return Overlay->Adapter->FlipOverlay(Overlay, pFlipOverlay);
}

NTSTATUS APIENTRY BddDdiDestroyOverlay(_In_ CONST HANDLE hOverlay)
{
    PAGED_CODE();
    IGFX_OVERLAY_OBJECT* Overlay = reinterpret_cast<IGFX_OVERLAY_OBJECT*>(hOverlay);
    return Overlay->Adapter->DestroyOverlay(Overlay);
}

NTSTATUS BddDdiLinkDevice(_In_ CONST PDEVICE_OBJECT PhysicalDeviceObject, _In_ CONST PVOID MiniportDeviceContext, _Inout_ PLINKED_DEVICE LinkedDevice)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(PhysicalDeviceObject);
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(LinkedDevice);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY BddDdiNotifyAcpiEvent(_In_ CONST PVOID MiniportDeviceContext, _In_ DXGK_EVENT_TYPE EventType, _In_ ULONG Event, _In_ PVOID Argument, _Out_ PULONG AcpiFlags)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(Event);
    UNREFERENCED_PARAMETER(Argument);
    if (AcpiFlags != NULL)
    {
        *AcpiFlags = 0;
    }
    return STATUS_SUCCESS;
}

//END: Paged Code
#pragma code_seg(pop)

#pragma code_seg(push)
#pragma code_seg()
// BEGIN: Non-Paged Code

NTSTATUS APIENTRY BddDdiPatch(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PATCH* pPatch)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->Patch(pPatch);
}

NTSTATUS APIENTRY BddDdiSubmitCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SUBMITCOMMAND* pSubmitCommand)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->SubmitCommand(pSubmitCommand);
}

NTSTATUS APIENTRY BddDdiPreemptCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PREEMPTCOMMAND* pPreemptCommand)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->PreemptCommand(pPreemptCommand);
}

NTSTATUS APIENTRY BddDdiQueryCurrentFence(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_QUERYCURRENTFENCE* pCurrentFence)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->QueryCurrentFence(pCurrentFence);
}

NTSTATUS APIENTRY BddDdiResetFromTimeout(_In_ CONST HANDLE hAdapter)
{
    const DISPLAY_LOCK Lock(reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter));
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->ResetFromTimeout();
}

NTSTATUS APIENTRY BddDdiRestartFromTimeout(_In_ CONST HANDLE hAdapter)
{
    const DISPLAY_LOCK Lock(reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter));
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->RestartFromTimeout();
}

NTSTATUS APIENTRY BddDdiCollectDbgInfo(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_COLLECTDBGINFO* pCollectDbgInfo)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->CollectDbgInfo(pCollectDbgInfo);
}

NTSTATUS APIENTRY BddDdiSetVidPnSourceAddress(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* pSetVidPnSourceAddress)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->SetVidPnSourceAddress(pSetVidPnSourceAddress);
}

NTSTATUS APIENTRY BddDdiGetScanLine(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSCANLINE* pGetScanLine)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->GetScanLine(pGetScanLine);
}

NTSTATUS APIENTRY BddDdiControlInterrupt(_In_ CONST HANDLE hAdapter, _In_ CONST DXGK_INTERRUPT_TYPE InterruptType, _In_ BOOLEAN EnableInterrupt)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->ControlInterrupt(InterruptType, EnableInterrupt);
}

NTSTATUS APIENTRY BddDdiSetPalette(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETPALETTE* pSetPalette)
{
    return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(hAdapter)->SetPalette(pSetPalette);
}

VOID
BddDdiDpcRoutine(
    _In_  VOID* pDeviceContext)
{
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    if (!pBDD->IsDriverActive())
    {
        BDD_LOG_ASSERTION1("BDD (0x%I64x) is being called when not active!", pBDD);
        return;
    }
    pBDD->DpcRoutine();
}

BOOLEAN
BddDdiInterruptRoutine(
    _In_  VOID* pDeviceContext,
    _In_  ULONG MessageNumber)
{
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->InterruptRoutine(MessageNumber);
}

VOID
BddDdiResetDevice(
    _In_  VOID* pDeviceContext)
{
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    pBDD->ResetDevice();
}

#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
NTSTATUS
APIENTRY
BddDdiSystemDisplayEnable(
    _In_  VOID* pDeviceContext,
    _In_  D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _In_  PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS Flags,
    _Out_ UINT* Width,
    _Out_ UINT* Height,
    _Out_ D3DDDIFORMAT* ColorFormat)
{
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    return pBDD->SystemDisplayEnable(TargetId, Flags, Width, Height, ColorFormat);
}

VOID
APIENTRY
BddDdiSystemDisplayWrite(
    _In_  VOID* pDeviceContext,
    _In_  VOID* Source,
    _In_  UINT  SourceWidth,
    _In_  UINT  SourceHeight,
    _In_  UINT  SourceStride,
    _In_  UINT  PositionX,
    _In_  UINT  PositionY)
{
    BDD_ASSERT_CHK(pDeviceContext != NULL);

    BASIC_DISPLAY_DRIVER* pBDD = reinterpret_cast<BASIC_DISPLAY_DRIVER*>(pDeviceContext);
    pBDD->SystemDisplayWrite(Source, SourceWidth, SourceHeight, SourceStride, PositionX, PositionY);
}
#endif

// END: Non-Paged Code
#pragma code_seg(pop)

