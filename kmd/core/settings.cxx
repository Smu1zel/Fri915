/*++

Module Name:

    settings.cxx

Abstract:

    What fri915-panel.exe changes: the user's own modes and colors for each monitor, the picture on
    a TV, and power saving.
    Changes work at once but only until the driver starts again. A second command keeps them, so
    that a setting which leaves the screen black is gone after a restart. They are values
    in the registry key of the driver, one for each monitor.

Environment:

    Kernel mode only

--*/

#include "BDD.hxx"

extern "C" NTKERNELAPI BOOLEAN SeTokenIsAdmin(_In_ PACCESS_TOKEN Token); // In ntifs.h

#pragma code_seg("PAGE")

#define SETTINGS_TAG 'sFgI'

static BOOLEAN IsCallerAdmin(VOID)
{
    PAGED_CODE();

    SECURITY_SUBJECT_CONTEXT Subject;
    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);
    const BOOLEAN Admin = SeTokenIsAdmin(Subject.PrimaryToken) && (Subject.ClientToken == NULL || SeTokenIsAdmin(Subject.ClientToken));
    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);
    return Admin;
}

const INTEL_PIPE* BASIC_DISPLAY_DRIVER::PipeOf(_In_ ULONG Child) const
{
    PAGED_CODE();

    for (ULONG i = 0; i < m_HwDevice.PipeCount; ++i)
        if (m_HwDevice.Pipes[i].ModeSet && (m_HwDevice.Pipes[i].Ports & m_HwDevice.MonitorPorts[Child])) return &m_HwDevice.Pipes[i];
    return NULL;
}

// Another monitor at the same port has its own settings, if it says who it is.
VOID BASIC_DISPLAY_DRIVER::SettingsName(_In_ PCWSTR Kind, _In_ ULONG Child, _Out_writes_(40) PWSTR Name) const
{
    PAGED_CODE();

    ULONG Id[2] = {}; // Vendor, product and serial number
    if (m_Monitors[Child].HasEdid) RtlCopyMemory(Id, m_Monitors[Child].Edid + 8, sizeof(Id));
    RtlStringCchPrintfW(Name, 40, L"%s_%lu_%08lX%08lX", Kind, m_HwDevice.MonitorPorts[Child], Id[0], Id[1]);
}

VOID BASIC_DISPLAY_DRIVER::LoadSettings(_In_ ULONG Child)
{
    PAGED_CODE();

    WCHAR Name[40];
    SettingsName(L"Display", Child, Name);
    // Up to 8.14.1.68 the settings ended before the scaling.
    IGFX_MONITOR_SETTINGS* Settings = &m_Monitors[Child].Settings;
    if (!ReadValue(Name, REG_BINARY, Settings, sizeof(*Settings))) ReadValue(Name, REG_BINARY, Settings, FIELD_OFFSET(IGFX_MONITOR_SETTINGS, Scaling));
    if (Settings->Scaling > IGFX_SCALE_MONITOR) Settings->Scaling = IGFX_SCALE_ASPECT;
    SettingsName(L"Colors", Child, Name);
    // Up to 8.14.1.66 there was one curve for all colors. The size tells the two formats apart.
    struct ONE_CURVE { IGFX_COLOR_SLIDERS Sliders; UINT8 Curve[256]; };
    struct WORK { IGFX_COLOR_SETTINGS Colors; ONE_CURVE Old; }; // Too large for the stack of the kernel
    WORK* Work = (WORK*)ExAllocatePoolWithTag(PagedPool, sizeof(WORK), SETTINGS_TAG);
    if (Work == NULL) return;
    if (!ReadValue(Name, REG_BINARY, &Work->Colors, sizeof(Work->Colors)) && ReadValue(Name, REG_BINARY, &Work->Old, sizeof(Work->Old)))
    {
        for (ULONG i = 0; i < IGFX_COLORS; ++i)
        {
            Work->Colors.Sliders[i] = Work->Old.Sliders;
            RtlCopyMemory(Work->Colors.Curve[i], Work->Old.Curve, sizeof(Work->Colors.Curve[i]));
        }
    }
    if (!IntelHwSetColors(&m_HwDevice, Child, &Work->Colors))
    {
        RtlZeroMemory(&Work->Colors, sizeof(Work->Colors));
        IntelHwSetColors(&m_HwDevice, Child, &Work->Colors);
    }
    ExFreePoolWithTag(Work, SETTINGS_TAG);
}

