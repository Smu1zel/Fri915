// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// fri915-panel.exe: resolutions, refresh rates and timings of the user's own, size and position of
// the picture, the settings of a TV, and power saving. Each change is shown first, and goes back
// after 15 seconds if nobody presses OK.
// To look at it without the driver:
//   rc /dFRI915_PANEL_DEMO panel.rc && cl /DFRI915_PANEL_DEMO /EHsc /MT panel.cpp panel.res /link /manifest:embed
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#include "display.h"
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <algorithm>
#include "resource.h"
#ifdef FRI915_PANEL_DEMO
#include "demo.h"
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

#define CONFIRM_SECONDS 15

static HINSTANCE Instance;
static HWND Main, Pages[4];
static std::vector<DISPLAY> Displays;
static int Chosen = -1;
static bool Busy; // A change is on its way, or the controls are being filled
static const wchar_t* const Title = L"Fri915 display settings";

static DISPLAY* Now() { return Chosen >= 0 && Chosen < (int)Displays.size() ? &Displays[Chosen] : NULL; }

static std::wstring Print(const wchar_t* Format, ...)
{
    wchar_t Text[512];
    va_list List;
    va_start(List, Format);
    _vsnwprintf_s(Text, _TRUNCATE, Format, List);
    va_end(List);
    return Text;
}

static void Say(HWND Dialog, int Id, const std::wstring& Text)
{
    wchar_t Old[512] = L"";
    GetDlgItemTextW(Dialog, Id, Old, ARRAYSIZE(Old));
    if (Text != Old) SetDlgItemTextW(Dialog, Id, Text.c_str()); // No flicker
}

static void Enable(HWND Dialog, int Id, bool On) { EnableWindow(GetDlgItem(Dialog, Id), On); }

static int Choice(HWND Dialog, int Id) { return ComboBox_GetCurSel(GetDlgItem(Dialog, Id)); }
static LPARAM ChoiceData(HWND Dialog, int Id)
{
    const int i = Choice(Dialog, Id);
    return i < 0 ? 0 : ComboBox_GetItemData(GetDlgItem(Dialog, Id), i);
}
static int Slider(HWND Dialog, int Id) { return (int)SendDlgItemMessageW(Dialog, Id, TBM_GETPOS, 0, 0); }

static std::wstring Describe(const IGFX_TIMING& t)
{
    std::wstring s = Print(L"%u x %u, %.2f Hz, %.2f MHz", WidthOf(t), HeightOf(t), RefreshOf(t), t.ClockKHz / 1000.0);
    if (t.Left | t.Right | t.Top | t.Bottom) s += Print(L", in a signal of %u x %u", t.HActive, t.VActive);
    return s;
}

// ---- The question ----

struct QUESTION { const DISPLAY* Display; ULONGLONG End; };

static void CenterOn(HWND Window, const std::wstring& Device)
{
    HMONITOR Monitor = MonitorFromWindow(Main, MONITOR_DEFAULTTOPRIMARY);
    DEVMODEW m = {};
    m.dmSize = sizeof(m);
    if (EnumDisplaySettingsExW(Device.c_str(), ENUM_CURRENT_SETTINGS, &m, 0))
    {
        const POINT p = { m.dmPosition.x + 1, m.dmPosition.y + 1 };
        Monitor = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
    }
    MONITORINFO Info = { sizeof(Info) };
    RECT r;
    if (!GetMonitorInfoW(Monitor, &Info) || !GetWindowRect(Window, &r)) return;
    const RECT& w = Info.rcWork;
    SetWindowPos(Window, HWND_TOPMOST, (w.left + w.right - r.right + r.left) / 2, (w.top + w.bottom - r.bottom + r.top) / 2, 0, 0, SWP_NOSIZE);
}

static INT_PTR CALLBACK ConfirmProc(HWND Dialog, UINT Message, WPARAM w, LPARAM l)
{
    QUESTION* q = (QUESTION*)GetWindowLongPtrW(Dialog, DWLP_USER);
    auto Count = [&]
    {
        const ULONGLONG t = GetTickCount64();
        const int Left = q->End > t ? (int)((q->End - t + 999) / 1000) : 0;
        if (!Left) { EndDialog(Dialog, 0); return; }
        Say(Dialog, IDC_COUNTDOWN, Print(Left == 1 ? L"Without OK the previous settings come back in %d second." : L"Without OK the previous settings come back in %d seconds.", Left));
    };
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            q = (QUESTION*)l;
            SetWindowLongPtrW(Dialog, DWLP_USER, l);
            const IGFX_TIMING& t = q->Display->Now.Timing;
            std::wstring Text = L"Do you want to keep these settings?";
            if (q->Display->Now.State & IGFX_DISPLAY_SHOWN) Text += Print(L"\n%s: %u x %u, %.2f Hz", q->Display->Name.c_str(), WidthOf(t), HeightOf(t), RefreshOf(t));
            Say(Dialog, IDC_QUESTION, Text);
            Count();
            CenterOn(Dialog, q->Display->Device);
            SetForegroundWindow(Dialog);
            SetTimer(Dialog, 1, 200, NULL);
            // Who sees nothing may press Enter, so that does not keep it.
            SetFocus(GetDlgItem(Dialog, IDCANCEL));
            return FALSE;
        }
        case WM_TIMER: Count(); return TRUE;
        case WM_DISPLAYCHANGE: CenterOn(Dialog, q->Display->Device); return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) EndDialog(Dialog, LOWORD(w) == IDOK);
            return TRUE;
    }
    return FALSE;
}

static bool Ask(void*, const DISPLAY& d)
{
    QUESTION q = { &d, GetTickCount64() + CONFIRM_SECONDS * 1000 };
    // The main window may be on a monitor that went away with this change.
    return DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_CONFIRM), Main, ConfirmProc, (LPARAM)&q) == 1;
}

static void Read();

static void Complain(const wchar_t* Text) { MessageBoxW(Main, Text, Title, MB_OK | MB_ICONWARNING); }

