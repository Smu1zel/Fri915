// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What fri915-panel.exe asks of the driver and of Windows, without its windows. tests/custom-check.cpp
// uses it too. A change is tried first: the driver forgets it at its next start and Windows when
// the program ends, unless the user confirms it.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <string>
#include <vector>
#include "timings.h"

struct DISPLAY
{
    std::wstring Device;   // \\.\DISPLAY1, empty if Windows does not use this monitor now
    std::wstring Name;
    std::wstring Any;      // A device of the same adapter, to reach the driver
    LUID         Adapter;
    IGFX_DISPLAY Now;      // Now.Monitor is its number in the driver
};

struct CHANGE
{
    IGFX_MONITOR_SETTINGS Settings;
    IGFX_TV_SETTINGS Tv;
    IGFX_SAVING_SETTINGS Saving;
    IGFX_COLOR_SETTINGS Colors;
    unsigned Width, Height, Bits; // The mode afterwards. No width: whatever Windows makes of it.
    double   Hz;                  // Zero: any
    bool     Interlaced;
};

struct ADAPTER
{
    IGFX_ADAPTER_INFO Info;
    unsigned Wddm;                    // 1100 is 1.1
    UINT64 Dedicated, System, Shared; // Bytes
};

enum RESULT { RESULT_KEPT, RESULT_REVERTED, RESULT_NOT_ADMIN, RESULT_REFUSED, RESULT_NO_MODE, RESULT_WINDOWS, RESULT_GONE };

#ifndef FRI915_PANEL_DEMO

inline NTSTATUS AskDriver(const std::wstring& Device, IGFX_DISPLAY* d, LUID* Adapter = NULL)
{
    const HDC Dc = CreateDCW(NULL, Device.c_str(), NULL, NULL);
    if (!Dc) return STATUS_INVALID_PARAMETER;
    D3DKMT_OPENADAPTERFROMHDC Open = {};
    Open.hDc = Dc;
    NTSTATUS Status = D3DKMTOpenAdapterFromHdc(&Open);
    DeleteDC(Dc);
    if (Status < 0) return Status;
    if (Adapter) *Adapter = Open.AdapterLuid;
    d->Magic = IGFX_DISPLAY_MAGIC;
    d->Version = IGFX_DISPLAY_VERSION;
    D3DKMT_ESCAPE Escape = {};
    Escape.hAdapter = Open.hAdapter;
    Escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Escape.Flags.HardwareAccess = d->Command != IGFX_DISPLAY_GET;
    Escape.pPrivateDriverData = d;
    Escape.PrivateDriverDataSize = sizeof(*d);
    Status = D3DKMTEscape(&Escape);
    D3DKMT_CLOSEADAPTER Close = { Open.hAdapter };
    D3DKMTCloseAdapter(&Close);
    return Status;
}

inline bool AskAdapter(const DISPLAY& d, ADAPTER* a)
{
    *a = {};
    const HDC Dc = CreateDCW(NULL, d.Any.c_str(), NULL, NULL);
    D3DKMT_OPENADAPTERFROMHDC Open = {};
    Open.hDc = Dc;
    const bool Good = Dc && D3DKMTOpenAdapterFromHdc(&Open) >= 0;
    if (Dc) DeleteDC(Dc);
    if (!Good) return false;
    auto Query = [&](KMTQUERYADAPTERINFOTYPE Type, void* Data, UINT Size)
    {
        D3DKMT_QUERYADAPTERINFO q = {};
        q.hAdapter = Open.hAdapter;
        q.Type = Type;
        q.pPrivateDriverData = Data;
        q.PrivateDriverDataSize = Size;
        return D3DKMTQueryAdapterInfo(&q) >= 0;
    };
    D3DKMT_SEGMENTSIZEINFO Size = {};
    D3DKMT_DRIVERVERSION Version = {};
    const bool Known = Query(KMTQAITYPE_UMDRIVERPRIVATE, &a->Info, sizeof(a->Info));
    if (Query(KMTQAITYPE_GETSEGMENTSIZE, &Size, sizeof(Size)))
    {
        a->Dedicated = Size.DedicatedVideoMemorySize;
        a->System = Size.DedicatedSystemMemorySize;
        a->Shared = Size.SharedSystemMemorySize;
    }
    if (Query(KMTQAITYPE_DRIVERVERSION, &Version, sizeof(Version))) a->Wddm = Version;
    D3DKMT_CLOSEADAPTER Close = { Open.hAdapter };
    D3DKMTCloseAdapter(&Close);
    return Known;
}

