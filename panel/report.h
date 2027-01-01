// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// The text of the information page and of its file: the chip, the driver, the monitors and the PC.
// People send it with a question, so it has no names of users or computers and no serial numbers.
#pragma once
#include "colors.h"
#include "display.h"
#include "programs.h"
#include "../common/igfx_version.h"
#include <d3d9.h>
#include <GL/gl.h>
#include <stdarg.h>
#include <stdio.h>
#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "version.lib")

struct REPORT
{
    std::wstring Text;
    void Title(const wchar_t* Name) { Text += (Text.empty() ? L"" : L"\r\n") + std::wstring(Name) + L"\r\n"; }
    void Line(const wchar_t* Name, const wchar_t* Format, ...)
    {
        wchar_t Value[600];
        va_list List;
        va_start(List, Format);
        _vsnwprintf_s(Value, _TRUNCATE, Format, List);
        va_end(List);
        if (!*Value) return;
        std::wstring Left = L"  " + std::wstring(Name) + (*Name ? L":" : L"");
        Left.resize(Left.size() < 22 ? 22 : Left.size() + 1, L' ');
        Text += Left + Value + L"\r\n";
    }
};

inline const wchar_t* ChipName(UINT32 Device)
{
    switch (Device)
    {
        case 0x2582: return L"GMA 900 (82915G)";
        case 0x258A: return L"GMA 900 (E7221)";
        case 0x2592: return L"GMA 900 (82915GM, mobile)";
        case 0x2772: return L"GMA 950 (82945G)";
        case 0x27A2: return L"GMA 950 (82945GM, mobile)";
        case 0x27AE: return L"GMA 950 (82945GME, mobile)";
        case 0x29C2: return L"GMA 3100 (G31 or G33)";
        case 0x29B2: return L"GMA 3100 (Q35)";
        case 0x29D2: return L"GMA 3100 (Q33)";
        case 0xA001: return L"GMA 3150 (Atom D400 or D500)";
        case 0xA011: return L"GMA 3150 (Atom N400, mobile)";
        case 0x2972: return L"GMA 3000 (82946GZ)";
        case 0x2992: return L"GMA 3000 (82Q963 or 82Q965)";
        case 0x29A2: return L"GMA X3000 (82G965)";
        case 0x2982: return L"GMA X3500 (82G35)";
        case 0x2A02: return L"GMA X3100 (82GM965, mobile)";
        case 0x2A12: return L"GMA X3100 (82GME965, mobile)";
        case 0x2A42: return L"GMA 4500MHD (82GM45, mobile)";
        case 0x0042: return L"HD Graphics (Westmere)";
        case 0x0046: return L"HD Graphics (Westmere, mobile)";
        case 0x2E02: return L"GMA X4500 (4 series)";
        case 0x2E12: return L"GMA X4500 (82Q43 or 82Q45)";
        case 0x2E22: return L"GMA X4500 (82G43 or 82G45)";
        case 0x2E32: return L"GMA X4500 (82G41)";
        case 0x2E42: case 0x2E92: return L"GMA X4500 (82B43)";
    }
    return L"unknown";
}

inline std::wstring RegText(const wchar_t* Key, const wchar_t* Name)
{
    wchar_t Text[256] = L"";
    DWORD Size = sizeof(Text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_REG_SZ, NULL, Text, &Size)) return L"";
    std::wstring s = Text;
    s.erase(0, s.find_first_not_of(L' '));
    while (!s.empty() && s.back() == L' ') s.pop_back();
    return s;
}

inline std::wstring Join(const std::wstring& a, const std::wstring& b) { return a.empty() || b.empty() ? a + b : a + L" " + b; }