static bool Try(const CHANGE& c)
{
    DISPLAY* d = Now();
    if (!d || Busy) return false;
    Busy = true;
    const HCURSOR Before = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    EnableWindow(Main, FALSE);
    DISPLAY Changed = *d;
    RECT Place;
    GetWindowRect(Main, &Place);
    const RESULT r = TryChange(&Changed, c, Ask, NULL);
    EnableWindow(Main, TRUE);
    SetCursor(Before);
    // Windows moves all windows away from a monitor that it reads again.
    if (r != RESULT_KEPT) SetWindowPos(Main, NULL, Place.left, Place.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    if (!MonitorFromWindow(Main, MONITOR_DEFAULTTONULL)) CenterOn(Main, L"");
    SetWindowPos(Main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(Main);
    Busy = false;
    Read();
    switch (r)
    {
        case RESULT_NOT_ADMIN: Complain(L"Only an administrator can change this."); break;
        case RESULT_REFUSED:   Complain(L"The driver or the TV encoder does not take these settings."); break;
        case RESULT_NO_MODE:   Complain(L"Windows does not offer this resolution. The previous settings are back."); break;
        case RESULT_WINDOWS:   Complain(L"Windows could not show this resolution. The previous settings are back."); break;
        case RESULT_GONE:      Complain(L"The driver does not answer."); break;
        default: break;
    }
    return r == RESULT_KEPT;
}

// Own signals for one of two monitors with the same picture would change both.
static bool CanChangeSignal()
{
    const DISPLAY* d = Now();
    if (!d || !(d->Now.State & IGFX_DISPLAY_CLONE)) return d != NULL;
    Complain(L"Two monitors share this picture and its signal. Extend the desktop or use only one of them first.");
    return false;
}

// ---- A resolution and its timing ----

struct EDITOR { const DISPLAY* Display; IGFX_TIMING Timing; METHOD Method; double Hz; bool Filling; };

static double Decimal(HWND Dialog, int Id)
{
    wchar_t Text[32] = L"";
    GetDlgItemTextW(Dialog, Id, Text, ARRAYSIZE(Text));
    for (wchar_t* p = Text; *p; ++p) if (*p == L',') *p = L'.';
    return wcstod(Text, NULL);
}

// What the monitor says about itself. Empty if it says nothing or the signal fits.
static std::wstring Warning(const IGFX_DISPLAY& d, const IGFX_TIMING& t)
{
    if (d.Port == IGFX_PORT_DVI && t.ClockKHz > 165000) return L"DVI ends at 165 MHz. Many monitors show nothing with a faster clock.";
    for (int i = 54; (d.State & IGFX_DISPLAY_EDID) && i < 126; i += 18)
    {
        const UINT8* e = d.Edid + i;
        if (e[0] || e[1] || e[2] || e[3] != 0xFD) continue;
        const int VMin = e[5] + (e[4] & 1 && e[4] & 2 ? 255 : 0), VMax = e[6] + (e[4] & 2 ? 255 : 0);
        const int HMin = e[7] + (e[4] & 4 && e[4] & 8 ? 255 : 0), HMax = e[8] + (e[4] & 8 ? 255 : 0);
        const double v = RefreshOf(t), h = LineRateOf(t);
        if (v < VMin - 0.6 || v > VMax + 0.6 || h < HMin - 0.6 || h > HMax + 0.6 || (e[9] && e[9] != 255 && t.ClockKHz > e[9] * 10000u))
            return Print(L"This monitor says it can do %d-%d Hz, %d-%d kHz and %d MHz. Old CRT monitors can break outside of that.", VMin, VMax, HMin, HMax, e[9] * 10);
    }
    return L"";
}

static void ShowTiming(HWND Dialog, EDITOR* e, int Except)
{
    const IGFX_TIMING& t = e->Timing;
    const bool Fixed = (e->Display->Now.State & IGFX_DISPLAY_FIXED) != 0, Manual = e->Method == METHOD_MANUAL;
    e->Filling = true;
    const int Values[] = { t.HSyncStart - t.HActive, t.HSyncEnd - t.HSyncStart, t.HTotal - t.HSyncEnd,
                           t.VSyncStart - t.VActive, t.VSyncEnd - t.VSyncStart, t.VTotal - t.VSyncEnd };
    for (int i = 0; i < 6; ++i)
    {
        if (Except != IDC_HFRONT + i) Say(Dialog, IDC_HFRONT + i, t.HTotal ? std::to_wstring(Values[i]) : L""); // Half a number was typed
        Enable(Dialog, IDC_HFRONT + i, Manual);
    }
    for (int i = 0; i < 4; ++i) Enable(Dialog, IDC_BLEFT + i, !Fixed);
    if (Except != IDC_CLOCK) Say(Dialog, IDC_CLOCK, t.HTotal ? Print(L"%.3f", t.ClockKHz / 1000.0) : L"");
    if (Manual && Except != IDC_HZ) Say(Dialog, IDC_HZ, Print(L"%.2f", RefreshOf(t)));
    CheckDlgButton(Dialog, IDC_HPOSITIVE, t.Flags & IGFX_TIMING_HSYNC_POSITIVE ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(Dialog, IDC_VPOSITIVE, t.Flags & IGFX_TIMING_VSYNC_POSITIVE ? BST_CHECKED : BST_UNCHECKED);
    for (int Id : { IDC_CLOCK, IDC_HPOSITIVE, IDC_VPOSITIVE }) Enable(Dialog, Id, Manual);
    Enable(Dialog, IDC_HZ, !Manual && !Fixed);
    Enable(Dialog, IDC_METHOD, !Fixed);
    e->Filling = false;

    const wchar_t* Why = WhyNot(t, e->Display->Now.MaxClockKHz);
    std::wstring Info = Fixed ? L"This screen always gets the same signal, and the picture is scaled to it." : !t.HTotal ? L"" :
        Print(L"Signal: %u x %u of %u x %u, %.2f kHz, %.2f Hz", t.HActive, t.VActive, t.HTotal, t.VTotal, LineRateOf(t), RefreshOf(t));
    const std::wstring Warn = Why ? std::wstring(Why) : Fixed ? L"" : Warning(e->Display->Now, t);
    if (!Warn.empty()) Info += (Info.empty() ? L"" : L"\n") + Warn;
    Say(Dialog, IDC_INFO, Info);
    Enable(Dialog, IDOK, !Why);
}

// From the fields. The formulas make the blanking, or the user does.
static void ReadTiming(HWND Dialog, EDITOR* e, int Changed)
{
    if (e->Filling) return;
    auto Number = [&](int Id) { return (int)std::min(GetDlgItemInt(Dialog, Id, NULL, FALSE), 9999u); };
    const METHOD Method = (METHOD)std::max(Choice(Dialog, IDC_METHOD), 0);
    const int Left = Number(IDC_BLEFT), Right = Number(IDC_BRIGHT), Top = Number(IDC_BTOP), Bottom = Number(IDC_BBOTTOM);
    const int w = Number(IDC_WIDTH) + Left + Right, h = Number(IDC_HEIGHT) + Top + Bottom;
    if (Method != METHOD_MANUAL)
    {
        if (e->Method == METHOD_MANUAL) SetDlgItemTextW(Dialog, IDC_HZ, Print(L"%.4g", RefreshOf(e->Timing)).c_str());
        e->Hz = Decimal(Dialog, IDC_HZ);
        e->Timing = w >= 320 && h >= 200 && e->Hz >= 10 && e->Hz <= 500 ? Calculate(Method, w, h, e->Hz, e->Display->Now.Port != IGFX_PORT_VGA) : IGFX_TIMING{};
    }
    else if (e->Method == METHOD_MANUAL) // Otherwise it starts with what the formula had
        e->Timing = MakeTiming(std::min(Decimal(Dialog, IDC_CLOCK), 1000.0) * 1000, w, Number(IDC_HFRONT), Number(IDC_HSYNC), Number(IDC_HBACK),
                               h, Number(IDC_VFRONT), Number(IDC_VSYNC), Number(IDC_VBACK),
                               IsDlgButtonChecked(Dialog, IDC_HPOSITIVE) != 0, IsDlgButtonChecked(Dialog, IDC_VPOSITIVE) != 0);
    e->Method = Method;
    e->Timing.HActive = (UINT16)w;
    e->Timing.VActive = (UINT16)h;
    e->Timing.Left = (UINT16)Left;
    e->Timing.Right = (UINT16)Right;
    e->Timing.Top = (UINT16)Top;
    e->Timing.Bottom = (UINT16)Bottom;
    ShowTiming(Dialog, e, Changed);
}

static INT_PTR CALLBACK TimingProc(HWND Dialog, UINT Message, WPARAM w, LPARAM l)
{
    EDITOR* e = (EDITOR*)GetWindowLongPtrW(Dialog, DWLP_USER);
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            e = (EDITOR*)l;
            SetWindowLongPtrW(Dialog, DWLP_USER, l);
            e->Filling = true;
            for (const wchar_t* s : { L"Automatic", L"CVT, for all monitors", L"CVT with reduced blanking, for digital monitors",
                                      L"GTF, for old CRT monitors", L"Manual" }) ComboBox_AddString(GetDlgItem(Dialog, IDC_METHOD), s);
            ComboBox_SetCurSel(GetDlgItem(Dialog, IDC_METHOD), e->Method);
            const IGFX_TIMING& t = e->Timing;
            SetDlgItemInt(Dialog, IDC_WIDTH, WidthOf(t), FALSE);
            SetDlgItemInt(Dialog, IDC_HEIGHT, HeightOf(t), FALSE);
            SetDlgItemInt(Dialog, IDC_BLEFT, t.Left, FALSE);
            SetDlgItemInt(Dialog, IDC_BRIGHT, t.Right, FALSE);
            SetDlgItemInt(Dialog, IDC_BTOP, t.Top, FALSE);
            SetDlgItemInt(Dialog, IDC_BBOTTOM, t.Bottom, FALSE);
            SetDlgItemTextW(Dialog, IDC_HZ, Print(L"%.4g", e->Hz).c_str());
            ShowTiming(Dialog, e, 0);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) { EndDialog(Dialog, LOWORD(w) == IDOK); return TRUE; }
            if (HIWORD(w) == EN_CHANGE || (LOWORD(w) == IDC_METHOD && HIWORD(w) == CBN_SELCHANGE) ||
                LOWORD(w) == IDC_HPOSITIVE || LOWORD(w) == IDC_VPOSITIVE) ReadTiming(Dialog, e, LOWORD(w));
            return TRUE;
    }
    return FALSE;
}

// Index: which of the own resolutions to replace, or -1
static void EditTiming(int Index, const IGFX_TIMING& Start, METHOD Method)
{
    const DISPLAY* d = Now();
    if (!CanChangeSignal()) return;
    const double Hz = RefreshOf(Start);
    EDITOR e = { d, Start, Method, floor(Hz + 0.5) };
    if (Method == METHOD_AUTO && (d->Now.State & IGFX_DISPLAY_FIXED)) e.Hz = 60;
    if (DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_TIMING), Main, TimingProc, (LPARAM)&e) != 1) return;
    CHANGE c = NoChange(*d);
    if (!PutTiming(&c.Settings, Index, e.Timing))
    {
        Complain(L"There is room for eight resolutions of your own. Remove one first.");
        return;
    }
    DEVMODEW m;
    c.Width = WidthOf(e.Timing);
    c.Height = HeightOf(e.Timing);
    c.Bits = CurrentMode(*d, &m) ? m.dmBitsPerPel : 32;
    c.Hz = d->Now.State & IGFX_DISPLAY_FIXED ? 0 : RefreshOf(e.Timing);
    Try(c);
}

