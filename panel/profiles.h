// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Profiles: everything that the control panel sets, under a name, so that the user can go back to it.
// A profile holds the settings of the monitor that was chosen when it was saved, and those that count
// for all monitors (videos, 3D programs, saturation, and power saving). Another monitor can use it too,
// as far as it can show the resolution. No windows in here, see tests/profile-check.cpp.
#pragma once
#include "display.h"
#include "colors.h"
#include "light.h"
#include "programs.h"
#include "saturation.h"

struct PROFILE
{
    std::wstring Name;
    unsigned Width, Height, Bits, Hz; // As Windows names them
    bool Interlaced;
    bool Own;                         // The resolution is one of those that the user made.
    IGFX_TIMING Timing;               // The signal, or only the size of an own resolution if the screen scales it
    int Scaling;                      // -1 for a monitor that the graphics chip does not scale for
    bool HasTv;
    IGFX_TV_SETTINGS Tv;
    IGFX_SAVING_SETTINGS Saving;
    IGFX_COLOR_SLIDERS Colors[IGFX_COLORS];
    int Saturation;
    int Light[LIGHT_COUNT];           // Brightness and contrast of the monitor itself in percent, or -1
    VIDEO_SETTINGS Video;
    PROGRAMS Programs;
};

// What is saved for the monitor d right now. FALSE if it shows no picture. Light stays unknown, because only the
// monitor can tell, and that takes time.
inline bool MakeProfile(const DISPLAY& d, const std::wstring& Name, PROFILE* p)
{
    DEVMODEW m;
    if (!(d.Now.State & IGFX_DISPLAY_SHOWN) || !CurrentMode(d, &m)) return false;
    *p = {};
    p->Name = Name;
    p->Width = m.dmPelsWidth;
    p->Height = m.dmPelsHeight;
    p->Bits = m.dmBitsPerPel;
    p->Hz = m.dmDisplayFrequency;
    p->Interlaced = IsInterlaced(m);
    p->Timing = d.Now.Timing;
    const bool Scaled = (d.Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_SCALED)) != 0;
    if (!Scaled) p->Own = FindTiming(d.Now.Settings, d.Now.Timing) >= 0;
    else for (UINT32 i = 0; i < d.Now.Settings.Count; ++i)
    {
        // The signal is that of the screen here, so only the size tells which resolution it is.
        const IGFX_TIMING& t = d.Now.Settings.Modes[i];
        if (WidthOf(t) != p->Width || HeightOf(t) != p->Height) continue;
        p->Own = true;
        p->Timing = t;
    }
    p->Scaling = d.Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_SCALES) ? (int)d.Now.Settings.Scaling : -1;
    p->HasTv = d.Now.Port == IGFX_PORT_TV;
    if (p->HasTv) p->Tv = d.Now.Tv;
    p->Saving = d.Now.Saving;
    for (unsigned i = 0; i < IGFX_COLORS; ++i) p->Colors[i] = SlidersOf(d.Now.Colors, i);
    p->Saturation = SavedSaturation();
    for (int& Percent : p->Light) Percent = -1;
    p->Video = LoadVideo();
    p->Programs = LoadPrograms();
    return true;
}

