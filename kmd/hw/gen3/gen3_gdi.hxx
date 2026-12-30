// MS-PL. GDI hardware acceleration (DxgkDdiRenderKm) as Gen 3 command streams.
// Fills and copies use the blitter with any raster op. Stretches, blends, color
// keys and text are drawn as textured rectangles. Integer arithmetic only.
// The includer supplies d3dkmddi.h, so tests/gdi-test.cpp can run this on the host.
#pragma once
#include "gen3_blt.hxx"

struct GEN3_GDI_SURFACE
{
    ULONG Width, Height, Pitch, Size, BitsPerPixel;
    ULONG Identity;    // Equal for list entries that name the same memory
    bool CallerPitch;  // CPU-visible staging memory, laid out by each command
};

enum GEN3_GDI_RESULT { GEN3_GDI_DONE, GEN3_GDI_FULL, GEN3_GDI_BAD };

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

struct GEN3_GDI_MAP
{
    UINT Index;
    ULONG Offset, Width, Height, Pitch, Format;
};

struct GEN3_GDI_DRAW
{
    GEN3_GDI_MAP Map[3];
    ULONG Maps;
    const ULONG* Shader;
    ULONG ShaderWords;
    ULONG Const[4][4];
    ULONG Consts;
    ULONG S5, S6;
    ULONG BlendColor;
};

// SINK supplies Words() and Relocs() (space left), Word(), Address() and Surface().
template<class SINK>
class GEN3_GDI_WRITER
{
public:
    explicit GEN3_GDI_WRITER(SINK& sink) : out(sink) {}

    // Encodes a command from subrectangle Progress on. FULL keeps what was written
    // and leaves Progress at the first rectangle still to do.
    GEN3_GDI_RESULT Command(const DXGK_RENDERKM_COMMAND& c, ULONG& progress)
    {
        switch (c.OpCode)
        {
            case DXGK_GDIOP_BITBLT: return BitBlt(c.Command.BitBlt, progress);
            case DXGK_GDIOP_COLORFILL: return ColorFill(c.Command.ColorFill, progress);
            case DXGK_GDIOP_ALPHABLEND: return AlphaBlend(c.Command.AlphaBlend, progress);
            case DXGK_GDIOP_STRETCHBLT: return StretchBlt(c.Command.StretchBlt, progress);
            case DXGK_GDIOP_TRANSPARENTBLT: return TransparentBlt(c.Command.TransparentBlt, progress);
            case DXGK_GDIOP_CLEARTYPEBLEND: return ClearTypeBlend(c.Command.ClearTypeBlend, progress);
            case DXGK_GDIOP_ESCAPE: return GEN3_GDI_DONE;
            default: return GEN3_GDI_BAD;
        }
    }

private:
    SINK& out;

    void Words(const ULONG* w, ULONG n)
    {
        for (ULONG i = 0; i < n; ++i) out.Word(w[i]);
    }

    static LONG Min(LONG a, LONG b) { return a < b ? a : b; }
    static LONG Max(LONG a, LONG b) { return a > b ? a : b; }

    static bool Clip(const RECT& r, const RECT& bound, const GEN3_GDI_SURFACE& s, RECT& c)
    {
        c.left = Max(Max(r.left, bound.left), 0);
        c.top = Max(Max(r.top, bound.top), 0);
        c.right = Min(Min(r.right, bound.right), (LONG)s.Width);
        c.bottom = Min(Min(r.bottom, bound.bottom), (LONG)s.Height);
        return c.left < c.right && c.top < c.bottom;
    }

    // Where a rectangle starts: a byte offset into the allocation plus coordinates.
    struct Place
    {
        ULONG Offset;
        LONG X, Y;
    };