// ---- First page: resolution ----

static void FillRates(HWND Page, DWORD Wanted)
{
    const LPARAM Size = ChoiceData(Page, IDC_RESOLUTION), Bits = ChoiceData(Page, IDC_BITS);
    const HWND List = GetDlgItem(Page, IDC_RATE);
    std::vector<DWORD> Rates;
    if (const DISPLAY* d = Now())
        for (const DEVMODEW& m : ModesOf(*d))
            if (m.dmPelsWidth == LOWORD(Size) && m.dmPelsHeight == HIWORD(Size) && m.dmBitsPerPel == (DWORD)Bits) Rates.push_back(m.dmDisplayFrequency);
    std::sort(Rates.begin(), Rates.end());
    Rates.erase(std::unique(Rates.begin(), Rates.end()), Rates.end());
    ComboBox_ResetContent(List);
    int Best = -1;
    for (DWORD r : Rates)
    {
        const int i = ComboBox_AddString(List, Print(L"%u Hz", r).c_str());
        ComboBox_SetItemData(List, i, r);
        if (Best < 0 || abs((int)(r - Wanted)) < abs((int)(ComboBox_GetItemData(List, Best) - Wanted))) Best = i;
    }
    ComboBox_SetCurSel(List, Best);
}

static void ReadModePage()
{
    const HWND Page = Pages[0], Sizes = GetDlgItem(Page, IDC_RESOLUTION), Bits = GetDlgItem(Page, IDC_BITS), Own = GetDlgItem(Page, IDC_OWN);
    const DISPLAY* d = Now();
    DEVMODEW Current = {};
    const bool Shown = d && CurrentMode(*d, &Current);
    std::vector<std::pair<DWORD, DWORD>> List;
    if (d) for (const DEVMODEW& m : ModesOf(*d)) if (m.dmPelsWidth >= 640) List.push_back({ m.dmPelsWidth, m.dmPelsHeight });
    std::sort(List.rbegin(), List.rend());
    List.erase(std::unique(List.begin(), List.end()), List.end());
    ComboBox_ResetContent(Sizes);
    for (const auto& s : List)
    {
        const int i = ComboBox_AddString(Sizes, Print(L"%u x %u", s.first, s.second).c_str());
        ComboBox_SetItemData(Sizes, i, MAKELPARAM(s.first, s.second));
        if (s.first == Current.dmPelsWidth && s.second == Current.dmPelsHeight) ComboBox_SetCurSel(Sizes, i);
    }
    ComboBox_ResetContent(Bits);
    ComboBox_SetItemData(Bits, ComboBox_AddString(Bits, L"32 bits (true color)"), 32);
    ComboBox_SetItemData(Bits, ComboBox_AddString(Bits, L"16 bits (high color)"), 16);
    ComboBox_SetCurSel(Bits, Current.dmBitsPerPel == 16);
    FillRates(Page, Current.dmDisplayFrequency);

    ListBox_ResetContent(Own);
    const bool Tv = d && d->Now.Port == IGFX_PORT_TV;
    for (UINT32 i = 0; d && i < d->Now.Settings.Count; ++i) ListBox_AddString(Own, Describe(d->Now.Settings.Modes[i]).c_str());
    if (d) ListBox_SetCurSel(Own, FindTiming(d->Now.Settings, d->Now.Timing));
    for (int Id : { IDC_RESOLUTION, IDC_RATE, IDC_BITS, IDC_APPLY }) Enable(Page, Id, Shown);
    Enable(Page, IDC_NEW, Shown && !Tv);
    Enable(Page, IDC_OWN, Shown && !Tv);
    Enable(Page, IDC_CHANGE, Shown && !Tv && !(d->Now.State & IGFX_DISPLAY_FIXED));
    for (int Id : { IDC_EDIT, IDC_REMOVE }) Enable(Page, Id, Shown && !Tv && ListBox_GetCurSel(Own) >= 0);
    Say(Page, IDC_HINT, Tv ? L"The signal of a TV follows its standard. See the TV page." :
        d && d->Now.State & IGFX_DISPLAY_FIXED ? L"This screen always gets the same signal, and other resolutions are scaled to it." : L"Windows lists them together with the others.");
}