// The same for Vista. The names of its monitors contain the number that they have in the driver.
inline std::wstring OldDeviceOf(LUID Adapter, UINT32 Target)
{
    std::wstring Only;
    int Count = 0;
    DISPLAY_DEVICEW Device = { sizeof(Device) };
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &Device, 0); ++i)
    {
        IGFX_DISPLAY Now = {};
        LUID Owner = {};
        if (!(Device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || AskDriver(Device.DeviceName, &Now, &Owner) < 0 ||
            Owner.LowPart != Adapter.LowPart || Owner.HighPart != Adapter.HighPart) continue;
        Only = Device.DeviceName;
        ++Count;
        DISPLAY_DEVICEW Monitor = { sizeof(Monitor) };
        for (DWORD k = 0; EnumDisplayDevicesW(Device.DeviceName, k, &Monitor, EDD_GET_DEVICE_INTERFACE_NAME); ++k)
        {
            const wchar_t* Id = wcsstr(Monitor.DeviceID, L"&UID");
            if (Id && (Monitor.StateFlags & DISPLAY_DEVICE_ACTIVE) && wcstoul(Id + 4, NULL, 10) == Target) return Device.DeviceName;
        }
    }
    return Count == 1 ? Only : L"";
}

// The GDI name of the picture that this monitor shows
inline std::wstring DeviceOf(LUID Adapter, UINT32 Target, bool Shown)
{
    // Vista has none of them. The panel must still start there.
    const HMODULE User = GetModuleHandleW(L"user32.dll");
    const auto GetSizes = (decltype(&GetDisplayConfigBufferSizes))GetProcAddress(User, "GetDisplayConfigBufferSizes");
    const auto GetPaths = (decltype(&QueryDisplayConfig))GetProcAddress(User, "QueryDisplayConfig");
    const auto GetInfo = (decltype(&DisplayConfigGetDeviceInfo))GetProcAddress(User, "DisplayConfigGetDeviceInfo");
    if (!GetSizes || !GetPaths || !GetInfo) return Shown ? OldDeviceOf(Adapter, Target) : L"";
    UINT32 Paths = 0, Modes = 0;
    if (GetSizes(QDC_ONLY_ACTIVE_PATHS, &Paths, &Modes)) return L"";
    std::vector<DISPLAYCONFIG_PATH_INFO> Path(Paths + 4);
    std::vector<DISPLAYCONFIG_MODE_INFO> Mode(Modes + 8);
    Paths += 4;
    Modes += 8;
    if (GetPaths(QDC_ONLY_ACTIVE_PATHS, &Paths, Path.data(), &Modes, Mode.data(), NULL)) return L"";
    for (UINT32 i = 0; i < Paths; ++i)
    {
        const auto& t = Path[i].targetInfo;
        if (t.id != Target || t.adapterId.LowPart != Adapter.LowPart || t.adapterId.HighPart != Adapter.HighPart) continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME Name = {};
        Name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        Name.header.size = sizeof(Name);
        Name.header.adapterId = Path[i].sourceInfo.adapterId;
        Name.header.id = Path[i].sourceInfo.id;
        if (!GetInfo(&Name.header)) return Name.viewGdiDeviceName;
    }
    return L"";
}

#endif

inline std::wstring NameOf(const IGFX_DISPLAY& d)
{
    static const wchar_t* const Cables[] = { L"TV", L"TV (composite video)", L"TV (S-Video)", L"TV (component video)" };
    if (d.Port == IGFX_PORT_TV) return Cables[d.Cable & 3];
    if (d.Port == IGFX_PORT_PANEL) return L"Laptop screen";
    std::wstring Name;
    for (int i = 54; (d.State & IGFX_DISPLAY_EDID) && i < 126; i += 18) // Descriptors with text
    {
        const UINT8* e = d.Edid + i;
        if (e[0] || e[1] || e[2] || e[3] != 0xFC) continue;
        for (int k = 5; k < 18 && e[k] != 10; ++k) Name += e[k] >= 32 && e[k] < 127 ? (wchar_t)e[k] : L' ';
        while (!Name.empty() && Name.back() == L' ') Name.pop_back();
    }
    if (Name.empty()) Name = L"Monitor";
    return Name + (d.Port != IGFX_PORT_DVI ? L" (VGA)" : d.State & IGFX_DISPLAY_DP ? L" (DisplayPort)" : L" (DVI)");
}

