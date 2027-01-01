// MS-PL. Driver-private submission record. All offsets are Segment 1 relative.
#pragma once
#include "../../common/igfx_shared.h"

#define INTEL_BLT_MAGIC 0x314C5442u
#define INTEL_BLT_MAX_RECTS 128u
#define INTEL_BLT_MAX_WRITES 8u

#define INTEL_BLT_COPY 1u
#define INTEL_BLT_STRETCH 2u        // Drawn by the 3D pipeline: any scale, other source format
#define INTEL_BLT_STRETCH_SIDE 2048u // Largest texture and render target

// Surface formats, encoded as in the hardware's texture map state
#define INTEL_MAP_ARGB8888 0x180u
#define INTEL_MAP_RGB565 0x100u
#define INTEL_MAP_ARGB1555 0x108u

struct INTEL_BLT_SURFACE
{
    ULONG Offset, Size, Pitch, Width, Height;
    ULONG Map; // Zero for 32-bit surfaces, else a 16-bit INTEL_MAP value
    ULONG Tiled; // The surface has X tiles. Never set for Gen 3, whose blitter would need a fence for them.
};

struct INTEL_BLT_RECT
{
    ULONG Left, Top, Right, Bottom, SrcX, SrcY;
};

// An X tile has 8 rows of 512 bytes and is a page. Tiles lie one after another in a row of them, and a row of pixels
// therefore runs through one page for every 512 bytes.
#define INTEL_TILE_BYTES 512u
#define INTEL_TILE_ROWS 8u
#define INTEL_TILE_SIZE 4096u
// Enough for 8192 pixels of 32 bits, the largest texture and target. The blitter and the 3D pipeline would take more.
#define INTEL_TILED_PITCH 32768u
#define INTEL_TILED_SIDE 8192u

// Does a surface with X tiles fit into its allocation? All numbers may come from a program.
inline bool IntelTilesValid(ULONG width, ULONG height, ULONG bytesPerPixel, ULONG pitch, ULONG size)
{
    if (!width || !height || width > 0x7fff || height > 0x7fff || !pitch || pitch > INTEL_TILED_PITCH ||
        (pitch & (INTEL_TILE_BYTES - 1)) || width * bytesPerPixel > pitch)
        return false;
    // The last row of tiles belongs to the surface as a whole. This is below 2^31.
    return pitch * ((height + INTEL_TILE_ROWS - 1) & ~(INTEL_TILE_ROWS - 1)) <= size;
}

// Returns the pitch of a window's surface if it gets X tiles, or zero if it stays linear.
//
// The 3D pipeline draws about three times faster into tiles. One that is not wider than a tile would have the same layout
// as a linear surface, and one with fewer rows than a tile would mostly waste memory. Unlike IgfxPitch, this does not
// avoid multiples of 2048. That is for linear surfaces, where the rows below each other then compete for the same lines
// of the render cache. Within a tile, neighboring rows are always 512 bytes apart, whatever the pitch is.
inline ULONG IntelWindowTilePitch(ULONG width, ULONG height, ULONG bitsPerPixel)
{
    if (bitsPerPixel != 32 || width > INTEL_TILED_SIDE || height > INTEL_TILED_SIDE || height < INTEL_TILE_ROWS ||
        width * 4 <= INTEL_TILE_BYTES)
        return 0;
    return (width * 4 + INTEL_TILE_BYTES - 1) & ~(INTEL_TILE_BYTES - 1);
}

// Whether the 3D pipeline is the faster way to copy this many pixels to a surface with X tiles. The blitter does not gain anything
// from tiles: on a Q45 it copies 620 million pixels per second with and without them, and the 3D pipeline 690 with them. But a
// drawing has to set up the whole pipeline first, which takes as long as some thousand pixels, and it takes a while for each
// rectangle as well. Fills are left to the blitter, which is faster at all of them.
inline bool IntelCopyIsDrawing(ULONGLONG pixels, ULONG rectangles)
{
    return pixels >= 32768 && pixels / 1024 >= rectangles;
}

#define INTEL_PICTURE_TILED 0x80000000u // In INTEL_BLT_PICTURE.Layout