static INT_PTR CALLBACK ModeProc(HWND Page, UINT Message, WPARAM w, LPARAM)
{
    if (Message == WM_INITDIALOG) return TRUE;
    if (Message != WM_COMMAND || Busy) return FALSE;
    const DISPLAY* d = Now();
    if (!d) return FALSE;
    const int Index = ListBox_GetCurSel(GetDlgItem(Page, IDC_OWN));
    switch (LOWORD(w))
    {
        case IDC_RESOLUTION:
        case IDC_BITS:
            if (HIWORD(w) == CBN_SELCHANGE) FillRates(Page, (DWORD)ChoiceData(Page, IDC_RATE));
            return TRUE;
        case IDC_OWN:
            if (HIWORD(w) == LBN_SELCHANGE) for (int Id : { IDC_EDIT, IDC_REMOVE }) Enable(Page, Id, Index >= 0);
            if (HIWORD(w) == LBN_DBLCLK && Index >= 0) EditTiming(Index, d->Now.Settings.Modes[Index], METHOD_MANUAL);
            return TRUE;
        case IDC_APPLY:
        {
            CHANGE c = NoChange(*d);
            const LPARAM Size = ChoiceData(Page, IDC_RESOLUTION);
            c.Width = LOWORD(Size);
            c.Height = HIWORD(Size);
            c.Bits = (unsigned)ChoiceData(Page, IDC_BITS);
            c.Hz = (double)ChoiceData(Page, IDC_RATE);
            DEVMODEW m;
            if (!CurrentMode(*d, &m) || m.dmPelsWidth != c.Width || m.dmPelsHeight != c.Height || m.dmBitsPerPel != c.Bits || m.dmDisplayFrequency != c.Hz) Try(c);
            return TRUE;
        }
        case IDC_NEW:
        {
            DEVMODEW m;
            if (!CurrentMode(*d, &m)) return TRUE;
            EditTiming(-1, Calculate(METHOD_AUTO, m.dmPelsWidth, m.dmPelsHeight, 60, d->Now.Port != IGFX_PORT_VGA), METHOD_AUTO);
            return TRUE;
        }
        case IDC_EDIT:
            if (Index >= 0) EditTiming(Index, d->Now.Settings.Modes[Index], METHOD_MANUAL);
            return TRUE;
        case IDC_CHANGE:
            EditTiming(FindTiming(d->Now.Settings, d->Now.Timing), d->Now.Timing, METHOD_MANUAL);
            return TRUE;
        case IDC_REMOVE:
        {
            if (Index < 0 || !CanChangeSignal()) return TRUE;
            CHANGE c = NoChange(*d);
            RemoveTiming(&c.Settings, Index);
            Try(c);
            return TRUE;
        }
    }
    return FALSE;
}

