// MS-PL. Registers of the hardware overlay of Gen 3. No hardware access and no floating point,
// so tests/overlay-test.cpp can check them on the build PC.
#pragma once

#include "../../../common/igfx_shared.h"

// The display reads its settings from a page in memory. Places in words.
#define GEN3_OVERLAY_Y0         0
#define GEN3_OVERLAY_U0         2
#define GEN3_OVERLAY_V0         3
#define GEN3_OVERLAY_STRIDE     6
#define GEN3_OVERLAY_VPH_Y      7
#define GEN3_OVERLAY_VPH_UV     8
#define GEN3_OVERLAY_HPH        9
#define GEN3_OVERLAY_PHASE      10
#define GEN3_OVERLAY_POSITION   11
#define GEN3_OVERLAY_SIZE       12
#define GEN3_OVERLAY_WIDTH      13
#define GEN3_OVERLAY_WIDTH_SW   14
#define GEN3_OVERLAY_HEIGHT     15
#define GEN3_OVERLAY_SCALE_Y    16
#define GEN3_OVERLAY_SCALE_UV   17
#define GEN3_OVERLAY_LUMA       18
#define GEN3_OVERLAY_CHROMA     19
#define GEN3_OVERLAY_KEY_VALUE  20
#define GEN3_OVERLAY_KEY_MASK   21
#define GEN3_OVERLAY_CONFIG     25
#define GEN3_OVERLAY_COMMAND    26
#define GEN3_OVERLAY_SCALE_V    41
#define GEN3_OVERLAY_COEF_Y     (0x300 / 4)     // Horizontal, 17 phases of 5 halfwords
#define GEN3_OVERLAY_COEF_UV    (0x600 / 4)     // 17 phases of 3 halfwords
#define GEN3_OVERLAY_WORDS      1024

#define GEN3_OCONFIG_GAMMA      (1u << 16)
#define GEN3_OCONFIG_PIPE_B     (1u << 18)
#define GEN3_OCONFIG_OUT_8_BITS (1u << 3)
#define GEN3_OCONFIG_NO_CSC     (1u << 4)       // For RGB
#define GEN3_OCOMMAND_ENABLE    (1u << 0)
#define GEN3_OCOMMAND_RGB32     (1u << 10)
#define GEN3_OCOMMAND_YUV422    (8u << 10)
#define GEN3_OCOMMAND_YUV420    (12u << 10)
#define GEN3_OCOMMAND_UYVY      (2u << 14)
#define GEN3_OVERLAY_KEY_ENABLE (1u << 31)
#define GEN3_OVERLAY_KEY_LOW    0x00070307u     // Bits that a 16-bit picture does not have

#define GEN3_OVERLAY_ONE        4096            // A source pixel in positions and scales

// The picture under the overlay. Ratio is what the panel fitter does to its height, or zero.
struct GEN3_OVERLAY_SCREEN
{
    ULONG   Width, Height, Ratio;
    BOOLEAN PipeB, HighColor;
};

// Where the first pixel on the screen begins in the surface, and how much of it is read
struct GEN3_OVERLAY_SPAN
{
    LONG  First, Count; // On the screen
    LONG  Scale;        // Source pixels per pixel on the screen
    LONG  Start, Size;  // Whole source pixels
    LONG  Phase;        // Distance of the first sample from Start
};

inline LONG Gen3FloorDiv(LONGLONG a, LONG b)
{
    const LONGLONG q = a / b;
    return (LONG)(a % b < 0 ? q - 1 : q);
}

