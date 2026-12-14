// MS-PL. Build with cl /W4 /WX gen3_blt.cpp from a VS x86 developer prompt.
#include <cassert>
#include <cstring>
#include <cstdio>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
#include "../kmd/hw/gen3_blt.hxx"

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
    puts("Gen3 packet, bounds and ring checks passed");
}
