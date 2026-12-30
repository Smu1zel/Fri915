// MS-PL. GDI hardware acceleration as Gen 3 command streams: what takes the 3D pipeline.
// ../intel_gdi.hxx has the rest.
#pragma once
#include "../intel_gdi.hxx"
#include "gen3_blt.hxx"

// Pixel shader words. A source operand is a register type, number and swizzle.
#define G3_R(n, s) ((ULONG)(n) << 16 | (s))
#define G3_T(n, s) (1u << 21 | (ULONG)(n) << 16 | (s))
#define G3_C(n, s) (2u << 21 | (ULONG)(n) << 16 | (s))
#define G3_XYZW 0x0123u
#define G3_NEG 0x89abu       // -xyzw
#define G3_XXXX 0x0000u
#define G3_YYYY 0x1111u
#define G3_ONLY(c) ((ULONG)(c) << 12 | 0x444u) // One channel, then zeros
#define G3_DR(n) ((ULONG)(n) << 14)
#define G3_OC (4u << 19)
#define G3_DU (6u << 19)     // Dummy result of a kill
#define G3_X 1u
#define G3_Y 2u
#define G3_Z 4u
#define G3_ALL 15u
#define G3_ALU(op, dst, mask, a, b, c) \
    ((ULONG)(op) << 24 | (dst) | (mask) << 10 | ((a) >> 21 & 7) << 7 | ((a) >> 16 & 31) << 2), \
    (((a) & 0xffff) << 16 | ((b) >> 21 & 7) << 13 | ((b) >> 16 & 31) << 8 | ((b) >> 8 & 0xff)), \
    (((b) & 0xff) << 24 | ((c) & 0xffffff))
#define G3_ADD(d, m, a, b) G3_ALU(0x01, d, m, a, b, 0u)
#define G3_MOV(d, m, a) G3_ALU(0x02, d, m, a, 0u, 0u)
#define G3_MUL(d, m, a, b) G3_ALU(0x03, d, m, a, b, 0u)
#define G3_MAD(d, m, a, b, c) G3_ALU(0x04, d, m, a, b, c)
#define G3_DP3(d, m, a, b) G3_ALU(0x06, d, m, a, b, 0u)
#define G3_DP4(d, m, a, b) G3_ALU(0x07, d, m, a, b, 0u)
#define G3_CMP(d, m, a, b, c) G3_ALU(0x0d, d, m, a, b, c) // a >= 0 ? b : c
#define G3_TEX(d, s, a) (0x15000000u | (d) | (s)), (((a) >> 21 & 7) << 24 | ((a) >> 16 & 31) << 17), 0u
#define G3_KILL(a) (0x18000000u | G3_DU), (((a) >> 21 & 7) << 24 | ((a) >> 16 & 31) << 17), 0u
#define G3_DCL_T0 0x19080c00u, 0u, 0u
#define G3_DCL_S(n) (0x19180000u | (ULONG)(n) << 14), 0u, 0u

#define GEN3_GDI_MAP_I8 0x80u
#define GEN3_GDI_STATE_WORDS 240u // Upper bound of Begin3d plus End3d
#define GEN3_GDI_STATE_RELOCS 4u
#define GEN3_GDI_QUAD_WORDS 13u
#define GEN3_GDI_S6_COPY 0x00000214u
#define GEN3_GDI_S6_OVER 0x00008264u // ONE, INV_SRC_ALPHA
#define GEN3_GDI_S6_FADE 0x000082f4u // ONE, INV_CONST_ALPHA

template<class SINK>
class GEN3_GDI_WRITER : public INTEL_GDI_WRITER<GEN3_GDI_WRITER<SINK>, SINK>
{
    typedef INTEL_GDI_WRITER<GEN3_GDI_WRITER<SINK>, SINK> BASE;
    friend BASE;
    using BASE::out;
    using BASE::Words;

public:
    explicit GEN3_GDI_WRITER(SINK& sink) : BASE(sink) {}

private:
    static const ULONG Side = INTEL_BLT_STRETCH_SIDE, Pitch = 8192;

    bool Room(ULONG rects, ULONG copies) const
    {
        return out.Words() >= GEN3_GDI_STATE_WORDS + rects * GEN3_GDI_QUAD_WORDS + copies * 8 &&
               out.Relocs() >= GEN3_GDI_STATE_RELOCS + 2 * copies;
    }

    bool RoomForOne() const { return out.Words() > GEN3_GDI_QUAD_WORDS; }