// Centers of pixels meet centers. Even: color samples exist for pairs, so begin and end with one.
inline bool Gen3OverlaySpan(LONG Src0, LONG Src1, LONG Dst0, LONG Dst1, LONG Screen, LONG Surface, BOOLEAN Even,
                            GEN3_OVERLAY_SPAN* s)
{
    const LONG Source = Src1 - Src0, Target = Dst1 - Dst0;
    if (Source <= 0 || Target <= 0) return false;
    s->First = Dst0 < 0 ? 0 : Dst0;
    s->Count = (Dst1 > Screen ? Screen : Dst1) - s->First;
    if (s->Count < 2) return false;
    s->Scale = (LONG)((LONGLONG)Source * GEN3_OVERLAY_ONE / Target) & ~1;
    if (s->Scale <= 0 || s->Scale >= 8 * GEN3_OVERLAY_ONE) return false;
    const LONGLONG Hidden = s->First - Dst0;
    const LONGLONG Position = (LONGLONG)Src0 * GEN3_OVERLAY_ONE +
                              ((2 * Hidden + 1) * Source * GEN3_OVERLAY_ONE / Target - GEN3_OVERLAY_ONE) / 2;
    s->Start = Gen3FloorDiv(Position, GEN3_OVERLAY_ONE);
    if (s->Start < Src0) s->Start = Src0;
    if (Even) s->Start &= ~1;
    s->Phase = (LONG)(Position - (LONGLONG)s->Start * GEN3_OVERLAY_ONE);
    LONG End = Gen3FloorDiv(Position + (LONGLONG)s->Scale * (s->Count - 1), GEN3_OVERLAY_ONE) + 4; // For the filter
    if (End > Src1) End = Src1;
    if (Even) End = (End + 1) & ~1;
    if (End > Surface) End = Surface;
    s->Size = End - s->Start;
    if (Even) s->Size &= ~1;
    return s->Size >= 4;
}

// Phases have a sign and three bits before the point in one register and 16 bits after it in another.
inline ULONG Gen3PhaseWhole(LONG Phase) { return (ULONG)Gen3FloorDiv(Phase, GEN3_OVERLAY_ONE) & 0xF; }
inline ULONG Gen3PhasePart(LONG Phase) { return ((ULONG)Phase & (GEN3_OVERLAY_ONE - 1)) << 4; }

inline ULONG Gen3OverlayScale(LONG X, LONG Y)
{
    return ((ULONG)Y & 0xFFF) << 20 | (ULONG)X >> 12 << 16 | ((ULONG)X & 0xFFF) << 3;
}

// Units of 64 bytes that the display fetches for a row
inline ULONG Gen3OverlayFetch(ULONG Address, ULONG Bytes)
{
    return ((((Address + Bytes + 63) >> 6) - (Address >> 6)) << 3) - 4;
}

// A sign, an exponent and a mantissa of 12 bits, of which the chip uses the upper 7 or 8.
// Value and result are in 1/65536. Returns what the chip makes of it.
inline LONG Gen3OverlayCoefficient(LONG Value, ULONG Bits, USHORT* Out)
{
    const ULONG Size = (ULONG)(Value < 0 ? -Value : Value);
    ULONG Exponent = Size >= 0x10000 ? 0 : Size >= 0x8000 ? 1 : Size >= 0x4000 ? 2 : 3;
    ULONG Step, Mantissa;
    for (;;)
    {
        Step = 0x20000u >> Exponent >> Bits;
        Mantissa = (Size + Step / 2) / Step;
        if (Mantissa < 1u << Bits) break;
        --Exponent; // Rounded up to the next power of two
    }
    *Out = (USHORT)((Value < 0 ? 0x8000u : 0) | Exponent << 12 | Mantissa << (12 - Bits));
    return Value < 0 ? -(LONG)(Mantissa * Step) : (LONG)(Mantissa * Step);
}

