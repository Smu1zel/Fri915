// MS-PL. Sets every mode that Windows offers for each monitor, one after another, and measures the
// refresh rate that the display really runs at. Run it on the desktop.
// A late frame means that this program or the interrupt was late, not that the mode is wrong.
// i686-w64-mingw32-gcc -O2 -Wall mode-check.c -o mode-check.exe -lgdi32
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define FRAMES 40

typedef struct { HDC dc; UINT adapter; LUID luid; UINT source; } OPEN_ADAPTER;
typedef struct { UINT adapter, device, source; } WAIT_BLANK;
typedef LONG (WINAPI *OPEN_FN)(OPEN_ADAPTER *);
typedef LONG (WINAPI *WAIT_FN)(const WAIT_BLANK *);
typedef LONG (WINAPI *CLOSE_FN)(const UINT *);

static int order(const void *a, const void *b)
{
   const LONGLONG x = *(const LONGLONG *)a, y = *(const LONGLONG *)b;
   return (x > y) - (x < y);
}

static int checks, failures;

// Sets each mode of one monitor with every refresh rate
static void modes(const char *name)
{
   HMODULE gdi = GetModuleHandleA("gdi32");
   OPEN_FN open = (OPEN_FN)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
   WAIT_FN wait = (WAIT_FN)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent");
   CLOSE_FN close = (CLOSE_FN)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
   LARGE_INTEGER freq, start, from, to;
   LONGLONG gaps[FRAMES], sorted[FRAMES];
   DEVMODEA m = { .dmSize = sizeof(m) }, last = { 0 };

   QueryPerformanceFrequency(&freq);
   for (DWORD i = 0; EnumDisplaySettingsA(name, i, &m); i++) {
      // Only another way of scaling is no other mode
      if ((m.dmBitsPerPel != 32 && m.dmBitsPerPel != 16) ||
          (m.dmPelsWidth == last.dmPelsWidth && m.dmPelsHeight == last.dmPelsHeight && m.dmBitsPerPel == last.dmBitsPerPel &&
           m.dmDisplayFrequency == last.dmDisplayFrequency)) continue;
      last = m;
      const LONG set = ChangeDisplaySettingsExA(name, &m, NULL, CDS_FULLSCREEN, NULL); // Not stored
      double hz = 0;
      int late = FRAMES;
      if (set == DISP_CHANGE_SUCCESSFUL) {
         Sleep(300);
         OPEN_ADAPTER a = { .dc = CreateDCA(NULL, name, NULL, NULL) };
         if (open(&a) == 0) {
            const WAIT_BLANK w = { a.adapter, 0, a.source };
            LONG hr = wait(&w);
            QueryPerformanceCounter(&from);
            start = from;
            for (int n = 0; n < FRAMES && hr == 0; n++, from = to) {
               hr = wait(&w);
               QueryPerformanceCounter(&to);
               sorted[n] = gaps[n] = to.QuadPart - from.QuadPart;
            }
            if (hr == 0) {
               // A late wake-up makes one gap longer and the next one shorter, or skips a whole frame.
               // So count the frames in the whole time.
               int frames = 0;
               late = 0;
               qsort(sorted, FRAMES, sizeof(*sorted), order);
               const double typical = (double)sorted[FRAMES / 2];
               for (int n = 0; n < FRAMES; n++)
                  if (gaps[n] < typical * 0.75 || gaps[n] > typical * 1.25) late++;
               frames = (int)((to.QuadPart - start.QuadPart) / typical + 0.5);
               hz = (double)freq.QuadPart * frames / (to.QuadPart - start.QuadPart);
            }
            close(&a.adapter);
         }
         DeleteDC(a.dc);
      }
      DEVMODEA now = { .dmSize = sizeof(now) };
      EnumDisplaySettingsA(name, ENUM_CURRENT_SETTINGS, &now);
      const BOOL ok = set == DISP_CHANGE_SUCCESSFUL && now.dmPelsWidth == m.dmPelsWidth && now.dmPelsHeight == m.dmPelsHeight &&
                      late <= FRAMES / 5 &&
                      // Windows rounds, and 59 can be 59.94. The clock is up to 0.5 % off.
                      hz > m.dmDisplayFrequency * 0.995 - 0.5 && hz < (m.dmDisplayFrequency + 1) * 1.005;
      printf("%s %4lux%-4lux%lu result %ld, %.2f Hz of %lu, %d late\n", ok ? "ok  " : "FAIL", m.dmPelsWidth, m.dmPelsHeight, m.dmBitsPerPel,
             set, hz, m.dmDisplayFrequency, late);
      checks++, failures += !ok;
   }
   ChangeDisplaySettingsExA(name, NULL, NULL, 0, NULL);
}

int main(void)
{
   DISPLAY_DEVICEA d = { .cb = sizeof(d) };
   SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); // It nearly always sleeps
   for (DWORD i = 0; EnumDisplayDevicesA(NULL, i, &d, 0); i++) {
      if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
      printf("%s\n", d.DeviceName);
      modes(d.DeviceName);
   }
   printf("modes: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}