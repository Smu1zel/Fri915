// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What fri915-panel.exe does, on the real chip: another refresh rate, borders, a moved picture, a
// new size, and that all of it goes back without a confirmation. Then what follows the sliders: the
// position inside the borders and the colors. Needs an administrator. The screens flicker, and
// everything is as before at the end.
//   custom-check [monitor]         all steps, for one monitor or for all
//   custom-check show N W H Hz P   shows a mode on monitor N with P % of the signal, until a key or 20 s.
//                                  "60i" makes it interlaced, with 60 fields per second.
//   custom-check show N W H Hz P "sleep-check 15 1"   runs that instead, and looks at the signal afterwards
//   custom-check list              what the driver says
// cl /nologo /W4 /O2 /EHsc /MT /DUNICODE /D_UNICODE /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 custom-check.cpp
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#include "../panel/display.h"
#include "../panel/colors.h"
#include <algorithm>
#include <stdio.h>
#include <conio.h>

static int Checks, Failures;
static std::string Case;
static void Check(bool Ok, const char* What, double a = 0, double b = 0)
{
    ++Checks;
    if (!Ok) { ++Failures; printf("FAIL %s: %s (%g, %g)\n", Case.c_str(), What, a, b); }
}

static const char* const Results[] = { "kept", "reverted", "not admin", "refused", "no mode", "Windows", "gone" };

static void Print(const DISPLAY& d)
{
    DEVMODEW m;
    const bool On = CurrentMode(d, &m);
    const IGFX_TIMING& t = d.Now.Timing;
    printf("monitor %u of %u, %ls, %ls: port %u, state %x, %u own modes, at most %u kHz\n", d.Now.Monitor, d.Now.Monitors, d.Device.empty() ? L"no picture" : d.Device.c_str(),
           d.Name.c_str(), d.Now.Port, d.Now.State, d.Now.Settings.Count, d.Now.MaxClockKHz);
    printf("  power saving: can %x, wanted %x, works %x\n", d.Now.SavingCan, d.Now.Saving.Features, d.Now.SavingNow);
    if (On) printf("  Windows: %lux%lu %lu Hz %lu bits. Signal: %u kHz, %u %u %u %u, %u %u %u %u, borders %u %u %u %u, %.2f Hz%s\n", m.dmPelsWidth, m.dmPelsHeight, m.dmDisplayFrequency, m.dmBitsPerPel,
                   t.ClockKHz, t.HActive, t.HSyncStart, t.HSyncEnd, t.HTotal, t.VActive, t.VSyncStart, t.VSyncEnd, t.VTotal, t.Left, t.Right, t.Top, t.Bottom, RefreshOf(t), IsInterlaced(t) ? " interlaced" : "");
}

// Finds out whether the whole PC was busy when a picture came late.
static volatile LONG Watching;
static double Stood;
static DWORD WINAPI Watch(void*)
{
    LARGE_INTEGER Before, Now, Frequency;
    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Before);
    while (Watching)
    {
        Sleep(1);
        QueryPerformanceCounter(&Now);
        Stood = std::max(Stood, (Now.QuadPart - Before.QuadPart) * 1000.0 / Frequency.QuadPart);
        Before = Now;
    }
    return 0;
}

