/******************************Module*Header*******************************\
* Module Name: bdd.cxx
*
* Basic Display Driver functions implementation
*
*
* Copyright (c) 2010 Microsoft Corporation
\**************************************************************************/


#include "BDD.hxx"
#include "igfx_shared.h"
#include <acpiioct.h>

#ifndef ACPI_METHOD_OUTPUT_BQC
#define ACPI_METHOD_OUTPUT_BQC ((ULONG)'CQB_')
#endif

#pragma code_seg("PAGE")


BASIC_DISPLAY_DRIVER::BASIC_DISPLAY_DRIVER(_In_ DEVICE_OBJECT* pPhysicalDeviceObject) : m_pPhysicalDevice(pPhysicalDeviceObject),
                                                                                        m_MonitorPowerState(PowerDeviceD0),
                                                                                        m_AdapterPowerState(PowerDeviceD0)
{
    PAGED_CODE();
    *((UINT*)&m_Flags) = 0;
    m_Flags._LastFlag = TRUE;
    RtlZeroMemory(&m_DxgkInterface, sizeof(m_DxgkInterface));
    RtlZeroMemory(&m_StartInfo, sizeof(m_StartInfo));
    RtlZeroMemory(m_CurrentModes, sizeof(m_CurrentModes));
    RtlZeroMemory(&m_DeviceInfo, sizeof(m_DeviceInfo));
    RtlZeroMemory(&m_HwDevice, sizeof(m_HwDevice));
    RtlZeroMemory(m_Monitors, sizeof(m_Monitors));
    m_Overlay = NULL;
    m_LastCompletedFence = 0;
    m_VSyncEnabled = FALSE;
    m_MonitorThread = NULL;
    m_MonitorStop = FALSE;
    m_PanelAcpiUid = 0;
    m_AcpiBrightnessProbed = FALSE;
    m_UseAcpiBrightness = FALSE;
    RtlZeroMemory(&m_AcpiBrightness, sizeof(m_AcpiBrightness));
    m_AcpiLevel = 0;
    KeInitializeEvent(&m_MonitorEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&m_ReplugEvent, SynchronizationEvent, FALSE);
    m_Replug = 0;
    KeInitializeMutex(&m_DisplayMutex, 0);
    m_SavingThread = NULL;
    m_SavingStop = FALSE;
    KeInitializeEvent(&m_SavingEvent, SynchronizationEvent, FALSE);
    ExInitializeFastMutex(&m_DesktopMutex);
    RtlZeroMemory(m_Desktops, sizeof(m_Desktops));
    RtlZeroMemory(m_DesktopLeft, sizeof(m_DesktopLeft));


#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    for (UINT i=0;i<MAX_VIEWS;i++)
    {
        m_HardwareBlt[i].Initialize(this,i);
    }
#endif
}

BASIC_DISPLAY_DRIVER::~BASIC_DISPLAY_DRIVER()
{
    PAGED_CODE();


    CleanUp();
}


NTSTATUS BASIC_DISPLAY_DRIVER::StartDevice(_In_  DXGK_START_INFO*   pDxgkStartInfo,
                                           _In_  DXGKRNL_INTERFACE* pDxgkInterface,
                                           _Out_ ULONG*             pNumberOfViews,
                                           _Out_ ULONG*             pNumberOfChildren)
{
    PAGED_CODE();

    BDD_ASSERT(pDxgkStartInfo != NULL);
    BDD_ASSERT(pDxgkInterface != NULL);
    BDD_ASSERT(pNumberOfViews != NULL);
    BDD_ASSERT(pNumberOfChildren != NULL);

    RtlCopyMemory(&m_StartInfo, pDxgkStartInfo, sizeof(m_StartInfo));
    RtlCopyMemory(&m_DxgkInterface, pDxgkInterface, sizeof(m_DxgkInterface));
    RtlZeroMemory(m_CurrentModes, sizeof(m_CurrentModes));
    for (ULONG i = 0; i < MAX_VIEWS; ++i) m_CurrentModes[i].DispInfo.TargetId = D3DDDI_ID_UNINITIALIZED;

    // Get device information from OS.
    NTSTATUS Status = m_DxgkInterface.DxgkCbGetDeviceInformation(m_DxgkInterface.DeviceHandle, &m_DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ASSERTION1("DxgkCbGetDeviceInformation failed with status 0x%I64x",
                           Status);
        return Status;
    }

    // Initialize generation-agnostic Intel hardware backend (maps MMIO/GTT, logs initial state)
    Status = IntelHwInitialize(&m_HwDevice, &m_DxgkInterface, &m_DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    LoadTvSettings();
    LoadSavingSettings();

    m_PanelAcpiUid = 0;
    m_AcpiBrightnessProbed = FALSE;
    m_UseAcpiBrightness = FALSE;
    if (m_HwDevice.Panel)
    {
        ProbePanelAcpiUid();
        TakeOverAcpiDisplay();
    }

    // Ignore return value, since it's not the end of the world if we failed to write these values to the registry
    RegisterHWInfo();

    IntelHwDumpState(&m_HwDevice);

    // Read before choosing the initial mode. Missing EDID keeps the fallback table. The monitors
    // may have changed since an earlier start.
    ReadMonitors();
    // Initialize initial DispInfo from our preferred fallback mode + VidMm aperture window.
    // In Full WDDM 1.1 mode, VidMm allocates primary surfaces in Segment 1 (GTT Aperture)
    // and CommitVidPn / SetVidPnSourceAddress program Pipe A and Plane A directly.
    ULONG First = 0;
    while (First + 1 < ChildCount() && !m_Monitors[First].Connected) ++First;
    const INTEL_DISPLAY_TIMING* Pref = IntelHwPreferredMode(&m_Monitors[First].Modes);
    RtlZeroMemory(&(m_CurrentModes[0].DispInfo), sizeof(m_CurrentModes[0].DispInfo));
    m_CurrentModes[0].DispInfo.Width = Pref->HActive;
    m_CurrentModes[0].DispInfo.Height = Pref->VActive;
    m_CurrentModes[0].DispInfo.Pitch = Pref->Pitch;
    m_CurrentModes[0].DispInfo.ColorFormat = D3DDDIFMT_A8R8G8B8;
    m_CurrentModes[0].DispInfo.PhysicAddress.QuadPart = m_HwDevice.AperturePhys.QuadPart + m_HwDevice.VidMmApertureOffset;
    m_CurrentModes[0].DispInfo.TargetId = First;
    m_CurrentModes[0].DispInfo.AcpiId = m_HwDevice.Panel ? m_PanelAcpiUid : 0;

    m_Flags.DriverStarted = TRUE;
    StartMonitorThread();
    StartSavingThread();
    *pNumberOfViews = m_HwDevice.PipeCount;
    *pNumberOfChildren = ChildCount();

    IGFX_LOG_INFO("StartDevice OK (Full WDDM 1.1): Views=%lu, Children=%lu", *pNumberOfViews, *pNumberOfChildren);

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::StopDevice(VOID)
{
    PAGED_CODE();

    CleanUp();

    m_Flags.DriverStarted = FALSE;

    return STATUS_SUCCESS;
}

VOID BASIC_DISPLAY_DRIVER::CleanUp()
{
    PAGED_CODE();

    StopSavingThread();
    StopMonitorThread();

    for (UINT Source = 0; Source < MAX_VIEWS; ++Source)
    {
        if (m_CurrentModes[Source].FrameBuffer.Ptr)
        {
            UnmapFrameBuffer(m_CurrentModes[Source].FrameBuffer.Ptr, m_CurrentModes[Source].DispInfo.Height * m_CurrentModes[Source].DispInfo.Pitch);
            m_CurrentModes[Source].FrameBuffer.Ptr = NULL;
            m_CurrentModes[Source].Flags.FrameBufferIsActive = FALSE;
        }
    }

    IntelHwCleanup(&m_HwDevice);
}


NTSTATUS BASIC_DISPLAY_DRIVER::DispatchIoRequest(_In_  ULONG                 VidPnSourceId,
                                                 _In_  VIDEO_REQUEST_PACKET* pVideoRequestPacket)
{
    PAGED_CODE();

    BDD_ASSERT(pVideoRequestPacket != NULL);
    BDD_ASSERT(VidPnSourceId < MAX_VIEWS);

    return STATUS_NOT_IMPLEMENTED;
}

// Method of the panel in the ACPI name space, with one number for it if there is an argument. The
// signature matters: with any other one dxgkrnl keeps the argument to itself.
NTSTATUS BASIC_DISPLAY_DRIVER::EvalPanelAcpi(_In_ ULONG Method, _In_opt_ const ULONG* Argument,
                                             _Out_writes_bytes_opt_(OutSize) PVOID Out, _In_ ULONG OutSize)
{
    PAGED_CODE();

    if (!m_HwDevice.Panel || m_PanelAcpiUid == 0 || m_DxgkInterface.DxgkCbEvalAcpiMethod == NULL) return STATUS_NOT_SUPPORTED;

    ACPI_EVAL_INPUT_BUFFER_COMPLEX In;
    RtlZeroMemory(&In, sizeof(In));
    In.Signature = DXGK_ACPI_PASS_ARGS_TO_CHILDREN;
    In.MethodNameAsUlong = Method;
    if (Argument != NULL)
    {
        In.Size = sizeof(In.Argument[0]);
        In.ArgumentCount = 1;
        ACPI_METHOD_SET_ARGUMENT_INTEGER((&In.Argument[0]), *Argument);
    }
    if (Out != NULL) RtlZeroMemory(Out, OutSize);
    return m_DxgkInterface.DxgkCbEvalAcpiMethod(m_DxgkInterface.DeviceHandle, 0 /* ChildUid */, &In, sizeof(In),
                                                (PACPI_EVAL_OUTPUT_BUFFER)Out, OutSize);
}

// Windows finds the panel in the ACPI name space, and with it the brightness methods and keys, only
// if AcpiUid is exactly its _ADR. _DOD adds attributes above bit 15 which most firmware leaves out of
// _ADR: 0x10400 and 0x400 on the Toshiba NB255.
ULONG BASIC_DISPLAY_DRIVER::FindPanelAdr(_In_ ULONG DodId)
{
    PAGED_CODE();

    const ULONG Candidates[] = { DodId & 0xFFFFu, DodId };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Candidates); ++i)
    {
        ACPI_EVAL_INPUT_BUFFER_COMPLEX In;
        ACPI_EVAL_OUTPUT_BUFFER Out;
        RtlZeroMemory(&In, sizeof(In));
        RtlZeroMemory(&Out, sizeof(Out));
        In.Signature = DXGK_ACPI_USE_ACPI_UID; // The device with this _ADR, there are no children yet
        In.MethodNameAsUlong = ACPI_METHOD_OUTPUT_ADR;
        if (NT_SUCCESS(m_DxgkInterface.DxgkCbEvalAcpiMethod(
                m_DxgkInterface.DeviceHandle, Candidates[i], &In, sizeof(In), &Out, sizeof(Out))) &&
            Out.Signature == ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE && Out.Count >= 1 &&
            Out.Argument[0].Type == ACPI_METHOD_ARGUMENT_INTEGER && Out.Argument[0].Argument == Candidates[i])
        {
            return Candidates[i];
        }
    }
    return Candidates[0]; // As in Microsoft's example
}

