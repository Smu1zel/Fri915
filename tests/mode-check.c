// MS-PL. Sets every mode that Windows offers, one after another, and measures the
// refresh rate that the display really runs at. Run it on the desktop.
// i686-w64-mingw32-gcc -O2 -Wall mode-check.c -o mode-check.exe -lgdi32
#include <windows.h>
#include <stdio.h>

typedef struct { HDC dc; UINT adapter; LUID luid; UINT source; } OPEN_ADAPTER;
typedef struct { UINT adapter, device, source; } WAIT_BLANK;
typedef LONG (WINAPI *OPEN_FN)(OPEN_ADAPTER *);
typedef LONG (WINAPI *WAIT_FN)(const WAIT_BLANK *);
typedef LONG (WINAPI *CLOSE_FN)(const UINT *);

int main(void)
{
   HMODULE gdi = GetModuleHandleA("gdi32");
   OPEN_FN open = (OPEN_FN)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
   WAIT_FN wait = (WAIT_FN)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent");
   CLOSE_FN close = (CLOSE_FN)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
   LARGE_INTEGER freq, from, to;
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
      if (set == DISP_CHANGE_SUCCESSFUL) {
         Sleep(300);
         OPEN_ADAPTER a = { .dc = GetDC(NULL) };
         if (open(&a) == 0) {
            const WAIT_BLANK w = { a.adapter, 0, a.source };
            LONG hr = wait(&w);
            QueryPerformanceCounter(&from);
            for (int n = 0; n < 60 && hr == 0; n++) hr = wait(&w);
            QueryPerformanceCounter(&to);
            if (hr == 0) hz = 60.0 * freq.QuadPart / (to.QuadPart - from.QuadPart);
            close(&a.adapter);
         }
         ReleaseDC(NULL, a.dc);
      }
      const BOOL ok = set == DISP_CHANGE_SUCCESSFUL && GetSystemMetrics(SM_CXSCREEN) == (int)width &&
                      GetSystemMetrics(SM_CYSCREEN) == (int)height && hz > 59.4 && hz < 60.6;
      printf("%s %4lux%-4lux%lu result %ld, %.2f Hz\n", ok ? "ok  " : "FAIL", width, height, bits, set, hz);
      checks++, failures += !ok;
   }
   ChangeDisplaySettingsA(NULL, 0);
   printf("modes: %d checks, %d failures\n", checks, failures);
   return failures != 0;
}
