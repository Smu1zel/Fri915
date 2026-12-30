// MS-PL. MPEG-2 motion compensation streams (IGFX_EXEC_VIDEO).
// Independent of WDK types so tests/video-test.cpp can run it on the host.
//
// The chip predicts a macroblock, adds the residual and writes all three planes for one
// command. It fetches its texture maps, samplers and shaders from indirect state, and that
// has to name GPU addresses. So the stream only holds the macroblock commands. The kernel
// checks them, writes the state behind them and loads it from the ring, see Gen3VideoLoad.
//
// The state follows Intel's XvMC driver for Linux (xf86-video-intel, xvmc/i915_xvmc.c).
#pragma once
#include "gen3_exec.hxx"

#define GEN3_VIDEO_PROLOGUE 32u // Words before the commands
#define GEN3_VIDEO_STATE 122u   // Words of indirect state after the stream
#define GEN3_VIDEO_RELOCS 10u
#define GEN3_VIDEO_LOAD 12u     // Words in the ring before and after the stream
#define GEN3_VIDEO_UNLOAD 6u

// Blocks of the indirect state, in words
#define GEN3_VIDEO_SURFACES 0u
#define GEN3_VIDEO_SAMPLERS 17u
#define GEN3_VIDEO_MAPS 25u
#define GEN3_VIDEO_SHADERS 49u
#define GEN3_VIDEO_CONSTANTS 116u

inline UINT32 Gen3VideoFields(const IGFX_EXEC_VIDEO& v) { return v.Flags & IGFX_VIDEO_FRAME; }
inline UINT32 Gen3VideoType(const IGFX_EXEC_VIDEO& v) { return (v.Flags >> IGFX_VIDEO_TYPE_SHIFT) & 3; }

// Rows of macroblocks that the commands address. A field has every other line of the frame.
inline UINT32 Gen3VideoRows(const IGFX_EXEC_VIDEO& v)
{
    return Gen3VideoFields(v) == IGFX_VIDEO_FRAME ? v.Height : v.Height / 2;
}

inline bool Gen3VideoPlanes(const IGFX_EXEC_VIDEO& v, const IGFX_EXEC_PLANES& p, const INTEL_EXEC_BUFFER* b,
                            UINT32 count, bool write)
{
    if (p.Buffer >= count || (write && !b[p.Buffer].Writable)) return false;
    for (UINT32 i = 0; i < 3; ++i)
    {
        const UINT32 block = i ? 8 : 16, offset = p.Offset[i], size = b[p.Buffer].Size;
        // At most 2048 rows of 8192 bytes
        if ((offset & 63) || offset > size || (v.Height * block - 1) * v.Pitch + v.Width * block > size - offset)
            return false;
    }
    return true;
}

inline bool Gen3VideoValid(const IGFX_EXEC_VIDEO& v, const INTEL_EXEC_BUFFER* b, UINT32 count)
{
    if (!v.Width || v.Width > 127 || !v.Height || v.Height > 128 || (v.Pitch & 63) || v.Pitch < v.Width * 16 ||
        v.Pitch > 8192 || (v.Flags & ~IGFX_VIDEO_FLAGS) || !Gen3VideoFields(v) || !Gen3VideoType(v))
        return false;
    if (Gen3VideoFields(v) != IGFX_VIDEO_FRAME && (v.Height & 1)) return false;
    return Gen3VideoPlanes(v, v.Target, b, count, true) && Gen3VideoPlanes(v, v.Forward, b, count, false) &&
           Gen3VideoPlanes(v, v.Backward, b, count, false) && v.Residual < count &&
           !(v.ResidualOffset & 3) && v.ResidualOffset <= b[v.Residual].Size;
}