VOID BASIC_DISPLAY_DRIVER::ProbePanelAcpiUid(VOID)
{
    PAGED_CODE();

    if (m_DxgkInterface.DxgkCbEvalAcpiMethod == NULL) return;

    ACPI_EVAL_INPUT_BUFFER_COMPLEX In;
    RtlZeroMemory(&In, sizeof(In));
    In.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE;
    In.MethodNameAsUlong = ACPI_METHOD_DISPLAY_DOD;

    const ULONG OutSize = 1024;
    PACPI_EVAL_OUTPUT_BUFFER Out = (PACPI_EVAL_OUTPUT_BUFFER)ExAllocatePoolWithTag(PagedPool, OutSize, 'caGI');
    if (Out == NULL) return;
    RtlZeroMemory(Out, OutSize);

    const NTSTATUS Status = m_DxgkInterface.DxgkCbEvalAcpiMethod(
        m_DxgkInterface.DeviceHandle, DISPLAY_ADAPTER_HW_ID, &In, sizeof(In), Out, OutSize);
    if (!NT_SUCCESS(Status) || Out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE)
    {
        IGFX_LOG_INFO("ACPI _DOD failed: 0x%08X", Status);
        ExFreePoolWithTag(Out, 'caGI');
        return;
    }

    ULONG BestUid = 0;
    ULONG BestPrio = 0;
    PACPI_METHOD_ARGUMENT Arg = Out->Argument;
    for (ULONG i = 0; i < Out->Count; ++i)
    {
        if (Arg->Type == ACPI_METHOD_ARGUMENT_INTEGER)
        {
            const ULONG Id = Arg->Argument;
            IGFX_LOG_INFO("ACPI _DOD[%lu] = 0x%08X", i, Id);
            ULONG Prio = 0;
            if ((Id & 0x80000F00u) == 0x80000400u) Prio = 3;      // ACPI 3.0+ internal flat panel
            else if ((Id & 0x0F00u) == 0x0400u) Prio = 2;         // Standard Intel/OEM LVDS ID
            else if ((Id & 0xFFFFu) == 0x0110u) Prio = 1;         // Legacy Intel LFP ID
            if (Prio > BestPrio)
            {
                BestPrio = Prio;
                BestUid = Id;
            }
        }
        Arg = ACPI_METHOD_NEXT_ARGUMENT(Arg);
    }
    ExFreePoolWithTag(Out, 'caGI');

    m_PanelAcpiUid = BestUid ? FindPanelAdr(BestUid) : 0;
    IGFX_LOG_INFO("ACPI panel: _DOD=0x%08X, _ADR=0x%08X", BestUid, m_PanelAcpiUid);
}

// Without this the firmware may switch the outputs by itself when the display key is pressed, behind
// the back of the driver, and change the brightness by itself.
VOID BASIC_DISPLAY_DRIVER::TakeOverAcpiDisplay(VOID)
{
    PAGED_CODE();

    if (m_DxgkInterface.DxgkCbEvalAcpiMethod == NULL) return;

    ACPI_EVAL_INPUT_BUFFER_COMPLEX In;
    RtlZeroMemory(&In, sizeof(In));
    In.Signature = ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE;
    In.MethodNameAsUlong = ACPI_METHOD_DISPLAY_DOS;
    In.Size = sizeof(In.Argument[0]);
    In.ArgumentCount = 1;
    ACPI_METHOD_SET_ARGUMENT_INTEGER((&In.Argument[0]), ACPI_ARG_ENABLE_SWITCH_EVENT | ACPI_ARG_DISABLE_AUTO_LCD_BRIGHTNESS);
    // No output buffer: the method returns nothing, which dxgkrnl reports as an error if there is one
    const NTSTATUS Status = m_DxgkInterface.DxgkCbEvalAcpiMethod(
        m_DxgkInterface.DeviceHandle, DISPLAY_ADAPTER_HW_ID, &In, sizeof(In), NULL, 0);
    IGFX_LOG_INFO("ACPI _DOS -> 0x%08X", Status);
}

BOOLEAN BASIC_DISPLAY_DRIVER::EvalAcpiBqc(_Out_ PUCHAR Level)
{
    PAGED_CODE();

    ACPI_EVAL_OUTPUT_BUFFER Out;
    const NTSTATUS Status = EvalPanelAcpi(ACPI_METHOD_OUTPUT_BQC, NULL, &Out, sizeof(Out));
    if (!NT_SUCCESS(Status) || Out.Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE || Out.Count < 1 ||
        Out.Argument[0].Type != ACPI_METHOD_ARGUMENT_INTEGER || Out.Argument[0].Argument > 100)
    {
        return FALSE;
    }

    *Level = (UCHAR)Out.Argument[0].Argument;
    return TRUE;
}

VOID BASIC_DISPLAY_DRIVER::ProbeAcpiBrightness(VOID)
{
    PAGED_CODE();

    if (m_AcpiBrightnessProbed) return;

    const ULONG MaxValues = 256;
    const ULONG OutSize = sizeof(ACPI_EVAL_OUTPUT_BUFFER) + MaxValues * sizeof(ACPI_METHOD_ARGUMENT);
    PACPI_EVAL_OUTPUT_BUFFER Out = (PACPI_EVAL_OUTPUT_BUFFER)ExAllocatePoolWithTag(
        PagedPool, OutSize + MaxValues * sizeof(ULONG), 'cbGI');
    if (Out == NULL) return;
    ULONG* const Values = (ULONG*)((UCHAR*)Out + OutSize);

    const NTSTATUS Status = EvalPanelAcpi(ACPI_METHOD_OUTPUT_BCL, NULL, Out, OutSize);
    // Windows does not know the panel until it has asked for the children, so ask again later then.
    m_AcpiBrightnessProbed = Status != STATUS_NO_SUCH_DEVICE;

    ULONG Count = 0;
    if (NT_SUCCESS(Status) && Out->Signature == ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE)
    {
        PACPI_METHOD_ARGUMENT Arg = Out->Argument;
        for (ULONG i = 0; i < Out->Count && Count < MaxValues; ++i)
        {
            if (Arg->Type == ACPI_METHOD_ARGUMENT_INTEGER) Values[Count++] = Arg->Argument;
            Arg = ACPI_METHOD_NEXT_ARGUMENT(Arg);
        }
    }
    m_UseAcpiBrightness = AcpiBrightnessParse(Values, Count, &m_AcpiBrightness);
    ExFreePoolWithTag(Out, 'cbGI');
    if (!m_UseAcpiBrightness)
    {
        IGFX_LOG_INFO("ACPI _BCL unavailable (status=0x%08X, count=%lu); using native PWM", Status, Count);
        return;
    }

    m_HwDevice.BacklightUnsure = TRUE; // Until SetBrightness sees more
    m_AcpiLevel = m_AcpiBrightness.Ac;
    const BOOLEAN Known = EvalAcpiBqc(&m_AcpiLevel);
    IGFX_LOG_INFO("ACPI _BCL: %u levels, %u to %u (AC=%u, DC=%u, _BQC=%d)", m_AcpiBrightness.Count,
                  m_AcpiBrightness.Levels[0], m_AcpiBrightness.Levels[m_AcpiBrightness.Count - 1],
                  m_AcpiBrightness.Ac, m_AcpiBrightness.Dc, Known ? (int)m_AcpiLevel : -1);
}

