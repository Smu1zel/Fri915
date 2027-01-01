// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What the profiles of fri915-panel.exe do, without its windows. Two different states of a monitor are saved
// as profiles, read back, and used in turns. Every setting has to follow, and resolutions that a profile does
// not know have to stay. Needs an administrator. The screens flicker, and everything is as before at the end.
// cl /nologo /W4 /O2 /EHsc /MT /DUNICODE /D_UNICODE /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 profile-check.cpp
// With /DFRI915_PANEL_DEMO it runs on any PC, with the monitors and the memory of panel/demo.h.
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#include "../panel/display.h"
#include "../panel/profiles.h"
#ifdef FRI915_PANEL_DEMO
#include "../panel/demo.h"
#endif
#include <stdio.h>

static int Checks, Failures;
static std::string Case;
static void Check(bool Ok, const char* What, double a = 0, double b = 0)
{
    ++Checks;
    if (!Ok) { ++Failures; printf("FAIL %s: %s (%g, %g)\n", Case.c_str(), What, a, b); }
}

static const wchar_t* const First = L"profile-check & 1";
static const wchar_t* const Second = L"profile-check \x00E4 2";

static bool Yes(void*, const DISPLAY&) { return true; }

static bool Same(const PROFILE& a, const PROFILE& b)
{
    bool Good = a.Name == b.Name && a.Width == b.Width && a.Height == b.Height && a.Bits == b.Bits && a.Hz == b.Hz && a.Interlaced == b.Interlaced && a.Own == b.Own &&
                SameTiming(a.Timing, b.Timing) && a.Scaling == b.Scaling && a.HasTv == b.HasTv && !memcmp(&a.Tv, &b.Tv, sizeof(a.Tv)) &&
                !memcmp(&a.Saving, &b.Saving, sizeof(a.Saving)) && a.Saturation == b.Saturation && !memcmp(a.Light, b.Light, sizeof(a.Light)) && a.Video == b.Video && a.Programs == b.Programs;
    for (unsigned i = 0; i < IGFX_COLORS; ++i) Good = Good && SameSliders(a.Colors[i], b.Colors[i]);
    return Good;
}

static bool Known(const wchar_t* Name)
{
    for (const std::wstring& s : ProfileNames()) if (s == Name) return true;
    return false;
}

static PROFILE Keep(const DISPLAY& d, const wchar_t* Name)
{
    PROFILE p = {}, Read = {};
    Check(MakeProfile(d, Name, &p), "made");
    Check(p.Light[LIGHT_BRIGHTNESS] == -1 && p.Light[LIGHT_CONTRAST] == -1, "nobody asked the monitor", p.Light[0], p.Light[1]);
    p.Light[LIGHT_BRIGHTNESS] = 30; // The contrast stays unknown.
    Check(SaveProfile(p) && Known(Name), "saved");
    Check(LoadProfile(Name, &Read) && Same(p, Read), "reads as it was written", Read.Width, Read.Hz);
    return p;
}

// As the panel does it
static void Use(DISPLAY* d, const wchar_t* Name)
{
    PROFILE p, After;
    CHANGE c;
    Check(LoadProfile(Name, &p), "loaded");
    const wchar_t* Why = UseProfile(p, *d, &c);
    Check(!Why, "possible");
    if (Why) { printf("  %ls\n", Why); return; }
    const RESULT r = TryChange(d, c, Yes, NULL);
    Check(r == RESULT_KEPT, "kept", r);
    Check(SaveVideo(p.Video) && SavePrograms(p.Programs), "settings of the programs");
    Check(MakeProfile(*d, Name, &After), "made again");
    memcpy(After.Light, p.Light, sizeof(After.Light)); // This test leaves the monitor alone. ddc-check changes it.
    Check(Same(p, After), "everything is as in the profile", After.Width, After.Hz);
    printf("  %s: %ux%u, %u Hz, %u own resolutions\n", Case.c_str(), After.Width, After.Height, After.Hz, d->Now.Settings.Count);
    // A second time there is nothing to do and nothing to ask.
    Check(!UseProfile(p, *d, &c) && !ChangesPicture(*d, c), "already there");
    Check(!memcmp(&c.Settings, &d->Now.Settings, sizeof(c.Settings)) && !memcmp(&c.Colors, &d->Now.Colors, sizeof(c.Colors)), "no change");
}