// Makes *c the change that brings the monitor d to the profile. All other resolutions of the user stay.
// Returns why that is not possible, or NULL.
inline const wchar_t* UseProfile(const PROFILE& p, const DISPLAY& d, CHANGE* c)
{
    *c = NoChange(d);
    const bool Fixed = (d.Now.State & IGFX_DISPLAY_FIXED) != 0;
    if (p.Own && FindTiming(d.Now.Settings, p.Timing) < 0)
    {
        const wchar_t* Why = Fixed ? NULL : WhyNot(p.Timing, d.Now.MaxClockKHz);
        if (Why) return Why;
        if (!PutTiming(&c->Settings, -1, p.Timing)) return L"There is room for eight resolutions of your own. Remove one first.";
    }
    if (!p.Own && !Fixed)
    {
        // An own resolution that Windows cannot tell from this one would show instead of it.
        for (int i = (int)c->Settings.Count - 1; i >= 0; --i)
            if (SameForWindows(c->Settings.Modes[i], p.Timing)) RemoveTiming(&c->Settings, i);
    }
    if ((d.Now.State & IGFX_DISPLAY_CLONE) && memcmp(&c->Settings, &d.Now.Settings, sizeof(c->Settings)))
        return L"Two monitors share this picture and its signal. Extend the desktop or use only one of them first.";
    c->Width = p.Width;
    c->Height = p.Height;
    c->Bits = p.Bits;
    c->Hz = p.Own && !Fixed ? RefreshOf(p.Timing) : p.Hz;
    c->Interlaced = p.Interlaced;
    const int Scalings = d.Now.State & IGFX_DISPLAY_SCALES ? IGFX_SCALE_MONITOR + 1 : Fixed ? IGFX_SCALE_CENTER + 1 : 0;
    if (p.Scaling >= 0 && p.Scaling < Scalings) c->Settings.Scaling = p.Scaling;
    if (p.HasTv && d.Now.Port == IGFX_PORT_TV) c->Tv = p.Tv;
    // The profile may come from a time with another graphics chip or driver.
    c->Saving.Features = (c->Saving.Features & ~d.Now.SavingCan) | (p.Saving.Features & d.Now.SavingCan);
    if (d.Now.SavingCan & IGFX_SAVE_DIMMING) c->Saving.Dimming = p.Saving.Dimming;
    bool Same = true;
    for (unsigned i = 0; i < IGFX_COLORS; ++i) Same = Same && SameSliders(p.Colors[i], SlidersOf(d.Now.Colors, i));
    if (!Same) c->Colors = MakeColors(p.Colors);
    return NULL;
}

// Whether the change can leave the screen black, so that the user has to confirm it. Colors cannot.
inline bool ChangesPicture(const DISPLAY& d, const CHANGE& c)
{
    DEVMODEW Then, Current;
    return memcmp(&c.Settings, &d.Now.Settings, sizeof(c.Settings)) || memcmp(&c.Tv, &d.Now.Tv, sizeof(c.Tv)) || memcmp(&c.Saving, &d.Now.Saving, sizeof(c.Saving)) ||
           !FindWindowsMode(d, c.Width, c.Height, c.Bits, c.Hz, c.Interlaced, &Then) || !CurrentMode(d, &Current) || !SameMode(Then, Current);
}

#define PROFILE_NAME_ROOM 64 // With the zero at the end

// Spaces around the name would only confuse, and a backslash would start another key of the registry.
inline std::wstring CleanName(std::wstring Name)
{
    Name.erase(std::remove(Name.begin(), Name.end(), L'\\'), Name.end());
    const size_t First = Name.find_first_not_of(L" \t"), Last = Name.find_last_not_of(L" \t");
    return First == std::wstring::npos ? L"" : Name.substr(First, std::min<size_t>(Last - First + 1, PROFILE_NAME_ROOM - 1));
}

#ifdef FRI915_PANEL_DEMO
static std::vector<PROFILE> g_DemoProfiles;
inline bool SameName(const PROFILE& p, const std::wstring& Name) { return !_wcsicmp(p.Name.c_str(), Name.c_str()); }
inline std::vector<std::wstring> ProfileNames()
{
    std::vector<std::wstring> List;
    for (const PROFILE& p : g_DemoProfiles) List.push_back(p.Name);
    return List;
}
inline bool LoadProfile(const std::wstring& Name, PROFILE* p)
{
    for (const PROFILE& o : g_DemoProfiles) if (SameName(o, Name)) { *p = o; return true; }
    return false;
}
inline bool RemoveProfile(const std::wstring& Name)
{
    g_DemoProfiles.erase(std::remove_if(g_DemoProfiles.begin(), g_DemoProfiles.end(), [&](const PROFILE& p) { return SameName(p, Name); }), g_DemoProfiles.end());
    return true;
}
inline bool SaveProfile(const PROFILE& p) { RemoveProfile(p.Name); g_DemoProfiles.push_back(p); return true; }
#else

// Each profile is a key with the same names below it as the settings themselves.
static const wchar_t* const LightNames[LIGHT_COUNT] = { L"Monitor brightness", L"Monitor contrast" };
static const wchar_t* const ProfilesKey = L"SOFTWARE\\Fri915\\Profiles";
inline std::wstring KeyOf(const std::wstring& Name) { return std::wstring(ProfilesKey) + L"\\" + Name; }