NTSTATUS BASIC_DISPLAY_DRIVER::QueryInterface(_In_ PQUERY_INTERFACE QueryInterface)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(QueryInterface);

    ProbeAcpiBrightness();
    if (!m_UseAcpiBrightness && !IntelHwHasBacklight(&m_HwDevice)) return STATUS_NOT_SUPPORTED;
    IGFX_LOG_INFO("QueryInterface(BRIGHTNESS) OK (%s, AcpiUid=0x%08X, BLC_CTL=%08X)",
                  m_UseAcpiBrightness ? "ACPI" : "PWM", m_PanelAcpiUid, m_HwDevice.BacklightCtl);
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::GetPossibleBrightness(_In_ ULONG BufferSize, _Out_ PUCHAR LevelCount,
                                                     _Out_writes_bytes_to_(BufferSize, *LevelCount) PUCHAR BrightnessLevels)
{
    PAGED_CODE();

    if (LevelCount == NULL || BrightnessLevels == NULL) return STATUS_INVALID_PARAMETER;
    ProbeAcpiBrightness();

    if (m_UseAcpiBrightness)
    {
        if (BufferSize < m_AcpiBrightness.Count + 2u) return STATUS_BUFFER_TOO_SMALL;
        BrightnessLevels[0] = AcpiBrightnessToPercent(&m_AcpiBrightness, m_AcpiBrightness.Ac);
        BrightnessLevels[1] = AcpiBrightnessToPercent(&m_AcpiBrightness, m_AcpiBrightness.Dc);
        for (ULONG i = 0; i < m_AcpiBrightness.Count; ++i)
        {
            BrightnessLevels[i + 2] = AcpiBrightnessToPercent(&m_AcpiBrightness, m_AcpiBrightness.Levels[i]);
        }
        *LevelCount = (UCHAR)(m_AcpiBrightness.Count + 2);
        return STATUS_SUCCESS;
    }

    if (!IntelHwHasBacklight(&m_HwDevice)) return STATUS_NOT_SUPPORTED;
    if (BufferSize < 103) return STATUS_BUFFER_TOO_SMALL;

    BrightnessLevels[0] = 100; // AC default
    BrightnessLevels[1] = 50;  // DC default
    for (ULONG i = 0; i <= 100; ++i)
    {
        BrightnessLevels[i + 2] = (UCHAR)i;
    }
    *LevelCount = 103;
    return STATUS_SUCCESS;
}

