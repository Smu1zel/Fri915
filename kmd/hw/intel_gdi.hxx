// MS-PL. GDI hardware acceleration (DxgkDdiRenderKm) for every generation, and the copies of DxgkDdiPresent that
// need the 3D pipeline on Gen 4. Fills and copies use the
// blitter, whose commands have not changed, with any raster op. Stretches, blends, color keys and text
// are textured rectangles. How the chip draws those is up to CHIP, a class on top of this one.
// Integer arithmetic only. The includer supplies d3dkmddi.h, so tests/gdi-test.cpp can run this on the host.
#pragma once
#include "intel_blt.hxx"

struct INTEL_GDI_SURFACE
{
    ULONG Width, Height, Pitch, Size, BitsPerPixel;
    ULONG Identity;    // Equal for list entries that name the same memory
    bool CallerPitch;  // CPU-visible staging memory, laid out by each command
    bool Tiled;        // X tiles, never together with CallerPitch and never on Gen 3
};

enum INTEL_GDI_RESULT { INTEL_GDI_DONE, INTEL_GDI_FULL, INTEL_GDI_BAD };

// What becomes of a pixel. The order is that of the programs in gen4/gen4_gdi_shaders.hxx.
enum INTEL_GDI_SHADER
{
    INTEL_GDI_COPY,       // The nearest texel of map 0
    INTEL_GDI_BLEND,      // The same times Alpha, over the target
    INTEL_GDI_KEY,        // Only where it is not Color
    INTEL_GDI_KEY_ALPHA,  // The same, and alpha counts as well
    INTEL_GDI_TEXT,       // Color over map 0, as much as map 1 says, by way of the gamma table in map 2
    INTEL_GDI_TEXT_PLAIN, // Without gamma: map 1 has one value for brighter and one for darker text
    INTEL_GDI_COPY_TURNED, // Like INTEL_GDI_COPY, but the rows of map 0 become columns. GDI never needs it.
    INTEL_GDI_SHADERS
};

struct INTEL_GDI_MAP
{
    UINT Index;
    ULONG Offset, Width, Height, Pitch;
    bool Bytes;   // One channel of 8 bits instead of four
    ULONG Format; // Zero for 32 bits per pixel, else an INTEL_MAP value. GDI only has the former.
    bool Tiled;   // X tiles. Offset is then that of a tile, because the chip accepts no other address, and
    ULONG X, Y;   // the picture starts at this pixel of it. Otherwise both are zero.
};

struct INTEL_GDI_DRAW
{
    INTEL_GDI_SHADER Shader;
    INTEL_GDI_MAP Map[3];
    ULONG Maps;
    RECT To;             // Map 0 fills this. Only text is never scaled.
    ULONG Color, Color2; // Color2: of text where the coverage is full
    ULONG Gamma;         // Row of the table
    ULONG Alpha;         // 0 to 255
    bool PixelAlpha;     // Blend with the alpha of the source. Otherwise Alpha fades all four channels.
    ULONG TargetFormat;  // Like INTEL_GDI_MAP::Format
    ULONG Turn;          // Quarter turns of the picture, counterclockwise
};

// A copy for DxgkDdiPresent that the blitter cannot do, because it scales, turns, or converts the picture.
struct INTEL_GDI_PRESENT
{
    UINT Dst, Src;              // In the allocation list
    ULONG DstFormat, SrcFormat; // Like INTEL_GDI_MAP::Format
    RECT From, To;              // Both in the coordinates of their surface
    ULONG Turn;                 // Quarter turns of the picture, counterclockwise
    const RECT* Rects;          // Only these parts of To are drawn.
    UINT Count;
    ULONG RectTurn;             // Quarter turns that lead from the coordinates of Rects to those of the target
};

