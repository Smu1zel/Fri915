// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// DDC/CI: asks every monitor for its abilities, brightness and contrast, as programs do that change
// them. A monitor without DDC/CI is no failure, and then the error says why.
// "ddc-check change" also lowers the brightness for two seconds and puts it back.
// "ddc-check many" changes brightness and contrast 100 times, reads every value back, and restores both. It
// shows whether messages get lost, also while other programs draw.
// cl /nologo /W3 /O2 ddc-check.c user32.lib dxva2.lib
#include <windows.h>
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int Failures, Change, Many;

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

static void Repeat(HANDLE Monitor)
{
    static const BYTE Codes[2] = { 0x10, 0x12 };
    DWORD Old[2] = { 0, 0 }, Value, Most;
    MC_VCP_CODE_TYPE Type;
    double Longest = 0;
    const double Start = Now();
    int i, k, Lost = 0, Wrong = 0;
    for (k = 0; k < 2; ++k)
        if (!GetVCPFeatureAndVCPFeatureReply(Monitor, Codes[k], &Type, &Old[k], &Most)) return;
    for (i = 0; i < 100; ++i)
    {
        const DWORD New = 40 + i * 7 % 30;
        const double Before = Now();
        k = i & 1;
        if (!SetVCPFeature(Monitor, Codes[k], New) || !GetVCPFeatureAndVCPFeatureReply(Monitor, Codes[k], &Type, &Value, &Most)) ++Lost;
        else if (Value != New) ++Wrong;
        if (Now() - Before > Longest) Longest = Now() - Before;
    }
    printf("  100 changes in %.1f s, %.0f ms at most: %d lost, %d wrong\n", (Now() - Start) / 1000, Longest, Lost, Wrong);
    Failures += Lost || Wrong;
    for (k = 0; k < 2; ++k)
        if (!SetVCPFeature(Monitor, Codes[k], Old[k]) || !GetVCPFeatureAndVCPFeatureReply(Monitor, Codes[k], &Type, &Value, &Most) || Value != Old[k])
        {
            printf("FAIL to put %02X back to %lu\n", Codes[k], Old[k]);
            ++Failures;
        }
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
        if (Ask(m, 0x12, "contrast", &Value) && Many) Repeat(m);
    }
    DestroyPhysicalMonitors(Count, List);
    free(List);
    return TRUE;
}

int main(int argc, char** argv)
{
    Change = argc > 1 && !strcmp(argv[1], "change");
    Many = argc > 1 && !strcmp(argv[1], "many");
    EnumDisplayMonitors(NULL, NULL, Each, 0);
    printf("%d failures\n", Failures);
    return Failures != 0;
}
