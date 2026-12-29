// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// DDC/CI: asks every monitor for its abilities, brightness and contrast, as programs do that change
// them. A monitor without DDC/CI is no failure, and then the error says why.
// "ddc-check change" also lowers the brightness for two seconds and puts it back.
// cl /nologo /W3 /O2 ddc-check.c user32.lib dxva2.lib
#include <windows.h>
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int Failures, Change;

static double Now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return 1000.0 * t.QuadPart / f.QuadPart;
}

static int Ask(HANDLE Monitor, BYTE Code, const char* Name, DWORD* Value)
{
    DWORD Most = 0;
    MC_VCP_CODE_TYPE Type;
    const double Start = Now();
    if (!GetVCPFeatureAndVCPFeatureReply(Monitor, Code, &Type, Value, &Most))
    {
        printf("  %s: error %08lX after %.0f ms\n", Name, GetLastError(), Now() - Start);
        return 0;
    }
    printf("  %s: %lu of %lu, %.0f ms\n", Name, *Value, Most, Now() - Start);
    return 1;
}

static BOOL CALLBACK Each(HMONITOR Screen, HDC Dc, LPRECT Rect, LPARAM Param)
{
    MONITORINFOEXA Info;
    DWORD Count = 0, i, Length = 0, Value;
    PHYSICAL_MONITOR* List;
    (void)Dc; (void)Rect; (void)Param;
    Info.cbSize = sizeof(Info);
    GetMonitorInfoA(Screen, (MONITORINFO*)&Info);
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(Screen, &Count) || !Count || !(List = calloc(Count, sizeof(*List))) ||
        !GetPhysicalMonitorsFromHMONITOR(Screen, Count, List))
    {
        printf("FAIL %s: no monitors, error %08lX\n", Info.szDevice, GetLastError());
        ++Failures;
        return TRUE;
    }
    for (i = 0; i < Count; ++i)
    {
        HANDLE m = List[i].hPhysicalMonitor;
        printf("%s: %ls\n", Info.szDevice, List[i].szPhysicalMonitorDescription);
        if (GetCapabilitiesStringLength(m, &Length))
        {
            char* Text = calloc(Length + 1, 1);
            if (Text && CapabilitiesRequestAndCapabilitiesReply(m, Text, Length)) printf("  %s\n", Text);
            else printf("  abilities, %lu bytes: error %08lX\n", Length, GetLastError());
            free(Text);
        }
        else printf("  abilities: error %08lX\n", GetLastError());
        if (Ask(m, 0x10, "brightness", &Value) && Change)
        {
            DWORD Read = 0;
            const DWORD New = Value >= 20 ? Value - 20 : Value + 20;
            if (!SetVCPFeature(m, 0x10, New)) { printf("FAIL brightness %lu: error %08lX\n", New, GetLastError()); ++Failures; }
            Sleep(2000);
            if (!Ask(m, 0x10, "brightness now", &Read) || Read != New) { printf("FAIL the monitor did not take it\n"); ++Failures; }
            if (!SetVCPFeature(m, 0x10, Value)) { printf("FAIL to put it back\n"); ++Failures; }
        }
        Ask(m, 0x12, "contrast", &Value);
    }
    DestroyPhysicalMonitors(Count, List);
    free(List);
    return TRUE;
}

int main(int argc, char** argv)
{
    Change = argc > 1 && !strcmp(argv[1], "change");
    EnumDisplayMonitors(NULL, NULL, Each, 0);
    printf("%d failures\n", Failures);
    return Failures != 0;
}
