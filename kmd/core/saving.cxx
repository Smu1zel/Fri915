/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    saving.cxx

Abstract:

    Power saving of laptops while the display is on. A thread turns it on after everything
    that turned it off, and follows the picture and the battery. It only runs on chips that can
    save something, and it sleeps until the user wants that.

Environment:

    Kernel mode only

--*/

#include "BDD.hxx"

// From ntpoapi.h, which does not go together with ntddk.h here
struct SYSTEM_BATTERY_STATE
{
    BOOLEAN AcOnLine, BatteryPresent, Charging, Discharging, Spare[3];
    UCHAR   Tag;
    ULONG   MaxCapacity, RemainingCapacity, Rate, EstimatedTime, DefaultAlert1, DefaultAlert2;
};
C_ASSERT(sizeof(SYSTEM_BATTERY_STATE) == 32);

#pragma code_seg("PAGE")

#define SAVING_BATTERY_MS 2000

static BOOLEAN IsOnBattery(VOID)
{
    PAGED_CODE();

    // Microsoft does not say whether Vista exports this. The driver would not load without it.
    typedef NTSTATUS (NTAPI *POWER_INFORMATION)(POWER_INFORMATION_LEVEL, PVOID, ULONG, PVOID, ULONG);
    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, L"ZwPowerInformation");
    const POWER_INFORMATION PowerInformation = (POWER_INFORMATION)MmGetSystemRoutineAddress(&Name);
    if (PowerInformation == NULL) return FALSE;

    SYSTEM_BATTERY_STATE State;
    RtlZeroMemory(&State, sizeof(State));
    return NT_SUCCESS(PowerInformation(SystemBatteryState, NULL, 0, &State, sizeof(State))) && State.BatteryPresent && !State.AcOnLine;
}

VOID BASIC_DISPLAY_DRIVER::LoadSavingSettings(VOID)
{
    PAGED_CODE();

    const ULONG Value = ReadSetting(L"PowerSaving"); // See SaveDisplay
    m_HwDevice.Saving.Features = Value & IntelHwSavingCan(&m_HwDevice);
    m_HwDevice.Saving.Dimming = min(Value >> 8 & 0xFF, 2);
}

VOID BASIC_DISPLAY_DRIVER::SavingThreadStart(_In_ PVOID Context)
{
    PAGED_CODE();

    ((BASIC_DISPLAY_DRIVER*)Context)->SavingThread();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID BASIC_DISPLAY_DRIVER::StartSavingThread(VOID)
{
    PAGED_CODE();

    if (m_SavingThread != NULL || !IntelHwSavingCan(&m_HwDevice)) return;
    m_SavingStop = FALSE;
    KeSetEvent(&m_SavingEvent, IO_NO_INCREMENT, FALSE);
    HANDLE Thread;
    OBJECT_ATTRIBUTES Attributes;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    const NTSTATUS Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, SavingThreadStart, this);
    if (NT_SUCCESS(Status))
    {
        ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, &m_SavingThread, NULL); // Cannot fail
        ZwClose(Thread);
    }
    else IGFX_LOG_WARN("No thread for power saving: 0x%08X", Status);
}

VOID BASIC_DISPLAY_DRIVER::StopSavingThread(VOID)
{
    PAGED_CODE();

    if (m_SavingThread == NULL) return;
    m_SavingStop = TRUE;
    KeSetEvent(&m_SavingEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(m_SavingThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(m_SavingThread);
    m_SavingThread = NULL;
}

VOID BASIC_DISPLAY_DRIVER::SavingThread(VOID)
{
    PAGED_CODE();

    ULONG Wait = 0, Age = SAVING_BATTERY_MS;
    BOOLEAN Battery = FALSE;
    for (;;)
    {
        LARGE_INTEGER Interval;
        Interval.QuadPart = -10000LL * Wait;
        KeWaitForSingleObject(&m_SavingEvent, Executive, KernelMode, FALSE, Wait ? &Interval : NULL);
        if (m_SavingStop) return;
        Age += Wait;
        if ((m_HwDevice.Saving.Features & IGFX_SAVE_DIMMING) && (Age >= SAVING_BATTERY_MS || !Wait))
        {
            Battery = IsOnBattery();
            Age = 0;
        }
        LockDisplay();
        Wait = IntelHwSavePower(&m_HwDevice, Battery);
        UnlockDisplay();
    }
}
