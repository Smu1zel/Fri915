// MS-PL. Host checks of the GDI acceleration streams (kmd/hw/intel_gdi.hxx and gen?/gen?_gdi.hxx).
// Every stream goes through the command validator of its chip. Blits are also executed on a
// model of the blitter and compared with a plain software version. For Gen 4 the tables are followed
// as the chip does it, and stretches are drawn. Blends and color keys are drawn in the same way, as if they were copies, to
// see which pixels of the source they take.
//
// On Gen 4, half of the surfaces have X tiles. What a stream does to them follows from the bits in its commands and tables,
// while the expected picture is made with the layout of the surface. A wrong bit, pitch, or place in a tile gives another picture.
// Build: cl /O2 /EHsc gdi-test.cpp in a prompt of VS 2019, with the km and shared folders of the WDK in INCLUDE
#undef NDEBUG
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <winternl.h>
typedef struct _MDL MDL, *PMDL; // Kernel types the header mentions
#include <d3dkmddi.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../kmd/hw/gen3/gen3_gdi.hxx"
#include "../kmd/hw/gen3/gen3_exec.hxx"
#include "../kmd/hw/gen4/gen4_gdi.hxx"
#include "../kmd/hw/gen4/gen4_exec.hxx"
#include "../kmd/hw/gen4/gen4_blt.hxx"

enum { GEN3, GEN4_965, GEN4_4SERIES } static chip;

// Where a byte of a surface lies. An X tile has 8 rows of 512 bytes (G45 PRM, volume 1b, 4.5.2).
static size_t place(bool tiled, size_t pitch, size_t byte, size_t row)
{
    if (!tiled) return row * pitch + byte;
    assert(byte < pitch && pitch % 512 == 0);
    return row / 8 * (pitch * 8) + byte / 512 * 4096 + row % 8 * 512 + byte % 512;
}

struct Memory
{
    INTEL_GDI_SURFACE s;
    std::vector<UCHAR> bytes;
    size_t at(size_t byte, size_t row) const { return place(s.Tiled, s.Pitch, byte, row); }
};

struct Sink
{
    std::vector<Memory>& m;
    ULONG maxWords, maxRelocs;
    std::vector<ULONG> w;
    std::vector<IGFX_EXEC_RELOC> r;
    ULONG Words() const { return maxWords - (ULONG)w.size(); }
    ULONG Relocs() const { return maxRelocs - (ULONG)r.size(); }
    void Word(ULONG v) { assert(w.size() < maxWords); w.push_back(v); }
    void Address(UINT i, ULONG offset, bool write)
    {
        assert(r.size() < maxRelocs);
        r.push_back({ (UINT32)w.size(), i, offset, write ? IGFX_EXEC_WRITE : 0u });
        Word(0);
    }
    bool Surface(UINT i, INTEL_GDI_SURFACE& s) const
    {
        if (i >= m.size()) return false;
        s = m[i].s;
        return true;
    }
};

// Relocations in the state have the bit until everything is put together.
#define IN_STATE 0x80000000u
struct Sink4 : Sink
{
    ULONG maxState, maxSelfs, selfs = 0;
    std::vector<ULONG> t;
    Sink4(const Sink& s, ULONG state, ULONG addresses) : Sink(s), maxState(state), maxSelfs(addresses) {}
    ULONG StateWords() const { return maxState - (ULONG)t.size(); }
    ULONG Selfs() const { return maxSelfs - selfs; }
    ULONG At() const { return (ULONG)w.size(); }
    ULONG Take(ULONG words, ULONG align)
    {
        const ULONG at = ((ULONG)t.size() + align - 1) & ~(align - 1);
        t.resize(at + words);
        assert(t.size() <= maxState);
        return at;
    }
    void State(ULONG at, ULONG v) { assert(at < t.size() && !t[at]); t[at] = v; }
    void Self(ULONG at, ULONG target)
    {
        assert(++selfs <= maxSelfs);
        r.push_back({ at, IGFX_EXEC_STATE, target, 0 });
    }
    void StatePointer(ULONG at, ULONG target) { assert(at < t.size() && target / 4 < t.size()); Self(at | IN_STATE, target); }
    void Pointer(ULONG target) { Self(At(), target); Word(0); }
    void StateAddress(ULONG at, UINT i, ULONG offset, bool write)
    {
        assert(at < t.size() && Relocs());
        r.push_back({ at | IN_STATE, i, offset, write ? IGFX_EXEC_WRITE : 0u });
    }
    // Addresses in the state have a list of their own.
    ULONG Relocs() const { return maxRelocs - ((ULONG)r.size() - selfs); }
    void Address(UINT i, ULONG offset, bool write)
    {
        assert(Relocs());
        r.push_back({ At(), i, offset, write ? IGFX_EXEC_WRITE : 0u });
        Word(0);
    }
};

static unsigned seed = 1;
static ULONG rnd(ULONG n) { seed = seed * 1103515245 + 12345; return (seed >> 8) % n; }

static bool tiles() { return chip != GEN3 && rnd(2); }

static Memory surface(ULONG id, ULONG w, ULONG h, ULONG bpp, bool staging, bool tiled = false)
{
    assert(!staging || !tiled);
    Memory m;
    m.s = { w, h, tiled ? (w * bpp / 8 + 511) & ~511u : (w * bpp / 8 + 63) & ~63u, 0, bpp, id, staging, tiled };
    m.s.Size = (m.s.Pitch * (tiled ? (h + 7) & ~7u : h) + 4095) & ~4095u;
    m.bytes.resize(m.s.Size);
    for (auto& b : m.bytes) b = (UCHAR)rnd(256);
    return m;
}

static ULONG rop3(ULONG rop, ULONG p, ULONG s, ULONG d)
{
    ULONG out = 0;
    for (int i = 0; i < 8; ++i)
        if (rop >> i & 1) out |= (i & 4 ? p : ~p) & (i & 2 ? s : ~s) & (i & 1 ? d : ~d);
    return out;
}