    // Windows packs staging memory. A rectangle may begin beyond the end of a row and
    // far down, so only its linear address counts. False if it leaves the allocation.
    static bool Locate(const GEN3_GDI_SURFACE& s, ULONG pitch, LONG left, LONG top, LONG w, LONG h, Place& p)
    {
        p.Offset = 0;
        p.X = left;
        p.Y = top;
        if (!s.CallerPitch) return Inside(s, pitch, left, top, left + w, top + h);
        const ULONG cpp = s.BitsPerPixel / 8;
        if (left < 0 || top < 0 || w <= 0 || h <= 0 || w > 0x7fff || h > 0x7fff || !pitch || pitch > 0x7fff ||
            (pitch & 3))
            return false;
        const ULONGLONG start = (ULONGLONG)(ULONG)top * pitch + (ULONGLONG)(ULONG)left * cpp;
        const ULONG extra = (ULONG)start & 3;
        if (extra + (ULONG)w * cpp > pitch ||
            start + (ULONGLONG)(ULONG)(h - 1) * pitch + (ULONG)w * cpp > s.Size)
            return false;
        p.Offset = (ULONG)start - extra;
        p.X = extra / cpp;
        p.Y = 0;
        return true;
    }

    // Rows of width pixels from (left, top) stay inside the allocation.
    static bool Inside(const GEN3_GDI_SURFACE& s, ULONG pitch, LONG left, LONG top, LONG right, LONG bottom)
    {
        const ULONG cpp = s.BitsPerPixel / 8;
        if (left < 0 || top < 0 || left >= right || top >= bottom || right > 0x7fff || bottom > 0x7fff ||
            !pitch || pitch > 0x7fff || (pitch & 3) || (ULONG)right * cpp > pitch)
            return false;
        const ULONG last = (ULONG)(bottom - 1) * pitch; // Below 2^30
        return last + (ULONG)right * cpp <= s.Size;
    }

    static bool Target(const GEN3_GDI_SURFACE& s)
    {
        return s.Width && s.Height && s.Width <= 0x7fff && s.Height <= 0x7fff &&
               (s.BitsPerPixel == 8 || s.BitsPerPixel == 16 || s.BitsPerPixel == 32) &&
               Inside(s, s.Pitch, 0, 0, (LONG)s.Width, (LONG)s.Height);
    }

    static bool Target3d(const GEN3_GDI_SURFACE& s)
    {
        return Target(s) && s.BitsPerPixel == 32 && s.Width <= INTEL_BLT_STRETCH_SIDE &&
               s.Height <= INTEL_BLT_STRETCH_SIDE && s.Pitch <= 8192;
    }

    static ULONG Br13(const GEN3_GDI_SURFACE& s, ULONG rop, ULONG pitch)
    {
        return (s.BitsPerPixel == 32 ? 3u << 24 : s.BitsPerPixel == 16 ? 1u << 24 : 0) | (rop & 0xff) << 16 | pitch;
    }

    static ULONG WriteMask(const GEN3_GDI_SURFACE& s) { return s.BitsPerPixel == 32 ? 0x00300000u : 0; }

    void CopyRect(UINT dstIndex, const GEN3_GDI_SURFACE& dst, ULONG dstPitch, const Place& to, ULONG rop,
                  LONG w, LONG h, UINT srcIndex, ULONG srcPitch, const Place& from)
    {
        out.Word(0x54c00006u | WriteMask(dst));
        out.Word(Br13(dst, rop, dstPitch));
        out.Word((ULONG)to.Y << 16 | (ULONG)to.X);
        out.Word((ULONG)(to.Y + h) << 16 | (ULONG)(to.X + w));
        out.Address(dstIndex, to.Offset, true);
        out.Word((ULONG)from.Y << 16 | (ULONG)from.X);
        out.Word(srcPitch);
        out.Address(srcIndex, from.Offset, false);
    }

    GEN3_GDI_RESULT ColorFill(const DXGK_GDIARG_COLORFILL& a, ULONG& progress)
    {
        static const UCHAR rops[] = { 0, 0xf0, 0x5a, 0xa5, 0x55, 0xa0, 0xfa };
        GEN3_GDI_SURFACE dst;
        if (!out.Surface(a.DstAllocationIndex, dst) || !Target(dst) || !a.Rop || a.Rop > DXGK_GDIROPCF_ROP3)
            return GEN3_GDI_BAD;
        const ULONG rop = a.Rop == DXGK_GDIROPCF_ROP3 ? a.Rop3 : rops[a.Rop];
        for (; progress < a.NumSubRects; ++progress)
        {
            RECT r;
            if (!Clip(a.pSubRects[progress], a.DstRect, dst, r)) continue;
            if (out.Words() < 6 || !out.Relocs()) return GEN3_GDI_FULL;
            out.Word(0x54000004u | WriteMask(dst));
            out.Word(Br13(dst, rop, dst.Pitch));
            out.Word((ULONG)r.top << 16 | (ULONG)r.left);
            out.Word((ULONG)r.bottom << 16 | (ULONG)r.right);
            out.Address(a.DstAllocationIndex, 0, true);
            out.Word(a.Color);
        }
        return GEN3_GDI_DONE;
    }

