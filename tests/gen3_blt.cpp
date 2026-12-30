// MS-PL. Build with cl /W4 /WX gen3_blt.cpp from a VS x86 developer prompt.
#include <cassert>
#include <cstring>
#include <cstdio>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
typedef unsigned short UINT16;
typedef unsigned char UINT8;
typedef int INT32;
typedef unsigned short USHORT;
typedef unsigned char UCHAR, BOOLEAN;
typedef unsigned long long ULONGLONG;
typedef long LONG;
struct RECT { LONG left, top, right, bottom; };
#include "../kmd/hw/gen3/gen3_blt.hxx"

static float AsFloat(ULONG bits)
{
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static bool Near(float a, double b)
{
    return a <= b && b - a <= b / (1 << 23);
}

static void CheckStretch()
{
    const ULONG limit = 247u << 20;
    assert(Gen3Ratio(0, 5) == 0 && AsFloat(Gen3Ratio(1, 1)) == 1.0f && AsFloat(Gen3Ratio(2047, 1)) == 2047.0f);
    for (ULONG den = 1; den < 3000; den += 7)
        for (ULONG num = 1; num <= den; num += 3)
            assert(Near(AsFloat(Gen3Ratio(num, den)), (double)num / den));

    // A 256x128 source on part of a 1280x720 screen, cut into two pieces
    INTEL_BLT b = {};
    b.Magic = INTEL_BLT_MAGIC;
    b.Copy = INTEL_BLT_STRETCH;
    b.Dst = {0, 5120 * 720, 5120, 1280, 720, 0};
    b.Src = {8 << 20, 1024 * 128, 1024, 256, 128, 0};
    b.From = {0, 0, 256, 128};
    b.To = {-10, 20, 630, 404};
    b.Count = 2;
    b.Rects[0] = {0, 20, 310, 404, 0, 0};
    b.Rects[1] = {310, 20, 630, 200, 0, 0};
    assert(IntelBltValid(b, limit));
    ULONG w[GEN3_STRETCH_STATE];
    assert(Gen3StretchState(b, GEN3_GTT_VIDMM_BASE, w) == GEN3_STRETCH_STATE);
    // Every 0x7d packet but S1 to S6 holds its length, and the packets end exactly at the end.
    ULONG at = 0, maps = 0, target = 0;
    while (at < GEN3_STRETCH_STATE)
    {
        const ULONG head = w[at++];
        if (head == 0x7d000003) maps = w[at + 1];
        if (head == 0x7d8e0001) target = w[at + 1];
        if (head == 0x7d0407e5) at += 6;
        else if (head >> 24 == 0x7d) at += (head & 0xff) + 1;
    }
    assert(at == GEN3_STRETCH_STATE);
    assert(maps == GEN3_GTT_VIDMM_BASE + b.Src.Offset && target == GEN3_GTT_VIDMM_BASE);
    ULONG r[GEN3_STRETCH_RECT];
    assert(Gen3EncodeStretch(b, 0, r) == GEN3_STRETCH_RECT);
    assert(AsFloat(r[1]) == 310 && AsFloat(r[2]) == 404 && AsFloat(r[9]) == 0 && AsFloat(r[10]) == 20);
    assert(AsFloat(r[3]) == 0.5f && AsFloat(r[4]) == 1.0f && Near(AsFloat(r[11]), 10.0 / 640) && r[12] == 0);
    Gen3EncodeStretch(b, 1, r);
    assert(AsFloat(r[11]) == 0.5f && AsFloat(r[3]) == 1.0f && Near(AsFloat(r[4]), 180.0 / 384));
    assert(Gen3SubmissionBytes(&b) == 32 + 4 * (GEN3_STRETCH_STATE + 2 * GEN3_STRETCH_RECT));

    b.Rects[1].Right = 631; // Outside the destination rectangle
    assert(!IntelBltValid(b, limit));
    b.Rects[1].Right = 630;
    b.From.right = 257;
    assert(!IntelBltValid(b, limit));
    b.From.right = 256;
    b.Src.Map = INTEL_MAP_RGB565;
    b.Src.Pitch = 512;
    assert(IntelBltValid(b, limit));
    b.Src.Pitch = 508;
    assert(!IntelBltValid(b, limit));
    b.Src.Pitch = 512;
    b.Copy = INTEL_BLT_COPY; // The blitter cannot convert
    assert(!IntelBltValid(b, limit));

    // 16-bit targets
    b.Copy = INTEL_BLT_STRETCH;
    assert(Gen3StretchState(b, 0, w) == GEN3_STRETCH_STATE);
    for (at = 0; w[at] != 0x7d850000; ++at) {}
    assert(w[at + 1] == 0x10880300);
    b.Dst = {0, 2560 * 720, 2560, 1280, 720, INTEL_MAP_RGB565};
    assert(IntelBltValid(b, limit));
    Gen3StretchState(b, 0, w);
    assert(w[at + 1] == 0x10880200);
    b.Dst.Map = INTEL_MAP_ARGB1555;
    assert(!IntelBltValid(b, limit));
}

// What every pixel of a turned screen reads, compared with the rule for one pixel
static void CheckTurn()
{
    const ULONG width = 64, height = 40;
    for (ULONG turn = 0; turn < 4; ++turn)
    {
        const ULONG w = turn & 1 ? height : width, h = turn & 1 ? width : height; // As the user sees it
        INTEL_BLT b = {};
        b.Magic = INTEL_BLT_MAGIC;
        b.Copy = INTEL_BLT_STRETCH;
        b.Turn = turn;
        b.Dst = {0, 256 * height, 256, width, height, 0};
        b.Src = {1 << 20, 512 * 100, 512, 100, 100, 0};
        b.From = {7, 11, 7 + (LONG)w - 4, 11 + (LONG)h - 6};
        b.To = {2, 5, (LONG)w - 2, (LONG)h - 1};
        b.Count = 2;
        b.Rects[0] = {2, 5, 9, h - 1, 0, 0};
        b.Rects[1] = {9, 6, w - 2, h - 3, 0, 0};
        assert(IntelBltValid(b, 2u << 20));
        ULONG state[GEN3_STRETCH_STATE];
        Gen3StretchState(b, 0, state);
        ULONG at = 0;
        while (state[at] != 0x7d010003) ++at;
        assert(state[at + 2] == GEN3_SAMPLER_NEAREST);
        for (ULONG i = 0; i < b.Count; ++i)
        {
            const INTEL_BLT_RECT& r = b.Rects[i];
            ULONG p[GEN3_STRETCH_RECT];
            assert(Gen3EncodeStretch(b, i, p) == GEN3_STRETCH_RECT);
            float v[3][4]; // Bottom right, bottom left, top left
            for (ULONG j = 0; j < 12; ++j) v[j / 4][j % 4] = AsFloat(p[1 + j]);
            assert(v[0][0] > v[1][0] && v[0][1] == v[1][1] && v[1][0] == v[2][0] && v[1][1] > v[2][1]);
            ULONG pixels = 0;
            for (ULONG y = (ULONG)v[2][1]; y < (ULONG)v[1][1]; ++y)
                for (ULONG x = (ULONG)v[1][0]; x < (ULONG)v[0][0]; ++x, ++pixels)
                {
                    const float fx = (x + 0.5f - v[1][0]) / (v[0][0] - v[1][0]), fy = (y + 0.5f - v[2][1]) / (v[1][1] - v[2][1]);
                    float c[2];
                    for (ULONG k = 0; k < 2; ++k)
                        c[k] = v[2][2 + k] + fx * (v[0][2 + k] - v[1][2 + k]) + fy * (v[1][2 + k] - v[2][2 + k]);
                    const ULONG seenX = turn == 0 ? x : turn == 1 ? height - 1 - y : turn == 2 ? width - 1 - x : y;
                    const ULONG seenY = turn == 0 ? y : turn == 1 ? x : turn == 2 ? height - 1 - y : width - 1 - x;
                    assert(seenX >= r.Left && seenX < r.Right && seenY >= r.Top && seenY < r.Bottom);
                    assert((ULONG)(c[0] * 100) == seenX - 2 + 7 && (ULONG)(c[1] * 100) == seenY - 5 + 11);
                }
            assert(pixels == (r.Right - r.Left) * (r.Bottom - r.Top));
        }
        // Turning a rectangle and turning it back
        const INTEL_BLT_RECT& one = b.Rects[0];
        const RECT seen = {(LONG)one.Left, (LONG)one.Top, (LONG)one.Right, (LONG)one.Bottom};
        const RECT back = IntelTurnRect(IntelTurnRect(seen, turn, width, height), (4 - turn) & 3, w, h);
        assert(!memcmp(&seen, &back, sizeof(seen)));
        b.Rects[1].Bottom = h + 1;
        assert(!IntelBltValid(b, 2u << 20));
        b.Rects[1].Bottom = h - 3;
        b.Copy = INTEL_BLT_COPY; // The blitter cannot turn anything
        assert(IntelBltValid(b, 2u << 20) == !turn);
    }
}

// The picture from a tiled original, texel by texel
static void CheckTwin()
{
    ULONG w[GEN3_TWIN_WORDS];
    Gen3EncodeTwin(0x8000000, 4160, 0x1000000, 4096, true, 1024, 768, false, w);
    ULONG at = 0;
    while (w[at] != 0x7d000003) ++at;
    assert(w[at + 2] == 0x1000000 && w[at + 3] == (767u << 21 | 1023u << 10 | INTEL_MAP_ARGB8888 | 2u));
    assert(w[at + 4] == 1023u << 21 && w[at + 7] == 0);
    while (w[at] != 0x7d8e0001) --at;
    assert(w[at + 1] == (0x03000000u | 4160) && w[at + 2] == 0x8000000);
    const ULONG* r = w + GEN3_STRETCH_STATE;
    assert(AsFloat(r[1]) == 1024 && AsFloat(r[2]) == 768 && AsFloat(r[3]) == 1 && AsFloat(r[4]) == 1);
    assert(!r[9] && !r[10] && !r[11] && !r[12]);
    Gen3EncodeTwin(0x8000000, 2112, 0x1000000, 2112, false, 1024, 768, true, w);
    for (at = 0; w[at] != 0x7d000003; ++at) {}
    assert(w[at + 3] == (767u << 21 | 1023u << 10 | INTEL_MAP_RGB565));
}

// The copies for the screen are ordinary copies of a whole surface.
static void CheckPicture()
{
    for (ULONG bytes = 2; bytes <= 4; bytes += 2)
    {
        const ULONG pitch = 1920 * bytes, size = pitch * 1200, map = bytes == 2 ? INTEL_MAP_RGB565 : 0;
        INTEL_BLT b = {};
        b.Magic = INTEL_BLT_MAGIC;
        b.Copy = INTEL_BLT_COPY;
        b.Dst = {236u << 20, size, pitch, 1920, 1200, map};
        b.Src = {4u << 20, size, pitch, 1920, 1200, map};
        b.Count = 1;
        b.Rects[0] = {0, 0, 1920, 1200, 0, 0};
        assert(IntelBltValid(b, 256u << 20));
        ULONG expected[8], packet[GEN3_PICTURE_WORDS];
        assert(Gen3EncodeBlt(b, 0, 0, expected) == GEN3_PICTURE_WORDS);
        Gen3EncodePicture(b.Dst.Offset, b.Src.Offset, pitch, 1920, 1200, bytes == 2, packet);
        assert(!memcmp(expected, packet, sizeof(packet)));
    }
}

static void Check16()
{
    const ULONG limit = 247u << 20;
    ULONG packet[8] = {};
    INTEL_BLT b = {};
    b.Magic = INTEL_BLT_MAGIC;
    b.Dst = {0, 4096, 128, 64, 32, INTEL_MAP_RGB565};
    b.Count = 1;
    b.Rects[0] = {1, 2, 64, 32, 0, 0};
    b.Color = 0xffff8108;
    assert(IntelBltValid(b, limit));
    const ULONG fill[] = {0x54000004, 0x01f00080, 0x20001, 0x200040, 0, 0xfc01};
    assert(Gen3EncodeBlt(b, 0, 0, packet) == 6 && !memcmp(fill, packet, sizeof(fill)));
    assert(Gen3Rgb565(0xffffffff) == 0xffff && Gen3Rgb565(0xff00ff00) == 0x7e0 && Gen3Rgb565(0x7f000000) == 0);

    b.Copy = INTEL_BLT_COPY;
    b.Src = {8192, 4096, 128, 64, 32, INTEL_MAP_RGB565};
    b.Rects[0].SrcX = 1;
    assert(IntelBltValid(b, limit));
    const ULONG copy[] = {0x54c00006, 0x01cc0080, 0x20001, 0x200040, 0, 1, 128, 8192};
    assert(Gen3EncodeBlt(b, 0, 0, packet) == 8 && !memcmp(copy, packet, sizeof(copy)));
    b.Src.Map = INTEL_MAP_ARGB1555;
    assert(!IntelBltValid(b, limit));
    b.Src.Map = 0;
    b.Src.Pitch = 256;
    b.Src.Size = 8192;
    assert(!IntelBltValid(b, limit));
}

int main()
{
    static_assert(sizeof(ULONG) == 4, "Windows DWORD required");
    const ULONG limit = 247u << 20;
    INTEL_BLT b = {};
    b.Magic = INTEL_BLT_MAGIC;
    b.Dst = {0, 4096, 128, 32, 32};
    b.Count = 1;
    b.Rects[0] = {1, 2, 32, 32, 3, 4};
    b.Color = 0xff123456;
    assert(IntelBltValid(b, limit));
    ULONG packet[8] = {};
    const ULONG fill[] = {0x54300004, 0x03f00080, 0x20001, 0x200020, 0x900000, 0xff123456};
    assert(Gen3EncodeBlt(b, 0, GEN3_GTT_VIDMM_BASE, packet) == 6);
    assert(!memcmp(fill, packet, sizeof(fill)));
    assert(Gen3SubmissionBytes(&b) == 56);

    b.Copy = 1;
    b.Src = {limit - 16384, 16384, 256, 64, 64};
    assert(IntelBltValid(b, limit));
    const ULONG copy[] = {0x54f00006, 0x03cc0080, 0x20001, 0x200020,
                          0x900000, 0x40003, 256, 0xfffc000};
    assert(Gen3EncodeBlt(b, 0, GEN3_GTT_VIDMM_BASE, packet) == 8);
    assert(!memcmp(copy, packet, sizeof(copy)));
    b.Src.Offset += 4;
    assert(!IntelBltValid(b, limit));
    b.Src.Offset = 0;
    assert(!IntelBltValid(b, limit));
    b.Src.Offset = 4096;
    b.Rects[0].SrcX = 34;
    assert(!IntelBltValid(b, limit));
    b.Rects[0].SrcX = 33;
    b.Dst.Size--;
    assert(!IntelBltValid(b, limit));
    b.Dst.Size++;
    for (ULONG i = 1; i < INTEL_BLT_MAX_RECTS; ++i) b.Rects[i] = b.Rects[0];
    b.Count = INTEL_BLT_MAX_RECTS;
    assert(IntelBltValid(b, limit));
    assert(Gen3SubmissionBytes(&b) == 4128);
    ++b.Count;
    assert(!IntelBltValid(b, limit));
    assert(Gen3SubmissionBytes(NULL) == 24);
    assert(Gen3FreeBytes(0, 0) == 65528);
    assert(Gen3FreeBytes(4, 0) == 0);
    assert(Gen3FreeBytes(72, 0) == 64);
    assert(Gen3FreeBytes(64, 0) == 56);
    assert(Gen3FreeBytes(32, 65520) == 40);
    assert(Gen3WrapBytes(65512, 24) == 0);
    assert(Gen3WrapBytes(65520, 24) == 16);
    CheckStretch();
    CheckTwin();
    CheckTurn();
    Check16();
    CheckPicture();
    puts("Gen3 packet, bounds and ring checks passed");
}
