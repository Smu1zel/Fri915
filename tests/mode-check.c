// MS-PL. Sets every mode that Windows offers, one after another, and measures the
// refresh rate that the display really runs at. Run it on the desktop.
// A late frame means that this program or the interrupt was late, not that the mode is wrong.
// i686-w64-mingw32-gcc -O2 -Wall mode-check.c -o mode-check.exe -lgdi32
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "screen.h"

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

int main(void)
{
   HMODULE gdi = GetModuleHandleA("gdi32");
   OPEN_FN open = (OPEN_FN)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
   WAIT_FN wait = (WAIT_FN)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent");
   CLOSE_FN close = (CLOSE_FN)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
   LARGE_INTEGER freq, from, to;
   LONGLONG gaps[60];
   int checks = 0, failures = 0;
   DWORD width = 0, height = 0, bits = 0;
   DEVMODEA m = { .dmSize = sizeof(m) };

   QueryPerformanceFrequency(&freq);
   for (DWORD i = 0; EnumDisplaySettingsA(NULL, i, &m); i++) {
      if ((m.dmBitsPerPel != 32 && m.dmBitsPerPel != 16) ||
          (m.dmPelsWidth == width && m.dmPelsHeight == height && m.dmBitsPerPel == bits)) continue;
      width = m.dmPelsWidth, height = m.dmPelsHeight, bits = m.dmBitsPerPel;
      const LONG set = ChangeDisplaySettingsA(&m, CDS_FULLSCREEN); // Not stored
      double hz = 0;
      int late = 60;
      if (set == DISP_CHANGE_SUCCESSFUL) {
         Sleep(300);
         OPEN_ADAPTER a = { .dc = main_screen() };
         if (open(&a) == 0) {
            const WAIT_BLANK w = { a.adapter, 0, a.source };
            LONG hr = wait(&w);
            QueryPerformanceCounter(&from);
            for (int n = 0; n < 60 && hr == 0; n++, from = to) {
               hr = wait(&w);
               QueryPerformanceCounter(&to);
               gaps[n] = to.QuadPart - from.QuadPart;
            }
            if (hr == 0) {
               LONGLONG sum = 0;
               int even = 0;
               qsort(gaps, 60, sizeof(*gaps), order);
               for (int n = 0; n < 60; n++)
                  if (gaps[n] * 4 < gaps[30] * 5 && gaps[n] * 4 > gaps[30] * 3) sum += gaps[n], even++;
               hz = (double)freq.QuadPart * even / sum;
               late = 60 - even;
            }
            close(&a.adapter);
         }
         DeleteDC(a.dc);
      }
      const BOOL ok = set == DISP_CHANGE_SUCCESSFUL && GetSystemMetrics(SM_CXSCREEN) == (int)width &&
                      GetSystemMetrics(SM_CYSCREEN) == (int)height && late <= 6 &&
                      hz > m.dmDisplayFrequency - 0.6 && hz < m.dmDisplayFrequency + 1.6; // 59 can be 59.94
      printf("%s %4lux%-4lux%lu result %ld, %.2f Hz of %lu, %d late\n", ok ? "ok  " : "FAIL", width, height, bits, set, hz,
             m.dmDisplayFrequency, late);
      checks++, failures += !ok;
   }
   ChangeDisplaySettingsA(NULL, 0);
   printf("modes: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