// SINK supplies Words() and Relocs() (space left), Word(), Address() and Surface().
// CHIP supplies the limits Side and Pitch, and these. Copies are blits that go before the drawing.
//   bool Room(ULONG rects, ULONG copies)   Is there space for a new drawing?
//   bool RoomForOne()                      For another rectangle in the open one?
//   void Begin3d(UINT dstIndex, const INTEL_GDI_SURFACE& dst, const INTEL_GDI_DRAW& d)
//   void Draw3d(const RECT& r, const INTEL_GDI_DRAW& d)
//   void End3d()
template<class CHIP, class SINK>
class INTEL_GDI_WRITER
{
public:
    // Encodes a command from subrectangle Progress on. FULL keeps what was written
    // and leaves Progress at the first rectangle still to do.
    INTEL_GDI_RESULT Command(const DXGK_RENDERKM_COMMAND& c, ULONG& progress)
    {
        switch (c.OpCode)
        {
            case DXGK_GDIOP_BITBLT: return BitBlt(c.Command.BitBlt, progress);
            case DXGK_GDIOP_COLORFILL: return ColorFill(c.Command.ColorFill, progress);
            case DXGK_GDIOP_ALPHABLEND: return AlphaBlend(c.Command.AlphaBlend, progress);
            case DXGK_GDIOP_STRETCHBLT: return StretchBlt(c.Command.StretchBlt, progress);
            case DXGK_GDIOP_TRANSPARENTBLT: return TransparentBlt(c.Command.TransparentBlt, progress);
            case DXGK_GDIOP_CLEARTYPEBLEND: return ClearTypeBlend(c.Command.ClearTypeBlend, progress);
            case DXGK_GDIOP_ESCAPE: return INTEL_GDI_DONE;
            default: return INTEL_GDI_BAD;
        }
    }

    // Draws the rectangles of a present from Progress on. The results are those of Command.
    INTEL_GDI_RESULT Present(const INTEL_GDI_PRESENT& p, ULONG& progress)
    {
        INTEL_GDI_SURFACE dst, src;
        const LONG side = (LONG)CHIP::Side;
        if (!out.Surface(p.Dst, dst) || !out.Surface(p.Src, src) || !Target(dst) || !Target(src) ||
            dst.BitsPerPixel != (p.DstFormat ? 16u : 32u) || src.BitsPerPixel != (p.SrcFormat ? 16u : 32u) ||
            dst.Width > CHIP::Side || dst.Height > CHIP::Side || !Pitch3d(dst, dst.Pitch) || !Pitch3d(src, src.Pitch) ||
            src.Identity == dst.Identity || p.Turn > 3 || p.RectTurn > 3)
            return INTEL_GDI_BAD;
        if (!p.Count) return INTEL_GDI_DONE;
        const LONG w = p.From.right - p.From.left, h = p.From.bottom - p.From.top;
        const LONG tw = p.To.right - p.To.left, th = p.To.bottom - p.To.top;
        // Inside alone would also accept the unused bytes at the end of a row.
        if (!Inside(src, src.Pitch, p.From.left, p.From.top, p.From.right, p.From.bottom) || (ULONG)p.From.right > src.Width ||
            (ULONG)p.From.bottom > src.Height || w > side || h > side || tw > 0xffffff || th > 0xffffff)
            return INTEL_GDI_BAD;
        if (tw <= 0 || th <= 0) return INTEL_GDI_DONE; // Nothing of the target is covered.
        INTEL_GDI_DRAW d = {};
        d.Shader = (p.Turn & 1) ? INTEL_GDI_COPY_TURNED : INTEL_GDI_COPY;
        d.Maps = 1;
        d.Map[0].Index = p.Src;
        d.Map[0].Width = w;
        d.Map[0].Height = h;
        d.Map[0].Format = p.SrcFormat;
        const Place at = { 0, p.From.left, p.From.top };
        if (!StartMap(d.Map[0], src, src.Pitch, at)) return INTEL_GDI_BAD;
        d.To = p.To;
        d.TargetFormat = p.DstFormat;
        d.Turn = p.Turn;
        return Rectangles(p.Dst, dst, p.Count, p.Rects, p.RectTurn, d, progress);
    }

protected:
    SINK& out;

    explicit INTEL_GDI_WRITER(SINK& sink) : out(sink) {}
    CHIP& Chip() { return *static_cast<CHIP*>(this); }

    void Words(const ULONG* w, ULONG n)
    {
        for (ULONG i = 0; i < n; ++i) out.Word(w[i]);
    }

private:
    static LONG Min(LONG a, LONG b) { return a < b ? a : b; }
    static LONG Max(LONG a, LONG b) { return a > b ? a : b; }

    static bool Clip(const RECT& r, const RECT& bound, const INTEL_GDI_SURFACE& s, RECT& c)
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
    static bool Locate(const INTEL_GDI_SURFACE& s, ULONG pitch, LONG left, LONG top, LONG w, LONG h, Place& p)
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
    static bool Inside(const INTEL_GDI_SURFACE& s, ULONG pitch, LONG left, LONG top, LONG right, LONG bottom)
    {
        const ULONG cpp = s.BitsPerPixel / 8;
        if (s.Tiled)
            return left >= 0 && top >= 0 && left < right && top < bottom &&
                   IntelTilesValid((ULONG)right, (ULONG)bottom, cpp, pitch, s.Size);
        if (left < 0 || top < 0 || left >= right || top >= bottom || right > 0x7fff || bottom > 0x7fff ||
            !pitch || pitch > 0x7fff || (pitch & 3) || (ULONG)right * cpp > pitch)
            return false;
        const ULONG last = (ULONG)(bottom - 1) * pitch; // Below 2^30
        return last + (ULONG)right * cpp <= s.Size;
    }