// The rate at which the chip really shows pictures
static double Measure(const DISPLAY& d)
{
    const HDC Dc = CreateDCW(NULL, d.Device.c_str(), NULL, NULL);
    D3DKMT_OPENADAPTERFROMHDC Open = {};
    Open.hDc = Dc;
    const bool Good = Dc && D3DKMTOpenAdapterFromHdc(&Open) >= 0;
    if (Dc) DeleteDC(Dc);
    if (!Good) return 0;
    D3DKMT_WAITFORVERTICALBLANKEVENT Wait = {};
    Wait.hAdapter = Open.hAdapter;
    Wait.VidPnSourceId = Open.VidPnSourceId;
    LARGE_INTEGER Now, Frequency;
    QueryPerformanceFrequency(&Frequency);
    std::vector<double> Times;
    Stood = 0;
    Watching = TRUE;
    const HANDLE Watcher = CreateThread(NULL, 0, Watch, NULL, 0, NULL);
    SetThreadPriority(Watcher, THREAD_PRIORITY_TIME_CRITICAL);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (int i = 0; i < 61 && D3DKMTWaitForVerticalBlankEvent(&Wait) >= 0; ++i)
    {
        QueryPerformanceCounter(&Now);
        Times.push_back(Now.QuadPart * 1000.0 / Frequency.QuadPart);
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    Watching = FALSE;
    WaitForSingleObject(Watcher, INFINITE);
    CloseHandle(Watcher);
    D3DKMT_CLOSEADAPTER Close = { Open.hAdapter };
    D3DKMTCloseAdapter(&Close);
    if (Times.size() < 2) return 0;
    std::vector<double> Gaps;
    for (size_t i = 1; i < Times.size(); ++i) Gaps.push_back(Times[i] - Times[i - 1]);
    std::vector<double> Sorted = Gaps;
    std::sort(Sorted.begin(), Sorted.end());
    for (size_t i = 0; i < Gaps.size(); ++i)
        if (Gaps[i] > Sorted[Sorted.size() / 2] * 1.5) printf("  picture %zu came after %.1f ms, the PC stood still for %.1f ms at most\n", i + 1, Gaps[i], Stood);
    return Gaps.size() * 1000 / (Times.back() - Times.front());
}

struct EXPECTED { IGFX_TIMING Timing; bool Keep, Exact; int Calls; };

static bool Look(void* Context, const DISPLAY& d)
{
    EXPECTED& e = *(EXPECTED*)Context;
    ++e.Calls;
    DEVMODEW m;
    Check(CurrentMode(d, &m) && m.dmPelsWidth == WidthOf(e.Timing) && m.dmPelsHeight == HeightOf(e.Timing), "size for Windows", m.dmPelsWidth, m.dmPelsHeight);
    Check(IsInterlaced(m) == IsInterlaced(e.Timing), "interlaced for Windows", m.dmDisplayFlags);
    Check(RateDistance(m, RefreshOf(e.Timing)) <= 1.01, "rate for Windows", m.dmDisplayFrequency, RefreshOf(e.Timing));
    if (e.Exact && !(d.Now.State & IGFX_DISPLAY_SCALED)) Check(SameTiming(d.Now.Timing, e.Timing), "signal", d.Now.Timing.ClockKHz, e.Timing.ClockKHz);
    const double Hz = Measure(d);
    Check(fabs(Hz - RefreshOf(e.Timing)) < 0.02 * RefreshOf(e.Timing), "measured refresh rate", Hz, RefreshOf(e.Timing));
    printf("  shown: %lux%lu, Windows says %lu Hz, measured %.2f Hz\n", m.dmPelsWidth, m.dmPelsHeight, m.dmDisplayFrequency, Hz);
    return e.Keep;
}

static void Step(const char* Name, DISPLAY* d, const IGFX_TIMING& t, bool Keep)
{
    Case = std::to_string(d->Now.Monitor) + " " + Name;
    printf("%s\n", Case.c_str());
    DEVMODEW Before, After;
    CurrentMode(*d, &Before);
    const DISPLAY Was = *d;
    CHANGE c = NoChange(*d);
    Check(PutTiming(&c.Settings, FindTiming(c.Settings, d->Now.Timing), t), "room in the list");
    c.Width = WidthOf(t);
    c.Height = HeightOf(t);
    c.Bits = Before.dmBitsPerPel;
    c.Hz = RefreshOf(t);
    c.Interlaced = IsInterlaced(t);
    EXPECTED e = { t, Keep, !(d->Now.State & IGFX_DISPLAY_FIXED), 0 };
    const ULONGLONG Start = GetTickCount64();
    const RESULT r = TryChange(d, c, Look, &e);
    printf("  %s after %llu ms\n", Results[r], GetTickCount64() - Start);
    Check(e.Calls == 1 && r == (Keep ? RESULT_KEPT : RESULT_REVERTED), Results[r]);
    if (Keep) return;
    Check(CurrentMode(*d, &After) && SameMode(Before, After), "mode is back", After.dmPelsWidth, After.dmDisplayFrequency);
    Check(!memcmp(&Was.Now.Settings, &d->Now.Settings, sizeof(Was.Now.Settings)), "settings are back", d->Now.Settings.Count);
    Check(SameTiming(Was.Now.Timing, d->Now.Timing), "signal is back", d->Now.Timing.ClockKHz, Was.Now.Timing.ClockKHz);
}

// Everybody else may look but not change.
static void Rights(const DISPLAY& d)
{
    Case = "rights";
    HANDLE Token = NULL, Limited = NULL, Thread = NULL;
    SID_IDENTIFIER_AUTHORITY Nt = SECURITY_NT_AUTHORITY;
    SID_AND_ATTRIBUTES Admins = {};
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins.Sid);
    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Token);
    const bool Made = CreateRestrictedToken(Token, 0, 1, &Admins, 0, NULL, 0, NULL, &Limited) &&
                      DuplicateTokenEx(Limited, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Thread) && SetThreadToken(NULL, Thread);
    Check(Made, "limited token", GetLastError());
    IGFX_DISPLAY r = d.Now;
    r.Command = IGFX_DISPLAY_GET;
    Check(AskMonitor(d, &r) >= 0, "look");
    for (UINT32 Command : { IGFX_DISPLAY_SET, IGFX_DISPLAY_SAVE })
    {
        r.Command = Command;
        const NTSTATUS s = AskMonitor(d, &r);
        Check(s == (NTSTATUS)0xC0000022, "refused", Command, s);
    }
    SetThreadToken(NULL, NULL);

    Case = "wrong requests";
    auto Bad = [&](const char* What, auto Change)
    {
        IGFX_DISPLAY q = d.Now;
        q.Command = IGFX_DISPLAY_SET;
        Change(q);
        Check(AskMonitor(d, &q) < 0, What);
    };
    Bad("monitor", [](IGFX_DISPLAY& q) { q.Monitor = 7; });
    Bad("command", [](IGFX_DISPLAY& q) { q.Command = 3; });
    Bad("count", [](IGFX_DISPLAY& q) { q.Settings.Count = 0xFFFFFFFF; });
    Bad("scaling", [](IGFX_DISPLAY& q) { q.Settings.Scaling = IGFX_SCALE_MONITOR + 1; });
    Bad("empty timing", [](IGFX_DISPLAY& q) { q.Settings.Count = 1; q.Settings.Modes[0] = {}; });
    Bad("interlaced with an even number of lines", [](IGFX_DISPLAY& q) { q.Settings.Count = 1; q.Settings.Modes[0] = *KnownTiming(1920, 1080, 60, true); --q.Settings.Modes[0].VTotal; });
    Bad("clock", [](IGFX_DISPLAY& q) { q.Settings.Count = 1; q.Settings.Modes[0] = CvtTiming(1024, 768, 60, false); q.Settings.Modes[0].ClockKHz = 900000; });
    Bad("version", [](IGFX_DISPLAY& q) { q.Settings.Count = 0xFFFFFFFF; q.Version = 1; });
    Bad("power saving that the chip lacks", [](IGFX_DISPLAY& q) { q.Saving.Features = ~q.SavingCan; });
    Bad("strength", [](IGFX_DISPLAY& q) { q.Saving.Dimming = 3; });
    Bad("brightness", [](IGFX_DISPLAY& q) { q.Colors = MakeColors(50, 0, 100); q.Colors.Sliders[2].Brightness = 101; });
    Bad("contrast", [](IGFX_DISPLAY& q) { q.Colors = MakeColors(0, 50, 100); q.Colors.Sliders[1].Contrast = -101; });
    Bad("gamma", [](IGFX_DISPLAY& q) { q.Colors = MakeColors(0, 0, 200); q.Colors.Sliders[0].Gamma = IGFX_GAMMA_MOST + 1; });
    Bad("one color without a curve", [](IGFX_DISPLAY& q) { q.Colors = MakeColors(0, 0, 200); q.Colors.Sliders[1].Gamma = 0; });
    r = d.Now;
    r.Command = IGFX_DISPLAY_GET;
    Check(AskMonitor(d, &r) >= 0 && !memcmp(&r.Settings, &d.Now.Settings, sizeof(r.Settings)) && !memcmp(&r.Colors, &d.Now.Colors, sizeof(r.Colors)), "nothing changed");
    Check(!memcmp(&r.Saving, &d.Now.Saving, sizeof(r.Saving)) && !(r.Saving.Features & ~r.SavingCan) && !(r.SavingNow & ~r.Saving.Features), "power saving", r.SavingCan, r.SavingNow);
}