// ---- Second page: size and position ----

static int OffsetX, OffsetY, FirstX, FirstY; // Asked for, and the sizes at the start in percent

static int PartOf(unsigned Desktop, unsigned Active) { return Active ? (int)((Desktop * 100 + Active / 2) / Active) : 100; }

static IGFX_TIMING Adjusted()
{
    const DISPLAY* d = Now();
    if (!d) return {};
    // Without a move of the slider the size stays, whatever it is.
    const int x = Slider(Pages[1], IDC_PARTX), y = Slider(Pages[1], IDC_PARTY);
    return Adjust(d->Now.Timing, x == FirstX ? 0 : x, y == FirstY ? 0 : y, OffsetX, OffsetY);
}

static bool CanAdjust()
{
    const DISPLAY* d = Now();
    return d && (d->Now.State & IGFX_DISPLAY_SHOWN) && !(d->Now.State & IGFX_DISPLAY_FIXED) && d->Now.Port != IGFX_PORT_TV;
}

static void ShowSizePage()
{
    const HWND Page = Pages[1];
    const DISPLAY* d = Now();
    const bool Can = CanAdjust();
    const IGFX_TIMING t = Adjusted();
    for (int Id : { IDC_LEFT, IDC_RIGHT, IDC_UP, IDC_DOWN, IDC_CENTER, IDC_PARTX, IDC_PARTY, IDC_BOTH }) Enable(Page, Id, Can);
    Enable(Page, IDC_APPLY, Can && !SameTiming(t, d->Now.Timing));
    Enable(Page, IDC_ORIGINAL, Can && FindTiming(d->Now.Settings, d->Now.Timing) >= 0);
    Say(Page, IDC_PARTX_TEXT, Print(L"%d %%", Slider(Page, IDC_PARTX)));
    Say(Page, IDC_PARTY_TEXT, Print(L"%d %%", Slider(Page, IDC_PARTY)));
    if (!Can)
    {
        Say(Page, IDC_OFFSET, L"");
        Say(Page, IDC_RESULT, !d ? L"" : d->Now.Port == IGFX_PORT_TV ? L"See the TV page." : L"Not possible with this screen.");
    }
    else
    {
        std::wstring Text = Print(L"%d pixels, %d lines", OffsetX, OffsetY);
        // Digital monitors know where the picture starts, whatever the sync says.
        if (d->Now.Port == IGFX_PORT_DVI && !(t.Left | t.Right | t.Top | t.Bottom)) Text = L"DVI: moves only a picture with borders, so make it smaller first.";
        Say(Page, IDC_OFFSET, Text);
        Say(Page, IDC_RESULT, Print(L"Desktop: %u x %u, %.2f Hz", WidthOf(t), HeightOf(t), RefreshOf(t)));
    }
    InvalidateRect(GetDlgItem(Page, IDC_PREVIEW), NULL, FALSE);
}

static void ReadSizePage()
{
    const HWND Page = Pages[1];
    const DISPLAY* d = Now();
    OffsetX = OffsetY = 0;
    FirstX = d && CanAdjust() ? PartOf(WidthOf(d->Now.Timing), d->Now.Timing.HActive) : 100;
    FirstY = d && CanAdjust() ? PartOf(HeightOf(d->Now.Timing), d->Now.Timing.VActive) : 100;
    for (int i = 0; i < 2; ++i)
    {
        const int First = i ? FirstY : FirstX;
        SendDlgItemMessageW(Page, IDC_PARTX + i, TBM_SETRANGE, TRUE, MAKELPARAM(std::min(75, First), 100));
        SendDlgItemMessageW(Page, IDC_PARTX + i, TBM_SETPAGESIZE, 0, 5);
        SendDlgItemMessageW(Page, IDC_PARTX + i, TBM_SETPOS, TRUE, First);
    }
    CheckDlgButton(Page, IDC_BOTH, FirstX == FirstY ? BST_CHECKED : BST_UNCHECKED);
    ShowSizePage();
}