    static bool Target(const INTEL_GDI_SURFACE& s)
    {
        return s.Width && s.Height && s.Width <= 0x7fff && s.Height <= 0x7fff &&
               (s.BitsPerPixel == 8 || s.BitsPerPixel == 16 || s.BitsPerPixel == 32) &&
               Inside(s, s.Pitch, 0, 0, (LONG)s.Width, (LONG)s.Height);
    }

    // CHIP::Pitch is for linear surfaces. Inside has checked the pitch of tiles.
    static bool Pitch3d(const INTEL_GDI_SURFACE& s, ULONG pitch) { return s.Tiled || pitch <= CHIP::Pitch; }

    static bool Target3d(const INTEL_GDI_SURFACE& s)
    {
        return Target(s) && s.BitsPerPixel == 32 && s.Width <= CHIP::Side && s.Height <= CHIP::Side && Pitch3d(s, s.Pitch);
    }

    // Tells the chip where the picture of a map starts. Width and Height have to be known already. The address of a linear
    // surface can lead to any pixel. In one with tiles it only leads to a tile, and the program for the pixels has to add the
    // rest. False if the map would then be larger than a texture.
    static bool StartMap(INTEL_GDI_MAP& m, const INTEL_GDI_SURFACE& s, ULONG pitch, const Place& at)
    {
        const ULONG cpp = s.BitsPerPixel / 8;
        m.Pitch = pitch;
        m.Tiled = s.Tiled;
        m.X = m.Y = 0;
        m.Offset = at.Offset + (ULONG)at.Y * pitch + (ULONG)at.X * cpp;
        if (!s.Tiled) return true;
        const ULONG across = INTEL_TILE_BYTES / cpp;
        m.X = (ULONG)at.X % across;
        m.Y = (ULONG)at.Y % INTEL_TILE_ROWS;
        m.Offset = ((ULONG)at.Y - m.Y) * pitch + (ULONG)at.X / across * INTEL_TILE_SIZE;
        return m.X + m.Width <= CHIP::Side && m.Y + m.Height <= CHIP::Side;
    }

    // The pitch of a surface as the blitter wants it: with tiles in DWORDs
    static ULONG BltPitch(const INTEL_GDI_SURFACE& s, ULONG pitch) { return s.Tiled ? pitch / 4 : pitch; }

    static ULONG Br13(const INTEL_GDI_SURFACE& s, ULONG rop, ULONG pitch)
    {
        return (s.BitsPerPixel == 32 ? 3u << 24 : s.BitsPerPixel == 16 ? 1u << 24 : 0) | (rop & 0xff) << 16 | BltPitch(s, pitch);
    }

    // Whether the 3D pipeline is the faster way to copy to all these rectangles. Only surfaces of Gen 4 have tiles.
    static bool Large3d(const INTEL_GDI_SURFACE& dst, const RECT& bound, UINT count, const RECT* rects)
    {
        if (!dst.Tiled || !Target3d(dst)) return false;
        ULONGLONG pixels = 0;
        for (UINT i = 0; i < count; ++i)
        {
            RECT r;
            if (Clip(rects[i], bound, dst, r)) pixels += (ULONGLONG)(r.right - r.left) * (ULONG)(r.bottom - r.top);
        }
        return IntelCopyIsDrawing(pixels, count);
    }

    static ULONG TargetTiled(const INTEL_GDI_SURFACE& s) { return s.Tiled ? 1u << 11 : 0; }

    static ULONG WriteMask(const INTEL_GDI_SURFACE& s) { return s.BitsPerPixel == 32 ? 0x00300000u : 0; }