static ULONG covered; // Pixels of all rectangles drawn by the 3D pipeline
static ULONG drawn;   // Commands for it since somebody set this to zero
static ULONG counted; // For Gen 4 only by commands before this word

// Blits run in order. A rectangle reads its whole source first, as the hardware's
// choice of direction guarantees when it overlaps the destination.
static void execute(std::vector<Memory>& m, const Sink& k)
{
    size_t next = 0;
    for (size_t i = 0; i < k.w.size();)
    {
        const ULONG h = k.w[i];
        if (h >> 29 == 2)
        {
            const bool copy = (h & 0x1fc00000) == 0x14c00000;
            const ULONG br13 = k.w[i + 1], cpp = br13 >> 24 == 3 ? 4 : br13 >> 24 ? 2 : 1;
            const ULONG l = k.w[i + 2] & 0xffff, t = k.w[i + 2] >> 16, r = k.w[i + 3] & 0xffff, b = k.w[i + 3] >> 16;
            const bool toTiles = h >> 11 & 1, fromTiles = h >> 15 & 1; // The pitch then counts words.
            const ULONG toPitch = (br13 & 0xffff) * (toTiles ? 4 : 1);
            assert(chip != GEN3 || (!toTiles && !fromTiles));
            assert((h & 0x300000) == (cpp == 4 ? 0x300000u : 0));
            const IGFX_EXEC_RELOC& to = k.r[next++];
            auto& dst = m[to.Buffer].bytes;
            assert(!toTiles || !(to.Offset & 4095));
            std::vector<UCHAR> from;
            if (copy)
            {
                const IGFX_EXEC_RELOC& at0 = k.r[next++];
                const auto& src = m[at0.Buffer].bytes;
                const ULONG x = k.w[i + 5] & 0xffff, y = k.w[i + 5] >> 16, fromPitch = k.w[i + 6] * (fromTiles ? 4 : 1);
                assert(!fromTiles || !(at0.Offset & 4095));
                // The chip only chooses the direction when both sides have the same base address. It wants the same layout as well.
                assert(at0.Buffer != to.Buffer || (at0.Offset == to.Offset && fromPitch == toPitch && fromTiles == toTiles && !(toPitch & 63)));
                for (ULONG row = 0; row < b - t; ++row)
                    for (ULONG c = x * cpp; c < (x + r - l) * cpp; ++c)
                        from.push_back(src.at(at0.Offset + place(fromTiles, fromPitch, c, y + row)));
            }
            size_t n = 0;
            for (ULONG row = t; row < b; ++row)
                for (ULONG c = l * cpp; c < r * cpp; ++c, ++n)
                {
                    UCHAR& d = dst.at(to.Offset + place(toTiles, toPitch, c, row));
                    const ULONG p = copy ? 0 : k.w[i + 5] >> 8 * (c % cpp);
                    d = (UCHAR)rop3(br13 >> 16 & 0xff, p, copy ? from[n] : 0, d);
                }
            i += copy ? 8 : 6;
        }
        else if (h >> 24 == 0x7f)
        {
            float v[4];
            memcpy(v, &k.w[i + 1], 8);
            memcpy(v + 2, &k.w[i + 9], 8);
            covered += (ULONG)((v[0] - v[2]) * (v[1] - v[3]));
            i += 13;
        }
        else if (h >> 29 == 3 && (h >> 24 & 0x1f) == 0x1d)
        {
            if (h == 0x7d8e0001) next++;
            if ((h & 0xffff0000) == 0x7d000000) next += (h & 0xffff) / 3;
            i += (h >> 16 & 0xff) == 4 ? (h & 0xf) + 2 : (h & 0xffff) + 2;
        }
        else ++i;
    }
    assert(next == k.r.size());
}

static float number(ULONG bits) { float f; memcpy(&f, &bits, 4); return f; }

// The commands and tables of Gen 4 as they lie in the buffer
struct Stream4
{
    std::vector<UINT32> w;
    std::vector<IGFX_EXEC_RELOC> r; // In ascending order
    ULONG commands, tables;

    explicit Stream4(const Sink4& k) : w(k.w.begin(), k.w.end()), r(k.r), commands((ULONG)k.w.size()), tables((commands + 1023) & ~1023u)
    {
        w.resize(tables);
        w.insert(w.end(), k.t.begin(), k.t.end());
        for (auto& x : r) if (x.Word & IN_STATE) x.Word = (x.Word & ~IN_STATE) + tables;
        std::sort(r.begin(), r.end(), [](const IGFX_EXEC_RELOC& a, const IGFX_EXEC_RELOC& b) { return a.Word < b.Word; });
    }
    const IGFX_EXEC_RELOC& at(ULONG word) const
    {
        for (const auto& x : r) if (x.Word == word) return x;
        assert(!"address");
        return r[0];
    }
    ULONG state(ULONG word) const // What the address there leads to, as a word
    {
        const IGFX_EXEC_RELOC& x = at(word);
        assert(x.Buffer == IGFX_EXEC_STATE);
        return tables + (x.Offset & ~31u) / 4;
    }
};

// Bytes per pixel of a surface, by its format
static ULONG bytes4(ULONG word)
{
    switch (word >> 18 & 0x1ff)
    {
        case 0x140: return 1;
        case 0x100: case 0x102: return 2;
        case 0xC0: return 4;
        default: assert(!"format"); return 0;
    }
}

// What the sampler and the target do to a color, without its alpha
static ULONG convert(ULONG c, ULONG from, ULONG to)
{
    const auto wide = [](ULONG v, ULONG bits) { return (ULONG)((v & ((1u << bits) - 1)) * 255.0 / ((1u << bits) - 1) + 0.5); };
    const auto narrow = [](ULONG v, ULONG bits) { return (ULONG)((v & 255) * ((1u << bits) - 1) / 255.0 + 0.5); };
    if (from == to && from == 0x100) return c;
    if (from == 0x100) c = wide(c >> 11, 5) << 16 | wide(c >> 5, 6) << 8 | wide(c, 5);
    if (from == 0x102) c = wide(c >> 10, 5) << 16 | wide(c >> 5, 5) << 8 | wide(c, 5);
    return to == 0x100 ? narrow(c >> 16, 5) << 11 | narrow(c >> 8, 6) << 5 | narrow(c, 5) : c;
}