VOID BASIC_DISPLAY_DRIVER::LoadTvSettings(VOID)
{
    PAGED_CODE();

    IGFX_TV_SETTINGS Tv;
    ReadValue(L"TvPicture", REG_BINARY, &Tv, sizeof(Tv));
    // See tools/tv-format.cmd
    Tv.Format = min(ReadSetting(L"TvFormat"), INTEL_TV_SECAM);
    Tv.Component = min(ReadSetting(L"TvComponent"), 3);
    if (IntelHwSetTv(&m_HwDevice, &Tv)) return;
    const IGFX_TV_SETTINGS Usual = { Tv.Format, Tv.Component };
    IntelHwSetTv(&m_HwDevice, &Usual);
}

VOID BASIC_DISPLAY_DRIVER::MakeModes(_In_ ULONG Child)
{
    PAGED_CODE();

    IGFX_MONITOR* m = &m_Monitors[Child];
    IntelHwSetupModes(&m_HwDevice, Child, m->HasEdid ? m->Edid : NULL, &m->Modes);
    IntelHwAddCustomModes(&m_HwDevice, Child, &m->Settings, &m->Modes);
}

VOID BASIC_DISPLAY_DRIVER::DescribeDisplay(_Inout_ IGFX_DISPLAY* d)
{
    PAGED_CODE();

    const ULONG Child = d->Monitor;
    const IGFX_MONITOR* m = &m_Monitors[Child];
    d->Monitors = ChildCount();
    d->Port = m_HwDevice.MonitorPorts[Child]; // IGFX_PORT_* are the same numbers, and so are the cables
    d->State = (m->Connected ? IGFX_DISPLAY_CONNECTED : 0) | (m->HasEdid ? IGFX_DISPLAY_EDID : 0) |
               (m_HwDevice.Fixed || d->Port == INTEL_PORT_PANEL ? IGFX_DISPLAY_FIXED : 0) |
               (d->Port == INTEL_PORT_DVI && m_HwDevice.Dp.There ? IGFX_DISPLAY_DP : 0) |
               (m->Modes.Native && IntelCanScale(&m_HwDevice, Child) ? IGFX_DISPLAY_SCALES : 0);
    d->Cable = d->Port == INTEL_PORT_TV ? m->Cable : 0;
    d->TvControls = d->Port == INTEL_PORT_TV ? IntelHwTvControls(&m_HwDevice) : 0;
    d->MaxClockKHz = IntelHwMaxClock(&m_HwDevice, Child);
    d->Settings = m->Settings;
    d->Tv = m_HwDevice.TvPicture;
    d->SavingCan = IntelHwSavingCan(&m_HwDevice);
    d->SavingNow = IntelHwSavingNow(&m_HwDevice);
    d->Saving = m_HwDevice.Saving;
    d->Colors = m_HwDevice.Colors[Child];
    d->CoreClockKHz = m_HwDevice.CoreClockKHz;
    RtlZeroMemory(d->Edid, sizeof(d->Edid));
    if (m->HasEdid) RtlCopyMemory(d->Edid, m->Edid, sizeof(d->Edid));

    RtlZeroMemory(&d->Timing, sizeof(d->Timing));
    const INTEL_PIPE* P = PipeOf(Child);
    if (P == NULL) return;
    d->State |= IGFX_DISPLAY_SHOWN | (P->Ports != d->Port ? IGFX_DISPLAY_CLONE : 0);
    const INTEL_DISPLAY_TIMING& t = P->Mode;
    if (t.ScreenWidth) d->State |= IGFX_DISPLAY_SCALED;
    d->Timing.ClockKHz = t.PixelClockKHz;
    d->Timing.Flags = (t.HSyncPositive ? IGFX_TIMING_HSYNC_POSITIVE : 0) | (t.VSyncPositive ? IGFX_TIMING_VSYNC_POSITIVE : 0) |
                      (t.Interlaced ? IGFX_TIMING_INTERLACED : 0);
    d->Timing.HActive = (UINT16)(t.HActive + t.Left + t.Right);
    d->Timing.HSyncStart = (UINT16)(t.HSyncStart + t.Left);
    d->Timing.HSyncEnd = (UINT16)(t.HSyncEnd + t.Left);
    d->Timing.HTotal = (UINT16)t.HTotal;
    d->Timing.VActive = (UINT16)(t.VActive + t.Top + t.Bottom);
    d->Timing.VSyncStart = (UINT16)(t.VSyncStart + t.Top);
    d->Timing.VSyncEnd = (UINT16)(t.VSyncEnd + t.Top);
    d->Timing.VTotal = (UINT16)t.VTotal;
    d->Timing.Left = t.Left;
    d->Timing.Right = t.Right;
    d->Timing.Top = t.Top;
    d->Timing.Bottom = t.Bottom;
}

