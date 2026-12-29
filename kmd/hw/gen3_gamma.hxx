/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_gamma.hxx

Abstract:

    Turns a gamma ramp from Windows into the 256 palette entries of a pipe. No
    kernel calls and no floating point, so tests/gamma-test.cpp can run it too.

--*/

#ifndef _GEN3_GAMMA_HXX_
#define _GEN3_GAMMA_HXX_

#define GEN3_GAMMA_ENTRIES 256u

static inline void Gen3GammaLinear(ULONG* Entries)
{
    for (ULONG i = 0; i < GEN3_GAMMA_ENTRIES; ++i) Entries[i] = i * 0x010101u;
}

static inline void Gen3GammaFromRgb(const D3DDDI_GAMMA_RAMP_RGB256x3x16& Ramp, ULONG* Entries)
{
    // The hardware has 8 bits for each color. Windows writes linear as i * 256 or i * 257.
    for (ULONG i = 0; i < GEN3_GAMMA_ENTRIES; ++i)
        Entries[i] = (ULONG)(Ramp.Red[i] >> 8) << 16 | (ULONG)(Ramp.Green[i] >> 8) << 8 | (ULONG)(Ramp.Blue[i] >> 8);
}

// Bits of a float to 16.16, limited to 8 and -8. Kernel code should not use the FPU.
static inline LONG Gen3GammaFixed(const float& Value)
{
    const ULONG Bits = *(const ULONG*)&Value;
    const ULONG Exponent = Bits >> 23 & 0xFF;
    LONG Fixed = 8 << 16;
    if (Exponent < 110) Fixed = 0;
    else if (Exponent < 130)
    {
        const ULONG Shift = 134 - Exponent;
        Fixed = (LONG)((((Bits & 0x7FFFFF) | 0x800000) + (1u << (Shift - 1))) >> Shift);
    }
    return Bits >> 31 ? -Fixed : Fixed;
}

static inline ULONG Gen3GammaPoint(const float& Curve, const float& Scale, const float& Offset)
{
    LONGLONG Value = Gen3GammaFixed(Offset) + (((LONGLONG)Gen3GammaFixed(Curve) * Gen3GammaFixed(Scale)) >> 16);
    if (Value < 0) Value = 0;
    if (Value > 65536) Value = 65536;
    return ((ULONG)Value * 255 + 32768) >> 16;
}

static inline void Gen3GammaFromDxgi(const D3DDDI_GAMMA_RAMP_DXGI_1& Ramp, ULONG* Entries)
{
    const ULONG Last = sizeof(Ramp.GammaCurve) / sizeof(Ramp.GammaCurve[0]) - 1; // Stands for 1.0
    for (ULONG i = 0; i < GEN3_GAMMA_ENTRIES; ++i)
    {
        const D3DDDI_DXGI_RGB& Point = Ramp.GammaCurve[(i * Last + 127) / 255];
        Entries[i] = Gen3GammaPoint(Point.Red, Ramp.Scale.Red, Ramp.Offset.Red) << 16 |
                     Gen3GammaPoint(Point.Green, Ramp.Scale.Green, Ramp.Offset.Green) << 8 |
                     Gen3GammaPoint(Point.Blue, Ramp.Scale.Blue, Ramp.Offset.Blue);
    }
}

// The user's curve comes last, after the ramp from Windows.
static inline ULONG Gen3CurveEntry(ULONG Entry, const UINT8* Curve)
{
    return (ULONG)Curve[Entry >> 16 & 0xFF] << 16 | (ULONG)Curve[Entry >> 8 & 0xFF] << 8 | Curve[Entry & 0xFF];
}

#endif // _GEN3_GAMMA_HXX_