// What the panel does while somebody drags a slider or presses an arrow. The monitor must not lose
// its signal for that, so none of it may take long.
static void Follow(const DISPLAY& d)
{
    Case = std::to_string(d.Now.Monitor) + " live";
    const IGFX_TIMING t = d.Now.Timing;
    const double Hz = Measure(d);
    LARGE_INTEGER Start, End, Frequency;
    QueryPerformanceFrequency(&Frequency);
    double Longest = 0, All = 0;
    int Count = 0;
    auto Set = [&](IGFX_DISPLAY* r)
    {
        r->Command = IGFX_DISPLAY_SET;
        QueryPerformanceCounter(&Start);
        const NTSTATUS s = AskMonitor(d, r);
        QueryPerformanceCounter(&End);
        const double Ms = (End.QuadPart - Start.QuadPart) * 1000.0 / Frequency.QuadPart;
        Longest = std::max(Longest, Ms);
        All += Ms;
        ++Count;
        Check(s >= 0 && !r->Replugged, "set", s, r->Replugged);
    };
    for (int i = 0; i < 80; ++i)
    {
        IGFX_DISPLAY r = d.Now;
        const IGFX_TIMING Moved = Adjust(t, 0, 0, i % 4 * 14 - 21, i / 4 % 5 * 6 - 12);
        Check(PutTiming(&r.Settings, FindTiming(r.Settings, t), Moved), "room");
        Set(&r);
        Check(SameTiming(r.Timing, Moved), "signal", r.Timing.Left, r.Timing.Top);
        Sleep(15);
    }
    printf("  %d moves, %.1f ms on average, %.1f at most\n", Count, All / Count, Longest);
    Check(Longest < 60, "no new signal", Longest);
    IGFX_DISPLAY r = d.Now;
    Set(&r);
    Check(SameTiming(r.Timing, t), "back", r.Timing.Left);
    Check(fabs(Measure(d) - Hz) < 0.1, "measured refresh rate", Measure(d), Hz);

    Longest = All = Count = 0;
    for (int i = 0; i <= 80; ++i)
    {
        r = d.Now;
        const IGFX_COLOR_SLIDERS Sliders[IGFX_COLORS] = { { i % 9 * 20 - 80, 0, 100 }, { 0, i % 7 * 20 - 60, 100 }, { 0, 0, 60u + i % 5 * 40 } };
        r.Colors = i == 80 ? d.Now.Colors : MakeColors(Sliders);
        const IGFX_COLOR_SETTINGS Wanted = r.Colors;
        Set(&r);
        Check(!memcmp(&r.Colors, &Wanted, sizeof(Wanted)) && SameTiming(r.Timing, t), "colors", i);
        Sleep(5);
    }
    printf("  %d colors, %.1f ms on average, %.1f at most\n", Count, All / Count, Longest);
    Check(Longest < 60, "no new signal", Longest);
}

