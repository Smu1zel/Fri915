// MS-PL. Gen 3 linear XRGB/ARGB and RGB565 packet encoding.
#pragma once
#include "../intel_blt.hxx"
#include "gen3_regs.hxx"

#define GEN3_STRETCH_STATE 62u // DWORDs before the first rectangle
#define GEN3_STRETCH_RECT 14u  // DWORDs per rectangle

inline ULONG Gen3SubmissionBytes(const INTEL_BLT* b)
{
    // Six fence DWORDs, plus MI_FLUSH and padding for pixel work.
    if (b && b->Count && b->Copy == INTEL_BLT_STRETCH)
        return 32 + 4 * (GEN3_STRETCH_STATE + b->Count * GEN3_STRETCH_RECT);
    return 24 + ((b && b->Count) ? 8 + b->Count * (b->Copy ? 32 : 24) : 0);
}

inline ULONG Gen3WrapBytes(ULONG tail, ULONG bytes)
{
    return tail + bytes > GEN3_RING_SIZE ? GEN3_RING_SIZE - tail : 0;
}

inline ULONG Gen3FreeBytes(ULONG head, ULONG tail)
{
    ULONG distance = head > tail ? head - tail : GEN3_RING_SIZE - tail + head;
    return distance > 8 ? distance - 8 : 0;
}

inline ULONG Gen3Rgb565(ULONG argb)
{
    return (argb >> 8 & 0xf800) | (argb >> 5 & 0x7e0) | (argb >> 3 & 0x1f);
}

inline ULONG Gen3EncodeBlt(const INTEL_BLT& b, ULONG i, ULONG base, ULONG* packet)
{
    const INTEL_BLT_RECT& r = b.Rects[i];
    packet[0] = b.Copy ? GEN3_XY_SRC_COPY_BLT32 : GEN3_XY_COLOR_BLT32;
    packet[1] = (b.Copy ? GEN3_BR13_COPY32 : GEN3_BR13_COLOR32) | b.Dst.Pitch;
    if (b.Dst.Map)
    {
        packet[0] &= ~GEN3_XY_WRITE_ARGB;
        packet[1] ^= GEN3_BR13_DEPTH32 ^ GEN3_BR13_DEPTH16;
    }
    packet[2] = (r.Top << 16) | r.Left;
    packet[3] = (r.Bottom << 16) | r.Right;
    packet[4] = base + b.Dst.Offset;
    if (!b.Copy)
    {
        packet[5] = b.Dst.Map ? Gen3Rgb565(b.Color) : b.Color;
        return 6;
    }
    packet[5] = (r.SrcY << 16) | r.SrcX;
    packet[6] = b.Src.Pitch;
    packet[7] = base + b.Src.Offset;
    return 8;
}

#define GEN3_PICTURE_WORDS 8u

// Copies a whole picture between two surfaces with the same layout.
inline void Gen3EncodePicture(ULONG to, ULONG from, ULONG pitch, ULONG width, ULONG height, bool rgb565, ULONG* packet)
{
    packet[0] = rgb565 ? GEN3_XY_SRC_COPY_BLT32 & ~GEN3_XY_WRITE_ARGB : GEN3_XY_SRC_COPY_BLT32;
    packet[1] = (rgb565 ? GEN3_BR13_COPY32 ^ GEN3_BR13_DEPTH32 ^ GEN3_BR13_DEPTH16 : GEN3_BR13_COPY32) | pitch;
    packet[2] = 0;
    packet[3] = (height << 16) | width;
    packet[4] = to;
    packet[5] = 0;
    packet[6] = pitch;
    packet[7] = from;
}

// IEEE-754 bits of num / den, rounded down, for quotients below 2^24. The kernel
// must not touch the floating-point registers here.
inline ULONG Gen3Ratio(ULONG num, ULONG den)
{
    if (!num || !den) return 0;
    ULONG exponent = 127;
    ULONGLONG n = num;
    ULONGLONG d = den;
    while (n < d) { n <<= 1; --exponent; }
    while (n >= d << 1) { d <<= 1; ++exponent; }
    return (exponent << 23) | ((ULONG)((n << 23) / d) & 0x7fffff);
}