    // Position of a rectangle when copying within one surface: those ahead of the
    // direction of movement first, so no source is overwritten before it is read.
    // The blitter picks its own direction inside a rectangle.
    static LONGLONG Rank(const RECT& r, LONG dx, LONG dy)
    {
        const LONGLONG y = dy > 0 ? -(LONGLONG)r.top : r.top;
        const LONGLONG x = dx > 0 ? -(LONGLONG)r.left : r.left;
        return y * 0x100000000ll + x;
    }

    static bool Next(const RECT* rects, ULONG n, LONG dx, LONG dy, bool first, LONGLONG& rank, ULONG& index)
    {
        bool found = false;
        LONGLONG best = 0;
        for (ULONG i = 0; i < n; ++i)
        {
            const LONGLONG k = Rank(rects[i], dx, dy);
            if ((!first && k <= rank) || (found && k >= best)) continue;
            best = k;
            index = i;
            found = true;
        }
        rank = best;
        return found;
    }

    GEN3_GDI_RESULT BitBlt(const DXGK_GDIARG_BITBLT& a, ULONG& progress)
    {
        static const UCHAR rops[] = { 0, 0xcc, 0x66, 0x88, 0xee };
        GEN3_GDI_SURFACE dst, src;
        if (!out.Surface(a.DstAllocationIndex, dst) || !out.Surface(a.SrcAllocationIndex, src) ||
            !a.Rop || a.Rop > DXGK_GDIROP_ROP3 || dst.BitsPerPixel != src.BitsPerPixel)
            return GEN3_GDI_BAD;
        const ULONG rop = a.Rop == DXGK_GDIROP_ROP3 ? a.Rop3 : rops[a.Rop];
        const ULONG srcPitch = src.CallerPitch && a.SrcPitch ? a.SrcPitch : src.Pitch;
        const ULONG dstPitch = dst.CallerPitch && a.DstPitch ? a.DstPitch : dst.Pitch;
        if (dst.CallerPitch)
        {
            // The layout belongs to this command. Every rectangle is checked below.
            dst.Width = dst.Height = 0x7fffffff;
        }
        else if (!Target(dst)) return GEN3_GDI_BAD;
        const LONG dx = a.DstRect.left - a.SrcRect.left, dy = a.DstRect.top - a.SrcRect.top;
        const bool ordered = src.Identity == dst.Identity && a.NumSubRects > 1;
        LONGLONG rank = 0;
        ULONG index = 0;
        if (ordered)
        {
            for (ULONG i = 0; i < progress; ++i)
                if (!Next(a.pSubRects, a.NumSubRects, dx, dy, !i, rank, index)) return GEN3_GDI_DONE;
        }
        for (; progress < a.NumSubRects; ++progress)
        {
            if (!ordered) index = progress;
            else if (!Next(a.pSubRects, a.NumSubRects, dx, dy, !progress, rank, index)) break;
            RECT r;
            if (!Clip(a.pSubRects[index], a.DstRect, dst, r)) continue;
            const LONG w = r.right - r.left, h = r.bottom - r.top;
            Place to, from;
            if (!Locate(src, srcPitch, r.left - dx, r.top - dy, w, h, from) ||
                !Locate(dst, dstPitch, r.left, r.top, w, h, to))
                return GEN3_GDI_BAD;
            if (out.Words() < 8 || out.Relocs() < 2) return GEN3_GDI_FULL;
            CopyRect(a.DstAllocationIndex, dst, dstPitch, to, rop, w, h, a.SrcAllocationIndex, srcPitch, from);
        }
        return GEN3_GDI_DONE;
    }

