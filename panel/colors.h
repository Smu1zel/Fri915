// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What the sliders of the color page mean. No Windows calls, see tests/panel-test.cpp.
#pragma once
#include <math.h>
#include "timings.h"

// The palette of the chip makes one value from another, for each color on its own. That is enough
// for brightness, contrast and gamma. No setting hides the picture: at least a third of the
// distance from black to white stays.
inline IGFX_COLOR_SETTINGS MakeColors(int Brightness, int Contrast, int Gamma)
{
    IGFX_COLOR_SETTINGS c = {};
    Brightness = Clamp(Brightness, -100, 100);
    Contrast = Clamp(Contrast, -100, 100);
    Gamma = Clamp(Gamma, IGFX_GAMMA_LEAST, IGFX_GAMMA_MOST);
    if (!Brightness && !Contrast && Gamma == 100) return c;
    c.Brightness = Brightness;
    c.Contrast = Contrast;
    c.Gamma = Gamma;
    const double Steep = Contrast > 0 ? 1 + Contrast / 100.0 : 1 + Contrast / 200.0;
    for (int i = 0; i < 256; ++i)
    {
        const double v = (pow(i / 255.0, 100.0 / Gamma) - 0.5) * Steep + 0.5 + Brightness * 0.004;
        c.Curve[i] = (UINT8)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + 0.5);
    }
    return c;
}

// Saturation mixes the colors, and the display engine of these chips cannot do that. Windows can
// while it puts the desktop together. A row for each color that goes in, as Windows wants it.
struct COLOR_MATRIX { float m[5][5]; };
inline COLOR_MATRIX SaturationMatrix(int Percent)
{
    static const float Light[3] = { 0.2126f, 0.7152f, 0.0722f };
    const float s = Clamp(Percent, 0, 200) / 100.0f;
    COLOR_MATRIX c = {};
    for (int In = 0; In < 3; ++In)
        for (int Out = 0; Out < 3; ++Out) c.m[In][Out] = Light[In] * (1 - s) + (In == Out ? s : 0);
    c.m[3][3] = c.m[4][4] = 1;
    return c;
}

// The strip below the photo on the page, for x from 0 to 1: black to white, then full colors and a
// middle grey. Not part of the photo, whose compression would change them.
inline UINT32 StripColor(double x)
{
    static const UINT32 Bars[] = { 0xFF0000, 0x00FF00, 0x0000FF, 0x00FFFF, 0xFF00FF, 0xFFFF00, 0x808080 };
    if (x < 0.5) return (UINT32)(Clamp((int)(x * 2 * 255 + 0.5), 0, 255)) * 0x010101u;
    return Bars[Clamp((int)((x - 0.5) * 14), 0, 6)];
}