static void All(DISPLAY d)
{
    const DISPLAY Start = d;
    const VIDEO_SETTINGS Video = LoadVideo();
    const PROGRAMS Programs = LoadPrograms();
    const std::string Monitor = std::to_string(d.Now.Monitor);
    const bool Fixed = (d.Now.State & IGFX_DISPLAY_FIXED) != 0, Scales = Fixed || (d.Now.State & IGFX_DISPLAY_SCALES), Tv = d.Now.Port == IGFX_PORT_TV;
    DEVMODEW Mode;
    printf("monitor %s, %ls\n", Monitor.c_str(), d.Name.c_str());
    if (!CurrentMode(d, &Mode)) { printf("  no picture, skipped\n"); return; }

    Case = Monitor + " first profile";
    const PROFILE a = Keep(d, First);

    // Everything else than before: a smaller picture in its signal, or another size where the signal is fixed
    Case = Monitor + " other settings";
    const IGFX_TIMING Small = Fixed ? Calculate(METHOD_CVT, 720, 480, 60, true) : Adjust(d.Now.Timing, 90, 90, 0, 0);
    CHANGE c = NoChange(d);
    if (!Tv)
    {
        Check(PutTiming(&c.Settings, -1, Small), "room");
        c.Width = WidthOf(Small);
        c.Height = HeightOf(Small);
        c.Bits = 32;
        c.Hz = Fixed ? 0 : RefreshOf(Small);
        c.Interlaced = IsInterlaced(Small);
    }
    else c.Tv.Brightness = 25;
    if (Scales) c.Settings.Scaling = IGFX_SCALE_CENTER;
    c.Saving.Features ^= d.Now.SavingCan;
    const IGFX_COLOR_SLIDERS Warm[IGFX_COLORS] = { { 10, 0, 110 }, { 0, -5, 100 }, { -20, 0, 90 } };
    c.Colors = MakeColors(Warm);
    Check(ChangesPicture(d, c), "worth a question");
    Check(TryChange(&d, c, Yes, NULL) == RESULT_KEPT, "set");
    PROGRAMS More = Programs;
    More.push_back({ L"profile-check.exe", { VSYNC_ON, AS_FOR_ALL } });
    More[0].Settings.Anisotropy = More[0].Settings.Anisotropy == 4 ? 2 : 4;
    Check(SaveVideo({ 12, 90, -30, 150, 40, 60, false }) && SavePrograms(More), "settings of the programs");
    Case = Monitor + " second profile";
    const PROFILE b = Keep(d, Second);
    Check(b.Own == !Tv && !(b.Video == a.Video) && !(b.Programs == a.Programs), "another one", b.Own);
    Check(b.HasTv == Tv && (b.Scaling >= 0) == Scales, "only what belongs to the monitor", b.Scaling);

    for (int Round = 0; Round < 2; ++Round)
    {
        Case = Monitor + " back to the first";
        Use(&d, First);
        Check(Tv || FindTiming(d.Now.Settings, Small) >= 0, "the other resolution stays");
        Case = Monitor + " to the second";
        Use(&d, Second);
    }

    Case = Monitor + " the same resolution, but moved";
    PROFILE p;
    if (!Tv && !Fixed && !a.Own)
    {
        // Windows cannot tell the two apart, so the own one has to go for the first profile.
        IGFX_TIMING Moved = a.Timing;
        Moved.HSyncStart += 2;
        Moved.HSyncEnd += 2;
        DISPLAY Other = d;
        Check(PutTiming(&Other.Now.Settings, -1, Moved), "room");
        LoadProfile(First, &p);
        Check(!UseProfile(p, Other, &c) && FindTiming(c.Settings, Moved) < 0 && FindTiming(c.Settings, Small) >= 0, "only this one goes", c.Settings.Count);
        Check(c.Settings.Count == Other.Now.Settings.Count - 1, "one less", c.Settings.Count);
        // Nor may the signal of a monitor change that shares its picture.
        Other.Now.State |= IGFX_DISPLAY_CLONE;
        Check(UseProfile(p, Other, &c) != NULL, "two monitors with one picture");
    }
    Case = Monitor + " limits";
    LoadProfile(Second, &p);
    if (p.Own)
    {
        DISPLAY Full = d;
        Full.Now.Settings = {};
        for (unsigned i = 0; i < IGFX_CUSTOM_MODES; ++i) PutTiming(&Full.Now.Settings, -1, Calculate(METHOD_CVT, 800 + 40 * i, 600, 60, false));
        Check(UseProfile(p, Full, &c) != NULL, "no room for a ninth resolution");
        DISPLAY Slow = d;
        Slow.Now.Settings = {};
        Slow.Now.MaxClockKHz = 25000;
        Check((UseProfile(p, Slow, &c) != NULL) == !Fixed, "a signal that this chip cannot send");
    }
    DISPLAY Less = d;
    Less.Now.SavingCan = 0;
    Check(!UseProfile(p, Less, &c) && c.Saving.Features == Less.Now.Saving.Features, "no power saving that the chip does not have");
#ifndef FRI915_PANEL_DEMO
    DWORD Half = 1;
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, KeyOf(Second).c_str(), L"Timing", REG_BINARY, &Half, sizeof(Half));
    Check(!LoadProfile(Second, &p), "a damaged one");
