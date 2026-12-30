/******************************Module*Header*******************************\
* Module Name: BDD.hxx
*
* Basic Display Driver header file
*
*
* Copyright (c) 2010 Microsoft Corporation
\**************************************************************************/

#ifndef _BDD_HXX_
#define _BDD_HXX_

extern "C"
{
    #define __CPLUSPLUS

    // Standard C-runtime headers
    #include <stddef.h>
    #include <string.h>
    #include <stdarg.h>
    #include <stdio.h>
    #include <stdlib.h>

    #include <initguid.h>

    // NTOS headers
    #include <ntddk.h>

    #ifndef FAR
    #define FAR
    #endif

    // Windows headers
    #include <windef.h>
    #include <winerror.h>

    // Windows GDI headers
    #include <wingdi.h>

    // Windows DDI headers
    #include <winddi.h>
    #include <ntddvdeo.h>

    // Target WDDM 1.1 (Windows 7 / 8.1) Full Display Miniport DDI version.
    #ifndef DXGKDDI_INTERFACE_VERSION
    #define DXGKDDI_INTERFACE_VERSION DXGKDDI_INTERFACE_VERSION_WIN7
    #endif

    #include <d3dkmddi.h>
    #include <d3dkmthk.h>

    #include <ntstrsafe.h>
    #include <ntintsafe.h>

    #include <dispmprt.h>
};

#ifdef IGFX_NEEDS_DISPLAY_INFORMATION
// The Windows 7 WDK predates this type. The driver only uses it internally.
typedef struct _DXGK_DISPLAY_INFORMATION
{
    UINT                           Width;
    UINT                           Height;
    UINT                           Pitch;
    D3DDDIFORMAT                   ColorFormat;
    PHYSICAL_ADDRESS               PhysicAddress;
    D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId;
    ULONG                          AcpiId;
} DXGK_DISPLAY_INFORMATION;

// The x86 Windows 7 prototypes omit volatile. Same exports, qualified overloads.
static __forceinline ULONG READ_REGISTER_ULONG(volatile ULONG* Register)
{
    return READ_REGISTER_ULONG(const_cast<ULONG*>(Register));
}

static __forceinline VOID WRITE_REGISTER_ULONG(volatile ULONG* Register, ULONG Value)
{
    WRITE_REGISTER_ULONG(const_cast<ULONG*>(Register), Value);
}
#endif

#define EDID_V1_BLOCK_SIZE 128

// Windows Vista is WDDM 1.0. The driver is compiled for WDDM 1.1, so it must not write what the shorter
// structures of Vista leave out. DriverEntry sets these, and nothing changes them later.
extern BOOLEAN g_IsVista;      // With any service pack
extern BOOLEAN g_IsVistaFirst; // Without one, where the vertical sync interrupt has to stay on

#include "BDD_ErrorLog.hxx"
#include "intel_hw.hxx"
#include "acpi_brightness.hxx"

// Quarter turns counterclockwise
inline ULONG TurnsOf(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION Rotation)
{
    return Rotation >= D3DKMDT_VPPR_ROTATE90 && Rotation <= D3DKMDT_VPPR_ROTATE270 ? Rotation - D3DKMDT_VPPR_IDENTITY : 0;
}

// Views are pictures and children are monitors. How many there are depends on the outputs of the machine.
#define MAX_CHILDREN                   INTEL_MAX_MONITORS
#define MAX_VIEWS                      INTEL_MAX_PIPES

typedef struct _BDD_FLAGS
{
    UINT DriverStarted           : 1; // ( 1) 1 after StartDevice and 0 after StopDevice
    UINT Unused                  : 31;
} BDD_FLAGS;

// What a pipe shows now
typedef struct _CURRENT_BDD_MODE
{
    // Size of the signal. The surface may be smaller, see SrcModeWidth.
    DXGK_DISPLAY_INFORMATION             DispInfo;

    // Whoever draws into the primary turns the picture
    D3DKMDT_VIDPN_PRESENT_PATH_ROTATION  Rotation;

    UINT SrcModeWidth;
    UINT SrcModeHeight;
} CURRENT_BDD_MODE;

class BASIC_DISPLAY_DRIVER;

// A monitor and what Windows knows about it
typedef struct _IGFX_MONITOR
{
    BOOLEAN     Connected;
    BOOLEAN     HasEdid; // A valid one
    ULONG       Cable;   // Of a TV, INTEL_TV_*
    ULONG       Bus;     // For DDC/CI, see INTEL_MONITOR
    UCHAR       Edid[INTEL_EDID_SIZE];
    INTEL_MODES Modes;
    IGFX_MONITOR_SETTINGS Settings; // The user's modes, part of Modes
} IGFX_MONITOR;