// Every macroblock has to lie in the picture and its residual in the buffer. Vectors may
// point anywhere, the samplers stop at the edge of the reference.
inline bool Gen3VideoCommands(const IGFX_EXEC_VIDEO& v, UINT32 residual, const UINT32* w, UINT32 count, UINT32* bad)
{
    const bool frame = Gen3VideoFields(v) == IGFX_VIDEO_FRAME;
    const UINT32 end = v.Width * Gen3VideoRows(v);
    const UINT32 blockBytes = v.Flags & IGFX_VIDEO_INTRA8 ? 64 : 128;
    UINT32 at = end; // The first command has to set the position
    UINT32 left = (residual - v.ResidualOffset) / blockBytes;
    for (UINT32 i = 0; i < count;)
    {
        *bad = i;
        const UINT32 h = w[i];
        UINT32 blocks = 6, n = 1;
        if (h == GEN3_MPEG_SET_ORIGIN)
        {
            if (count - i < 2) return false;
            const UINT32 x = w[i + 1] >> 8, y = w[i + 1] & 0xff;
            if (x >= v.Width || y >= Gen3VideoRows(v)) return false;
            at = y * v.Width + x;
            i += 2;
            continue;
        }
        if ((h & ~GEN3_MPEG_FIELD_DCT) != GEN3_MPEG_INTRA)
        {
            if ((h & ~7u) != GEN3_MPEG_MACROBLOCK || (h & 7) > 4 || (h & 1) || count - i < (h & 7) + 2) return false;
            n = (h & 7) + 2;
            const UINT32 m = w[i + 1], motion = (m >> 8) & 3;
            if (m & ~0x003ff327u) return false;
            blocks = Gen3BitCount(m >> 16);
            if (m & 1)
            {
                if (n != 2) return false;
            }
            else
            {
                // One pair of vectors for the whole macroblock or two for its halves
                if (!(m & 6) || !motion || n != (motion == 2 ? (frame ? 4u : 6u) : (frame ? 6u : 4u))) return false;
            }
        }
        if (at >= end || blocks > left) return false;
        ++at;
        left -= blocks;
        i += n;
    }
    return true;
}

// Size of the whole stream for a number of command words
inline UINT32 Gen3VideoStateWord(UINT32 count) { return (GEN3_VIDEO_PROLOGUE + count + 2) & ~1u; }
inline UINT32 Gen3VideoWords(UINT32 count) { return Gen3VideoStateWord(count) + GEN3_VIDEO_STATE; }

// Fills in everything around the commands, which are already at GEN3_VIDEO_PROLOGUE.
// The relocations come in ascending order.
inline void Gen3BuildVideo(const IGFX_EXEC_VIDEO& v, UINT32 count, UINT32* w, IGFX_EXEC_RELOC* r)
{
    const UINT32 width = v.Width * 16, height = Gen3VideoRows(v) * 16;
    const UINT32 prologue[GEN3_VIDEO_PROLOGUE] = {
        0x66014140,             // Anti-aliasing
        0x76fac688,             // Coordinate bindings
        0x6700a770,             // Raster rules
        0x7c880002,             // No depth subrectangle
        // S2..S7: no depth, stencil, blending or culling, write the color
        0x7d040fc5, 0xfffffff0, 0x11111111, 0x012020c0, 0, 0x00000114, 0,
        0x6d830000,             // Modes 4
        0x7d970000, 0,          // Depth offset scale
        0x6b800000,             // Independent alpha blend
        0x7d880000, 0,          // Constant blend color
        0x68000002,             // Two-sided stencil disabled
        0x7d830000, 0,          // Stipple
        0x7c800002,             // Scissor disabled
        0x7d810001, 0, 0xffffffff,
        0x7d800003, 0, 0, (height - 1) << 16 | (width - 1), 0,
        0, 0, 0,
    };
    static const UINT32 samplers[] = {
        // Bilinear, clamped, not normalized, for maps 0 and 1
        0x7d010006, 3, 0x00024000, 0x00002480, 0, 0x00024000, 0x00002482, 0,
    };
    static const UINT32 shaders[] = {
        // No prediction: mov oC, c0
        0x7d058002, 0x02603d00, 0x01230000, 0,
        // Forward: texld r0, t0, s0. mov oC, r0
        0x7d05800e, 0x19080c00, 0, 0, 0x19084c00, 0, 0, 0x19180000, 0, 0,
        0x15000000, 0x01000000, 0, 0x02603c00, 0x01230000, 0,
        // Backward: texld r0, t2, s1. mov oC, r0
        0x7d05800e, 0x19088c00, 0, 0, 0x1908cc00, 0, 0, 0x19184000, 0, 0,
        0x15000001, 0x01040000, 0, 0x02603c00, 0x01230000, 0,
        // Both: add r0, r0, r1. mul oC, r0, c0
        0x7d05801d, 0x19080c00, 0, 0, 0x19084c00, 0, 0, 0x19088c00, 0, 0, 0x1908cc00, 0, 0,
        0x19180000, 0, 0, 0x19184000, 0, 0, 0x15000000, 0x01000000, 0, 0x15004001, 0x01040000, 0,
        0x01003c00, 0x01230101, 0x23000000, 0x03603c00, 0x01234001, 0x23000000,
    };
    static const UINT32 constants[] = {0x7d060004, 1, 0x3f000000, 0x3f000000, 0x3f000000, 0x3f000000};
    static_assert(sizeof(samplers) == (GEN3_VIDEO_MAPS - GEN3_VIDEO_SAMPLERS) * 4 &&
                  sizeof(shaders) == (GEN3_VIDEO_CONSTANTS - GEN3_VIDEO_SHADERS) * 4 &&
                  sizeof(constants) == (GEN3_VIDEO_STATE - GEN3_VIDEO_CONSTANTS) * 4, "Layout of the video state");

    for (UINT32 i = 0; i < GEN3_VIDEO_PROLOGUE; ++i) w[i] = prologue[i];
    const UINT32 state = Gen3VideoStateWord(count);
    w[state - 1] = 0;
    w[GEN3_VIDEO_PROLOGUE + count] = 0x05000000; // MI_BATCH_BUFFER_END

    UINT32* s = w + state;
    UINT32 n = 0, nr = 0;
    static const UINT32 ids[] = {0x03000000, 0x04000000, 0x14000000}; // Color, first and second auxiliary
    for (UINT32 i = 0; i < 3; ++i)
    {
        s[n++] = 0x7d8e0001;
        s[n++] = ids[i] | v.Pitch;
        const IGFX_EXEC_RELOC target = {state + n, v.Target.Buffer, v.Target.Offset[i], IGFX_EXEC_WRITE};
        r[nr++] = target;
        s[n++] = 0;
    }
    const UINT32 fields = Gen3VideoFields(v);
    s[n++] = 0x7d850000; // 8 bits per pixel, centers at a half. A field takes every other line.
    s[n++] = 0x00880000 | (fields == IGFX_VIDEO_FRAME ? 0 : fields == IGFX_VIDEO_BOTTOM ? 3 : 2);
    s[n++] = 0x7d870001;
    s[n++] = 0x00010000 | v.Width | (v.Flags & IGFX_VIDEO_TOP_FIRST ? 1u << 12 : 0) |
             (v.Flags & IGFX_VIDEO_INTRA8 ? 1u << 15 : 0);
    s[n++] = Gen3VideoType(v) << 1;
    s[n++] = 0x7d8e0001;
    s[n++] = 0x05000000; // Residuals
    const IGFX_EXEC_RELOC residual = {state + n, v.Residual, v.ResidualOffset, 0};
    r[nr++] = residual;
    s[n++] = 0;

    for (UINT32 i = 0; i < sizeof(samplers) / 4; ++i) s[n++] = samplers[i];
    for (UINT32 i = 0; i < 3; ++i)
    {
        const UINT32 block = i ? 8 : 16;
        s[n++] = 0x7d008006;
        s[n++] = 3;
        for (UINT32 back = 0; back < 2; ++back)
        {
            const IGFX_EXEC_PLANES& p = back ? v.Backward : v.Forward;
            const IGFX_EXEC_RELOC map = {state + n, p.Buffer, p.Offset[i], 0};
            r[nr++] = map;
            s[n++] = 0;
            s[n++] = (v.Height * block - 1) << 21 | (v.Width * block - 1) << 10 | 1u << 7;
            s[n++] = (v.Pitch / 4 - 1) << 21;
        }
    }
    for (UINT32 i = 0; i < sizeof(shaders) / 4; ++i) s[n++] = shaders[i];
    for (UINT32 i = 0; i < sizeof(constants) / 4; ++i) s[n++] = constants[i];
}