    void Begin3d(UINT dstIndex, const GEN3_GDI_SURFACE& dst, const GEN3_GDI_DRAW& d)
    {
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
            0x7d880000, d.BlendColor,
            0x7d0407e5, 0x04040000, 0xfffffff0, 0, 0x009020c0, d.S5, d.S6
        };
        Words(target, sizeof(target) / sizeof(target[0]));
        const ULONG mask = (1u << d.Maps) - 1;
        out.Word(0x7d000000u | 3 * d.Maps);
        out.Word(mask);
        for (ULONG i = 0; i < d.Maps; ++i)
        {
            const GEN3_GDI_MAP& m = d.Map[i];
            out.Address(m.Index, m.Offset, false);
            out.Word((m.Height - 1) << 21 | (m.Width - 1) << 10 | m.Format);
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
        if (d.Consts)
        {
            out.Word(0x7d060000u | 4 * d.Consts);
            out.Word((1u << d.Consts) - 1);
            for (ULONG i = 0; i < d.Consts; ++i) Words(d.Const[i], 4);
        }
        out.Word(0x7d050000u | (d.ShaderWords - 1));
        Words(d.Shader, d.ShaderWords);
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

    // One source drawn over subrectangles, nearest sampling at any scale.
    GEN3_GDI_RESULT Textured(const RECT& from, const RECT& to, UINT srcIndex, ULONG callerPitch, ULONG format,
                             UINT dstIndex, UINT count, const RECT* rects, GEN3_GDI_DRAW& d, ULONG& progress)
    {
        GEN3_GDI_SURFACE dst, src;
        const LONG side = INTEL_BLT_STRETCH_SIDE;
        if (!out.Surface(dstIndex, dst) || !out.Surface(srcIndex, src) || !Target3d(dst) ||
            src.BitsPerPixel != 32 || src.Identity == dst.Identity)
            return GEN3_GDI_BAD;
        const ULONG pitch = src.CallerPitch && callerPitch ? callerPitch : src.Pitch;
        const LONG w = from.right - from.left, h = from.bottom - from.top;
        const LONG tw = to.right - to.left, th = to.bottom - to.top;
        Place at;
        if (!Locate(src, pitch, from.left, from.top, w, h, at) || pitch > 8192 ||
            w > side || h > side || tw <= 0 || th <= 0 || tw > 0xffffff || th > 0xffffff)
            return GEN3_GDI_BAD;
        d.Maps = 1;
        d.Map[0].Index = srcIndex;
        d.Map[0].Offset = at.Offset + (ULONG)at.Y * pitch + (ULONG)at.X * 4;
        d.Map[0].Width = w;
        d.Map[0].Height = h;
        d.Map[0].Pitch = pitch;
        d.Map[0].Format = format;

        bool open = false;
        for (; progress < count; ++progress)
        {
            RECT r;
            if (!Clip(rects[progress], to, dst, r)) continue;
            if (!open)
            {
                if (out.Words() < GEN3_GDI_STATE_WORDS + GEN3_GDI_QUAD_WORDS || out.Relocs() < GEN3_GDI_STATE_RELOCS)
                    return GEN3_GDI_FULL;
                Begin3d(dstIndex, dst, d);
                open = true;
            }
            else if (out.Words() < GEN3_GDI_QUAD_WORDS + 1) break;
            Quad(r, Texel(r.left - to.left, w, tw), Texel(r.top - to.top, h, th),
                 Texel(r.right - to.left, w, tw), Texel(r.bottom - to.top, h, th));
        }
        if (open) End3d();
        return progress < count ? GEN3_GDI_FULL : GEN3_GDI_DONE;
    }

    GEN3_GDI_RESULT StretchBlt(const DXGK_GDIARG_STRETCHBLT& a, ULONG& progress)
    {
        static const ULONG shader[] = {
            G3_DCL_T0, G3_DCL_S(0), G3_TEX(G3_OC, 0, G3_T(0, 0))
        };
        if (a.MirrorX || a.MirrorY) return GEN3_GDI_BAD; // Not offered in the caps
        GEN3_GDI_DRAW d = {};
        d.Shader = shader;
        d.ShaderWords = sizeof(shader) / sizeof(shader[0]);
        d.S6 = GEN3_GDI_S6_COPY;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, INTEL_MAP_ARGB8888,
                        a.DstAllocationIndex, a.NumSubRects, a.pSubRects, d, progress);
    }