static bool turned; // The program exchanges the coordinates.

// A surface as its table describes it
struct Table4
{
    const IGFX_EXEC_RELOC& a;
    ULONG word, width, height, pitch, cpp;
    bool tiled;

    Table4(const Stream4& s, ULONG t) : a(s.at(t + 1)), word(s.w[t]), width((s.w[t + 2] >> 6 & 0x1fff) + 1), height((s.w[t + 2] >> 19) + 1),
        pitch((s.w[t + 3] >> 3) + 1), cpp(bytes4(s.w[t])), tiled(s.w[t + 3] & 2)
    {
        assert(!(s.w[t + 3] & 1)); // That would be Y tiles, or nothing.
        assert(!tiled || (!(a.Offset & 4095) && pitch % 512 == 0));
    }
    size_t last() const { return a.Offset + place(tiled, pitch, width * cpp - 1, height - 1) + 1; }
    size_t at(ULONG x, ULONG y) const
    {
        assert(x < width && y < height);
        return a.Offset + place(tiled, pitch, x * cpp, y);
    }
};

// One primitive. Only what scales a source changes the target, and always with a plain copy. Text is not drawn, but it has to
// find the old pixels of the target in its first map.
static void draw4(std::vector<Memory>& m, const Stream4& s, ULONG buffers, ULONG pointers, ULONG binding, ULONG primitive, bool copy)
{
    const auto& w = s.w;
    const ULONG count = w[primitive + 1];
    const IGFX_EXEC_RELOC& corners = s.at(buffers + 2);
    assert(corners.Buffer == IGFX_EXEC_STATE && count && count % 3 == 0 && w[buffers + 3] >= count - 1);
    const UINT32* v = &w[s.tables + corners.Offset / 4];
    const UINT32* in = &w[s.state(buffers + 6)];
    assert(!in[0] && !in[1] && !in[2] && !in[3]);
    in += 4;

    const ULONG wm = s.state(pointers + 5), cc = s.state(pointers + 6), vs = s.state(pointers + 1), sf = s.state(pointers + 4);
    assert((w[wm + 5] >> 19 & 1) && w[cc + 3] <= 1u << 12 && !(w[vs + 6] & 1) && w[sf + 6] == 1u << 29);
    const ULONG table = s.tables + w[binding + 5] / 4, maps = (w[wm + 1] >> 18) - 1;
    ++drawn;
    assert(maps >= 1 && maps <= 3);
    for (ULONG i = 0; i <= maps; ++i)
    {
        const Table4 t(s, s.tables + w[table + i] / 4);
        assert(t.width * t.cpp <= t.pitch && t.last() <= m[t.a.Buffer].s.Size);
        assert(!i == !!(t.a.Flags & IGFX_EXEC_WRITE));
    }
    const Table4 to(s, s.tables + w[table] / 4), from(s, s.tables + w[table + 1] / 4);

    for (ULONG n = 0; n < count; n += 3, v += 6)
    {
        const LONG x1 = (LONG)number(v[0]), y1 = (LONG)number(v[1]), x0 = (LONG)number(v[2]), y0 = (LONG)number(v[5]);
        assert(number(v[3]) == y1 && number(v[4]) == x0 && x0 < x1 && y0 < y1 && x0 >= 0 && y0 >= 0);
        assert(x1 <= (LONG)m[to.a.Buffer].s.Width && y1 <= (LONG)m[to.a.Buffer].s.Height);
        if (primitive < counted) covered += (x1 - x0) * (y1 - y0);
        for (LONG y = y0; copy && y < y1; ++y)
            for (LONG x = x0; x < x1; ++x)
            {
                // As in tools/gen4-gdi-shaders.c
                float a = (float)x - number(in[4]), b = (float)y - number(in[5]);
                if (turned) std::swap(a, b);
                a *= number(in[0]); b *= number(in[1]);
                a += number(in[2]); b += number(in[3]);
                // The sampler clamps and then takes the texel in which the place lies. The program aims at its center.
                a = (floorf(a) + 0.5f) * number(in[6]) * from.width; b = (floorf(b) + 0.5f) * number(in[7]) * from.height;
                assert(a >= 0 && b >= 0 && fabsf(a - floorf(a) - 0.5f) < 0.01f && fabsf(b - floorf(b) - 0.5f) < 0.01f);
                const LONG sx = min((LONG)a, (LONG)from.width - 1), sy = min((LONG)b, (LONG)from.height - 1);
                ULONG color = 0;
                memcpy(&color, &m[from.a.Buffer].bytes.at(from.at(sx, sy)), from.cpp);
                color = convert(color, from.word >> 18 & 0x1ff, to.word >> 18 & 0x1ff);
                memcpy(&m[to.a.Buffer].bytes.at(to.at(x, y)), &color, to.cpp);
            }
        for (LONG y = y0; maps > 1 && y < y1; ++y)
            for (LONG x = x0; x < x1; ++x)
                assert(!memcmp(&m[from.a.Buffer].bytes.at(from.at(x - (LONG)number(in[4]), y - (LONG)number(in[5]))), &m[to.a.Buffer].bytes.at(to.at(x, y)), 4));
    }
}

static void execute4(std::vector<Memory>& m, const Stream4& s, bool copy)
{
    ULONG buffers = 0, pointers = 0, binding = 0;
    for (ULONG i = 0; i < s.commands;)
    {
        const ULONG h = s.w[i], op = h >> 16;
        if (h >> 29 == 2)
        {
            const ULONG n = (h & 0xff) + 2;
            Sink one = { m, 8, 2, std::vector<ULONG>(s.w.begin() + i, s.w.begin() + i + n), { s.at(i + 4) } };
            if (n == 8) one.r.push_back(s.at(i + 7));
            execute(m, one);
            i += n;
            continue;
        }
        if (op == 0x7808) buffers = i;
        if (op == 0x7800) pointers = i;
        if (op == 0x7801) binding = i;
        if (op == 0x7B00) draw4(m, s, buffers, pointers, binding, i, copy);
        i += h >> 29 == 0 || op == 0x6104 || op == 0x6904 || op == 0x680B || op == 0x780B ? 1 : (h & 0xff) + 2;
    }
}

