// MS-PL. Validation of the fixed Gen 3 batches (IGFX_BATCH_COMMAND). See gen3_exec.hxx for general
// streams. Independent of WDK types so tests/render-test.cpp can run it on the host.
#pragma once
#include "../intel_blt.hxx"

// Construct positive IEEE-754 bits exactly for dimensions 1..1024 without
// using floating point in the kernel.
inline UINT32 Gen3CoordLimit(UINT32 n)
{
    UINT32 exponent = 127;
    if (!n) return 0;
    while (n < (1u << 23)) { n <<= 1; --exponent; }
    return ((exponent + 23) << 23) | (n & 0x7fffff);
}

// Each batch requires a complete draw. Walk the ordered packets so no draw can
// inherit omitted state, inject extra commands or relocate an operand other
// than the sole color base. Header equality includes all flags and lengths.
inline bool Gen3TriangleValid(const IGFX_BATCH_COMMAND& cmd, const INTEL_BLT_SURFACE& dst)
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
        {0x7d800003, {}} // drawing rectangle
    };

    UINT32 pos = 0;
    for (const Packet& packet : sequence)
    {
        if (pos >= cmd.Count || cmd.Words[pos] != packet.Header) return false;
        const UINT32 header = cmd.Words[pos++];
        // Number of operands after the header. LOAD_STATE_IMMEDIATE_1
        // shares the low byte with its register mask. Other supported
        // 0x7d packets use the low byte.
        UINT32 n = 0;
        if (header == 0x7d0407f6) n = (header & 0xf) + 1;
        else if ((header >> 24) == 0x7d) n = (header & 0xff) + 1;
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
            // Linear color target, byte pitch. Only the kernel supplies the address.
            if (data[0] != (0x03000000u | dst.Pitch) || data[1] || cmd.RelocWord != pos + 1)
                return false;
            break;
        case 0x7d800003:
            if (data[0] != 0x40000000 || data[1] || data[3] ||
                data[2] != (((dst.Height - 1) << 16) | (dst.Width - 1)))
                return false;
            break;
        default:
            if (n > sizeof(packet.Data) / sizeof(packet.Data[0])) return false;
            for (UINT32 i = 0; i < n; ++i)
                if (data[i] != packet.Data[i]) return false;
        }
        pos += n;
    }
    // i915g emits a separate 13-word inline TRILIST per triangle.
    const UINT32 xmax = Gen3CoordLimit(dst.Width), ymax = Gen3CoordLimit(dst.Height);
    if (pos == cmd.Count) return false;
    while (pos < cmd.Count)
    {
        if (cmd.Count - pos < 13 || cmd.Words[pos++] != 0x7f00000b) return false;
        for (UINT32 v = 0; v < 3; ++v, pos += 4)
            if (cmd.Words[pos] > xmax || cmd.Words[pos+1] > ymax || cmd.Words[pos+2])
                return false;
    }
    return true;
}

// The only legal dimensions come from the full clear or drawing rectangle.
// The ordered decoder above also requires that operand at the expected slot.
inline bool Gen3BatchValid(const IGFX_BATCH_COMMAND& cmd, INTEL_BLT_SURFACE* layout)
{
    const bool legacy = cmd.Version == 2;
    if (cmd.Magic != IGFX_RENDER_MAGIC || (!legacy && cmd.Version != IGFX_BATCH_VERSION) ||
        cmd.TargetIndex != IGFX_RENDER_SLOT || cmd.Count > (legacy ? 65u : IGFX_BATCH_MAX_WORDS) ||
        cmd.RelocWord >= cmd.Count) return false;
    for (UINT32 i = cmd.Count; i < IGFX_BATCH_MAX_WORDS; ++i)
        if (cmd.Words[i]) return false;
    const UINT32* w = cmd.Words;
    const bool draw = cmd.Usage == IGFX_BATCH_RENDER;
    if (draw ? cmd.Count < 65 : (cmd.Usage != IGFX_BATCH_FILL || cmd.Count != 6))
        return false;
    const UINT32 extent = draw ? w[50] : w[3];
    INTEL_BLT_SURFACE dst = {};
    dst.Width = (extent & 0xffff) + (draw ? 1u : 0u);
    dst.Height = (extent >> 16) + (draw ? 1u : 0u);
    if (!dst.Width || !dst.Height || dst.Width > IGFX_TARGET_MAX_SIDE ||
        dst.Height > IGFX_TARGET_MAX_SIDE ||
        (legacy && (dst.Width != IGFX_SMOKE_SIDE || dst.Height != IGFX_SMOKE_SIDE)))
        return false;
    dst.Pitch = (dst.Width * 4 + 63) & ~63u;
    dst.Size = dst.Pitch * dst.Height;
    if (draw)
    {
        if (!Gen3TriangleValid(cmd, dst)) return false;
    }
    else if (cmd.RelocWord != 4 || w[0] != 0x54300004 ||
             w[1] != (0x03f00000u | dst.Pitch) || w[2] || w[4]) return false;
    if (layout) *layout = dst;
    return true;
}