#endif

    Case = Monitor + " names";
    Check(SaveProfile(a) && ProfileNames().size() >= 2, "saved over the old one");
    Check(RemoveProfile(Second) && !Known(Second) && Known(First), "deleted");
    Check(RemoveProfile(Second) && !LoadProfile(Second, &p), "only once");

    Case = Monitor + " back to the start";
    Use(&d, First);
    Check(RemoveProfile(First) && !Known(First), "deleted");
    c = NoChange(d);
    c.Settings = Start.Now.Settings;
    c.Tv = Start.Now.Tv;
    c.Saving = Start.Now.Saving;
    c.Colors = Start.Now.Colors;
    c.Width = Mode.dmPelsWidth;
    c.Height = Mode.dmPelsHeight;
    c.Bits = Mode.dmBitsPerPel;
    c.Hz = Mode.dmDisplayFrequency;
    c.Interlaced = IsInterlaced(Mode);
    DEVMODEW Last;
    Check(TryChange(&d, c, Yes, NULL) == RESULT_KEPT && CurrentMode(d, &Last) && SameMode(Mode, Last), "mode");
    Check(!memcmp(&d.Now.Settings, &Start.Now.Settings, sizeof(d.Now.Settings)) && !memcmp(&d.Now.Colors, &Start.Now.Colors, sizeof(d.Now.Colors)), "settings");
    Check(LoadVideo() == Video && LoadPrograms() == Programs, "programs");
}

// Percent and the range of a monitor, in both directions
static void Percents()
{
    Case = "percent";
    for (int Most : { 1, 7, 63, 100, 255, 1000, 65535 })
        for (int Value = 0; Value <= Most; Value += Most / 50 + 1)
        {
            const LIGHT l = { Value, Most };
            const int Percent = PercentOf(l), Back = FromPercent(l, Percent);
            Check(Percent >= 0 && Percent <= 100 && Back >= 0 && Back <= Most && PercentOf({ Back, Most }) == Percent, "the same again", Value, Most);
        }
    Check(FromPercent({ 0, 255 }, 0) == 0 && FromPercent({ 0, 255 }, 100) == 255 && PercentOf({ 5, 0 }) == -1, "ends");
}

int main()
{
    Percents();
    Case = "names";
    Check(CleanName(L"  TV \\ 50 Hz\t") == L"TV  50 Hz" && CleanName(L" \\ ").empty() && CleanName(std::wstring(100, L'x')).size() == PROFILE_NAME_ROOM - 1, "clean");
    const std::vector<DISPLAY> Displays = ReadDisplays();
    if (Displays.empty()) { printf("no monitor with this driver\n"); return 1; }
    for (const std::wstring& Name : { std::wstring(First), std::wstring(Second) }) RemoveProfile(Name);
    for (const DISPLAY& d : Displays) All(d);
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
