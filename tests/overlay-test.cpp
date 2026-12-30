// Checks kmd/hw/gen3/gen3_overlay.hxx on the build PC: nothing may be read outside of the surface or
// shown outside of the screen, and every pixel must come from the right place.
// cl /nologo /W4 /O2 /EHsc overlay-test.cpp
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../kmd/hw/gen3/gen3_overlay.hxx"

static int checks, failures;
static void Check(bool ok, const char* what, double a, double b, int c)
{
    ++checks;
    if (!ok && ++failures <= 20) printf("FAIL %s: %g %g %d\n", what, a, b, c);
}

static ULONG page[GEN3_OVERLAY_WORDS];

// The chip's own view: read a coefficient and a phase again.
static double Coefficient(USHORT v) { return (v & 0x8000 ? -1 : 1) * (v & 0xFFF) / 4096.0 * 2 / (1 << (v >> 12 & 3)); }
static double Phase(ULONG whole, ULONG part) { return ((int)(whole << 28) >> 28) + (part & 0xFFFF) / 65536.0; }

static void Filters()
{
    for (LONG scale = 200; scale < 8 * 4096; scale += 97)
        for (ULONG taps = 3; taps <= 5; taps += 2)
            for (ULONG phase = 0; phase < 17; ++phase)
            {
                USHORT out[5];
                Gen3OverlayFilter(scale, taps, phase, out);
                double sum = 0, center = 0;
                for (ULONG i = 0; i < taps; ++i)
                {
                    sum += Coefficient(out[i]);
                    center += Coefficient(out[i]) * ((int)i - (int)taps / 2);
                }
                Check(fabs(sum - 1) < 0.0041, "sum of a filter", sum, scale, phase);
                // Wide filters lack the taps for the right center.
                if (scale <= 4096)
                    Check(fabs(center - (16 - (int)phase) / 32.0) < 0.012, "center of a filter", center, scale, phase);
            }
    USHORT out[5];
    Gen3OverlayFilter(4096, 5, 16, out);
    Check(out[2] == 0x0800 && !(out[1] & 0xFFF) && !(out[3] & 0xFFF), "middle phase", out[2], out[1], out[3]);
}

static int Random(int from, int to) { return from + (rand() << 15 | rand()) % (to - from + 1); }