// A present, or without one a command
static INTEL_GDI_RESULT pass4(std::vector<Memory>& m, const DXGK_RENDERKM_COMMAND& c, ULONG& progress, bool& empty,
                              const INTEL_GDI_PRESENT* present = NULL)
{
    Sink4 k({ m, 130 + rnd(600), 6 + rnd(30), {}, {} }, 1040 + rnd(3000), 16 + rnd(60));
    GEN4_GDI_WRITER<Sink4> writer(k, chip == GEN4_4SERIES);
    INTEL_GDI_RESULT result = present ? writer.Present(*present, progress) : writer.Command(c, progress);
    turned = present && (present->Turn & 1);
    // The same drawing again, as far as there is space, uses the same programs. It changes nothing.
    counted = (ULONG)k.w.size();
    if (!present && result == INTEL_GDI_DONE && c.OpCode != DXGK_GDIOP_COLORFILL && c.OpCode != DXGK_GDIOP_BITBLT && rnd(2))
    {
        ULONG again = 0;
        writer.Command(c, again);
    }
    empty = k.w.empty();
    if (empty || result == INTEL_GDI_BAD) return result;
    const Stream4 s(k);
    std::vector<INTEL_EXEC_BUFFER> buffers;
    for (const auto& x : m) buffers.push_back({ x.s.Size, 1 });
    GEN4_EXEC_VALIDATOR v = {};
    v.Is4Series = chip == GEN4_4SERIES;
    v.OwnKernels = true;
    UINT32 bad;
    if (!v.Run(s.w.data(), s.commands, s.tables, (UINT32)k.t.size(), s.r.data(), (UINT32)s.r.size(), buffers.data(), (UINT32)buffers.size(), &bad))
    {
        printf("op %d: word %u of %u rejected: %08x %08x\n", c.OpCode, bad, s.commands, s.w[bad], s.w[bad + 1]);
        assert(false);
    }
    execute4(m, s, present || c.OpCode != DXGK_GDIOP_CLEARTYPEBLEND);
    return result;
}

static void run(std::vector<Memory>& m, const DXGK_RENDERKM_COMMAND& c, INTEL_GDI_RESULT expected = INTEL_GDI_DONE)
{
    ULONG progress = 0, guard = 0;
    INTEL_GDI_RESULT result;
    do
    {
        assert(++guard < 5000);
        // Small buffers force several passes.
        if (chip != GEN3)
        {
            bool empty;
            result = pass4(m, c, progress, empty);
            if (result == INTEL_GDI_BAD) break;
            if (empty) { assert(result == INTEL_GDI_DONE); break; }
            continue;
        }
        Sink k = { m, 300 + rnd(400), 6 + rnd(30), {}, {} };
        GEN3_GDI_WRITER<Sink> writer(k);
        result = writer.Command(c, progress);
        if (result == INTEL_GDI_BAD) break;
        if (k.w.empty()) { assert(result == INTEL_GDI_DONE); break; }
        std::vector<INTEL_EXEC_BUFFER> buffers;
        for (const auto& s : m) buffers.push_back({ s.s.Size, 1 });
        std::vector<UINT32> words(k.w.begin(), k.w.end());
        GEN3_EXEC_VALIDATOR v;
        v.AnyRop = true;
        UINT32 bad;
        if (!v.Run(words.data(), (UINT32)words.size(), k.r.data(), (UINT32)k.r.size(), buffers.data(),
                   (UINT32)buffers.size(), &bad))
        {
            printf("op %d: word %u of %zu rejected: %08x %08x\n", c.OpCode, bad, words.size(), words[bad], words[bad + 1]);
            assert(false);
        }
        execute(m, k);
    } while (result == INTEL_GDI_FULL);
    assert(result == expected);
}

// Disjoint rectangles in bands, in random order. Some touch or cross the edges.
static std::vector<RECT> region(LONG w, LONG h)
{
    std::vector<RECT> out;
    for (LONG y = (LONG)rnd(8); y < h;)
    {
        const LONG bottom = y + 1 + (LONG)rnd(12);
        for (LONG x = (LONG)rnd(8); x < w;)
        {
            const LONG right = x + 1 + (LONG)rnd(30);
            out.push_back({ x, y, right, bottom });
            x = right + (LONG)rnd(10);
        }
        y = bottom + (LONG)rnd(4);
    }
    for (size_t i = out.size(); i > 1; --i) std::swap(out[i - 1], out[rnd((ULONG)i)]);
    return out;
}

static LONG area(const std::vector<RECT>& rects, const RECT& bound, LONG w, LONG h)
{
    LONG n = 0;
    for (const RECT& r : rects)
    {
        const LONG x = min(min(r.right, bound.right), w) - max(max(r.left, bound.left), 0);
        const LONG y = min(min(r.bottom, bound.bottom), h) - max(max(r.top, bound.top), 0);
        if (x > 0 && y > 0) n += x * y;
    }
    return n;
}