// Weights of the Taps pixels around a position (32 - 2 * Phase) / 64 behind the middle one: a cubic for
// luma when it gets larger, else a triangle that is as wide as a pixel on the screen.
inline void Gen3OverlayFilter(LONG Scale, ULONG Taps, ULONG Phase, USHORT* Out)
{
    LONG Weight[5] = {};
    const LONG k = 16 - (LONG)Phase; // In 1/32
    const LONG Middle = (LONG)Taps / 2;
    if (Taps == 5 && Scale <= GEN3_OVERLAY_ONE)
    {
        Weight[1] = -k * k * k + 64 * k * k - 1024 * k;
        Weight[2] = 3 * k * k * k - 160 * k * k + 65536;
        Weight[3] = -3 * k * k * k + 128 * k * k + 1024 * k;
        Weight[4] = k * k * k - 32 * k * k;
    }
    else
    {
        const LONG Widest = GEN3_OVERLAY_ONE * (LONG)Taps / 2;
        const LONG Wide = Scale < GEN3_OVERLAY_ONE ? GEN3_OVERLAY_ONE : Scale > Widest ? Widest : Scale;
        LONG Sum = 0;
        for (LONG i = 0; i < (LONG)Taps; ++i)
        {
            LONG Distance = (i - Middle) * GEN3_OVERLAY_ONE - k * (GEN3_OVERLAY_ONE / 32);
            if (Distance < 0) Distance = -Distance;
            Weight[i] = Distance < Wide ? Wide - Distance : 0;
            Sum += Weight[i];
        }
        for (LONG i = 0; i < (LONG)Taps; ++i) Weight[i] = (LONG)((LONGLONG)Weight[i] * 65536 / Sum);
    }
    // The middle one takes the rounding errors, or flat areas would change their color.
    LONG Rest = 65536;
    for (LONG i = 0; i < (LONG)Taps; ++i)
        if (i != Middle) Rest -= Gen3OverlayCoefficient(Weight[i], 7, &Out[i]);
    Gen3OverlayCoefficient(Rest, 8, &Out[Middle]);
}

// Is everything that the overlay may read inside of the allocation?
inline bool Gen3OverlayValid(const IGFX_OVERLAY& o, ULONG Bytes)
{
    const ULONG PerPixel = o.Format == IGFX_OVERLAY_RGB32 ? 4 : o.Format == IGFX_OVERLAY_PLANAR ? 1 : 2;
    if (o.Magic != IGFX_OVERLAY_MAGIC || o.Format > IGFX_OVERLAY_RGB32 || !o.Width || !o.Height ||
        o.Width > 2048 || o.Height > 2046 || (o.Pitch & 63) || o.Pitch > 8192 || o.Pitch < o.Width * PerPixel ||
        o.Pitch * o.Height > Bytes) return false;
    if (o.Format != IGFX_OVERLAY_PLANAR) return true;
    const ULONG Rows = (o.Height + 1) / 2;
    return !(o.ColorPitch & 63) && o.ColorPitch <= 2048 && o.ColorPitch >= (o.Width + 1) / 2 &&
           (o.OffsetU | o.OffsetV) <= 0x7FFFFFF && !((o.OffsetU | o.OffsetV) & 1) &&
           o.OffsetU + o.ColorPitch * Rows <= Bytes && o.OffsetV + o.ColorPitch * Rows <= Bytes;
}

