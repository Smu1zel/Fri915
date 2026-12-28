// MS-PL. Two monitors at once: extended desktop, the same picture on both, and programs on either one.
// multi-check                  lists the monitors and measures the refresh rate of each
// multi-check extend | clone   changes what they show, then measures
// multi-check only <n>         only monitor <n> of the list of connected ones (QueryDisplayConfig)
// multi-check swap             makes the other display the main one
// multi-check modes <n>        all modes of display <n>, while the rate of the others must not change
// multi-check mode <n> <width> <height>  this mode on display <n>, until the next change
// multi-check flip <n> [seconds] [interval]  fullscreen Direct3D 9 on display <n>, green frames only
// multi-check both [seconds] [interval]  the same on all displays at once, each with its own color
// multi-check background       is the background there after one monitor, two, and a small mode? With Aero on
//                              and a picture that is not black.
// multi-check windows          do windows show all of themselves after they grew past the largest texture, and
//                              after a monitor came or went? With Aero on and two monitors side by side.
// multi-check pointer          moves the pointer over all displays and draws a window on each
// Run it on the desktop. Software cannot read what a monitor gets, so look at them as well.
// gcc -O2 -Wall -static multi-check.c -o multi-check.exe -ld3d9 -luser32 -lgdi32
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { HDC dc; UINT adapter; LUID luid; UINT source; } OPEN_ADAPTER;
typedef struct { UINT adapter, device, source; } WAIT_BLANK;
typedef LONG (WINAPI *OPEN_FN)(OPEN_ADAPTER *);
typedef LONG (WINAPI *WAIT_FN)(const WAIT_BLANK *);
typedef LONG (WINAPI *CLOSE_FN)(const UINT *);

enum { MOST = 4, GAPS = 90 };
struct display {
   char name[32];
   RECT at;
   DEVMODEA mode;
   BOOL primary;
   double hz;
   int late;
   LONG error;
} displays[MOST];
static int count, checks, failures;

static void check(int ok, const char *what, int n)
{
   checks++;
   if (ok) return;
   failures++;
   printf("FAIL %s, display %d\n", what, n);
}

static BOOL CALLBACK add(HMONITOR monitor, HDC dc, LPRECT rect, LPARAM unused)
{
   MONITORINFOEXA info = {.cbSize = sizeof(info)};
   if (count == MOST || !GetMonitorInfoA(monitor, (MONITORINFO *)&info)) return TRUE;
   struct display *d = &displays[count++];
   strcpy(d->name, info.szDevice);
   d->at = info.rcMonitor;
   d->primary = info.dwFlags & MONITORINFOF_PRIMARY;
   d->mode.dmSize = sizeof(d->mode);
   EnumDisplaySettingsA(d->name, ENUM_CURRENT_SETTINGS, &d->mode);
   return TRUE;
}

static int by_name(const void *a, const void *b)
{
   return strcmp(((const struct display *)a)->name, ((const struct display *)b)->name);
}

static void find(void)
{
   count = 0;
   memset(displays, 0, sizeof(displays));
   EnumDisplayMonitors(NULL, NULL, add, 0);
   qsort(displays, count, sizeof(*displays), by_name);
}

static int order(const void *a, const void *b)
{
   const LONGLONG x = *(const LONGLONG *)a, y = *(const LONGLONG *)b;
   return (x > y) - (x < y);
}

static void measure(struct display *d)
{
   HMODULE gdi = GetModuleHandleA("gdi32");
   OPEN_FN open = (OPEN_FN)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
   WAIT_FN wait = (WAIT_FN)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent");
   CLOSE_FN close = (CLOSE_FN)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
   LARGE_INTEGER freq, now;
   LONGLONG gaps[GAPS], last = 0;
   OPEN_ADAPTER o = {CreateDCA(d->name, d->name, NULL, NULL)};
   d->hz = 0;
   d->late = 0;
   d->error = open(&o);
   DeleteDC(o.dc);
   if (d->error) return;
   WAIT_BLANK w = {o.adapter, 0, o.source};
   QueryPerformanceFrequency(&freq);
   SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
   for (int i = -2; i < GAPS && !d->error; i++) {
      d->error = wait(&w);
      QueryPerformanceCounter(&now);
      if (i >= 0) gaps[i] = now.QuadPart - last;
      last = now.QuadPart;
   }
   SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
   close(&o.adapter);
   if (d->error) return;
   qsort(gaps, GAPS, sizeof(*gaps), order);
   LONGLONG sum = 0;
   for (int i = GAPS / 4; i < GAPS * 3 / 4; i++) sum += gaps[i];
   const double middle = (double)sum / (GAPS * 3 / 4 - GAPS / 4);
   for (int i = 0; i < GAPS; i++) d->late += gaps[i] > middle * 1.5;
   d->hz = freq.QuadPart / middle;
}