inline std::vector<std::wstring> ProfileNames()
{
    std::vector<std::wstring> List;
    HKEY Key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ProfilesKey, 0, KEY_READ, &Key)) return List;
    wchar_t Name[256];
    for (DWORD i = 0, Size = ARRAYSIZE(Name); !RegEnumKeyExW(Key, i, Name, &Size, NULL, NULL, NULL, NULL); ++i, Size = ARRAYSIZE(Name)) List.push_back(Name);
    RegCloseKey(Key);
    return List;
}

inline bool RemoveProfile(const std::wstring& Name)
{
    const LONG Error = Name.empty() ? ERROR_INVALID_NAME : RegDeleteTreeW(HKEY_LOCAL_MACHINE, KeyOf(Name).c_str());
    return !Error || Error == ERROR_FILE_NOT_FOUND;
}

// FALSE if a value is missing or has another size, for example that of another version.
template<typename T> inline bool ReadBlock(const std::wstring& Key, const wchar_t* Name, T* Value)
{
    T Read;
    DWORD Size = sizeof(Read);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key.c_str(), Name, RRF_RT_REG_BINARY, NULL, &Read, &Size) || Size != sizeof(Read)) return false;
    memcpy(Value, &Read, sizeof(Read));
    return true;
}

template<typename T> inline bool WriteBlock(const std::wstring& Key, const wchar_t* Name, const T& Value)
{
    return !RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key.c_str(), Name, REG_BINARY, &Value, sizeof(Value));
}

// FALSE if the profile is damaged. The driver checks again what it gets out of it.
inline bool LoadProfile(const std::wstring& Name, PROFILE* p)
{
    const std::wstring Key = KeyOf(Name);
    *p = {};
    p->Name = Name;
    p->Width = ReadNumber(Key, L"Width", 0, 65535, 0);
    p->Height = ReadNumber(Key, L"Height", 0, 65535, 0);
    p->Bits = ReadNumber(Key, L"Bits", 0, 32, 0);
    p->Hz = ReadNumber(Key, L"Hz", 0, 1000, 0);
    p->Interlaced = ReadNumber(Key, L"Interlaced", 0, 1, 0) != 0;
    p->Own = ReadNumber(Key, L"Own", 0, 1, 0) != 0;
    p->Scaling = ReadNumber(Key, L"Scaling", IGFX_SCALE_ASPECT, IGFX_SCALE_MONITOR, -1);
    p->HasTv = ReadBlock(Key, L"TV", &p->Tv);
    p->Saturation = ReadNumber(Key, L"Saturation", 0, 200, 100);
    for (int i = 0; i < LIGHT_COUNT; ++i) p->Light[i] = ReadNumber(Key, LightNames[i], 0, 100, -1);
    p->Video = LoadVideo(Key);
    p->Programs = LoadPrograms(Key);
    return ReadBlock(Key, L"Timing", &p->Timing) && ReadBlock(Key, L"Power", &p->Saving) && ReadBlock(Key, L"Colors", &p->Colors) && p->Width && p->Height && p->Bits && p->Hz;
}

// Takes the place of one with the same name. Nothing stays of a profile that could not be saved completely.
inline bool SaveProfile(const PROFILE& p)
{
    const std::wstring Key = KeyOf(p.Name);
    if (!RemoveProfile(p.Name)) return false;
    bool Good = WriteNumber(Key, L"Width", p.Width) && WriteNumber(Key, L"Height", p.Height) && WriteNumber(Key, L"Bits", p.Bits) &&
                WriteNumber(Key, L"Hz", p.Hz) && WriteNumber(Key, L"Interlaced", p.Interlaced) && WriteNumber(Key, L"Own", p.Own) &&
                WriteBlock(Key, L"Timing", p.Timing) && (p.Scaling < 0 || WriteNumber(Key, L"Scaling", p.Scaling)) &&
                (!p.HasTv || WriteBlock(Key, L"TV", p.Tv)) && WriteBlock(Key, L"Power", p.Saving) && WriteBlock(Key, L"Colors", p.Colors) &&
                WriteNumber(Key, L"Saturation", p.Saturation) && SaveVideo(p.Video, Key) && SavePrograms(p.Programs, Key);
    for (int i = 0; i < LIGHT_COUNT; ++i) Good = Good && (p.Light[i] < 0 || WriteNumber(Key, LightNames[i], p.Light[i]));
    if (!Good) RemoveProfile(p.Name);
    return Good;
}

#endif
