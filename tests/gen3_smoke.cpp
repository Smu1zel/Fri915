// MS-PL. Host-only checks. Build with cl /W4 /WX gen3_smoke.cpp
#include <cassert>
#include <cstdio>
typedef unsigned long ULONG;
typedef unsigned int UINT32;
typedef unsigned short UINT16;
typedef unsigned char UINT8;
typedef int INT32;
typedef unsigned short USHORT;
typedef unsigned char UCHAR, BOOLEAN;
typedef unsigned long long ULONGLONG;
#include "../kmd/hw/gen3/gen3_smoke.hxx"

int main()
{
    ULONG commands[GEN3_SMOKE_STRIDE / 4 + 1] = {};
    const ULONG last = GEN3_SMOKE_STRIDE / 4;
    commands[last] = 0xfeedface;
    assert(GEN3_SMOKE_HWS != GEN3_HWS_FENCE_INDEX);
    assert(GEN3_SMOKE_START == 0x18800080);
    assert(GEN3_SMOKE_BATCH == 0x810000 && GEN3_SMOKE_TARGET == 0x811000);
    for (int triangle = 0; triangle <= 1; ++triangle)
    {
        ULONG n = Gen3BuildSmoke(commands, triangle != 0);
        assert(n <= last && !(n & 1) && commands[last] == 0xfeedface);
        assert(commands[n - 1] == 0x05000000);
        assert(commands[0] == 0x54300004 && commands[1] == 0x03f00100);
        assert(commands[2] == 0 && commands[3] == 0x00400040);
        assert(commands[4] == GEN3_SMOKE_TARGET);
        if (!triangle)
        {
            assert(n == 8 && commands[5] == IGFX_SMOKE_BLUE);
            continue;
        }
        assert(commands[5] == IGFX_SMOKE_BACKGROUND);
        // Walk instructions by their hardware length fields, checking order
        // independently of the batch builder.
        const ULONG opcodes[] = {0x02,0,0x7d07,0x7c,0x7c,0x6b,0x7d8e,0x7d85,
                                 0x7d80,0x7d04,0x7d05,0x7f,0x05};
        ULONG pos = 6;
        for (ULONG op : opcodes)
        {
            assert(pos < n);
            ULONG cmd = commands[pos];
            assert((cmd >> 24 == 0x7d ? cmd >> 16 : cmd >> 24) == op);
            if (op == 0x7d8e) assert(commands[pos + 2] == GEN3_SMOKE_TARGET);
            if (op == 0x7d05) assert((cmd & 0xff) == 5);
            if (op == 0x7f) assert((cmd & 0x3ffff) == 8);
            if (op == 0x7d04) pos += 2 + (cmd & 0xf);
            else if (op > 0xff || op == 0x7f) pos += 2 + (cmd & 0xff);
            else ++pos;
        }
        assert(pos == n);
    }
    puts("Gen3 smoke batch checks passed");
}