static void DrawPreview(const DRAWITEMSTRUCT& i)
{
    const IGFX_TIMING t = Adjusted();
    RECT r = i.rcItem;
    FillRect(i.hDC, &r, GetSysColorBrush(COLOR_3DSHADOW)); // The monitor
    if (!t.HActive || !CanAdjust()) return;
    InflateRect(&r, -6, -6);
    const double Scale = std::min((r.right - r.left) / (double)t.HActive, (r.bottom - r.top) / (double)t.VActive);
    // A moved sync moves everything on an analog monitor.
    const IGFX_TIMING& Was = Now()->Now.Timing;
    const int x = (int)((r.left + r.right - t.HActive * Scale) / 2), y = (int)((r.top + r.bottom - t.VActive * Scale) / 2);
    const int dx = Was.HSyncStart - t.HSyncStart, dy = Was.VSyncStart - t.VSyncStart;
    const RECT Screen = { x, y, x + (int)(t.HActive * Scale), y + (int)(t.VActive * Scale) };
    FillRect(i.hDC, &Screen, (HBRUSH)GetStockObject(BLACK_BRUSH));
    RECT Picture = { x + (int)((t.Left + dx) * Scale), y + (int)((t.Top + dy) * Scale), x + (int)((t.HActive - t.Right + dx) * Scale), y + (int)((t.VActive - t.Bottom + dy) * Scale) };
    IntersectRect(&Picture, &Picture, &Screen);
    FillRect(i.hDC, &Picture, GetSysColorBrush(COLOR_HOTLIGHT));
    SetBkMode(i.hDC, TRANSPARENT);
    SetTextColor(i.hDC, GetSysColor(COLOR_HIGHLIGHTTEXT));
    SelectObject(i.hDC, (HFONT)SendMessageW(i.hwndItem, WM_GETFONT, 0, 0));
    DrawTextW(i.hDC, Print(L"%u x %u", WidthOf(t), HeightOf(t)).c_str(), -1, &Picture, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static INT_PTR CALLBACK SizeProc(HWND Page, UINT Message, WPARAM w, LPARAM l)
{
    if (Message == WM_INITDIALOG) return TRUE;
    if (Message == WM_DRAWITEM) { DrawPreview(*(const DRAWITEMSTRUCT*)l); return TRUE; }
    if (Busy || !CanAdjust()) return FALSE;
    if (Message == WM_HSCROLL)
    {
        const int Id = GetDlgCtrlID((HWND)l), Other = Id == IDC_PARTX ? IDC_PARTY : IDC_PARTX;
        if (IsDlgButtonChecked(Page, IDC_BOTH)) SendDlgItemMessageW(Page, Other, TBM_SETPOS, TRUE, Slider(Page, Id));
        ShowSizePage();
        return TRUE;
    }
    if (Message != WM_COMMAND) return FALSE;
    const DISPLAY& d = *Now();
    const int Index = FindTiming(d.Now.Settings, d.Now.Timing);
    const int Before[] = { OffsetX, OffsetY };
    CHANGE c = NoChange(d);
    DEVMODEW m;
    c.Bits = CurrentMode(d, &m) ? m.dmBitsPerPel : 32;
    switch (LOWORD(w))
    {
        case IDC_LEFT:  OffsetX -= 4; break;
        case IDC_RIGHT: OffsetX += 4; break;
        case IDC_UP:    OffsetY -= 2; break;
        case IDC_DOWN:  OffsetY += 2; break;
        case IDC_CENTER: OffsetX = OffsetY = 0; break;
        case IDC_APPLY:
        {
            if (!CanChangeSignal()) return TRUE;
            const IGFX_TIMING t = Adjusted();
            if (const wchar_t* Why = WhyNot(t, d.Now.MaxClockKHz)) { Complain(Why); return TRUE; }
            if (!PutTiming(&c.Settings, Index, t)) { Complain(L"There is room for eight resolutions of your own. Remove one first."); return TRUE; }
            c.Width = WidthOf(t);
            c.Height = HeightOf(t);
            c.Hz = RefreshOf(t);
            Try(c);
            return TRUE;
        }
        case IDC_ORIGINAL:
        {
            if (Index < 0 || !CanChangeSignal()) return TRUE;
            RemoveTiming(&c.Settings, Index);
            // The full signal, if the monitor has it in its list
            DEVMODEW Full;
            const IGFX_TIMING& t = d.Now.Timing;
            if (FindWindowsMode(d, t.HActive, t.VActive, c.Bits, RefreshOf(t), &Full)) { c.Width = t.HActive; c.Height = t.VActive; c.Hz = RefreshOf(t); }
            Try(c);
            return TRUE;
        }
        case IDC_BOTH: break;
        default: return FALSE;
    }
    // Not further than it goes
    const IGFX_TIMING t = Adjusted();
    const int x = OffsetX, y = OffsetY;
    OffsetX = Before[0];
    OffsetY = Before[1];
    const IGFX_TIMING Was = Adjusted();
    if (t.Left != Was.Left || t.HSyncStart != Was.HSyncStart || !x) OffsetX = x;
    if (t.Top != Was.Top || t.VSyncStart != Was.VSyncStart || !y) OffsetY = y;
    ShowSizePage();
    return TRUE;
}

// ---- Third page: TV ----

static const struct { const wchar_t* Name; INT32 IGFX_TV_SETTINGS::*Value; UINT32 Control; } Tunes[] =
{
    { L"Width",      &IGFX_TV_SETTINGS::Width,      IGFX_TV_SIZE },
    { L"Height",     &IGFX_TV_SETTINGS::Height,     IGFX_TV_SIZE },
    { L"Left/right", &IGFX_TV_SETTINGS::X,          IGFX_TV_POSITION },
    { L"Up/down",    &IGFX_TV_SETTINGS::Y,          IGFX_TV_POSITION },
    { L"Brightness", &IGFX_TV_SETTINGS::Brightness, IGFX_TV_BRIGHTNESS },
    { L"Contrast",   &IGFX_TV_SETTINGS::Contrast,   IGFX_TV_CONTRAST },
    { L"Saturation", &IGFX_TV_SETTINGS::Saturation, IGFX_TV_SATURATION },
    { L"Hue",        &IGFX_TV_SETTINGS::Hue,        IGFX_TV_HUE },
    { L"Sharpness",  &IGFX_TV_SETTINGS::Sharpness,  IGFX_TV_SHARPNESS },
    { L"Flicker",    &IGFX_TV_SETTINGS::Flicker,    IGFX_TV_FLICKER },
};

static bool IsPart(int i) { return Tunes[i].Control == IGFX_TV_SIZE; }

static void ShowTvValues()
{
    for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i)
        Say(Pages[2], IDC_TVVALUE + i, Print(IsPart(i) ? L"%d %%" : L"%d", Slider(Pages[2], IDC_TVSLIDER + i)));
}

static void ReadTvPage()
{
    const HWND Page = Pages[2];
    const DISPLAY* d = Now();
    const bool Tv = d && d->Now.Port == IGFX_PORT_TV;
    const IGFX_TV_SETTINGS s = Tv ? d->Now.Tv : IGFX_TV_SETTINGS{};
    ComboBox_SetCurSel(GetDlgItem(Page, IDC_TVFORMAT), s.Format);
    ComboBox_SetCurSel(GetDlgItem(Page, IDC_TVCOMPONENT), s.Component);
    Enable(Page, IDC_TVFORMAT, Tv);
    Enable(Page, IDC_TVCOMPONENT, Tv);
    for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i)
    {
        const bool On = Tv && (d->Now.TvControls & Tunes[i].Control);
        SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETRANGEMIN, FALSE, IsPart(i) ? 50 : -100);
        SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETRANGEMAX, TRUE, 100);
        SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETPAGESIZE, 0, IsPart(i) ? 5 : 10);
        const int v = s.*Tunes[i].Value;
        SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETPOS, TRUE, IsPart(i) && !v ? 87 : v);
        for (int Id : { IDC_TVLABEL, IDC_TVSLIDER, IDC_TVVALUE }) Enable(Page, Id + i, On);
    }
    Enable(Page, IDC_TVDEFAULTS, Tv);
    Enable(Page, IDC_APPLY, Tv);
    bool Any = false;
    for (const DISPLAY& o : Displays) Any |= o.Now.Port == IGFX_PORT_TV;
    Say(Page, IDC_TVTEXT, Tv ? L"Component video with 720p or 1080i needs a TV that knows it. The standard decides between 60 Hz (NTSC) and 50 Hz (PAL, SECAM)." :
        Any ? L"This monitor is not a TV. Choose the TV above." : L"This computer has no output for composite video, S-Video or component video.");
    ShowTvValues();
}