#define GEN3_MAP_X_TILES 2u
#define GEN3_SAMPLER_LINEAR 0x00024000u
#define GEN3_SAMPLER_NEAREST 0u

// Everything a textured rectangle depends on. User streams load their own state.
inline ULONG Gen3TextureState(const INTEL_BLT_SURFACE& dst, const INTEL_BLT_SURFACE& src, ULONG tiles, ULONG sampler,
                              ULONG base, ULONG* out)
{
    const ULONG words[] = {
        GEN3_MI_FLUSH | 1u, GEN3_MI_NOOP,      // drop stale texture data
        0x66014140,                            // antialiasing
        0x7d990000, 0, 0x7d9a0000, 0, 0x7d980000, 0, // default diffuse, specular, depth
        0x76fac688,                            // texture coordinate bindings
        0x6700a770,                            // raster rules
        0x7c880002,                            // depth subrect off
        0x7d070000, 0,                         // no indirect state
        0x6d830000,                            // logic op, stencil masks
        0x7d970000, 0,                         // depth offset scale
        0x6b800000,                            // independent alpha blending off
        0x7d880000, 0,                         // blend color
        0x68000002,                            // two-sided stencil off
        0x7d830000, 0,                         // stipple off
        0x7c800002,                            // scissor off
        0x7d8e0001, 0x03000000u | dst.Pitch, base + dst.Offset,
        0x7d850000, dst.Map ? 0x10880200u : 0x10880300u, // RGB565 or ARGB8888, pixel centers at one half
        0x7d800003, 0x40000000, 0, ((dst.Height - 1) << 16) | (dst.Width - 1), 0,
        0x7d0407e5,                            // S1 to S6
        0x04040000, 0xfffffff0, 0,             // four DWORDs, one 2D coordinate
        0x009020c0, 0, 0x00000214,             // XY, no cull, no blend, color write
        0x7d000003, 1, base + src.Offset,      // one texture map
        ((src.Height - 1) << 21) | ((src.Width - 1) << 10) | (src.Map ? src.Map : INTEL_MAP_ARGB8888) | tiles,
        (src.Pitch / 4 - 1) << 21,
        0x7d010003, 1, sampler, 0x00002420, 0, // clamped, normalized
        0x7d050008,                            // three pixel shader instructions
        0x19080c00, 0, 0,                      // DCL T0.xy
        0x19180000, 0, 0,                      // DCL S0
        0x15200000, 0x01000000, 0,             // TEXLD oC, S0, T0
        GEN3_MI_NOOP
    };
    static_assert(sizeof(words) == GEN3_STRETCH_STATE * sizeof(ULONG), "Update GEN3_STRETCH_STATE");
    for (ULONG i = 0; i < GEN3_STRETCH_STATE; ++i) out[i] = words[i];
    return GEN3_STRETCH_STATE;
}

inline ULONG Gen3StretchState(const INTEL_BLT& b, ULONG base, ULONG* out)
{
    const bool same = b.From.right - b.From.left == b.To.right - b.To.left &&
                      b.From.bottom - b.From.top == b.To.bottom - b.To.top;
    return Gen3TextureState(b.Dst, b.Src, 0, same ? GEN3_SAMPLER_NEAREST : GEN3_SAMPLER_LINEAR, base, out);
}

inline ULONG Gen3StretchCoord(ULONG at, LONG from, LONG fromEnd, LONG to, LONG toEnd, ULONG side)
{
    const ULONG size = (ULONG)(toEnd - to);
    return Gen3Ratio((ULONG)from * size + (ULONG)((LONG)at - to) * (ULONG)(fromEnd - from), size * side);
}

// Corners of the rectangle on the target and in the texture, as floating-point bits
inline ULONG Gen3EncodeRect(ULONG x0, ULONG y0, ULONG x1, ULONG y1, ULONG u0, ULONG v0, ULONG u1, ULONG v1, ULONG* packet)
{
    const ULONG words[GEN3_STRETCH_RECT] = {
        0x7f1c000b,     // inline rectangle list
        x1, y1, u1, v1, // bottom right, bottom left, top left
        x0, y1, u0, v1,
        x0, y0, u0, v0,
        GEN3_MI_NOOP
    };
    for (ULONG j = 0; j < GEN3_STRETCH_RECT; ++j) packet[j] = words[j];
    return GEN3_STRETCH_RECT;
}