    // Everything about a drawing that depends on what becomes of its pixels
    struct PROGRAM
    {
        const ULONG* Shader;
        ULONG Words;
        ULONG Const[4][4];
        ULONG Consts;
        ULONG S5, S6;
        ULONG BlendColor;
    };

    static void Choose(const INTEL_GDI_DRAW& d, PROGRAM& p)
    {
        static const ULONG copy[] = {
            G3_DCL_T0, G3_DCL_S(0), G3_TEX(G3_OC, 0, G3_T(0, 0))
        };
        static const ULONG blend[] = {
            G3_DCL_T0, G3_DCL_S(0),
            G3_TEX(G3_DR(0), 0, G3_T(0, 0)),
            G3_MUL(G3_OC, G3_ALL, G3_R(0, G3_XYZW), G3_C(0, G3_XXXX))
        };
        // Drop pixels whose squared distance from the key is below half a step.
#define G3_KEYED(dot) \
            G3_DCL_T0, G3_DCL_S(0), \
            G3_TEX(G3_DR(0), 0, G3_T(0, 0)), \
            G3_ADD(G3_DR(1), G3_ALL, G3_R(0, G3_XYZW), G3_C(0, G3_NEG)), \
            dot(G3_DR(2), G3_ALL, G3_R(1, G3_XYZW), G3_R(1, G3_XYZW)), \
            G3_ADD(G3_DR(2), G3_ALL, G3_R(2, G3_XYZW), G3_C(1, 0x8888u)), \
            G3_KILL(G3_R(2, 0)), \
            G3_MOV(G3_OC, G3_ALL, G3_R(0, G3_XYZW))
        static const ULONG rgb[] = { G3_KEYED(G3_DP3) };
        static const ULONG argb[] = { G3_KEYED(G3_DP4) };
#undef G3_KEYED
        // R0 destination, R1 coverage. A temporary holding a gamma table address has
        // the channel value in x and the table row in y.
        static const ULONG gamma[] = {
            G3_DCL_T0, G3_DCL_S(0), G3_DCL_S(1), G3_DCL_S(2),
            G3_TEX(G3_DR(0), 0, G3_T(0, 0)),
            G3_TEX(G3_DR(1), 1, G3_T(0, 0)),
            G3_MAD(G3_DR(2), G3_ALL, G3_R(0, G3_ONLY(0)), G3_C(0, G3_XXXX), G3_C(0, 0x1222u)),
            G3_MAD(G3_DR(3), G3_ALL, G3_R(0, G3_ONLY(1)), G3_C(0, G3_XXXX), G3_C(0, 0x1222u)),
            G3_MAD(G3_DR(4), G3_ALL, G3_R(0, G3_ONLY(2)), G3_C(0, G3_XXXX), G3_C(0, 0x1222u)),
            G3_TEX(G3_DR(5), 2, G3_R(2, 0)),
            G3_TEX(G3_DR(6), 2, G3_R(3, 0)),
            G3_TEX(G3_DR(7), 2, G3_R(4, 0)),
            G3_MOV(G3_DR(8), G3_X, G3_R(5, G3_XYZW)),
            G3_MOV(G3_DR(8), G3_Y, G3_R(6, G3_XYZW)),
            G3_MOV(G3_DR(8), G3_Z, G3_R(7, G3_XYZW)),
            G3_ADD(G3_DR(9), G3_X | G3_Y | G3_Z, G3_C(1, G3_XYZW), G3_R(8, G3_NEG)),
            G3_MAD(G3_DR(9), G3_X | G3_Y | G3_Z, G3_R(9, G3_XYZW), G3_R(1, G3_XYZW), G3_R(8, G3_XYZW)),
            G3_MAD(G3_DR(10), G3_ALL, G3_R(9, G3_ONLY(0)), G3_C(0, G3_XXXX), G3_C(0, 0x3222u)),
            G3_MAD(G3_DR(11), G3_ALL, G3_R(9, G3_ONLY(1)), G3_C(0, G3_XXXX), G3_C(0, 0x3222u)),
            G3_MAD(G3_DR(12), G3_ALL, G3_R(9, G3_ONLY(2)), G3_C(0, G3_XXXX), G3_C(0, 0x3222u)),
            G3_TEX(G3_DR(13), 2, G3_R(10, 0)),
            G3_TEX(G3_DR(14), 2, G3_R(11, 0)),
            G3_TEX(G3_DR(15), 2, G3_R(12, 0)),
            G3_MOV(G3_DR(13), G3_Y, G3_R(14, G3_XYZW)),
            G3_MOV(G3_DR(13), G3_Z, G3_R(15, G3_XYZW)),
            // No coverage keeps the destination, full coverage gives the plain color.
            G3_ADD(G3_DR(2), G3_ALL, G3_C(3, G3_XXXX), G3_R(1, G3_NEG)),
            G3_CMP(G3_DR(3), G3_ALL, G3_R(2, G3_XYZW), G3_R(0, G3_XYZW), G3_R(13, G3_XYZW)),
            G3_ADD(G3_DR(4), G3_ALL, G3_R(1, G3_XYZW), G3_C(3, 0x9999u)),
            G3_CMP(G3_OC, G3_ALL, G3_R(4, G3_XYZW), G3_C(2, G3_XYZW), G3_R(3, G3_XYZW))
        };
        static const ULONG plain[] = {
            G3_DCL_T0, G3_DCL_S(0), G3_DCL_S(1),
            G3_TEX(G3_DR(0), 0, G3_T(0, 0)),
            G3_TEX(G3_DR(1), 1, G3_T(0, 0)),
            G3_ADD(G3_DR(2), G3_ALL, G3_C(0, G3_XYZW), G3_R(0, G3_NEG)),
            G3_CMP(G3_DR(3), G3_ALL, G3_R(2, G3_XYZW), G3_R(1, G3_XXXX), G3_R(1, G3_YYYY)),
            G3_MAD(G3_OC, G3_ALL, G3_R(2, G3_XYZW), G3_R(3, G3_XYZW), G3_R(0, G3_XYZW))
        };
#define G3_USE(shader) do { p.Shader = shader; p.Words = sizeof(shader) / sizeof(shader[0]); } while (0)
        p.S6 = GEN3_GDI_S6_COPY;
        switch (d.Shader)
        {
            case INTEL_GDI_BLEND:
                G3_USE(blend);
                p.Consts = 1;
                p.Const[0][0] = Gen3Ratio(d.Alpha, 255);
                p.S6 = d.PixelAlpha ? GEN3_GDI_S6_OVER : GEN3_GDI_S6_FADE;
                p.BlendColor = d.Alpha << 24;
                break;
            case INTEL_GDI_KEY:
            case INTEL_GDI_KEY_ALPHA:
                if (d.Shader == INTEL_GDI_KEY) G3_USE(rgb);
                else G3_USE(argb);
                p.Consts = 2;
                Color(d.Color, p.Const[0]);
                p.Const[1][0] = Gen3Ratio(1, 130050); // (1 / 255)^2 / 2
                break;
            case INTEL_GDI_TEXT:
                G3_USE(gamma);
                p.S5 = 0x80000000u; // Destination alpha stays
                p.Consts = 4;
                p.Const[0][0] = 0x437f0000;                 // 255
                p.Const[0][1] = 0x3f000000;                 // 0.5
                p.Const[0][2] = Gen3Ratio(2 * d.Gamma + 1, 2);
                p.Const[0][3] = 0x43804000;                 // 256.5: rounded, second table
                Color(d.Color, p.Const[1]);
                Color(d.Color2, p.Const[2]);
                p.Const[3][0] = 0x3b000000;                 // 1 / 512
                p.Const[3][1] = 0x3f7f8000;                 // 511 / 512
                break;
            case INTEL_GDI_TEXT_PLAIN:
                G3_USE(plain);
                p.S5 = 0x80000000u;
                p.Consts = 1;
                Color(d.Color, p.Const[0]);
                break;
            default:
                G3_USE(copy);
        }
#undef G3_USE
    }