static void fills()
{
    static const UCHAR rops[] = { 0, 0xf0, 0x5a, 0xa5, 0x55, 0xa0, 0xfa };
    for (int n = 0; n < 200; ++n)
    {
        const ULONG bpp = n % 5 ? 32 : 8;
        const bool tiled = tiles();
        std::vector<Memory> m = { surface(0, 1 + rnd(tiled ? 400 : 120), 1 + rnd(90), bpp, false, tiled) };
        auto want = m[0].bytes;
        const LONG w = m[0].s.Width, h = m[0].s.Height;
        auto rects = region(w, h);
        DXGK_RENDERKM_COMMAND c = {};
        c.OpCode = DXGK_GDIOP_COLORFILL;
        auto& a = c.Command.ColorFill;
        a.DstRect = { (LONG)rnd(20) - 10, (LONG)rnd(20) - 10, w + 5 - (LONG)rnd(10), h + 5 - (LONG)rnd(10) };
        a.NumSubRects = (UINT)rects.size();
        a.pSubRects = rects.data();
        a.Color = rnd(0x1000000) * 0x101;
        a.Rop = (WORD)(1 + rnd(7));
        a.Rop3 = (WORD)rnd(256);
        const ULONG rop = a.Rop == 7 ? a.Rop3 : rops[a.Rop];
        for (const RECT& r : rects)
            for (LONG y = max(max(r.top, a.DstRect.top), 0); y < min(min(r.bottom, a.DstRect.bottom), h); ++y)
                for (LONG x = max(max(r.left, a.DstRect.left), 0); x < min(min(r.right, a.DstRect.right), w); ++x)
                    for (ULONG b = 0; b < bpp / 8; ++b)
                    {
                        UCHAR& d = want[m[0].at(x * bpp / 8 + b, y)];
                        // The model has no source, so its bits read as zero.
                        d = (UCHAR)rop3(rop, a.Color >> 8 * b, 0, d);
                    }
        run(m, c);
        assert(m[0].bytes == want);
    }
}

// Overlapping copies must behave as if the whole source had been read first.
static void copies()
{
    drawn = 0;
    for (int n = 0; n < 400; ++n)
    {
        const bool same = n & 1;
        const bool tiled = tiles();
        const ULONG w = 40 + rnd(tiled ? 700 : 100), h = 40 + rnd(tiled ? 160 : 80), bpp = n % 7 ? 32 : 8;
        std::vector<Memory> m = { surface(0, w, h, bpp, false, tiled), surface(1, w, h, bpp, n % 3 == 0, n % 3 && tiles()) };
        const UINT from = same ? 0 : 1;
        const std::vector<UCHAR> source = m[from].bytes;
        auto want = m[0].bytes;
        const LONG dx = (LONG)rnd(41) - 20, dy = (LONG)rnd(41) - 20;
        DXGK_RENDERKM_COMMAND c = {};
        c.OpCode = DXGK_GDIOP_BITBLT;
        auto& a = c.Command.BitBlt;
        const LONG left = max(dx, 0), top = max(dy, 0);
        a.DstRect = { left, top, (LONG)w + min(dx, 0), (LONG)h + min(dy, 0) };
        a.SrcRect = { a.DstRect.left - dx, a.DstRect.top - dy, a.DstRect.right - dx, a.DstRect.bottom - dy };
        a.SrcAllocationIndex = from;
        auto rects = rnd(3) ? region(w, h) : std::vector<RECT>{ { 0, 0, (LONG)w, (LONG)h } };
        a.NumSubRects = (UINT)rects.size();
        a.pSubRects = rects.data();
        a.Rop = (WORD)(same ? 1 : 1 + rnd(5));
        a.Rop3 = 0x99;
        a.SrcPitch = m[from].s.CallerPitch ? m[from].s.Pitch : 12; // Ignored for driver-defined layouts
        static const UCHAR rops[] = { 0, 0xcc, 0x66, 0x88, 0xee, 0x99 };
        for (const RECT& r : rects)
            for (LONG y = max(r.top, a.DstRect.top); y < min(r.bottom, a.DstRect.bottom); ++y)
                for (LONG x = max(r.left, a.DstRect.left); x < min(r.right, a.DstRect.right); ++x)
                    for (ULONG b = 0; b < bpp / 8; ++b)
                    {
                        UCHAR& d = want[m[0].at(x * bpp / 8 + b, y)];
                        d = (UCHAR)rop3(rops[a.Rop], 0, source[m[from].at((x - dx) * bpp / 8 + b, y - dy)], d);
                    }
        run(m, c);
        assert(m[0].bytes == want);
    }
    assert(!drawn == (chip == GEN3)); // Some are large enough for the 3D pipeline.
}

// Staging memory: a narrow pitch, with rectangles starting past the end of a row.
static void packed()
{
    for (int n = 0; n < 200; ++n)
    {
        const ULONG bpp = n % 6 ? 32 : 8, cpp = bpp / 8;
        std::vector<Memory> m = { surface(0, 200, 150, bpp, false, tiles()), surface(1, 1280, 720, bpp, true) };
        const LONG w = 1 + rnd(70), h = 1 + rnd(40);
        const ULONG pitch = (w * cpp + 3 + 63) & ~63u;
        const ULONG start = rnd(m[1].s.Size - pitch * h) & ~(cpp == 4 ? 3u : 0u);
        const LONG top = start / pitch - (start / pitch ? rnd(start / pitch > 5 ? 5 : 1) : 0);
        const LONG left = (start - top * pitch) / cpp;
        RECT there = { left, top, left + w, top + h }, here = { 30, 20, 30 + w, 20 + h };
        const bool back = n & 1;
        DXGK_RENDERKM_COMMAND c = {};
        c.OpCode = DXGK_GDIOP_BITBLT;
        c.Command.BitBlt = { back ? here : there, back ? there : here, back ? 0u : 1u, back ? 1u : 0u, 1,
                             back ? &there : &here, 1, 0, back ? 0 : pitch, back ? pitch : 0 };
        auto want = m[back].bytes;
        for (LONG y = 0; y < h; ++y)
            for (ULONG b = 0; b < w * cpp; ++b)
            {
                const size_t far_ = start + y * pitch + b, near_ = m[0].at(30 * cpp + b, 20 + y);
                want[back ? far_ : near_] = m[!back].bytes[back ? near_ : far_];
            }
        run(m, c);
        assert(m[back].bytes == want);
    }
}