static INT_PTR CALLBACK TvProc(HWND Page, UINT Message, WPARAM w, LPARAM)
{
    if (Message == WM_INITDIALOG)
    {
        for (const wchar_t* s : { L"NTSC", L"NTSC (Japan)", L"PAL", L"SECAM" }) ComboBox_AddString(GetDlgItem(Page, IDC_TVFORMAT), s);
        for (const wchar_t* s : { L"480i or 576i", L"480p or 576p", L"720p", L"1080i" }) ComboBox_AddString(GetDlgItem(Page, IDC_TVCOMPONENT), s);
        for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i) SetDlgItemTextW(Page, IDC_TVLABEL + i, Tunes[i].Name);
        return TRUE;
    }
    const DISPLAY* d = Now();
    if (Busy || !d || d->Now.Port != IGFX_PORT_TV) return FALSE;
    if (Message == WM_HSCROLL) { ShowTvValues(); return TRUE; }
    if (Message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDC_TVDEFAULTS)
    {
        for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i) SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETPOS, TRUE, IsPart(i) ? 87 : 0);
        ShowTvValues();
        return TRUE;
    }
    if (LOWORD(w) != IDC_APPLY) return FALSE;
    CHANGE c = NoChange(*d);
    c.Tv.Format = Choice(Page, IDC_TVFORMAT);
    c.Tv.Component = Choice(Page, IDC_TVCOMPONENT);
    for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i)
    {
        const int v = Slider(Page, IDC_TVSLIDER + i);
        c.Tv.*Tunes[i].Value = IsPart(i) && v == 87 ? 0 : v;
    }
    if (memcmp(&c.Tv, &d->Now.Tv, sizeof(c.Tv))) Try(c);
    return TRUE;
}

// ---- Fourth page: power saving, for the whole adapter ----

static void ShowPowerState()
{
    const HWND Page = Pages[3];
    const DISPLAY* d = Now();
    const UINT32 Can = d ? d->Now.SavingCan : 0, On = d ? d->Now.Saving.Features : 0, Works = d ? d->Now.SavingNow : 0;
    auto State = [&](UINT32 Feature, const wchar_t* Text, const wchar_t* Waits)
    {
        if (!(Can & Feature)) return std::wstring(d ? L"This computer cannot do it." : L"");
        return std::wstring(Text) + (!(On & Feature) ? L"" : Works & Feature ? L"\nWorking now." : Waits);
    };
    Say(Page, IDC_SLEEP_TEXT, State(IGFX_SAVE_SELF_REFRESH, L"The picture stays the same. Only with one screen, and not while a film plays.", L"\nNot possible right now."));
    Say(Page, IDC_DIM_TEXT, State(IGFX_SAVE_DIMMING, L"Less light behind the screen, and brighter colors make up for it. Very bright spots lose some detail.",
                                  L"\nWaiting: only on battery, and not while a film plays."));
}

