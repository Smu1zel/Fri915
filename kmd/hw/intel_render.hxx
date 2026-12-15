// MS-PL. Scheduled draw validation, independent of WDK handles.
#pragma once
#include "../../common/igfx_shared.h"
#include "intel_blt.hxx"

#define INTEL_RENDER_BATCH 3u

// V2 requires a complete draw. Walk the ordered packets so no draw can
// inherit omitted state, inject extra commands or relocate an operand other
// than the sole color base. Header equality includes all flags and lengths.
inline bool IntelTriangleValid(const IGFX_BATCH_COMMAND& cmd)
{
    struct Packet
    {
        UINT32 Header;
        UINT32 Data[7]; // Fixed operands only. Special packets checked below.
    };
    static const Packet sequence[] = {
        {0x02000001, {}}, // MI_FLUSH
        {0x66014140, {}}, // anti-aliasing
        {0x7d990000, {0}}, // default diffuse
        {0x7d9a0000, {0}}, // default specular
        {0x7d980000, {0}}, // default depth
        {0x76fac688, {}}, // coordinate bindings
        {0x6700a770, {}}, // raster rules
        {0x7c880002, {}}, // depth subrect disabled
        {0x7d070000, {0}}, // no indirect state
        {0x7d0407f6, {}}, // load S0..S6
        {0x6d830000, {}}, // modes 4
        {0x7d970000, {0}}, // depth offset scale
        {0x6b800000, {}}, // independent alpha blend
        {0x7d880000, {0}}, // constant blend color
        {0x68000002, {}}, // two-sided stencil disabled
        {0, {}},          // MI_NOOP
        {0x7d830000, {0}}, // stipple
        {0x7c800002, {}}, // scissor disabled
        {0x7d810001, {0, 0xffffffff}}, // scissor bounds
        {0x7d8e0001, {}}, // color buffer
        {0x7d850000, {0x10880300}}, // destination format
        // Only the diffuse declaration and MOV to output color.
        {0x7d050005, {0x190a3c00, 0, 0, 0x02203ca0, 0x01230000, 0}},
        {0x7d800003, {0x40000000, 0, 0x003f003f, 0}}, // drawing rectangle
        {0x7f00000b, {}} // inline triangle list
    };

    UINT32 pos = 0;
    for (const Packet& packet : sequence)
    {
        if (pos >= cmd.Count || cmd.Words[pos] != packet.Header) return false;
        const UINT32 header = cmd.Words[pos++];
        // Number of operands after the header. LOAD_STATE_IMMEDIATE_1
        // shares the low byte with its register mask. Other supported
        // 0x7d packets use the low byte, inline primitives use 18 bits.
        UINT32 n = 0;
        if (header == 0x7d0407f6) n = (header & 0xf) + 1;
        else if ((header >> 24) == 0x7d) n = (header & 0xff) + 1;
        else if ((header >> 24) == 0x7f) n = (header & 0x3ffff) + 1;
        if (n > cmd.Count - pos) return false;
        const UINT32* data = cmd.Words + pos;
        switch (header)
        {
        case 0x7d0407f6:
        {
            // XYZ + diffuse, no external vertex data. Only the unused
            // line width may differ between Gallium (0.5) and GL (1.0).
            const UINT32 widthMask = 0xfu << 19;
            const UINT32 width = (data[4] & widthMask) >> 19;
            if (data[0] || data[1] != 0x04040000 || data[2] != 0xffffffff ||
                data[3] || (data[4] & ~widthMask) != 0x00802440 ||
                (width != 1 && width != 2) || data[5] || data[6] != 6)
                return false;
            break;
        }
        case 0x7d8e0001:
            // Linear color target, pitch 256. Only the kernel supplies the address.
            if (data[0] != 0x03000100 || data[1] || cmd.RelocWord != pos + 1)
                return false;
            break;
        case 0x7f00000b:
            // Exactly three inline vertices. Positive IEEE bits avoid kernel FP.
            for (UINT32 i = 0; i < n; i += 4)
                if (data[i] > 0x42800000 || data[i+1] > 0x42800000 || data[i+2])
                    return false;
            break;
        default:
            if (n > sizeof(packet.Data) / sizeof(packet.Data[0])) return false;
            for (UINT32 i = 0; i < n; ++i)
                if (data[i] != packet.Data[i]) return false;
        }
        pos += n;
    }
    return pos == cmd.Count;
}

inline bool IntelBatchValid(const IGFX_BATCH_COMMAND& cmd)
{
    if (cmd.Magic != IGFX_RENDER_MAGIC || cmd.Version != IGFX_BATCH_VERSION ||
        cmd.TargetIndex != IGFX_RENDER_SLOT || cmd.Count > IGFX_BATCH_MAX_WORDS ||
        cmd.RelocWord >= cmd.Count) return false;
    for (UINT32 i = cmd.Count; i < IGFX_BATCH_MAX_WORDS; ++i)
        if (cmd.Words[i]) return false;
    if (cmd.Usage == IGFX_BATCH_RENDER) return IntelTriangleValid(cmd);

    // One full 64x64 XY_COLOR_BLT, ARGB8888, pitch 256. Only color varies.
    const UINT32* w = cmd.Words;
    return cmd.Usage == IGFX_BATCH_FILL && cmd.Count == 6 && cmd.RelocWord == 4 &&
           w[0] == 0x54300004 && w[1] == 0x03f00100 && !w[2] &&
           w[3] == 0x00400040 && !w[4];
}

inline bool IntelRenderOpValid(ULONG op)
{
    return op == IGFX_SMOKE_FILL || op == IGFX_SMOKE_TRIANGLE;
}

inline bool IntelRenderCommandValid(const IGFX_RENDER_COMMAND& cmd)
{
    return cmd.Magic == IGFX_RENDER_MAGIC && cmd.Version == IGFX_RENDER_VERSION &&
           cmd.TargetIndex == IGFX_RENDER_SLOT && IntelRenderOpValid(cmd.Operation);
}

inline bool IntelRenderPlacementValid(ULONG base, ULONG limit)
{
    return !(base & 4095u) && base <= limit && IGFX_RENDER_ALLOCATION <= limit - base;
}

// Never reuse a prior placement if the new one is unresolved or invalid.
inline bool IntelRenderRelocate(INTEL_BLT& b, ULONG segment, ULONG high, ULONG low, ULONG limit)
{
    b.Dst.Offset = 0xffffffffu;
    if (segment != 1 || high || !IntelRenderPlacementValid(low, limit)) return false;
    b.Dst.Offset = low + IGFX_RENDER_GUARD;
    return true;
}

inline bool IntelSubmissionValid(const INTEL_BLT& b, ULONG limit)
{
    if (!IntelBltValid(b, limit)) return false;
    if (!b.RenderOp) return true;
    const bool valid = b.RenderOp == INTEL_RENDER_BATCH ? IntelBatchValid(b.Batch)
                                                        : IntelRenderOpValid(b.RenderOp);
    return valid && !b.Copy && !b.Count &&
           b.Dst.Width == IGFX_SMOKE_SIDE && b.Dst.Height == IGFX_SMOKE_SIDE &&
           b.Dst.Pitch == IGFX_SMOKE_SIDE * 4 && b.Dst.Size == IGFX_RENDER_BYTES &&
           b.Dst.Offset >= IGFX_RENDER_GUARD &&
           IntelRenderPlacementValid(b.Dst.Offset - IGFX_RENDER_GUARD, limit);
}