static void draws()
{
    for (int n = 0; n < 400; ++n)
    {
        const ULONG w = 40 + rnd(200), h = 40 + rnd(200);
        // The coverage of text, surface 1 in every fourth round, never has tiles.
        const bool toTiles = tiles(), fromTiles = (n & 3) != 3 && tiles();
        std::vector<Memory> m = { surface(0, w, h, 32, false, toTiles), surface(1, w, h, 32, n % 2 == 0 && !fromTiles, fromTiles),
                                  surface(2, w, h, 32, false), surface(3, 512, 16, 8, false) };
        auto rects = region(w, h);
        const LONG l = rnd(w - 8), t = rnd(h - 8);
        const RECT src = { l, t, l + 1 + (LONG)rnd(w - l), t + 1 + (LONG)rnd(h - t) };
        RECT dst = { (LONG)rnd(60) - 30, (LONG)rnd(60) - 30 };
        dst.right = dst.left + 1 + rnd(400);
        dst.bottom = dst.top + 1 + rnd(400);
        DXGK_RENDERKM_COMMAND c = {};
        switch (n % 4)
        {
        case 0:
            c.OpCode = DXGK_GDIOP_STRETCHBLT;
            c.Command.StretchBlt = { src, dst, 0, 1, (UINT)rects.size(), rects.data() };
            c.Command.StretchBlt.SrcPitch = m[1].s.Pitch;
            break;
        case 1:
            c.OpCode = DXGK_GDIOP_ALPHABLEND;
            c.Command.AlphaBlend = { src, dst, 1, 0, (UINT)rects.size(), rects.data(), (BYTE)rnd(256),
                                     (BOOLEAN)rnd(2), m[1].s.Pitch };
            break;
        case 2:
            c.OpCode = DXGK_GDIOP_TRANSPARENTBLT;
            c.Command.TransparentBlt = { src, dst, 1, 0, rnd(0x1000000), (UINT)rects.size(), rects.data() };
            c.Command.TransparentBlt.Flags.HonorAlpha = rnd(2);
            c.Command.TransparentBlt.SrcPitch = m[1].s.Pitch;
            break;
        case 3:
            c.OpCode = DXGK_GDIOP_CLEARTYPEBLEND;
            dst = { 0, 0, (LONG)w, (LONG)h };
            c.Command.ClearTypeBlend = { dst, 2, 3, 1, 0, 0, 0, 0x123456, n % 8 == 3 ? rnd(16) : 0xffffffffu,
                                         (UINT)rects.size(), rects.data(), m[1].s.Pitch, 0x654321 };
            break;
        }
        covered = 0;
        auto want = m[0].bytes;
        if (n % 4 != 3 && chip != GEN3)
        {
            const LONG sw = src.right - src.left, sh = src.bottom - src.top, tw = dst.right - dst.left, th = dst.bottom - dst.top;
            for (const RECT& r : rects)
                for (LONG y = max(max(r.top, dst.top), 0); y < min(min(r.bottom, dst.bottom), (LONG)h); ++y)
                    for (LONG x = max(max(r.left, dst.left), 0); x < min(min(r.right, dst.right), (LONG)w); ++x)
                    {
                        const LONG sx = src.left + (2 * (x - dst.left) + 1) * sw / (2 * tw), sy = src.top + (2 * (y - dst.top) + 1) * sh / (2 * th);
                        memcpy(&want[m[0].at(x * 4, y)], &m[1].bytes[m[1].at(sx * 4, sy)], 4);
                    }
        }
        run(m, c);
        assert((LONG)covered == area(rects, dst, w, h));
        if (chip != GEN3) assert(m[0].bytes == want);
    }
}

// Presents at any scale, on a turned screen and back from it, and between formats. The expected picture is made the
// other way round: for each pixel that the user sees, it looks for the place on the target.
static void presents()
{
    static const ULONG formats[] = { 0, INTEL_MAP_RGB565, INTEL_MAP_ARGB1555 };
    for (int n = 0; n < 1200; ++n)
    {
        const ULONG turn = n & 3, toFormat = formats[rnd(2)], fromFormat = formats[rnd(3)];
        const ULONG w = 40 + rnd(200), h = 40 + rnd(200), sw = 40 + rnd(200), sh = 40 + rnd(200);
        const bool toTiles = tiles(), fromTiles = tiles();
        std::vector<Memory> m = { surface(0, w, h, toFormat ? 16 : 32, false, toTiles), surface(1, sw, sh, fromFormat ? 16 : 32, false, fromTiles) };
        const LONG seenW = turn & 1 ? h : w, seenH = turn & 1 ? w : h;
        const auto rects = region(seenW, seenH);
        const LONG l = rnd(sw - 8), t = rnd(sh - 8);
        const RECT src = { l, t, l + 1 + (LONG)rnd(sw - l), t + 1 + (LONG)rnd(sh - t) };
        RECT dst = { (LONG)rnd(60) - 30, (LONG)rnd(60) - 30 };
        const bool same = rnd(3) == 0;
        dst.right = dst.left + (same ? src.right - src.left : 1 + rnd(400));
        dst.bottom = dst.top + (same ? src.bottom - src.top : 1 + rnd(400));
        INTEL_GDI_PRESENT p = { 0, 1, toFormat, fromFormat, src, IntelTurnRect(dst, turn, w, h), turn, rects.data(), (UINT)rects.size(), turn };
        std::vector<RECT> placed;
        if (n & 4) // The caller may also have placed the rectangles already.
        {
            for (const RECT& r : rects) placed.push_back(IntelTurnRect(r, turn, w, h));
            p.Rects = placed.data();
            p.RectTurn = 0;
        }
        const ULONG cpp = toFormat ? 2 : 4, fromCpp = fromFormat ? 2 : 4;
        const auto code = [](ULONG f) { return f == INTEL_MAP_RGB565 ? 0x100u : f ? 0x102u : 0xC0u; };
        const LONG fw = src.right - src.left, fh = src.bottom - src.top, tw = dst.right - dst.left, th = dst.bottom - dst.top;
        auto want = m[0].bytes;
        for (const RECT& r : rects)
            for (LONG y = max(max(r.top, dst.top), 0); y < min(min(r.bottom, dst.bottom), seenH); ++y)
                for (LONG x = max(max(r.left, dst.left), 0); x < min(min(r.right, dst.right), seenW); ++x)
                {
                    const LONG sx = src.left + (2 * (x - dst.left) + 1) * fw / (2 * tw), sy = src.top + (2 * (y - dst.top) + 1) * fh / (2 * th);
                    const RECT at = IntelTurnRect(RECT{ x, y, x + 1, y + 1 }, turn, w, h);
                    ULONG color = 0;
                    memcpy(&color, &m[1].bytes[m[1].at(sx * fromCpp, sy)], fromCpp);
                    color = convert(color, code(fromFormat), code(toFormat));
                    memcpy(&want[m[0].at(at.left * cpp, at.top)], &color, cpp);
                }
        covered = 0;
        ULONG progress = 0, guard = 0;
        INTEL_GDI_RESULT result;
        do
        {
            assert(++guard < 5000);
            bool empty;
            result = pass4(m, {}, progress, empty, &p);
            assert(result != INTEL_GDI_BAD);
        } while (result == INTEL_GDI_FULL);
        assert((LONG)covered == area(rects, dst, seenW, seenH));
        if (m[0].bytes != want)
        {
            printf("present %d: turn %lu, formats %lx to %lx, tiles %d to %d, %ldx%ld to %ldx%ld\n", n, turn, fromFormat, toFormat, fromTiles, toTiles, fw, fh, tw, th);
            assert(false);
        }
    }
}

