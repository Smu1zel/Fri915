// fri915-panel.exe without the driver (MS-PL), to look at its windows on any PC. Nothing on the
// screen changes. It plays a DVI monitor, a TV and a laptop screen. See panel.cpp for the command.
#pragma once
#include "display.h"
#include "light.h"

static std::vector<DISPLAY> g_Demo;
static std::vector<DEVMODEW> g_DemoModes[3];
static DEVMODEW g_DemoNow[3];
static IGFX_MONITOR_SETTINGS g_DemoSettings[3];
static IGFX_TV_SETTINGS g_DemoTv;
static IGFX_SAVING_SETTINGS g_DemoSaving;
static IGFX_COLOR_SETTINGS g_DemoColors[3];

static DEVMODEW DemoMode(unsigned w, unsigned h, unsigned Bits, unsigned Hz, bool Interlaced = false)
{
    DEVMODEW m = {};
    m.dmSize = sizeof(m);
    m.dmPelsWidth = w;
    m.dmPelsHeight = h;
    m.dmBitsPerPel = Bits;
    m.dmDisplayFrequency = Interlaced ? Hz / 2 : Hz; // As Windows does it
    m.dmDisplayFlags = Interlaced ? DM_INTERLACED : 0;
    return m;
}

std::vector<DISPLAY> ReadDisplays()
{
    if (g_Demo.empty())
    {
        static const UINT8 Text[2][18] = { { 0, 0, 0, 0xFC, 0, 'E', 'x', 'a', 'm', 'p', 'l', 'e', ' ', '2', '4', 10, 32, 32 },
                                           { 0, 0, 0, 0xFD, 0, 50, 76, 30, 81, 17, 0, 10, 32, 32, 32, 32, 32, 32 } };
        for (int i = 0; i < 3; ++i)
        {
            DISPLAY d = {};
            d.Device = L"\\\\.\\DISPLAY" + std::to_wstring(i + 1);
            d.Now.Monitor = i;
            d.Now.Monitors = 3;
            d.Now.Port = i == 0 ? IGFX_PORT_DVI : i == 1 ? IGFX_PORT_TV : IGFX_PORT_PANEL;
            d.Now.State = IGFX_DISPLAY_CONNECTED | IGFX_DISPLAY_SHOWN | (i == 0 ? IGFX_DISPLAY_EDID : 0) | (i == 2 ? IGFX_DISPLAY_FIXED : 0);
            d.Now.Cable = i == 1 ? 3 : 0;
            d.Now.TvControls = i == 1 ? 0xFF & ~IGFX_TV_HUE : 0;
            d.Now.MaxClockKHz = 200000;
            memcpy(d.Now.Edid + 54, Text, sizeof(Text));
            d.Name = NameOf(d.Now);
            g_Demo.push_back(d);
            for (unsigned Bits : { 16u, 32u })
            {
                g_DemoModes[i].push_back(DemoMode(800, 600, Bits, 60));
                g_DemoModes[i].push_back(DemoMode(1024, 768, Bits, 60));
                if (i) continue;
                g_DemoModes[i].push_back(DemoMode(1920, 1080, Bits, 60, true));
                g_DemoModes[i].push_back(DemoMode(1920, 1080, Bits, 60));
            }
            g_DemoNow[i] = g_DemoModes[i].back();
        }
    }
    for (int i = 0; i < 3; ++i)
    {
        IGFX_DISPLAY& n = g_Demo[i].Now;
        n.Settings = g_DemoSettings[i];
        n.Tv = g_DemoTv;
        n.SavingCan = IGFX_SAVE_SELF_REFRESH | IGFX_SAVE_DIMMING;
        n.SavingNow = g_DemoSaving.Features & IGFX_SAVE_DIMMING; // Three monitors are too many for the other one.
        n.Saving = g_DemoSaving;
        n.Colors = g_DemoColors[i];
        n.CoreClockKHz = 400000;
        const DEVMODEW& m = g_DemoNow[i];
        n.Timing = Calculate(METHOD_AUTO, m.dmPelsWidth, m.dmPelsHeight, ShownRate(m), true, IsInterlaced(m));
        for (UINT32 k = 0; k < n.Settings.Count; ++k)
            if (WidthOf(n.Settings.Modes[k]) == m.dmPelsWidth && HeightOf(n.Settings.Modes[k]) == m.dmPelsHeight &&
                IsInterlaced(n.Settings.Modes[k]) == IsInterlaced(m)) n.Timing = n.Settings.Modes[k];
    }
    return g_Demo;
}

bool ReadAgain(DISPLAY* d) { *d = ReadDisplays()[d->Now.Monitor]; return true; }
bool CurrentMode(const DISPLAY& d, DEVMODEW* m) { *m = g_DemoNow[d.Now.Monitor]; return true; }

std::vector<DEVMODEW> ModesOf(const DISPLAY& d)
{
    std::vector<DEVMODEW> List = g_DemoModes[d.Now.Monitor];
    const IGFX_MONITOR_SETTINGS& s = g_DemoSettings[d.Now.Monitor];
    for (UINT32 i = 0; i < s.Count; ++i)
        for (unsigned Bits : { 16u, 32u }) List.push_back(DemoMode(WidthOf(s.Modes[i]), HeightOf(s.Modes[i]), Bits, (unsigned)(RefreshOf(s.Modes[i]) + 0.5), IsInterlaced(s.Modes[i])));
    return List;
}

NTSTATUS AskMonitor(const DISPLAY& d, IGFX_DISPLAY* Request)
{
    const UINT32 Command = Request->Command, i = d.Now.Monitor;
    const bool NewList = memcmp(&g_DemoSettings[i], &Request->Settings, sizeof(Request->Settings)) != 0;
    if (Command == IGFX_DISPLAY_SET)
    {
        g_DemoSettings[i] = Request->Settings;
        if (i == 1) g_DemoTv = Request->Tv;
        g_DemoSaving = Request->Saving;
        g_DemoColors[i] = Request->Colors;
    }
    *Request = ReadDisplays()[i].Now;
    Request->Command = Command;
    Request->Replugged = Command == IGFX_DISPLAY_SET && NewList && i != 1;
    return 0;
}

bool AskAdapter(const DISPLAY&, ADAPTER* a)
{
    *a = { { 0x8086, 0x29B2, 2, 3, 200 << 20, IGFX_FEATURE_TILES | IGFX_FEATURE_VIDEO | IGFX_FEATURE_OVERLAY }, 1100, 0, 0, 800ull << 20 };
    return true;
}

// Only the first monitor understands the messages, and it takes its time like a real one.
static LIGHT g_DemoLights[LIGHT_COUNT] = { { 55, 100 }, { 50, 100 } };
LIGHT_STATE ReadLights(const std::wstring& Device, LIGHT Lights[LIGHT_COUNT])
{
    Sleep(100);
    if (Device != L"\\\\.\\DISPLAY1") return LIGHT_MISSING;
    memcpy(Lights, g_DemoLights, sizeof(g_DemoLights));
    return LIGHT_READY;
}
bool WriteLight(const std::wstring& Device, int Which, int Value)
{
    Sleep(50);
    if (Device != L"\\\\.\\DISPLAY1") return false;
    g_DemoLights[Which].Value = Value;
    return true;
}

LONG SetWindowsMode(const DISPLAY& d, DEVMODEW* m, DWORD)
{
    if (m) g_DemoNow[d.Now.Monitor] = *m;
    return DISP_CHANGE_SUCCESSFUL;
}
