// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Brightness and contrast of the monitor itself, as its own buttons set them. Windows sends the messages for
// that (DDC/CI, with the codes 10h and 12h of the VESA Monitor Control Command Set) through the driver.
// A monitor takes about 50 ms for each message, and one that does not answer much longer. So a thread does
// all of it, and the window gets a message when there is something new to show. No windows in here.
#pragma once
#include "display.h"

enum { LIGHT_BRIGHTNESS, LIGHT_CONTRAST, LIGHT_COUNT };

struct LIGHT
{
    int Value, Most; // Most is zero if the monitor does not have this setting.
};

enum LIGHT_STATE
{
    LIGHT_UNKNOWN, // Nothing was asked yet, or the answer is still on its way.
    LIGHT_READY,
    LIGHT_MISSING, // The monitor does not answer.
    LIGHT_SHARED,  // Two monitors show the same picture, and Windows does not say which one is which.
};

#define WM_LIGHT (WM_APP + 1) // To the window that asked: TakeLights has the answer.

#ifndef FRI915_PANEL_DEMO
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#pragma comment(lib, "dxva2.lib")

static const BYTE LightCodes[LIGHT_COUNT] = { 0x10, 0x12 };

// Calls Use with the handle of the only monitor that shows the picture Device. The handle is opened again every
// time, because it does not survive a change of the resolution. *State becomes LIGHT_SHARED if there are several.
template<typename T> inline bool WithMonitor(const std::wstring& Device, LIGHT_STATE* State, T Use)
{
    struct SEARCH { const std::wstring& Device; HMONITOR Found; } Search = { Device, NULL };
    EnumDisplayMonitors(NULL, NULL, [](HMONITOR Monitor, HDC, LPRECT, LPARAM l) -> BOOL
    {
        SEARCH& s = *(SEARCH*)l;
        MONITORINFOEXW Info = {};
        Info.cbSize = sizeof(Info);
        if (GetMonitorInfoW(Monitor, &Info) && s.Device == Info.szDevice) s.Found = Monitor;
        return s.Found == NULL;
    }, (LPARAM)&Search);
    DWORD Count = 0;
    if (!Search.Found || !GetNumberOfPhysicalMonitorsFromHMONITOR(Search.Found, &Count) || !Count) return false;
    if (Count > 1) { *State = LIGHT_SHARED; return false; }
    PHYSICAL_MONITOR Monitor;
    if (!GetPhysicalMonitorsFromHMONITOR(Search.Found, 1, &Monitor)) return false;
    const bool Good = Use(Monitor.hPhysicalMonitor);
    DestroyPhysicalMonitors(1, &Monitor);
    return Good;
}

inline LIGHT_STATE ReadLights(const std::wstring& Device, LIGHT Lights[LIGHT_COUNT])
{
    LIGHT_STATE State = LIGHT_MISSING;
    const bool Good = WithMonitor(Device, &State, [&](HANDLE Monitor)
    {
        bool Any = false;
        for (int i = 0; i < LIGHT_COUNT; ++i)
        {
            DWORD Value = 0, Most = 0;
            MC_VCP_CODE_TYPE Type;
            Lights[i] = {};
            bool Answer = false;
            // A lost message must not look like a missing setting, so only the monitor itself can say no at once.
            for (int Try = 0; Try < 2 && !Answer; ++Try)
            {
                Answer = GetVCPFeatureAndVCPFeatureReply(Monitor, LightCodes[i], &Type, &Value, &Most) != FALSE;
                if (!Answer && GetLastError() == (DWORD)ERROR_GRAPHICS_DDCCI_VCP_NOT_SUPPORTED) break;
            }
            // A few monitors claim to have a setting and then report a range of nothing.
            if (!Answer || !Most || Most > 0xFFFF) continue;
            Lights[i] = { (int)(Value < Most ? Value : Most), (int)Most };
            Any = true;
        }
        return Any;
    });
    return Good ? LIGHT_READY : State;
}

inline bool WriteLight(const std::wstring& Device, int Which, int Value)
{
    LIGHT_STATE State;
    return WithMonitor(Device, &State, [&](HANDLE Monitor) { return SetVCPFeature(Monitor, LightCodes[Which], (DWORD)Value) != FALSE; });
}

#else // demo.h plays the monitor.
LIGHT_STATE ReadLights(const std::wstring& Device, LIGHT Lights[LIGHT_COUNT]);
bool WriteLight(const std::wstring& Device, int Which, int Value);
#endif

// ---- The thread ----

struct LIGHT_JOB
{
    std::wstring Device;
    int      Which; // LIGHT_COUNT to read all of them
    int      Value;
    unsigned Order; // Of the job that reads
    HWND     Window;
};

// What the window and the thread share. It is never freed, because the thread may still wait for a monitor
// when the program ends.
struct LIGHT_QUEUE
{
    SRWLOCK Lock;
    CONDITION_VARIABLE More, Done;
    std::vector<LIGHT_JOB> Jobs;
    bool Started, Working;
    unsigned Order;    // Counts everything that was asked for.
    unsigned Answered; // The order that the answer below belongs to
    LIGHT_STATE State;
    LIGHT Lights[LIGHT_COUNT];
};

