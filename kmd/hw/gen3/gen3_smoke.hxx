// MS-PL. Fixed 915G smoke batches. See Mesa i915_reg.h and i915_state_emit.c.
#pragma once
#include "gen3_regs.hxx"
#include "../../../common/igfx_shared.h"

// The debug allocation extends beyond the hardware ring, inside the +8..9 MiB gap.
#define GEN3_SMOKE_BATCH (GEN3_GTT_RING_OFFSET + GEN3_RING_SIZE)
#define GEN3_SMOKE_TARGET (GEN3_SMOKE_BATCH + 4096u)
#define GEN3_SMOKE_STRIDE 512u
#define GEN3_SMOKE_HWS (GEN3_HWS_FENCE_INDEX + 1u)
#define GEN3_SMOKE_START GEN3_MI_INSTR(0x31u, 2u << 6)
#define GEN3_SMOKE_END GEN3_MI_INSTR(0x0au, 0u)
static_assert(IGFX_SMOKE_SIDE == 64, "Update pitch, bounds and vertices together");
static_assert(GEN3_SMOKE_TARGET + sizeof(IGFX_SMOKE::Pixels) <= GEN3_GTT_VIDMM_BASE,
              "Smoke target overlaps VidMm");

// The same fixed commands can run inline on PRB0 or inside the debug batch.
// Inline commands must never include MI_BATCH_BUFFER_END.
inline ULONG Gen3BuildDraw(volatile ULONG* out, bool triangle, ULONG target)
{
    // Both tests overwrite the entire linear BGRA surface.
    ULONG n = 0;
    out[n++] = GEN3_XY_COLOR_BLT32;
    out[n++] = GEN3_BR13_COLOR32 | 256u;
    out[n++] = 0;
    out[n++] = 0x00400040;
    out[n++] = target;
    out[n++] = triangle ? IGFX_SMOKE_BACKGROUND : IGFX_SMOKE_BLUE;
    if (triangle)
    {
        out[n++] = GEN3_MI_FLUSH | 1u;
        out[n++] = GEN3_MI_NOOP;
        out[n++] = 0x7d070000;                    // disable indirect state
        out[n++] = 0;
        out[n++] = 0x7c880002;                    // depth subrect off
        out[n++] = 0x7c800002;                    // scissor off
        out[n++] = 0x6b800000;                    // independent alpha blending off
        out[n++] = 0x7d8e0001;
        out[n++] = 0x03000100;                    // color back, pitch 256
        out[n++] = target;
        static const ULONG state[] = {
            0x7d850000, 0x10880308,                // ARGB8888, half-pixel bias
            0x7d800003, 0x40000000, 0, 0x003f003f, 0, // inclusive drawing rectangle
            0x7d0407e5,                            // load immediate S1..S6
            0x03030000, 0xffffffff, 0,             // three DWORDs, no texture coords
            0x009024c0, 0, 0x00000214,             // XY + diffuse, no cull, color write
            0x7d050005,                            // two pixel shader instructions
            0x190a3c00, 0, 0,                     // DCL T8.xyzw (diffuse)
            0x02203ca0, 0x01230000, 0,            // MOV oC.xyzw, T8.xyzw
            0x7f000008,                            // inline triangle list, nine DWORDs
            0x42000000, 0x40c00000, 0xffff0000,   // (32, 6) red
            0x42680000, 0x42680000, 0xff00ff00,   // (58,58) green
            0x40c00000, 0x42680000, 0xff0000ff    // ( 6,58) blue
        };
        static_assert(sizeof(state) + 18 * sizeof(ULONG) <= GEN3_SMOKE_STRIDE, "Batch too long");
        for (ULONG i = 0; i < sizeof(state) / sizeof(state[0]); ++i)
            out[n++] = state[i];
    }
    return n;
}

inline ULONG Gen3BuildSmoke(volatile ULONG* out, bool triangle)
{
    ULONG n = Gen3BuildDraw(out, triangle, GEN3_SMOKE_TARGET);
    if (!(n & 1)) out[n++] = GEN3_MI_NOOP;
    out[n++] = GEN3_SMOKE_END;
    return n;
}
