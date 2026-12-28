// MS-PL. Prints the driver model Windows gives the display adapter, as dxdiag does, and how
// much memory. Windows 10's Settings app lists no graphics card without dedicated memory.
// gcc -O2 -Wall -static wddm-check.c -o wddm-check.exe -lgdi32 -luser32
#include <windows.h>
#include <stdio.h>
#include "screen.h"

typedef struct { HDC hDc; UINT hAdapter; LUID luid; UINT source; } OPEN;
typedef struct { UINT hAdapter; int Type; void* data; UINT size; } QUERY;

int main(void)
{
    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    LONG (WINAPI *open)(OPEN*) = (void*)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
    LONG (WINAPI *query)(QUERY*) = (void*)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    OPEN o = {main_screen()};
    UINT version = 0;
    QUERY q = {0, 13, &version, sizeof(version)}; // KMTQAITYPE_DRIVERVERSION
    LONG status = open(&o);
    if (status) { printf("FAIL open %08lx\n", status); return 1; }
    q.hAdapter = o.hAdapter;
    status = query(&q);
    printf("%s driver model %u (1000 is WDDM 1.0, 1105 is WDDM 1.1), status %08lx\n",
           !status && version >= 1105 ? "PASS" : "FAIL", version, status);
    const BOOL ok = !status && version >= 1105;

    ULONGLONG sizes[3] = {0}; // Dedicated to the chip, dedicated system memory, shared
    q = (QUERY){o.hAdapter, 3, sizes, sizeof(sizes)}; // KMTQAITYPE_GETSEGMENTSIZE
    status = query(&q);
    printf("%s dedicated memory %.1f MB, dedicated system memory %.1f MB, shared memory %.1f MB, status %08lx\n",
           !status && sizes[0] ? "PASS" : "FAIL", sizes[0] / 1048576.0, sizes[1] / 1048576.0, sizes[2] / 1048576.0, status);
    return !ok || status || !sizes[0];
}
