// MS-PL. Host checks for the general command stream validator.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <vector>
typedef unsigned int UINT32;
typedef unsigned short UINT16;
typedef unsigned char UINT8;
typedef int INT32;
#include "../kmd/hw/gen3/gen3_exec.hxx"

struct Stream
{
    std::vector<UINT32> w;
    std::vector<IGFX_EXEC_RELOC> r;
    // 0 unused, 1 color, 2 depth, 3 vertices, 4 texture (read only)
    std::vector<INTEL_EXEC_BUFFER> b = {{0, 0}, {65536, 1}, {65536, 1}, {4096, 0}, {16384, 0}};

    void emit(std::initializer_list<UINT32> l) { w.insert(w.end(), l); }
    void reloc(UINT32 buffer, UINT32 offset, UINT32 flags)
    {
        r.push_back({(UINT32)w.size(), buffer, offset, flags});
        w.push_back(0);
    }
    bool ok(bool tiles = false) const
    {
        UINT32 bad;
        GEN3_EXEC_VALIDATOR v;
        v.Tiles = tiles;
        return v.Run(w.data(), (UINT32)w.size(), r.data(), (UINT32)r.size(), b.data(), (UINT32)b.size(), &bad);
    }
};

// 64x64 targets at 256 bytes pitch, a 64x64 texture, five-word vertices.
static Stream scene(UINT32 xmax = 63, UINT32 ymax = 63)
{
    Stream s;
    s.emit({0x02000001, 0x7d070000, 0});
    s.emit({0x7d0407f0 | 6});
    s.reloc(3, 0, 0);
    s.emit({0x05050000, 0xfffffff0, 0, 0x00902040, 0, 0x000b000c}); // S1..S6: XYZ, one 2D coordinate, depth test and write
    s.emit({0x7d8e0001, 0x03000100});
    s.reloc(1, 0, IGFX_EXEC_WRITE);
    s.emit({0x7d8e0001, 0x07000100});
    s.reloc(2, 0, IGFX_EXEC_WRITE);
    s.emit({0x7d850000, 0x10880308});
    s.emit({0x7d000003, 1});
    s.reloc(4, 0, 0);
    s.emit({(63u << 21) | (63u << 10) | (3u << 7), 63u << 21});
    s.emit({0x7d010003, 1, 0, 0, 0});
    s.emit({0x7d050005, 0x190a3c00, 0, 0, 0x02203ca0, 0x01230000, 0});
    s.emit({0x7d800003, 0x40000000, 0, (ymax << 16) | xmax, 0});
    return s;
}

static void reject(Stream s, size_t word, UINT32 value)
{
    s.w[word] = value;
    assert(!s.ok());
}