typedef struct _IGFX_ALLOCATION
{
    ULONG        Width;
    ULONG        Height;
    ULONG        Pitch;
    ULONG        BitsPerPixel;
    D3DDDIFORMAT Format;
    ULONG        Size;
    BOOLEAN      IsPrimary;
    D3DDDI_RATIONAL RefreshRate; // As the primary was created. Zero for other surfaces.
    ULONG        GdiType;        // D3DKMDT_GDISURFACETYPE or zero
    ULONG        SourcePlusOne;  // The VidPn source that showed it last, zero if none did
} IGFX_ALLOCATION;

// GTT address of a place in an allocation, or zero if it is not in Segment 1. Base and Limit belong to
// the segment.
inline ULONG IgfxExecAddress(_In_ const DXGK_ALLOCATIONLIST& Entry, _In_ ULONG Offset, _In_ ULONG Base, _In_ ULONG Limit)
{
    const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)Entry.hDeviceSpecificAllocation;
    if (!a || Entry.SegmentId != 1 || Entry.PhysicalAddress.HighPart ||
        Entry.PhysicalAddress.LowPart > Limit || a->Size > Limit - Entry.PhysicalAddress.LowPart ||
        Offset >= a->Size)
        return 0;
    return Base + Entry.PhysicalAddress.LowPart + Offset;
}

// What Windows knows as an overlay
typedef struct _IGFX_OVERLAY_OBJECT
{
    BASIC_DISPLAY_DRIVER* Adapter;
    INTEL_OVERLAY         Shown;
} IGFX_OVERLAY_OBJECT;

typedef struct _IGFX_DEVICE
{
    BASIC_DISPLAY_DRIVER*  Adapter;
    HANDLE                 hDxgkDevice;
    DXGK_CREATEDEVICEFLAGS Flags;
} IGFX_DEVICE;

typedef struct _IGFX_CONTEXT
{
    IGFX_DEVICE* Device;
    UINT         NodeOrdinal;
    UINT         EngineAffinity;
} IGFX_CONTEXT;

class BASIC_DISPLAY_DRIVER
{
private:
    DEVICE_OBJECT* m_pPhysicalDevice;
    DXGKRNL_INTERFACE m_DxgkInterface;

    IGFX_MONITOR m_Monitors[MAX_CHILDREN];

    CURRENT_BDD_MODE m_CurrentModes[MAX_VIEWS];

    // Current adapter power state
    DEVICE_POWER_STATE m_AdapterPowerState;

    // Various boolean flags the class uses
    BDD_FLAGS m_Flags;

    // Device information
    DXGK_DEVICE_INFO m_DeviceInfo;

    // Generation-agnostic Intel GPU hardware abstraction
    INTEL_HW_DEVICE m_HwDevice;

    // Full WDDM 1.1 scheduler / VSync state
    UINT            m_LastCompletedFence;
    BOOLEAN         m_VSyncEnabled;
    IGFX_OVERLAY_OBJECT* m_Overlay; // The hardware has one

    // Monitors that come later, see monitor.cxx
    PVOID           m_MonitorThread;
    KEVENT          m_MonitorEvent;
    KEVENT          m_ReplugEvent; // See IndicateNewModes
    volatile LONG   m_Replug;      // One bit for each monitor
    volatile BOOLEAN m_MonitorStop;
    KMUTEX          m_DisplayMutex;

    // Power saving, see saving.cxx
    PVOID           m_SavingThread;
    KEVENT          m_SavingEvent;
    volatile BOOLEAN m_SavingStop;

    // What all monitors show together, the latest first. See IsMemoryWindow.
    struct IGFX_DESKTOP { ULONG SumX, SumY, MaxX, MaxY; } m_Desktops[4];
    ULONGLONG       m_DesktopLeft[4]; // When it was replaced
    FAST_MUTEX      m_DesktopMutex;

    // Address of the panel in the ACPI name space (_ADR) and its brightness methods (_BCL/_BCM/_BQC)
    ULONG           m_PanelAcpiUid;
    BOOLEAN         m_AcpiBrightnessProbed;
    BOOLEAN         m_UseAcpiBrightness;
    ACPI_BRIGHTNESS m_AcpiBrightness;
    UCHAR           m_AcpiLevel; // The current one, as in m_AcpiBrightness.Levels

public:
    // The monitor, its modes and the output only change with this held. At PASSIVE_LEVEL.
    VOID LockDisplay(VOID) { KeWaitForSingleObject(&m_DisplayMutex, Executive, KernelMode, FALSE, NULL); }
    VOID UnlockDisplay(VOID) { KeReleaseMutex(&m_DisplayMutex, FALSE); }

