// MS-PL. GDI hardware acceleration as Gen 4 command streams: what takes the 3D pipeline.
// ../intel_gdi.hxx has the rest.
//
// The chip has no fixed pipeline for this. A drawing needs a setup program, a program for the pixels, and tables
// for every unit. All of that lies behind the commands in the same buffer ("the state" here), with the vertices.
// The vertex and clip units stay off, so vertices are in pixels of the target. The values that are the same for
// all pixels come as a second vertex buffer that does not advance. Command and table layouts follow the 965
// and G45 programmer's reference manuals and src/intel/genxml of Mesa, the order that of its blorp.
#pragma once
#include "../intel_gdi.hxx"
#include "gen4_gdi_shaders.hxx"

#define GEN4_GDI_COMMANDS 112u // At most for a drawing, without copies
#define GEN4_GDI_TABLES 1024u  // Words of state, without vertices
#define GEN4_GDI_VERTICES 6u   // Words for a rectangle
#define GEN4_GDI_RELOCS 4u
#define GEN4_GDI_SELFS 16u     // Addresses in the state
#define GEN4_GDI_INPUTS 4u     // Vectors, see tools/gen4-gdi-shaders.c

// Of the buffer between the units, in rows of 64 bytes. A vertex has its header, the position twice and the inputs.
#define GEN4_GDI_VERTEX_ROWS 2u
#define GEN4_GDI_SETUP_ENTRIES 8u

// In addition to what INTEL_GDI_WRITER wants, SINK supplies
//   StateWords() and Selfs()       space left
//   At()                           words so far, counted from the start of a page
//   Take(words, align)             cleared state, as a word offset
//   State(at, value)               writes a word of it,
//   StateAddress(at, index, offset, write)   an address in an allocation,
//   StatePointer(at, target)       or the address of a byte of the state
//   Pointer(target)                the same as the next word of the commands
template<class SINK>
class GEN4_GDI_WRITER : public INTEL_GDI_WRITER<GEN4_GDI_WRITER<SINK>, SINK>
{
    typedef INTEL_GDI_WRITER<GEN4_GDI_WRITER<SINK>, SINK> BASE;
    friend BASE;
    using BASE::out;
    using BASE::Words;

public:
    GEN4_GDI_WRITER(SINK& sink, bool is4Series) : BASE(sink), Is4Series(is4Series), Started(false)
    {
        for (ULONG i = 0; i < INTEL_GDI_SHADERS; ++i) Pixel[i] = 0;
    }

private:
    static const ULONG Side = 8192, Pitch = 0x7ffc;

    bool Is4Series, Started;
    ULONG Vertex, Setup, Viewport, Sampler; // Byte offsets in the state. All drawings of a stream use the same.
    ULONG Pixel[INTEL_GDI_SHADERS];         // Zero until one needs it. The first table is never one of these.
    // The open drawing
    ULONG Width, Height, Binding, Colors, Inputs, Corners, Count;
    ULONG Alpha;
    bool Fade;
    INTEL_GDI_SHADER Shader;

    bool Room(ULONG rects, ULONG copies) const
    {
        return out.Words() >= GEN4_GDI_COMMANDS + copies * 8 && out.Relocs() >= GEN4_GDI_RELOCS + 2 * copies &&
               out.Selfs() >= GEN4_GDI_SELFS && out.StateWords() >= GEN4_GDI_TABLES + rects * GEN4_GDI_VERTICES;
    }

    bool RoomForOne() const { return out.StateWords() >= GEN4_GDI_VERTICES; }

    // IEEE-754 bits of num / den, rounded. The kernel must not touch the floating-point registers here.
    static ULONG Ratio(ULONGLONG num, ULONGLONG den)
    {
        if (!num) return 0;
        ULONG exponent = 127;
        while (num < den) { num <<= 1; --exponent; }
        while (num >= den << 1) { den <<= 1; ++exponent; }
        ULONG q = (ULONG)(((num << 24) / den + 1) >> 1);
        if (q >> 24) { q >>= 1; ++exponent; }
        return exponent << 23 | (q & 0x7fffff);
    }

    static ULONG Whole(LONG n) { return n < 0 ? 0x80000000u | Ratio((ULONG)-n, 1) : Ratio((ULONG)n, 1); }

    ULONG Program(const ULONG* words, ULONG bytes)
    {
        const ULONG at = out.Take(bytes / 4, 16);
        for (ULONG i = 0; i < bytes / 4; ++i) out.State(at + i, words[i]);
        return at * 4;
    }

