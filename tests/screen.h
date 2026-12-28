// MS-PL. A DC of the main monitor. Windows does not take a DC of the whole screen for a GPU or for
// a gamma ramp as soon as there are two monitors.
#include <windows.h>

static HDC main_screen(void)
{
   MONITORINFOEXA info = {.cbSize = sizeof(info)};
   const POINT origin = {0, 0};
   GetMonitorInfoA(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), (MONITORINFO *)&info);
   return CreateDCA(info.szDevice, info.szDevice, NULL, NULL);
}