inline std::wstring FileVersion(const wchar_t* Name)
{
    wchar_t Path[MAX_PATH];
    if (!GetSystemDirectoryW(Path, MAX_PATH - 40)) return L"";
    wcscat_s(Path, Name);
    DWORD Unused = 0;
    std::vector<BYTE> Data(GetFileVersionInfoSizeW(Path, &Unused));
    VS_FIXEDFILEINFO* v = NULL;
    UINT Size = 0;
    if (Data.empty() || !GetFileVersionInfoW(Path, 0, (DWORD)Data.size(), Data.data()) || !VerQueryValueW(Data.data(), L"\\", (void**)&v, &Size) || !v) return L"";
    wchar_t Text[64];
    swprintf_s(Text, L"%u.%u.%u.%u", HIWORD(v->dwFileVersionMS), LOWORD(v->dwFileVersionMS), HIWORD(v->dwFileVersionLS), LOWORD(v->dwFileVersionLS));
    return Text;
}

inline void ReportDirect3D(REPORT* r, const DISPLAY& d)
{
    const HMODULE Library = LoadLibraryW(L"d3d9.dll");
    const auto Create = Library ? (IDirect3D9*(WINAPI*)(UINT))GetProcAddress(Library, "Direct3DCreate9") : NULL;
    if (IDirect3D9* p = Create ? Create(D3D_SDK_VERSION) : NULL)
    {
        for (UINT i = 0; i < p->GetAdapterCount(); ++i)
        {
            D3DADAPTER_IDENTIFIER9 Who = {};
            D3DCAPS9 c = {};
            if (p->GetAdapterIdentifier(i, 0, &Who) < 0 || std::wstring(Who.DeviceName, Who.DeviceName + strlen(Who.DeviceName)) != d.Any || p->GetDeviceCaps(i, D3DDEVTYPE_HAL, &c) < 0) continue;
            r->Line(L"Direct3D 9", L"pixel shader %u.%u, vertex shader %u.%u, textures up to %u x %u", D3DSHADER_VERSION_MAJOR(c.PixelShaderVersion), D3DSHADER_VERSION_MINOR(c.PixelShaderVersion),
                    D3DSHADER_VERSION_MAJOR(c.VertexShaderVersion), D3DSHADER_VERSION_MINOR(c.VertexShaderVersion), c.MaxTextureWidth, c.MaxTextureHeight);
            break;
        }
        p->Release();
    }
    if (Library) FreeLibrary(Library);
}

inline void ReportOpenGl(REPORT* r)
{
    const HWND Window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, NULL, NULL, NULL, NULL);
    const HDC Dc = Window ? GetDC(Window) : NULL;
    PIXELFORMATDESCRIPTOR f = { sizeof(f), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    const int Format = Dc ? ChoosePixelFormat(Dc, &f) : 0;
    if (Format && SetPixelFormat(Dc, Format, &f))
        if (const HGLRC Context = wglCreateContext(Dc))
        {
            if (wglMakeCurrent(Dc, Context))
            {
                const char* Version = (const char*)glGetString(GL_VERSION);
                const char* Renderer = (const char*)glGetString(GL_RENDERER);
                r->Line(L"OpenGL", L"%hs", Version ? Version : "");
                r->Line(L"", L"%hs", Renderer ? Renderer : "");
                wglMakeCurrent(NULL, NULL);
            }
            wglDeleteContext(Context);
        }
    if (Dc) ReleaseDC(Window, Dc);
    if (Window) DestroyWindow(Window);
}