    BASIC_DISPLAY_DRIVER(_In_ DEVICE_OBJECT* pPhysicalDeviceObject);
    ~BASIC_DISPLAY_DRIVER();

#pragma code_seg(push)
#pragma code_seg()
    BOOLEAN IsDriverActive() const
    {
        return m_Flags.DriverStarted;
    }
#pragma code_seg(pop)

    NTSTATUS StartDevice(_In_  DXGK_START_INFO*   pDxgkStartInfo,
                         _In_  DXGKRNL_INTERFACE* pDxgkInterface,
                         _Out_ ULONG*             pNumberOfViews,
                         _Out_ ULONG*             pNumberOfChildren);

    NTSTATUS StopDevice(VOID);

    // Must be Non-Paged
    VOID ResetDevice(VOID);

    // Full WDDM 1.1 VidMm / VidSch / Display methods (implemented in wddm_render.cxx)
    BOOLEAN IsMemoryWindow(ULONG Width, ULONG Height);
    NTSTATUS GetStandardAllocationDriverData(_Inout_ DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA* pArgs);
    NTSTATUS CreateAllocation(_Inout_ DXGKARG_CREATEALLOCATION* pCreateAllocation);
    NTSTATUS DestroyAllocation(_In_ CONST DXGKARG_DESTROYALLOCATION* pDestroyAllocation);
    NTSTATUS DescribeAllocation(_Inout_ DXGKARG_DESCRIBEALLOCATION* pDescribeAllocation);
    NTSTATUS CreateDevice(_Inout_ DXGKARG_CREATEDEVICE* pCreateDevice);
    NTSTATUS DestroyDevice(_In_ HANDLE hDevice);
    NTSTATUS OpenAllocation(_In_ HANDLE hDevice, _In_ CONST DXGKARG_OPENALLOCATION* pOpenAllocation);
    NTSTATUS CloseAllocation(_In_ HANDLE hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION* pCloseAllocation);
    NTSTATUS CreateContext(_In_ HANDLE hDevice, _Inout_ DXGKARG_CREATECONTEXT* pCreateContext);
    NTSTATUS DestroyContext(_In_ HANDLE hContext);
    NTSTATUS Present(_In_ HANDLE hContext, _Inout_ DXGKARG_PRESENT* pPresent);
    NTSTATUS Render(_In_ HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender);
    NTSTATUS RenderExec(_Inout_ DXGKARG_RENDER* pRender);
    NTSTATUS PresentByGdi(_Inout_ DXGKARG_PRESENT* pPresent);
    NTSTATUS RenderKm(_Inout_ DXGKARG_RENDER* pRender);
    NTSTATUS Escape(_In_ CONST DXGKARG_ESCAPE* pEscape);
    NTSTATUS BuildPagingBuffer(_Inout_ DXGKARG_BUILDPAGINGBUFFER* pBuildPagingBuffer);

    // Must be Non-Paged
    NTSTATUS Patch(_In_ CONST DXGKARG_PATCH* pPatch);
    NTSTATUS SubmitCommand(_In_ CONST DXGKARG_SUBMITCOMMAND* pSubmitCommand);
    NTSTATUS PreemptCommand(_In_ CONST DXGKARG_PREEMPTCOMMAND* pPreemptCommand);
    NTSTATUS QueryCurrentFence(_Inout_ DXGKARG_QUERYCURRENTFENCE* pCurrentFence);
    NTSTATUS ResetFromTimeout(VOID);
    NTSTATUS RestartFromTimeout(VOID);
    NTSTATUS CollectDbgInfo(_In_ CONST DXGKARG_COLLECTDBGINFO* pCollectDbgInfo);
    NTSTATUS SetVidPnSourceAddress(_In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* pSetVidPnSourceAddress);
    NTSTATUS GetScanLine(_Inout_ DXGKARG_GETSCANLINE* pGetScanLine);
    NTSTATUS ControlInterrupt(_In_ CONST DXGK_INTERRUPT_TYPE InterruptType, _In_ BOOLEAN EnableInterrupt);
    NTSTATUS SetPalette(_In_ CONST DXGKARG_SETPALETTE* pSetPalette);