// All choices on the list for the scaling, with a picture that is smaller than the screen
static void Scalings(DISPLAY* d, const IGFX_TIMING& Full)
{
    struct LOOK { UINT32 Scaling; const IGFX_TIMING* Full; int Calls; };
    for (UINT32 Scaling = 0; Scaling <= IGFX_SCALE_MONITOR; ++Scaling)
    {
        Case = std::to_string(d->Now.Monitor) + " scaling " + std::to_string(Scaling);
        printf("%s\n", Case.c_str());
        const DISPLAY Was = *d;
        CHANGE c = NoChange(*d);
        c.Settings.Scaling = Scaling;
        c.Width = 1280;
        c.Height = 1024;
        c.Bits = 32;
        c.Hz = 60;
        LOOK l = { Scaling, &Full, 0 };
        const RESULT r = TryChange(d, c, [](void* Context, const DISPLAY& Shown)
        {
            LOOK& l = *(LOOK*)Context;
            ++l.Calls;
            const IGFX_TIMING& t = Shown.Now.Timing;
            const bool Scaled = (Shown.Now.State & IGFX_DISPLAY_SCALED) != 0;
            Check(Scaled == (l.Scaling != IGFX_SCALE_MONITOR) && Shown.Now.Settings.Scaling == l.Scaling, "scaled by the graphics chip", Shown.Now.State, Shown.Now.Settings.Scaling);
            Check(WidthOf(t) == 1280 && HeightOf(t) == 1024 && (t.HTotal == l.Full->HTotal && t.VTotal == l.Full->VTotal) == Scaled, "signal of the screen", t.HTotal, t.VTotal);
            Check(fabs(Measure(Shown) - 60) < 0.5, "measured refresh rate", Measure(Shown));
            return false;
        }, &l);
        Check(l.Calls == 1 && r == RESULT_REVERTED, Results[r]);
        Check(!memcmp(&Was.Now.Settings, &d->Now.Settings, sizeof(Was.Now.Settings)) && SameTiming(Was.Now.Timing, d->Now.Timing), "everything is back", d->Now.Settings.Scaling);
    }
}