inline void ReportMonitor(REPORT* r, const DISPLAY& d, int Number)
{
    wchar_t Name[200];
    swprintf_s(Name, L"Monitor %d: %.150s", Number, d.Name.c_str());
    r->Title(Name);
    const IGFX_DISPLAY& n = d.Now;
    if (!(n.State & IGFX_DISPLAY_CONNECTED)) { r->Line(L"State", L"not connected"); return; }
    const IGFX_TIMING& t = n.Timing;
    DEVMODEW m;
    if (!(n.State & IGFX_DISPLAY_SHOWN)) r->Line(L"State", L"connected, but Windows does not use it");
    else
    {
        if (CurrentMode(d, &m)) r->Line(L"Desktop", L"%u x %u, %u bits%s", m.dmPelsWidth, m.dmPelsHeight, m.dmBitsPerPel, n.State & IGFX_DISPLAY_CLONE ? L", the same on two monitors" : L"");
        r->Line(L"Signal", L"%u x %u, %.3f Hz%s, %.2f kHz, %.3f MHz", t.HActive, t.VActive, RefreshOf(t), IsInterlaced(t) ? L" interlaced" : L"", LineRateOf(t), t.ClockKHz / 1000.0);
        r->Line(L"Pixels in a line", L"%u, sync %u to %u, total %u, %s", t.HActive, t.HSyncStart, t.HSyncEnd, t.HTotal, t.Flags & IGFX_TIMING_HSYNC_POSITIVE ? L"positive" : L"negative");
        r->Line(L"Lines", L"%u, sync %u to %u, total %u, %s", t.VActive, t.VSyncStart, t.VSyncEnd, t.VTotal, t.Flags & IGFX_TIMING_VSYNC_POSITIVE ? L"positive" : L"negative");
        if (t.Left | t.Right | t.Top | t.Bottom) r->Line(L"Black borders", L"left %u, right %u, top %u, bottom %u", t.Left, t.Right, t.Top, t.Bottom);
    }
    if (n.State & IGFX_DISPLAY_EDID)
    {
        const UINT8* e = n.Edid;
        const unsigned Id = e[8] << 8 | e[9];
        r->Line(L"Maker and product", L"%c%c%c %02X%02X, made in %u", (Id >> 10 & 31) + 64, (Id >> 5 & 31) + 64, (Id & 31) + 64, e[11], e[10], 1990 + e[17]);
        if (e[21] && e[22]) r->Line(L"Size", L"%u x %u cm", e[21], e[22]);
        const unsigned Clock = e[54] | e[55] << 8;
        if (Clock) r->Line(L"Best resolution", L"%u x %u, %.2f MHz", e[56] | (e[58] & 0xF0) << 4, e[59] | (e[61] & 0xF0) << 4, Clock / 100.0);
        for (int i = 54; i < 126; i += 18)
            if (!e[i] && !e[i + 1] && !e[i + 2] && e[i + 3] == 0xFD) r->Line(L"Limits", L"%u to %u Hz, %u to %u kHz, %u MHz", e[i + 5], e[i + 6], e[i + 7], e[i + 8], e[i + 9] * 10);
    }
    else r->Line(L"Monitor data", L"none (no EDID)");
    for (UINT32 i = 0; i < n.Settings.Count && i < IGFX_CUSTOM_MODES; ++i)
    {
        const IGFX_TIMING& o = n.Settings.Modes[i];
        r->Line(i ? L"" : L"Own resolutions", L"%u x %u, %.2f Hz%s, %.2f MHz, signal of %u x %u", WidthOf(o), HeightOf(o), RefreshOf(o), IsInterlaced(o) ? L" interlaced" : L"", o.ClockKHz / 1000.0, o.HActive, o.VActive);
    }
    static const wchar_t* const Scalings[] = { L"keep the aspect ratio", L"fill the screen", L"original size", L"by the monitor" };
    if (n.Settings.Scaling || (n.State & IGFX_DISPLAY_SCALED))
        r->Line(L"Scaling", L"%s%s", Scalings[n.Settings.Scaling & 3], n.State & IGFX_DISPLAY_SCALED ? L", active now" : L"");
    for (unsigned i = 0; i < IGFX_COLORS && n.Colors.Sliders[0].Gamma; ++i)
    {
        static const wchar_t* const Names[IGFX_COLORS] = { L"Red", L"Green", L"Blue" };
        const IGFX_COLOR_SLIDERS& s = n.Colors.Sliders[i];
        const bool Same = SameSliders(s, n.Colors.Sliders[1]) && SameSliders(s, n.Colors.Sliders[2]);
        r->Line(!i && Same ? L"Colors" : Names[i], L"brightness %d, contrast %d, gamma %.2f", s.Brightness, s.Contrast, s.Gamma / 100.0);
        if (!i && Same) break;
    }
    if (n.Port == IGFX_PORT_TV)
    {
        static const wchar_t* const Formats[] = { L"NTSC", L"NTSC (Japan)", L"PAL", L"SECAM" };
        static const wchar_t* const Component[] = { L"480i or 576i", L"480p or 576p", L"720p", L"1080i" };
        r->Line(L"TV standard", L"%s, component video with %s", Formats[n.Tv.Format & 3], Component[n.Tv.Component & 3]);
    }
}