    NTSTATUS CreateOverlay(_Inout_ DXGKARG_CREATEOVERLAY* pCreateOverlay);
    NTSTATUS UpdateOverlay(_Inout_ IGFX_OVERLAY_OBJECT* Overlay, _In_ CONST DXGK_OVERLAYINFO* Info);
    NTSTATUS FlipOverlay(_Inout_ IGFX_OVERLAY_OBJECT* Overlay, _In_ CONST DXGKARG_FLIPOVERLAY* pFlipOverlay);
    NTSTATUS DestroyOverlay(_In_ IGFX_OVERLAY_OBJECT* Overlay);

    // Not implemented since no IOCTLs currently handled.
    NTSTATUS DispatchIoRequest(_In_  ULONG                 VidPnSourceId,
                               _In_  VIDEO_REQUEST_PACKET* pVideoRequestPacket);

    NTSTATUS QueryInterface(_In_ PQUERY_INTERFACE QueryInterface);
    NTSTATUS GetPossibleBrightness(_In_ ULONG BufferSize, _Out_ PUCHAR LevelCount,
                                   _Out_writes_bytes_to_(BufferSize, *LevelCount) PUCHAR BrightnessLevels);
    NTSTATUS GetBrightness(_Out_ PUCHAR Brightness);
    NTSTATUS SetBrightness(_In_ UCHAR Brightness);
    // DDC/CI. Address is that of the monitor, with or without the direction.
    NTSTATUS SendToMonitor(_In_ ULONG Child, _In_ ULONG Address, _In_reads_bytes_(Size) const VOID* Data, _In_ ULONG Size);
    NTSTATUS ReceiveFromMonitor(_In_ ULONG Child, _In_ ULONG Address, _In_ ULONG Flags, _Out_writes_bytes_(Size) VOID* Data, _In_ ULONG Size);

private:
    NTSTATUS EvalPanelAcpi(_In_ ULONG Method, _In_opt_ const ULONG* Argument,
                           _Out_writes_bytes_opt_(OutSize) PVOID Out, _In_ ULONG OutSize);
    ULONG FindPanelAdr(_In_ ULONG DodId);
    VOID ProbePanelAcpiUid(VOID);
    VOID TakeOverAcpiDisplay(VOID);
    VOID ProbeAcpiBrightness(VOID);
    BOOLEAN EvalAcpiBqc(_Out_ PUCHAR Level);
public:

    // Used to either turn off/on monitor (if possible), or mark that system is going into hibernate
    NTSTATUS SetPowerState(_In_  ULONG              HardwareUid,
                           _In_  DEVICE_POWER_STATE DevicePowerState,
                           _In_  POWER_ACTION       ActionType);

    // Report back child capabilities
    NTSTATUS QueryChildRelations(_Out_writes_bytes_(ChildRelationsSize) DXGK_CHILD_DESCRIPTOR* pChildRelations,
                                 _In_                             ULONG                  ChildRelationsSize);

    NTSTATUS QueryChildStatus(_Inout_ DXGK_CHILD_STATUS* pChildStatus,
                              _In_    BOOLEAN            NonDestructiveOnly);

    // Return EDID if previously retrieved
    NTSTATUS QueryDeviceDescriptor(_In_    ULONG                   ChildUid,
                                   _Inout_ DXGK_DEVICE_DESCRIPTOR* pDeviceDescriptor);

    // Must be Non-Paged
    BOOLEAN InterruptRoutine(_In_  ULONG MessageNumber);

    VOID DpcRoutine(VOID);

    // Return DriverCaps, doesn't support other queries though
    NTSTATUS QueryAdapterInfo(_In_ CONST DXGKARG_QUERYADAPTERINFO* pQueryAdapterInfo);

    NTSTATUS SetPointerPosition(_In_ CONST DXGKARG_SETPOINTERPOSITION* pSetPointerPosition);

    NTSTATUS SetPointerShape(_In_ CONST DXGKARG_SETPOINTERSHAPE* pSetPointerShape);

    NTSTATUS IsSupportedVidPn(_Inout_ DXGKARG_ISSUPPORTEDVIDPN* pIsSupportedVidPn);

    NTSTATUS RecommendFunctionalVidPn(_In_ CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN* CONST pRecommendFunctionalVidPn);

    NTSTATUS RecommendVidPnTopology(_In_ CONST DXGKARG_RECOMMENDVIDPNTOPOLOGY* CONST pRecommendVidPnTopology);

    NTSTATUS RecommendMonitorModes(_In_ CONST DXGKARG_RECOMMENDMONITORMODES* CONST pRecommendMonitorModes);

    NTSTATUS EnumVidPnCofuncModality(_In_ CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY* CONST pEnumCofuncModality);