// Fill the page. Address: where the surface begins. False if nothing can be shown.
inline bool Gen3OverlayBuild(const IGFX_OVERLAY& o, const RECT& Src, const RECT& Dst, ULONG Address,
                             const GEN3_OVERLAY_SCREEN& Screen, ULONG* r)
{
    for (ULONG i = 0; i < GEN3_OVERLAY_WORDS; ++i) r[i] = 0;
    if (Src.left < 0 || Src.top < 0 || Src.right > (LONG)o.Width || Src.bottom > (LONG)o.Height) return false;
    // Far away places would overflow below.
    if (Dst.left < -32768 || Dst.top < -32768 || Dst.right > 32767 || Dst.bottom > 32767) return false;

    const BOOLEAN Planar = o.Format == IGFX_OVERLAY_PLANAR, Rgb = o.Format == IGFX_OVERLAY_RGB32;
    const ULONG PerPixel = Rgb ? 4 : Planar ? 1 : 2;
    const BOOLEAN Field = (o.Flags & (IGFX_OVERLAY_TOP | IGFX_OVERLAY_BOTTOM)) != 0;
    const BOOLEAN Bottom = Field && !(o.Flags & IGFX_OVERLAY_TOP);
    GEN3_OVERLAY_SPAN x, y;
    if (!Gen3OverlaySpan(Src.left, Src.right, Dst.left, Dst.right, (LONG)Screen.Width, (LONG)((o.Width + 1) & ~1u),
                         !Rgb, &x)) return false;
    ULONG Rows = o.Height, Pitch = o.Pitch, ColorPitch = o.ColorPitch;
    LONG Top = Src.top, End = Src.bottom;
    if (Field)
    {
        // A surface with every other row. It begins half a row of its own later or earlier.
        Rows = (Rows + !Bottom) / 2;
        Top /= 2;
        End = (End + 1) / 2;
        if (End > (LONG)Rows) End = (LONG)Rows;
        Pitch *= 2;
        ColorPitch *= 2;
        if (Pitch > 8192 || ColorPitch > 2048) return false;
        if (Bottom) Address += o.Pitch;
    }
    if (!Gen3OverlaySpan(Top, End, Dst.top, Dst.bottom, (LONG)Screen.Height, (LONG)(Rows & ~(ULONG)Planar),
                         Planar, &y)) return false;
    // Rows 0, 2, 4 of the picture are 0, 1, 2 of the top field and -0.5, 0.5, 1.5 of the bottom field.
    if (Field) y.Phase += Bottom ? -GEN3_OVERLAY_ONE / 4 : GEN3_OVERLAY_ONE / 4;

    const ULONG First = Address + (ULONG)y.Start * Pitch + (ULONG)x.Start * PerPixel;
    ULONG ColorScaleX = (ULONG)x.Scale, ColorScaleY = (ULONG)y.Scale;
    LONG ColorPhaseX = x.Phase, ColorPhaseY = y.Phase;
    r[GEN3_OVERLAY_Y0] = First;
    r[GEN3_OVERLAY_STRIDE] = Pitch;
    r[GEN3_OVERLAY_WIDTH] = (ULONG)x.Size;
    r[GEN3_OVERLAY_WIDTH_SW] = Gen3OverlayFetch(First, (ULONG)x.Size * PerPixel);
    r[GEN3_OVERLAY_HEIGHT] = (ULONG)y.Size;
    if (!Rgb)
    {
        ColorScaleX /= 2;
        ColorPhaseX /= 2;
    }
    if (Planar)
    {
        ColorScaleY /= 2;
        // Colors lie between two rows. In a field they are a quarter of the way from one to the next.
        const LONG Place = !Field ? GEN3_OVERLAY_ONE / 2 : Bottom ? GEN3_OVERLAY_ONE * 3 / 4 : GEN3_OVERLAY_ONE / 4;
        ColorPhaseY = Gen3FloorDiv(y.Phase - Place, 2);
        const ULONG Skip = (Bottom ? o.ColorPitch : 0) + (ULONG)y.Start / 2 * ColorPitch + (ULONG)x.Start / 2;
        const ULONG Base = Address - (Bottom ? o.Pitch : 0);
        r[GEN3_OVERLAY_U0] = Base + o.OffsetU + Skip;
        r[GEN3_OVERLAY_V0] = Base + o.OffsetV + Skip;
        r[GEN3_OVERLAY_STRIDE] |= ColorPitch << 16;
        r[GEN3_OVERLAY_WIDTH] |= (ULONG)x.Size / 2 << 16;
        const ULONG U = Gen3OverlayFetch(r[GEN3_OVERLAY_U0], (ULONG)x.Size / 2);
        const ULONG V = Gen3OverlayFetch(r[GEN3_OVERLAY_V0], (ULONG)x.Size / 2);
        r[GEN3_OVERLAY_WIDTH_SW] |= (U > V ? U : V) << 16;
        r[GEN3_OVERLAY_HEIGHT] |= (ULONG)y.Size / 2 << 16;
    }
    // Between two rows the chip counts from the middle.
    y.Phase += GEN3_OVERLAY_ONE / 2;
    ColorPhaseY += GEN3_OVERLAY_ONE / 2;
    r[GEN3_OVERLAY_VPH_Y] = Gen3PhasePart(y.Phase);
    r[GEN3_OVERLAY_VPH_UV] = Gen3PhasePart(ColorPhaseY);
    r[GEN3_OVERLAY_HPH] = Gen3PhasePart(ColorPhaseX) << 16 | Gen3PhasePart(x.Phase);
    r[GEN3_OVERLAY_PHASE] = Gen3PhaseWhole(y.Phase) << 20 | Gen3PhaseWhole(x.Phase) << 12 |
                            Gen3PhaseWhole(ColorPhaseY) << 8 | Gen3PhaseWhole(ColorPhaseX);
    r[GEN3_OVERLAY_SCALE_Y] = Gen3OverlayScale(x.Scale, y.Scale);
    r[GEN3_OVERLAY_SCALE_UV] = Gen3OverlayScale((LONG)ColorScaleX, (LONG)ColorScaleY);
    r[GEN3_OVERLAY_SCALE_V] = (ULONG)y.Scale >> 12 << 16 | ColorScaleY >> 12;

    LONG Place = y.First, Size = y.Count;
    if (Screen.Ratio) // The overlay comes after the panel fitter
    {
        Place = (LONG)((ULONG)Place * GEN3_OVERLAY_ONE / Screen.Ratio);
        Size = (LONG)((ULONG)Size * GEN3_OVERLAY_ONE / Screen.Ratio);
    }
    r[GEN3_OVERLAY_POSITION] = (ULONG)Place << 16 | (ULONG)x.First;
    r[GEN3_OVERLAY_SIZE] = (ULONG)Size << 16 | (ULONG)x.Count;

    r[GEN3_OVERLAY_LUMA] = o.Luma & 0x07FC00FFu;
    r[GEN3_OVERLAY_CHROMA] = o.Chroma & 0x07FF03FFu;
    if (o.Flags & IGFX_OVERLAY_KEY)
    {
        r[GEN3_OVERLAY_KEY_VALUE] = Screen.HighColor ? (o.Key & 0xF800) << 8 | (o.Key & 0x07E0) << 5 | (o.Key & 0x1F) << 3 :
                                                       o.Key & 0x00FFFFFFu;
        r[GEN3_OVERLAY_KEY_MASK] = GEN3_OVERLAY_KEY_ENABLE | (Screen.HighColor ? GEN3_OVERLAY_KEY_LOW : 0);
    }
    r[GEN3_OVERLAY_CONFIG] = GEN3_OCONFIG_GAMMA | GEN3_OCONFIG_OUT_8_BITS | (Rgb ? GEN3_OCONFIG_NO_CSC : 0) |
                             (Screen.PipeB ? GEN3_OCONFIG_PIPE_B : 0);
    r[GEN3_OVERLAY_COMMAND] = GEN3_OCOMMAND_ENABLE | (Rgb ? GEN3_OCOMMAND_RGB32 : Planar ? GEN3_OCOMMAND_YUV420 :
                              GEN3_OCOMMAND_YUV422 | (o.Format == IGFX_OVERLAY_UYVY ? GEN3_OCOMMAND_UYVY : 0));
    for (ULONG Phase = 0; Phase < 17; ++Phase)
    {
        Gen3OverlayFilter(x.Scale, 5, Phase, (USHORT*)&r[GEN3_OVERLAY_COEF_Y] + 5 * Phase);
        Gen3OverlayFilter((LONG)ColorScaleX, 3, Phase, (USHORT*)&r[GEN3_OVERLAY_COEF_UV] + 3 * Phase);
    }
    return true;
}