    void Begin3d(UINT dstIndex, const INTEL_GDI_SURFACE& dst, const INTEL_GDI_DRAW& d)
    {
        PROGRAM p = {};
        Choose(d, p);
        // The state of Gen3StretchState, with the maps, shader and blending of d.
        static const ULONG fixed[] = {
            GEN3_MI_FLUSH | 1u, 0x66014140, 0x7d990000, 0, 0x7d9a0000, 0, 0x7d980000, 0, 0x76fac688,
            0x6700a770, 0x7c880002, 0x7d070000, 0, 0x6d830000, 0x7d970000, 0, 0x6b800000,
            0x68000002, 0x7d830000, 0, 0x7c800002
        };
        Words(fixed, sizeof(fixed) / sizeof(fixed[0]));
        out.Word(0x7d8e0001);
        out.Word(0x03000000u | dst.Pitch);
        out.Address(dstIndex, 0, true);
        const ULONG target[] = {
            0x7d850000, 0x10880300,
            0x7d800003, 0x40000000, 0, (dst.Height - 1) << 16 | (dst.Width - 1), 0,
            0x7d880000, p.BlendColor,
            0x7d0407e5, 0x04040000, 0xfffffff0, 0, 0x009020c0, p.S5, p.S6
        };
        Words(target, sizeof(target) / sizeof(target[0]));
        const ULONG mask = (1u << d.Maps) - 1;
        out.Word(0x7d000000u | 3 * d.Maps);
        out.Word(mask);
        for (ULONG i = 0; i < d.Maps; ++i)
        {
            const INTEL_GDI_MAP& m = d.Map[i];
            out.Address(m.Index, m.Offset, false);
            out.Word((m.Height - 1) << 21 | (m.Width - 1) << 10 | (m.Bytes ? GEN3_GDI_MAP_I8 : INTEL_MAP_ARGB8888));
            out.Word((m.Pitch / 4 - 1) << 21);
        }
        out.Word(0x7d010000u | 3 * d.Maps);
        out.Word(mask);
        for (ULONG i = 0; i < d.Maps; ++i)
        {
            out.Word(0);                 // Nearest
            out.Word(0x2400u | i << 1);  // Clamped, addressed in texels
            out.Word(0);
        }
        if (p.Consts)
        {
            out.Word(0x7d060000u | 4 * p.Consts);
            out.Word((1u << p.Consts) - 1);
            for (ULONG i = 0; i < p.Consts; ++i) Words(p.Const[i], 4);
        }
        out.Word(0x7d050000u | (p.Words - 1));
        Words(p.Shader, p.Words);
    }