    NTSTATUS SetVidPnSourceVisibility(_In_ CONST DXGKARG_SETVIDPNSOURCEVISIBILITY* pSetVidPnSourceVisibility);

    NTSTATUS CommitVidPn(_In_ CONST DXGKARG_COMMITVIDPN* CONST pCommitVidPn);

    NTSTATUS UpdateActiveVidPnPresentPath(_In_ CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH* CONST pUpdateActiveVidPnPresentPath);

    NTSTATUS QueryVidPnHWCapability(_Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY* pVidPnHWCaps);

private:
    VOID CleanUp();

    // At the start, before Windows asks for anything
    VOID ReadMonitors(VOID);
    VOID TakeMonitor(_In_ ULONG Child, _In_ const INTEL_MONITOR* Now);
    D3DKMDT_VIDEO_OUTPUT_TECHNOLOGY TvTechnology(VOID) const;

    // A number from the driver's registry key, zero if it is not there
    ULONG ReadSetting(_In_ PCWSTR Name);
    BOOLEAN ReadValue(_In_ PCWSTR Name, _In_ ULONG Type, _Out_writes_bytes_(Size) VOID* Data, _In_ ULONG Size);

    // Settings from fri915-panel.exe, see settings.cxx. All but the first with the display locked.
    NTSTATUS DisplayEscape(_Inout_ IGFX_DISPLAY* Request);
    VOID DescribeDisplay(_Inout_ IGFX_DISPLAY* d);
    NTSTATUS ChangeDisplay(_Inout_ IGFX_DISPLAY* d);
    NTSTATUS SaveDisplay(_In_ ULONG Child);
    NTSTATUS ShowSettings(_In_ ULONG Child, _In_ BOOLEAN TvChanged);
    VOID SettingsName(_In_ PCWSTR Kind, _In_ ULONG Child, _Out_writes_(40) PWSTR Name) const;
    VOID LoadSettings(_In_ ULONG Child);
    NTSTATUS SaveFor(_In_ HANDLE Key, _In_ PCWSTR Kind, _In_ ULONG Child, _In_reads_bytes_opt_(Size) VOID* Data, _In_ ULONG Size) const;
    VOID LoadTvSettings(VOID);
    VOID MakeModes(_In_ ULONG Child);
    const INTEL_PIPE* PipeOf(_In_ ULONG Child) const; // NULL if this monitor has no picture
    VOID FixTiming(_In_reads_opt_(128) const UCHAR* Edid);

    VOID LoadSavingSettings(VOID);
    static KSTART_ROUTINE SavingThreadStart;
    VOID StartSavingThread(VOID);
    VOID StopSavingThread(VOID);
    VOID SavingThread(VOID);

    static KSTART_ROUTINE MonitorThreadStart;
    VOID StartMonitorThread(VOID);
    VOID StopMonitorThread(VOID);
    VOID MonitorThread(VOID);
    BOOLEAN FindMonitors(_In_ BOOLEAN Sure, _Out_ ULONG* Gone, _Out_ ULONG* Came);
    VOID IndicateMonitor(_In_ ULONG Child, _In_ BOOLEAN Connected);
    BOOLEAN WaitForPicture(_In_ ULONG Child, _In_ BOOLEAN Shown, _In_ ULONG Milliseconds);
    VOID ReplugMonitor(_In_ ULONG Child);
    VOID IndicateNewModes(_In_ ULONG Children);

    ULONG ChildCount(VOID) const { return m_HwDevice.PipeCount; }
    // The monitors that show this picture, one bit each
    ULONG TargetsOf(_In_ ULONG SourceId) const;

    // These two functions make checks on the values of some of the fields of their respective structures to ensure
    // that the specified fields are supported, i.e. the gamma ramp must have its data
    NTSTATUS IsVidPnPathFieldsValid(CONST D3DKMDT_VIDPN_PRESENT_PATH* pPath) const;
    VOID SetGammaRamp(CONST D3DKMDT_VIDPN_PRESENT_PATH* pPath);
    NTSTATUS IsVidPnSourceModeFieldsValid(CONST D3DKMDT_VIDPN_SOURCE_MODE* pSourceMode) const;

    // Set the given source mode on the given path
    NTSTATUS SetSourceModeAndPath(CONST D3DKMDT_VIDPN_SOURCE_MODE* pSourceMode,
                                  _In_opt_ CONST D3DKMDT_VIDEO_SIGNAL_INFO* pSignal,
                                  CONST D3DKMDT_VIDPN_PRESENT_PATH* pPath, ULONG Targets);