// One after another. Windows 7 lets only one thread of a program wait at a time, so the faster
// monitor would seem to skip frames.
static void rates(int print)
{
   find();
   for (int i = 0; i < count; i++) {
      const struct display *d = &displays[i];
      measure(&displays[i]);
      if (print)
         printf("display %d %s%s: %ldx%ld at %ld,%ld, %lu bits, Windows says %lu Hz, measured %.2f Hz, %d late, error %lx\n",
                i, d->name, d->primary ? " (main)" : "", d->at.right - d->at.left, d->at.bottom - d->at.top, d->at.left,
                d->at.top, d->mode.dmBitsPerPel, d->mode.dmDisplayFrequency, d->hz, d->late, d->error);
      check(!d->error && d->hz > d->mode.dmDisplayFrequency - 1.6 && d->hz < d->mode.dmDisplayFrequency + 1.6, "refresh rate", i);
   }
}

static DISPLAYCONFIG_PATH_INFO paths[64];
static DISPLAYCONFIG_MODE_INFO infos[64];

static UINT32 connected(UINT32 *modes)
{
   UINT32 n = 64;
   *modes = 64;
   if (QueryDisplayConfig(QDC_ALL_PATHS, &n, paths, modes, infos, NULL)) return 0;
   return n;
}

static void list(void)
{
   UINT32 modes, seen = 0;
   const UINT32 n = connected(&modes);
   for (UINT32 i = 0; i < n; i++) {
      const DISPLAYCONFIG_PATH_INFO *p = &paths[i];
      DISPLAYCONFIG_TARGET_DEVICE_NAME name = {{DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(name), p->targetInfo.adapterId, p->targetInfo.id}};
      if (!p->targetInfo.targetAvailable || (seen & 1u << (p->targetInfo.id & 31))) continue;
      seen |= 1u << (p->targetInfo.id & 31);
      DisplayConfigGetDeviceInfo(&name.header);
      printf("monitor %u: \"%ls\", connector type %d, EDID %s\n", p->targetInfo.id, name.monitorFriendlyDeviceName,
             (int)name.outputTechnology, name.flags.edidIdsValid ? "yes" : "no");
   }
}

static LONG topology(UINT32 flags)
{
   const LONG r = SetDisplayConfig(0, NULL, 0, NULL, SDC_APPLY | flags);
   Sleep(1500);
   return r;
}

static LONG only(UINT32 target)
{
   UINT32 modes;
   const UINT32 n = connected(&modes);
   for (UINT32 i = 0; i < n; i++) {
      DISPLAYCONFIG_PATH_INFO p = paths[i];
      if (p.targetInfo.id != target || !p.targetInfo.targetAvailable) continue;
      p.flags = DISPLAYCONFIG_PATH_ACTIVE;
      p.sourceInfo.modeInfoIdx = p.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      const LONG r = SetDisplayConfig(1, &p, 0, NULL, SDC_APPLY | SDC_TOPOLOGY_SUPPLIED | SDC_ALLOW_PATH_ORDER_CHANGES);
      const LONG again = r ? SetDisplayConfig(1, &p, 0, NULL, SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES) : 0;
      Sleep(1500);
      return r && again ? again : 0;
   }
   return ERROR_NOT_FOUND;
}