inline std::wstring MakeReport(const std::vector<DISPLAY>& Displays, int Saturation)
{
    REPORT r;
    SYSTEMTIME Time;
    GetLocalTime(&Time);
    r.Title(L"Fri915 (OpenIntelWDDM)");
    r.Line(L"Report", L"%04u-%02u-%02u %02u:%02u", Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute);
    r.Line(L"Control panel", L"%hs", IGFX_VERSION_STR);

    r.Title(L"Computer");
    static const wchar_t* const Bios = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    static const wchar_t* const Windows = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    r.Line(L"Model", L"%s", Join(RegText(Bios, L"SystemManufacturer"), RegText(Bios, L"SystemProductName")).c_str());
    r.Line(L"Motherboard", L"%s", Join(RegText(Bios, L"BaseBoardManufacturer"), RegText(Bios, L"BaseBoardProduct")).c_str());
    const std::wstring Date = RegText(Bios, L"BIOSReleaseDate");
    r.Line(L"BIOS version", L"%s", Join(RegText(Bios, L"BIOSVersion"), Date.empty() ? L"" : L"(" + Date + L")").c_str());
    SYSTEM_INFO System;
    GetNativeSystemInfo(&System);
    std::wstring Cpu = RegText(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    for (const wchar_t* Mark : { L"(R)", L"(TM)" })
        for (size_t i; (i = Cpu.find(Mark)) != std::wstring::npos;) Cpu.replace(i, wcslen(Mark), L" ");
    for (size_t i; (i = Cpu.find(L"  ")) != std::wstring::npos;) Cpu.erase(i, 1); // Intel fills it up with spaces.
    r.Line(L"CPU", L"%s, %u threads", Cpu.c_str(), System.dwNumberOfProcessors);
    MEMORYSTATUSEX Memory = { sizeof(Memory) };
    if (GlobalMemoryStatusEx(&Memory)) r.Line(L"Memory", L"%llu MB", Memory.ullTotalPhys / (1024 * 1024));
    std::wstring Name = RegText(Windows, L"ProductName");
    const std::wstring Build = RegText(Windows, L"CurrentBuildNumber");
    if (_wtoi(Build.c_str()) >= 22000 && !Name.compare(0, 10, L"Windows 10")) Name[9] = L'1'; // Windows 11 still says 10 there.
    r.Line(L"OS version", L"%s, build %s, %u bits", Join(Name, RegText(Windows, L"CSDVersion")).c_str(), Build.c_str(), System.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? 64 : 32);
    if (!Displays.empty()) r.Line(L"GPU driver version", L"%s", FileVersion(L"\\drivers\\igfxkmd.sys").c_str());

    r.Title(L"Graphics");
    if (Displays.empty()) r.Line(L"Driver", L"No monitor uses the Fri915 driver, or its version is too old.");
    else
    {
        const DISPLAY& d = Displays[0];
        const IGFX_DISPLAY& n = d.Now;
        ADAPTER a = {};
        const bool Known = AskAdapter(d, &a);
        DISPLAY_DEVICEW Device = { sizeof(Device) };
        for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &Device, 0) && d.Any != Device.DeviceName; ++i);
        if (d.Any == Device.DeviceName) r.Line(L"Name", L"%s", Device.DeviceString);
        if (Known)
        {
            r.Line(L"Chip", L"%s", ChipName(a.Info.DeviceId));
            r.Line(L"PCI", L"vendor %04X, device %04X, revision %02X", a.Info.VendorId, a.Info.DeviceId, a.Info.RevisionId);
        }
        r.Line(L"Core clock", L"%u MHz, pixel clock up to %u MHz", n.CoreClockKHz / 1000, n.MaxClockKHz / 1000);
        r.Line(L"Direct3D driver", L"%s", FileVersion(sizeof(void*) == 8 ? L"\\igfxumd64.dll" : L"\\igfxumd32.dll").c_str());
        r.Line(L"OpenGL driver", L"%s", FileVersion(sizeof(void*) == 8 ? L"\\igfxicd64.dll" : L"\\igfxicd32.dll").c_str());
        if (a.Wddm) r.Line(L"Driver model", L"WDDM %u.%u", a.Wddm / 1000, a.Wddm % 1000 / 100);
        ReportDirect3D(&r, d);
        ReportOpenGl(&r);
        if (Known)
        {
            const UINT64 Mb = 1024 * 1024;
            r.Line(L"Memory", L"%llu MB of its own, %llu MB shared with programs", (a.Dedicated + a.System) / Mb, a.Shared / Mb);
            r.Line(L"Aperture", L"%u MB", a.Info.ApertureSize / (1024 * 1024));
            std::wstring s;
            if (a.Info.Features & IGFX_FEATURE_VIDEO) s += L"MPEG-2 decoder, ";
            if (a.Info.Features & IGFX_FEATURE_OVERLAY) s += L"video overlay, ";
            if (a.Info.Features & IGFX_FEATURE_TILES) s += L"tiled surfaces, ";
            if (a.Info.Features & IGFX_FEATURE_SCALED) s += L"one fixed signal, ";
            if (!s.empty()) r.Line(L"In use", L"%s", s.substr(0, s.size() - 2).c_str());
        }
        auto Saves = [](UINT32 f) { return !f ? L"none" : f == IGFX_SAVE_SELF_REFRESH ? L"memory sleep" : f == IGFX_SAVE_DIMMING ? L"dimming" : L"memory sleep and dimming"; };
        r.Line(L"Power saving", n.SavingCan ? L"can do %s, turned on: %s, working now: %s" : L"none on this chip", Saves(n.SavingCan), Saves(n.Saving.Features), Saves(n.SavingNow));
        if (Saturation != 100) r.Line(L"Saturation", L"%d %%", Saturation);
        const VIDEO_SETTINGS v = LoadVideo();
        if (!(v == PlainVideo)) r.Line(L"Videos", L"brightness %d, contrast %d %%, hue %d, saturation %d %%, noise reduction %d %%, sharpness %d %%, film %s",
                                      v.Brightness, v.Contrast, v.Hue, v.Saturation, v.Noise, v.Sharpness, v.Film ? L"on" : L"off");
        for (const PROGRAM& p : LoadPrograms())
        {
            auto Text = [](int Value, const wchar_t* First, const wchar_t* Second) { return Value == AS_FOR_ALL ? std::wstring(L"as for all programs") : !Value ? L"program decides" : Value == 1 ? First : Second ? Second : std::to_wstring(Value) + L"x"; };
            if (!p.Name.empty() || p.Settings.VSync || p.Settings.Anisotropy)
                r.Line(p.Name.empty() ? L"3D programs" : p.Name.c_str(), L"vertical sync: %s, anisotropic filtering: %s", Text(p.Settings.VSync, L"off", L"on").c_str(), Text(p.Settings.Anisotropy, L"off", NULL).c_str());
        }
    }
    for (size_t i = 0; i < Displays.size(); ++i) ReportMonitor(&r, Displays[i], (int)i + 1);

    return r.Text;
}

// UTF-8, and the mark at the start helps the Notepad of Windows 7.
inline bool SaveReport(const wchar_t* Path, const std::wstring& Text)
{
    std::string Bytes(WideCharToMultiByte(CP_UTF8, 0, Text.c_str(), (int)Text.size(), NULL, 0, NULL, NULL), 0);
    WideCharToMultiByte(CP_UTF8, 0, Text.c_str(), (int)Text.size(), &Bytes[0], (int)Bytes.size(), NULL, NULL);
    Bytes.insert(0, "\xEF\xBB\xBF");
    const HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE) return false;
    DWORD Written = 0;
    const bool Good = WriteFile(File, Bytes.data(), (DWORD)Bytes.size(), &Written, NULL) && Written == Bytes.size();
    CloseHandle(File);
    return Good;
}