    // What these monitors can show at the same time from one picture
    // To be freed. NULL without memory.
    INTEL_MODES* ModesOf(_In_ ULONG Targets) const;


    // Add the current mode to the given monitor source mode set
    NTSTATUS AddMonitorModes(_In_ CONST DXGKARG_RECOMMENDMONITORMODES* CONST pRecommendMonitorModes, _In_ CONST INTEL_MODES& Modes, _In_ BOOLEAN Clone);


    // Add the current mode to the given VidPn source mode set
    NTSTATUS AddSingleSourceMode(_In_ CONST DXGK_VIDPNSOURCEMODESET_INTERFACE* pVidPnSourceModeSetInterface,
                                 D3DKMDT_HVIDPNSOURCEMODESET hVidPnSourceModeSet,
                                 ULONG Targets);

    // Add the current mode (or the matching to pinned source mode) to the give VidPn target mode set
    NTSTATUS AddSingleTargetMode(_In_ CONST DXGK_VIDPNTARGETMODESET_INTERFACE* pVidPnTargetModeSetInterface,
                                 D3DKMDT_HVIDPNTARGETMODESET hVidPnTargetModeSet,
                                 _In_opt_ CONST D3DKMDT_VIDPN_SOURCE_MODE* pVidPnPinnedSourceModeInfo,
                                 ULONG Targets);

    // Helper function for RegisterHWInfo
    NTSTATUS WriteHWInfoStr(_In_ HANDLE DevInstRegKeyHandle, _In_ PCWSTR pszwValueName, _In_ PCSTR pszValue);

    // Set the information in the registry as described here: http://msdn.microsoft.com/en-us/library/windows/hardware/ff569240(v=vs.85).aspx
    NTSTATUS RegisterHWInfo();
};

//
// Driver Entry point
//

extern "C"
DRIVER_INITIALIZE DriverEntry;

//
// PnP DDIs
//

VOID
BddDdiUnload(VOID);

NTSTATUS
BddDdiAddDevice(
    _In_ DEVICE_OBJECT* pPhysicalDeviceObject,
    _Outptr_ PVOID*  ppDeviceContext);

NTSTATUS
BddDdiRemoveDevice(
    _In_  VOID* pDeviceContext);

NTSTATUS
BddDdiStartDevice(
    _In_  VOID*              pDeviceContext,
    _In_  DXGK_START_INFO*   pDxgkStartInfo,
    _In_  DXGKRNL_INTERFACE* pDxgkInterface,
    _Out_ ULONG*             pNumberOfViews,
    _Out_ ULONG*             pNumberOfChildren);

NTSTATUS
BddDdiStopDevice(
    _In_  VOID* pDeviceContext);

VOID
BddDdiResetDevice(
    _In_  VOID* pDeviceContext);


NTSTATUS
BddDdiDispatchIoRequest(
    _In_  VOID*                 pDeviceContext,
    _In_  ULONG                 VidPnSourceId,
    _In_  VIDEO_REQUEST_PACKET* pVideoRequestPacket);

NTSTATUS
BddDdiQueryInterface(
    _In_ CONST PVOID      pDeviceContext,
    _In_ PQUERY_INTERFACE QueryInterface);

NTSTATUS
BddDdiSetPowerState(
    _In_  VOID*              pDeviceContext,
    _In_  ULONG              HardwareUid,
    _In_  DEVICE_POWER_STATE DevicePowerState,
    _In_  POWER_ACTION       ActionType);

NTSTATUS
BddDdiQueryChildRelations(
    _In_                             VOID*                  pDeviceContext,
    _Out_writes_bytes_(ChildRelationsSize) DXGK_CHILD_DESCRIPTOR* pChildRelations,
    _In_                             ULONG                  ChildRelationsSize);

NTSTATUS
BddDdiQueryChildStatus(
    _In_    VOID*              pDeviceContext,
    _Inout_ DXGK_CHILD_STATUS* pChildStatus,
    _In_    BOOLEAN            NonDestructiveOnly);

NTSTATUS
BddDdiQueryDeviceDescriptor(
    _In_  VOID*                     pDeviceContext,
    _In_  ULONG                     ChildUid,
    _Inout_ DXGK_DEVICE_DESCRIPTOR* pDeviceDescriptor);

// Must be Non-Paged
BOOLEAN
BddDdiInterruptRoutine(
    _In_  VOID* pDeviceContext,
    _In_  ULONG MessageNumber);

VOID
BddDdiDpcRoutine(
    _In_  VOID* pDeviceContext);

