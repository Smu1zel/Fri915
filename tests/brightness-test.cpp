// Checks kmd/core/acpi_brightness.hxx on the build PC.
// cl /nologo /W4 /O2 /EHsc /I..\kmd\core brightness-test.cpp
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "acpi_brightness.hxx"

static int g_Checks, g_Failures;
static void Check(bool Ok, const char* What, ULONG Got, ULONG Wanted)
{
    ++g_Checks;
    if (!Ok && ++g_Failures <= 10) printf("FAIL %s: %lu, wanted %lu\n", What, Got, Wanted);
}
static void Same(const char* What, ULONG Got, ULONG Wanted) { Check(Got == Wanted, What, Got, Wanted); }

// Holds for every table: ascending, up to 100, and each level survives the way to Windows and back.
static void Rules(const ACPI_BRIGHTNESS& b)
{
    Same("brightest", AcpiBrightnessToPercent(&b, b.Levels[b.Count - 1]), 100);
    for (ULONG i = 0; i < b.Count; ++i)
    {
        const ULONG Percent = AcpiBrightnessToPercent(&b, b.Levels[i]);
        Check(Percent <= 100, "range", Percent, 100);
        Same("there and back", AcpiBrightnessFromPercent(&b, Percent), b.Levels[i]);
        if (i) Check(Percent > AcpiBrightnessToPercent(&b, b.Levels[i - 1]), "order", Percent, i);
    }
    for (ULONG p = 1; p <= 100; ++p)
        Check(AcpiBrightnessFromPercent(&b, p) >= AcpiBrightnessFromPercent(&b, p - 1), "steady", p, p);
}

int main()
{
    ACPI_BRIGHTNESS b;

    // Toshiba NB255, BIOS 1.90. _BCM divides by 10 and gives the embedded controller 0..7.
    static const ULONG Nb255[] = { 70, 40, 0, 10, 20, 30, 40, 50, 60, 70 };
    static const UCHAR Percent[] = { 0, 14, 29, 43, 57, 71, 86, 100 };
    Same("NB255", AcpiBrightnessParse(Nb255, ARRAYSIZE(Nb255), &b), TRUE);
    Same("NB255 count", b.Count, 8);
    Same("NB255 mains", AcpiBrightnessToPercent(&b, b.Ac), 100);
    Same("NB255 battery", AcpiBrightnessToPercent(&b, b.Dc), 57);
    for (ULONG i = 0; i < 8; ++i)
    {
        Same("NB255 level", b.Levels[i], i * 10);
        Same("NB255 percent", AcpiBrightnessToPercent(&b, i * 10), Percent[i]);
    }
    Rules(b);

    // Descending, with double and impossible values
    static const ULONG Mixed[] = { 100, 200, 100, 80, 80, 255, 35, 5 };
    Same("mixed", AcpiBrightnessParse(Mixed, ARRAYSIZE(Mixed), &b), TRUE);
    Same("mixed count", b.Count, 4);
    Same("mixed first", b.Levels[0], 5);
    Same("mixed battery", b.Dc, 100);
    Rules(b);

    // Nothing to choose from
    static const ULONG Single[] = { 50, 50, 50 }, Bad[] = { 101, 102, 103, 104 };
    Same("short", AcpiBrightnessParse(Nb255, 2, &b), FALSE);
    Same("single", AcpiBrightnessParse(Single, 3, &b), FALSE);
    Same("bad", AcpiBrightnessParse(Bad, 4, &b), FALSE);
    Same("bad count", b.Count, 0);

    srand(1);
    for (int Round = 0; Round < 5000; ++Round)
    {
        ULONG Values[256];
        const ULONG Count = 3 + rand() % 254;
        const ULONG Most = 1 + rand() % 120;
        for (ULONG i = 0; i < Count; ++i) Values[i] = rand() % (Most + 1);
        if (AcpiBrightnessParse(Values, Count, &b)) Rules(b);
    }
    printf("%d checks, %d failures\n", g_Checks, g_Failures);
    return g_Failures != 0;
}