    void CopyRect(UINT dstIndex, const INTEL_GDI_SURFACE& dst, ULONG dstPitch, const Place& to, ULONG rop,
                  LONG w, LONG h, UINT srcIndex, const INTEL_GDI_SURFACE& src, ULONG srcPitch, const Place& from)
    {
        out.Word(0x54c00006u | WriteMask(dst) | TargetTiled(dst) | (src.Tiled ? 1u << 15 : 0));
        out.Word(Br13(dst, rop, dstPitch));
        out.Word((ULONG)to.Y << 16 | (ULONG)to.X);
        out.Word((ULONG)(to.Y + h) << 16 | (ULONG)(to.X + w));
        out.Address(dstIndex, to.Offset, true);
        out.Word((ULONG)from.Y << 16 | (ULONG)from.X);
        out.Word(BltPitch(src, srcPitch));
        out.Address(srcIndex, from.Offset, false);
    }

    INTEL_GDI_RESULT ColorFill(const DXGK_GDIARG_COLORFILL& a, ULONG& progress)
    {
        static const UCHAR rops[] = { 0, 0xf0, 0x5a, 0xa5, 0x55, 0xa0, 0xfa };
        INTEL_GDI_SURFACE dst;
        if (!out.Surface(a.DstAllocationIndex, dst) || !Target(dst) || !a.Rop || a.Rop > DXGK_GDIROPCF_ROP3)
            return INTEL_GDI_BAD;
        const ULONG rop = a.Rop == DXGK_GDIROPCF_ROP3 ? a.Rop3 : rops[a.Rop];
        for (; progress < a.NumSubRects; ++progress)
        {
            RECT r;
            if (!Clip(a.pSubRects[progress], a.DstRect, dst, r)) continue;
            if (out.Words() < 6 || !out.Relocs()) return INTEL_GDI_FULL;
            out.Word(0x54000004u | WriteMask(dst) | TargetTiled(dst));
            out.Word(Br13(dst, rop, dst.Pitch));
            out.Word((ULONG)r.top << 16 | (ULONG)r.left);
            out.Word((ULONG)r.bottom << 16 | (ULONG)r.right);
            out.Address(a.DstAllocationIndex, 0, true);
            out.Word(a.Color);
        }
        return INTEL_GDI_DONE;
    }

    // Position of a rectangle when copying within one surface: those ahead of the
    // direction of movement first, so no source is overwritten before it is read.
    // The blitter picks its own direction inside a rectangle, with and without tiles. For that, both sides must have the
    // same base address, and linear ones a pitch that is a multiple of 64 (G45 PRM, volume 1b, 8.7.1 and XY_SRC_COPY_BLT).
    // Both are true here: everything inside a surface is reached by coordinates.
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

