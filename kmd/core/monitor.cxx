/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    monitor.cxx

Abstract:

    Monitors that come after the driver has started. A thread waits for the
    interrupt, or asks every few seconds on chips and encoders without one.

    Windows always sees a connected monitor, because some screens have no EDID and
    nothing else tells whether they are there. Only a different EDID counts as a
    new monitor: it is reported as unplugged and plugged in again, so that Windows
    asks for the EDID and the modes once more.

Environment:

    Kernel mode only

--*/

#include "BDD.hxx"

#pragma code_seg("PAGE")

#define MONITOR_POLL_SECONDS 10
#define MONITOR_SETTLE_MS    500 // The plug has several contacts
#define MONITOR_RETRIES      10  // Some report themselves before their EDID can be read
#define MONITOR_RETRY_MS     2000

static VOID MonitorSleep(_In_ ULONG Milliseconds)
{
    PAGED_CODE();

    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

VOID BASIC_DISPLAY_DRIVER::MonitorThreadStart(_In_ PVOID Context)
{
    PAGED_CODE();

    ((BASIC_DISPLAY_DRIVER*)Context)->MonitorThread();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID BASIC_DISPLAY_DRIVER::StartMonitorThread(VOID)
{
    PAGED_CODE();

    if (m_HwDevice.Panel || m_MonitorThread != NULL) return;
    m_MonitorStop = FALSE;
    KeSetEvent(&m_MonitorEvent, IO_NO_INCREMENT, FALSE); // It turns the interrupt on first
    HANDLE Thread;
    OBJECT_ATTRIBUTES Attributes;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, MonitorThreadStart, this);
    if (NT_SUCCESS(Status))
    {
        ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, &m_MonitorThread, NULL); // Cannot fail
        ZwClose(Thread);
    }
    else IGFX_LOG_WARN("No thread to look for monitors: 0x%08X", Status);
}

VOID BASIC_DISPLAY_DRIVER::StopMonitorThread(VOID)
{
    PAGED_CODE();

    if (m_MonitorThread == NULL) return;
    m_MonitorStop = TRUE;
    KeSetEvent(&m_MonitorEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(m_MonitorThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(m_MonitorThread);
    m_MonitorThread = NULL;
}

VOID BASIC_DISPLAY_DRIVER::MonitorThread(VOID)
{
    PAGED_CODE();

    ULONG Seen = 0, Retries = 0;
    BOOLEAN Poll = FALSE;
    for (;;)
    {
        LARGE_INTEGER Interval;
        Interval.QuadPart = Retries ? -10000LL * MONITOR_RETRY_MS : -10000000LL * MONITOR_POLL_SECONDS;
        const BOOLEAN Told = KeWaitForSingleObject(&m_MonitorEvent, Executive, KernelMode, FALSE,
                                                   Poll || Retries ? &Interval : NULL) == STATUS_SUCCESS;
        if (m_MonitorStop) return;
        if (Told)
        {
            MonitorSleep(MONITOR_SETTLE_MS);
            KeClearEvent(&m_MonitorEvent);
            if (m_MonitorStop) return;
        }

        LockDisplay();
        BOOLEAN New = FALSE;
        if (m_HwDevice.Powered)
        {
            if (Told) Poll = !IntelHwWatchMonitors(&m_HwDevice);
            const ULONG Now = Poll || Retries ? IntelHwSeenMonitors(&m_HwDevice) : 0;
            if (Told || (Now & ~Seen)) Retries = FindMonitor(&New) ? 0 : MONITOR_RETRIES;
            else if (Retries)
            {
                --Retries;
                if (Now && FindMonitor(&New))
                {
                    IGFX_LOG_INFO("Monitor read later, %lu tries left", Retries);
                    Retries = 0;
                }
            }
            Seen = Now;
        }
        UnlockDisplay();
        if (New) ReplugMonitor();
    }
}

// TRUE: a monitor has answered. New: the EDID and the mode list have changed. With the display locked.
BOOLEAN BASIC_DISPLAY_DRIVER::FindMonitor(_Out_ BOOLEAN* New)
{
    PAGED_CODE();

    *New = FALSE;
    UCHAR Edid[EDID_V1_BLOCK_SIZE];
    if (!IntelHwFindMonitor(&m_HwDevice, Edid) || !IsEdidHeaderValid(Edid) || !IsEdidChecksumValid(Edid)) return FALSE;
    if (m_Flags.EDID_Retrieved && RtlCompareMemory(Edid, m_EDIDs[0], sizeof(Edid)) == sizeof(Edid)) return TRUE;
    RtlCopyMemory(m_EDIDs[0], Edid, sizeof(Edid));
    m_Flags.EDID_Attempted = m_Flags.EDID_Retrieved = TRUE;
    m_Flags.EDID_ValidHeader = m_Flags.EDID_ValidChecksum = TRUE;
    IntelHwSetupModes(&m_HwDevice, m_EDIDs[0]);
    *New = TRUE;
    return TRUE;
}

VOID BASIC_DISPLAY_DRIVER::ReplugMonitor(VOID)
{
    PAGED_CODE();

    DXGK_CHILD_STATUS Status;
    RtlZeroMemory(&Status, sizeof(Status));
    Status.Type = StatusConnection;
    Status.ChildUid = 0;
    for (ULONG i = 0; i < 2; ++i)
    {
        Status.HotPlug.Connected = i == 1;
        const NTSTATUS Result = m_DxgkInterface.DxgkCbIndicateChildStatus(m_DxgkInterface.DeviceHandle, &Status);
        IGFX_LOG_INFO("New monitor, connected=%lu: 0x%08X", i, Result);
    }
}