// The display lock is only for the registers. dxgkrnl takes a lock of its own for ACPI methods, and
// it may call the driver while it holds that one.
NTSTATUS BASIC_DISPLAY_DRIVER::GetBrightness(_Out_ PUCHAR Brightness)
{
    PAGED_CODE();

    if (Brightness == NULL) return STATUS_INVALID_PARAMETER;
    ProbeAcpiBrightness();

    if (m_UseAcpiBrightness)
    {
        (VOID)EvalAcpiBqc(&m_AcpiLevel);
        *Brightness = AcpiBrightnessToPercent(&m_AcpiBrightness, m_AcpiLevel);
        return STATUS_SUCCESS;
    }

    LockDisplay();
    const NTSTATUS Status = IntelHwGetBrightness(&m_HwDevice, Brightness);
    UnlockDisplay();
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetBrightness(_In_ UCHAR Brightness)
{
    PAGED_CODE();

    if (Brightness > 100) return STATUS_INVALID_PARAMETER;
    ProbeAcpiBrightness();

    if (m_UseAcpiBrightness)
    {
        const ULONG Level = AcpiBrightnessFromPercent(&m_AcpiBrightness, Brightness);
        LockDisplay();
        const ULONG Before = IntelHwBacklightMark(&m_HwDevice);
        UnlockDisplay();
        // No output buffer, as for _DOS
        const NTSTATUS AcpiStatus = EvalPanelAcpi(ACPI_METHOD_OUTPUT_BCM, &Level, NULL, 0);
        IGFX_LOG_INFO("ACPI _BCM(%u%% -> %lu) -> 0x%08X", Brightness, Level, AcpiStatus);
        if (NT_SUCCESS(AcpiStatus)) m_AcpiLevel = (UCHAR)Level;
        if (m_HwDevice.BacklightUnsure)
        {
            // If that went through the chip, dimming can change it as well.
            LockDisplay();
            if (IntelHwBacklightMark(&m_HwDevice) != Before) m_HwDevice.BacklightUnsure = FALSE;
            UnlockDisplay();
        }
        return AcpiStatus;
    }

    LockDisplay();
    const NTSTATUS Status = IntelHwSetBrightness(&m_HwDevice, Brightness);
    UnlockDisplay();
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetPowerState(_In_  ULONG              HardwareUid,
                                             _In_  DEVICE_POWER_STATE DevicePowerState,
                                             _In_  POWER_ACTION       ActionType)
{
    PAGED_CODE();

    BDD_ASSERT((HardwareUid < MAX_CHILDREN) || (HardwareUid == DISPLAY_ADAPTER_HW_ID));

    if (HardwareUid == DISPLAY_ADAPTER_HW_ID)
    {
        IGFX_LOG_INFO("SetPowerState(adapter, D%u, action %u)", DevicePowerState - PowerDeviceD0, ActionType);
        // Windows shows the progress of hibernation on a screen that is still on.
        IntelHwSetPower(&m_HwDevice, DevicePowerState == PowerDeviceD0, ActionType != PowerActionSleep);
        if (DevicePowerState == PowerDeviceD0)
        {

            // When returning from D3 the device visibility defined to be off for all targets
            if (m_AdapterPowerState == PowerDeviceD3)
            {
                DXGKARG_SETVIDPNSOURCEVISIBILITY Visibility;
                Visibility.VidPnSourceId = D3DDDI_ID_ALL;
                Visibility.Visible = FALSE;
                SetVidPnSourceVisibility(&Visibility);
            }
        }

        // Somebody may have changed the monitor during sleep.
        if (DevicePowerState == PowerDeviceD0) KeSetEvent(&m_MonitorEvent, IO_NO_INCREMENT, FALSE);

        // Store new adapter power state
        m_AdapterPowerState = DevicePowerState;
        return STATUS_SUCCESS;
    }
    else
    {
        IGFX_LOG_INFO("SetPowerState(monitor %u, D%u, action %u)", HardwareUid, DevicePowerState - PowerDeviceD0, ActionType);
        if (HardwareUid >= ChildCount()) return STATUS_INVALID_PARAMETER;
        IntelHwSetOutput(&m_HwDevice, m_HwDevice.MonitorPorts[HardwareUid], DevicePowerState == PowerDeviceD0);
        return STATUS_SUCCESS;
    }
}

// Windows asks for this once. It is the cable that was there when the driver started.
D3DKMDT_VIDEO_OUTPUT_TECHNOLOGY BASIC_DISPLAY_DRIVER::TvTechnology(VOID) const
{
    PAGED_CODE();
    return m_HwDevice.TvCable == INTEL_TV_COMPOSITE ? D3DKMDT_VOT_COMPOSITE_VIDEO
         : m_HwDevice.TvCable == INTEL_TV_COMPONENT ? D3DKMDT_VOT_COMPONENT_VIDEO : D3DKMDT_VOT_SVIDEO;
}

NTSTATUS BASIC_DISPLAY_DRIVER::QueryChildRelations(_Out_writes_bytes_(ChildRelationsSize) DXGK_CHILD_DESCRIPTOR* pChildRelations,
                                                   _In_                             ULONG                  ChildRelationsSize)
{
    PAGED_CODE();

    BDD_ASSERT(pChildRelations != NULL);

    // The last DXGK_CHILD_DESCRIPTOR in the array of pChildRelations must remain zeroed out, so we subtract this from the count
    ULONG ChildRelationsCount = (ChildRelationsSize / sizeof(DXGK_CHILD_DESCRIPTOR)) - 1;
    BDD_ASSERT(ChildRelationsCount <= MAX_CHILDREN);

    for (UINT ChildIndex = 0; ChildIndex < min(ChildRelationsCount, ChildCount()); ++ChildIndex)
    {
        const ULONG Port = m_HwDevice.MonitorPorts[ChildIndex];
        pChildRelations[ChildIndex].ChildDeviceType = TypeVideoOutput;
        pChildRelations[ChildIndex].ChildCapabilities.HpdAwareness =
            Port == INTEL_PORT_PANEL ? HpdAwarenessAlwaysConnected : HpdAwarenessInterruptible;
        pChildRelations[ChildIndex].ChildCapabilities.Type.VideoOutput.InterfaceTechnology =
            Port == INTEL_PORT_PANEL ? D3DKMDT_VOT_INTERNAL : Port == INTEL_PORT_DVI ? D3DKMDT_VOT_DVI : Port == INTEL_PORT_TV ? TvTechnology() : D3DKMDT_VOT_HD15;
        pChildRelations[ChildIndex].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
        pChildRelations[ChildIndex].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
        pChildRelations[ChildIndex].AcpiUid = Port == INTEL_PORT_PANEL ? m_PanelAcpiUid : 0;
        pChildRelations[ChildIndex].ChildUid = ChildIndex;
        IGFX_LOG_INFO("Child %u: %s", ChildIndex, Port == INTEL_PORT_PANEL ? "internal panel" : Port == INTEL_PORT_DVI ? "DVI" : Port == INTEL_PORT_TV ? "TV" : "VGA");
    }
    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::QueryChildStatus(_Inout_ DXGK_CHILD_STATUS* pChildStatus,
                                                _In_    BOOLEAN            NonDestructiveOnly)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(NonDestructiveOnly);
    BDD_ASSERT(pChildStatus != NULL);
    BDD_ASSERT(pChildStatus->ChildUid < MAX_CHILDREN);

    switch (pChildStatus->Type)
    {
        case StatusConnection:
        {
            // See monitor.cxx
            pChildStatus->HotPlug.Connected = IsDriverActive() && pChildStatus->ChildUid < ChildCount() &&
                                              m_Monitors[pChildStatus->ChildUid].Connected;
            IGFX_LOG_INFO("QueryChildStatus(ChildUid=%u, StatusConnection) -> Connected=%u",
                          pChildStatus->ChildUid, pChildStatus->HotPlug.Connected);
            return STATUS_SUCCESS;
        }

        case StatusRotation:
        {
            // D3DKMDT_MOA_NONE was reported, so this should never be called
            BDD_LOG_ERROR0("Child status being queried for StatusRotation even though D3DKMDT_MOA_NONE was reported");
            return STATUS_INVALID_PARAMETER;
        }

        default:
        {
            BDD_LOG_WARNING1("Unknown pChildStatus->Type (0x%I64x) requested.", pChildStatus->Type);
            return STATUS_NOT_SUPPORTED;
        }
    }
}

// EDID retrieval
NTSTATUS BASIC_DISPLAY_DRIVER::QueryDeviceDescriptor(_In_    ULONG                   ChildUid,
                                                     _Inout_ DXGK_DEVICE_DESCRIPTOR* pDeviceDescriptor)
{
    PAGED_CODE();

    BDD_ASSERT(pDeviceDescriptor != NULL);
    BDD_ASSERT(ChildUid < MAX_CHILDREN);

    if (ChildUid >= ChildCount() || !m_Monitors[ChildUid].HasEdid)
    {
        // Report no EDID if a valid one wasn't retrieved
        return STATUS_GRAPHICS_CHILD_DESCRIPTOR_NOT_SUPPORTED;
    }
    // The first block, and the extension that was read with it
    const IGFX_MONITOR* m = &m_Monitors[ChildUid];
    const ULONG Size = IntelHwHasExtension(m->Edid) ? INTEL_EDID_SIZE : EDID_V1_BLOCK_SIZE;
    if (pDeviceDescriptor->DescriptorOffset < Size)
    {
        RtlCopyMemory(pDeviceDescriptor->DescriptorBuffer,
                      m->Edid + pDeviceDescriptor->DescriptorOffset,
                      min(pDeviceDescriptor->DescriptorLength, Size - pDeviceDescriptor->DescriptorOffset));

        return STATUS_SUCCESS;
    }
    else
    {
        return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    }
}

NTSTATUS BASIC_DISPLAY_DRIVER::QueryAdapterInfo(_In_ CONST DXGKARG_QUERYADAPTERINFO* pQueryAdapterInfo)
{
    PAGED_CODE();

    BDD_ASSERT(pQueryAdapterInfo != NULL);

    switch (pQueryAdapterInfo->Type)
    {
        case DXGKQAITYPE_DRIVERCAPS:
        {
            // In Vista the structure ends before WDDMVersion.
            const UINT CapsSize = g_IsVista ? FIELD_OFFSET(DXGK_DRIVERCAPS, WDDMVersion) : sizeof(DXGK_DRIVERCAPS);
            if (pQueryAdapterInfo->OutputDataSize < CapsSize)
            {
                BDD_LOG_ERROR2("pQueryAdapterInfo->OutputDataSize (0x%I64x) is smaller than DXGK_DRIVERCAPS (0x%I64x)", pQueryAdapterInfo->OutputDataSize, CapsSize);
                return STATUS_BUFFER_TOO_SMALL;
            }

            DXGK_DRIVERCAPS* pDriverCaps = (DXGK_DRIVERCAPS*)pQueryAdapterInfo->pOutputData;
            RtlZeroMemory(pDriverCaps, CapsSize);

            pDriverCaps->HighestAcceptableAddress.QuadPart = IntelHighestAddress(&m_HwDevice);
            pDriverCaps->MaxAllocationListSlotId = IGFX_EXEC_MAX_RELOCS;
            pDriverCaps->ApertureSegmentCommitLimit = m_HwDevice.VidMmApertureSize;
            // Windows draws larger pointers itself.
            if (m_HwDevice.Pipes[0].CursorCpuBase != NULL)
            {
                pDriverCaps->MaxPointerWidth = INTEL_POINTER_SIDE;
                pDriverCaps->MaxPointerHeight = INTEL_POINTER_SIDE;
                pDriverCaps->PointerCaps.Monochrome = 1;
                pDriverCaps->PointerCaps.Color = 1;
                pDriverCaps->PointerCaps.MaskedColor = 1;
            }
            pDriverCaps->InterruptMessageNumber = 0;
            pDriverCaps->NumberOfSwizzlingRanges = 0;
            pDriverCaps->MaxOverlays = m_HwDevice.OverlayPage != NULL ? 1 : 0;
            pDriverCaps->GammaRampCaps.Value = 0;
            pDriverCaps->GammaRampCaps.Gamma_Rgb256x3x16 = 1;
            pDriverCaps->PresentationCaps.NoScreenToScreenBlt = 1;
            pDriverCaps->PresentationCaps.NoOverlapScreenBlt = 1;
            // GDI hardware acceleration, which is what makes this a WDDM 1.1 driver.
            // The 3D pipeline cannot sample the surface it draws to. The blitter can.
            // Vista draws GDI with the CPU, and these bits are reserved there.
            if (!g_IsVista)
            {
                pDriverCaps->PresentationCaps.SupportKernelModeCommandBuffer = 1;
                pDriverCaps->PresentationCaps.SupportAllBltRops = 1;
                pDriverCaps->PresentationCaps.NoSameBitmapAlphaBlend = 1;
                pDriverCaps->PresentationCaps.NoSameBitmapStretchBlt = 1;
                pDriverCaps->PresentationCaps.NoSameBitmapTransparentBlt = 1;
                pDriverCaps->PresentationCaps.NoSameBitmapOverlappedAlphaBlend = 1;
                pDriverCaps->PresentationCaps.NoSameBitmapOverlappedStretchBlt = 1;
                pDriverCaps->PresentationCaps.AlignmentShift = 6;        // 64-byte pitches
                pDriverCaps->PresentationCaps.MaxTextureWidthShift = 0;  // 2048 texels
                pDriverCaps->PresentationCaps.MaxTextureHeightShift = 0;
            }
            pDriverCaps->MaxQueuedFlipOnVSync = 1;
            pDriverCaps->FlipCaps.FlipOnVSyncMmIo = 1;
            pDriverCaps->FlipCaps.FlipImmediateMmIo = 1;
            pDriverCaps->SchedulingCaps.MultiEngineAware = 1;
            pDriverCaps->SchedulingCaps.VSyncPowerSaveAware = !g_IsVistaFirst; // Windows turns the interrupt off on a still screen
            pDriverCaps->MemoryManagementCaps.OutOfOrderLock = 0;
            pDriverCaps->MemoryManagementCaps.DedicatedPagingEngine = 0;
            pDriverCaps->MemoryManagementCaps.PagingEngineCanSwizzle = 0;
            pDriverCaps->MemoryManagementCaps.PagingNode = 0;
            pDriverCaps->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
            if (!g_IsVista) pDriverCaps->WDDMVersion = DXGKDDI_WDDMv1;

            IGFX_LOG_INFO("QueryAdapterInfo(DRIVERCAPS) OK: OutputDataSize=%u, DXGK_DRIVERCAPS=%u",
                          pQueryAdapterInfo->OutputDataSize, CapsSize);

            return STATUS_SUCCESS;
        }

        case DXGKQAITYPE_QUERYSEGMENT:
        {
            if (pQueryAdapterInfo->OutputDataSize < sizeof(DXGK_QUERYSEGMENTOUT))
            {
                return STATUS_BUFFER_TOO_SMALL;
            }

            // Segment 1 is where everything lives. Segment 2 is the memory that the BIOS keeps for
            // graphics. No allocation goes there, but programs learn from it how much there is.
            // The Settings app of Windows 10 sees no graphics card without dedicated memory.
            // Vista has no use for it.
            const UINT Segments = m_HwDevice.StolenSize && !g_IsVista ? 2 : 1;
            DXGK_QUERYSEGMENTOUT* pOut = (DXGK_QUERYSEGMENTOUT*)pQueryAdapterInfo->pOutputData;
            if (pOut->pSegmentDescriptor == NULL)
            {
                pOut->NbSegment = Segments;
                pOut->PagingBufferSegmentId = 1;
                pOut->PagingBufferSize = 64 * 1024;
                pOut->PagingBufferPrivateDataSize = 64;
                return STATUS_SUCCESS;
            }

            if (pOut->NbSegment < Segments)
            {
                return STATUS_BUFFER_TOO_SMALL;
            }

            RtlZeroMemory(&pOut->pSegmentDescriptor[0], Segments * sizeof(DXGK_SEGMENTDESCRIPTOR));
            pOut->pSegmentDescriptor[0].BaseAddress.QuadPart = 0;
            pOut->pSegmentDescriptor[0].CpuTranslatedAddress.QuadPart =
                m_HwDevice.AperturePhys.QuadPart + m_HwDevice.VidMmApertureOffset;
            pOut->pSegmentDescriptor[0].Size = m_HwDevice.VidMmApertureSize;
            pOut->pSegmentDescriptor[0].NbOfBanks = 0;
            pOut->pSegmentDescriptor[0].pBankRangeTable = NULL;
            pOut->pSegmentDescriptor[0].CommitLimit = m_HwDevice.VidMmApertureSize;
            pOut->pSegmentDescriptor[0].Flags.Value = 0;
            pOut->pSegmentDescriptor[0].Flags.Aperture = 1;
            pOut->pSegmentDescriptor[0].Flags.CpuVisible = 1;
            pOut->pSegmentDescriptor[0].Flags.CacheCoherent = 1; // Page by page, see MAP_APERTURE_SEGMENT

            if (Segments > 1)
            {
                pOut->pSegmentDescriptor[1].BaseAddress.QuadPart = m_HwDevice.StolenBase;
                pOut->pSegmentDescriptor[1].Size = m_HwDevice.StolenSize;
                pOut->pSegmentDescriptor[1].CommitLimit = m_HwDevice.StolenSize;
            }

            pOut->NbSegment = Segments;
            pOut->PagingBufferSegmentId = 1;
            pOut->PagingBufferSize = 64 * 1024;
            pOut->PagingBufferPrivateDataSize = 64;

            IGFX_LOG_INFO("QueryAdapterInfo(QUERYSEGMENT) OK: Seg1 Aperture Phys=0x%08I64X Size=%u MB",
                          pOut->pSegmentDescriptor[0].CpuTranslatedAddress.QuadPart,
                          (UINT)(pOut->pSegmentDescriptor[0].Size / (1024 * 1024)));

            return STATUS_SUCCESS;
        }

        case DXGKQAITYPE_UMDRIVERPRIVATE:
        {
            if (pQueryAdapterInfo->OutputDataSize < IGFX_ADAPTER_INFO_MIN_SIZE)
            {
                return STATUS_BUFFER_TOO_SMALL;
            }

            IGFX_ADAPTER_INFO* Info = (IGFX_ADAPTER_INFO*)pQueryAdapterInfo->pOutputData;
            Info->VendorId = m_HwDevice.VendorId;
            Info->DeviceId = m_HwDevice.DeviceId;
            Info->RevisionId = m_HwDevice.RevisionId;
            Info->Generation = (m_HwDevice.ChipInfo != NULL) ? (UINT32)m_HwDevice.ChipInfo->Generation : 0;
            Info->ApertureSize = m_HwDevice.VidMmApertureSize;
            if (pQueryAdapterInfo->OutputDataSize >= sizeof(IGFX_ADAPTER_INFO))
                Info->Features = (IntelHasUnfencedTiles(&m_HwDevice) ? IGFX_FEATURE_TILES | IGFX_FEATURE_PICTURES : 0) |
                                 (IntelHasVideo(&m_HwDevice) ? IGFX_FEATURE_VIDEO : 0) |
                                 (m_HwDevice.OverlayPage != NULL ? IGFX_FEATURE_OVERLAY : 0) |
                                 (m_HwDevice.Fixed ? IGFX_FEATURE_SCALED : 0);
            if (pQueryAdapterInfo->OutputDataSize >= sizeof(IGFX_ADAPTER_STATS))
            {
                IGFX_ADAPTER_STATS* Stats = (IGFX_ADAPTER_STATS*)Info;
                Stats->Copies = m_HwDevice.Copies;
                Stats->Waits = m_HwDevice.RingHolds;
            }
            return STATUS_SUCCESS;
        }

#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
        case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:
        {
            DXGK_DISPLAY_DRIVERCAPS_EXTENSION* pDriverDisplayCaps;

            if (pQueryAdapterInfo->OutputDataSize < sizeof(*pDriverDisplayCaps))
            {
                BDD_LOG_ERROR2("pQueryAdapterInfo->OutputDataSize (0x%I64x) is smaller than sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION) (0x%I64x)",
                               pQueryAdapterInfo->OutputDataSize,
                               sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION));

                return STATUS_INVALID_PARAMETER;
            }

            pDriverDisplayCaps = (DXGK_DISPLAY_DRIVERCAPS_EXTENSION*)pQueryAdapterInfo->pOutputData;

            // Reset all caps values
            RtlZeroMemory(pDriverDisplayCaps, pQueryAdapterInfo->OutputDataSize);

            // We claim to support virtual display mode.
            pDriverDisplayCaps->VirtualModeSupport = 1;

            return STATUS_SUCCESS;
        }
#endif

        default:
        {
            // BDD does not need to support any other adapter information types
            BDD_LOG_WARNING1("Unknown QueryAdapterInfo Type (0x%I64x) requested", pQueryAdapterInfo->Type);
            return STATUS_NOT_SUPPORTED;
        }
    }
}


NTSTATUS BASIC_DISPLAY_DRIVER::CheckHardware()
{
    PAGED_CODE();

    NTSTATUS Status;
    ULONG VendorID;
    ULONG DeviceID;

// TODO: If developing a driver for PCI based hardware, then use the second method to retrieve Vendor/Device IDs.
// If developing for non-PCI based hardware (i.e. ACPI based hardware), use the first method to retrieve the IDs.
#if 1 // ACPI-based device

    // Get the Vendor & Device IDs on non-PCI system
    ACPI_EVAL_INPUT_BUFFER_COMPLEX AcpiInputBuffer = {0};
    AcpiInputBuffer.Signature = ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE;
    AcpiInputBuffer.MethodNameAsUlong = ACPI_METHOD_HARDWARE_ID;
    AcpiInputBuffer.Size = 0;
    AcpiInputBuffer.ArgumentCount = 0;

    BYTE OutputBuffer[sizeof(ACPI_EVAL_OUTPUT_BUFFER) + 0x10];
    RtlZeroMemory(OutputBuffer, sizeof(OutputBuffer));
    ACPI_EVAL_OUTPUT_BUFFER* pAcpiOutputBuffer = reinterpret_cast<ACPI_EVAL_OUTPUT_BUFFER*>(&OutputBuffer);

    Status = m_DxgkInterface.DxgkCbEvalAcpiMethod(m_DxgkInterface.DeviceHandle,
                                                  DISPLAY_ADAPTER_HW_ID,
                                                  &AcpiInputBuffer,
                                                  sizeof(AcpiInputBuffer),
                                                  pAcpiOutputBuffer,
                                                  sizeof(OutputBuffer));
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("DxgkCbReadDeviceSpace failed to get hardware IDs with status 0x%I64x", Status);
        return Status;
    }

    VendorID = ((ULONG*)(pAcpiOutputBuffer->Argument[0].Data))[0];
    DeviceID = ((ULONG*)(pAcpiOutputBuffer->Argument[0].Data))[1];

#else // PCI-based device

    // Get the Vendor & Device IDs on PCI system
    PCI_COMMON_HEADER Header = {0};
    ULONG BytesRead;

    Status = m_DxgkInterface.DxgkCbReadDeviceSpace(m_DxgkInterface.DeviceHandle,
                                                   DXGK_WHICHSPACE_CONFIG,
                                                   &Header,
                                                   0,
                                                   sizeof(Header),
                                                   &BytesRead);

    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("DxgkCbReadDeviceSpace failed with status 0x%I64x", Status);
        return Status;
    }

    VendorID = Header.VendorID;
    DeviceID = Header.DeviceID;

