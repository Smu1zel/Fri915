// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Saturation of the whole desktop. Windows does it while it puts the desktop together, the way its
// magnifier inverts colors: it needs Windows 7 with Aero or later, covers all monitors, and leaves programs
// alone that own the screen. It lasts as long as the process that asked for it, so a second copy
// of this program waits in the background, started at logon only while the setting is not 100 %.
#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "colors.h"
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

#define SATURATION_CLASS L"Fri915Saturation"
#define SATURATION_SWITCH L"/saturation"
#define WM_SATURATION (WM_APP + 1) // Shows wParam until the window lParam is gone. Without one, what is saved.

static const wchar_t* const SaturationKey = L"SOFTWARE\\Fri915";
static const wchar_t* const RunKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* const RunName = L"Fri915 saturation";

// Vista has Aero, but neither of the two functions of SetSaturation.
inline bool WindowsSaturates()
{
    if (GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetMagnificationDesktopColorEffect")) return true;
    const HMODULE Library = LoadLibraryW(L"magnification.dll");
    const bool Good = Library && GetProcAddress(Library, "MagSetFullscreenColorEffect");
    if (Library) FreeLibrary(Library);
    return Good;
}

inline bool CanSaturate()
{
    if (!WindowsSaturates()) return false;
    BOOL On = FALSE;
    const HMODULE Dwm = LoadLibraryW(L"dwmapi.dll");
    const auto Ask = Dwm ? (HRESULT(WINAPI*)(BOOL*))GetProcAddress(Dwm, "DwmIsCompositionEnabled") : NULL;
    const bool Good = Ask && Ask(&On) >= 0 && On;
    if (Dwm) FreeLibrary(Dwm);
    return Good;
}

#ifdef FRI915_PANEL_DEMO
static int g_DemoSaturation = 100;
inline int SavedSaturation() { return g_DemoSaturation; }
inline void PreviewSaturation(HWND, int) {}
inline void ForgetSaturation() {}
inline bool SaveSaturation(int Percent) { g_DemoSaturation = Percent; return true; }
#else

inline int SavedSaturation()
{
    DWORD Value = 100, Size = sizeof(Value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, SaturationKey, L"Saturation", RRF_RT_REG_DWORD, NULL, &Value, &Size)) return 100;
    return Clamp((int)Value, 0, 200);
}

// ---- The copy in the background ----

inline bool SetSaturation(int Percent)
{
    COLOR_MATRIX m = SaturationMatrix(Percent);
    typedef BOOL(WINAPI* SET)(COLOR_MATRIX*);
    // Windows 7 has it only here, and later versions have a public function.
    static const SET Old = (SET)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetMagnificationDesktopColorEffect");
    static SET New = NULL;
    static bool Looked = false;
    if (!Looked)
    {
        Looked = true;
        const HMODULE Library = LoadLibraryW(L"magnification.dll");
        const auto Start = Library ? (BOOL(WINAPI*)())GetProcAddress(Library, "MagInitialize") : NULL;
        // Windows 7 wants this as well, or refuses with ERROR_NOT_READY.
        if (Start && Start()) New = (SET)GetProcAddress(Library, "MagSetFullscreenColorEffect");
    }
    return New ? New(&m) != FALSE : Old && Old(&m);
}