// The other display goes to 0,0
static LONG swap(void)
{
   find();
   if (count < 2) return ERROR_NOT_FOUND;
   const int now = displays[0].primary ? 0 : 1, next = 1 - now;
   DEVMODEA m = displays[next].mode;
   const LONG width = m.dmPelsWidth;
   m.dmFields = DM_POSITION;
   m.dmPosition.x = m.dmPosition.y = 0;
   LONG r = ChangeDisplaySettingsExA(displays[next].name, &m, NULL, CDS_UPDATEREGISTRY | CDS_NORESET | CDS_SET_PRIMARY, NULL);
   m = displays[now].mode;
   m.dmFields = DM_POSITION;
   m.dmPosition.x = width;
   m.dmPosition.y = 0;
   r |= ChangeDisplaySettingsExA(displays[now].name, &m, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL);
   r |= ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL);
   Sleep(1500);
   return r;
}

static void modes(int n)
{
   find();
   if (n >= count) { check(0, "no such display", n); return; }
   char name[32];
   strcpy(name, displays[n].name);
   DEVMODEA m = {.dmSize = sizeof(m)};
   DWORD width = 0, height = 0, bits = 0;
   for (DWORD i = 0; EnumDisplaySettingsA(name, i, &m); i++) {
      if ((m.dmBitsPerPel != 32 && m.dmBitsPerPel != 16) ||
          (m.dmPelsWidth == width && m.dmPelsHeight == height && m.dmBitsPerPel == bits)) continue;
      width = m.dmPelsWidth, height = m.dmPelsHeight, bits = m.dmBitsPerPel;
      const LONG r = ChangeDisplaySettingsExA(name, &m, NULL, CDS_FULLSCREEN, NULL);
      check(!r, "mode change", n);
      Sleep(200);
      rates(0);
      printf("%4lux%-4lu %lu bits:", width, height, bits);
      for (int j = 0; j < count; j++) printf("  %.2f Hz of %lu%s", displays[j].hz, displays[j].mode.dmDisplayFrequency, strcmp(displays[j].name, name) ? "" : " here");
      printf("\n");
      fflush(stdout);
   }
   ChangeDisplaySettingsExA(name, NULL, NULL, 0, NULL);
   Sleep(500);
}

static LONG mode(int n, int width, int height)
{
   find();
   if (n >= count) return ERROR_NOT_FOUND;
   DEVMODEA m = displays[n].mode;
   m.dmPelsWidth = width;
   m.dmPelsHeight = height;
   m.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
   const LONG r = ChangeDisplaySettingsExA(displays[n].name, &m, NULL, CDS_UPDATEREGISTRY, NULL);
   Sleep(1000);
   return r;
}

static LRESULT CALLBACK handle(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
   return DefWindowProcA(w, msg, wp, lp);
}

static HWND window(DWORD style, const RECT *r, const char *title)
{
   WNDCLASSA c = {.lpfnWndProc = handle, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "multi-check",
                  .hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1)};
   RegisterClassA(&c);
   return CreateWindowExA(WS_EX_TOPMOST, c.lpszClassName, title, style | WS_VISIBLE, r->left, r->top,
                          r->right - r->left, r->bottom - r->top, NULL, NULL, c.hInstance, NULL);
}

static void pump(void)
{
   MSG m;
   while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}

struct flipper { int n, seconds; UINT interval; HWND focus, w; D3DCOLOR color; double fps; HRESULT hr; UINT adapter; IDirect3DDevice9 *dev; D3DPRESENT_PARAMETERS p; unsigned frames; };

static HRESULT open_device(IDirect3D9 *d3d, struct flipper *f, IDirect3DDevice9 **dev)
{
   f->adapter = ~0u;
   for (UINT i = 0; i < IDirect3D9_GetAdapterCount(d3d); i++) {
      D3DADAPTER_IDENTIFIER9 id;
      if (!IDirect3D9_GetAdapterIdentifier(d3d, i, 0, &id) && !strcmp(id.DeviceName, displays[f->n].name)) f->adapter = i;
   }
   f->p = (D3DPRESENT_PARAMETERS){.BackBufferWidth = displays[f->n].mode.dmPelsWidth, .BackBufferHeight = displays[f->n].mode.dmPelsHeight,
      .BackBufferFormat = D3DFMT_X8R8G8B8, .BackBufferCount = 2, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = f->w,
      .PresentationInterval = f->interval ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE};
   return f->adapter == ~0u ? D3DERR_NOTAVAILABLE :
      IDirect3D9_CreateDevice(d3d, f->adapter, D3DDEVTYPE_HAL, f->focus, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &f->p, dev);
}