#endif

    // TODO: Replace 0x1414 with your Vendor ID
    if (VendorID == 0x1414)
    {
        switch (DeviceID)
        {
            // TODO: Replace the case statements below with the Device IDs supported by this driver
            case 0x0000:
            case 0xFFFF: return STATUS_SUCCESS;
        }
    }

    return STATUS_GRAPHICS_DRIVER_MISMATCH;
}

// Windows calls this at any time, also while another call changes the mode.
NTSTATUS BASIC_DISPLAY_DRIVER::SetPointerPosition(_In_ CONST DXGKARG_SETPOINTERPOSITION* pSetPointerPosition)
{
    PAGED_CODE();

    BDD_ASSERT(pSetPointerPosition != NULL);
    BDD_ASSERT(pSetPointerPosition->VidPnSourceId < MAX_VIEWS);

    return IntelHwSetPointerPosition(&m_HwDevice, pSetPointerPosition->VidPnSourceId, pSetPointerPosition->X,
                                     pSetPointerPosition->Y, pSetPointerPosition->Flags.Visible != 0);
}

NTSTATUS BASIC_DISPLAY_DRIVER::SetPointerShape(_In_ CONST DXGKARG_SETPOINTERSHAPE* pSetPointerShape)
{
    PAGED_CODE();

    BDD_ASSERT(pSetPointerShape != NULL);
    BDD_ASSERT(pSetPointerShape->VidPnSourceId < MAX_VIEWS);

    return IntelHwSetPointerShape(&m_HwDevice, pSetPointerShape->VidPnSourceId, pSetPointerShape);
}
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
NTSTATUS BASIC_DISPLAY_DRIVER::PresentDisplayOnly(_In_ CONST DXGKARG_PRESENT_DISPLAYONLY* pPresentDisplayOnly)
{
    PAGED_CODE();

    BDD_ASSERT(pPresentDisplayOnly != NULL);
    BDD_ASSERT(pPresentDisplayOnly->VidPnSourceId < MAX_VIEWS);

    if (pPresentDisplayOnly->BytesPerPixel < MIN_BYTES_PER_PIXEL_REPORTED)
    {
        // Only >=32bpp modes are reported, therefore this Present should never pass anything less than 4 bytes per pixel
        BDD_LOG_ERROR1("pPresentDisplayOnly->BytesPerPixel is 0x%I64x, which is lower than the allowed.", pPresentDisplayOnly->BytesPerPixel);
        return STATUS_INVALID_PARAMETER;
    }

    // If it is in monitor off state or source is not supposed to be visible, don't present anything to the screen
    if ((m_MonitorPowerState > PowerDeviceD0) ||
        (m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].Flags.SourceNotVisible))
    {
        return STATUS_SUCCESS;
    }

    // Present is only valid if the target is actively connected to this source
    if (m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].Flags.FrameBufferIsActive)
    {

        // If actual pixels are coming through, will need to completely zero out physical address next time in BlackOutScreen
        m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].ZeroedOutStart.QuadPart = 0;
        m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].ZeroedOutEnd.QuadPart = 0;


        D3DKMDT_VIDPN_PRESENT_PATH_ROTATION RotationNeededByFb = pPresentDisplayOnly->Flags.Rotate ?
                                                                 m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].Rotation :
                                                                 D3DKMDT_VPPR_IDENTITY;
            BYTE* pDst = (BYTE*)m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].FrameBuffer.Ptr;
            UINT DstBitPerPixel = BPPFromPixelFormat(m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].DispInfo.ColorFormat);
            if (m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].Scaling == D3DKMDT_VPPS_CENTERED)
            {
                UINT CenterShift = (m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].DispInfo.Height -
                    m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].SrcModeHeight)*m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].DispInfo.Pitch;
                CenterShift += (m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].DispInfo.Width -
                    m_CurrentModes[pPresentDisplayOnly->VidPnSourceId].SrcModeWidth)*DstBitPerPixel/8;
                pDst += (int)CenterShift/2;
            }
            return m_HardwareBlt[pPresentDisplayOnly->VidPnSourceId].ExecutePresentDisplayOnly(pDst,
                                                                    DstBitPerPixel,
                                                                    (BYTE*)pPresentDisplayOnly->pSource,
                                                                    pPresentDisplayOnly->BytesPerPixel,
                                                                    pPresentDisplayOnly->Pitch,
                                                                    pPresentDisplayOnly->NumMoves,
                                                                    pPresentDisplayOnly->pMoves,
                                                                    pPresentDisplayOnly->NumDirtyRects,
                                                                    pPresentDisplayOnly->pDirtyRect,
                                                                    RotationNeededByFb);
    }

    return STATUS_SUCCESS;
}

