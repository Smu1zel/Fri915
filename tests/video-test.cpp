// MS-PL. Host checks for the motion compensation streams.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <vector>
typedef unsigned int UINT32;
typedef unsigned short UINT16;
typedef unsigned char UINT8;
typedef int INT32;
#include "../kmd/hw/gen3/gen3_video.hxx"

// A 720x576 frame with its chroma planes behind it, all at one pitch
static const UINT32 Pitch = 768, Size = Pitch * 576 * 2;
static const INTEL_EXEC_BUFFER buffers[] = {{0, 0}, {Size, 1}, {Size, 0}, {Size, 0}, {4096, 0}};

static IGFX_EXEC_VIDEO frame()
{
    const IGFX_EXEC_PLANES p = {1, {0, Pitch * 576, Pitch * 576 + Pitch * 288}};
    IGFX_EXEC_VIDEO v = {45, 36, Pitch, IGFX_VIDEO_FRAME | 3 << IGFX_VIDEO_TYPE_SHIFT | IGFX_VIDEO_TOP_FIRST, p, p, p, 4, 0};
    v.Forward.Buffer = 2;
    v.Backward.Buffer = 3;
    return v;
}

static bool valid(const IGFX_EXEC_VIDEO& v) { return Gen3VideoValid(v, buffers, 5); }

static bool ok(const IGFX_EXEC_VIDEO& v, const std::vector<UINT32>& w)
{
    UINT32 bad;
    return Gen3VideoCommands(v, buffers[v.Residual].Size, w.data(), (UINT32)w.size(), &bad);
}