    GEN3_GDI_RESULT AlphaBlend(const DXGK_GDIARG_ALPHABLEND& a, ULONG& progress)
    {
        static const ULONG shader[] = {
            G3_DCL_T0, G3_DCL_S(0),
            G3_TEX(G3_DR(0), 0, G3_T(0, 0)),
            G3_MUL(G3_OC, G3_ALL, G3_R(0, G3_XYZW), G3_C(0, G3_XXXX))
        };
        GEN3_GDI_DRAW d = {};
        d.Shader = shader;
        d.ShaderWords = sizeof(shader) / sizeof(shader[0]);
        d.Consts = 1;
        d.Const[0][0] = Gen3Ratio(a.SourceConstantAlpha, 255);
        // Colors are premultiplied. Without per-pixel alpha the constant fades all four
        // channels, so clear glass stays clear. An opaque source would turn it black.
        d.S6 = a.SourceHasAlpha ? GEN3_GDI_S6_OVER : GEN3_GDI_S6_FADE;
        d.BlendColor = (ULONG)a.SourceConstantAlpha << 24;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch,
                        INTEL_MAP_ARGB8888, a.DstAllocationIndex, a.NumSubRects, a.pSubRects, d,
                        progress);
    }

    GEN3_GDI_RESULT TransparentBlt(const DXGK_GDIARG_TRANSPARENTBLT& a, ULONG& progress)
    {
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
        GEN3_GDI_DRAW d = {};
        d.Shader = a.Flags.HonorAlpha ? argb : rgb;
        d.ShaderWords = sizeof(rgb) / sizeof(rgb[0]);
        d.Consts = 2;
        Color(a.Color, d.Const[0]);
        d.Const[1][0] = Gen3Ratio(1, 130050); // (1 / 255)^2 / 2
        d.S6 = GEN3_GDI_S6_COPY;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, INTEL_MAP_ARGB8888,
                        a.DstAllocationIndex, a.NumSubRects, a.pSubRects, d, progress);
    }

    // Text needs the old destination in the shader. The blitter copies the affected
    // area to the start of the temporary surface first.
    GEN3_GDI_RESULT ClearTypeBlend(const DXGK_GDIARG_CLEARTYPEBLEND& a, ULONG& progress)
    {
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
        GEN3_GDI_SURFACE dst, tmp, alpha, table;
        const bool corrected = a.Gamma != D3DKM_INVALID_GAMMA_INDEX;
        if (!out.Surface(a.DstAllocationIndex, dst) || !out.Surface(a.TmpSurfAllocationIndex, tmp) ||
            !out.Surface(a.AlphaSurfAllocationIndex, alpha) || !Target3d(dst) || !Target3d(tmp) ||
            alpha.BitsPerPixel != 32 || tmp.Identity == dst.Identity || alpha.Identity == dst.Identity)
            return GEN3_GDI_BAD;
        const ULONG alphaPitch = alpha.CallerPitch && a.AlphaSurfPitch ? a.AlphaSurfPitch : alpha.Pitch;
        if (alphaPitch > 8192) return GEN3_GDI_BAD;

        GEN3_GDI_DRAW d = {};
        d.S5 = 0x80000000u; // Destination alpha stays
        d.S6 = GEN3_GDI_S6_COPY;
        if (corrected)
        {
            if (a.Gamma > 15 || !out.Surface(a.GammaSurfAllocationIndex, table) || table.BitsPerPixel != 8 ||
                table.Width < 512 || table.Height < 16 || !Target(table) || table.Pitch > 8192)
                return GEN3_GDI_BAD;
            d.Shader = gamma;
            d.ShaderWords = sizeof(gamma) / sizeof(gamma[0]);
            d.Maps = 3;
            d.Map[2].Index = a.GammaSurfAllocationIndex;
            d.Map[2].Width = 512;
            d.Map[2].Height = 16;
            d.Map[2].Pitch = table.Pitch;
            d.Map[2].Format = GEN3_GDI_MAP_I8;
            d.Consts = 4;
            d.Const[0][0] = 0x437f0000;                 // 255
            d.Const[0][1] = 0x3f000000;                 // 0.5
            d.Const[0][2] = Gen3Ratio(2 * a.Gamma + 1, 2);
            d.Const[0][3] = 0x43804000;                 // 256.5: rounded, second table
            Color(a.Color, d.Const[1]);
            Color(a.Color2, d.Const[2]);
            d.Const[3][0] = 0x3b000000;                 // 1 / 512
            d.Const[3][1] = 0x3f7f8000;                 // 511 / 512
        }
        else
        {
            d.Shader = plain;
            d.ShaderWords = sizeof(plain) / sizeof(plain[0]);
            d.Maps = 2;
            d.Consts = 1;
            Color(a.Color, d.Const[0]);
        }

        while (progress < a.NumSubRects)
        {
            // As many rectangles as the space left and the temporary surface allow.
            ULONG last = progress, visible = 0;
            RECT box = {}, r;
            for (; last < a.NumSubRects; ++last)
            {
                if (!Clip(a.pSubRects[last], a.DstRect, dst, r)) continue;
                RECT grown = r;
                if (visible)
                {
                    grown.left = Min(box.left, r.left);
                    grown.top = Min(box.top, r.top);
                    grown.right = Max(box.right, r.right);
                    grown.bottom = Max(box.bottom, r.bottom);
                }
                if (grown.right - grown.left > (LONG)tmp.Width || grown.bottom - grown.top > (LONG)tmp.Height)
                {
                    if (!visible) return GEN3_GDI_BAD;
                    break;
                }
                const ULONG n = visible + 1;
                if (out.Words() < GEN3_GDI_STATE_WORDS + n * (8 + GEN3_GDI_QUAD_WORDS) ||
                    out.Relocs() < GEN3_GDI_STATE_RELOCS + 2 * n)
                {
                    if (!visible) return GEN3_GDI_FULL;
                    break;
                }
                box = grown;
                visible = n;
            }
            if (!visible) { progress = last; break; }
            const LONG ax = box.left + a.DstToAlphaOffsetX, ay = box.top + a.DstToAlphaOffsetY;
            const LONG w = box.right - box.left, h = box.bottom - box.top;
            Place at;
            if (!Locate(alpha, alphaPitch, ax, ay, w, h, at)) return GEN3_GDI_BAD;
            for (ULONG i = progress; i < last; ++i)
            {
                if (!Clip(a.pSubRects[i], a.DstRect, dst, r)) continue;
                const Place to = { 0, r.left - box.left, r.top - box.top }, from = { 0, r.left, r.top };
                CopyRect(a.TmpSurfAllocationIndex, tmp, tmp.Pitch, to, 0xcc, r.right - r.left, r.bottom - r.top,
                         a.DstAllocationIndex, dst.Pitch, from);
            }
            d.Map[0].Index = a.TmpSurfAllocationIndex;
            d.Map[0].Pitch = tmp.Pitch;
            d.Map[1].Index = a.AlphaSurfAllocationIndex;
            d.Map[1].Offset = at.Offset + (ULONG)at.Y * alphaPitch + (ULONG)at.X * 4;
            d.Map[1].Pitch = alphaPitch;
            d.Map[0].Width = d.Map[1].Width = w;
            d.Map[0].Height = d.Map[1].Height = h;
            d.Map[0].Format = d.Map[1].Format = INTEL_MAP_ARGB8888;
            Begin3d(a.DstAllocationIndex, dst, d);
            for (; progress < last; ++progress)
            {
                if (!Clip(a.pSubRects[progress], a.DstRect, dst, r)) continue;
                Quad(r, Gen3Ratio(r.left - box.left, 1), Gen3Ratio(r.top - box.top, 1),
                     Gen3Ratio(r.right - box.left, 1), Gen3Ratio(r.bottom - box.top, 1));
            }
            End3d();
        }
        return GEN3_GDI_DONE;
    }
};
