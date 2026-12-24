// MS-PL. Prints the driver model Windows gives the display adapter, as dxdiag does.
// gcc -O2 -Wall -static wddm-check.c -o wddm-check.exe -lgdi32 -luser32
#include <windows.h>
#include <stdio.h>

typedef struct { HDC hDc; UINT hAdapter; LUID luid; UINT source; } OPEN;
typedef struct { UINT hAdapter; int Type; void* data; UINT size; } QUERY;

int main(void)
{
    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    LONG (WINAPI *open)(OPEN*) = (void*)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
    LONG (WINAPI *query)(QUERY*) = (void*)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    OPEN o = {GetDC(NULL)};
    UINT version = 0;
    QUERY q = {0, 13, &version, sizeof(version)}; // KMTQAITYPE_DRIVERVERSION
    LONG status = open(&o);
    if (status) { printf("FAIL open %08lx\n", status); return 1; }
    q.hAdapter = o.hAdapter;
    status = query(&q);
    printf("%s driver model %u (1000 is WDDM 1.0, 1105 is WDDM 1.1), status %08lx\n",
           !status && version >= 1105 ? "PASS" : "FAIL", version, status);
    return status || version < 1105;
}