// What a present must not read, and what it has to accept although there is nothing to draw
static void edges()
{
    // 90 pixels take 360 bytes, but a row has 384.
    std::vector<Memory> m = { surface(0, 64, 64, 32, false), surface(1, 90, 64, 32, false) };
    const RECT all = { 0, 0, 64, 64 };
    const INTEL_GDI_PRESENT good = { 0, 1, 0, 0, all, all, 1, &all, 1, 1 };
    const auto result = [&](const INTEL_GDI_PRESENT& p) { ULONG progress = 0; bool empty; return pass4(m, {}, progress, empty, &p); };
    INTEL_GDI_PRESENT p = good;
    p.From = { 0, 0, 90, 64 };
    ULONG progress = 0;
    bool empty;
    while (pass4(m, {}, progress, empty, &p) == INTEL_GDI_FULL) {}
    assert(progress == 1);
    p.From.right = 91;
    assert(result(p) == INTEL_GDI_BAD);
    p.From = { 0, 1, 64, 65 };
    assert(result(p) == INTEL_GDI_BAD);
    p = good;
    p.Src = 0; // Onto itself
    assert(result(p) == INTEL_GDI_BAD);
    p = good;
    p.SrcFormat = INTEL_MAP_RGB565; // The surface has 32 bits.
    assert(result(p) == INTEL_GDI_BAD);
    p = good;
    p.Count = 0;
    assert(result(p) == INTEL_GDI_DONE);
    p = good;
    p.To.bottom = 0;
    assert(result(p) == INTEL_GDI_DONE);
}

// The records of plain presents, which the blitter does without a stream
static void records()
{
    for (int n = 0; n < 400; ++n)
    {
        const bool rgb565 = n % 5 == 0, copy = n & 1;
        const ULONG cpp = rgb565 ? 2 : 4;
        std::vector<Memory> m = { surface(0, 40 + rnd(500), 40 + rnd(80), cpp * 8, false, tiles()), surface(1, 40 + rnd(500), 40 + rnd(80), cpp * 8, false, tiles()) };
        static INTEL_BLT b;
        memset(&b, 0, sizeof(b));
        b.Magic = INTEL_BLT_MAGIC;
        b.Copy = copy ? INTEL_BLT_COPY : 0;
        b.Color = rnd(0x1000000) * 0x101;
        INTEL_BLT_SURFACE* sides[] = { &b.Dst, &b.Src };
        for (int i = 0; i < 2; ++i) *sides[i] = { i * 0x1000000u, m[i].s.Size, m[i].s.Pitch, m[i].s.Width, m[i].s.Height, rgb565 ? INTEL_MAP_RGB565 : 0u, m[i].s.Tiled };
        const LONG w = min(m[0].s.Width, m[1].s.Width), h = min(m[0].s.Height, m[1].s.Height), x = rnd(30), y = rnd(30);
        auto want = m[0].bytes;
        const ULONG color = rgb565 ? Gen3Rgb565(b.Color) : b.Color;
        for (const RECT& r : region(w - x, h - y))
        {
            if (b.Count == INTEL_BLT_MAX_RECTS) break;
            const RECT c = { r.left, r.top, min(r.right, w - x), min(r.bottom, h - y) };
            b.Rects[b.Count++] = { (ULONG)c.left, (ULONG)c.top, (ULONG)c.right, (ULONG)c.bottom, (ULONG)(c.left + x), (ULONG)(c.top + y) };
            for (LONG row = c.top; row < c.bottom; ++row)
                for (LONG i = c.left; i < c.right; ++i)
                    memcpy(&want[m[0].at(i * cpp, row)], copy ? &m[1].bytes[m[1].at((i + x) * cpp, row + y)] : (const UCHAR*)&color, cpp);
        }
        assert(IntelBltValid(b, 0x2000000));
        for (ULONG i = 0; i < b.Count; ++i)
        {
            ULONG packet[8];
            const ULONG words = chip == GEN3 ? Gen3EncodeBlt(b, i, 0, packet) : Gen4EncodeBlt(b, i, 0, packet);
            assert(words == (copy ? 8u : 6u) && packet[4] == b.Dst.Offset && (!copy || packet[7] == b.Src.Offset));
            Sink one = { m, 8, 2, std::vector<ULONG>(packet, packet + words), { { 4, 0, 0, 0 } } };
            if (copy) one.r.push_back({ 7, 1, 0, 0 });
            execute(m, one);
        }
        assert(m[0].bytes == want);

        // What a submission must not do to the memory behind a surface with tiles
        for (int i = 0; i <= (copy ? 1 : 0); ++i)
        {
            INTEL_BLT_SURFACE& s = *sides[i];
            const INTEL_BLT_SURFACE good = s;
            if (!good.Tiled) continue;
            s.Size -= 4096;
            assert(!IntelBltValid(b, 0x2000000)); // The last row of tiles is not complete.
            s = good;
            s.Offset += 2048;
            assert(!IntelBltValid(b, 0x2000000));
            s = good;
            s.Pitch -= 256;
            assert(!IntelBltValid(b, 0x2000000));
            s = good;
            s.Width = s.Pitch / cpp + 1;
            assert(!IntelBltValid(b, 0x2000000));
            s = good;
        }
        if (b.Dst.Tiled || (copy && b.Src.Tiled))
        {
            b.Copy = INTEL_BLT_STRETCH; // Gen 3 would read the tiles as rows.
            b.From = { 0, 0, 8, 8 };
            b.To = { 0, 0, (LONG)b.Dst.Width, (LONG)b.Dst.Height };
            assert(!IntelBltValid(b, 0x2000000));
            b.Dst.Tiled = b.Src.Tiled = 0;
            assert(IntelStretchValid(b));
        }
    }
}