inline LRESULT CALLBACK SaturationProc(HWND Window, UINT Message, WPARAM w, LPARAM l)
{
    static int Wanted = 100, Tries;
    static HWND Panel;
    auto Show = [&]
    {
        // At logon Aero may not be there yet.
        if (SetSaturation(Wanted)) Tries = 0;
        else if (++Tries < 30) SetTimer(Window, 1, 1000, NULL);
    };
    switch (Message)
    {
        case WM_CREATE:
            Wanted = SavedSaturation();
            if (Wanted != 100) Show();
            return 0;
        case WM_SATURATION:
            Panel = (HWND)l;
            Wanted = Panel ? Clamp((int)w, 0, 200) : SavedSaturation();
            Tries = 0;
            Show();
            if (Panel) SetTimer(Window, 2, 1000, NULL);
            else { KillTimer(Window, 2); if (Wanted == 100) DestroyWindow(Window); }
            return 0;
        case WM_TIMER:
            if (w == 1) { KillTimer(Window, 1); Show(); }
            // The panel ended without a word.
            else if (!IsWindow(Panel)) PostMessageW(Window, WM_SATURATION, 0, 0);
            return 0;
        case 0x031E: // WM_DWMCOMPOSITIONCHANGED, on Windows 7
        case WM_DISPLAYCHANGE:
            Tries = 0;
            if (Wanted != 100) SetTimer(Window, 1, 500, NULL);
            return 0;
        case WM_CLOSE:
            DestroyWindow(Window);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(Window, Message, w, l);
}

inline int RunSaturation(HINSTANCE Instance, bool Preview)
{
    if (FindWindowW(SATURATION_CLASS, NULL) || (!Preview && SavedSaturation() == 100)) return 0;
    WNDCLASSW c = {};
    c.lpfnWndProc = SaturationProc;
    c.hInstance = Instance;
    c.lpszClassName = SATURATION_CLASS;
    RegisterClassW(&c);
    // Never visible, but not a message window. Those do not hear about Aero.
    if (!CreateWindowExW(WS_EX_TOOLWINDOW, SATURATION_CLASS, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, Instance, NULL)) return 1;
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m);
    return 0;
}

// ---- What the panel does with it ----

inline std::wstring OwnPath()
{
    wchar_t Path[MAX_PATH] = L"";
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    return Path;
}

// With the rights of the desktop, not with those of the administrator
inline void StartSaturation()
{
    std::wstring Line = L"\"" + OwnPath() + L"\" " SATURATION_SWITCH L" preview";
    STARTUPINFOW Start = { sizeof(Start) };
    PROCESS_INFORMATION p = {};
    DWORD Id = 0;
    HANDLE Token = NULL, Own = NULL;
    GetWindowThreadProcessId(GetShellWindow(), &Id);
    const HANDLE Shell = Id ? OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Id) : NULL;
    const bool Started = Shell && OpenProcessToken(Shell, TOKEN_DUPLICATE, &Token) &&
        DuplicateTokenEx(Token, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID, NULL, SecurityImpersonation, TokenPrimary, &Own) &&
        CreateProcessWithTokenW(Own, 0, NULL, &Line[0], 0, NULL, NULL, &Start, &p);
    for (HANDLE h : { Shell, Token, Own }) if (h) CloseHandle(h);
    if (!Started) return;
    WaitForInputIdle(p.hProcess, 3000);
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
}

inline void PreviewSaturation(HWND Panel, int Percent)
{
    HWND Window = FindWindowW(SATURATION_CLASS, NULL);
    if (!Window)
    {
        StartSaturation();
        for (int i = 0; i < 20 && !Window; ++i)
        {
            Window = FindWindowW(SATURATION_CLASS, NULL);
            if (!Window) Sleep(50);
        }
    }
    if (Window) PostMessageW(Window, WM_SATURATION, Percent, (LPARAM)Panel);
}

// Back to what is saved
inline void ForgetSaturation()
{
    if (const HWND Window = FindWindowW(SATURATION_CLASS, NULL)) PostMessageW(Window, WM_SATURATION, 0, 0);
}

inline bool SaveSaturation(int Percent)
{
    const DWORD Value = Percent;
    const std::wstring Line = L"\"" + OwnPath() + L"\" " SATURATION_SWITCH;
    bool Good;
    if (Percent == 100)
    {
        const LONG a = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, SaturationKey, L"Saturation"), b = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, RunKey, RunName);
        Good = (!a || a == ERROR_FILE_NOT_FOUND) && (!b || b == ERROR_FILE_NOT_FOUND);
    }
    else Good = !RegSetKeyValueW(HKEY_LOCAL_MACHINE, SaturationKey, L"Saturation", REG_DWORD, &Value, sizeof(Value)) &&
                !RegSetKeyValueW(HKEY_LOCAL_MACHINE, RunKey, RunName, REG_SZ, Line.c_str(), (DWORD)(Line.size() + 1) * sizeof(wchar_t));
    ForgetSaturation();
    return Good;
}

#endif