static void All(DISPLAY d)
{
    Print(d);
    if (d.Device.empty() || (d.Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_CLONE)) || d.Now.Port == IGFX_PORT_TV) { printf("  skipped\n"); return; }
    const DISPLAY Start = d;
    DEVMODEW First = {}, Last = {};
    CurrentMode(d, &First);
    const IGFX_TIMING t = d.Now.Timing;
    const bool Digital = d.Now.Port == IGFX_PORT_DVI;
    const double Now = RefreshOf(t);
    if ((d.Now.State & IGFX_DISPLAY_SCALES) && fabs(Now - 60) < 0.5 && WidthOf(t) > 1280 && HeightOf(t) > 1024) Scalings(&d, t);
    Step("another refresh rate", &d, CvtTiming(WidthOf(t), HeightOf(t), Now > 55 ? 50 : 60, Digital && Now < 55), false);
    Step("moved picture", &d, Adjust(t, 0, 0, 6, 2), false);
    Step("smaller picture", &d, Adjust(t, 92, 92, 0, 0), false);
    Step("new size", &d, Calculate(METHOD_AUTO, 1184, 832, 60, Digital), false);

    // Two fields. The same size and rate as the mode before must stay another mode for Windows.
    if (WidthOf(t) == 1920 && HeightOf(t) == 1080) Step("interlaced at the same rate", &d, Calculate(METHOD_AUTO, 1920, 1080, floor(Now + 0.5), Digital, true), false);
    Step("interlaced 1080i", &d, *KnownTiming(1920, 1080, 60, true), false);
    Step("interlaced, smaller picture", &d, Adjust(*KnownTiming(1920, 1080, 50, true), 90, 90, 0, 0), false);
    Step("interlaced 1024x768", &d, Calculate(METHOD_GTF, 1024, 768, 87, false, true), false);

    // Kept: smaller, moved in its borders, and then without all that
    Step("smaller picture, kept", &d, Adjust(t, 95, 95, 0, 0), true);
    Step("moved in the borders, kept", &d, Adjust(d.Now.Timing, 0, 0, -400, 400), true);
    Follow(d);
    Case += ", afterwards";
    Check(d.Now.Settings.Count == Start.Now.Settings.Count + 1, "one own mode", d.Now.Settings.Count);
    Step("other size over it", &d, CvtTiming(1024, 768, 70, false), false);
    CHANGE c = NoChange(d);
    c.Settings = Start.Now.Settings;
    c.Width = First.dmPelsWidth;
    c.Height = First.dmPelsHeight;
    c.Bits = First.dmBitsPerPel;
    c.Hz = First.dmDisplayFrequency;
    c.Interlaced = IsInterlaced(First);
    Case = "back to the start";
    EXPECTED e = { t, true, true, 0 };
    const RESULT r = TryChange(&d, c, Look, &e);
    Check(r == RESULT_KEPT && CurrentMode(d, &Last) && SameMode(First, Last), Results[r], Last.dmPelsWidth, Last.dmDisplayFrequency);
    Check(!memcmp(&d.Now.Settings, &Start.Now.Settings, sizeof(d.Now.Settings)), "settings");
}