    // What all drawings share
    void Prepare()
    {
        const GEN4_GDI_SETUP& s = Is4Series ? Gen4Gdi4SeriesSetupInfo : Gen4Gdi965SetupInfo;
        ULONG at = out.Take(16, 16);
        Vertex = at * 4;
        // Off, but it hands the vertices on, so it needs space for them.
        out.State(at + 4, VertexEntries() << 11 | (GEN4_GDI_VERTEX_ROWS - 1) << 19);

        const ULONG program = Program(s.Words, s.Bytes);
        at = out.Take(16, 16);
        Setup = at * 4;
        out.StatePointer(at, program | s.RegisterBlocks << 1);
        out.State(at + 3, 3u | 1u << 4 | s.ReadLength << 11); // Behind the header and the first position
        out.State(at + 4, GEN4_GDI_SETUP_ENTRIES << 11 | (s.EntrySize - 1) << 19 | (GEN4_GDI_SETUP_ENTRIES - 1) << 25);
        out.State(at + 6, 1u << 29);                          // Both sides visible

        at = out.Take(8, 8);
        Viewport = at * 4;
        out.State(at + 1, 0x3f800000);                        // Depth 0 to 1
        at = out.Take(8, 8);
        Sampler = at * 4;
        out.State(at + 1, 2u | 2u << 3 | 2u << 6);            // Clamped, and without a filter
    }

    // The table of the unit for pixels
    ULONG PixelUnit(INTEL_GDI_SHADER shader, ULONG surfaces)
    {
        const GEN4_GDI_PROGRAM& p = (Is4Series ? Gen4Gdi4SeriesPrograms : Gen4Gdi965Programs)[shader];
        const ULONG program = Program(p.Words, p.Bytes), at = out.Take(16, 16);
        out.StatePointer(at, program | p.RegisterBlocks << 1);
        out.State(at + 1, 1u << 8 | surfaces << 18);
        out.State(at + 3, p.FirstRegister | (GEN4_GDI_INPUTS + 1) * 2 << 11); // The position is the first input.
        out.StatePointer(at + 4, Sampler | 1u << 2);
        out.State(at + 5, (p.Wide ? 2u : 1u) | 3u << 18 | (p.Kills ? 1u << 22 : 0) | (Is4Series ? 49u : 31u) << 25);
        return at * 4;
    }

    static ULONG Format(ULONG map) { return map == INTEL_MAP_RGB565 ? 0x100u : map == INTEL_MAP_ARGB1555 ? 0x102u : 0xC0u; }

    ULONG Surface(UINT index, ULONG offset, ULONG width, ULONG height, ULONG pitch, bool tiled, ULONG format, ULONG flags, bool write)
    {
        const ULONG at = out.Take(8, 8);
        out.State(at, 1u << 29 | format << 18 | flags);
        out.StateAddress(at + 1, index, offset, write);
        out.State(at + 2, (height - 1) << 19 | (width - 1) << 6);
        out.State(at + 3, (pitch - 1) << 3 | (tiled ? 2u : 0)); // With bit 0 clear, these are X tiles.
        return at * 4;
    }

    // Where the source of pixel i starts: (2 i + 1) * from / (2 to). A sample that falls exactly on a texel edge
    // belongs to the next texel. Samples are multiples of common / (2 to), so half of that moves them clear of the
    // edge and none of the others across one.
    //
    // Start is the texel that the source begins with. It is part of the quotient, so that the sum is only rounded once.
    // The numerators stay below 2^40 and Ratio needs 24 bits more.
    static ULONG First(ULONG start, ULONG from, ULONG to)
    {
        ULONG common = from, rest = 2 * to;
        while (rest) { const ULONG t = common % rest; common = rest; rest = t; }
        return Ratio(4ull * to * start + 2ull * from + common, 4ull * to);
    }

    // The same for a picture that is mirrored, where the first pixel shows the end of the source. The result is
    // from - from / (2 to), again moved up by half a multiple.
    static ULONG Last(ULONG start, ULONG from, ULONG to)
    {
        ULONG common = from, rest = 2 * to;
        while (rest) { const ULONG t = common % rest; common = rest; rest = t; }
        return Ratio(4ull * to * ((ULONGLONG)start + from) - 2ull * from + common, 4ull * to);
    }

    void Color(ULONG at, ULONG argb)
    {
        out.State(at, Ratio(argb >> 16 & 255, 255));
        out.State(at + 1, Ratio(argb >> 8 & 255, 255));
        out.State(at + 2, Ratio(argb & 255, 255));
        out.State(at + 3, Ratio(argb >> 24, 255));
    }