    void Draw3d(const RECT& r, const INTEL_GDI_DRAW& d)
    {
        const LONG left = r.left - d.To.left, top = r.top - d.To.top;
        const LONG right = r.right - d.To.left, bottom = r.bottom - d.To.top;
        if (d.Shader == INTEL_GDI_TEXT || d.Shader == INTEL_GDI_TEXT_PLAIN)
        {
            Quad(r, Gen3Ratio(left, 1), Gen3Ratio(top, 1), Gen3Ratio(right, 1), Gen3Ratio(bottom, 1));
            return;
        }
        const LONG w = (LONG)d.Map[0].Width, h = (LONG)d.Map[0].Height;
        const LONG tw = d.To.right - d.To.left, th = d.To.bottom - d.To.top;
        Quad(r, Texel(left, w, tw), Texel(top, h, th), Texel(right, w, tw), Texel(bottom, h, th));
    }

    void End3d() { out.Word(GEN3_MI_FLUSH); }

    // Coordinates are IEEE bits.
    void Quad(const RECT& r, ULONG u0, ULONG v0, ULONG u1, ULONG v1)
    {
        const ULONG x0 = Gen3Ratio(r.left, 1), x1 = Gen3Ratio(r.right, 1);
        const ULONG y0 = Gen3Ratio(r.top, 1), y1 = Gen3Ratio(r.bottom, 1);
        const ULONG words[GEN3_GDI_QUAD_WORDS] = {
            0x7f1c000b, x1, y1, u1, v1, x0, y1, u0, v1, x0, y0, u0, v0
        };
        Words(words, GEN3_GDI_QUAD_WORDS);
    }

    // at * from / to texels. A sample that falls exactly on a texel edge belongs to
    // the next texel. Samples are multiples of common / (2 * to), so half of that
    // moves them clear of the edge and none of the others across one.
    static ULONG Texel(LONG at, LONG from, LONG to)
    {
        ULONG common = (ULONG)from, rest = 2 * (ULONG)to;
        while (rest) { const ULONG t = common % rest; common = rest; rest = t; }
        ULONGLONG num = ((ULONGLONG)(ULONG)at * (ULONG)from << 2) + common;
        ULONGLONG den = (ULONGLONG)(ULONG)to << 2;
        while (num >> 32) { num >>= 1; den >>= 1; }
        return Gen3Ratio((ULONG)num, (ULONG)den);
    }

    static void Color(ULONG argb, ULONG* c)
    {
        c[0] = Gen3Ratio(argb >> 16 & 255, 255);
        c[1] = Gen3Ratio(argb >> 8 & 255, 255);
        c[2] = Gen3Ratio(argb & 255, 255);
        c[3] = Gen3Ratio(argb >> 24, 255);
    }
};
