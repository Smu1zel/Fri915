// MS-PL. Host checks for the general command stream validator.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <vector>
typedef unsigned int UINT32;
#include "../kmd/hw/gen3_exec.hxx"

struct Stream
{
    std::vector<UINT32> w;
    std::vector<IGFX_EXEC_RELOC> r;
    // 0 unused, 1 color, 2 depth, 3 vertices, 4 texture (read only)
    std::vector<GEN3_EXEC_BUFFER> b = {{0, 0}, {65536, 1}, {65536, 1}, {4096, 0}, {16384, 0}};

    void emit(std::initializer_list<UINT32> l) { w.insert(w.end(), l); }
    void reloc(UINT32 buffer, UINT32 offset, UINT32 flags)
    {
        r.push_back({(UINT32)w.size(), buffer, offset, flags});
        w.push_back(0);
    }
    bool ok() const
    {
        UINT32 bad;
        GEN3_EXEC_VALIDATOR v;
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
    s.emit({0x05050000, 0xffffff02, 0, 0x00902440, 0, 0x000b000c}); // S1..S6, depth test and write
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
                s.emit({0x7f820000 | count});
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

    // Drawing rectangle against the targets.
    s = scene(64, 63); s.emit({0x7f800003, 0}); assert(!s.ok());
    s = scene(63, 255); s.emit({0x7f800003, 0}); assert(s.ok());
    s = scene(63, 256); s.emit({0x7f800003, 0}); assert(!s.ok());

    // Missing state, one packet at a time. Nothing may be inherited.
    s = base; s.emit({0x7f800003, 0});
    const Stream draw = s;
    assert(draw.ok());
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
    }
    printf("PASS general stream validation (%u of 300000 random edits stayed valid)\n", accepted);
    return 0;
}