//
// Display DDIs
//

NTSTATUS
APIENTRY
BddDdiQueryAdapterInfo(
    _In_ CONST HANDLE                         hAdapter,
    _In_ CONST DXGKARG_QUERYADAPTERINFO*      pQueryAdapterInfo);

NTSTATUS
APIENTRY
BddDdiSetPointerPosition(
    _In_ CONST HANDLE                         hAdapter,
    _In_ CONST DXGKARG_SETPOINTERPOSITION*    pSetPointerPosition);

NTSTATUS
APIENTRY
BddDdiSetPointerShape(
    _In_ CONST HANDLE                         hAdapter,
    _In_ CONST DXGKARG_SETPOINTERSHAPE*       pSetPointerShape);

NTSTATUS
APIENTRY
BddDdiIsSupportedVidPn(
    _In_ CONST HANDLE                         hAdapter,
    _Inout_ DXGKARG_ISSUPPORTEDVIDPN*         pIsSupportedVidPn);

NTSTATUS
APIENTRY
BddDdiRecommendFunctionalVidPn(
    _In_ CONST HANDLE                                   hAdapter,
    _In_ CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN* CONST  pRecommendFunctionalVidPn);

NTSTATUS
APIENTRY
BddDdiRecommendVidPnTopology(
    _In_ CONST HANDLE                                 hAdapter,
    _In_ CONST DXGKARG_RECOMMENDVIDPNTOPOLOGY* CONST  pRecommendVidPnTopology);

NTSTATUS
APIENTRY
BddDdiRecommendMonitorModes(
    _In_ CONST HANDLE                                hAdapter,
    _In_ CONST DXGKARG_RECOMMENDMONITORMODES* CONST  pRecommendMonitorModes);

NTSTATUS
APIENTRY
BddDdiEnumVidPnCofuncModality(
    _In_ CONST HANDLE                                  hAdapter,
    _In_ CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY* CONST  pEnumCofuncModality);

NTSTATUS
APIENTRY
BddDdiSetVidPnSourceVisibility(
    _In_ CONST HANDLE                             hAdapter,
    _In_ CONST DXGKARG_SETVIDPNSOURCEVISIBILITY*  pSetVidPnSourceVisibility);

NTSTATUS
APIENTRY
BddDdiCommitVidPn(
    _In_ CONST HANDLE                         hAdapter,
    _In_ CONST DXGKARG_COMMITVIDPN* CONST     pCommitVidPn);

NTSTATUS
APIENTRY
BddDdiUpdateActiveVidPnPresentPath(
    _In_ CONST HANDLE                                       hAdapter,
    _In_ CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH* CONST  pUpdateActiveVidPnPresentPath);

NTSTATUS
APIENTRY
BddDdiQueryVidPnHWCapability(
    _In_ CONST HANDLE                         hAdapter,
    _Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY*   pVidPnHWCaps);