// Red is drawn first in every frame. A monitor that shows it gets unfinished pictures.
static void draw(IDirect3DDevice9 *dev, struct flipper *f, unsigned frame)
{
   const LONG width = displays[f->n].mode.dmPelsWidth, height = displays[f->n].mode.dmPelsHeight;
   const D3DRECT bar = {frame * 8 % width, height / 3, frame * 8 % width + 24, height * 2 / 3};
   IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xffff0000, 1, 0);
   IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, f->color, 1, 0);
   IDirect3DDevice9_Clear(dev, 1, &bar, D3DCLEAR_TARGET, 0xffffffff, 1, 0);
}

// One thread for each device, because they wait for different monitors
static DWORD WINAPI show(void *ptr)
{
   struct flipper *f = ptr;
   LARGE_INTEGER freq, from, now;
   unsigned frames = 0;
   QueryPerformanceFrequency(&freq);
   QueryPerformanceCounter(&from);
   do {
      draw(f->dev, f, frames++);
      f->hr = IDirect3DDevice9_Present(f->dev, NULL, NULL, NULL, NULL);
      QueryPerformanceCounter(&now);
   } while (SUCCEEDED(f->hr) && now.QuadPart - from.QuadPart < f->seconds * freq.QuadPart);
   f->frames = frames;
   f->fps = frames * (double)freq.QuadPart / (now.QuadPart - from.QuadPart);
   return 0;
}

static void flips(struct flipper *f, int n)
{
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   HANDLE threads[MOST];
   DWORD running = 0;
   for (int i = 0; i < n; i++) {
      f[i].w = window(WS_POPUP, &displays[f[i].n].at, "multi-check");
      f[i].focus = f[0].w;
   }
   for (int i = 0; i < n; i++) {
      f[i].hr = open_device(d3d, &f[i], &f[i].dev);
      check(SUCCEEDED(f[i].hr), "CreateDevice", f[i].n);
   }
   // The first pictures on one monitor can take the device of another one away. Programs reset it then.
   for (int round = 0, lost = 1; round < 6 && lost; round++) {
      lost = running = 0;
      for (int i = 0; i < n; i++)
         if (f[i].dev) threads[running++] = CreateThread(NULL, 0, show, &f[i], 0, NULL);
      while (running && WaitForMultipleObjects(running, threads, TRUE, 10) == WAIT_TIMEOUT) pump();
      for (DWORD i = 0; i < running; i++) CloseHandle(threads[i]);
      for (int i = 0; i < n; i++) {
         if (f[i].hr != D3DERR_DEVICELOST) continue;
         HRESULT hr = D3DERR_DEVICELOST;
         for (int wait = 0; wait < 20 && hr == D3DERR_DEVICELOST; wait++) {
            pump();
            Sleep(50);
            hr = IDirect3DDevice9_TestCooperativeLevel(f[i].dev);
         }
         const HRESULT reset = hr == D3DERR_DEVICENOTRESET ? IDirect3DDevice9_Reset(f[i].dev, &f[i].p) : hr;
         printf("display %d lost its device after %u frames: %lx, reset %lx\n", f[i].n, f[i].frames, hr, reset);
         lost++;
      }
   }
   for (int i = 0; i < n; i++) {
      double hz = displays[f[i].n].hz, slowest = hz;
      for (int j = 0; j < n; j++) slowest = min(slowest, displays[f[j].n].hz); // See rates
      printf("display %d: Direct3D adapter %u, %.1f frames per second, last result %lx\n", f[i].n, f[i].adapter, f[i].fps, f[i].hr);
      check(f[i].dev && SUCCEEDED(f[i].hr), "Present", f[i].n);
      if (f[i].interval) check(f[i].fps > slowest - 2 && f[i].fps < hz + 3, "frames follow the refresh rate", f[i].n);
      if (f[i].dev) IDirect3DDevice9_Release(f[i].dev);
      DestroyWindow(f[i].w);
   }
   IDirect3D9_Release(d3d);
}
static void pointer(void)
{
   HWND w[MOST];
   for (int i = 0; i < count; i++) {
      const RECT *a = &displays[i].at;
      const RECT r = {a->left + 100, a->top + 100, a->left + 700, a->top + 500};
      char title[64];
      sprintf(title, "Display %d", i);
      w[i] = window(WS_OVERLAPPEDWINDOW, &r, title);
   }
   // Along the middle from the left end of the desktop to the right one
   const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
   for (int x = 0; x < width; x += 6) {
      SetCursorPos(left + x, displays[0].at.top + 300);
      pump();
      for (int i = 0; i < count; i++) {
         HDC dc = GetDC(w[i]);
         char text[64];
         sprintf(text, "Display %d, pointer at %d   ", i, left + x);
         TextOutA(dc, 20, 20, text, (int)strlen(text));
         ReleaseDC(w[i], dc);
      }
      Sleep(4);
   }
   POINT p;
   for (int i = 0; i < count; i++) {
      const int x = (displays[i].at.left + displays[i].at.right) / 2, y = displays[i].at.top + 300;
      SetCursorPos(x, y);
      Sleep(1500);
      GetCursorPos(&p);
      check(p.x == x && p.y == y, "pointer", i);
   }
   for (int i = 0; i < count; i++) DestroyWindow(w[i]);
}