NTSTATUS BASIC_DISPLAY_DRIVER::StopDeviceAndReleasePostDisplayOwnership(_In_  D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                                                                        _Out_ DXGK_DISPLAY_INFORMATION*      pDisplayInfo)
{
    PAGED_CODE();

    BDD_ASSERT(TargetId < MAX_CHILDREN);


    D3DDDI_VIDEO_PRESENT_SOURCE_ID SourceId = FindSourceForTarget(TargetId, TRUE);

    // In case BDD is the next driver to run, the monitor should not be off, since
    // this could cause the BIOS to hang when the EDID is retrieved on Start.
    if (m_MonitorPowerState > PowerDeviceD0)
    {
        SetPowerState(TargetId, PowerDeviceD0, PowerActionNone);
    }

    // The driver has to black out the display and ensure it is visible when releasing ownership
    BlackOutScreen(SourceId);

    *pDisplayInfo = m_CurrentModes[SourceId].DispInfo;

    return StopDevice();
}
#endif

NTSTATUS BASIC_DISPLAY_DRIVER::QueryVidPnHWCapability(_Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY* pVidPnHWCaps)
{
    PAGED_CODE();

    BDD_ASSERT(pVidPnHWCaps != NULL);
    BDD_ASSERT(pVidPnHWCaps->SourceId < MAX_VIEWS);
    BDD_ASSERT(pVidPnHWCaps->TargetId < MAX_CHILDREN);

    pVidPnHWCaps->VidPnHWCaps.DriverRotation             = 0; // The picture is shown as it is
    pVidPnHWCaps->VidPnHWCaps.DriverScaling              = 0; // BDD does not support scaling
    pVidPnHWCaps->VidPnHWCaps.DriverCloning              = 0; // The outputs show the same picture without help
    pVidPnHWCaps->VidPnHWCaps.DriverColorConvert         = 1; // BDD does color conversions in software
    pVidPnHWCaps->VidPnHWCaps.DriverLinkedAdapaterOutput = 0; // BDD does not support linked adapters
    pVidPnHWCaps->VidPnHWCaps.DriverRemoteDisplay        = 0; // BDD does not support remote displays

    return STATUS_SUCCESS;
}

// Only if it has this type and size. FALSE and zeros otherwise.
BOOLEAN BASIC_DISPLAY_DRIVER::ReadValue(_In_ PCWSTR Name, _In_ ULONG Type, _Out_writes_bytes_(Size) VOID* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    RtlZeroMemory(Data, Size);
    HANDLE Key;
    if (!NT_SUCCESS(IoOpenDeviceRegistryKey(m_pPhysicalDevice, PLUGPLAY_REGKEY_DRIVER, KEY_QUERY_VALUE, &Key))) return FALSE;
    UNICODE_STRING ValueName;
    RtlInitUnicodeString(&ValueName, Name);
    DECLSPEC_ALIGN(8) UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + max(sizeof(IGFX_MONITOR_SETTINGS), sizeof(IGFX_COLOR_SETTINGS))];
    KEY_VALUE_PARTIAL_INFORMATION* Info = (KEY_VALUE_PARTIAL_INFORMATION*)Buffer;
    ULONG Length = 0;
    const BOOLEAN Found = NT_SUCCESS(ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length)) &&
                          Info->Type == Type && Info->DataLength == Size;
    if (Found) RtlCopyMemory(Data, Info->Data, Size);
    ZwClose(Key);
    return Found;
}

ULONG BASIC_DISPLAY_DRIVER::ReadSetting(_In_ PCWSTR Name)
{
    PAGED_CODE();

    ULONG Value;
    ReadValue(Name, REG_DWORD, &Value, sizeof(Value));
    return Value;
}

// Some screens show only one mode well, and some of them do not say which. The user can name it.
VOID BASIC_DISPLAY_DRIVER::FixTiming(_In_reads_opt_(128) const UCHAR* Edid)
{
    PAGED_CODE();

    const ULONG Width = ReadSetting(L"FixedWidth"), Height = ReadSetting(L"FixedHeight");
    if (!Width || !Height || m_HwDevice.Panel) return;
    INTEL_DISPLAY_TIMING Own;
    const INTEL_DISPLAY_TIMING* Timing = IntelHwFindStandardTiming(Width, Height);
    if (Edid != NULL && IntelHwParseEdid(Edid, &Own) && Own.HActive == Width && Own.VActive == Height) Timing = &Own;
    const NTSTATUS Status = Timing ? IntelHwFixTiming(&m_HwDevice, Timing) : STATUS_NOT_FOUND;
    IGFX_LOG_INFO("Fixed timing %lux%lu: status=0x%08X", Width, Height, Status);
}

static BOOLEAN IsEdidGood(_In_ const INTEL_MONITOR* Monitor)
{
    PAGED_CODE();
    return Monitor->HasEdid && IsEdidHeaderValid(Monitor->Edid) && IsEdidChecksumValid(Monitor->Edid);
}

// This monitor is there now. With the display locked.
VOID BASIC_DISPLAY_DRIVER::TakeMonitor(_In_ ULONG Child, _In_ const INTEL_MONITOR* Now)
{
    PAGED_CODE();

    IGFX_MONITOR* m = &m_Monitors[Child];
    m->HasEdid = IsEdidGood(Now);
    if (m->HasEdid) RtlCopyMemory(m->Edid, Now->Edid, sizeof(m->Edid));
    m->Bus = m->HasEdid ? Now->Bus : 0;
    m->Cable = Now->Cable;
    LoadSettings(Child);
    MakeModes(Child);
}