// The picture of this monitor gets the signal that its mode has now. Windows does not need to know,
// and if it does it may keep the mode. A mode that is gone stays until Windows takes another one.
NTSTATUS BASIC_DISPLAY_DRIVER::ShowSettings(_In_ ULONG Child, _In_ BOOLEAN TvChanged)
{
    PAGED_CODE();

    const INTEL_PIPE* P = PipeOf(Child);
    if (P == NULL) return STATUS_SUCCESS;
    ULONG Targets = 0;
    for (ULONG i = 0; i < ChildCount(); ++i)
        if (P->Ports & m_HwDevice.MonitorPorts[i]) Targets |= 1u << i;
    INTEL_MODES* Modes = ModesOf(Targets);
    if (Modes == NULL) return STATUS_NO_MEMORY;
    const INTEL_DISPLAY_TIMING* Mode = IntelHwFindSignal(Modes, P->Mode.HActive, P->Mode.VActive, P->Mode.HTotal, P->Mode.VTotal, P->Mode.PixelClockKHz, P->Mode.Interlaced);
    NTSTATUS Status = STATUS_SUCCESS;
    if (Mode != NULL && (TvChanged || IntelHwSameMode(Mode, &P->Mode)))
    {
        INTEL_DISPLAY_TIMING Next = *Mode;
        Next.Pitch = P->Mode.Pitch;
        Next.BitsPerPixel = P->Mode.BitsPerPixel;
        Next.FbOffset = P->Mode.FbOffset;
        Next.Preferred = P->Mode.Preferred;
        Next.Custom = P->Mode.Custom;
        if (TvChanged || RtlCompareMemory(&Next, &P->Mode, sizeof(Next)) != sizeof(Next))
            Status = IntelHwRetime(&m_HwDevice, (ULONG)(P - m_HwDevice.Pipes), &Next);
    }
    ExFreePool(Modes);
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::ChangeDisplay(_Inout_ IGFX_DISPLAY* d)
{
    PAGED_CODE();

    const ULONG Child = d->Monitor;
    IGFX_MONITOR* m = &m_Monitors[Child];
    if (!m_HwDevice.Powered) return STATUS_DEVICE_NOT_READY;
    if (d->Settings.Count > IGFX_CUSTOM_MODES || d->Settings.Scaling > IGFX_SCALE_MONITOR) return STATUS_INVALID_PARAMETER;
    for (ULONG i = 0; i < d->Settings.Count; ++i)
        if (!IntelHwCheckTiming(&d->Settings.Modes[i], IntelHwMaxClock(&m_HwDevice, Child))) return STATUS_INVALID_PARAMETER;
    if ((d->Saving.Features & ~IntelHwSavingCan(&m_HwDevice)) || d->Saving.Dimming > 2) return STATUS_INVALID_PARAMETER;

    struct WORK { INTEL_MODES Modes; IGFX_MONITOR_SETTINGS Settings; IGFX_TV_SETTINGS Tv; IGFX_COLOR_SETTINGS Colors; };
    WORK* Before = (WORK*)ExAllocatePoolWithTag(PagedPool, sizeof(WORK), SETTINGS_TAG);
    if (Before == NULL) return STATUS_NO_MEMORY;
    Before->Modes = m->Modes;
    Before->Settings = m->Settings;
    Before->Tv = m_HwDevice.TvPicture;
    Before->Colors = m_HwDevice.Colors[Child];

    NTSTATUS Status = STATUS_SUCCESS;
    const BOOLEAN NewColors = RtlCompareMemory(&d->Colors, &Before->Colors, sizeof(d->Colors)) != sizeof(d->Colors);
    if (NewColors && !IntelHwSetColors(&m_HwDevice, Child, &d->Colors))
    {
        ExFreePoolWithTag(Before, SETTINGS_TAG);
        return STATUS_INVALID_PARAMETER;
    }
    const BOOLEAN TvChanged = m_HwDevice.MonitorPorts[Child] == INTEL_PORT_TV &&
                              RtlCompareMemory(&d->Tv, &Before->Tv, sizeof(d->Tv)) != sizeof(d->Tv);
    if (TvChanged && !IntelHwSetTv(&m_HwDevice, &d->Tv)) Status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&m->Settings, sizeof(m->Settings));
        m->Settings.Count = d->Settings.Count;
        m->Settings.Scaling = d->Settings.Scaling;
        RtlCopyMemory(m->Settings.Modes, d->Settings.Modes, d->Settings.Count * sizeof(m->Settings.Modes[0]));
        MakeModes(Child);
        Status = ShowSettings(Child, TvChanged);
        if (!NT_SUCCESS(Status))
        {
            m->Settings = Before->Settings;
            if (TvChanged) IntelHwSetTv(&m_HwDevice, &Before->Tv);
            MakeModes(Child);
            if (TvChanged) ShowSettings(Child, TRUE);
        }
    }
    if (!NT_SUCCESS(Status) && NewColors) IntelHwSetColors(&m_HwDevice, Child, &Before->Colors);
    if (NT_SUCCESS(Status))
    {
        // Monitors with the same picture have the same palette.
        const INTEL_PIPE* P = PipeOf(Child);
        for (ULONG i = 0; i < ChildCount() && P != NULL && NewColors; ++i)
            if (i != Child && (P->Ports & m_HwDevice.MonitorPorts[i])) IntelHwSetColors(&m_HwDevice, i, &d->Colors);
        m_HwDevice.Saving = d->Saving;
        KeSetEvent(&m_SavingEvent, IO_NO_INCREMENT, FALSE);
    }
    BOOLEAN New = m->Modes.Count != Before->Modes.Count;
    for (ULONG i = 0; i < m->Modes.Count && !New; ++i)
        New = !IntelHwSameMode(&m->Modes.List[i], &Before->Modes.List[i]) || m->Modes.List[i].Preferred != Before->Modes.List[i].Preferred;
    ExFreePoolWithTag(Before, SETTINGS_TAG);
    d->Replugged = New && m->Connected;
    if (d->Replugged) IndicateNewModes(1u << Child);
    IGFX_LOG_INFO("Monitor %lu: %lu custom modes, new list=%u: 0x%08X", Child, m->Settings.Count, d->Replugged, Status);
    return Status;
}