    void Begin3d(UINT dstIndex, const INTEL_GDI_SURFACE& dst, const INTEL_GDI_DRAW& d)
    {
        const bool text = d.Shader == INTEL_GDI_TEXT || d.Shader == INTEL_GDI_TEXT_PLAIN, blend = d.Shader == INTEL_GDI_BLEND;
        if (!Started) Prepare();
        Shader = d.Shader;
        if (!Pixel[Shader]) Pixel[Shader] = PixelUnit(Shader, d.Maps + 1);
        Width = dst.Width;
        Height = dst.Height;
        Alpha = d.Alpha;
        Fade = blend && !d.PixelAlpha;
        Count = 0;

        // Text leaves the alpha of the target alone.
        ULONG surfaces[4];
        surfaces[0] = Surface(dstIndex, 0, dst.Width, dst.Height, dst.Pitch, dst.Tiled, Format(d.TargetFormat), (blend ? 1u << 13 : 0) | (text ? 1u << 17 : 0), true);
        for (ULONG i = 0; i < d.Maps; ++i)
        {
            const INTEL_GDI_MAP& m = d.Map[i];
            surfaces[i + 1] = Surface(m.Index, m.Offset, m.X + m.Width, m.Y + m.Height, m.Pitch, m.Tiled, m.Bytes ? 0x140 : Format(m.Format), 0, false);
        }
        ULONG at = out.Take(8, 8);
        Binding = at * 4;
        for (ULONG i = 0; i <= d.Maps; ++i) out.State(at + i, surfaces[i]); // Counted from the state

        at = out.Take(16, 16);
        Colors = at * 4;
        out.State(at + 3, blend ? 1u << 12 : 0);
        out.StatePointer(at + 4, Viewport);
        // ONE for the source, and for the target INV_SRC_ALPHA or INV_CONST_ALPHA
        out.State(at + 6, 1u << 24 | (d.PixelAlpha ? 19u : 24u) << 19 | 2u << 2 | 3u);

        // A header of zeros, then the inputs
        at = out.Take(4 + 4 * GEN4_GDI_INPUTS, 8);
        Inputs = at * 4;
        at += 4;
        const ULONG w = d.Map[0].Width, h = d.Map[0].Height, x = d.Map[0].X, y = d.Map[0].Y;
        const ULONG tw = (ULONG)(d.To.right - d.To.left), th = (ULONG)(d.To.bottom - d.To.top);
        if (text) out.State(at, Whole((LONG)d.Gamma));
        else
        {
            // After an odd number of quarter turns, the height of the target shows the width of the source, and the
            // shader exchanges the coordinates. This is the inverse of IntelTurnRect: the first turn runs through
            // the columns of the source backwards, the third one through its rows, and the second one through both.
            const ULONG across = (d.Turn & 1) ? th : tw, down = (d.Turn & 1) ? tw : th;
            const bool mirrorX = d.Turn == 1 || d.Turn == 2, mirrorY = d.Turn == 2 || d.Turn == 3;
            out.State(at, Ratio(w, across) | (mirrorX ? 0x80000000u : 0));
            out.State(at + 1, Ratio(h, down) | (mirrorY ? 0x80000000u : 0));
            out.State(at + 2, mirrorX ? Last(x, w, across) : First(x, w, across));
            out.State(at + 3, mirrorY ? Last(y, h, down) : First(y, h, down));
        }
        out.State(at + 4, Whole(d.To.left));
        out.State(at + 5, Whole(d.To.top));
        // No sample may come from beside the source, where a surface with tiles has other pixels. Rounding can lead past the
        // end, which is the end of the texture as well, and the sampler clamps there. Nothing has to prevent a sample before the
        // start. First and Last keep the outermost one far enough inside for that, unless a turned picture is enlarged more than
        // 10000 times.
        out.State(at + 6, Ratio(1, x + w));
        out.State(at + 7, Ratio(1, y + h));
        if (blend) out.State(at + 8, Ratio(d.Alpha, 255));
        else if (d.Shader != INTEL_GDI_COPY && d.Shader != INTEL_GDI_COPY_TURNED) Color(at + 8, d.Color);
        if (d.Shader == INTEL_GDI_TEXT) Color(at + 12, d.Color2);
        else if (d.Shader == INTEL_GDI_KEY || d.Shader == INTEL_GDI_KEY_ALPHA) out.State(at + 12, Ratio(1, 130050)); // (1 / 255)^2 / 2
    }

    // Three corners. The chip finds the fourth.
    void Draw3d(const RECT& r, const INTEL_GDI_DRAW&)
    {
        const ULONG x0 = Whole(r.left), y0 = Whole(r.top), x1 = Whole(r.right), y1 = Whole(r.bottom);
        const ULONG corners[GEN4_GDI_VERTICES] = { x1, y1, x0, y1, x0, y0 };
        const ULONG at = out.Take(GEN4_GDI_VERTICES, 1); // Nobody else takes any in between.
        if (!Count) Corners = at * 4;
        for (ULONG i = 0; i < GEN4_GDI_VERTICES; ++i) out.State(at + i, corners[i]);
        Count += 3;
    }