    INTEL_GDI_RESULT BitBlt(const DXGK_GDIARG_BITBLT& a, ULONG& progress)
    {
        static const UCHAR rops[] = { 0, 0xcc, 0x66, 0x88, 0xee };
        INTEL_GDI_SURFACE dst, src;
        if (!out.Surface(a.DstAllocationIndex, dst) || !out.Surface(a.SrcAllocationIndex, src) ||
            !a.Rop || a.Rop > DXGK_GDIROP_ROP3 || dst.BitsPerPixel != src.BitsPerPixel)
            return INTEL_GDI_BAD;
        const ULONG rop = a.Rop == DXGK_GDIROP_ROP3 ? a.Rop3 : rops[a.Rop];
        const ULONG srcPitch = src.CallerPitch && a.SrcPitch ? a.SrcPitch : src.Pitch;
        const ULONG dstPitch = dst.CallerPitch && a.DstPitch ? a.DstPitch : dst.Pitch;
        if (dst.CallerPitch)
        {
            // The layout belongs to this command. Every rectangle is checked below.
            dst.Width = dst.Height = 0x7fffffff;
        }
        else if (!Target(dst)) return INTEL_GDI_BAD;
        const LONG dx = a.DstRect.left - a.SrcRect.left, dy = a.DstRect.top - a.SrcRect.top;
        if (rop == 0xcc && !dst.CallerPitch && Large3d(dst, a.DstRect, a.NumSubRects, a.pSubRects) && dx == a.DstRect.right - a.SrcRect.right &&
            dy == a.DstRect.bottom - a.SrcRect.bottom)
        {
            INTEL_GDI_DRAW d = {};
            d.Shader = INTEL_GDI_COPY;
            const INTEL_GDI_RESULT result = Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, a.DstAllocationIndex,
                                                     a.NumSubRects, a.pSubRects, d, progress);
            // Some sources cannot be a texture, such as the target itself. Nothing has been written then.
            if (result != INTEL_GDI_BAD) return result;
        }
        const bool ordered = src.Identity == dst.Identity && a.NumSubRects > 1;
        LONGLONG rank = 0;
        ULONG index = 0;
        if (ordered)
        {
            for (ULONG i = 0; i < progress; ++i)
                if (!Next(a.pSubRects, a.NumSubRects, dx, dy, !i, rank, index)) return INTEL_GDI_DONE;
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
                return INTEL_GDI_BAD;
            if (out.Words() < 8 || out.Relocs() < 2) return INTEL_GDI_FULL;
            CopyRect(a.DstAllocationIndex, dst, dstPitch, to, rop, w, h, a.SrcAllocationIndex, src, srcPitch, from);
        }
        return INTEL_GDI_DONE;
    }

    // One source drawn over subrectangles, nearest sampling at any scale.
    INTEL_GDI_RESULT Textured(const RECT& from, const RECT& to, UINT srcIndex, ULONG callerPitch, UINT dstIndex,
                              UINT count, const RECT* rects, INTEL_GDI_DRAW& d, ULONG& progress)
    {
        INTEL_GDI_SURFACE dst, src;
        const LONG side = (LONG)CHIP::Side;
        if (!out.Surface(dstIndex, dst) || !out.Surface(srcIndex, src) || !Target3d(dst) ||
            src.BitsPerPixel != 32 || src.Identity == dst.Identity)
            return INTEL_GDI_BAD;
        const ULONG pitch = src.CallerPitch && callerPitch ? callerPitch : src.Pitch;
        const LONG w = from.right - from.left, h = from.bottom - from.top;
        const LONG tw = to.right - to.left, th = to.bottom - to.top;
        Place at;
        if (!Locate(src, pitch, from.left, from.top, w, h, at) || !Pitch3d(src, pitch) ||
            w > side || h > side || tw <= 0 || th <= 0 || tw > 0xffffff || th > 0xffffff)
            return INTEL_GDI_BAD;
        d.Maps = 1;
        d.Map[0].Index = srcIndex;
        d.Map[0].Width = w;
        d.Map[0].Height = h;
        if (!StartMap(d.Map[0], src, pitch, at)) return INTEL_GDI_BAD;
        d.To = to;
        return Rectangles(dstIndex, dst, count, rects, 0, d, progress);
    }

    // Draws the visible parts of the rectangles. FULL leaves progress at the first one that did not fit.
    INTEL_GDI_RESULT Rectangles(UINT dstIndex, const INTEL_GDI_SURFACE& dst, UINT count, const RECT* rects, ULONG turn,
                                const INTEL_GDI_DRAW& d, ULONG& progress)
    {
        bool open = false;
        for (; progress < count; ++progress)
        {
            RECT r;
            if (!Clip(turn ? IntelTurnRect(rects[progress], turn, dst.Width, dst.Height) : rects[progress], d.To, dst, r)) continue;
            if (!open)
            {
                if (!Chip().Room(1, 0)) return INTEL_GDI_FULL;
                Chip().Begin3d(dstIndex, dst, d);
                open = true;
            }
            else if (!Chip().RoomForOne()) break;
            Chip().Draw3d(r, d);
        }
        if (open) Chip().End3d();
        return progress < count ? INTEL_GDI_FULL : INTEL_GDI_DONE;
    }

    INTEL_GDI_RESULT StretchBlt(const DXGK_GDIARG_STRETCHBLT& a, ULONG& progress)
    {
        if (a.MirrorX || a.MirrorY) return INTEL_GDI_BAD; // Not offered in the caps
        INTEL_GDI_DRAW d = {};
        d.Shader = INTEL_GDI_COPY;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, a.DstAllocationIndex,
                        a.NumSubRects, a.pSubRects, d, progress);
    }

    INTEL_GDI_RESULT AlphaBlend(const DXGK_GDIARG_ALPHABLEND& a, ULONG& progress)
    {
        // Colors are premultiplied. Without per-pixel alpha the constant fades all four
        // channels, so clear glass stays clear. An opaque source would turn it black.
        INTEL_GDI_DRAW d = {};
        d.Shader = INTEL_GDI_BLEND;
        d.Alpha = a.SourceConstantAlpha;
        d.PixelAlpha = a.SourceHasAlpha != 0;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, a.DstAllocationIndex,
                        a.NumSubRects, a.pSubRects, d, progress);
    }

    INTEL_GDI_RESULT TransparentBlt(const DXGK_GDIARG_TRANSPARENTBLT& a, ULONG& progress)
    {
        INTEL_GDI_DRAW d = {};
        d.Shader = a.Flags.HonorAlpha ? INTEL_GDI_KEY_ALPHA : INTEL_GDI_KEY;
        d.Color = a.Color;
        return Textured(a.SrcRect, a.DstRect, a.SrcAllocationIndex, a.SrcPitch, a.DstAllocationIndex,
                        a.NumSubRects, a.pSubRects, d, progress);
    }

    // Text needs the old destination in the shader. The blitter copies the affected
    // area to the start of the temporary surface first. Windows keeps the coverage and the gamma table in staging memory
    // and a lookup table, which never have tiles. The programs therefore have no way to start inside one.
    INTEL_GDI_RESULT ClearTypeBlend(const DXGK_GDIARG_CLEARTYPEBLEND& a, ULONG& progress)
    {
        INTEL_GDI_SURFACE dst, tmp, alpha, table;
        const bool corrected = a.Gamma != D3DKM_INVALID_GAMMA_INDEX;
        if (!out.Surface(a.DstAllocationIndex, dst) || !out.Surface(a.TmpSurfAllocationIndex, tmp) ||
            !out.Surface(a.AlphaSurfAllocationIndex, alpha) || !Target3d(dst) || !Target3d(tmp) ||
            alpha.BitsPerPixel != 32 || alpha.Tiled || tmp.Identity == dst.Identity || alpha.Identity == dst.Identity)
            return INTEL_GDI_BAD;
        const ULONG alphaPitch = alpha.CallerPitch && a.AlphaSurfPitch ? a.AlphaSurfPitch : alpha.Pitch;
        if (alphaPitch > CHIP::Pitch) return INTEL_GDI_BAD;

        INTEL_GDI_DRAW d = {};
        d.Shader = corrected ? INTEL_GDI_TEXT : INTEL_GDI_TEXT_PLAIN;
        d.Maps = corrected ? 3 : 2;
        d.Color = a.Color;
        if (corrected)
        {
            if (a.Gamma > 15 || !out.Surface(a.GammaSurfAllocationIndex, table) || table.BitsPerPixel != 8 || table.Tiled ||
                table.Width < 512 || table.Height < 16 || !Target(table) || table.Pitch > CHIP::Pitch)
                return INTEL_GDI_BAD;
            d.Map[2].Index = a.GammaSurfAllocationIndex;
            d.Map[2].Width = 512;
            d.Map[2].Height = 16;
            d.Map[2].Pitch = table.Pitch;
            d.Map[2].Bytes = true;
            d.Gamma = a.Gamma;
            d.Color2 = a.Color2;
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
                    if (!visible) return INTEL_GDI_BAD;
                    break;
                }
                if (!Chip().Room(visible + 1, visible + 1))
                {
                    if (!visible) return INTEL_GDI_FULL;
                    break;
                }
                box = grown;
                ++visible;
            }
            if (!visible) { progress = last; break; }
            const LONG ax = box.left + a.DstToAlphaOffsetX, ay = box.top + a.DstToAlphaOffsetY;
            const LONG w = box.right - box.left, h = box.bottom - box.top;
            Place at;
            if (!Locate(alpha, alphaPitch, ax, ay, w, h, at)) return INTEL_GDI_BAD;
            for (ULONG i = progress; i < last; ++i)
            {
                if (!Clip(a.pSubRects[i], a.DstRect, dst, r)) continue;
                const Place to = { 0, r.left - box.left, r.top - box.top }, from = { 0, r.left, r.top };
                CopyRect(a.TmpSurfAllocationIndex, tmp, tmp.Pitch, to, 0xcc, r.right - r.left, r.bottom - r.top,
                         a.DstAllocationIndex, dst, dst.Pitch, from);
            }
            d.To = box;
            d.Map[0].Index = a.TmpSurfAllocationIndex;
            d.Map[0].Pitch = tmp.Pitch;
            d.Map[0].Tiled = tmp.Tiled;
            d.Map[1].Index = a.AlphaSurfAllocationIndex;
            d.Map[1].Offset = at.Offset + (ULONG)at.Y * alphaPitch + (ULONG)at.X * 4;
            d.Map[1].Pitch = alphaPitch;
            d.Map[0].Width = d.Map[1].Width = w;
            d.Map[0].Height = d.Map[1].Height = h;
            Chip().Begin3d(a.DstAllocationIndex, dst, d);
            for (; progress < last; ++progress)
                if (Clip(a.pSubRects[progress], a.DstRect, dst, r)) Chip().Draw3d(r, d);
            Chip().End3d();
        }
        return INTEL_GDI_DONE;
    }
};