// Loads the state at a GTT address. Bits 0 and 1 mean valid and new.
inline UINT32 Gen3VideoLoad(UINT32 address, UINT32* packet)
{
    static const UINT32 blocks[][2] = {
        {GEN3_VIDEO_SAMPLERS, GEN3_VIDEO_MAPS}, {GEN3_VIDEO_MAPS, GEN3_VIDEO_SHADERS},
        {GEN3_VIDEO_SHADERS, GEN3_VIDEO_CONSTANTS}, {GEN3_VIDEO_CONSTANTS, GEN3_VIDEO_STATE},
    };
    UINT32 n = 0;
    packet[n++] = 0x7d077f0a;
    packet[n++] = address | 3;
    packet[n++] = GEN3_VIDEO_SAMPLERS - 1;
    packet[n++] = 0; // No dynamic state
    for (UINT32 i = 0; i < 4; ++i)
    {
        packet[n++] = (address + blocks[i][0] * 4) | 3;
        packet[n++] = blocks[i][1] - blocks[i][0] - 1;
    }
    return n;
}

// The state must not outlive the stream, nor its mode reach the next one.
inline UINT32 Gen3VideoUnload(UINT32* packet)
{
    static const UINT32 words[GEN3_VIDEO_UNLOAD] = {0x7d870001, 0x00010000, 0x00000010, 0x7d070000, 0, 0};
    for (UINT32 i = 0; i < GEN3_VIDEO_UNLOAD; ++i) packet[i] = words[i];
    return GEN3_VIDEO_UNLOAD;
}