// Which windows get tiles, and what a program may say about its own
static void layouts()
{
    assert(IntelWindowTilePitch(129, 8, 32) == 1024 && IntelWindowTilePitch(1024, 768, 32) == 4096 && IntelWindowTilePitch(1025, 768, 32) == 4608);
    assert(IntelWindowTilePitch(8192, 8192, 32) == INTEL_TILED_PITCH);
    assert(!IntelWindowTilePitch(8193, 100, 32) && !IntelWindowTilePitch(100, 8193, 32) && !IntelWindowTilePitch(0xffffffff, 100, 32));
    assert(!IntelWindowTilePitch(128, 100, 32) && !IntelWindowTilePitch(500, 7, 32) && !IntelWindowTilePitch(500, 500, 16) && !IntelWindowTilePitch(0, 0, 32));
    for (ULONG w = 129; w <= 8192; w += 61)
        for (ULONG h = 8; h <= 8192; h += 997)
            assert(IntelTilesValid(w, h, 4, IntelWindowTilePitch(w, h, 32), IntelWindowTilePitch(w, h, 32) * ((h + 7) & ~7u)));
    assert(IntelTilesValid(256, 9, 4, 1024, 16384) && !IntelTilesValid(256, 9, 4, 1024, 16383) && !IntelTilesValid(257, 9, 4, 1024, 16384));
    assert(!IntelTilesValid(0, 9, 4, 1024, 16384) && !IntelTilesValid(1, 0, 4, 1024, 16384) && !IntelTilesValid(1, 1, 4, 0, 16384));
    assert(!IntelTilesValid(1, 1, 4, 768, 16384) && !IntelTilesValid(1, 1, 4, 33280, 0xffffffff) && !IntelTilesValid(0x80000001, 1, 4, 512, 0xffffffff));
    assert(!IntelTilesValid(1, 0xffffffff, 4, 512, 0xffffffff));
}

static void refusals()
{
    std::vector<Memory> m = { surface(0, 64, 64, 32, false), surface(1, 64, 64, 32, true) };
    RECT all = { 0, 0, 64, 64 }, outside = { 1, 0, 65, 64 };
    DXGK_RENDERKM_COMMAND c = {};
    c.OpCode = DXGK_GDIOP_BITBLT;
    c.Command.BitBlt = { outside, all, 1, 0, 1, &all, 1, 0, 256, 256 };
    run(m, c, INTEL_GDI_BAD);
    c.Command.BitBlt = { all, all, 9, 0, 1, &all, 1, 0, 256, 256 };
    run(m, c, INTEL_GDI_BAD);
    c.Command.BitBlt = { all, all, 1, 0, 1, &all, 1, 0, 512, 256 }; // Twice the memory
    run(m, c, INTEL_GDI_BAD);
    c.OpCode = DXGK_GDIOP_ESCAPE;
    run(m, c);
    if (chip == GEN3) return;

    // Tiles that the memory does not have, and coverage for text in tiles
    m = { surface(0, 200, 64, 32, false, true), surface(1, 200, 64, 32, false, true), surface(2, 200, 64, 32, false), surface(3, 512, 16, 8, false) };
    c.OpCode = DXGK_GDIOP_STRETCHBLT;
    c.Command.StretchBlt = { all, all, 0, 1, 1, &all };
    run(m, c);
    for (int i = 0; i < 2; ++i)
    {
        m[i].s.Size -= 4096;
        c.Command.StretchBlt.SrcRect.bottom = i ? 64 : 8;
        run(m, c, INTEL_GDI_BAD);
        m[i].s.Size += 4096;
    }
    c.OpCode = DXGK_GDIOP_CLEARTYPEBLEND;
    c.Command.ClearTypeBlend = { all, 2, 3, 1, 0, 0, 0, 0x123456, 3, 1, &all, 0, 0x654321 };
    run(m, c, INTEL_GDI_BAD);
    // A source that would only be too tall for a texture because it starts inside a tile
    m = { surface(0, 200, 64, 32, false, true), surface(1, 200, 8200, 32, false, true) };
    RECT tall = { 0, 1, 64, 8193 };
    c.OpCode = DXGK_GDIOP_STRETCHBLT;
    c.Command.StretchBlt = { tall, all, 0, 1, 1, &all };
    run(m, c, INTEL_GDI_BAD);
    tall = { 0, 8, 64, 8200 };
    c.Command.StretchBlt.SrcRect = tall;
    run(m, c);
}

int main()
{
    static_assert(sizeof(RECT) == 16, "layout");
    layouts();
    for (int i = GEN3; i <= GEN4_4SERIES; ++i)
    {
        chip = (decltype(chip))i;
        fills();
        copies();
        packed();
        draws();
        if (chip != GEN3) // Gen 3 has no streams for these.
        {
            presents();
            edges();
        }
        records();
        refusals();
    }
    puts("PASS GDI streams");
}