// Black places of the background of every monitor. The taskbar is left out.
static void background(const char *when)
{
   for (DWORD end = GetTickCount() + 3500; (LONG)(end - GetTickCount()) > 0; Sleep(10)) pump();
   HDC screen = GetDC(NULL), memory = CreateCompatibleDC(NULL);
   find();
   for (int i = 0; i < count; i++) {
      const int w = displays[i].mode.dmPelsWidth, h = displays[i].mode.dmPelsHeight;
      const POINTL at = displays[i].mode.dmPosition;
      BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32}};
      DWORD *bits;
      HBITMAP bitmap = CreateDIBSection(NULL, &info, 0, (void **)&bits, NULL, 0);
      HGDIOBJ old = SelectObject(memory, bitmap);
      BitBlt(memory, 0, 0, w, h, screen, at.x, at.y, SRCCOPY);
      GdiFlush();
      int black = 0, all = 0;
      for (int y = 25; y < h - 60; y += 50)
         for (int x = 25; x < w; x += 50, all++) black += !(bits[y * w + x] & 0xffffff);
      printf("%s: %s %dx%d, %d of %d places black\n", when, displays[i].name, w, h, black, all);
      check(black < all / 10, "background", i);
      SelectObject(memory, old);
      DeleteObject(bitmap);
   }
   DeleteDC(memory);
   ReleaseDC(NULL, screen);
}

static void backgrounds(void)
{
   HWND bar = FindWindowA("Shell_TrayWnd", NULL);
   SendMessageA(bar, WM_COMMAND, 419, 0); // Minimize everything
   background("before");
   check(!topology(SDC_TOPOLOGY_INTERNAL), "one monitor", 0);
   background("one monitor");
   check(!topology(SDC_TOPOLOGY_EXTEND), "two monitors", 0);
   background("two monitors");
   DEVMODEA small = {.dmSize = sizeof(small), .dmPelsWidth = 640, .dmPelsHeight = 480, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT};
   check(!ChangeDisplaySettingsA(&small, CDS_FULLSCREEN), "640x480", 0);
   for (int i = 0; i < 200; i++, Sleep(10)) pump();
   ChangeDisplaySettingsA(NULL, 0);
   background("after 640x480");
   SendMessageA(bar, WM_COMMAND, 416, 0);
}

