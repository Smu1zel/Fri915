// Checks kmd/hw/intel_gamma.hxx on the build PC.
// cl /nologo /W4 /O2 /EHsc /I..\kmd\hw gamma-test.cpp
#include <windows.h>
#include <d3dkmthk.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "intel_gamma.hxx"

static int g_Checks, g_Failures;
static void Check(bool Ok, const char* What, ULONG i, ULONG Got, ULONG Wanted)
{
    ++g_Checks;
    if (!Ok && ++g_Failures <= 10) printf("FAIL %s %lu: %08lX, wanted %08lX\n", What, i, Got, Wanted);
}

static ULONG Near(ULONG a, ULONG b) // Largest difference of a color
{
    ULONG Most = 0;
    for (int s = 0; s < 32; s += 8) Most = max(Most, (ULONG)abs((int)(a >> s & 255) - (int)(b >> s & 255)));
    return Most;
}

static double Limit(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

int main()
{
    static D3DDDI_GAMMA_RAMP_RGB256x3x16 Rgb;
    static D3DDDI_GAMMA_RAMP_DXGI_1 Dxgi;
    ULONG Linear[INTEL_GAMMA_ENTRIES], Entries[INTEL_GAMMA_ENTRIES];

    // The default must not change a single color.
    IntelGammaLinear(Linear);
    for (ULONG i = 0; i < 256; ++i) Check(Linear[i] == (i << 16 | i << 8 | i), "linear", i, Linear[i], i * 0x10101);
    for (ULONG Step = 256; Step <= 257; ++Step)
    {
        for (ULONG i = 0; i < 256; ++i) Rgb.Red[i] = Rgb.Green[i] = Rgb.Blue[i] = (USHORT)(i * Step);
        IntelGammaFromRgb(Rgb, Entries);
        for (ULONG i = 0; i < 256; ++i) Check(Entries[i] == Linear[i], "linear RGB", i, Entries[i], Linear[i]);
    }
    for (ULONG i = 0; i < 256; ++i) Rgb.Red[i] = 0x1200, Rgb.Green[i] = 0x34FF, Rgb.Blue[i] = 0xFFFF;
    IntelGammaFromRgb(Rgb, Entries);
    Check(Entries[9] == 0x1234FF, "order", 9, Entries[9], 0x1234FF);

    const ULONG Points = sizeof(Dxgi.GammaCurve) / sizeof(Dxgi.GammaCurve[0]);
    Dxgi.Scale.Red = Dxgi.Scale.Green = Dxgi.Scale.Blue = 1.0f;
    for (ULONG i = 0; i < Points; ++i)
        Dxgi.GammaCurve[i].Red = Dxgi.GammaCurve[i].Green = Dxgi.GammaCurve[i].Blue = (float)i / (Points - 1);
    IntelGammaFromDxgi(Dxgi, Entries);
    for (ULONG i = 0; i < 256; ++i) Check(Entries[i] == Linear[i], "linear DXGI", i, Entries[i], Linear[i]);

    // Any curve must agree with floating point to one step.
    srand(1);
    for (int Round = 0; Round < 2000; ++Round)
    {
        float* All = (float*)&Dxgi;
        for (ULONG i = 0; i < sizeof(Dxgi) / sizeof(float); ++i) All[i] = rand() * 2.4f / RAND_MAX - 0.7f;
        IntelGammaFromDxgi(Dxgi, Entries);
        for (ULONG i = 0; i < 256; ++i)
        {
            const D3DDDI_DXGI_RGB& p = Dxgi.GammaCurve[(i * (Points - 1) + 127) / 255];
            const ULONG Wanted = (ULONG)(Limit(p.Red * Dxgi.Scale.Red + Dxgi.Offset.Red) * 255 + 0.5) << 16 |
                                 (ULONG)(Limit(p.Green * Dxgi.Scale.Green + Dxgi.Offset.Green) * 255 + 0.5) << 8 |
                                 (ULONG)(Limit(p.Blue * Dxgi.Scale.Blue + Dxgi.Offset.Blue) * 255 + 0.5);
            Check(Near(Entries[i], Wanted) <= 1, "random", i, Entries[i], Wanted);
        }
    }
    // Values no curve should have: huge, tiny, infinite and not a number
    static const float Odd[] = { 1e30f, -1e30f, 1e-30f, -1e-30f, 0.0f, 7.99f, INFINITY, -INFINITY, NAN };
    for (float v : Odd)
    {
        const ULONG Got = IntelGammaPoint(v, 1.0f, 0.0f);
        Check(v > 1 ? Got == 255 : v == v ? Got == 0 : Got <= 255, "odd", 0, Got, 0);
    }
    printf("%d checks, %d failures\n", g_Checks, g_Failures);
    return g_Failures != 0;
}
