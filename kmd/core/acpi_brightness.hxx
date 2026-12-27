/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    acpi_brightness.hxx

Abstract:

    Brightness levels of the firmware (_BCL) as the 0..100 that Windows wants. No
    kernel calls, so tests/brightness-test.cpp can run it too.

--*/

#ifndef _ACPI_BRIGHTNESS_HXX_
#define _ACPI_BRIGHTNESS_HXX_

#define ACPI_BRIGHTNESS_LEVELS 101u // 0..100

typedef struct _ACPI_BRIGHTNESS
{
    UCHAR Count;                          // Zero without a usable _BCL
    UCHAR Levels[ACPI_BRIGHTNESS_LEVELS]; // For _BCM, ascending and each only once
    UCHAR Ac;                             // The level the firmware wants on mains power
    UCHAR Dc;                             // And on battery
} ACPI_BRIGHTNESS;

// _BCL has the levels for mains and battery first and then all levels in any order.
static inline BOOLEAN AcpiBrightnessParse(const ULONG* Values, ULONG Count, ACPI_BRIGHTNESS* Out)
{
    BOOLEAN Seen[ACPI_BRIGHTNESS_LEVELS] = {};

    Out->Count = 0;
    if (Count < 3) return FALSE;
    for (ULONG i = 0; i < Count; ++i)
        if (Values[i] < ACPI_BRIGHTNESS_LEVELS) Seen[Values[i]] = TRUE;

    UCHAR Used = 0;
    for (ULONG Level = 0; Level < ACPI_BRIGHTNESS_LEVELS; ++Level)
        if (Seen[Level]) Out->Levels[Used++] = (UCHAR)Level;
    if (Used < 2) return FALSE; // Nothing to choose from

    const UCHAR Most = Out->Levels[Used - 1];
    Out->Ac = Values[0] < ACPI_BRIGHTNESS_LEVELS ? (UCHAR)Values[0] : Most;
    Out->Dc = Values[1] < ACPI_BRIGHTNESS_LEVELS ? (UCHAR)Values[1] : Most;
    Out->Count = Used;
    return TRUE;
}

// Windows expects 100 for the brightest level. The Toshiba NB255 stops at 70.
static inline UCHAR AcpiBrightnessToPercent(const ACPI_BRIGHTNESS* Acpi, ULONG Level)
{
    const ULONG Most = Acpi->Levels[Acpi->Count - 1];
    return Level >= Most ? 100 : (UCHAR)((Level * 100 + Most / 2) / Most);
}

static inline UCHAR AcpiBrightnessFromPercent(const ACPI_BRIGHTNESS* Acpi, ULONG Percent)
{
    UCHAR Nearest = Acpi->Levels[0];
    ULONG Least = ~0u;
    for (ULONG i = 0; i < Acpi->Count; ++i)
    {
        const ULONG Here = AcpiBrightnessToPercent(Acpi, Acpi->Levels[i]);
        const ULONG Off = Here > Percent ? Here - Percent : Percent - Here;
        if (Off < Least)
        {
            Least = Off;
            Nearest = Acpi->Levels[i];
        }
    }
    return Nearest;
}

#endif // _ACPI_BRIGHTNESS_HXX_
