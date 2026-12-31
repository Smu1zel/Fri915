// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What the sliders of the color page mean. No Windows calls, see tests/panel-test.cpp.
#pragma once
#include <math.h>
#include "timings.h"

// The palette of the chip makes one value from another, for each color on its own. That is enough
// for brightness, contrast, and gamma. No setting hides the picture: at least a third of the
// distance from black to white stays, in every color.
inline IGFX_COLOR_SETTINGS MakeColors(const IGFX_COLOR_SLIDERS (&Sliders)[IGFX_COLORS])
{
    IGFX_COLOR_SETTINGS c = {};
    bool Plain = true;
    for (unsigned k = 0; k < IGFX_COLORS; ++k)
    {
        const int Brightness = Clamp(Sliders[k].Brightness, -100, 100), Contrast = Clamp(Sliders[k].Contrast, -100, 100);
        const int Gamma = Clamp((int)Sliders[k].Gamma, IGFX_GAMMA_LEAST, IGFX_GAMMA_MOST);
        Plain = Plain && !Brightness && !Contrast && Gamma == 100;
        c.Sliders[k] = { Brightness, Contrast, (UINT32)Gamma };
        const double Steep = Contrast > 0 ? 1 + Contrast / 100.0 : 1 + Contrast / 200.0;
        for (int i = 0; i < 256; ++i)
        {
            const double v = (pow(i / 255.0, 100.0 / Gamma) - 0.5) * Steep + 0.5 + Brightness * 0.004;
            c.Curve[k][i] = (UINT8)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + 0.5);
        }
    }
    return Plain ? IGFX_COLOR_SETTINGS{} : c; // Then the driver has nothing to do.
}

// The same for all three colors
inline IGFX_COLOR_SETTINGS MakeColors(int Brightness, int Contrast, int Gamma)
{
    const IGFX_COLOR_SLIDERS s = { Brightness, Contrast, (UINT32)Gamma }, All[IGFX_COLORS] = { s, s, s };
    return MakeColors(All);
}

// Where the sliders of one color are. Without curves they are in the middle.
inline IGFX_COLOR_SLIDERS SlidersOf(const IGFX_COLOR_SETTINGS& c, unsigned Color)
{
    IGFX_COLOR_SLIDERS s = c.Sliders[Color];
    if (!s.Gamma) s.Gamma = 100;
    return s;
}

inline bool SameSliders(const IGFX_COLOR_SLIDERS& a, const IGFX_COLOR_SLIDERS& b) { return a.Brightness == b.Brightness && a.Contrast == b.Contrast && a.Gamma == b.Gamma; }

// What the monitor makes of a pixel with 8 bits for each color
inline UINT32 ApplyColors(const IGFX_COLOR_SETTINGS& c, UINT32 Pixel)
{
    return (UINT32)c.Curve[0][Pixel >> 16 & 255] << 16 | (UINT32)c.Curve[1][Pixel >> 8 & 255] << 8 | c.Curve[2][Pixel & 255];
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