NTSTATUS BASIC_DISPLAY_DRIVER::SendToMonitor(_In_ ULONG Child, _In_ ULONG Address, _In_reads_bytes_(Size) const VOID* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    if ((Address & ~1u) != INTEL_DDC_CI) return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    if (Data == NULL || Size == 0 || Size > 64) return STATUS_INVALID_PARAMETER;
    LockDisplay();
    const NTSTATUS Status = Child < ChildCount() && m_Monitors[Child].Connected ?
        IntelHwDdcWrite(&m_HwDevice, m_Monitors[Child].Bus, (const UCHAR*)Data, Size) : STATUS_GRAPHICS_MONITOR_NOT_CONNECTED;
    UnlockDisplay();
    IGFX_LOG_INFO("DDC/CI: %lu bytes to monitor %lu: 0x%08X", Size, Child, Status);
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::ReceiveFromMonitor(_In_ ULONG Child, _In_ ULONG Address, _In_ ULONG Flags, _Out_writes_bytes_(Size) VOID* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    if ((Address & ~1u) != INTEL_DDC_CI) return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    if (Data == NULL || Size == 0 || Flags > DXGKMDT_I2C_DEVICE_TRANSMITS_DATA_LENGTH) return STATUS_INVALID_PARAMETER;
    LockDisplay();
    const NTSTATUS Status = Child < ChildCount() && m_Monitors[Child].Connected ?
        IntelHwDdcRead(&m_HwDevice, m_Monitors[Child].Bus, Flags == DXGKMDT_I2C_DEVICE_TRANSMITS_DATA_LENGTH, (UCHAR*)Data, Size) :
        STATUS_GRAPHICS_MONITOR_NOT_CONNECTED;
    UnlockDisplay();
    IGFX_LOG_INFO("DDC/CI: up to %lu bytes from monitor %lu: 0x%08X", Size, Child, Status);
    return Status;
}

VOID BASIC_DISPLAY_DRIVER::ReadMonitors(VOID)
{
    PAGED_CODE();

    INTEL_MONITOR Now[INTEL_MAX_MONITORS];
    IntelHwFindMonitors(&m_HwDevice, Now);
    const UCHAR* Edid = NULL;
    for (ULONG i = 0; i < ChildCount() && !Edid; ++i)
        if (IsEdidGood(&Now[i])) Edid = Now[i].Edid;
    FixTiming(Edid);
    if (m_HwDevice.Fixed) IntelHwFindMonitors(&m_HwDevice, Now); // There is only one now

    // Some screens have no EDID, and not every chip can tell whether they are there. So a machine
    // with one output always has a monitor, and if there is none at all it is at the last one, VGA.
    BOOLEAN Any = FALSE;
    for (ULONG i = 0; i < ChildCount(); ++i)
    {
        TakeMonitor(i, &Now[i]);
        m_Monitors[i].Connected = Now[i].Connected;
        Any = Any || Now[i].Connected;
    }
    if (!Any) m_Monitors[ChildCount() - 1].Connected = TRUE;
    for (ULONG i = 0; i < ChildCount(); ++i)
        IGFX_LOG_INFO("Monitor %lu: connected=%u EDID=%u", i, m_Monitors[i].Connected, m_Monitors[i].HasEdid);
}

VOID BASIC_DISPLAY_DRIVER::BlackOutScreen(D3DDDI_VIDEO_PRESENT_SOURCE_ID SourceId)
{
    PAGED_CODE();


    UINT ScreenHeight = m_CurrentModes[SourceId].DispInfo.Height;
    UINT ScreenPitch = m_CurrentModes[SourceId].DispInfo.Pitch;

    PHYSICAL_ADDRESS NewPhysAddrStart = m_CurrentModes[SourceId].DispInfo.PhysicAddress;
    PHYSICAL_ADDRESS NewPhysAddrEnd;
    NewPhysAddrEnd.QuadPart = NewPhysAddrStart.QuadPart + (ScreenHeight * ScreenPitch);

    if (m_CurrentModes[SourceId].Flags.FrameBufferIsActive &&
        (m_CurrentModes[SourceId].FrameBuffer.Ptr != NULL))
    {
        BYTE* MappedAddr = reinterpret_cast<BYTE*>(m_CurrentModes[SourceId].FrameBuffer.Ptr);

        // Zero any memory at the start that hasn't been zeroed recently
        if (NewPhysAddrStart.QuadPart < m_CurrentModes[SourceId].ZeroedOutStart.QuadPart)
        {
            if (NewPhysAddrEnd.QuadPart < m_CurrentModes[SourceId].ZeroedOutStart.QuadPart)
            {
                // No overlap
                RtlZeroMemory(MappedAddr, ScreenHeight * ScreenPitch);
            }
            else
            {
                RtlZeroMemory(MappedAddr, (UINT)(m_CurrentModes[SourceId].ZeroedOutStart.QuadPart - NewPhysAddrStart.QuadPart));
            }
        }

        // Zero any memory at the end that hasn't been zeroed recently
        if (NewPhysAddrEnd.QuadPart > m_CurrentModes[SourceId].ZeroedOutEnd.QuadPart)
        {
            if (NewPhysAddrStart.QuadPart > m_CurrentModes[SourceId].ZeroedOutEnd.QuadPart)
            {
                // No overlap
                // NOTE: When actual pixels were the most recent thing drawn, ZeroedOutStart & ZeroedOutEnd will both be 0
                // and this is the path that will be used to black out the current screen.
                RtlZeroMemory(MappedAddr, ScreenHeight * ScreenPitch);
            }
            else
            {
                RtlZeroMemory(MappedAddr, (UINT)(NewPhysAddrEnd.QuadPart - m_CurrentModes[SourceId].ZeroedOutEnd.QuadPart));
            }
        }
    }

    m_CurrentModes[SourceId].ZeroedOutStart.QuadPart = NewPhysAddrStart.QuadPart;
    m_CurrentModes[SourceId].ZeroedOutEnd.QuadPart = NewPhysAddrEnd.QuadPart;

}

NTSTATUS BASIC_DISPLAY_DRIVER::WriteHWInfoStr(_In_ HANDLE DevInstRegKeyHandle, _In_ PCWSTR pszwValueName, _In_ PCSTR pszValue)
{
    PAGED_CODE();

    NTSTATUS Status;
    ANSI_STRING AnsiStrValue;
    UNICODE_STRING UnicodeStrValue;
    UNICODE_STRING UnicodeStrValueName;

    // ZwSetValueKey wants the ValueName as a UNICODE_STRING
    RtlInitUnicodeString(&UnicodeStrValueName, pszwValueName);

    // REG_SZ is for WCHARs, there is no equivalent for CHARs
    // Use the ansi/unicode conversion functions to get from PSTR to PWSTR
    RtlInitAnsiString(&AnsiStrValue, pszValue);
    Status = RtlAnsiStringToUnicodeString(&UnicodeStrValue, &AnsiStrValue, TRUE);
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("RtlAnsiStringToUnicodeString failed with Status: 0x%I64x", Status);
        return Status;
    }

    // Write the value to the registry
    Status = ZwSetValueKey(DevInstRegKeyHandle,
                           &UnicodeStrValueName,
                           0,
                           REG_SZ,
                           UnicodeStrValue.Buffer,
                           UnicodeStrValue.MaximumLength);

    // Free the earlier allocated unicode string
    RtlFreeUnicodeString(&UnicodeStrValue);

    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("ZwSetValueKey failed with Status: 0x%I64x", Status);
    }

    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::RegisterHWInfo()
{
    PAGED_CODE();

    NTSTATUS Status;

    // Shown by dxdiag and the display control panel.
    PCSTR StrHWInfoChipType = m_HwDevice.ChipInfo->Name;
    PCSTR StrHWInfoDacType = "Internal";
    PCSTR StrHWInfoAdapterString = m_HwDevice.ChipInfo->Name;
    PCSTR StrHWInfoBiosString = "Intel Video BIOS";

    HANDLE DevInstRegKeyHandle;
    Status = IoOpenDeviceRegistryKey(m_pPhysicalDevice, PLUGPLAY_REGKEY_DRIVER, KEY_SET_VALUE, &DevInstRegKeyHandle);
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR2("IoOpenDeviceRegistryKey failed for PDO: 0x%I64x, Status: 0x%I64x", m_pPhysicalDevice, Status);
        return Status;
    }

    Status = WriteHWInfoStr(DevInstRegKeyHandle, L"HardwareInformation.ChipType", StrHWInfoChipType);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(DevInstRegKeyHandle);
        return Status;
    }

    Status = WriteHWInfoStr(DevInstRegKeyHandle, L"HardwareInformation.DacType", StrHWInfoDacType);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(DevInstRegKeyHandle);
        return Status;
    }

    Status = WriteHWInfoStr(DevInstRegKeyHandle, L"HardwareInformation.AdapterString", StrHWInfoAdapterString);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(DevInstRegKeyHandle);
        return Status;
    }

    Status = WriteHWInfoStr(DevInstRegKeyHandle, L"HardwareInformation.BiosString", StrHWInfoBiosString);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(DevInstRegKeyHandle);
        return Status;
    }

    // MemorySize is a ULONG, unlike the others which are all strings
    UNICODE_STRING ValueNameMemorySize;
    RtlInitUnicodeString(&ValueNameMemorySize, L"HardwareInformation.MemorySize");
    DWORD MemorySize = m_HwDevice.VidMmApertureSize;
    Status = ZwSetValueKey(DevInstRegKeyHandle,
                           &ValueNameMemorySize,
                           0,
                           REG_DWORD,
                           &MemorySize,
                           sizeof(MemorySize));
    if (!NT_SUCCESS(Status))
    {
        BDD_LOG_ERROR1("ZwSetValueKey for MemorySize failed with Status: 0x%I64x", Status);
        ZwClose(DevInstRegKeyHandle);
        return Status;
    }

    ZwClose(DevInstRegKeyHandle);
    return Status;
}

//
// Non-Paged Code
//
#pragma code_seg(push)
#pragma code_seg()
D3DDDI_VIDEO_PRESENT_SOURCE_ID BASIC_DISPLAY_DRIVER::FindSourceForTarget(D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId, BOOLEAN DefaultToZero)
{
    UNREFERENCED_PARAMETER(TargetId);
    BDD_ASSERT_CHK(TargetId < MAX_CHILDREN);

    for (UINT SourceId = 0; SourceId < MAX_VIEWS; ++SourceId)
    {
        if (m_CurrentModes[SourceId].FrameBuffer.Ptr != NULL)
        {
            return SourceId;
        }
    }

    return DefaultToZero ? 0 : D3DDDI_ID_UNINITIALIZED;
}