static bool Wait(void* Command, const DISPLAY& d)
{
    Print(d);
    printf("measured %.2f Hz\n", Measure(d));
    fflush(stdout);
    if (Command)
    {
        printf("exit %d\n", system((const char*)Command));
        DISPLAY After = d;
        Case = "afterwards";
        Check(ReadAgain(&After) && SameTiming(After.Now.Timing, d.Now.Timing), "signal");
        const double Hz = Measure(After);
        Check(fabs(Hz - RefreshOf(d.Now.Timing)) < 1, "measured refresh rate", Hz, RefreshOf(d.Now.Timing));
        Print(After);
        printf("%d failures\n", Failures);
        return false;
    }
    for (int i = 0; i < 200 && !_kbhit(); ++i) Pause(100);
    return false;
}

int main(int Count, char** Values)
{
    std::vector<DISPLAY> Displays = ReadDisplays();
    if (Displays.empty()) { printf("no monitor with this driver\n"); return 1; }
    if (Count > 1 && !strcmp(Values[1], "list")) { for (const DISPLAY& d : Displays) Print(d); return 0; }
    if (Count > 6 && !strcmp(Values[1], "show"))
    {
        for (DISPLAY& d : Displays)
        {
            if ((int)d.Now.Monitor != atoi(Values[2])) continue;
            const IGFX_TIMING t = Adjust(Calculate(METHOD_AUTO, atoi(Values[3]), atoi(Values[4]), atof(Values[5]), d.Now.Port == IGFX_PORT_DVI, strchr(Values[5], 'i') != NULL), atoi(Values[6]), atoi(Values[6]), 0, 0);
            CHANGE c = NoChange(d);
            PutTiming(&c.Settings, -1, t);
            c.Width = WidthOf(t);
            c.Height = HeightOf(t);
            c.Bits = 32;
            c.Hz = RefreshOf(t);
            c.Interlaced = IsInterlaced(t);
            printf("%s\n", Results[TryChange(&d, c, Wait, Count > 7 ? Values[7] : NULL)]);
        }
        return 0;
    }
    Rights(Displays[0]);
    for (const DISPLAY& d : Displays) if (Count < 2 || atoi(Values[1]) == (int)d.Now.Monitor) All(d);
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
