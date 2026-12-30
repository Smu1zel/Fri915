// MS-PL. Host checks of the GDI acceleration streams (kmd/hw/gen3/gen3_gdi.hxx).
// Every stream goes through the command validator. Blits are also executed on a
// model of the blitter and compared with a plain software version.
#undef NDEBUG
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <winternl.h>
typedef struct _MDL MDL, *PMDL; // Kernel types the header mentions
#include <d3dkmddi.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../kmd/hw/gen3/gen3_gdi.hxx"
#include "../kmd/hw/gen3/gen3_exec.hxx"

struct Memory
{
    GEN3_GDI_SURFACE s;
    std::vector<UCHAR> bytes;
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
    bool Surface(UINT i, GEN3_GDI_SURFACE& s) const
    {
        if (i >= m.size()) return false;
        s = m[i].s;
        return true;
    }
};

static unsigned seed = 1;
static ULONG rnd(ULONG n) { seed = seed * 1103515245 + 12345; return (seed >> 8) % n; }

static Memory surface(ULONG id, ULONG w, ULONG h, ULONG bpp, bool staging)
{
    Memory m;
    m.s = { w, h, (w * bpp / 8 + 63) & ~63u, 0, bpp, id, staging };
    m.s.Size = (m.s.Pitch * h + 4095) & ~4095u;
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
            assert((h & 0x300000) == (cpp == 4 ? 0x300000u : 0));
            const IGFX_EXEC_RELOC& to = k.r[next++];
            auto& dst = m[to.Buffer].bytes;
            std::vector<UCHAR> from;
            if (copy)
            {
                const IGFX_EXEC_RELOC& at0 = k.r[next++];
                const auto& src = m[at0.Buffer].bytes;
                const ULONG x = k.w[i + 5] & 0xffff, y = k.w[i + 5] >> 16;
                for (ULONG row = 0; row < b - t; ++row)
                {
                    const size_t at = at0.Offset + (size_t)(y + row) * k.w[i + 6] + x * cpp;
                    from.insert(from.end(), src.begin() + at, src.begin() + at + (r - l) * cpp);
                }
            }
            size_t n = 0;
            for (ULONG row = t; row < b; ++row)
                for (ULONG c = l * cpp; c < r * cpp; ++c, ++n)
                {
                    UCHAR& d = dst[to.Offset + (size_t)row * (br13 & 0xffff) + c];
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

static void run(std::vector<Memory>& m, const DXGK_RENDERKM_COMMAND& c, GEN3_GDI_RESULT expected = GEN3_GDI_DONE)
{
    ULONG progress = 0, guard = 0;
    GEN3_GDI_RESULT result;
    do
    {
        assert(++guard < 5000);
        // Small buffers force several passes.
        Sink k = { m, 300 + rnd(400), 6 + rnd(30), {}, {} };
        GEN3_GDI_WRITER<Sink> writer(k);
        result = writer.Command(c, progress);
        if (result == GEN3_GDI_BAD) break;
        if (k.w.empty()) { assert(result == GEN3_GDI_DONE); break; }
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
    } while (result == GEN3_GDI_FULL);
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
        std::vector<Memory> m = { surface(0, 1 + rnd(120), 1 + rnd(90), bpp, false) };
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
                        UCHAR& d = want[y * m[0].s.Pitch + x * bpp / 8 + b];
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
    for (int n = 0; n < 400; ++n)
    {
        const bool same = n & 1;
        const ULONG w = 40 + rnd(100), h = 40 + rnd(80), bpp = n % 7 ? 32 : 8;
        std::vector<Memory> m = { surface(0, w, h, bpp, false), surface(1, w, h, bpp, n % 3 == 0) };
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
        auto rects = region(w, h);
        a.NumSubRects = (UINT)rects.size();
        a.pSubRects = rects.data();
        a.Rop = (WORD)(same ? 1 : 1 + rnd(5));
        a.Rop3 = 0x99;
        a.SrcPitch = m[from].s.CallerPitch ? m[from].s.Pitch : 12; // Ignored for driver-defined layouts
        static const UCHAR rops[] = { 0, 0xcc, 0x66, 0x88, 0xee, 0x99 };
        const ULONG pitch = m[0].s.Pitch;
        for (const RECT& r : rects)
            for (LONG y = max(r.top, a.DstRect.top); y < min(r.bottom, a.DstRect.bottom); ++y)
                for (LONG x = max(r.left, a.DstRect.left); x < min(r.right, a.DstRect.right); ++x)
                    for (ULONG b = 0; b < bpp / 8; ++b)
                    {
                        UCHAR& d = want[y * pitch + x * bpp / 8 + b];
                        d = (UCHAR)rop3(rops[a.Rop], 0, source[(y - dy) * pitch + (x - dx) * bpp / 8 + b], d);
                    }
        run(m, c);
        assert(m[0].bytes == want);
    }
}

// Staging memory: a narrow pitch, with rectangles starting past the end of a row.
static void packed()
{
    for (int n = 0; n < 200; ++n)
    {
        const ULONG bpp = n % 6 ? 32 : 8, cpp = bpp / 8;
        std::vector<Memory> m = { surface(0, 200, 150, bpp, false), surface(1, 1280, 720, bpp, true) };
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
                const size_t far_ = start + y * pitch + b, near_ = (20 + y) * m[0].s.Pitch + 30 * cpp + b;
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
        std::vector<Memory> m = { surface(0, w, h, 32, false), surface(1, w, h, 32, n % 2 == 0),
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
        run(m, c);
        assert((LONG)covered == area(rects, dst, w, h));
    }
}

static void refusals()
{
    std::vector<Memory> m = { surface(0, 64, 64, 32, false), surface(1, 64, 64, 32, true) };
    RECT all = { 0, 0, 64, 64 }, outside = { 1, 0, 65, 64 };
    DXGK_RENDERKM_COMMAND c = {};
    c.OpCode = DXGK_GDIOP_BITBLT;
    c.Command.BitBlt = { outside, all, 1, 0, 1, &all, 1, 0, 256, 256 };
    run(m, c, GEN3_GDI_BAD);
    c.Command.BitBlt = { all, all, 9, 0, 1, &all, 1, 0, 256, 256 };
    run(m, c, GEN3_GDI_BAD);
    c.Command.BitBlt = { all, all, 1, 0, 1, &all, 1, 0, 512, 256 }; // Twice the memory
    run(m, c, GEN3_GDI_BAD);
    c.OpCode = DXGK_GDIOP_ESCAPE;
    run(m, c);
}

int main()
{
    static_assert(sizeof(RECT) == 16, "layout");
    fills();
    copies();
    packed();
    draws();
    refusals();
    puts("PASS GDI streams");
}
