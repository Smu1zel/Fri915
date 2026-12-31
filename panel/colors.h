// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What the sliders of the color page mean. No Windows calls, see tests/panel-test.cpp.
#pragma once
#include <math.h>
#include <vector>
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

// The same for a pixel of a video, which the settings for videos change as brightness and two color
// differences. Contrast and Saturation are in percent, and Hue is in degrees. The Direct3D driver
// calculates it the same way, see color_matrix in targets/d3d9umd/video.c of mesa-fri915.
inline UINT32 ApplyVideoColors(int Brightness, int Contrast, int Hue, int Saturation, UINT32 Pixel)
{
    const double r = Pixel >> 16 & 255, g = Pixel >> 8 & 255, b = Pixel & 255;
    const double Light = 0.299 * r + 0.587 * g + 0.114 * b, u = (b - Light) / 1.772, v = (r - Light) / 1.402; // BT.601
    const double Turn = Hue * 3.14159265358979 / 180, c = cos(Turn), s = sin(Turn), Strength = Contrast * Saturation / 10000.0;
    const double y = Light * Contrast / 100 + Brightness * 255 / 219.0; // The driver adds to luma from 16 to 235.
    const double U = (u * c + v * s) * Strength, V = (v * c - u * s) * Strength;
    auto Byte = [](double d) { return (UINT32)(d <= 0 ? 0 : d >= 255 ? 255 : d + 0.5); };
    return Byte(y + 1.402 * V) << 16 | Byte(y - 0.344136 * U - 0.714136 * V) << 8 | Byte(y + 1.772 * U);
}

// A picture with the filters for videos, both in percent. The driver compares brightness with the four neighbors in the same way,
// see "filter" in that file.
inline std::vector<UINT32> FilterVideo(const std::vector<UINT32>& Picture, int Width, int Height, int Noise, int Sharpness)
{
    auto Luma = [&](int x, int y)
    {
        const UINT32 p = Picture[Clamp(y, 0, Height - 1) * Width + Clamp(x, 0, Width - 1)];
        return (0.299 * (p >> 16 & 255) + 0.587 * (p >> 8 & 255) + 0.114 * (p & 255)) * 219 / 255;
    };
    std::vector<UINT32> Filtered = Picture;
    for (int y = 0; y < Height; ++y) for (int x = 0; x < Width; ++x)
    {
        const double Own = Luma(x, y), Next[] = { Luma(x - 1, y), Luma(x + 1, y), Luma(x, y - 1), Luma(x, y + 1) };
        double Smooth = 0, Mean = 0;
        for (double n : Next)
        {
            const double d = n - Own;
            Mean += d / 4;
            if (fabs(d) < 16) Smooth += d * (1 - fabs(d) / 16);
        }
        const double Over = fabs(Mean) - 2, Edge = (Over < 0 ? 0 : Over > 16 ? 16 : Over) * (Mean < 0 ? 1 : -1);
        const double Change = (Smooth * Noise / 500 + Edge * Sharpness * 1.5 / 100) * 255 / 219;
        UINT32& p = Filtered[y * Width + x];
        auto Byte = [Change](UINT32 v) { const double d = v + Change; return (UINT32)(d <= 0 ? 0 : d >= 255 ? 255 : d + 0.5); };
        p = Byte(p >> 16 & 255) << 16 | Byte(p >> 8 & 255) << 8 | Byte(p & 255);
    }
    return Filtered;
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