// Full WDDM 1.1 DDI entry points
NTSTATUS APIENTRY BddDdiGetStandardAllocationDriverData(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA* pArgs);
NTSTATUS APIENTRY BddDdiCreateAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEALLOCATION* pCreateAllocation);
NTSTATUS APIENTRY BddDdiDestroyAllocation(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_DESTROYALLOCATION* pDestroyAllocation);
NTSTATUS APIENTRY BddDdiDescribeAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_DESCRIBEALLOCATION* pDescribeAllocation);
NTSTATUS APIENTRY BddDdiCreateDevice(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEDEVICE* pCreateDevice);
NTSTATUS APIENTRY BddDdiDestroyDevice(_In_ CONST HANDLE hDevice);
NTSTATUS APIENTRY BddDdiOpenAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_OPENALLOCATION* pOpenAllocation);
NTSTATUS APIENTRY BddDdiCloseAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION* pCloseAllocation);
NTSTATUS APIENTRY BddDdiCreateContext(_In_ CONST HANDLE hDevice, _Inout_ DXGKARG_CREATECONTEXT* pCreateContext);
NTSTATUS APIENTRY BddDdiDestroyContext(_In_ CONST HANDLE hContext);
NTSTATUS APIENTRY BddDdiPresent(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_PRESENT* pPresent);
NTSTATUS APIENTRY BddDdiRender(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender);
NTSTATUS APIENTRY BddDdiRenderKm(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_RENDER* pRender);
NTSTATUS APIENTRY BddDdiEscape(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_ESCAPE* pEscape);
NTSTATUS APIENTRY BddDdiBuildPagingBuffer(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_BUILDPAGINGBUFFER* pBuildPagingBuffer);
NTSTATUS APIENTRY BddDdiPatch(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PATCH* pPatch);
NTSTATUS APIENTRY BddDdiSubmitCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SUBMITCOMMAND* pSubmitCommand);
NTSTATUS APIENTRY BddDdiPreemptCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PREEMPTCOMMAND* pPreemptCommand);
NTSTATUS APIENTRY BddDdiQueryCurrentFence(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_QUERYCURRENTFENCE* pCurrentFence);
NTSTATUS APIENTRY BddDdiResetFromTimeout(_In_ CONST HANDLE hAdapter);
NTSTATUS APIENTRY BddDdiRestartFromTimeout(_In_ CONST HANDLE hAdapter);
NTSTATUS APIENTRY BddDdiCollectDbgInfo(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_COLLECTDBGINFO* pCollectDbgInfo);
NTSTATUS APIENTRY BddDdiSetVidPnSourceAddress(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* pSetVidPnSourceAddress);
NTSTATUS APIENTRY BddDdiGetScanLine(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSCANLINE* pGetScanLine);
NTSTATUS APIENTRY BddDdiControlInterrupt(_In_ CONST HANDLE hAdapter, _In_ CONST DXGK_INTERRUPT_TYPE InterruptType, _In_ BOOLEAN EnableInterrupt);
NTSTATUS APIENTRY BddDdiSetPalette(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETPALETTE* pSetPalette);
NTSTATUS APIENTRY BddDdiCreateOverlay(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEOVERLAY* pCreateOverlay);
NTSTATUS APIENTRY BddDdiUpdateOverlay(_In_ CONST HANDLE hOverlay, _In_ CONST DXGKARG_UPDATEOVERLAY* pUpdateOverlay);
NTSTATUS APIENTRY BddDdiFlipOverlay(_In_ CONST HANDLE hOverlay, _In_ CONST DXGKARG_FLIPOVERLAY* pFlipOverlay);
NTSTATUS APIENTRY BddDdiDestroyOverlay(_In_ CONST HANDLE hOverlay);
NTSTATUS APIENTRY BddDdiAcquireSwizzlingRange(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_ACQUIRESWIZZLINGRANGE* pAcquireSwizzlingRange);
NTSTATUS APIENTRY BddDdiReleaseSwizzlingRange(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_RELEASESWIZZLINGRANGE* pReleaseSwizzlingRange);
NTSTATUS APIENTRY BddDdiStopCapture(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_STOPCAPTURE* pStopCapture);
NTSTATUS APIENTRY BddDdiSetDisplayPrivateDriverFormat(_In_ CONST HANDLE hAdapter, _In_ DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT* CONST pSetDisplayPrivateDriverFormat);
NTSTATUS BddDdiLinkDevice(_In_ CONST PDEVICE_OBJECT PhysicalDeviceObject, _In_ CONST PVOID MiniportDeviceContext, _Inout_ PLINKED_DEVICE LinkedDevice);
NTSTATUS APIENTRY BddDdiNotifyAcpiEvent(_In_ CONST PVOID MiniportDeviceContext, _In_ DXGK_EVENT_TYPE EventType, _In_ ULONG Event, _In_ PVOID Argument, _Out_ PULONG AcpiFlags);

BOOLEAN
IsEdidHeaderValid(_In_reads_bytes_(EDID_V1_BLOCK_SIZE) const BYTE* pEdid);

BOOLEAN
IsEdidChecksumValid(_In_reads_bytes_(EDID_V1_BLOCK_SIZE) const BYTE* pEdid);

//
// Memory handling
//

enum class BDD_POOL_TYPE
{
    Paged,
    NonPaged
};

// Defaulting the value of PoolType means that any call to new Foo()
// will raise a compiler error for being ambiguous. This is to help keep
// any calls to allocate memory from accidentally NOT going through
// these functions.
void* __cdecl operator new(size_t Size, BDD_POOL_TYPE PoolType = BDD_POOL_TYPE::Paged);
void* __cdecl operator new[](size_t Size, BDD_POOL_TYPE PoolType = BDD_POOL_TYPE::Paged);
void  __cdecl operator delete(void* pObject, BDD_POOL_TYPE PoolType);
void  __cdecl operator delete[](void* pObject, BDD_POOL_TYPE PoolType);
void  __cdecl operator delete(void* pObject);
void  __cdecl operator delete(void* pObject, size_t s);
void  __cdecl operator delete[](void* pObject);

// Pool tag of everything that comes from new
#define BDDTAG 'DDBS'

#endif // _BDD_HXX_


