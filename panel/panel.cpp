// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// fri915-panel.exe: resolutions, refresh rates and timings of the user's own, size and position of
// the picture, its colors, brightness and contrast of the monitor itself, power saving, the colors of
// videos, the settings of 3D programs and of a TV, profiles that hold all of these, and a report about
// the hardware.
// Position and colors change while the user moves them, and go back without OK or Apply. Everything
// that could leave the screen black is shown first, and goes back after 15 seconds without an answer.
// To look at it without the driver:
//   rc /dFRI915_PANEL_DEMO panel.rc && cl /DFRI915_PANEL_DEMO /EHsc /MT panel.cpp panel.res /link /manifest:embed
// "panel 640x400" looks as on a desktop with only that much room, and "panel guides" draws the red
// lines and arrows of the size page and the black bars on the real screen.
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shlwapi.lib")
#include "display.h"
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <commdlg.h>
#include <objidl.h>
#include <shlwapi.h>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; } // display.h turned the macros off.
#pragma warning(push)
#pragma warning(disable: 4458)
#include <gdiplus.h>
#pragma warning(pop)
#include "colors.h"
#include "light.h"
#include "report.h"
#include "saturation.h"
#include "programs.h"
#include "profiles.h"
#include "menu.h"
#include "resource.h"
#ifdef FRI915_PANEL_DEMO
#include "demo.h"
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

#define CONFIRM_SECONDS 15

static HINSTANCE Instance;
enum { PAGE_MODE, PAGE_SIZE, PAGE_COLOR, PAGE_DISPLAY, PAGE_VIDEO, PAGE_GAMES, PAGE_TV, PAGE_INFO, PAGE_COUNT };
static HWND Main, Pages[PAGE_COUNT];
static std::vector<DISPLAY> Displays;
static int Chosen = -1;
static bool Busy; // A change is on its way, or the controls are being filled
static const wchar_t* const Title = L"Fri915 display settings";

// What is saved. Previews do not change it.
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
    std::wstring s = Print(L"%u x %u, %.2f Hz%s, %.2f MHz", WidthOf(t), HeightOf(t), RefreshOf(t), IsInterlaced(t) ? L" interlaced" : L"", t.ClockKHz / 1000.0);
    if (t.Left | t.Right | t.Top | t.Bottom) s += Print(L", in a signal of %u x %u", t.HActive, t.VActive);
    return s;
}

// ---- Small screens ----

// Everything in a dialog is measured in the letters of its font. A smaller one makes room, for example
// when Windows shows everything larger on a netbook.
static int Points = 9;

static std::vector<BYTE> Template(int Id)
{
    const HRSRC Found = FindResourceW(Instance, MAKEINTRESOURCEW(Id), RT_DIALOG);
    const BYTE* Data = (const BYTE*)LockResource(LoadResource(Instance, Found));
    std::vector<BYTE> t(Data, Data + SizeofResource(Instance, Found));
    // The size of the font follows 26 bytes, the menu, the class and the title of a DLGTEMPLATEEX.
    const WORD* w = (const WORD*)&t[26];
    for (int i = 0; i < 3; ++i) if (*w == 0xFFFF) w += 2; else while (*w++) {}
    *(WORD*)w = (WORD)Points;
    return t;
}