// The stream only copies a finished picture into a primary, see IGFX_EXEC_PICTURE.
struct INTEL_BLT_PICTURE
{
    ULONG Set;
    ULONG Original, Primary;             // In the allocation list
    ULONG OriginalOffset, PrimaryOffset; // Valid with ExecReady
    ULONG Layout;                        // Pitch of the original, and INTEL_PICTURE_TILED
    ULONG Width, Height, Pitch, Bits;    // Of the primary
    ULONG Pipe;                          // That shows it
};

struct INTEL_BLT
{
    ULONG Magic, Copy, Color, Count;
    ULONG Turn; // Quarter turns counterclockwise. The rectangles are what the user sees, Dst is what the screen shows.
    ULONG RenderOp; // Zero for Present. Otherwise a validated scheduled probe or stream.
    // INTEL_RENDER_EXEC: the validated stream lives in the DMA buffer. Count holds
    // its relocations. Patch sets ExecReady once every address is resolved.
    ULONG ExecBytes, ExecReady, ExecAddress;
    ULONG VideoState; // Byte offset in the stream of the state for motion compensation, or zero
    ULONG Bitstream;  // The stream is for the bitstream engine of the 4 series
    // Gen 4: the last SelfCount words of the DMA buffer say which words of the stream hold addresses in the
    // stream itself. They count on SelfAddress as its start, and it has to run there.
    ULONG SelfCount, SelfAddress;
    // Render and Patch also list the surfaces that the stream writes. A count past the limit means any.
    ULONG WriteCount, Writes[INTEL_BLT_MAX_WRITES];
    INTEL_BLT_PICTURE Picture;
    INTEL_BLT_SURFACE Dst, Src;
    RECT From, To; // INTEL_BLT_STRETCH maps From in Src to To in Dst. Rects clip To.
    union {
        INTEL_BLT_RECT Rects[INTEL_BLT_MAX_RECTS];
        IGFX_BATCH_COMMAND Batch;
    };
};

inline bool IntelBltSurfaceValid(const INTEL_BLT_SURFACE& s, ULONG limit)
{
    const ULONG bytes = s.Map ? 2 : 4;
    if (s.Tiled)
        return IntelTilesValid(s.Width, s.Height, bytes, s.Pitch, s.Size) && !(s.Offset & (INTEL_TILE_SIZE - 1)) &&
               s.Offset <= limit && s.Size <= limit - s.Offset;
    return s.Width && s.Height && s.Width <= 0x7fff && s.Height <= 0x7fff &&
           s.Pitch >= s.Width * bytes && s.Pitch <= 0x7fff && !(s.Pitch & 3) &&
           (s.Height - 1) * s.Pitch + s.Width * bytes <= s.Size &&
           !(s.Offset & 3) && s.Offset <= limit && s.Size <= limit - s.Offset;
}

// The rectangle on the screen of one that the user sees
inline INTEL_BLT_RECT IntelTurnRect(const INTEL_BLT_RECT& r, ULONG turn, ULONG width, ULONG height)
{
    INTEL_BLT_RECT t = r;
    if (turn == 1)
    {
        t.Left = r.Top;
        t.Right = r.Bottom;
        t.Top = height - r.Right;
        t.Bottom = height - r.Left;
    }
    else if (turn == 2)
    {
        t.Left = width - r.Right;
        t.Right = width - r.Left;
        t.Top = height - r.Bottom;
        t.Bottom = height - r.Top;
    }
    else if (turn == 3)
    {
        t.Left = width - r.Bottom;
        t.Right = width - r.Top;
        t.Top = r.Left;
        t.Bottom = r.Right;
    }
    return t;
}

inline RECT IntelTurnRect(const RECT& r, ULONG turn, ULONG width, ULONG height)
{
    const INTEL_BLT_RECT seen = { (ULONG)r.left, (ULONG)r.top, (ULONG)r.right, (ULONG)r.bottom, 0, 0 };
    const INTEL_BLT_RECT t = IntelTurnRect(seen, turn, width, height);
    const RECT out = { (LONG)t.Left, (LONG)t.Top, (LONG)t.Right, (LONG)t.Bottom };
    return out;
}