int main()
{
    static_assert(sizeof(IGFX_EXEC_VIDEO) == 72, "ABI mismatch");
    const IGFX_EXEC_VIDEO base = frame();
    assert(valid(base));
    IGFX_EXEC_VIDEO v;
    const auto refuse = [&](UINT32 IGFX_EXEC_VIDEO::*field, UINT32 value) { v = base; v.*field = value; assert(!valid(v)); };
    refuse(&IGFX_EXEC_VIDEO::Width, 0);
    refuse(&IGFX_EXEC_VIDEO::Width, 49); // Wider than the pitch
    refuse(&IGFX_EXEC_VIDEO::Width, 0xffffffff);
    refuse(&IGFX_EXEC_VIDEO::Height, 0);
    refuse(&IGFX_EXEC_VIDEO::Height, 37);
    refuse(&IGFX_EXEC_VIDEO::Height, 0x10000001);
    refuse(&IGFX_EXEC_VIDEO::Pitch, 704);
    refuse(&IGFX_EXEC_VIDEO::Pitch, 772);
    refuse(&IGFX_EXEC_VIDEO::Pitch, 832); // Leaves the buffer
    refuse(&IGFX_EXEC_VIDEO::Pitch, 0x80000000);
    refuse(&IGFX_EXEC_VIDEO::Flags, IGFX_VIDEO_FRAME);           // No type
    refuse(&IGFX_EXEC_VIDEO::Flags, 1 << IGFX_VIDEO_TYPE_SHIFT); // No field
    refuse(&IGFX_EXEC_VIDEO::Flags, base.Flags | 64);
    refuse(&IGFX_EXEC_VIDEO::Residual, 5);
    refuse(&IGFX_EXEC_VIDEO::ResidualOffset, 2);
    refuse(&IGFX_EXEC_VIDEO::ResidualOffset, 4100);
    v = base; v.Target.Buffer = 2; assert(!valid(v)); // Not writable
    v = base; v.Height = 35; assert(valid(v));
    v.Flags ^= IGFX_VIDEO_TOP; assert(!valid(v)); // Half a macroblock
    v = base; v.Flags ^= IGFX_VIDEO_TOP; assert(valid(v));
    for (IGFX_EXEC_PLANES IGFX_EXEC_VIDEO::*p : {&IGFX_EXEC_VIDEO::Target, &IGFX_EXEC_VIDEO::Forward, &IGFX_EXEC_VIDEO::Backward})
    {
        for (UINT32 buffer : {0u, 5u, 0xffffffffu}) { v = base; (v.*p).Buffer = buffer; assert(!valid(v)); }
        for (int i = 0; i < 3; ++i)
            for (UINT32 offset : {4u, Size, Size + 64, 0xffffffc0u}) { v = base; (v.*p).Offset[i] = offset; assert(!valid(v)); }
        // The last row has to fit, and exactly is enough
        v = base; (v.*p).Offset[2] = Size - Pitch * 287 - 320; assert(!valid(v));
        (v.*p).Offset[2] -= 64; assert(valid(v));
    }

    // Positions. 4096 bytes hold 32 blocks of 16-bit residuals.
    const UINT32 origin = GEN3_MPEG_SET_ORIGIN, skip = GEN3_MPEG_MACROBLOCK | 2, zero = 0x00000202;
    assert(ok(base, {}));
    assert(ok(base, {origin, 0}));
    assert(!ok(base, {skip, zero, 0, 0})); // No position
    assert(!ok(base, {origin}));
    assert(ok(base, {origin, 44 << 8 | 35, skip, zero, 0, 0}));
    assert(!ok(base, {origin, 44 << 8 | 35, skip, zero, 0, 0, skip, zero, 0, 0}));
    assert(!ok(base, {origin, 45 << 8, skip, zero, 0, 0}));
    assert(!ok(base, {origin, 36, skip, zero, 0, 0}));
    assert(!ok(base, {origin, 0x10000}));
    v = base; v.Flags ^= IGFX_VIDEO_BOTTOM; // One field
    assert(ok(v, {origin, 17, skip, 0x102, 0, 0}));
    assert(!ok(v, {origin, 18, skip, 0x102, 0, 0}));

    // Residuals: six blocks per intra macroblock, else those in the pattern
    std::vector<UINT32> w = {origin, 0};
    for (int i = 0; i < 5; ++i) w.push_back(GEN3_MPEG_INTRA | (i & 1 ? GEN3_MPEG_FIELD_DCT : 0));
    assert(ok(base, w));
    std::vector<UINT32> more = w;
    more.push_back(GEN3_MPEG_INTRA);
    assert(!ok(base, more));
    v = base; v.Flags |= IGFX_VIDEO_INTRA8;
    assert(ok(v, more));
    more = w;
    more.insert(more.end(), {skip, zero | 0x30000, 0, 0});
    assert(ok(base, more));
    more.insert(more.end(), {skip, zero | 0x10000, 0, 0});
    assert(!ok(base, more));

    // One pair of vectors or two, depending on the picture and the motion type
    for (UINT32 field = 0; field < 2; ++field)
        for (UINT32 motion = 0; motion < 4; ++motion)
            for (UINT32 vectors = 0; vectors < 8; ++vectors)
            {
                v = base;
                if (field) v.Flags ^= IGFX_VIDEO_TOP;
                w = {origin, 0, GEN3_MPEG_MACROBLOCK | vectors, motion << 8 | 2};
                w.resize(w.size() + vectors);
                const UINT32 needed = !motion ? 99 : (motion == 2) == !field ? 2 : 4;
                assert(ok(v, w) == (vectors == needed));
                w.pop_back();
                assert(!ok(v, w)); // Cut off
            }
    assert(ok(base, {origin, 0, GEN3_MPEG_MACROBLOCK, 0x3f0021}));
    assert(!ok(base, {origin, 0, GEN3_MPEG_MACROBLOCK, 0}));
    for (int bit = 0; bit < 32; ++bit) // Nothing unknown, H.263 or skipped
        assert(ok(base, {origin, 0, skip, zero | 1u << bit, 0, 0}) == !!(0x003ff226u >> bit & 1));
    // Slices, matrices and everything outside of the decoder
    for (UINT32 h : {0x7e900001u, 0x7e980000u, 0u, 0x02000000u, 0x05000000u, 0x7d8e0001u, 0x18800080u, 0x7e080040u, 0x7e800001u})
        assert(!ok(base, {origin, 0, h, 0, 0}));

    // The stream around the commands
    for (UINT32 count = 1; count < 5; ++count)
    {
        std::vector<UINT32> s(Gen3VideoWords(count), 0xcccccccc);
        IGFX_EXEC_RELOC r[GEN3_VIDEO_RELOCS];
        for (UINT32 i = 0; i < count; ++i) s[GEN3_VIDEO_PROLOGUE + i] = 0x1000 + i;
        Gen3BuildVideo(base, count, s.data(), r);
        for (UINT32 word : s) assert(word != 0xcccccccc);
        for (UINT32 i = 0; i < count; ++i) assert(s[GEN3_VIDEO_PROLOGUE + i] == 0x1000 + i);
        assert(s[GEN3_VIDEO_PROLOGUE + count] == 0x05000000);
        const UINT32 state = Gen3VideoStateWord(count);
        assert(!(state & 1) && state > GEN3_VIDEO_PROLOGUE + count);
        for (UINT32 i = 0; i < GEN3_VIDEO_RELOCS; ++i)
        {
            assert(!s[r[i].Word] && r[i].Word >= state && (!i || r[i].Word > r[i - 1].Word));
            assert(r[i].Buffer == (i < 3 ? 1u : i == 3 ? 4u : i & 1 ? 3u : 2u) && r[i].Flags == (i < 3 ? 1u : 0u));
        }
        assert(s[state + GEN3_VIDEO_SAMPLERS] == 0x7d010006 && s[state + GEN3_VIDEO_MAPS] == 0x7d008006 &&
               s[state + GEN3_VIDEO_SHADERS] == 0x7d058002 && s[state + GEN3_VIDEO_CONSTANTS] == 0x7d060004);
        // The same words that Intel's driver for Linux makes for this size
        assert(s[state + 1] == 0x03000300 && s[state + 7] == 0x14000300 && s[state + 12] == 0x0001102d);
        assert(s[state + GEN3_VIDEO_MAPS + 3] == 0x47eb3c80 && s[state + GEN3_VIDEO_MAPS + 4] == 0x17e00000);
        assert(s[state + GEN3_VIDEO_MAPS + 8 + 3] == 0x23e59c80);
    }
    UINT32 packet[GEN3_VIDEO_LOAD];
    assert(Gen3VideoLoad(0x1000, packet) == GEN3_VIDEO_LOAD && packet[1] == 0x1003 && packet[2] == 16 &&
           packet[4] == 0x1047 && packet[5] == 7 && packet[7] == 23 && packet[9] == 66 && packet[11] == 5);
    assert(Gen3VideoUnload(packet) == GEN3_VIDEO_UNLOAD);
    puts("PASS motion compensation streams");
    return 0;
}