static bool Fits(SIZE Room)
{
    static const wchar_t Letters[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    const std::vector<BYTE> t = Template(IDD_MAIN);
    const HDC Dc = GetDC(NULL);
    const HFONT Font = CreateFontW(-MulDiv(Points, GetDeviceCaps(Dc, LOGPIXELSY), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
    const HGDIOBJ Before = SelectObject(Dc, Font);
    TEXTMETRICW m = {};
    SIZE e = {};
    GetTextMetricsW(Dc, &m);
    GetTextExtentPoint32W(Dc, Letters, 52, &e);
    DeleteObject(SelectObject(Dc, Before));
    ReleaseDC(NULL, Dc);
    RECT r = { 0, 0, MulDiv(*(const WORD*)&t[22], (e.cx / 26 + 1) / 2, 4), MulDiv(*(const WORD*)&t[24], m.tmHeight, 8) };
    AdjustWindowRectEx(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    return r.right - r.left <= Room.cx && r.bottom - r.top <= Room.cy;
}

// After another resolution
static void KeepOnScreen(HWND Window)
{
    MONITORINFO Info = { sizeof(Info) };
    RECT r;
    if (IsIconic(Window) || !GetMonitorInfoW(MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST), &Info) || !GetWindowRect(Window, &r)) return;
    const RECT& w = Info.rcWork;
    const int x = std::max(std::min(r.left, w.right - r.right + r.left), w.left), y = std::max(std::min(r.top, w.bottom - r.bottom + r.top), w.top);
    if (x != r.left || y != r.top) SetWindowPos(Window, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---- The question ----

static void ShowGuides(const DISPLAY* d);
static void HideGuides();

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
        Say(Dialog, IDC_COUNTDOWN, Print(Left == 1 ? L"Previous settings will be restored in %d second." : L"Previous settings will be restored in %d seconds.", Left));
    };
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            q = (QUESTION*)l;
            SetWindowLongPtrW(Dialog, DWLP_USER, l);
            const IGFX_TIMING& t = q->Display->Now.Timing;
            std::wstring Text = L"Do you want to keep these settings?";
            if (q->Display->Now.State & IGFX_DISPLAY_SHOWN) Text += Print(L"\n%s: %u x %u, %.2f Hz%s", q->Display->Name.c_str(), WidthOf(t), HeightOf(t), RefreshOf(t), IsInterlaced(t) ? L" interlaced" : L"");
            Say(Dialog, IDC_QUESTION, Text);
            Count();
            CenterOn(Dialog, q->Display->Device);
            ShowGuides(q->Display); // Does it fit now?
            SetForegroundWindow(Dialog);
            SetTimer(Dialog, 1, 200, NULL);
            // Someone who sees nothing may press Enter in a panic, so cancel.
            SetFocus(GetDlgItem(Dialog, IDCANCEL));
            return FALSE;
        }
        case WM_TIMER: Count(); return TRUE;
        case WM_DISPLAYCHANGE:
            CenterOn(Dialog, q->Display->Device);
            ShowGuides(q->Display);
            return TRUE;
        case WM_DESTROY: HideGuides(); return TRUE;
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
static void Changed();

static void Complain(const wchar_t* Text) { MessageBoxW(Main, Text, Title, MB_OK | MB_ICONWARNING); }

// ---- What is on the screen before anybody pressed Apply ----

static struct { IGFX_MONITOR_SETTINGS Settings; IGFX_COLOR_SETTINGS Colors; IGFX_TIMING Timing; int Saturation; } Live;
static VIDEO_SETTINGS KeptVideo = PlainVideo; // The drivers already follow the sliders, so the registry may hold something else.
static HWND Edges[4];
static RECT Inner; // What the edges leave free, in pixels of the desktop
static HWND Guides[8]; // Four lines, then four arrows
static bool Away; // The user is in another program

// The monitor's own settings. Kept is what comes back without OK or Apply, and Sent is what it was told last.
static struct
{
    std::wstring Device; // Whose settings these are, or empty if it is no monitor that could have them
    LIGHT_STATE State;
    LIGHT Kept[LIGHT_COUNT];
    int Sent[LIGHT_COUNT];
    unsigned Question;   // For TakeLights
} Light;

static void SendLight(int Which, int Value)
{
    if (Light.State != LIGHT_READY || !Light.Kept[Which].Most || Light.Sent[Which] == Value) return;
    Light.Sent[Which] = Value;
    SetLight(Light.Device, Which, Value);
}

static void ShowLive(const IGFX_MONITOR_SETTINGS& Settings, const IGFX_COLOR_SETTINGS& Colors, int Saturation)
{
    const DISPLAY* d = Now();
    if (d && (memcmp(&Settings, &Live.Settings, sizeof(Settings)) || memcmp(&Colors, &Live.Colors, sizeof(Colors))))
    {
        IGFX_DISPLAY r = d->Now;
        r.Command = IGFX_DISPLAY_SET;
        r.Settings = Settings;
        r.Colors = Colors;
        if (AskMonitor(*d, &r) >= 0)
        {
            Live.Settings = Settings;
            Live.Colors = Colors;
            Live.Timing = r.Timing;
        }
    }
    if (Saturation == Live.Saturation) return;
    Live.Saturation = Saturation;
    if (Saturation == SavedSaturation()) ForgetSaturation();
    else PreviewSaturation(Main, Saturation);
}

static bool IsShown(const HWND* Windows) { return Windows[0] && IsWindowVisible(Windows[0]); }

static void HideEdges()
{
    if (!IsShown(Edges)) return;
    for (HWND e : Edges) ShowWindow(e, SW_HIDE);
    if (!IsShown(Guides)) SetWindowPos(Main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void HideGuides()
{
    if (!IsShown(Guides)) return;
    for (HWND g : Guides) ShowWindow(g, SW_HIDE);
    if (!IsShown(Edges)) SetWindowPos(Main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Windows in one color that the mouse goes through
static void MakeOverlay(HWND* Windows, int Count, const wchar_t* Class, HBRUSH Color)
{
    if (Windows[0]) return;
    WNDCLASSW c = {};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = Instance;
    c.lpszClassName = Class;
    c.hbrBackground = Color;
    RegisterClassW(&c);
    for (int i = 0; i < Count; ++i)
    {
        Windows[i] = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED, Class, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, Instance, NULL);
        SetLayeredWindowAttributes(Windows[i], 0, 255, LWA_ALPHA);
    }
}

#ifdef FRI915_PANEL_DEMO
static bool DemoGuides() { return wcsstr(GetCommandLineW(), L" guides") != NULL; }
#endif

// Another size of the desktop has to wait for Windows, so black bars show on the monitor for what will
// be free around it. FALSE if there is nothing to cover. A picture that grows again has no room for it.
static bool ShowEdges(const IGFX_TIMING& t)
{
#ifdef FRI915_PANEL_DEMO
    if (t.HTotal && !DemoGuides()) return false; // It must not cover the screen of a PC that has nothing to do with it.
#endif
    const DISPLAY* d = Now();
    DEVMODEW m;
    // From the sync, which stays where it is for the monitor
    auto x = [](const IGFX_TIMING& a) { return a.Left - a.HSyncStart; };
    auto y = [](const IGFX_TIMING& a) { return a.Top - a.VSyncStart; };
    const IGFX_TIMING& Was = Live.Timing;
    const int w = WidthOf(Was), h = HeightOf(Was);
    const int Left = std::max(x(t) - x(Was), 0), Top = std::max(y(t) - y(Was), 0);
    const int Right = std::min(x(t) - x(Was) + (int)WidthOf(t), w), Bottom = std::min(y(t) - y(Was) + (int)HeightOf(t), h);
    if (!d || !CurrentMode(*d, &m) || (int)m.dmPelsWidth != w || (int)m.dmPelsHeight != h || m.dmDisplayOrientation != DMDO_DEFAULT ||
        (!Left && !Top && Right == w && Bottom == h) || Right <= Left || Bottom <= Top) { HideEdges(); return false; }
    MakeOverlay(Edges, ARRAYSIZE(Edges), L"Fri915Edge", (HBRUSH)GetStockObject(BLACK_BRUSH));
    Inner = { m.dmPosition.x + Left, m.dmPosition.y + Top, m.dmPosition.x + Right, m.dmPosition.y + Bottom };
    SetWindowPos(Main, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    const RECT Parts[4] = { { 0, 0, w, Top }, { 0, Bottom, w, h }, { 0, Top, Left, Bottom }, { Right, Top, w, Bottom } };
    for (int i = 0; i < 4; ++i)
        SetWindowPos(Edges[i], Main, m.dmPosition.x + Parts[i].left, m.dmPosition.y + Parts[i].top, Parts[i].right - Parts[i].left, Parts[i].bottom - Parts[i].top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

static bool CanAdjust();

// A red line around the picture and an arrow into each corner, while the page for its size is open.
// The size is right when the monitor shows all of them.
static void ShowGuides(const DISPLAY* d)
{
#ifdef FRI915_PANEL_DEMO
    if (!DemoGuides()) return; // See ShowEdges
#endif
    const int Page = TabCtrl_GetCurSel(GetDlgItem(Main, IDC_TABS));
    const bool Tv = d && d->Now.Port == IGFX_PORT_TV && (d->Now.State & IGFX_DISPLAY_SHOWN);
    DEVMODEW m;
    if (Away || IsIconic(Main) || !(Page == PAGE_SIZE ? CanAdjust() : Page == PAGE_TV && Tv) || !CurrentMode(*d, &m)) { HideGuides(); return; }
    RECT r = { m.dmPosition.x, m.dmPosition.y, m.dmPosition.x + (int)m.dmPelsWidth, m.dmPosition.y + (int)m.dmPelsHeight };
    if (IsShown(Edges)) r = Inner;
    static const HBRUSH Red = CreateSolidBrush(RGB(255, 0, 0));
    MakeOverlay(Guides, ARRAYSIZE(Guides), L"Fri915Guide", Red);
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int Line = std::max(h / 270, 3), Size = std::min(w, h) / 8, Gap = 2 * Line;
    const RECT Places[8] =
    {
        { r.left, r.top, w, Line }, { r.left, r.bottom - Line, w, Line }, { r.left, r.top, Line, h }, { r.right - Line, r.top, Line, h },
        { r.left + Gap, r.top + Gap, Size, Size }, { r.right - Gap - Size, r.top + Gap, Size, Size },
        { r.left + Gap, r.bottom - Gap - Size, Size, Size }, { r.right - Gap - Size, r.bottom - Gap - Size, Size, Size },
    };
    // The panel stays in front of them.
    SetWindowPos(Main, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    for (int i = 0; i < 8; ++i)
    {
        if (i >= 4)
        {
            // Into the upper left corner, in percent
            static const POINT Arrow[] = { { 0, 0 }, { 60, 0 }, { 41, 19 }, { 100, 78 }, { 78, 100 }, { 19, 41 }, { 0, 60 } };
            POINT p[ARRAYSIZE(Arrow)];
            for (int k = 0; k < (int)ARRAYSIZE(Arrow); ++k)
            {
                p[k] = { Arrow[k].x * Size / 100, Arrow[k].y * Size / 100 };
                if (i & 1) p[k].x = Size - p[k].x;
                if (i >= 6) p[k].y = Size - p[k].y;
            }
            SetWindowRgn(Guides[i], CreatePolygonRgn(p, ARRAYSIZE(p), WINDING), TRUE); // Belongs to Windows from now on
        }
        SetWindowPos(Guides[i], Main, Places[i].left, Places[i].top, Places[i].right, Places[i].bottom, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

static void Restore()
{
    HideGuides();
    HideEdges();
    if (const DISPLAY* d = Now()) ShowLive(d->Now.Settings, d->Now.Colors, SavedSaturation());
    if (!(LoadVideo() == KeptVideo)) SaveVideo(KeptVideo);
    for (int i = 0; i < LIGHT_COUNT; ++i) SendLight(i, Light.Kept[i].Value);
}

// Buttons fade from one look to the next, in bitmaps that they share with those of the question. When
// the screen changes meanwhile, a button may keep the picture of another one, or a black one.
static void DrawAgain(HWND Window)
{
    EnumChildWindows(Window, [](HWND Child, LPARAM) -> BOOL { BufferedPaintStopAllAnimations(Child); return TRUE; }, 0);
    RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// Quiet: nothing can go wrong, so there is no question. Saturation: in percent, or -1 for the saved one
static bool Try(const CHANGE& c, bool Quiet = false, int Saturation = -1)
{
    DISPLAY* d = Now();
    if (!d || Busy) return false;
    const HWND Focus = GetFocus();
    HideGuides();
    HideEdges();
    Busy = true;
    const HCURSOR Before = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    EnableWindow(Main, FALSE);
    DISPLAY Changed = *d;
    RECT Place;
    GetWindowRect(Main, &Place);
    const RESULT r = TryChange(&Changed, c, Quiet ? [](void*, const DISPLAY&) { return true; } : Ask, NULL);
    if (r == RESULT_KEPT && Saturation >= 0) SaveSaturation(Saturation);
    else if (Live.Saturation != SavedSaturation()) ForgetSaturation();
    EnableWindow(Main, TRUE);
    SetCursor(Before);
    // Windows moves all windows away from a monitor that it reads again.
    if (r != RESULT_KEPT) SetWindowPos(Main, NULL, Place.left, Place.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    if (!MonitorFromWindow(Main, MONITOR_DEFAULTTONULL)) CenterOn(Main, L"");
    SetWindowPos(Main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(Main);
    Busy = false;
    Read();
    // A disabled window loses the keyboard, and Windows does not give it back.
    if (!IsChild(Main, GetFocus()))
        SendMessageW(Main, WM_NEXTDLGCTL, (WPARAM)(IsChild(Main, Focus) && IsWindowEnabled(Focus) && IsWindowVisible(Focus) ? Focus : GetDlgItem(Main, IDOK)), TRUE);
    SetTimer(Main, 2, 400, NULL);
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
    if (d.Port == IGFX_PORT_DVI && !(d.State & IGFX_DISPLAY_DP) && t.ClockKHz > 165000) return L"DVI ends at 165 MHz. Many monitors show nothing with a faster clock.";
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
    CheckDlgButton(Dialog, IDC_INTERLACED, IsInterlaced(t) ? BST_CHECKED : BST_UNCHECKED);
    for (int Id : { IDC_CLOCK, IDC_HPOSITIVE, IDC_VPOSITIVE }) Enable(Dialog, Id, Manual);
    Enable(Dialog, IDC_HZ, !Manual && !Fixed);
    Enable(Dialog, IDC_METHOD, !Fixed);
    Enable(Dialog, IDC_INTERLACED, !Fixed);
    e->Filling = false;

    const wchar_t* Why = WhyNot(t, e->Display->Now.MaxClockKHz);
    std::wstring Info = Fixed ? L"This screen always gets the same signal, and the picture is scaled to it." : !t.HTotal ? L"" :
        Print(L"Signal: %u x %u of %u x %u, %.2f kHz, %.2f Hz%s", t.HActive, t.VActive, t.HTotal, t.VTotal, LineRateOf(t), RefreshOf(t), IsInterlaced(t) ? L" interlaced" : L"");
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
    const bool Interlaced = IsDlgButtonChecked(Dialog, IDC_INTERLACED) != 0;
    const int w = Number(IDC_WIDTH) + Left + Right, h = Number(IDC_HEIGHT) + Top + Bottom;
    if (Method != METHOD_MANUAL)
    {
        if (e->Method == METHOD_MANUAL) SetDlgItemTextW(Dialog, IDC_HZ, Print(L"%.4g", RefreshOf(e->Timing)).c_str());
        e->Hz = Decimal(Dialog, IDC_HZ);
        e->Timing = w >= 320 && h >= 200 && e->Hz >= 10 && e->Hz <= 500 ? Calculate(Method, w, h, e->Hz, e->Display->Now.Port != IGFX_PORT_VGA, Interlaced) : IGFX_TIMING{};
    }
    else if (e->Method == METHOD_MANUAL) // Otherwise it starts with what the formula had
        e->Timing = MakeTiming(std::min(Decimal(Dialog, IDC_CLOCK), 1000.0) * 1000, w, Number(IDC_HFRONT), Number(IDC_HSYNC), Number(IDC_HBACK),
                               h, Number(IDC_VFRONT), Number(IDC_VSYNC), Number(IDC_VBACK),
                               IsDlgButtonChecked(Dialog, IDC_HPOSITIVE) != 0, IsDlgButtonChecked(Dialog, IDC_VPOSITIVE) != 0);
    else
    {
        const IGFX_TIMING& t = e->Display->Now.Timing; // Or with the exact signal of now, if it is for the same picture
        if ((int)t.HActive == w && (int)t.VActive == h && t.Left == Left && t.Right == Right && t.Top == Top && t.Bottom == Bottom && IsInterlaced(t) == Interlaced && fabs(RefreshOf(t) - e->Hz) < 0.6) e->Timing = t;
    }
    e->Timing.Flags = (e->Timing.Flags & ~IGFX_TIMING_INTERLACED) | (Interlaced ? IGFX_TIMING_INTERLACED : 0);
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
                LOWORD(w) == IDC_HPOSITIVE || LOWORD(w) == IDC_VPOSITIVE || LOWORD(w) == IDC_INTERLACED) ReadTiming(Dialog, e, LOWORD(w));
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
    if (DialogBoxIndirectParamW(Instance, (const DLGTEMPLATE*)Template(IDD_TIMING).data(), Main, TimingProc, (LPARAM)&e) != 1) return;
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
    c.Interlaced = IsInterlaced(e.Timing);
    Try(c);
}

// ---- First page: resolution ----

// The refresh rate of a mode as an entry of the list holds it. The interlaced ones have another bit and
// come after all others.
#define RATE_INTERLACED 0x10000u
static DWORD RateOf(const DEVMODEW& m) { return ShownRate(m) | (IsInterlaced(m) ? RATE_INTERLACED : 0); }

static void FillRates(HWND Page, DWORD Wanted)
{
    const LPARAM Size = ChoiceData(Page, IDC_RESOLUTION), Bits = ChoiceData(Page, IDC_BITS);
    const HWND List = GetDlgItem(Page, IDC_RATE);
    std::vector<DWORD> Rates;
    if (const DISPLAY* d = Now())
        for (const DEVMODEW& m : ModesOf(*d))
            if (m.dmPelsWidth == LOWORD(Size) && m.dmPelsHeight == HIWORD(Size) && m.dmBitsPerPel == (DWORD)Bits) Rates.push_back(RateOf(m));
    std::sort(Rates.begin(), Rates.end());
    Rates.erase(std::unique(Rates.begin(), Rates.end()), Rates.end());
    ComboBox_ResetContent(List);
    int Best = -1;
    for (DWORD r : Rates)
    {
        const int i = ComboBox_AddString(List, Print(r & RATE_INTERLACED ? L"%u Hz interlaced" : L"%u Hz", LOWORD(r)).c_str());
        ComboBox_SetItemData(List, i, r);
        if (Best < 0 || abs((int)(r - Wanted)) < abs((int)(ComboBox_GetItemData(List, Best) - Wanted))) Best = i;
    }
    ComboBox_SetCurSel(List, Best);
}

static void ReadModePage()
{
    const HWND Page = Pages[PAGE_MODE], Sizes = GetDlgItem(Page, IDC_RESOLUTION), Bits = GetDlgItem(Page, IDC_BITS), Own = GetDlgItem(Page, IDC_OWN);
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
    FillRates(Page, RateOf(Current));

    // Other monitors get a signal of each size and scale it by themselves.
    const bool Fixed = d && (d->Now.State & IGFX_DISPLAY_FIXED), Scales = d && (d->Now.State & IGFX_DISPLAY_SCALES);
    const HWND Scaling = GetDlgItem(Page, IDC_SCALING);
    ComboBox_ResetContent(Scaling);
    for (const wchar_t* Name : { L"Keep the aspect ratio", L"Fill the screen", L"Original size" }) ComboBox_AddString(Scaling, Name); // As IGFX_SCALE_*
    if (Scales) ComboBox_AddString(Scaling, L"Use monitor scaling");
    ComboBox_SetCurSel(Scaling, d ? d->Now.Settings.Scaling : IGFX_SCALE_ASPECT);
    for (int Id : { IDC_SCALING, IDC_SCALING_TEXT }) ShowWindow(GetDlgItem(Page, Id), Fixed || Scales ? SW_SHOW : SW_HIDE);

    ListBox_ResetContent(Own);
    const bool Tv = d && d->Now.Port == IGFX_PORT_TV;
    for (UINT32 i = 0; d && i < d->Now.Settings.Count; ++i) ListBox_AddString(Own, Describe(d->Now.Settings.Modes[i]).c_str());
    if (d) ListBox_SetCurSel(Own, FindTiming(d->Now.Settings, d->Now.Timing));
    for (int Id : { IDC_RESOLUTION, IDC_RATE, IDC_BITS, IDC_SCALING }) Enable(Page, Id, Shown);
    Enable(Page, IDC_NEW, Shown && !Tv);
    Enable(Page, IDC_OWN, Shown && !Tv);

    for (int Id : { IDC_EDIT, IDC_REMOVE }) Enable(Page, Id, Shown && !Tv && ListBox_GetCurSel(Own) >= 0);
    Say(Page, IDC_HINT, Tv ? L"The signal of a TV follows its standard. See the TV page." :
        Fixed ? L"This screen always gets the same signal, and other resolutions are scaled to it." : L"Windows lists them together with the others.");
}

static void ReadSizePage();

// Is something else chosen than what Windows has now?
static bool PickedMode(DEVMODEW* m)
{
    const HWND Page = Pages[PAGE_MODE];
    const DISPLAY* d = Now();
    if (!d || !CurrentMode(*d, m)) return false;
    const LPARAM Size = ChoiceData(Page, IDC_RESOLUTION);
    const DWORD Rate = (DWORD)ChoiceData(Page, IDC_RATE);
    return Size && Rate && (LOWORD(Size) != m->dmPelsWidth || HIWORD(Size) != m->dmPelsHeight || Rate != RateOf(*m));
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
        case IDC_RATE:
        {
            if (HIWORD(w) != CBN_SELCHANGE) return TRUE;
            if (LOWORD(w) != IDC_RATE) FillRates(Page, (DWORD)ChoiceData(Page, IDC_RATE));
            DEVMODEW m;
            if (PickedMode(&m)) ReadSizePage(); // The other page changes the resolution too. The last one counts.
            Changed();
            return TRUE;
        }
        case IDC_SCALING:
            if (HIWORD(w) == CBN_SELCHANGE) Changed();
            return TRUE;
        case IDC_OWN:
            if (HIWORD(w) == LBN_SELCHANGE) for (int Id : { IDC_EDIT, IDC_REMOVE }) Enable(Page, Id, Index >= 0);
            if (HIWORD(w) == LBN_DBLCLK && Index >= 0) EditTiming(Index, d->Now.Settings.Modes[Index], METHOD_MANUAL);
            return TRUE;
        case IDC_NEW:
        {
            DEVMODEW m;
            if (!CurrentMode(*d, &m)) return TRUE;
            const double Hz = d->Now.State & IGFX_DISPLAY_FIXED ? 60 : floor(RefreshOf(d->Now.Timing) + 0.5);
            EditTiming(-1, Calculate(METHOD_AUTO, m.dmPelsWidth, m.dmPelsHeight, Hz, d->Now.Port != IGFX_PORT_VGA), METHOD_AUTO);
            return TRUE;
        }
        case IDC_EDIT:
            if (Index >= 0) EditTiming(Index, d->Now.Settings.Modes[Index], METHOD_MANUAL);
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
static bool Original; // Without the borders and without the own signal behind them

static int PartOf(unsigned Desktop, unsigned Active) { return Active ? (int)((Desktop * 100 + Active / 2) / Active) : 100; }

static IGFX_TIMING Adjusted()
{
    const DISPLAY* d = Now();
    if (!d) return {};
    const IGFX_TIMING& Was = d->Now.Timing;
    IGFX_TIMING t = Was;
    if (Original)
    {
        t.Left = t.Right = t.Top = t.Bottom = 0;
        return t;
    }
    // Without a move of the slider the size stays, whatever it is.
    const int x = Slider(Pages[PAGE_SIZE], IDC_PARTX), y = Slider(Pages[PAGE_SIZE], IDC_PARTY);
    t = Adjust(Was, x == FirstX ? 0 : x, y == FirstY ? 0 : y, OffsetX, OffsetY);
    if (d->Now.Port != IGFX_PORT_DVI) return t;
    // Digital monitors know where the picture starts, whatever the sync says.
    t.HSyncStart = Was.HSyncStart;
    t.HSyncEnd = Was.HSyncEnd;
    t.VSyncStart = Was.VSyncStart;
    t.VSyncEnd = Was.VSyncEnd;
    return t;
}

static bool SameSize(const IGFX_TIMING& a, const IGFX_TIMING& b) { return WidthOf(a) == WidthOf(b) && HeightOf(a) == HeightOf(b); }

static bool CanAdjust()
{
    const DISPLAY* d = Now();
    return d && (d->Now.State & IGFX_DISPLAY_SHOWN) && !(d->Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_SCALED)) && d->Now.Port != IGFX_PORT_TV;
}

static void ShowSizePage()
{
    const HWND Page = Pages[PAGE_SIZE];
    const DISPLAY* d = Now();
    const bool Can = CanAdjust();
    const IGFX_TIMING t = Adjusted();
    for (int Id : { IDC_LEFT, IDC_RIGHT, IDC_UP, IDC_DOWN, IDC_CENTER, IDC_PARTX, IDC_PARTY, IDC_BOTH }) Enable(Page, Id, Can);
    Enable(Page, IDC_RESET, Can && !Original && (!SameTiming(t, d->Now.Timing) || FindTiming(d->Now.Settings, d->Now.Timing) >= 0));
    Say(Page, IDC_PARTX_TEXT, Print(L"%d %%", Slider(Page, IDC_PARTX)));
    Say(Page, IDC_PARTY_TEXT, Print(L"%d %%", Slider(Page, IDC_PARTY)));
    if (!Can)
    {
        Say(Page, IDC_OFFSET, L"");
        Say(Page, IDC_RESULT, !d ? L"" : d->Now.Port == IGFX_PORT_TV ? L"See the TV page." : d->Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_SCALED) ? L"See the scaling options on the Resolution page." : L"Not possible with this screen.");
    }
    else
    {
        std::wstring Text = Print(L"%d pixels, %d lines", OffsetX, OffsetY);
        if (d->Now.Port == IGFX_PORT_DVI && !(t.Left | t.Right | t.Top | t.Bottom)) Text = L"Digital monitors: make the picture smaller first to move it.";
        Say(Page, IDC_OFFSET, Text);
        const bool Same = SameSize(t, d->Now.Timing);
        Text = Print(Same ? L"Desktop: %u x %u, %.2f Hz" : L"Desktop after Apply: %u x %u, %.2f Hz", WidthOf(t), HeightOf(t), RefreshOf(t));
        if (Original) Text += L"\nThe monitor gets its usual signal again.";
        else if (!Same && Edges[0] && IsWindowVisible(Edges[0])) Text += L"\nThe black bars show what stays free around it.";
        Say(Page, IDC_RESULT, Text);
    }
    InvalidateRect(GetDlgItem(Page, IDC_PREVIEW), NULL, FALSE);
}

static void ReadSizePage()
{
    const HWND Page = Pages[PAGE_SIZE];
    const DISPLAY* d = Now();
    Original = false;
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

static void SizeChanged()
{
    // Not both at once, see ModeProc
    DEVMODEW m;
    if (PickedMode(&m))
    {
        const int Bits = Choice(Pages[PAGE_MODE], IDC_BITS);
        ReadModePage();
        ComboBox_SetCurSel(GetDlgItem(Pages[PAGE_MODE], IDC_BITS), Bits);
    }
    Changed();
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
        Original = false;
        SizeChanged();
        return TRUE;
    }
    if (Message != WM_COMMAND) return FALSE;
    const DISPLAY& d = *Now();
    const int Before[] = { OffsetX, OffsetY };
    switch (LOWORD(w))
    {
        case IDC_LEFT:  OffsetX -= 4; break;
        case IDC_RIGHT: OffsetX += 4; break;
        case IDC_UP:    OffsetY -= 2; break;
        case IDC_DOWN:  OffsetY += 2; break;
        case IDC_CENTER: OffsetX = OffsetY = 0; break;
        case IDC_RESET:
        {
            const bool Own = FindTiming(d.Now.Settings, d.Now.Timing) >= 0;
            Busy = true;
            ReadSizePage();
            if (Own) for (int Id : { IDC_PARTX, IDC_PARTY }) SendDlgItemMessageW(Page, Id, TBM_SETPOS, TRUE, 100);
            Original = Own;
            Busy = false;
            SizeChanged();
            return TRUE;
        }        case IDC_BOTH: break;
        default: return FALSE;
    }
    Original = false;
    // Not further than it goes
    const IGFX_TIMING t = Adjusted();
    const int x = OffsetX, y = OffsetY;
    OffsetX = Before[0];
    OffsetY = Before[1];
    const IGFX_TIMING Was = Adjusted();
    if (t.Left != Was.Left || t.HSyncStart != Was.HSyncStart || !x) OffsetX = x;
    if (t.Top != Was.Top || t.VSyncStart != Was.VSyncStart || !y) OffsetY = y;
    SizeChanged();
    return TRUE;
}

// ---- Third page: colors ----

// What the user picked for red, green, and blue. The sliders on the page show one of them, or all three.
static IGFX_COLOR_SLIDERS ColorSliders[IGFX_COLORS] = { { 0, 0, 100 }, { 0, 0, 100 }, { 0, 0, 100 } };

// The colors that the sliders change, from First to before End
static void ChosenColors(unsigned* First, unsigned* End)
{
    const int Choices = Choice(Pages[PAGE_COLOR], IDC_COLORCHOICE); // The first entry is all of them.
    *First = Choices > 0 ? Choices - 1 : 0;
    *End = Choices > 0 ? Choices : IGFX_COLORS;
}

static IGFX_COLOR_SETTINGS PickedColors()
{
    // What an older panel saved may have been calculated differently, but nobody changed it.
    const DISPLAY* d = Now();
    bool Same = d != NULL;
    for (unsigned i = 0; i < IGFX_COLORS && Same; ++i) Same = SameSliders(ColorSliders[i], SlidersOf(d->Now.Colors, i));
    return Same ? d->Now.Colors : MakeColors(ColorSliders);
}
static int PickedSaturation() { return Slider(Pages[PAGE_COLOR], IDC_COLORSLIDER + 3); }

static void ShowColorPage()
{
    const HWND Page = Pages[PAGE_COLOR];
    unsigned First, End;
    ChosenColors(&First, &End);
    // Red, green, and blue may differ while the sliders stand for all of them.
    bool Same[3] = { true, true, true };
    for (unsigned i = First + 1; i < End; ++i)
    {
        Same[0] = Same[0] && ColorSliders[i].Brightness == ColorSliders[First].Brightness;
        Same[1] = Same[1] && ColorSliders[i].Contrast == ColorSliders[First].Contrast;
        Same[2] = Same[2] && ColorSliders[i].Gamma == ColorSliders[First].Gamma;
    }
    Say(Page, IDC_COLORVALUE, Same[0] ? Print(L"%d", ColorSliders[First].Brightness) : L"Mixed");
    Say(Page, IDC_COLORVALUE + 1, Same[1] ? Print(L"%d", ColorSliders[First].Contrast) : L"Mixed");
    Say(Page, IDC_COLORVALUE + 2, Same[2] ? Print(L"%.2f", ColorSliders[First].Gamma / 100.0) : L"Mixed");
    Say(Page, IDC_COLORVALUE + 3, Print(L"%d %%", PickedSaturation()));
    Enable(Page, IDC_RESET, PickedColors().Sliders[0].Gamma || PickedSaturation() != 100);
    InvalidateRect(GetDlgItem(Page, IDC_SAMPLE), NULL, FALSE);
}

// Moves the sliders to what was picked for the chosen color.
static void SetColorSliders(int Saturation)
{
    unsigned First, End;
    ChosenColors(&First, &End);
    const IGFX_COLOR_SLIDERS& c = ColorSliders[First];
    static const int Ranges[4][3] = { { -100, 100, 10 }, { -100, 100, 10 }, { IGFX_GAMMA_LEAST, IGFX_GAMMA_MOST, 10 }, { 0, 200, 10 } };
    const int Values[4] = { c.Brightness, c.Contrast, (int)c.Gamma, Saturation };
    for (int i = 0; i < 4; ++i)
    {
        SendDlgItemMessageW(Pages[PAGE_COLOR], IDC_COLORSLIDER + i, TBM_SETRANGEMIN, FALSE, Ranges[i][0]);
        SendDlgItemMessageW(Pages[PAGE_COLOR], IDC_COLORSLIDER + i, TBM_SETRANGEMAX, TRUE, Ranges[i][1]);
        SendDlgItemMessageW(Pages[PAGE_COLOR], IDC_COLORSLIDER + i, TBM_SETPAGESIZE, 0, Ranges[i][2]);
        SendDlgItemMessageW(Pages[PAGE_COLOR], IDC_COLORSLIDER + i, TBM_SETPOS, TRUE, Values[i]);
    }
}

static void PickColors(const IGFX_COLOR_SETTINGS& c, int Saturation)
{
    for (unsigned i = 0; i < IGFX_COLORS; ++i) ColorSliders[i] = SlidersOf(c, i);
    SetColorSliders(Saturation);
}

static void ReadColorPage()
{
    const HWND Page = Pages[PAGE_COLOR], List = GetDlgItem(Page, IDC_COLORCHOICE);
    const DISPLAY* d = Now();
    const bool Shown = d && (d->Now.State & IGFX_DISPLAY_SHOWN), Mix = d && CanSaturate();
    if (!ComboBox_GetCount(List))
    {
        for (const wchar_t* Name : { L"All", L"Red", L"Green", L"Blue" }) ComboBox_AddString(List, Name);
        ComboBox_SetCurSel(List, 0);
    }
    Enable(Page, IDC_COLORCHOICE, Shown);
    PickColors(d ? d->Now.Colors : IGFX_COLOR_SETTINGS{}, SavedSaturation());
    for (int i = 0; i < 4; ++i) for (int Id : { IDC_COLORSLIDER, IDC_COLORVALUE }) Enable(Page, Id + i, i < 3 ? Shown : Mix);
    Say(Page, IDC_COLORTEXT, !d ? L"" : Mix ? L"Saturation is the same on all monitors. Games that own the whole screen keep theirs." : !WindowsSaturates() ? L"Saturation is not available on Windows Vista. It needs Windows 7 or later, with Aero turned on." : L"Saturation is not available while Aero is turned off. To use it, choose an Aero theme in Windows.");
    ShowColorPage();
}

// The photo and the strip, as large as they fit without another shape
static std::vector<UINT32> LoadSample(int w, int h)
{
    std::vector<UINT32> Pixels(w * h);
    const int Photo = h * 1000 / 1125, Gap = std::max(h / 160, 1); // White, between the two
    for (int y = Photo; y < h; ++y) for (int x = 0; x < w; ++x) Pixels[y * w + x] = y < Photo + Gap ? 0xFFFFFF : StripColor((x + 0.5) / w);
    ULONG_PTR Token = 0;
    const Gdiplus::GdiplusStartupInput Input;
    const HRSRC Found = FindResourceW(Instance, MAKEINTRESOURCEW(IDR_SAMPLE), RT_RCDATA);
    IStream* Stream = Found ? SHCreateMemStream((const BYTE*)LockResource(LoadResource(Instance, Found)), SizeofResource(Instance, Found)) : NULL;
    if (Stream && Gdiplus::GdiplusStartup(&Token, &Input, NULL) == Gdiplus::Ok)
    {
        {
            Gdiplus::Bitmap Picture(Stream), Target(w, Photo, w * 4, PixelFormat32bppRGB, (BYTE*)Pixels.data());
            Gdiplus::Graphics g(&Target);
            Gdiplus::ImageAttributes Edge;
            Edge.SetWrapMode(Gdiplus::WrapModeTileFlipXY); // Or the edges mix with black.
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            g.DrawImage(&Picture, Gdiplus::Rect(0, 0, w, Photo), 0, 0, Picture.GetWidth(), Picture.GetHeight(), Gdiplus::UnitPixel, &Edge);
        }
        Gdiplus::GdiplusShutdown(Token);
    }
    if (Stream) Stream->Release();
    return Pixels;
}

// The monitor changes the sample like everything else on it. Only on another one it has to be drawn
// the way it will look. On the page for videos, the sample is a video.
static void DrawSample(const DRAWITEMSTRUCT& i, const VIDEO_SETTINGS* Video = NULL)
{
    const int Room = i.rcItem.right - i.rcItem.left, w = std::min(Room, (int)(i.rcItem.bottom - i.rcItem.top) * 16 / 9), h = w * 9 / 16;
    static std::vector<UINT32> Plain;
    static int PlainWidth;
    if (w < 16) return;
    if (PlainWidth != w)
    {
        PlainWidth = w;
        Plain = LoadSample(w, h);
    }
    std::vector<UINT32> Drawn = Video && (Video->Noise || Video->Sharpness) ? FilterVideo(Plain, w, h, Video->Noise, Video->Sharpness) : Plain;
    const IGFX_COLOR_SETTINGS c = PickedColors();
#ifdef FRI915_PANEL_DEMO
    const bool Here = false;
#else
    MONITORINFOEXW Info = {};
    Info.cbSize = sizeof(Info);
    GetMonitorInfoW(MonitorFromWindow(i.hwndItem, MONITOR_DEFAULTTONEAREST), &Info);
    const bool Here = Now() && Now()->Device == Info.szDevice;
#endif
    if (Video) for (UINT32& v : Drawn) v = ApplyVideoColors(Video->Brightness, Video->Contrast, Video->Hue, Video->Saturation, v);
    if (!Here && c.Sliders[0].Gamma) for (UINT32& v : Drawn) v = ApplyColors(c, v);
    BITMAPINFO b = {};
    b.bmiHeader.biSize = sizeof(b.bmiHeader);
    b.bmiHeader.biWidth = w;
    b.bmiHeader.biHeight = -h;
    b.bmiHeader.biPlanes = 1;
    b.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(i.hDC, i.rcItem.left, i.rcItem.top, w, h, 0, 0, 0, h, Drawn.data(), &b, DIB_RGB_COLORS);
}

static INT_PTR CALLBACK ColorProc(HWND Page, UINT Message, WPARAM w, LPARAM l)
{
    if (Message == WM_INITDIALOG) return TRUE;
    if (Message == WM_DRAWITEM) { DrawSample(*(const DRAWITEMSTRUCT*)l); return TRUE; }
    if (Busy || !Now()) return FALSE;
    if (Message == WM_HSCROLL)
    {
        // Only the slider that moved, because the others may stand for three different values.
        const int Id = GetDlgCtrlID((HWND)l), Value = Slider(Page, Id);
        unsigned First, End;
        ChosenColors(&First, &End);
        for (unsigned i = First; i < End; ++i)
        {
            if (Id == IDC_COLORSLIDER) ColorSliders[i].Brightness = Value;
            else if (Id == IDC_COLORSLIDER + 1) ColorSliders[i].Contrast = Value;
            else if (Id == IDC_COLORSLIDER + 2) ColorSliders[i].Gamma = Value;
        }
        Changed();
        return TRUE;
    }
    if (Message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDC_COLORCHOICE && HIWORD(w) == CBN_SELCHANGE)
    {
        SetColorSliders(PickedSaturation());
        ShowColorPage();
        return TRUE;
    }
    if (LOWORD(w) != IDC_RESET) return FALSE;
    PickColors({}, IsWindowEnabled(GetDlgItem(Page, IDC_COLORSLIDER + 3)) ? 100 : PickedSaturation());
    Changed();
    return TRUE;
}

// ---- Fourth page: brightness and contrast of the monitor itself ----

static bool LightChanges()
{
    bool Any = false;
    for (int i = 0; i < LIGHT_COUNT; ++i) Any = Any || (Light.State == LIGHT_READY && Light.Kept[i].Most && Light.Sent[i] != Light.Kept[i].Value);
    return Any;
}

static void ShowLights()
{
    const HWND Page = Pages[PAGE_DISPLAY];
    const DISPLAY* d = Now();
    const bool Ready = Light.State == LIGHT_READY;
    for (int i = 0; i < LIGHT_COUNT; ++i)
    {
        const LIGHT l = { Light.Sent[i], Ready ? Light.Kept[i].Most : 0 };
        Say(Page, IDC_LIGHTVALUE + i, l.Most ? Print(L"%d %%", PercentOf(l)) : L"");
        for (int Id : { IDC_LIGHTSLIDER, IDC_LIGHTVALUE }) Enable(Page, Id + i, l.Most != 0);
    }
    const wchar_t* Text = L"Changes DisplayPort monitors directly, like the buttons on the monitor. To change only the picture that your PC sends, use the Color page.";
    if (!d) Text = L"";
    else if (d->Device.empty() || !(d->Now.State & IGFX_DISPLAY_SHOWN)) Text = L"This monitor is not in use.";
    else if (d->Now.Port == IGFX_PORT_PANEL) Text = L"To change the brightness of a laptop screen, use the keys of your laptop or the power options of Windows.";
    else if (d->Now.Port == IGFX_PORT_TV) Text = L"Your TV does not support this option.";
    else if (Light.State == LIGHT_UNKNOWN) Text = L"Reading the settings of your monitor...";
    else if (Light.State == LIGHT_SHARED) Text = L"Two monitors share this picture. Extend the desktop or use only one of them first.";
    else if (Light.State == LIGHT_MISSING) Text = L"Your monitor does not support this option, or it is turned off. Look for \"DDC/CI\" in the menu of your monitor.";
    else if (!Light.Kept[LIGHT_BRIGHTNESS].Most) Text = L"Your monitor does not support changing the brightness.";
    else if (!Light.Kept[LIGHT_CONTRAST].Most) Text = L"Your monitor does not support changing the contrast.";
    Say(Page, IDC_LIGHTTEXT, Text);
}

// Moves the sliders to what is kept.
static void SetLightSliders()
{
    for (int i = 0; i < LIGHT_COUNT; ++i)
    {
        const HWND Control = GetDlgItem(Pages[PAGE_DISPLAY], IDC_LIGHTSLIDER + i);
        SendMessageW(Control, TBM_SETRANGEMIN, FALSE, 0);
        SendMessageW(Control, TBM_SETRANGEMAX, TRUE, std::max(Light.Kept[i].Most, 1));
        SendMessageW(Control, TBM_SETPAGESIZE, 0, std::max(Light.Kept[i].Most / 10, 1));
        SendMessageW(Control, TBM_SETPOS, TRUE, Light.Kept[i].Value);
        Light.Sent[i] = Light.Kept[i].Value;
    }
    ShowLights();
}

// The thread has an answer. It does not count any more if the user moved a slider after the question.
static void TakeLightAnswer()
{
    LIGHT_STATE State;
    LIGHT Lights[LIGHT_COUNT];
    if (!TakeLights(Light.Question, &State, Lights)) return;
    Light.State = State;
    memcpy(Light.Kept, Lights, sizeof(Lights));
    SetLightSliders();
}

// Until the answer comes, the page shows what the same monitor said last.
static void ReadLightControls()
{
    const DISPLAY* d = Now();
    const bool Can = d && (d->Now.State & IGFX_DISPLAY_SHOWN) && d->Now.Port != IGFX_PORT_TV && d->Now.Port != IGFX_PORT_PANEL;
    const std::wstring Device = Can ? d->Device : L"";
    if (Device != Light.Device || Light.State != LIGHT_READY)
    {
        Light.Device = Device;
        Light.State = LIGHT_UNKNOWN;
        memset(Light.Kept, 0, sizeof(Light.Kept));
    }
    SetLightSliders();
    Light.Question = Device.empty() ? 0 : AskLights(Device, Main);
}

// For profiles, which cannot wait for the message.
static void WaitForLights()
{
    if (Light.State != LIGHT_UNKNOWN || Light.Device.empty()) return;
    const HCURSOR Before = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    FinishLights(3000);
    SetCursor(Before);
    TakeLightAnswer();
}

static bool LightMessage(HWND Page, UINT Message, WPARAM w, LPARAM l)
{
    // The user may have turned DDC/CI on meanwhile.
    if (Message == WM_SHOWWINDOW && w && Light.State == LIGHT_MISSING) ReadLightControls();
    if (Message != WM_HSCROLL || Busy || !Now()) return false;
    const int Id = GetDlgCtrlID((HWND)l);
    SendLight(Id - IDC_LIGHTSLIDER, Slider(Page, Id));
    ShowLights();
    Changed();
    return true;
}

// ---- On the same page: power saving, for the whole adapter ----

static void ShowPowerState()
{
    const HWND Page = Pages[PAGE_DISPLAY];
    const DISPLAY* d = Now();
    const UINT32 Can = d ? d->Now.SavingCan : 0, On = d ? d->Now.Saving.Features : 0, Works = d ? d->Now.SavingNow : 0;
    auto State = [&](UINT32 Feature, const wchar_t* Text, const wchar_t* Waits)
    {
        if (!(Can & Feature)) return std::wstring(d ? L"Your system does not support this option." : L"");
        return std::wstring(Text) + (!(On & Feature) ? L"" : Works & Feature ? L" Working now." : Waits);
    };
    Say(Page, IDC_SLEEP_TEXT, State(IGFX_SAVE_SELF_REFRESH, L"Only with one screen, and not while a film plays.", L" Currently inactive."));
    Say(Page, IDC_DIM_TEXT, State(IGFX_SAVE_DIMMING, L"Very bright spots can lose some detail.", L" Currently inactive. Works only on battery, and not while a film plays."));
}

static void ReadPowerControls()
{
    const HWND Page = Pages[PAGE_DISPLAY];
    const DISPLAY* d = Now();
    const UINT32 Can = d ? d->Now.SavingCan : 0;
    const IGFX_SAVING_SETTINGS s = d ? d->Now.Saving : IGFX_SAVING_SETTINGS{};
    CheckDlgButton(Page, IDC_SLEEP, s.Features & IGFX_SAVE_SELF_REFRESH ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(Page, IDC_DIM, s.Features & IGFX_SAVE_DIMMING ? BST_CHECKED : BST_UNCHECKED);
    ComboBox_SetCurSel(GetDlgItem(Page, IDC_STRENGTH), std::min(s.Dimming, 2u));
    Enable(Page, IDC_SLEEP, (Can & IGFX_SAVE_SELF_REFRESH) != 0);
    Enable(Page, IDC_DIM, (Can & IGFX_SAVE_DIMMING) != 0);
    Enable(Page, IDC_STRENGTH, (Can & IGFX_SAVE_DIMMING) != 0);
    Say(Page, IDC_POWER_TEXT, Can ? L"These options are experimental. If the display flickers or shows artifacts after you click OK or Apply, click Revert or wait 15 seconds." :
        d ? L"These options require a mobile 945 chipset, an Atom processor with GMA 3150, or a 4 series chipset with GMA X4500 graphics." : L"");
    ShowPowerState();
}

static bool PowerMessage(HWND Page, UINT Message, WPARAM w)
{
    if (Message == WM_INITDIALOG)
    {
        for (const wchar_t* s : { L"Low, hardly visible", L"Medium", L"High, saves the most" }) ComboBox_AddString(GetDlgItem(Page, IDC_STRENGTH), s);
        return true;
    }
    if (Message == WM_SHOWWINDOW)
    {
        if (w) SetTimer(Page, 1, 1000, NULL); else KillTimer(Page, 1);
        return false;
    }
    DISPLAY* d = Now();
    if (Busy || !d || !d->Now.SavingCan) return false;
    if (Message == WM_TIMER)
    {
        // Only what works right now. The rest may be half changed by the user.
        IGFX_DISPLAY Request = {};
        Request.Monitor = d->Now.Monitor;
        if (AskMonitor(*d, &Request) >= 0) d->Now.SavingNow = Request.SavingNow;
        ShowPowerState();
        return true;
    }
    if (Message != WM_COMMAND) return false;
    Changed();
    return true;
}

static IGFX_SAVING_SETTINGS PickedSaving()
{
    const HWND Page = Pages[PAGE_DISPLAY];
    IGFX_SAVING_SETTINGS s = Now()->Now.Saving;
    if (!Now()->Now.SavingCan) return s;
    s.Features = (IsDlgButtonChecked(Page, IDC_SLEEP) ? IGFX_SAVE_SELF_REFRESH : 0) | (IsDlgButtonChecked(Page, IDC_DIM) ? IGFX_SAVE_DIMMING : 0);
    s.Dimming = std::max(Choice(Page, IDC_STRENGTH), 0);
    return s;
}

static INT_PTR CALLBACK DisplayProc(HWND Page, UINT Message, WPARAM w, LPARAM l) { return LightMessage(Page, Message, w, l) || PowerMessage(Page, Message, w); }

// ---- Fifth page: videos ----

enum { VIDEO_SLIDERS = 6, VIDEO_FILTERS = 4 }; // The last two are filters.

static VIDEO_SETTINGS PickedVideo()
{
    const HWND Page = Pages[PAGE_VIDEO];
    return { Slider(Page, IDC_VIDEOSLIDER), Slider(Page, IDC_VIDEOSLIDER + 1), Slider(Page, IDC_VIDEOSLIDER + 2), Slider(Page, IDC_VIDEOSLIDER + 3),
             Slider(Page, IDC_VIDEOSLIDER + 4), Slider(Page, IDC_VIDEOSLIDER + 5), IsDlgButtonChecked(Page, IDC_FILM) != 0 };
}

static void ShowVideoPage()
{
    const HWND Page = Pages[PAGE_VIDEO];
    const VIDEO_SETTINGS v = PickedVideo();
    Say(Page, IDC_VIDEOVALUE, Print(L"%d", v.Brightness));
    Say(Page, IDC_VIDEOVALUE + 1, Print(L"%d %%", v.Contrast));
    Say(Page, IDC_VIDEOVALUE + 2, Print(L"%d\x00B0", v.Hue));
    Say(Page, IDC_VIDEOVALUE + 3, Print(L"%d %%", v.Saturation));
    Say(Page, IDC_VIDEOVALUE + 4, Print(L"%d %%", v.Noise));
    Say(Page, IDC_VIDEOVALUE + 5, Print(L"%d %%", v.Sharpness));
    Enable(Page, IDC_RESET, !(v == PlainVideo));
    InvalidateRect(GetDlgItem(Page, IDC_SAMPLE), NULL, FALSE);
}

static void PickVideo(const VIDEO_SETTINGS& v)
{
    static const int Ranges[VIDEO_SLIDERS][2] = { { -100, 100 }, { 0, 200 }, { -90, 90 }, { 0, 200 }, { 0, 100 }, { 0, 100 } };
    const int Values[VIDEO_SLIDERS] = { v.Brightness, v.Contrast, v.Hue, v.Saturation, v.Noise, v.Sharpness };
    CheckDlgButton(Pages[PAGE_VIDEO], IDC_FILM, v.Film ? BST_CHECKED : BST_UNCHECKED);
    for (int i = 0; i < VIDEO_SLIDERS; ++i)
    {
        SendDlgItemMessageW(Pages[PAGE_VIDEO], IDC_VIDEOSLIDER + i, TBM_SETRANGEMIN, FALSE, Ranges[i][0]);
        SendDlgItemMessageW(Pages[PAGE_VIDEO], IDC_VIDEOSLIDER + i, TBM_SETRANGEMAX, TRUE, Ranges[i][1]);
        SendDlgItemMessageW(Pages[PAGE_VIDEO], IDC_VIDEOSLIDER + i, TBM_SETPAGESIZE, 0, 10);
        SendDlgItemMessageW(Pages[PAGE_VIDEO], IDC_VIDEOSLIDER + i, TBM_SETPOS, TRUE, Values[i]);
    }
    ShowVideoPage();
}

static INT_PTR CALLBACK VideoProc(HWND, UINT Message, WPARAM w, LPARAM l)
{
    if (Message == WM_INITDIALOG) return TRUE;
    if (Message == WM_DRAWITEM)
    {
        const VIDEO_SETTINGS v = PickedVideo();
        DrawSample(*(const DRAWITEMSTRUCT*)l, &v);
        return TRUE;
    }
    if (Busy || !Now()) return FALSE;
    if (Message == WM_COMMAND && LOWORD(w) == IDC_RESET) PickVideo(PlainVideo);
    else if (Message != WM_HSCROLL && !(Message == WM_COMMAND && LOWORD(w) == IDC_FILM)) return FALSE;
    ShowVideoPage();
    SaveVideo(PickedVideo()); // For a video that plays meanwhile. Cancel brings back what was there.
    Changed();
    return TRUE;
}

// ---- Sixth page: 3D programs ----

static PROGRAMS Programs(1); // With the changes that nobody has applied yet
static bool Gen3;            // Its texture filter takes only four samples, and its videos have no filters.

static PROGRAM* ChosenProgram()
{
    const int Index = Choice(Pages[PAGE_GAMES], IDC_PROGRAM);
    wchar_t Name[MAX_PATH] = L"";
    if (Index > 0) ComboBox_GetLBText(GetDlgItem(Pages[PAGE_GAMES], IDC_PROGRAM), Index, Name);
    for (PROGRAM& p : Programs) if (!_wcsicmp(p.Name.c_str(), Name)) return &p;
    return &Programs[0];
}

static void ShowGamesPage()
{
    const HWND Page = Pages[PAGE_GAMES];
    const PROGRAM& p = *ChosenProgram();
    auto Fill = [&](int Id, std::initializer_list<std::pair<const wchar_t*, int>> Entries, int Value)
    {
        const HWND List = GetDlgItem(Page, Id);
        ComboBox_ResetContent(List);
        if (!p.Name.empty()) ComboBox_SetItemData(List, ComboBox_AddString(List, L"Same as all programs"), AS_FOR_ALL);
        for (const auto& e : Entries) ComboBox_SetItemData(List, ComboBox_AddString(List, e.first), e.second);
        ComboBox_SetCurSel(List, 0);
        // The registry may hold a value from another chip or from the user, which is not in the list.
        for (int i = 0; i < ComboBox_GetCount(List); ++i) if ((int)ComboBox_GetItemData(List, i) <= Value) ComboBox_SetCurSel(List, i);
    };
    Fill(IDC_WAITSYNC, { { L"Let the program decide", VSYNC_PROGRAM }, { L"Off", VSYNC_OFF }, { L"On", VSYNC_ON } }, p.Settings.VSync);
    if (Gen3) Fill(IDC_FILTER, { { L"Let the program decide", 0 }, { L"Off", 1 }, { L"2x", 2 }, { L"4x", 4 } }, p.Settings.Anisotropy);
    else Fill(IDC_FILTER, { { L"Let the program decide", 0 }, { L"Off", 1 }, { L"2x", 2 }, { L"4x", 4 }, { L"8x", 8 }, { L"16x", 16 } }, p.Settings.Anisotropy);
    Say(Page, IDC_WAITSYNC_TEXT, p.Settings.VSync == VSYNC_OFF ? L"Off only works for OpenGL programs. Windows does not allow the driver to turn vertical sync off for Direct3D programs."
                                                              : L"Limits the frame rate to the refresh rate of the monitor, which prevents tearing.");
    Enable(Page, IDC_DROPPROGRAM, !p.Name.empty());
}

static void FillPrograms(const std::wstring& Wanted)
{
    const HWND List = GetDlgItem(Pages[PAGE_GAMES], IDC_PROGRAM);
    ComboBox_ResetContent(List);
    for (const PROGRAM& p : Programs) if (!p.Name.empty()) ComboBox_AddString(List, p.Name.c_str());
    ComboBox_InsertString(List, 0, L"All programs");
    const int Index = Wanted.empty() ? 0 : ComboBox_FindStringExact(List, 0, Wanted.c_str());
    ComboBox_SetCurSel(List, std::max(Index, 0));
    ShowGamesPage();
}

static void AddProgram()
{
    wchar_t Path[MAX_PATH] = L"";
    OPENFILENAMEW o = { sizeof(o) };
    o.hwndOwner = Main;
    o.lpstrFilter = L"Programs (*.exe)\0*.exe\0";
    o.lpstrFile = Path;
    o.nMaxFile = ARRAYSIZE(Path);
    o.lpstrTitle = L"Choose a program";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    const std::wstring Name = PathFindFileNameW(Path);
    if (std::none_of(Programs.begin(), Programs.end(), [&](const PROGRAM& p) { return !_wcsicmp(p.Name.c_str(), Name.c_str()); }))
        Programs.push_back({ Name, { AS_FOR_ALL, AS_FOR_ALL } });
    FillPrograms(Name);
}

static INT_PTR CALLBACK GamesProc(HWND Page, UINT Message, WPARAM w, LPARAM)
{
    if (Message == WM_INITDIALOG) return TRUE;
    if (Message != WM_COMMAND || Busy || !Now()) return FALSE;
    const int Id = LOWORD(w);
    if (Id == IDC_ADDPROGRAM) AddProgram();
    else if (Id == IDC_DROPPROGRAM)
    {
        const std::wstring Name = ChosenProgram()->Name;
        if (Name.empty()) return TRUE;
        Programs.erase(std::remove_if(Programs.begin(), Programs.end(), [&](const PROGRAM& p) { return p.Name == Name; }), Programs.end());
        FillPrograms(L"");
        SendMessageW(Main, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(Page, IDC_PROGRAM), TRUE); // The button is off now.
    }
    else if (HIWORD(w) != CBN_SELCHANGE) return FALSE;
    else if (Id == IDC_PROGRAM) { ShowGamesPage(); return TRUE; }
    else
    {
        GAME_SETTINGS& s = ChosenProgram()->Settings;
        (Id == IDC_WAITSYNC ? s.VSync : s.Anisotropy) = (int)ChoiceData(Page, Id);
        ShowGamesPage();
    }
    Changed();
    return TRUE;
}

// ---- Settings that the kernel driver does not know ----

static bool OwnChanges() { return LightChanges() || !(PickedVideo() == KeptVideo) || !(Programs == LoadPrograms()); }

static bool SaveOwnChanges()
{
    for (int i = 0; i < LIGHT_COUNT; ++i) Light.Kept[i].Value = Light.Sent[i]; // The monitor has them already.
    if (!OwnChanges()) return true;
    const VIDEO_SETTINGS v = PickedVideo();
    if (!SaveVideo(v) || !SavePrograms(Programs)) return false;
    KeptVideo = v;
    return true;
}

static void ReadOwnPages()
{
    KeptVideo = LoadVideo();
    PickVideo(KeptVideo);
    ADAPTER a = {};
    Gen3 = Now() && AskAdapter(*Now(), &a) && a.Info.Generation < 4;
    for (int i = 0; i < VIDEO_SLIDERS; ++i)
        for (int Id : { IDC_VIDEOSLIDER, IDC_VIDEOVALUE }) Enable(Pages[PAGE_VIDEO], Id + i, Now() && !(Gen3 && i >= VIDEO_FILTERS));
    Enable(Pages[PAGE_VIDEO], IDC_FILM, Now() && !Gen3);
    if (!Now()) Enable(Pages[PAGE_VIDEO], IDC_RESET, false);
    const std::wstring Name = ChosenProgram()->Name;
    Programs = LoadPrograms();
    FillPrograms(Name);
    for (int Id : { IDC_PROGRAM, IDC_ADDPROGRAM, IDC_WAITSYNC, IDC_FILTER }) Enable(Pages[PAGE_GAMES], Id, Now() != NULL);
}

// ---- Seventh page: TV ----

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
        Say(Pages[PAGE_TV], IDC_TVVALUE + i, Print(IsPart(i) ? L"%d %%" : L"%d", Slider(Pages[PAGE_TV], IDC_TVSLIDER + i)));
}

static void ReadTvPage()
{
    const HWND Page = Pages[PAGE_TV];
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
    Enable(Page, IDC_RESET, Tv);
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
    if (Message == WM_HSCROLL) { ShowTvValues(); Changed(); return TRUE; }
    if (Message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDC_RESET)
    {
        for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i) SendDlgItemMessageW(Page, IDC_TVSLIDER + i, TBM_SETPOS, TRUE, IsPart(i) ? 87 : 0);
        ShowTvValues();
    }
    else if (HIWORD(w) != CBN_SELCHANGE) return FALSE;
    Changed();
    return TRUE;
}

static IGFX_TV_SETTINGS PickedTv()
{
    const HWND Page = Pages[PAGE_TV];
    IGFX_TV_SETTINGS s = Now()->Now.Tv;
    s.Format = Choice(Page, IDC_TVFORMAT);
    s.Component = Choice(Page, IDC_TVCOMPONENT);
    for (int i = 0; i < (int)ARRAYSIZE(Tunes); ++i)
    {
        const int v = Slider(Page, IDC_TVSLIDER + i);
        s.*Tunes[i].Value = IsPart(i) && v == 87 && s.*Tunes[i].Value != 87 ? 0 : v;
    }
    return s;
}

// ---- Eighth page: information ----

static void ReadInfoPage()
{
    const HCURSOR Before = SetCursor(LoadCursorW(NULL, IDC_WAIT)); // For OpenGL
    Say(Pages[PAGE_INFO], IDC_REPORT, MakeReport(Displays, SavedSaturation()));
    SetCursor(Before);
}

static INT_PTR CALLBACK InfoProc(HWND Page, UINT Message, WPARAM w, LPARAM)
{
    if (Message == WM_INITDIALOG)
    {
        const HDC Dc = GetDC(Page);
        const HFONT Font = CreateFontW(-MulDiv(8, GetDeviceCaps(Dc, LOGPIXELSY), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        ReleaseDC(Page, Dc);
        SendDlgItemMessageW(Page, IDC_REPORT, WM_SETFONT, (WPARAM)Font, FALSE);
        return TRUE;
    }
    if (Message == WM_SHOWWINDOW && w) ReadInfoPage();
    if (Message != WM_COMMAND || LOWORD(w) != IDC_SAVEREPORT) return FALSE;
    std::wstring Text(GetWindowTextLengthW(GetDlgItem(Page, IDC_REPORT)) + 1, 0);
    Text.resize(GetDlgItemTextW(Page, IDC_REPORT, &Text[0], (int)Text.size()));
    wchar_t Path[MAX_PATH] = L"Fri915 report.txt";
    OPENFILENAMEW o = { sizeof(o) };
    o.hwndOwner = Main;
    o.lpstrFilter = L"Text files (*.txt)\0*.txt\0All files\0*.*\0";
    o.lpstrFile = Path;
    o.nMaxFile = ARRAYSIZE(Path);
    o.lpstrDefExt = L"txt";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&o) && !SaveReport(Path, Text)) Complain(L"The report could not be saved there.");
    return TRUE;
}

// ---- All pages together ----

enum WHAT { WHAT_NOTHING, WHAT_COLORS, WHAT_SIGNAL }; // Only WHAT_SIGNAL requires the confirmation prompt.

// Gathers pending changes from all tabs into *c. Sets *Why to an error message if the
// changes cannot be applied (or NULL if valid), and returns the type of change to apply.
static WHAT Collect(CHANGE* c, const wchar_t** Why)
{
    const DISPLAY& d = *Now();
    *c = NoChange(d);
    *Why = NULL;
    WHAT What = WHAT_NOTHING;
    c->Colors = PickedColors();
    if (memcmp(&c->Colors, &d.Now.Colors, sizeof(c->Colors))) What = WHAT_COLORS;

    DEVMODEW m;
    const bool Picked = PickedMode(&m);
    if (CurrentMode(d, &m))
    {
        const unsigned Bits = (unsigned)ChoiceData(Pages[PAGE_MODE], IDC_BITS);
        const IGFX_TIMING t = Adjusted();
        const int Index = FindTiming(d.Now.Settings, d.Now.Timing);
        if (CanAdjust() && (Original || !SameTiming(t, d.Now.Timing)))
        {
            What = WHAT_SIGNAL;
            c->Bits = Bits;
            if (Original) RemoveTiming(&c->Settings, Index);
            else if (*Why = WhyNot(t, d.Now.MaxClockKHz), !*Why && !PutTiming(&c->Settings, Index, t)) *Why = L"There is room for eight resolutions of your own. Remove one first.";
            if (d.Now.State & IGFX_DISPLAY_CLONE) *Why = L"Two monitors share this picture and its signal. Extend the desktop or use only one of them first.";
            // Without the own signal, only a mode from the list of the monitor is left.
            DEVMODEW Full;
            if (!Original || FindWindowsMode(d, WidthOf(t), HeightOf(t), Bits, RefreshOf(t), IsInterlaced(t), &Full))
            {
                c->Width = WidthOf(t);
                c->Height = HeightOf(t);
                c->Hz = RefreshOf(t);
                c->Interlaced = IsInterlaced(t);
            }
        }
        else if (Picked || Bits != m.dmBitsPerPel)
        {
            What = WHAT_SIGNAL;
            const LPARAM Size = ChoiceData(Pages[PAGE_MODE], IDC_RESOLUTION);
            c->Width = LOWORD(Size);
            c->Height = HIWORD(Size);
            c->Bits = Bits;
            const DWORD Rate = (DWORD)ChoiceData(Pages[PAGE_MODE], IDC_RATE);
            c->Hz = LOWORD(Rate);
            c->Interlaced = (Rate & RATE_INTERLACED) != 0;
        }
    }
    if (d.Now.State & (IGFX_DISPLAY_FIXED | IGFX_DISPLAY_SCALES)) c->Settings.Scaling = Choice(Pages[PAGE_MODE], IDC_SCALING);
    if (c->Settings.Scaling != d.Now.Settings.Scaling) What = WHAT_SIGNAL;
    if (d.Now.Port == IGFX_PORT_TV) c->Tv = PickedTv();
    c->Saving = PickedSaving();
    if (memcmp(&c->Tv, &d.Now.Tv, sizeof(c->Tv)) || memcmp(&c->Saving, &d.Now.Saving, sizeof(c->Saving))) What = WHAT_SIGNAL;
    return What;
}

static void EnableApply(bool On)
{
    const HWND Button = GetDlgItem(Main, IDC_APPLY);
    if (!On && GetFocus() == Button) SendMessageW(Main, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(Main, IDOK), TRUE); // The keyboard would be lost.
    EnableWindow(Button, On);
}

// The user moved something. The monitor follows at once if that needs no new resolution.
static void Changed()
{
    const DISPLAY* d = Now();
    if (Busy || !d) return;
    const IGFX_TIMING t = Adjusted();
    const bool New = CanAdjust() && !(d->Now.State & IGFX_DISPLAY_CLONE) && !SameTiming(t, d->Now.Timing);
    IGFX_MONITOR_SETTINGS Settings = d->Now.Settings;
    if (New && !Original && SameSize(t, d->Now.Timing) && !WhyNot(t, d->Now.MaxClockKHz) && !PutTiming(&Settings, FindTiming(Settings, d->Now.Timing), t)) Settings = d->Now.Settings;
    ShowLive(Settings, PickedColors(), PickedSaturation());
    if (New && !SameSize(t, d->Now.Timing)) ShowEdges(t);
    else HideEdges();
    ShowGuides(d);
    ShowSizePage();
    ShowColorPage();
    CHANGE c;
    const wchar_t* Why;
    EnableApply(Collect(&c, &Why) != WHAT_NOTHING || PickedSaturation() != SavedSaturation() || OwnChanges());
}

// FALSE if the user does not want it after all, or it did not work
static bool Apply()
{
    if (Busy) return false;
    if (!Now()) return true;
    CHANGE c;
    const wchar_t* Why;
    const WHAT What = Collect(&c, &Why);
    const int Saturation = PickedSaturation() != SavedSaturation() ? PickedSaturation() : -1;
    if (Why) { Complain(Why); return false; }
    // First, because reading the monitors again would forget them.
    const bool Good = SaveOwnChanges();
    if (!Good) Complain(L"The settings for videos and 3D programs could not be saved.");
    if (What != WHAT_NOTHING) return Try(c, What == WHAT_COLORS, Saturation) && Good;
    const bool Mixed = Saturation < 0 || SaveSaturation(Saturation);
    Read();
    if (!Mixed) Complain(L"The saturation could not be saved.");
    return Good && Mixed;
}

// ---- Profiles ----

static INT_PTR CALLBACK ProfileProc(HWND Dialog, UINT Message, WPARAM w, LPARAM l)
{
    if (Message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(Dialog, DWLP_USER, l);
        SendDlgItemMessageW(Dialog, IDC_PROFILENAME, EM_LIMITTEXT, PROFILE_NAME_ROOM - 1, 0);
        Enable(Dialog, IDOK, false);
        return TRUE;
    }
    if (Message != WM_COMMAND) return FALSE;
    wchar_t Text[PROFILE_NAME_ROOM] = L"";
    GetDlgItemTextW(Dialog, IDC_PROFILENAME, Text, ARRAYSIZE(Text));
    const std::wstring Name = CleanName(Text);
    if (LOWORD(w) == IDC_PROFILENAME && HIWORD(w) == EN_CHANGE) Enable(Dialog, IDOK, !Name.empty());
    else if (LOWORD(w) == IDCANCEL) EndDialog(Dialog, 0);
    else if (LOWORD(w) == IDOK && !Name.empty())
    {
        *(std::wstring*)GetWindowLongPtrW(Dialog, DWLP_USER) = Name;
        EndDialog(Dialog, 1);
    }
    return TRUE;
}

static bool Sure(const std::wstring& Question) { return MessageBoxW(Main, Question.c_str(), Title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES; }

static void SaveAsProfile()
{
    // The profile holds what is applied, so changes that are still waiting are applied first.
    if (IsWindowEnabled(GetDlgItem(Main, IDC_APPLY)) && !Apply()) return;
    std::wstring Name;
    if (DialogBoxIndirectParamW(Instance, (const DLGTEMPLATE*)Template(IDD_PROFILE).data(), Main, ProfileProc, (LPARAM)&Name) != 1) return;
    for (const std::wstring& Known : ProfileNames())
        if (!_wcsicmp(Known.c_str(), Name.c_str()) && !Sure(L"The profile \"" + Known + L"\" already exists. Do you want to replace it?")) return;
    PROFILE p;
    const bool Made = Now() && MakeProfile(*Now(), Name, &p);
    WaitForLights();
    for (int i = 0; Made && Light.State == LIGHT_READY && i < LIGHT_COUNT; ++i) p.Light[i] = PercentOf(Light.Kept[i]);
    if (!Made) Complain(L"This monitor is not in use, so there is nothing to save.");
    else if (!SaveProfile(p)) Complain(L"The profile could not be saved.");
}

static void ApplyProfile(const std::wstring& Name)
{
    PROFILE p;
    if (!LoadProfile(Name, &p)) { Complain(L"This profile is damaged. Delete it and save it again."); return; }
    if (!Now()) return;
    Restore(); // The profile takes the place of changes that are still waiting.
    CHANGE c;
    if (const wchar_t* Why = UseProfile(p, *Now(), &c)) { Read(); Complain(Why); return; }
    const int Saturation = CanSaturate() && p.Saturation != SavedSaturation() ? p.Saturation : -1;
    // The question should show it as well. This also starts the process that does it, which saving alone does not.
    if (Saturation >= 0) ShowLive(Live.Settings, Live.Colors, Saturation);
    if (!Try(c, !ChangesPicture(*Now(), c), Saturation)) return;
    WaitForLights();
    for (int i = 0; i < LIGHT_COUNT; ++i)
    {
        if (Light.State != LIGHT_READY || !Light.Kept[i].Most || p.Light[i] < 0) continue;
        SendLight(i, FromPercent(Light.Kept[i], p.Light[i]));
        Light.Kept[i].Value = Light.Sent[i];
    }
    if (!SaveVideo(p.Video) || !SavePrograms(p.Programs)) Complain(L"The settings for videos and 3D programs could not be saved.");
    Read();
}

// The menu of the button: all profiles, then what can be done with them
static void ShowProfiles()
{
    if (Busy) return;
    enum { SAVE_AS = 1, USE = 1000, REMOVE = 5000, MOST = 4000 };
    std::vector<std::wstring> Names = ProfileNames();
    if (Names.size() > MOST) Names.resize(MOST);
    const HMENU Menu = CreatePopupMenu(), Old = CreatePopupMenu();
    for (size_t i = 0; i < Names.size(); ++i)
    {
        std::wstring Text = Names[i];
        for (size_t k = 0; (k = Text.find(L'&', k)) != std::wstring::npos; k += 2) Text.insert(k, L"&"); // Or it would underline the next letter.
        AppendMenuW(Menu, MF_STRING, USE + i, Text.c_str());
        AppendMenuW(Old, MF_STRING, REMOVE + i, Text.c_str());
    }
    if (Names.empty()) AppendMenuW(Menu, MF_STRING | MF_GRAYED, 0, L"No profiles saved");
    AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(Menu, MF_STRING, SAVE_AS, L"&Save current settings...");
    AppendMenuW(Menu, MF_POPUP | (Names.empty() ? MF_GRAYED : 0), (UINT_PTR)Old, L"&Delete");
    TPMPARAMS Around = { sizeof(Around) };
    GetWindowRect(GetDlgItem(Main, IDC_PROFILES), &Around.rcExclude);
    const int Id = TrackPopupMenuEx(Menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_VERTICAL, Around.rcExclude.left, Around.rcExclude.bottom, Main, &Around);
    DestroyMenu(Menu); // Together with the one inside
    if (Id == SAVE_AS) SaveAsProfile();
    else if (Id >= REMOVE)
    {
        const std::wstring& Name = Names[Id - REMOVE];
        if (Sure(L"Do you want to delete the profile \"" + Name + L"\"?") && !RemoveProfile(Name)) Complain(L"The profile could not be deleted.");
    }
    else if (Id >= USE) ApplyProfile(Names[Id - USE]);
}

// ---- Main window ----

static void ShowStatus()
{
    const DISPLAY* d = Now();
    std::wstring Text;
    if (!d) Text = L"No monitor uses the Fri915 driver, or its version is too old.";
    else if (d->Device.empty() || !(d->Now.State & IGFX_DISPLAY_SHOWN))
        Text = d->Now.State & IGFX_DISPLAY_CONNECTED ? L"Not in use. The display settings of Windows can extend the desktop to it." : L"Nothing is connected here.";
    else
    {
        Text = Describe(d->Now.Timing) + Print(L", %.1f kHz", LineRateOf(d->Now.Timing));
        if (d->Now.State & IGFX_DISPLAY_CLONE) Text += L". Two monitors share this picture.";
    }
    Say(Main, IDC_STATUS, Text);
}

static void ReadPages()
{
    Busy = true;
    HideEdges();
    if (const DISPLAY* d = Now())
    {
        Live.Settings = d->Now.Settings;
        Live.Colors = d->Now.Colors;
        Live.Timing = d->Now.Timing;
    }
    Live.Saturation = SavedSaturation();
    ShowStatus();
    ReadModePage();
    ReadSizePage();
    ReadColorPage();
    ReadLightControls();
    ReadOwnPages();
    ReadTvPage();
    ReadPowerControls();
    if (IsWindowVisible(Pages[PAGE_INFO])) ReadInfoPage();
    EnableApply(false);
    DEVMODEW m;
    Enable(Main, IDC_PROFILES, Now() && (Now()->Now.State & IGFX_DISPLAY_SHOWN) && CurrentMode(*Now(), &m));
    ShowGuides(Now());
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
    ShowGuides(Now());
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
                { { L"Resolution", IDD_MODE, ModeProc }, { L"Size and position", IDD_SIZE, SizeProc }, { L"Color", IDD_COLOR, ColorProc },
                  { L"Display", IDD_DISPLAY, DisplayProc }, { L"Video", IDD_VIDEO, VideoProc }, { L"3D", IDD_GAMES, GamesProc },
                  { L"TV", IDD_TV, TvProc }, { L"Information", IDD_INFO, InfoProc } };
            const HWND Tabs = GetDlgItem(Dialog, IDC_TABS);
            // All tabs should be visible at once. If the small letters for a netbook are not enough for that, there is
            // less room around the names. Six pixels are what Windows uses by itself.
            for (int Padding = 6; Padding >= 1; --Padding)
            {
                TabCtrl_DeleteAllItems(Tabs);
                if (Padding < 6) TabCtrl_SetPadding(Tabs, Padding, 3);
                for (int i = 0; i < (int)ARRAYSIZE(Pages); ++i)
                {
                    TCITEMW Item = { TCIF_TEXT };
                    Item.pszText = (wchar_t*)All[i].Name;
                    TabCtrl_InsertItem(Tabs, i, &Item);
                }
                RECT Last = {}, Whole;
                TabCtrl_GetItemRect(Tabs, ARRAYSIZE(Pages) - 1, &Last);
                GetClientRect(Tabs, &Whole);
                if (Last.right <= Whole.right) break;
            }
            for (int i = 0; i < (int)ARRAYSIZE(Pages); ++i)
            {
                Pages[i] = CreateDialogIndirectParamW(Instance, (const DLGTEMPLATE*)Template(All[i].Id).data(), Dialog, All[i].Proc, 0);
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
        case WM_LIGHT:
            TakeLightAnswer();
            return TRUE;
        case WM_DISPLAYCHANGE:
            // Windows sends several while it is not finished.
            if (!Busy) SetTimer(Dialog, 1, 1000, NULL);
            SetTimer(Dialog, 2, 400, NULL);
            return TRUE;
        case WM_TIMER:
            KillTimer(Dialog, w);
            if (w == 2) { KeepOnScreen(Dialog); DrawAgain(Dialog); }
            else if (IsWindowEnabled(Dialog)) { Restore(); Read(); }
            return TRUE;
        case WM_ACTIVATEAPP: // The arrows would be in the way of other programs.
            Away = !w;
            if (IsWindowEnabled(Dialog)) ShowGuides(Now());
            return FALSE;
        case WM_SIZE:
            if (IsWindowEnabled(Dialog)) ShowGuides(Now());
            return FALSE;
        case WM_EXITSIZEMOVE: // Maybe to another monitor
            ShowColorPage();
            return TRUE;
        case WM_ENDSESSION:
            if (w) { Restore(); FinishLights(1000); }
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDC_MONITOR && HIWORD(w) == CBN_SELCHANGE && !Busy) { Restore(); Chosen = Choice(Dialog, IDC_MONITOR); ReadPages(); }
            else if (LOWORD(w) == IDC_APPLY) Apply();
            else if (LOWORD(w) == IDC_PROFILES) ShowProfiles();
            else if (LOWORD(w) == IDOK && Apply()) EndDialog(Dialog, 1);
            else if (LOWORD(w) == IDCANCEL && !Busy) { Restore(); EndDialog(Dialog, 0); }
            return TRUE;
    }
    return FALSE;
}

#ifndef FRI915_PANEL_DEMO
static bool IsAdmin()
{
    HANDLE Token;
    TOKEN_ELEVATION e = {};
    DWORD Size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) return false;
    const bool Good = GetTokenInformation(Token, TokenElevation, &e, sizeof(e), &Size) && e.TokenIsElevated;
    CloseHandle(Token);
    return Good;
}
#endif

int WINAPI wWinMain(_In_ HINSTANCE This, _In_opt_ HINSTANCE, _In_ LPWSTR Line, _In_ int)
{
    Instance = This;
#ifndef FRI915_PANEL_DEMO
    if (!wcsncmp(Line, SATURATION_SWITCH, wcslen(SATURATION_SWITCH))) return ReadDisplays().empty() ? 0 : RunSaturation(This, wcsstr(Line, L"preview") != NULL);
    if (!wcsncmp(Line, MENU_SWITCH, wcslen(MENU_SWITCH)))
    {
        if (wcsstr(Line, L"now")) return InstallMenu();
        PrepareMenu();
        return 0;
    }
    if (!wcsstr(Line, L"/admin")) PrepareMenu();
    // Once is enough. Without UAC nothing would change.
    if (!IsAdmin() && !wcsstr(Line, L"/admin"))
    {
        const std::wstring Path = OwnPath();
        SHELLEXECUTEINFOW e = { sizeof(e) };
        e.lpVerb = L"runas";
        e.lpFile = Path.c_str();
        e.lpParameters = L"/admin";
        e.nShow = SW_SHOWNORMAL;
        return !ShellExecuteExW(&e);
    }
#else
#endif
    // One is enough. They would undo each other's changes.
    if (const HWND Other = FindWindowW(L"#32770", Title)) { SetForegroundWindow(Other); return 0; }
    const INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&Controls);
    RECT Work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    SIZE Room = { Work.right - Work.left, Work.bottom - Work.top };
#ifdef FRI915_PANEL_DEMO
    swscanf_s(Line, L"%ldx%ld", &Room.cx, &Room.cy);
#endif
    while (Points > 7 && !Fits(Room)) --Points;
    DialogBoxIndirectParamW(Instance, (const DLGTEMPLATE*)Template(IDD_MAIN).data(), NULL, MainProc, 0);
    FinishLights(2000); // The last value may still be on its way to the monitor.
    return 0;
}