#define GEN3_TWIN_WORDS (GEN3_STRETCH_STATE + GEN3_STRETCH_RECT)

// Copies a whole picture out of a surface that the blitter may not know how to read.
inline void Gen3EncodeTwin(ULONG to, ULONG toPitch, ULONG from, ULONG fromPitch, bool tiled, ULONG width, ULONG height,
                           bool rgb565, ULONG* packet)
{
    const ULONG map = rgb565 ? INTEL_MAP_RGB565 : 0;
    const INTEL_BLT_SURFACE dst = { to, 0, toPitch, width, height, map }, src = { from, 0, fromPitch, width, height, map };
    const ULONG n = Gen3TextureState(dst, src, tiled ? GEN3_MAP_X_TILES : 0, GEN3_SAMPLER_NEAREST, 0, packet);
    const ULONG one = 0x3f800000;
    Gen3EncodeRect(0, 0, Gen3Ratio(width, 1), Gen3Ratio(height, 1), 0, 0, one, one, packet + n);
}

// Scales a whole picture to this place in a 32-bit surface.
inline void Gen3EncodeScaled(ULONG to, ULONG toPitch, ULONG toWidth, ULONG toHeight, ULONG x, ULONG y, ULONG placeWidth, ULONG placeHeight,
                             ULONG from, ULONG fromPitch, ULONG width, ULONG height, bool rgb565, ULONG* packet)
{
    const INTEL_BLT_SURFACE dst = { to, 0, toPitch, toWidth, toHeight, 0 };
    const INTEL_BLT_SURFACE src = { from, 0, fromPitch, width, height, rgb565 ? INTEL_MAP_RGB565 : 0 };
    const ULONG n = Gen3TextureState(dst, src, 0, GEN3_SAMPLER_LINEAR, 0, packet);
    const ULONG one = 0x3f800000;
    Gen3EncodeRect(Gen3Ratio(x, 1), Gen3Ratio(y, 1), Gen3Ratio(x + placeWidth, 1), Gen3Ratio(y + placeHeight, 1), 0, 0, one, one, packet + n);
}

inline ULONG Gen3EncodeStretch(const INTEL_BLT& b, ULONG i, ULONG* packet)
{
    const INTEL_BLT_RECT& r = b.Rects[i];
    const INTEL_BLT_RECT s = IntelTurnRect(r, b.Turn, b.Dst.Width, b.Dst.Height);
    const RECT& f = b.From;
    const RECT& t = b.To;
    const ULONG x0 = Gen3Ratio(s.Left, 1), x1 = Gen3Ratio(s.Right, 1);
    const ULONG y0 = Gen3Ratio(s.Top, 1), y1 = Gen3Ratio(s.Bottom, 1);
    const ULONG u0 = Gen3StretchCoord(r.Left, f.left, f.right, t.left, t.right, b.Src.Width);
    const ULONG u1 = Gen3StretchCoord(r.Right, f.left, f.right, t.left, t.right, b.Src.Width);
    const ULONG v0 = Gen3StretchCoord(r.Top, f.top, f.bottom, t.top, t.bottom, b.Src.Height);
    const ULONG v1 = Gen3StretchCoord(r.Bottom, f.top, f.bottom, t.top, t.bottom, b.Src.Height);
    Gen3EncodeRect(x0, y0, x1, y1, u0, v0, u1, v1, packet);
    // Which corner of the picture comes to the bottom right, the bottom left and the top left
    static const UCHAR corners[4][3] = { { 3, 2, 0 }, { 2, 0, 1 }, { 0, 1, 3 }, { 1, 3, 2 } };
    for (ULONG j = 0; j < 3; ++j)
    {
        const UCHAR c = corners[b.Turn & 3][j];
        packet[3 + 4 * j] = (c & 1) ? u1 : u0;
        packet[4 + 4 * j] = (c & 2) ? v1 : v0;
    }
    return GEN3_STRETCH_RECT;
}