inline LIGHT_QUEUE& LightQueue()
{
    static LIGHT_QUEUE* const Queue = new LIGHT_QUEUE(); // All zeros, which is how a lock and a condition begin.
    return *Queue;
}

inline DWORD WINAPI LightThread(void*)
{
    LIGHT_QUEUE& q = LightQueue();
    AcquireSRWLockExclusive(&q.Lock);
    for (;;)
    {
        while (q.Jobs.empty())
        {
            q.Working = false;
            WakeAllConditionVariable(&q.Done);
            SleepConditionVariableSRW(&q.More, &q.Lock, INFINITE, 0);
        }
        const LIGHT_JOB Job = q.Jobs.front();
        q.Jobs.erase(q.Jobs.begin());
        q.Working = true;
        ReleaseSRWLockExclusive(&q.Lock);

        LIGHT Lights[LIGHT_COUNT] = {};
        LIGHT_STATE State = LIGHT_MISSING;
        // A monitor that just got another signal may not answer for a moment.
        for (int Try = 0; Try < 4; ++Try)
        {
            if (Try) Sleep(300);
            if (Job.Which < LIGHT_COUNT ? WriteLight(Job.Device, Job.Which, Job.Value) : (State = ReadLights(Job.Device, Lights)) != LIGHT_MISSING) break;
        }

        AcquireSRWLockExclusive(&q.Lock);
        if (Job.Which < LIGHT_COUNT) continue;
        q.Answered = Job.Order;
        q.State = State;
        memcpy(q.Lights, Lights, sizeof(Lights));
        PostMessageW(Job.Window, WM_LIGHT, 0, 0);
    }
}

inline unsigned AddLightJob(LIGHT_JOB Job)
{
    LIGHT_QUEUE& q = LightQueue();
    AcquireSRWLockExclusive(&q.Lock);
    const unsigned Order = Job.Order = ++q.Order;
    // Somebody who drags a slider is faster than the monitor, so only the last value counts. The new job goes to
    // the end even so: what is read has to be younger than what was set before.
    for (size_t i = 0; i < q.Jobs.size();)
    {
        if (q.Jobs[i].Which == Job.Which && (Job.Which == LIGHT_COUNT || q.Jobs[i].Device == Job.Device)) q.Jobs.erase(q.Jobs.begin() + i);
        else ++i;
    }
    q.Jobs.push_back(Job);
    if (!q.Started)
    {
        const HANDLE Thread = CreateThread(NULL, 0, LightThread, NULL, 0, NULL);
        q.Started = Thread != NULL;
        if (Thread) CloseHandle(Thread);
    }
    ReleaseSRWLockExclusive(&q.Lock);
    WakeConditionVariable(&q.More);
    return Order;
}

// Asks for all settings of the monitor. Window gets WM_LIGHT when the answer is there. Returns the number of the
// question for TakeLights.
inline unsigned AskLights(const std::wstring& Device, HWND Window) { return AddLightJob({ Device, LIGHT_COUNT, 0, 0, Window }); }

inline void SetLight(const std::wstring& Device, int Which, int Value) { AddLightJob({ Device, Which, Value, 0, NULL }); }

// FALSE if the answer to this question is not there, or if something was set or asked after it.
inline bool TakeLights(unsigned Order, LIGHT_STATE* State, LIGHT Lights[LIGHT_COUNT])
{
    LIGHT_QUEUE& q = LightQueue();
    AcquireSRWLockShared(&q.Lock);
    const bool Good = Order && q.Answered == Order && q.Order == Order;
    if (Good)
    {
        *State = q.State;
        memcpy(Lights, q.Lights, sizeof(q.Lights));
    }
    ReleaseSRWLockShared(&q.Lock);
    return Good;
}

// Waits until the monitor has everything, for example before the program ends. FALSE if it takes too long.
inline bool FinishLights(DWORD Milliseconds)
{
    LIGHT_QUEUE& q = LightQueue();
    const ULONGLONG End = GetTickCount64() + Milliseconds;
    AcquireSRWLockExclusive(&q.Lock);
    while (q.Started && (q.Working || !q.Jobs.empty()))
    {
        const ULONGLONG Now = GetTickCount64();
        if (Now >= End || !SleepConditionVariableSRW(&q.Done, &q.Lock, (DWORD)(End - Now), 0)) break;
    }
    const bool Good = !q.Working && q.Jobs.empty();
    ReleaseSRWLockExclusive(&q.Lock);
    return Good;
}

// Profiles keep percent, because another monitor can have another range.
inline int PercentOf(const LIGHT& l) { return l.Most ? (l.Value * 100 + l.Most / 2) / l.Most : -1; }
inline int FromPercent(const LIGHT& l, int Percent) { return (Percent * l.Most + 50) / 100; }