static void ReadPowerPage()
{
    const HWND Page = Pages[3];
    const DISPLAY* d = Now();
    const UINT32 Can = d ? d->Now.SavingCan : 0;
    const IGFX_SAVING_SETTINGS s = d ? d->Now.Saving : IGFX_SAVING_SETTINGS{};
    CheckDlgButton(Page, IDC_SLEEP, s.Features & IGFX_SAVE_SELF_REFRESH ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(Page, IDC_DIM, s.Features & IGFX_SAVE_DIMMING ? BST_CHECKED : BST_UNCHECKED);
    ComboBox_SetCurSel(GetDlgItem(Page, IDC_STRENGTH), std::min(s.Dimming, 2u));
    Enable(Page, IDC_SLEEP, (Can & IGFX_SAVE_SELF_REFRESH) != 0);
    Enable(Page, IDC_DIM, (Can & IGFX_SAVE_DIMMING) != 0);
    Enable(Page, IDC_STRENGTH, (Can & IGFX_SAVE_DIMMING) != 0);
    Enable(Page, IDC_APPLY, Can != 0);
    Say(Page, IDC_POWER_TEXT, Can ? L"This is new and was not tried on many laptops yet. Apply shows it and then asks whether to keep it. If the picture flickers or has stripes, choose Revert or wait 15 seconds." :
        d ? L"These are for laptops with a mobile 945 chipset and for Atom processors with GMA 3150." : L"");
    ShowPowerState();
}

static INT_PTR CALLBACK PowerProc(HWND Page, UINT Message, WPARAM w, LPARAM)
{
    if (Message == WM_INITDIALOG)
    {
        for (const wchar_t* s : { L"Low, hardly visible", L"Medium", L"High, saves the most" }) ComboBox_AddString(GetDlgItem(Page, IDC_STRENGTH), s);
        return TRUE;
    }
    if (Message == WM_SHOWWINDOW)
    {
        if (w) SetTimer(Page, 1, 1000, NULL); else KillTimer(Page, 1);
        return FALSE;
    }
    DISPLAY* d = Now();
    if (Busy || !d || !d->Now.SavingCan) return FALSE;
    if (Message == WM_TIMER)
    {
        // Only what works right now. The rest may be half changed by the user.
        IGFX_DISPLAY Request = {};
        Request.Monitor = d->Now.Monitor;
        if (AskMonitor(*d, &Request) >= 0) d->Now.SavingNow = Request.SavingNow;
        ShowPowerState();
        return TRUE;
    }
    if (Message != WM_COMMAND || LOWORD(w) != IDC_APPLY) return FALSE;
    CHANGE c = NoChange(*d);
    c.Saving.Features = (IsDlgButtonChecked(Page, IDC_SLEEP) ? IGFX_SAVE_SELF_REFRESH : 0) | (IsDlgButtonChecked(Page, IDC_DIM) ? IGFX_SAVE_DIMMING : 0);
    c.Saving.Dimming = std::max(Choice(Page, IDC_STRENGTH), 0);
    if (memcmp(&c.Saving, &d->Now.Saving, sizeof(c.Saving))) Try(c);
    return TRUE;
}

// ---- Main window ----

static void ShowStatus()
{
    const DISPLAY* d = Now();
    std::wstring Text;
    if (!d) Text = L"No monitor uses the Fri915 driver, or its version is too old.";
    else if (d->Device.empty() || !(d->Now.State & IGFX_DISPLAY_SHOWN))
        Text = d->Now.State & IGFX_DISPLAY_CONNECTED ? L"Windows does not use this monitor now. Its own display settings can extend the desktop to it." : L"Nothing is connected here.";
    else
    {
        Text = Describe(d->Now.Timing) + Print(L", %.1f kHz", LineRateOf(d->Now.Timing));
        if (d->Now.State & IGFX_DISPLAY_CLONE) Text += L"\nTwo monitors share this picture.";
    }
    Say(Main, IDC_STATUS, Text);
}

static void ReadPages()
{
    Busy = true;
    ShowStatus();
    ReadModePage();
    ReadSizePage();
    ReadTvPage();
    ReadPowerPage();
    Busy = false;
}

static void Read()
{
    if (Busy) return;
    const int Was = Now() ? (int)Now()->Now.Monitor : -1;
    Displays = ReadDisplays();
    const HWND List = GetDlgItem(Main, IDC_MONITOR);
    ComboBox_ResetContent(List);
    Chosen = -1;
    for (int i = 0; i < (int)Displays.size(); ++i)
    {
        const DISPLAY& d = Displays[i];
        ComboBox_AddString(List, Print(L"%d: %s", i + 1, d.Name.c_str()).c_str());
        if ((int)d.Now.Monitor == Was || (Chosen < 0 && Was < 0 && !d.Device.empty())) Chosen = i;
    }
    if (Chosen < 0 && !Displays.empty()) Chosen = 0;
    ComboBox_SetCurSel(List, Chosen);
    ReadPages();
}

static void ShowPage()
{
    const int Page = TabCtrl_GetCurSel(GetDlgItem(Main, IDC_TABS));
    for (int i = 0; i < (int)ARRAYSIZE(Pages); ++i) ShowWindow(Pages[i], i == Page ? SW_SHOW : SW_HIDE);
}

static INT_PTR CALLBACK MainProc(HWND Dialog, UINT Message, WPARAM w, LPARAM l)
{
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            Main = Dialog;
            SendMessageW(Dialog, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(Instance, MAKEINTRESOURCEW(IDI_PANEL), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
            SendMessageW(Dialog, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(Instance, MAKEINTRESOURCEW(IDI_PANEL), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
            static const struct { const wchar_t* Name; int Id; DLGPROC Proc; } All[] =
                { { L"Resolution", IDD_MODE, ModeProc }, { L"Size and position", IDD_SIZE, SizeProc }, { L"TV", IDD_TV, TvProc }, { L"Power", IDD_POWER, PowerProc } };
            const HWND Tabs = GetDlgItem(Dialog, IDC_TABS);
            for (int i = 0; i < (int)ARRAYSIZE(Pages); ++i)
            {
                TCITEMW Item = { TCIF_TEXT };
                Item.pszText = (wchar_t*)All[i].Name;
                TabCtrl_InsertItem(Tabs, i, &Item);
                Pages[i] = CreateDialogParamW(Instance, MAKEINTRESOURCEW(All[i].Id), Dialog, All[i].Proc, 0);
                EnableThemeDialogTexture(Pages[i], ETDT_ENABLETAB);
            }
            RECT r;
            GetClientRect(Tabs, &r);
            TabCtrl_AdjustRect(Tabs, FALSE, &r);
            MapWindowPoints(Tabs, Dialog, (POINT*)&r, 2);
            for (HWND Page : Pages) SetWindowPos(Page, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, 0);
            Read();
            ShowPage();
            return TRUE;
        }
        case WM_NOTIFY:
            if (((NMHDR*)l)->code == TCN_SELCHANGE) ShowPage();
            return FALSE;
        case WM_DISPLAYCHANGE:
            // Windows sends several while it is not finished.
            if (!Busy) SetTimer(Dialog, 1, 1000, NULL);
            return TRUE;
        case WM_TIMER:
            KillTimer(Dialog, 1);
            if (IsWindowEnabled(Dialog)) Read();
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDC_MONITOR && HIWORD(w) == CBN_SELCHANGE && !Busy) { Chosen = Choice(Dialog, IDC_MONITOR); ReadPages(); }
            else if (LOWORD(w) == IDCANCEL && !Busy) EndDialog(Dialog, 0);
            return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(_In_ HINSTANCE This, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
    Instance = This;
    // One is enough. They would undo each other's changes.
    if (const HWND Other = FindWindowW(L"#32770", Title)) { SetForegroundWindow(Other); return 0; }
    const INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&Controls);
    DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_MAIN), NULL, MainProc, 0);
    return 0;
}