// Without data the value goes away.
NTSTATUS BASIC_DISPLAY_DRIVER::SaveFor(_In_ HANDLE Key, _In_ PCWSTR Kind, _In_ ULONG Child, _In_reads_bytes_opt_(Size) VOID* Data, _In_ ULONG Size) const
{
    PAGED_CODE();

    WCHAR Buffer[40];
    SettingsName(Kind, Child, Buffer);
    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, Buffer);
    if (Data != NULL) return ZwSetValueKey(Key, &Name, 0, REG_BINARY, Data, Size);
    const NTSTATUS Status = ZwDeleteValueKey(Key, &Name);
    return Status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_SUCCESS : Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::SaveDisplay(_In_ ULONG Child)
{
    PAGED_CODE();

    HANDLE Key;
    NTSTATUS Status = IoOpenDeviceRegistryKey(m_pPhysicalDevice, PLUGPLAY_REGKEY_DRIVER, KEY_SET_VALUE, &Key);
    if (!NT_SUCCESS(Status)) return Status;
    UNICODE_STRING Name;
    IGFX_MONITOR_SETTINGS* Settings = &m_Monitors[Child].Settings;
    Status = SaveFor(Key, L"Display", Child, Settings->Count || Settings->Scaling ? Settings : NULL, sizeof(*Settings));
    const INTEL_PIPE* P = PipeOf(Child);
    for (ULONG i = 0; i < ChildCount() && NT_SUCCESS(Status); ++i)
        if (i == Child || (P != NULL && (P->Ports & m_HwDevice.MonitorPorts[i])))
            Status = SaveFor(Key, L"Colors", i, m_HwDevice.Colors[i].Sliders[0].Gamma ? &m_HwDevice.Colors[i] : NULL, sizeof(m_HwDevice.Colors[i]));
    if (NT_SUCCESS(Status) && m_HwDevice.MonitorPorts[Child] == INTEL_PORT_TV)
    {
        IGFX_TV_SETTINGS* Tv = &m_HwDevice.TvPicture;
        const struct { PCWSTR Name; ULONG Type; VOID* Data; ULONG Size; } Values[] =
        {
            { L"TvFormat", REG_DWORD, &Tv->Format, sizeof(ULONG) },
            { L"TvComponent", REG_DWORD, &Tv->Component, sizeof(ULONG) },
            { L"TvPicture", REG_BINARY, Tv, sizeof(*Tv) },
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(Values) && NT_SUCCESS(Status); ++i)
        {
            RtlInitUnicodeString(&Name, Values[i].Name);
            Status = ZwSetValueKey(Key, &Name, 0, Values[i].Type, Values[i].Data, Values[i].Size);
        }
    }
    if (NT_SUCCESS(Status) && IntelHwSavingCan(&m_HwDevice))
    {
        ULONG Saving = m_HwDevice.Saving.Features | m_HwDevice.Saving.Dimming << 8;
        RtlInitUnicodeString(&Name, L"PowerSaving");
        Status = ZwSetValueKey(Key, &Name, 0, REG_DWORD, &Saving, sizeof(Saving));
    }
    ZwClose(Key);
    IGFX_LOG_INFO("Settings of monitor %lu saved: 0x%08X", Child, Status);
    return Status;
}

NTSTATUS BASIC_DISPLAY_DRIVER::DisplayEscape(_Inout_ IGFX_DISPLAY* d)
{
    PAGED_CODE();

    if (d->Version != IGFX_DISPLAY_VERSION || d->Command > IGFX_DISPLAY_SAVE) return STATUS_INVALID_PARAMETER;
    // A wrong signal can harm an old monitor, and what is saved is for all users.
    if (d->Command != IGFX_DISPLAY_GET && !IsCallerAdmin()) return STATUS_ACCESS_DENIED;
    NTSTATUS Status = STATUS_SUCCESS;
    LockDisplay();
    d->Replugged = FALSE;
    if (d->Monitor >= ChildCount()) Status = STATUS_INVALID_PARAMETER;
    else
    {
        if (d->Command == IGFX_DISPLAY_SET) Status = ChangeDisplay(d);
        else if (d->Command == IGFX_DISPLAY_SAVE) Status = SaveDisplay(d->Monitor);
        if (NT_SUCCESS(Status)) DescribeDisplay(d);
    }
    UnlockDisplay();
    return Status;
}