ULONG BASIC_DISPLAY_DRIVER::TargetsOf(_In_ ULONG SourceId) const
{
    if (m_HwDevice.PipeCount == 1) return 1;
    ULONG Targets = 0;
    for (ULONG i = 0; i < MAX_CHILDREN; ++i)
        if (m_HwDevice.Pipes[SourceId].Ports & m_HwDevice.MonitorPorts[i]) Targets |= 1u << i;
    return Targets;
}

VOID BASIC_DISPLAY_DRIVER::DpcRoutine(VOID)
{
    static ULONG s_DpcLogCount = 0;
    if ((s_DpcLogCount < 5) && m_HwDevice.RingInitialized)
    {
        s_DpcLogCount++;
        IGFX_LOG_INFO("DpcRoutine(#%lu): HW PRB0 IRQ count=%lu, CompletedFence=%u, HEAD=0x%X, TAIL=0x%X",
                      s_DpcLogCount,
                      m_HwDevice.IrqCount,
                      m_LastCompletedFence,
                      IntelRead32(&m_HwDevice, INTEL_REG_PRB0_HEAD),
                      IntelRead32(&m_HwDevice, INTEL_REG_PRB0_TAIL));
    }

#if DBG
    static ULONG s_LateFlips = 0;
    if (m_HwDevice.LateFlips >= s_LateFlips + (s_LateFlips ? 100 : 1))
    {
        s_LateFlips = m_HwDevice.LateFlips;
        IGFX_LOG_INFO("%lu flips came between a vertical blank and its interrupt", s_LateFlips);
    }
#endif

    if (m_HwDevice.Pipes[0].Flip.CopyWanted || m_HwDevice.Pipes[1].Flip.CopyWanted) IntelHwCopyPicture(&m_HwDevice);
    if (InterlockedExchange(&m_HwDevice.MonitorEvents, 0)) KeSetEvent(&m_MonitorEvent, IO_NO_INCREMENT, FALSE);

    m_DxgkInterface.DxgkCbNotifyDpc((HANDLE)m_DxgkInterface.DeviceHandle);
}

BOOLEAN BASIC_DISPLAY_DRIVER::InterruptRoutine(_In_  ULONG MessageNumber)
{
    UNREFERENCED_PARAMETER(MessageNumber);

    ULONG CompletedFence = 0;
    ULONG Events = 0;
    if (!IntelHwHandleInterrupt(&m_HwDevice, &Events, &CompletedFence))
    {
        return FALSE;
    }

    DXGKARGCB_NOTIFY_INTERRUPT_DATA NotifyData;
    if (Events & INTEL_HW_EVENT_FENCE)
    {
        m_LastCompletedFence = CompletedFence;
        RtlZeroMemory(&NotifyData, sizeof(NotifyData));
        NotifyData.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        NotifyData.DmaCompleted.SubmissionFenceId = CompletedFence;
        NotifyData.DmaCompleted.NodeOrdinal = 0;
        m_DxgkInterface.DxgkCbNotifyInterrupt(m_DxgkInterface.DeviceHandle, &NotifyData);
    }

    // Completions come first. VidSch resubmits anything after LastCompletedFenceId.
    if (Events & INTEL_HW_EVENT_PREEMPT)
    {
        RtlZeroMemory(&NotifyData, sizeof(NotifyData));
        NotifyData.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        NotifyData.DmaPreempted.PreemptionFenceId = m_HwDevice.ReportedPreempt;
        NotifyData.DmaPreempted.LastCompletedFenceId = CompletedFence;
        m_DxgkInterface.DxgkCbNotifyInterrupt(m_DxgkInterface.DeviceHandle, &NotifyData);
    }

    for (ULONG Source = 0; Source < m_HwDevice.PipeCount; ++Source)
    {
        if (!(Events & (Source ? INTEL_HW_EVENT_VSYNC2 : INTEL_HW_EVENT_VSYNC))) continue;
        const ULONG Targets = TargetsOf(Source);
        for (ULONG Target = 0; Target < MAX_CHILDREN; ++Target)
        {
            if (!(Targets & (1u << Target))) continue;
            // The address tells dxgkrnl which queued flip has reached the screen.
            RtlZeroMemory(&NotifyData, sizeof(NotifyData));
            NotifyData.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
            NotifyData.CrtcVsync.VidPnTargetId = Target;
            NotifyData.CrtcVsync.PhysicalAddress.QuadPart = m_HwDevice.Pipes[Source].Flip.Shown.Surface - m_HwDevice.VidMmApertureOffset;
            NotifyData.CrtcVsync.PhysicalAdapterMask = 1;
            m_DxgkInterface.DxgkCbNotifyInterrupt(m_DxgkInterface.DeviceHandle, &NotifyData);
        }
    }
    if (Events)
    {
        m_DxgkInterface.DxgkCbQueueDpc(m_DxgkInterface.DeviceHandle);
    }

    return TRUE;
}

// Windows is about to take the screen, for example to show a bug check.
VOID BASIC_DISPLAY_DRIVER::ResetDevice(VOID)
{
    IntelHwKillPointer(&m_HwDevice);
}

#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
// Must be Non-Paged, as it sets up the display for a bugcheck
NTSTATUS BASIC_DISPLAY_DRIVER::SystemDisplayEnable(_In_  D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                                                   _In_  PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS Flags,
                                                   _Out_ UINT* pWidth,
                                                   _Out_ UINT* pHeight,
                                                   _Out_ D3DDDIFORMAT* pColorFormat)
{
    UNREFERENCED_PARAMETER(Flags);

    m_SystemDisplaySourceId = D3DDDI_ID_UNINITIALIZED;

    BDD_ASSERT((TargetId < MAX_CHILDREN) || (TargetId == D3DDDI_ID_UNINITIALIZED));

    // Find the frame buffer for displaying the bugcheck, if it was successfully mapped
    if (TargetId == D3DDDI_ID_UNINITIALIZED)
    {
        for (UINT SourceIdx = 0; SourceIdx < MAX_VIEWS; ++SourceIdx)
        {
            if (m_CurrentModes[SourceIdx].FrameBuffer.Ptr != NULL)
            {
                m_SystemDisplaySourceId = SourceIdx;
                break;
            }
        }
    }
    else
    {
        m_SystemDisplaySourceId = FindSourceForTarget(TargetId, FALSE);
    }

    if (m_SystemDisplaySourceId == D3DDDI_ID_UNINITIALIZED)
    {
        {
            return STATUS_UNSUCCESSFUL;
        }
    }

    if ((m_CurrentModes[m_SystemDisplaySourceId].Rotation == D3DKMDT_VPPR_ROTATE90) ||
        (m_CurrentModes[m_SystemDisplaySourceId].Rotation == D3DKMDT_VPPR_ROTATE270))
    {
        *pHeight = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Width;
        *pWidth = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Height;
    }
    else
    {
        *pWidth = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Width;
        *pHeight = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Height;
    }

    *pColorFormat = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.ColorFormat;


    return STATUS_SUCCESS;
}

// Must be Non-Paged, as it is called to display the bugcheck screen
VOID BASIC_DISPLAY_DRIVER::SystemDisplayWrite(_In_reads_bytes_(SourceHeight * SourceStride) VOID* pSource,
                                              _In_ UINT SourceWidth,
                                              _In_ UINT SourceHeight,
                                              _In_ UINT SourceStride,
                                              _In_ INT PositionX,
                                              _In_ INT PositionY)
{

    // Rect will be Offset by PositionX/Y in the src to reset it back to 0
    RECT Rect;
    Rect.left = PositionX;
    Rect.top = PositionY;
    Rect.right =  Rect.left + SourceWidth;
    Rect.bottom = Rect.top + SourceHeight;

    // Set up destination blt info
    BLT_INFO DstBltInfo;
    DstBltInfo.pBits = m_CurrentModes[m_SystemDisplaySourceId].FrameBuffer.Ptr;
    DstBltInfo.Pitch = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Pitch;
    DstBltInfo.BitsPerPel = BPPFromPixelFormat(m_CurrentModes[m_SystemDisplaySourceId].DispInfo.ColorFormat);
    DstBltInfo.Offset.x = 0;
    DstBltInfo.Offset.y = 0;
    DstBltInfo.Rotation = m_CurrentModes[m_SystemDisplaySourceId].Rotation;
    DstBltInfo.Width = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Width;
    DstBltInfo.Height = m_CurrentModes[m_SystemDisplaySourceId].DispInfo.Height;

    // Set up source blt info
    BLT_INFO SrcBltInfo;
    SrcBltInfo.pBits = pSource;
    SrcBltInfo.Pitch = SourceStride;
    SrcBltInfo.BitsPerPel = 32;

    SrcBltInfo.Offset.x = -PositionX;
    SrcBltInfo.Offset.y = -PositionY;
    SrcBltInfo.Rotation = D3DKMDT_VPPR_IDENTITY;
    SrcBltInfo.Width = SourceWidth;
    SrcBltInfo.Height = SourceHeight;

    BltBits(&DstBltInfo,
            &SrcBltInfo,
            1, // NumRects
            &Rect);
}
#endif

#pragma code_seg(pop) // End Non-Paged Code