int main()
{
    Filters();
    srand(1);
    int shown = 0, hidden = 0;
    for (int round = 0; round < 400000; ++round)
    {
        IGFX_OVERLAY o = {};
        o.Magic = IGFX_OVERLAY_MAGIC;
        o.Format = Random(0, 3);
        const bool planar = o.Format == IGFX_OVERLAY_PLANAR, rgb = o.Format == IGFX_OVERLAY_RGB32;
        const int cpp = rgb ? 4 : planar ? 1 : 2;
        o.Width = Random(1, 2048);
        o.Height = Random(1, 1200);
        o.Pitch = ((o.Width * cpp + 63) & ~63) + 64 * Random(0, 3);
        const ULONG rows = (o.Height + 1) & ~1;
        ULONG bytes = o.Pitch * rows;
        if (planar)
        {
            o.ColorPitch = ((o.Width + 1) / 2 + 63) & ~63;
            o.OffsetV = bytes;
            o.OffsetU = bytes + o.ColorPitch * rows / 2;
            bytes += o.ColorPitch * rows;
        }
        const int field = Random(0, 3); // 1 is the upper one and 2 the lower one
        if (field == 1 || field == 2) o.Flags |= field == 1 ? IGFX_OVERLAY_TOP : IGFX_OVERLAY_BOTTOM;
        o.Key = rand();
        if (!Gen3OverlayValid(o, bytes))
        {
            Check(o.Pitch > 8192, "refused", o.Width, o.Height, o.Format);
            continue;
        }
        Check(!Gen3OverlayValid(o, o.Pitch * o.Height - 1), "too small an allocation", o.Width, o.Height, o.Format);

        RECT src = {Random(0, o.Width / 2), Random(0, o.Height / 2), 0, 0}, dst;
        src.right = Random(src.left + 1, o.Width);
        src.bottom = Random(src.top + 1, o.Height);
        if (Random(0, 1))
        {
            src.left = src.top = 0;
            src.right = o.Width;
            src.bottom = o.Height;
        }
        GEN3_OVERLAY_SCREEN screen = {(ULONG)Random(640, 2048), (ULONG)Random(480, 1536), 0, FALSE, FALSE};
        dst.left = Random(-600, screen.Width);
        dst.top = Random(-600, screen.Height);
        dst.right = dst.left + Random(1, 2500);
        dst.bottom = dst.top + Random(1, 2000);
        const ULONG base = 0x00900000 + 4096 * Random(0, 5000);
        if (!Gen3OverlayBuild(o, src, dst, base, screen, page)) { ++hidden; continue; }
        ++shown;

        const int x0 = page[GEN3_OVERLAY_POSITION] & 0xFFFF, y0 = page[GEN3_OVERLAY_POSITION] >> 16;
        const int w = page[GEN3_OVERLAY_SIZE] & 0xFFFF, h = page[GEN3_OVERLAY_SIZE] >> 16;
        Check(w > 0 && h > 0 && x0 >= dst.left && y0 >= dst.top && x0 + w <= dst.right && y0 + h <= dst.bottom &&
              x0 + w <= (int)screen.Width && y0 + h <= (int)screen.Height, "place on the screen", x0, w, round);
        for (int plane = 0; plane < (planar ? 3 : 1); ++plane)
        {
            const int color = plane ? 16 : 0;
            const ULONG at = page[!plane ? GEN3_OVERLAY_Y0 : plane == 1 ? GEN3_OVERLAY_U0 : GEN3_OVERLAY_V0];
            const ULONG stride = page[GEN3_OVERLAY_STRIDE] >> color & 0xFFFF;
            const ULONG width = page[GEN3_OVERLAY_WIDTH] >> color & 0xFFFF;
            const ULONG height = page[GEN3_OVERLAY_HEIGHT] >> color & 0xFFFF;
            const ULONG first = base + (!plane ? 0 : plane == 1 ? o.OffsetU : o.OffsetV);
            const ULONG end = first + (!plane ? o.Pitch * rows : o.ColorPitch * rows / 2);
            Check(at >= first && at + (height - 1) * stride + width * cpp <= end, "outside of a plane",
                  at - first, end - first, round);
            const ULONG units = ((page[GEN3_OVERLAY_WIDTH_SW] >> color & 0xFFFF) + 4) / 8;
            Check(units * 64 >= (at & 63) + width * cpp && units * 64 < width * cpp + 192, "units of 64 bytes",
                  units, width, round);
        }
        // Follow the first and the last pixel to where they are in the picture.
        const ULONG luma = page[GEN3_OVERLAY_SCALE_Y], chroma = page[GEN3_OVERLAY_SCALE_UV];
        const ULONG rowscale = page[GEN3_OVERLAY_SCALE_V], whole = page[GEN3_OVERLAY_PHASE];
        const double sx = (luma >> 16 & 7) + (luma >> 3 & 0xFFF) / 4096.0, sy = (rowscale >> 16) + (luma >> 20) / 4096.0;
        const double cx = (chroma >> 16 & 7) + (chroma >> 3 & 0xFFF) / 4096.0;
        const double cy = (rowscale & 0xFFFF) + (chroma >> 20) / 4096.0;
        const ULONG offset = page[GEN3_OVERLAY_Y0] - base;
        const double startx = offset % o.Pitch / cpp, starty = offset / o.Pitch, step = o.Flags ? 2 : 1;
        const double left = Phase(whole >> 12, page[GEN3_OVERLAY_HPH]), top = Phase(whole >> 20, page[GEN3_OVERLAY_VPH_Y]) - 0.5;
        for (int last = 0; last < 2; ++last)
        {
            const int i = last ? w - 1 : 0, j = last ? h - 1 : 0;
            const double x = startx + left + i * sx, y = starty + step * (top + j * sy);
            const double wantx = src.left + (x0 + i - dst.left + 0.5) * (src.right - src.left) / (dst.right - dst.left) - 0.5;
            const double wanty = src.top + (y0 + j - dst.top + 0.5) * (src.bottom - src.top) / (dst.bottom - dst.top) - 0.5;
            Check(fabs(x - wantx) < 0.01 + i / 2048.0, "column", x, wantx, round);
            // Odd sizes lose a row in a field.
            Check(fabs(y - wanty) < (o.Flags ? 2.1 : 0.01) + step * j / 2048.0, "row", y, wanty, round);
            if (!planar) continue;
            const ULONG skip = page[GEN3_OVERLAY_V0] - base - o.OffsetV;
            const double v = skip / o.ColorPitch + step * (Phase(whole >> 8, page[GEN3_OVERLAY_VPH_UV]) - 0.5 + j * cy);
            const double u = skip % o.ColorPitch + Phase(whole, page[GEN3_OVERLAY_HPH] >> 16) + i * cx;
            Check(fabs(2 * u - x) < 0.01, "column of the colors", 2 * u, x, round);
            Check(fabs(2 * v + 0.5 - y) < 0.01, "row of the colors", 2 * v + 0.5, y, round);
        }
    }
    Check(shown > 100000 && hidden > 1000, "enough cases", shown, hidden, 0);
    printf("%d shown, %d hidden, %d checks, %d failures\n", shown, hidden, checks, failures);
    return failures != 0;
}