inline ULONG IntelBltWidth(const INTEL_BLT& b) { return (b.Turn & 1) ? b.Dst.Height : b.Dst.Width; }
inline ULONG IntelBltHeight(const INTEL_BLT& b) { return (b.Turn & 1) ? b.Dst.Width : b.Dst.Height; }

// Whether a present that the blitter could do is one for the 3D pipeline, see IntelCopyIsDrawing. From and To have the same
// size then. The source has to be one that fits into a texture as a whole. Only Gen 4 has surfaces with tiles here.
inline bool IntelPresentLarge(const INTEL_BLT& b, const RECT& from, const RECT& to, ULONG rectangles)
{
    return b.Dst.Tiled && b.Src.Width <= INTEL_TILED_SIDE && b.Src.Height <= INTEL_TILED_SIDE && from.left >= 0 && from.top >= 0 &&
           from.right <= (LONG)b.Src.Width && from.bottom <= (LONG)b.Src.Height &&
           to.left < to.right && to.top < to.bottom &&
           IntelCopyIsDrawing((ULONGLONG)((LONGLONG)to.right - to.left) * (ULONGLONG)((LONGLONG)to.bottom - to.top), rectangles);
}

inline bool IntelStretchValid(const INTEL_BLT& b)
{
    const RECT& f = b.From;
    const RECT& t = b.To;
    const LONG side = 0x7fff; // Keeps every product in 32 bits
    return !b.Src.Tiled && !b.Dst.Tiled && // Only Gen 3 draws from this record.
           b.Src.Width <= INTEL_BLT_STRETCH_SIDE && b.Src.Height <= INTEL_BLT_STRETCH_SIDE &&
           b.Dst.Width <= INTEL_BLT_STRETCH_SIDE && b.Dst.Height <= INTEL_BLT_STRETCH_SIDE &&
           b.Src.Pitch <= 8192 && b.Dst.Pitch <= 8192 &&
           f.left >= 0 && f.top >= 0 && f.left < f.right && f.top < f.bottom &&
           (ULONG)f.right <= b.Src.Width && (ULONG)f.bottom <= b.Src.Height &&
           t.left >= -side && t.top >= -side && t.right <= side && t.bottom <= side &&
           t.left < t.right && t.top < t.bottom &&
           t.right - t.left <= side && t.bottom - t.top <= side;
}

inline bool IntelBltValid(const INTEL_BLT& b, ULONG limit)
{
    const bool stretch = b.Copy == INTEL_BLT_STRETCH;
    if (b.Magic != INTEL_BLT_MAGIC || b.Copy > INTEL_BLT_STRETCH || b.Count > INTEL_BLT_MAX_RECTS ||
        b.Turn > 3 || (b.Turn && !stretch) ||
        !IntelBltSurfaceValid(b.Dst, limit) || (b.Dst.Map && b.Dst.Map != INTEL_MAP_RGB565) ||
        (b.Copy == INTEL_BLT_COPY && b.Src.Map != b.Dst.Map)) // The blitter cannot convert
        return false;
    if (b.Copy && (!IntelBltSurfaceValid(b.Src, limit) ||
        (b.Src.Offset < b.Dst.Offset + b.Dst.Size && b.Dst.Offset < b.Src.Offset + b.Src.Size)))
        return false;
    if (stretch && !IntelStretchValid(b)) return false;
    for (ULONG i = 0; i < b.Count; ++i)
    {
        const INTEL_BLT_RECT& r = b.Rects[i];
        if (r.Left >= r.Right || r.Top >= r.Bottom ||
            r.Right > IntelBltWidth(b) || r.Bottom > IntelBltHeight(b))
            return false;
        if (stretch && ((LONG)r.Left < b.To.left || (LONG)r.Top < b.To.top ||
            (LONG)r.Right > b.To.right || (LONG)r.Bottom > b.To.bottom))
            return false;
        if (b.Copy == INTEL_BLT_COPY && (r.SrcX > b.Src.Width || r.SrcY > b.Src.Height ||
            r.Right - r.Left > b.Src.Width - r.SrcX ||
            r.Bottom - r.Top > b.Src.Height - r.SrcY))
            return false;
    }
    return true;
}