    ULONG VertexEntries() const { return Is4Series ? 64u : 32u; }

    // Nothing may still be on its way to a surface that is read now, nor an old copy of it in a cache.
    void Flush()
    {
        const ULONG words[] = { 0x02000000, Is4Series ? 0x7A001402u : 0x7A001002u, 0, 0, 0 };
        Words(words, 5);
    }

    void Start()
    {
        Started = true;
        out.Word(Is4Series ? 0x69040000u : 0x61040000u);  // PIPELINE_SELECT: 3D
        const ULONG exceptions[] = { 0x61020000, 0 };     // STATE_SIP
        Words(exceptions, 2);
        out.Word(0x61010004);                             // STATE_BASE_ADDRESS
        out.Word(1);                                      // Addresses in the tables are complete.
        out.Pointer(1);                                   // Only those of surfaces count from the state.
        out.Word(1);
        out.Word(0xfffff001);
        out.Word(1);
        out.Word(Is4Series ? 0x680B0000u : 0x780B0000u);  // 3DSTATE_VF_STATISTICS: none
        out.Word(0x79050000u | (Is4Series ? 4u : 3u));    // 3DSTATE_DEPTH_BUFFER: none
        out.Word(7u << 29 | 1u << 18);
        for (ULONG i = Is4Series ? 4 : 3; i; --i) out.Word(0);

        // Header, position after the division, position before it, inputs
        out.Word(0x78090000u | (2 * (3 + GEN4_GDI_INPUTS) - 1));
        for (ULONG i = 0; i < 3 + GEN4_GDI_INPUTS; ++i)
        {
            const bool corner = i == 1 || i == 2;
            out.Word((corner ? 0 : 1u << 27) | 1u << 26 | (corner ? 0x85u << 16 : 0) | (i > 2 ? 16 * (i - 2) : 0));
            out.Word((i > 2 ? 0x11110000u : corner ? 0x11230000u : 0x12220000u) | i * 4);
        }
    }

    void End3d()
    {
        Flush();
        if (!Started) Start();
        const ULONG rectangle[] = { 0x79000002, 0, (Height - 1) << 16 | (Width - 1), 0 };
        Words(rectangle, 4);
        if (Fade)
        {
            const ULONG alpha = Ratio(Alpha, 255), color[] = { 0x79010003, alpha, alpha, alpha, alpha };
            Words(color, 5);
        }

        out.Word(0x78080007);                 // 3DSTATE_VERTEX_BUFFERS
        out.Word(8);
        out.Pointer(Corners);
        out.Word(Count);
        out.Word(0);
        out.Word(1u << 27 | 1u << 26);        // The same for every vertex
        out.Pointer(Inputs);
        out.Word(0);
        out.Word(0);

        out.Word(0x78000005);                 // 3DSTATE_PIPELINED_POINTERS
        out.Pointer(Vertex);
        out.Word(0);
        out.Word(0);
        out.Pointer(Setup);
        out.Pointer(Pixel[Shader]);
        out.Pointer(Colors);

        // URB_FENCE must not cross a line of 64 bytes. The units that are off keep a little as well.
        while ((out.At() & 15) > 13) out.Word(0);
        const ULONG setupRows = (Is4Series ? Gen4Gdi4SeriesSetupInfo : Gen4Gdi965SetupInfo).EntrySize;
        const ULONG vs = VertexEntries() * GEN4_GDI_VERTEX_ROWS, gs = vs + 8 * GEN4_GDI_VERTEX_ROWS;
        const ULONG clip = gs + 10 * GEN4_GDI_VERTEX_ROWS, sf = clip + GEN4_GDI_SETUP_ENTRIES * setupRows;
        const ULONG rest[] = {
            0x60003f01, clip << 20 | gs << 10 | vs, (Is4Series ? 384u : 256u) << 20 | sf,
            0x60010000, 0,                              // CS_URB_STATE and CONSTANT_BUFFER: no constants
            0x60020000, 0,
            0x78010004, 0, 0, 0, 0, Binding,            // 3DSTATE_BINDING_TABLE_POINTERS
            0x7B000004u | 15u << 10, Count, 0, 1, 0, 0, // 3DPRIMITIVE: rectangles
            0x02000000                                  // MI_FLUSH
        };
        Words(rest, sizeof(rest) / sizeof(rest[0]));
    }
};
