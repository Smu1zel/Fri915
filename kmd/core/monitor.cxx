/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    monitor.cxx

Abstract:

    Monitors that come and go after the driver has started. A thread waits for the
    interrupt, or asks every few seconds on chips and encoders without one.

    With one output Windows always sees a connected monitor, because some screens
    have no EDID and nothing else tells whether they are there. With two it learns
    about each of them, but the last one stays. A different EDID is a new monitor:
    it is reported as unplugged and plugged in again, so that Windows asks for the
    EDID and the modes once more. For a TV, which has none, the cable takes its place.
    The same is done when the user changes the list of modes.

Environment:

    Kernel mode only

--*/

#include "BDD.hxx"

#pragma code_seg("PAGE")

#define MONITOR_POLL_SECONDS 10
#define MONITOR_SETTLE_MS    500 // The plug has several contacts
#define MONITOR_RETRIES      10  // Some report themselves before their EDID can be read
#define MONITOR_RETRY_MS     2000
#define MONITOR_GONE_MS      1500 // Windows takes the picture away, or keeps the last one
#define MONITOR_BACK_MS      3000
#define MONITOR_REPLUGS      3

static VOID MonitorSleep(_In_ ULONG Milliseconds)
{
    PAGED_CODE();

    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

// An extension that could not be read this time does not make it another monitor.
static BOOLEAN IsSameEdid(_In_reads_(INTEL_EDID_SIZE) const UCHAR* a, _In_reads_(INTEL_EDID_SIZE) const UCHAR* b)
{
    PAGED_CODE();

    if (RtlCompareMemory(a, b, EDID_V1_BLOCK_SIZE) != EDID_V1_BLOCK_SIZE) return FALSE;
    return !IntelHwHasExtension(a) || !IntelHwHasExtension(b) || RtlCompareMemory(a, b, INTEL_EDID_SIZE) == INTEL_EDID_SIZE;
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

    if (m_MonitorThread != NULL) return;
    m_MonitorStop = FALSE;
    m_Replug = 0;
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
    const BOOLEAN Watch = !m_HwDevice.Panel || ChildCount() > 1; // Nobody unplugs a panel
    PVOID Events[] = { &m_MonitorEvent, &m_ReplugEvent };
    for (;;)
    {
        LARGE_INTEGER Interval;
        Interval.QuadPart = Retries ? -10000LL * MONITOR_RETRY_MS : -10000000LL * MONITOR_POLL_SECONDS;
        const NTSTATUS Woken = KeWaitForMultipleObjects(RTL_NUMBER_OF(Events), Events, WaitAny, Executive, KernelMode, FALSE,
                                                        Poll || Retries ? &Interval : NULL, NULL);
        const BOOLEAN Told = Woken == STATUS_WAIT_0;
        if (m_MonitorStop) return;
        if (Woken == STATUS_WAIT_1)
        {
            const ULONG Replug = InterlockedExchange(&m_Replug, 0);
            for (ULONG i = 0; i < ChildCount(); ++i)
            {
                if (!(Replug & (1u << i)) || !m_Monitors[i].Connected) continue;
                ReplugMonitor(i);
            }
            continue;
        }
        if (!Watch) continue;
        if (Told)
        {
            MonitorSleep(MONITOR_SETTLE_MS);
            KeClearEvent(&m_MonitorEvent);
            if (m_MonitorStop) return;
        }

        ULONG Gone = 0, Came = 0;
        LockDisplay();
        if (m_HwDevice.Powered)
        {
            if (Told) Poll = !IntelHwWatchMonitors(&m_HwDevice);
            const ULONG Now = Poll || Retries ? IntelHwSeenMonitors(&m_HwDevice) : 0;
            if (Told || (Now & ~Seen) || (Poll && ChildCount() > 1 && Now != Seen))
                Retries = FindMonitors(FALSE, &Gone, &Came) ? 0 : MONITOR_RETRIES;
            else if (Retries)
            {
                --Retries;
                if (Now && FindMonitors(FALSE, &Gone, &Came))
                {
                    IGFX_LOG_INFO("Monitor read later, %lu tries left", Retries);
                    Retries = 0;
                }
            }
            Seen = Now;
        }
        UnlockDisplay();
        if (Gone & ~Came)
        {
            // A monitor that restarts is away for a moment only.
            MonitorSleep(MONITOR_SETTLE_MS);
            if (m_MonitorStop) return;
            LockDisplay();
            if (m_HwDevice.Powered) FindMonitors(TRUE, &Gone, &Came);
            else Gone = Came = 0;
            UnlockDisplay();
        }

        // First what is new, so that the picture always has a place to go
        for (ULONG i = 0; i < ChildCount(); ++i)
        {
            if (!(Came & (1u << i))) continue;
            if (Gone & (1u << i)) ReplugMonitor(i);
            else IndicateMonitor(i, TRUE);
        }
        for (ULONG i = 0; i < ChildCount(); ++i)
            if (Gone & ~Came & (1u << i)) IndicateMonitor(i, FALSE);
    }
}

// Compare with what Windows knows, one bit for each monitor. Both bits: it is a different one now.
// Until Sure is set the ones that are gone count as connected, and the caller asks again. FALSE if
// something is there but cannot be read, or nothing at all. With the display locked.
BOOLEAN BASIC_DISPLAY_DRIVER::FindMonitors(_In_ BOOLEAN Sure, _Out_ ULONG* Gone, _Out_ ULONG* Came)
{
    PAGED_CODE();

    // What came or was replaced in an unsure pass must still be told.
    const ULONG Before = Sure ? *Came : 0, Replaced = Sure ? *Gone & *Came : 0;
    *Gone = Replaced;
    *Came = Before;
    INTEL_MONITOR Now[INTEL_MAX_MONITORS];
    if (!IntelHwFindMonitors(&m_HwDevice, Now)) return FALSE;
    if (ChildCount() > 1 && !Now[0].Connected && !Now[1].Connected) return FALSE; // The last one stays
    BOOLEAN All = TRUE;
    for (ULONG i = 0; i < ChildCount(); ++i)
    {
        IGFX_MONITOR* m = &m_Monitors[i];
        const ULONG Bit = 1u << i;
        if (m_HwDevice.MonitorPorts[i] == INTEL_PORT_PANEL && m->Connected) continue; // Nobody takes it away
        if (!Now[i].Connected && ChildCount() > 1)
        {
            if (!m->Connected) continue;
            *Gone |= Bit;
            *Came &= ~Bit;
            if (Sure) m->Connected = FALSE;
            continue;
        }
        const BOOLEAN Good = Now[i].HasEdid && IsEdidHeaderValid(Now[i].Edid) && IsEdidChecksumValid(Now[i].Edid);
        if (!Good && !Now[i].Cable) All = FALSE;
        if (m->Connected && Now[i].Cable && Now[i].Cable == m->Cable) continue;
        // A monitor whose EDID cannot be read now is most likely the one that was there before.
        if (m->Connected && !Now[i].Cable && (!Good || (m->HasEdid && IsSameEdid(Now[i].Edid, m->Edid)))) continue;
        TakeMonitor(i, &Now[i]);
        if (m->Connected) *Gone |= Bit;
        *Came |= Bit;
        m->Connected = TRUE;
    }
    return All;
}

// Windows reads the modes of a monitor only when it arrives.
VOID BASIC_DISPLAY_DRIVER::IndicateNewModes(_In_ ULONG Children)
{
    PAGED_CODE();

    InterlockedOr(&m_Replug, Children);
    KeSetEvent(&m_ReplugEvent, IO_NO_INCREMENT, FALSE);
}

// FALSE if it takes too long
BOOLEAN BASIC_DISPLAY_DRIVER::WaitForPicture(_In_ ULONG Child, _In_ BOOLEAN Shown, _In_ ULONG Milliseconds)
{
    PAGED_CODE();

    for (ULONG Waited = 0; ; Waited += 50)
    {
        LockDisplay();
        const BOOLEAN Done = !m_HwDevice.Powered || (PipeOf(Child) != NULL) == (Shown != FALSE);
        UnlockDisplay();
        if (Done || m_MonitorStop) return TRUE;
        if (Waited >= Milliseconds) return FALSE;
        MonitorSleep(50);
    }
}

// Told both at once, Windows sometimes sees only that the monitor is gone and leaves it off.
VOID BASIC_DISPLAY_DRIVER::ReplugMonitor(_In_ ULONG Child)
{
    PAGED_CODE();

    LockDisplay();
    const BOOLEAN Shown = PipeOf(Child) != NULL;
    UnlockDisplay();
    for (ULONG Try = 1; ; ++Try)
    {
        IndicateMonitor(Child, FALSE);
        if (Shown) WaitForPicture(Child, FALSE, MONITOR_GONE_MS);
        if (Try > 1) MonitorSleep(MONITOR_SETTLE_MS);
        IndicateMonitor(Child, TRUE);
        if (!Shown || WaitForPicture(Child, TRUE, MONITOR_BACK_MS) || Try == MONITOR_REPLUGS) return;
        IGFX_LOG_WARN("Monitor %lu did not come back, try %lu", Child, Try);
    }
}

VOID BASIC_DISPLAY_DRIVER::IndicateMonitor(_In_ ULONG Child, _In_ BOOLEAN Connected)
{
    PAGED_CODE();

    DXGK_CHILD_STATUS Status;
    RtlZeroMemory(&Status, sizeof(Status));
    Status.Type = StatusConnection;
    Status.ChildUid = Child;
    Status.HotPlug.Connected = Connected;
    const NTSTATUS Result = m_DxgkInterface.DxgkCbIndicateChildStatus(m_DxgkInterface.DeviceHandle, &Status);
    IGFX_LOG_INFO("Monitor %lu, connected=%u: 0x%08X", Child, Connected, Result);
}