#ifndef FRI915_PANEL_DEMO

// All monitors of this driver, also those that Windows does not use
inline std::vector<DISPLAY> ReadDisplays()
{
    std::vector<DISPLAY> List;
    DISPLAY_DEVICEW Device = { sizeof(Device) };
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &Device, 0); ++i)
    {
        if (!(Device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        for (UINT32 k = 0, Count = 1; k < Count; ++k)
        {
            DISPLAY d = {};
            d.Now.Monitor = k;
            d.Any = Device.DeviceName;
            if (AskDriver(d.Any, &d.Now, &d.Adapter) < 0) break; // Somebody else's adapter
            Count = d.Now.Monitors;
            bool Known = false;
            for (const DISPLAY& o : List)
                Known |= o.Now.Monitor == k && o.Adapter.LowPart == d.Adapter.LowPart && o.Adapter.HighPart == d.Adapter.HighPart;
            if (Known) continue;
            d.Name = NameOf(d.Now);
            d.Device = DeviceOf(d.Adapter, k, (d.Now.State & IGFX_DISPLAY_SHOWN) != 0);
            List.push_back(d);
        }
    }
    return List;
}

// Finds it again after Windows arranged its monitors anew.
inline bool ReadAgain(DISPLAY* d)
{
    for (const DISPLAY& o : ReadDisplays())
        if (o.Now.Monitor == d->Now.Monitor && o.Adapter.LowPart == d->Adapter.LowPart && o.Adapter.HighPart == d->Adapter.HighPart) { *d = o; return true; }
    return false;
}

inline std::vector<DEVMODEW> ModesOf(const DISPLAY& d)
{
    std::vector<DEVMODEW> List;
    DEVMODEW m = {};
    m.dmSize = sizeof(m);
    for (DWORD i = 0; !d.Device.empty() && EnumDisplaySettingsExW(d.Device.c_str(), i, &m, 0); ++i) List.push_back(m);
    return List;
}

inline bool CurrentMode(const DISPLAY& d, DEVMODEW* m)
{
    memset(m, 0, sizeof(*m));
    m->dmSize = sizeof(*m);
    return !d.Device.empty() && EnumDisplaySettingsExW(d.Device.c_str(), ENUM_CURRENT_SETTINGS, m, 0);
}

inline NTSTATUS AskMonitor(const DISPLAY& d, IGFX_DISPLAY* Request) { return AskDriver(d.Any, Request); }
inline LONG SetWindowsMode(const DISPLAY& d, DEVMODEW* m, DWORD Flags) { return ChangeDisplaySettingsExW(d.Device.c_str(), m, NULL, Flags, NULL); }

#else // The build PC has no such chip: demo.h plays the driver.
std::vector<DISPLAY> ReadDisplays();
bool AskAdapter(const DISPLAY& d, ADAPTER* a);
bool ReadAgain(DISPLAY* d);
std::vector<DEVMODEW> ModesOf(const DISPLAY& d);
bool CurrentMode(const DISPLAY& d, DEVMODEW* m);
NTSTATUS AskMonitor(const DISPLAY& d, IGFX_DISPLAY* Request);
LONG SetWindowsMode(const DISPLAY& d, DEVMODEW* m, DWORD Flags);
#endif

#define MODE_FIELDS (DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS)
inline bool IsInterlaced(const DEVMODEW& m) { return (m.dmDisplayFlags & DM_INTERLACED) != 0; }

// How often the picture of a mode begins at the top, in the numbers of Windows. Windows 7 counts the whole
// frames of an interlaced mode, while monitors and this program count its fields, so 1080i with 60 fields
// per second is one with 30 Hz there. A rate that is too high for a number of frames stays as it is.
inline DWORD ShownRate(const DEVMODEW& m)
{
    const DWORD Hz = m.dmDisplayFrequency;
    if (!IsInterlaced(m) || Hz >= 48) return Hz;
    return Hz == 29 ? 59 : Hz * 2; // 29 stands for 29.97, which is 59.94 in fields.
}

// How far the rate of a mode is from Hz. Windows leaves out the digits behind the point, so its number of
// frames can stand for up to two more fields.
inline double RateDistance(const DEVMODEW& m, double Hz)
{
    const double Named = m.dmDisplayFrequency, Off = fabs(Named - Hz);
    if (!IsInterlaced(m)) return Off;
    const double Frames = Hz < Named * 2 ? Named * 2 - Hz : Hz > Named * 2 + 1.99 ? Hz - Named * 2 - 1.99 : 0;
    return Frames < Off ? Frames : Off;
}

// Windows names refresh rates in whole numbers, and not always the nearest one.
inline bool FindWindowsMode(const DISPLAY& d, unsigned Width, unsigned Height, unsigned Bits, double Hz, bool Interlaced, DEVMODEW* Found)
{
    double Best = Hz ? 1.01 : 1000;
    bool Any = false;
    for (const DEVMODEW& m : ModesOf(d))
    {
        if (m.dmPelsWidth != Width || m.dmPelsHeight != Height || (Bits && m.dmBitsPerPel != Bits) || (Hz && IsInterlaced(m) != Interlaced)) continue;
        const double Off = RateDistance(m, Hz ? Hz : 60) + (IsInterlaced(m) != Interlaced ? 100 : 0);
        if (Off >= Best) continue;
        Best = Off;
        *Found = m;
        Found->dmFields = MODE_FIELDS;
        Any = true;
    }
    return Any;
}

// The windows of this program have to answer while Windows changes the picture.
inline void Pause(DWORD Milliseconds)
{
    const ULONGLONG End = GetTickCount64() + Milliseconds;
    for (;;)
    {
        const ULONGLONG Now = GetTickCount64();
        if (Now >= End) return;
        MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(End - Now), QS_ALLINPUT);
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        {
            if (m.message == WM_QUIT) { PostQuitMessage((int)m.wParam); return; }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}

// Windows takes a moment to read the list of a monitor that came back. Until it has this mode, or
// without one until nothing changes any more. d is up to date afterwards.
inline bool WaitForModes(DISPLAY* d, const CHANGE* c, DEVMODEW* Found)
{
    Pause(1500);
    size_t Before = 0;
    int Same = 0;
    for (int i = 0; i < 50; ++i) // The driver may have to try again.
    {
        const bool There = ReadAgain(d) && !d->Device.empty();
        const size_t Count = There ? ModesOf(*d).size() : 0;
        Same = Count && Count == Before ? Same + 1 : 0;
        Before = Count;
        if (Same >= 2 && (!c || !c->Width || FindWindowsMode(*d, c->Width, c->Height, c->Bits, c->Hz, c->Interlaced, Found))) return true;
        Pause(250);
    }
    return false;
}

inline bool SameMode(const DEVMODEW& a, const DEVMODEW& b)
{
    return a.dmPelsWidth == b.dmPelsWidth && a.dmPelsHeight == b.dmPelsHeight && a.dmBitsPerPel == b.dmBitsPerPel && a.dmDisplayFrequency == b.dmDisplayFrequency &&
           IsInterlaced(a) == IsInterlaced(b);
}

// Shows the change and calls Confirm. Without its yes everything goes back to what d has, even if the
// driver already shows a preview. d is up to date afterwards.
inline RESULT TryChange(DISPLAY* d, const CHANGE& c, bool (*Confirm)(void* Context, const DISPLAY& d), void* Context)
{
    IGFX_DISPLAY Request = {};
    Request.Monitor = d->Now.Monitor;
    if (AskMonitor(*d, &Request) < 0) return RESULT_GONE;
    const IGFX_MONITOR_SETTINGS OldSettings = d->Now.Settings;
    const IGFX_TV_SETTINGS OldTv = d->Now.Tv;
    const IGFX_SAVING_SETTINGS OldSaving = d->Now.Saving;
    const IGFX_COLOR_SETTINGS OldColors = d->Now.Colors;
    const bool Preview = memcmp(&OldSettings, &Request.Settings, sizeof(OldSettings)) || memcmp(&OldColors, &Request.Colors, sizeof(OldColors));
    const bool Driver = Preview || memcmp(&OldSettings, &c.Settings, sizeof(OldSettings)) || (d->Now.Port == IGFX_PORT_TV && memcmp(&OldTv, &c.Tv, sizeof(OldTv))) ||
                        memcmp(&OldSaving, &c.Saving, sizeof(OldSaving)) || memcmp(&OldColors, &c.Colors, sizeof(OldColors));
    DEVMODEW Old, Mode = {};
    const bool HadMode = CurrentMode(*d, &Old);
    bool Replugged = false, ModeChanged = false;
    RESULT Result = RESULT_REVERTED;

    if (Driver)
    {
        Request.Command = IGFX_DISPLAY_SET;
        Request.Settings = c.Settings;
        Request.Tv = c.Tv;
        Request.Saving = c.Saving;
        Request.Colors = c.Colors;
        const NTSTATUS Status = AskMonitor(*d, &Request);
        if (Status < 0) return Status == (NTSTATUS)0xC0000022 ? RESULT_NOT_ADMIN : RESULT_REFUSED;
        Replugged = Request.Replugged != 0;
    }
    bool Ready = Replugged ? WaitForModes(d, &c, &Mode) : !c.Width || FindWindowsMode(*d, c.Width, c.Height, c.Bits, c.Hz, c.Interlaced, &Mode);
    if (!Ready) Result = RESULT_NO_MODE;
    DEVMODEW Current;
    if (Ready && c.Width && !(CurrentMode(*d, &Current) && SameMode(Current, Mode)))
    {
        // Windows goes back by itself if this program ends too early.
        // Windows 11 lists the modes of a monitor that came back a moment before it can set them.
        for (int i = 0; i < 20 && !ModeChanged; ++i)
        {
            if (i) Pause(250);
            ModeChanged = SetWindowsMode(*d, &Mode, CDS_FULLSCREEN) == DISP_CHANGE_SUCCESSFUL;
            if (!Replugged) break;
        }
        if (!ModeChanged) { Ready = false; Result = RESULT_WINDOWS; }
        Pause(300);
    }
    ReadAgain(d);

    if (Ready && Confirm(Context, *d))
    {
        if (Driver)
        {
            Request.Command = IGFX_DISPLAY_SAVE;
            if (AskMonitor(*d, &Request) < 0) { Ready = false; Result = RESULT_REFUSED; }
        }
        if (Ready)
        {
            if ((ModeChanged || Replugged) && CurrentMode(*d, &Current))
            {
                Current.dmFields = MODE_FIELDS;
                SetWindowsMode(*d, &Current, CDS_UPDATEREGISTRY);
            }
            ReadAgain(d);
            return RESULT_KEPT;
        }
    }

    // The old mode first, while the driver still knows both
    if (ModeChanged && !Replugged && HadMode) SetWindowsMode(*d, &Old, 0);
    if (Driver)
    {
        Request.Command = IGFX_DISPLAY_SET;
        Request.Settings = OldSettings;
        Request.Tv = OldTv;
        Request.Saving = OldSaving;
        Request.Colors = OldColors;
        if (AskMonitor(*d, &Request) >= 0 && Request.Replugged) WaitForModes(d, NULL, NULL);
    }
    if (HadMode && CurrentMode(*d, &Current) && !SameMode(Current, Old))
    {
        Old.dmFields = MODE_FIELDS;
        for (int i = 0; i < 20 && SetWindowsMode(*d, &Old, 0) != DISP_CHANGE_SUCCESSFUL; ++i) Pause(250);
        Pause(300);
    }
    ReadAgain(d);
    return Result;
}

// For a mode that the driver has already
inline CHANGE NoChange(const DISPLAY& d)
{
    CHANGE c = {};
    c.Settings = d.Now.Settings;
    c.Tv = d.Now.Tv;
    c.Saving = d.Now.Saving;
    c.Colors = d.Now.Colors;
    return c;
}