static void resize(HWND w, int width, COLORREF color, const char *when)
{
   HBRUSH old = (HBRUSH)SetClassLongPtrA(w, GCLP_HBRBACKGROUND, (LONG_PTR)CreateSolidBrush(color));
   if ((ULONG_PTR)old > COLOR_MENUBAR + 1) DeleteObject(old);
   SetWindowPos(w, HWND_TOPMOST, 0, 0, width, 400, SWP_NOACTIVATE);
   InvalidateRect(w, NULL, TRUE);
   for (int i = 0; i < 60; i++, Sleep(10)) pump();
   HDC screen = GetDC(NULL);
   int wrong = 0;
   for (int x = 10; x < width; x += (width - 20) / 20) wrong += GetPixel(screen, x, 50) != color || GetPixel(screen, x, 350) != color;
   ReleaseDC(NULL, screen);
   printf("%s, %d wide: %d of 21 places wrong\n", when, width, wrong);
   check(!wrong, when, 0);
}

static void windows(void)
{
   const RECT r = {0, 0, 500, 300};
   check(!topology(SDC_TOPOLOGY_EXTEND), "two monitors", 0);
   for (int i = 0; i < 200; i++, Sleep(10)) pump();
   const int all = GetSystemMetrics(SM_CXVIRTUALSCREEN);
   HWND w = window(WS_POPUP, &r, "new");
   resize(w, 500, 0x0000ff, "new");
   resize(w, 1500, 0x00ff00, "grown");
   resize(w, all, 0xff0000, "over both monitors");
   resize(w, 1000, 0x00ffff, "small again");
   resize(w, all, 0xff00ff, "over both again");
   DestroyWindow(w);
   check(!topology(SDC_TOPOLOGY_INTERNAL), "one monitor", 0);
   for (int i = 0; i < 200; i++, Sleep(10)) pump();
   w = window(WS_POPUP, &r, "older");
   resize(w, 700, 0x0000ff, "with one monitor");
   check(!topology(SDC_TOPOLOGY_EXTEND), "two monitors", 0);
   for (int i = 0; i < 300; i++, Sleep(10)) pump();
   resize(w, 700, 0x00ff00, "second monitor came");
   resize(w, 1200, 0xff0000, "and grown");
   resize(w, all, 0x00ffff, "and over both");
   check(!topology(SDC_TOPOLOGY_INTERNAL), "one monitor", 0);
   for (int i = 0; i < 300; i++, Sleep(10)) pump();
   resize(w, 900, 0xff00ff, "second monitor left");
   resize(w, 1300, 0x40c080, "and grown there");
   DestroyWindow(w);
   check(!topology(SDC_TOPOLOGY_EXTEND), "two monitors", 0);
   for (int i = 0; i < 200; i++, Sleep(10)) pump();
}

int main(int argc, char **argv){
   const char *what = argc > 1 ? argv[1] : "";
   const int n = argc > 2 ? atoi(argv[2]) : 0;
   list();
   LONG r = 0;
   if (!strcmp(what, "extend")) r = topology(SDC_TOPOLOGY_EXTEND);
   else if (!strcmp(what, "clone")) r = topology(SDC_TOPOLOGY_CLONE);
   else if (!strcmp(what, "only")) r = only(n);
   else if (!strcmp(what, "swap")) r = swap();
   else if (!strcmp(what, "mode")) r = argc > 4 ? mode(n, atoi(argv[3]), atoi(argv[4])) : ERROR_INVALID_PARAMETER;
   if (r) printf("%s: error %ld\n", what, r);
   check(!r, "change of the displays", n);
   rates(1);
   if (!strcmp(what, "modes")) modes(n);
   if (!strcmp(what, "background")) backgrounds();
   if (!strcmp(what, "windows")) windows();
   if (!strcmp(what, "pointer")) pointer();
   if (!strcmp(what, "flip") && n < count) {
      struct flipper f = {.n = n, .seconds = argc > 3 ? atoi(argv[3]) : 5, .interval = argc > 4 ? atoi(argv[4]) : 1, .color = 0xff00c000};
      flips(&f, 1);
   }
   if (!strcmp(what, "both")) {
      static const D3DCOLOR colors[MOST] = {0xff00c000, 0xff0000c0, 0xffc0c000, 0xff00c0c0};
      struct flipper f[MOST];
      for (int i = 0; i < count; i++) f[i] = (struct flipper){.n = i, .seconds = argc > 2 ? n : 5, .interval = argc > 3 ? atoi(argv[3]) : 1, .color = colors[i]};
      flips(f, count);
   }
   printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
   return failures != 0;
}