int main()
{
    static_assert(sizeof(IGFX_EXEC_COMMAND) == 16 && sizeof(IGFX_EXEC_RELOC) == 16, "ABI mismatch");
    const Stream base = scene();
    assert(base.ok());

    // Indexed and sequential draws, with exact vertex bounds: 4096 / 20 = 204.8 vertices.
    Stream s = base;
    s.emit({0x7f820003, 0x00010000, 2});
    assert(s.ok());
    s.w.back() = 203;
    assert(s.ok());
    s.w.back() = 204;
    assert(!s.ok());
    // Whichever place in the list holds the largest index, it must be found.
    for (UINT32 count = 1; count <= 9; ++count)
        for (UINT32 at = 0; at < count; ++at)
            for (UINT32 index : {203u, 204u})
            {
                s = base;
                s.emit({0x7fa20000 | count}); // Points
                for (UINT32 i = 0; i < count; i += 2)
                    s.emit({(i == at ? index : 0) | (i + 1 == at ? index : 0) << 16});
                assert(s.ok() == (index == 203));
            }
    s = base;
    s.emit({0x7f800003, 201});
    assert(s.ok());
    s.w.back() = 202;
    assert(!s.ok());
    s.w.back() = 0xffffffff;
    assert(!s.ok());
    s = base;
    s.emit({0x7f820000}); // Zero count means an open-ended index list
    assert(!s.ok());

    // The words of every vertex format.
    assert(Gen3VertexWords(0xffffffff, 1 << 6) == 3 && Gen3VertexWords(0xffffffff, 2 << 6) == 4);
    assert(Gen3VertexWords(0xffffffff, 3 << 6) == 2 && Gen3VertexWords(0xffffffff, 4 << 6) == 3);
    for (UINT32 position : {0u, 5u, 6u, 7u}) assert(!Gen3VertexWords(0xffffffff, position << 6 | 1 << 10));
    for (UINT32 bit : {2u, 9u, 10u, 11u, 12u}) assert(Gen3VertexWords(0xffffffff, 1 << 6 | 1u << bit) == 4);
    for (UINT32 bit : {0u, 1u, 3u, 4u, 5u, 13u, 15u, 18u, 19u, 23u, 31u}) // Not part of the vertex
        assert(Gen3VertexWords(0xffffffff, 1 << 6 | 1u << bit) == 3);
    for (UINT32 unit = 0; unit < 8; ++unit)
        for (UINT32 kind = 0; kind < 16; ++kind)
        {
            static const UINT32 size[16] = {2, 3, 4, 1, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            const UINT32 words = Gen3VertexWords((0xffffffffu & ~(0xfu << unit * 4)) | kind << unit * 4, 1 << 6);
            assert(words == (kind == 15 ? 3 : size[kind] ? 3 + size[kind] : 0));
        }

    // Vertices of another size and incomplete primitives hang the GPU.
    for (UINT32 width = 1; width < 64; ++width)
    {
        s = base;
        s.w[5] = width << 24 | width << 16;
        s.emit({0x7f800003, 0});
        assert(s.ok() == (width == 5));
    }
    s = base; s.w[5] = 0x05080000; s.emit({0x7f800003, 0}); assert(s.ok()); // Gaps are fine
    for (UINT32 type = 0; type < 32; ++type)
        for (UINT32 count = 1; count <= 13; ++count)
        {
            const bool complete = type == 0 || type == 7 ? count % 3 == 0 : type < 5 ? count >= 3 :
                                  type == 5 ? count % 2 == 0 : type == 6 ? count >= 2 : type == 8;
            s = base;
            s.emit({0x7f800000 | type << 18 | count, 0});
            assert(s.ok() == complete);
            s = base;
            s.emit({0x7f820000 | type << 18 | count});
            for (UINT32 i = 0; i < (count + 1) / 2; ++i) s.emit({0});
            assert(s.ok() == complete);
            for (int odd = -1; odd <= 1; ++odd) // The vertices in the stream itself, one word more or less
            {
                const UINT32 words = count * 5 + odd;
                if (type == 0xa) continue;
                s = base;
                s.emit({0x7f000000 | type << 18 | (words - 1)});
                for (UINT32 i = 0; i < words; ++i) s.emit({0});
                assert(s.ok() == (complete && !odd));
            }
        }

    // A shader may only read textures of this stream, through samplers of this stream.
    {
        size_t shader = 0, sampler = 0, map = 0;
        while (base.w[shader] != 0x7d050005) ++shader;
        while (base.w[sampler] != 0x7d010003) ++sampler;
        while (base.w[map] != 0x7d000003) ++map;
        auto reads = [&](UINT32 instruction, UINT32 unit, UINT32 mapUnit, UINT32 samplerMask = 1, UINT32 mapMask = 1) {
            Stream t = base;
            t.w[shader + 4] = instruction << 24 | unit;
            t.w[sampler + 1] = samplerMask;
            t.w[sampler + 3] = mapUnit << 1 | 0xffffffe1u;
            t.w[map + 1] = mapMask;
            t.emit({0x7f800003, 0});
            return t.ok();
        };
        for (UINT32 instruction : {0x15u, 0x16u, 0x17u})
            for (UINT32 unit = 0; unit < 16; ++unit)
                for (UINT32 other = 0; other < 16; ++other)
                {
                    assert(reads(instruction, unit, other) == (!unit && !other));
                    assert(reads(instruction, unit, other, 1u << unit, 1u << other));
                    assert(reads(instruction, unit, other, 0x80, 0x20) == (unit == 7 && other == 5));
                }
        assert(reads(0x18, 5, 5) && reads(0x02, 5, 5)); // TEXKILL and MOV read none
        for (UINT32 surface = 0; surface < 8; ++surface)
        {
            s = base;
            s.w[map + 3] = 63u << 21 | 63u << 10 | surface << 7;
            assert(s.ok() == (surface && surface != 4));
        }
        s = base;
        for (size_t i = 0; i < 7; ++i) s.w[shader + i] = 0; // No shader
        s.emit({0x7f800003, 0});
        assert(!s.ok());
    }

    // Shaders: every first word that the hardware knows, and no more instructions than it has room for.
    {
        auto loads = [](UINT32 word, UINT32 times) {
            Stream t;
            t.emit({0x7d050000 | (3 * times - 1)});
            for (UINT32 i = 0; i < times; ++i) t.emit({word, 0, 0});
            return t.ok();
        };
        for (UINT32 op = 0; op < 256; ++op)
            for (UINT32 type = 0; type < 8; ++type)
                for (UINT32 number = 0; number < 32; ++number)
                {
                    const bool result = type == 0 ? number < 16 : type == 4 || type == 5 ? number == 0 : type == 6 && number < 3;
                    const bool input = type == 1 ? number <= 10 : type == 3 && number < 16;
                    const UINT32 word = op << 24 | type << 19 | number << 14;
                    assert(loads(word, 1) == (op < 0x19 ? result : op == 0x19 && input));
                    assert(loads(word | 1 << 22 | 0x3c00, 1) == loads(word, 1));
                }
        assert(loads(0x03003c00, 64) && !loads(0x03003c00, 65));
        assert(loads(0x15000000, 32) && !loads(0x15000000, 33));
        assert(loads(0x18000000, 32) && !loads(0x18000000, 33));
        assert(loads(0x19080c00, 27) && !loads(0x19080c00, 28));
    }
    // Drawing rectangle against the targets.    s = scene(64, 63); s.emit({0x7f800003, 0}); assert(!s.ok());
    s = scene(63, 255); s.emit({0x7f800003, 0}); assert(s.ok());
    s = scene(63, 256); s.emit({0x7f800003, 0}); assert(!s.ok());

    // Missing state, one packet at a time. Nothing may be inherited.
    s = base; s.emit({0x7f800003, 0});
    const Stream draw = s;
    assert(draw.ok());
    // A doubled row distance would leave the target, and unknown formats have no size.
    for (UINT32 vars : {0x1088030au, 0x10880309u, 0x10880b08u, 0x1088030cu})
    {
        s = draw;
        for (size_t at = 0; at < s.w.size(); ++at)
            if (s.w[at] == 0x7d850000u) { s.w[at + 1] = vars; break; }
        assert(!s.ok());
    }
    for (UINT32 header : {0x7d0407f6u, 0x7d850000u, 0x7d800003u})
    {
        s = draw;
        size_t at = 0;
        while (s.w[at] != header) ++at;
        size_t n = header == 0x7d0407f6u ? 8 : header == 0x7d850000u ? 2 : 5;
        for (size_t i = 0; i < n; ++i) s.w[at + i] = 0;
        if (header == 0x7d0407f6u) s.r.erase(s.r.begin());
        assert(!s.ok());
    }
    // Depth enabled without a depth buffer, then disabled.
    s = draw;
    size_t z = 0;
    while (s.w[z] != 0x07000100) ++z;
    s.w[z - 1] = s.w[z] = 0;
    s.r.erase(s.r.begin() + 2);
    assert(!s.ok());
    s.w[11 - 1] = 4; // S6: color writes only
    assert(s.w[4] == 0 && s.ok());
    s.w[10 - 1] = 4; // S5: stencil test
    assert(!s.ok());

    // Relocations: missing, extra, wrong word, wrong buffer, misaligned, out of range, read only.
    s = draw; s.r.pop_back(); assert(!s.ok());
    s = draw; s.r.push_back({(UINT32)s.w.size(), 1, 0, 0}); assert(!s.ok());
    for (size_t i = 0; i < draw.r.size(); ++i)
    {
        reject(draw, draw.r[i].Word, 0x900000);
        s = draw; s.r[i].Word++; assert(!s.ok());
        s = draw; s.r[i].Buffer = 0; assert(!s.ok());
        s = draw; s.r[i].Buffer = 5; assert(!s.ok());
        s = draw; s.r[i].Buffer = 0xffffffff; assert(!s.ok());
        s = draw; s.r[i].Offset = 1; assert(!s.ok());
        s = draw; s.r[i].Offset = 0xfffffffc; assert(!s.ok());
        s = draw; s.r[i].Flags = 2; assert(!s.ok());
    }
    s = draw; s.r[1].Flags = 0; assert(!s.ok());
    s = draw; s.r[1].Buffer = 4; assert(!s.ok());

    // Up to 16 textures and samplers, one mask bit each.
    for (UINT32 units : {8u, 9u, 16u, 17u})
    {
        s = base;
        s.emit({0x7d000000u | 3 * units, (1u << units) - 1});
        for (UINT32 i = 0; i < units; ++i)
        {
            s.reloc(4, 0, 0);
            s.emit({(63u << 21) | (63u << 10) | (3u << 7), 63u << 21});
        }
        const size_t sampler = s.w.size() + 1;
        s.emit({0x7d010000u | 3 * units, (1u << units) - 1});
        for (UINT32 i = 0; i < 3 * units; ++i) s.emit({0});
        s.emit({0x7f800003, 0});
        assert(s.ok() == (units <= 16));
        reject(s, sampler, 0x7f);
        if (units == 9) reject(s, sampler, 0x100ff);
        const size_t mask = base.w.size() + 1;
        reject(s, mask, 0x7f);                         // Fewer bits than maps
        reject(s, mask, ((1u << units) - 1) << 1 | 1); // More bits than maps
        if (units == 9) reject(s, mask, 0x100ff);   // No unit 16
        s.r.back().Offset = 0xfffffffc;
        assert(!s.ok());
    }

    // Tiled targets and textures, on chips that need no fence for them.
    {
        s = draw;
        size_t c = 0, m = 0;
        while (s.w[c] != 0x03000100) ++c;
        while (s.w[m] != 0x7d000003) ++m;
        const size_t depth = c + 3, ms3 = m + 3, ms4 = m + 4;
        assert(s.w[depth] == 0x07000100);
        auto tiled = [&](UINT32 bits, UINT32 pitch, UINT32 size) {
            Stream t = draw;
            t.w[c] = 0x03000000 | bits | pitch;
            t.b[1].Size = size;
            return t;
        };
        const UINT32 X = 1u << 22, Y = 3u << 21;
        // 64 rows are eight rows of X tiles or two of Y tiles.
        assert(tiled(X, 512, 32768).ok(true) && !tiled(X, 512, 32768).ok());
        assert(tiled(Y, 256, 16384).ok(true) && !tiled(Y, 256, 16384).ok());
        assert(!tiled(X, 512, 32767).ok(true) && !tiled(Y, 256, 16383).ok(true));
        assert(!tiled(X, 256, 65536).ok(true) && !tiled(X, 768, 65536).ok(true));
        assert(tiled(Y, 512, 65536).ok(true) && !tiled(Y, 384, 65536).ok(true)); // Powers of two
        assert(tiled(X, 1024, 65536).ok(true) && !tiled(X, 1536, 131072).ok(true));
        assert(!tiled(1u << 21, 512, 65536).ok(true)); // Y walk without tiles
        assert(!tiled(X | 1u << 23, 512, 65536).ok(true)); // Fence
        s = tiled(X, 512, 65536);
        s.r[1].Offset = 4096; assert(s.ok(true));
        s.r[1].Offset = 2048; assert(!s.ok(true));
        s.r[1].Offset = 32768; assert(s.ok(true));
        s.r[1].Offset = 36864; assert(!s.ok(true));
        // One row more needs another whole row of tiles.
        s = scene(63, 64); s.emit({0x7f800003, 0});
        s.w[c] = 0x03000000 | X | 512; s.w[depth] = 0x07000000 | Y | 256;
        s.b[1].Size = 9 * 4096; s.b[2].Size = 6 * 4096;
        assert(s.ok(true));
        s.b[1].Size -= 4; assert(!s.ok(true));
        s.b[1].Size += 4; s.b[2].Size -= 4; assert(!s.ok(true));

        s = draw;
        s.w[ms3] |= 3; assert(s.ok(true) && !s.ok()); // 256 bytes by 64 rows of Y tiles
        s.b[4].Size = 16383; assert(!s.ok(true));
        s.b[4].Size = 32768;
        s.w[ms3] ^= 1; assert(!s.ok(true)); // Half an X tile
        s.w[ms4] = 127u << 21; assert(s.ok(true));
        s.w[ms3] ^= 3; assert(!s.ok(true));
        s.w[ms3] ^= 6; assert(!s.ok(true)); // Fence
    }

    // Clear rectangles, and the unbounded zone initialisation form.
    s = base;
    s.emit({0x7d9c0005, 0x00010007, 0, 0, 0, 0, 0, 0x7f280005, 0, 0, 0, 0, 0, 0});
    assert(s.ok());
    reject(s, s.w.size() - 13, 0x00000007);
    reject(s, s.w.size() - 7, 0x7f340005);

    // Blits: exact fit, one row and one pixel too far, tiling, bad rops, source bounds.
    s = Stream();
    s.emit({0x54300004, 0x03f00100, 0, (256u << 16) | 64});
    s.reloc(1, 0, 1);
    s.emit({0});
    assert(s.ok());
    reject(s, 3, (257u << 16) | 64);
    reject(s, 3, (256u << 16) | 65);
    reject(s, 3, 0);
    reject(s, 0, 0x54300804);
    reject(s, 1, 0x03cc0100);
    reject(s, 1, 0x43f00100);
    s.r[0].Offset = 4; assert(!s.ok());
    s = Stream();
    s.emit({0x54f00006, 0x03cc0100, 0, (64u << 16) | 64});
    s.reloc(1, 0, 1);
    s.emit({0, 256});
    s.reloc(4, 0, 0);
    assert(s.ok());
    reject(s, 5, 1);
    reject(s, 5, 1u << 16);
    reject(s, 6, 0xff00);
    s.r[1].Buffer = 1; assert(s.ok());

    // Privileged, chained or unknown packets.
    for (UINT32 h : {0x18800080u, 0x18000000u, 0x05000000u, 0x01000000u, 0x01800004u, 0x10800001u,
                     0x11000001u, 0x12000001u, 0x7d070001u, 0x7d8f0000u, 0x7f240000u, 0x7f340005u,
                     0x20000000u, 0x80000000u, 0xffffffffu, 0x55000006u, 0x50000000u})
    {
        s = Stream();
        s.emit({h, 0, 0, 0, 0, 0, 0, 0});
        assert(!s.ok());
    }

    // Truncation, and every single-bit change of an address-free header or operand:
    // the validator must never read past the stream (run under /RTC1 and /fsanitize=address).
    for (size_t n = 0; n < draw.w.size(); ++n)
    {
        s = draw;
        s.w.resize(n);
        (void)s.ok();
    }
    for (size_t i = 0; i < draw.w.size(); ++i)
        for (int bit = 0; bit < 32; ++bit)
        {
            s = draw;
            s.w[i] ^= 1u << bit;
            (void)s.ok();
        }
    UINT32 seed = 1;
    unsigned accepted = 0;
    for (int i = 0; i < 300000; ++i)
    {
        s = draw;
        for (int j = 0; j < 3; ++j)
        {
            seed = seed * 1664525 + 1013904223;
            const size_t at = (seed >> 8) % s.w.size();
            seed = seed * 1664525 + 1013904223;
            s.w[at] = (seed & 0x100) ? seed : draw.w[(seed >> 9) % draw.w.size()];
        }
        accepted += s.ok();
        (void)s.ok(true);
    }
    printf("PASS general stream validation (%u of 300000 random edits stayed valid)\n", accepted);
    return 0;
}
