// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// The settings for videos and 3D programs. The kernel driver does not need them. This program writes
// them to the registry, and the Direct3D and OpenGL drivers read them inside of every program, see
// src/gallium/winsys/i915/wddm/settings.c in mesa-fri915. Both sides have to agree on the names.
#pragma once
#include <windows.h>
#include <algorithm>
#include <string>
#include <vector>
#include "colors.h"
#pragma comment(lib, "advapi32.lib")

// The drivers look for changes twice per second, so the picture follows the sliders.
struct VIDEO_SETTINGS
{
    int Brightness, Contrast, Hue, Saturation; // Hue in degrees, contrast and saturation in percent
    int Noise, Sharpness;                      // In percent. 0 turns these filters off.
    bool Film;                                 // Look for film in interlaced videos
};
static const VIDEO_SETTINGS PlainVideo = { 0, 100, 0, 100, 0, 0, true };
inline bool operator==(const VIDEO_SETTINGS& a, const VIDEO_SETTINGS& b)
{
    return a.Brightness == b.Brightness && a.Contrast == b.Contrast && a.Hue == b.Hue && a.Saturation == b.Saturation &&
           a.Noise == b.Noise && a.Sharpness == b.Sharpness && a.Film == b.Film;
}

// Matches fri915_vsync in the drivers.
enum { VSYNC_PROGRAM, VSYNC_OFF, VSYNC_ON };
enum { AS_FOR_ALL = -1 }; // Only for a single program
struct GAME_SETTINGS
{
    int VSync;
    int Anisotropy; // 0: the program decides, 1: off, otherwise 2 to 16
};
inline bool operator==(const GAME_SETTINGS& a, const GAME_SETTINGS& b) { return a.VSync == b.VSync && a.Anisotropy == b.Anisotropy; }

// The first one of a list has no name and stands for all programs.
struct PROGRAM
{
    std::wstring Name; // Of its file, such as game.exe
    GAME_SETTINGS Settings;
};
inline bool operator==(const PROGRAM& a, const PROGRAM& b) { return a.Name == b.Name && a.Settings == b.Settings; }
typedef std::vector<PROGRAM> PROGRAMS;

#ifdef FRI915_PANEL_DEMO
static VIDEO_SETTINGS g_DemoVideo = PlainVideo;
static PROGRAMS g_DemoPrograms(1);
inline VIDEO_SETTINGS LoadVideo() { return g_DemoVideo; }
inline bool SaveVideo(const VIDEO_SETTINGS& v) { g_DemoVideo = v; return true; }
inline PROGRAMS LoadPrograms() { return g_DemoPrograms; }
inline bool SavePrograms(const PROGRAMS& New) { g_DemoPrograms = New; return true; }
#else

// The drivers read these keys below SettingsKey. A profile has the same ones below its own key, see profiles.h.
static const wchar_t* const SettingsKey = L"SOFTWARE\\Fri915";
static const wchar_t* const VideoKey = L"\\Video";
static const wchar_t* const GameKey = L"\\3D";
static const wchar_t* const ProgramsKey = L"\\3D\\Programs";

inline int ReadNumber(const std::wstring& Key, const wchar_t* Name, int Least, int Most, int Otherwise)
{
    DWORD Value, Size = sizeof(Value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key.c_str(), Name, RRF_RT_REG_DWORD, NULL, &Value, &Size)) return Otherwise;
    return (int)Value < Least || (int)Value > Most ? Otherwise : (int)Value;
}

inline bool WriteNumber(const std::wstring& Key, const wchar_t* Name, int Value)
{
    return !RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key.c_str(), Name, REG_DWORD, &Value, sizeof(Value));
}

inline bool RemoveNumber(const std::wstring& Key, const wchar_t* Name)
{
    const LONG Error = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, Key.c_str(), Name);
    return !Error || Error == ERROR_FILE_NOT_FOUND;
}

inline VIDEO_SETTINGS LoadVideo(const std::wstring& Root = SettingsKey)
{
    const std::wstring Key = Root + VideoKey;
    return { ReadNumber(Key, L"Brightness", -100, 100, PlainVideo.Brightness), ReadNumber(Key, L"Contrast", 0, 200, PlainVideo.Contrast),
             ReadNumber(Key, L"Hue", -90, 90, PlainVideo.Hue), ReadNumber(Key, L"Saturation", 0, 200, PlainVideo.Saturation),
             ReadNumber(Key, L"Noise", 0, 100, PlainVideo.Noise), ReadNumber(Key, L"Sharpness", 0, 100, PlainVideo.Sharpness),
             ReadNumber(Key, L"Film", 0, 1, PlainVideo.Film) != 0 };
}

inline bool SaveVideo(const VIDEO_SETTINGS& v, const std::wstring& Root = SettingsKey)
{
    const std::wstring Key = Root + VideoKey;
    return WriteNumber(Key, L"Brightness", v.Brightness) && WriteNumber(Key, L"Contrast", v.Contrast) &&
           WriteNumber(Key, L"Hue", v.Hue) && WriteNumber(Key, L"Saturation", v.Saturation) &&
           WriteNumber(Key, L"Noise", v.Noise) && WriteNumber(Key, L"Sharpness", v.Sharpness) && WriteNumber(Key, L"Film", v.Film);
}

inline PROGRAMS LoadPrograms(const std::wstring& Root = SettingsKey)
{
    auto Load = [](const std::wstring& Key, int Otherwise)
    {
        return GAME_SETTINGS{ ReadNumber(Key, L"VSync", VSYNC_PROGRAM, VSYNC_ON, Otherwise), ReadNumber(Key, L"Anisotropy", 0, 16, Otherwise) };
    };
    PROGRAMS List = { { L"", Load(Root + GameKey, 0) } };
    HKEY Key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, (Root + ProgramsKey).c_str(), 0, KEY_READ, &Key)) return List;
    wchar_t Name[256];
    for (DWORD i = 0, Size = ARRAYSIZE(Name); !RegEnumKeyExW(Key, i, Name, &Size, NULL, NULL, NULL, NULL); ++i, Size = ARRAYSIZE(Name))
        List.push_back({ Name, Load(Root + ProgramsKey + L"\\" + Name, AS_FOR_ALL) });
    RegCloseKey(Key);
    return List;
}

inline bool SavePrograms(const PROGRAMS& New, const std::wstring& Root = SettingsKey)
{
    bool Good = true;
    for (const PROGRAM& Old : LoadPrograms(Root))
        if (std::none_of(New.begin(), New.end(), [&](const PROGRAM& p) { return !_wcsicmp(p.Name.c_str(), Old.Name.c_str()); }))
            Good = !RegDeleteTreeW(HKEY_LOCAL_MACHINE, (Root + ProgramsKey + L"\\" + Old.Name).c_str()) && Good;
    for (const PROGRAM& p : New)
    {
        const std::wstring Path = Root + (p.Name.empty() ? GameKey : ProgramsKey + (L"\\" + p.Name));
        HKEY Key;
        // A program stays in the list even if all of its settings are those for all programs.
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path.c_str(), 0, NULL, 0, KEY_WRITE, NULL, &Key, NULL)) { Good = false; continue; }
        RegCloseKey(Key);
        Good = (p.Settings.VSync == AS_FOR_ALL ? RemoveNumber(Path, L"VSync") : WriteNumber(Path, L"VSync", p.Settings.VSync)) && Good;
        Good = (p.Settings.Anisotropy == AS_FOR_ALL ? RemoveNumber(Path, L"Anisotropy") : WriteNumber(Path, L"Anisotropy", p.Settings.Anisotropy)) && Good;
    }
    return Good;
}

#endif