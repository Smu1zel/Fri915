// MS-PL. Checks the command streams of programs for Gen 5 (IGFX_EXEC_STATE_VERSION).
// Independent of WDK types so the tests can use it on the host.
//
// Gen 5 takes the streams of the 4 series, see ../gen4/gen4_exec.hxx, except for this: there is a base
// address for programs, and the tables of the units count from it. Only that one is a relocation,
// and every program has to start inside its buffer. Vertex buffers also have an end address.
#pragma once
#include "../gen4/gen4_exec.hxx"

struct GEN5_EXEC_VALIDATOR : GEN4_EXEC_VALIDATOR
{
    UINT32 Programs; // Size of their buffer

    GEN5_EXEC_VALIDATOR() : Programs(0) { Is4Series = true; }

    static bool VertexAddress(UINT32 i) { return i % 4 >= 2; }

    // The low bits are the number of registers.
    bool Program(UINT32 state, UINT32 word) const
    {
        const UINT32 at = Tables + state / 4 + word;
        return !Find(at) && (Words[at] & ~63u) < Programs;
    }

    bool PipelinedPointers(UINT32 at) const
    {
        UINT32 vs, gs, clip, sf, wm, cc;
        if (!Unit(at + 1, 7, Bit(2) | Bit(5), &vs) || !Program(vs, 0)) return false;
        const IGFX_EXEC_RELOC* g = Find(at + 2);
        if (g ? !(g->Offset & 1) || !Unit(at + 2, 7, Bit(2) | Bit(5), &gs) || !Program(gs, 0) : Words[at + 2] != 0) return false;
        const IGFX_EXEC_RELOC* c = Find(at + 3);
        if (c ? !Unit(at + 3, 11, Bit(2) | Bit(6), &clip) || !Program(clip, 0) : Words[at + 3] != 0) return false;
        if (!Unit(at + 4, 8, Bit(2) | Bit(5), &sf) || !Program(sf, 0)) return false;
        // One program for each number of pixels at a time
        if (!Unit(at + 5, 11, Bit(2) | Bit(4), &wm) || !Program(wm, 0) || !Program(wm, 8) || !Program(wm, 9) || !Program(wm, 10)) return false;
        return Unit(at + 6, 8, Bit(4), &cc);
    }

    UINT32 Command(UINT32 at, UINT32* addresses, UINT32* has)
    {
        const UINT32* w = Words + at;
        const UINT32 left = Commands - at, n = (w[0] & 0xFF) + 2;
        switch (w[0] & 0xFFFF0000u)
        {
        case 0x61010000u: // STATE_BASE_ADDRESS. Tables and programs are ours, the others start at zero.
        {
            if (n != 8 || left < n || (w[0] & 0xFF00)) return 0;
            const IGFX_EXEC_RELOC* r = Find(at + 2);
            const IGFX_EXEC_RELOC* p = Find(at + 4);
            if (w[1] != 1 || w[3] != 1 || !r || r->Buffer != IGFX_EXEC_STATE || r->Offset != 1) return 0;
            if (!p || p->Buffer == IGFX_EXEC_STATE || p->Offset != 1) return 0;
            Programs = Buffers[p->Buffer].Size;
            *addresses = Bit(2) | Bit(4);
            *has = (*has | GEN4_HAS_BASE) & ~(GEN4_HAS_POINTERS | GEN4_HAS_TABLES);
            return n;
        }
        case 0x78000000u: // 3DSTATE_PIPELINED_POINTERS
            if (n != 7 || left < n || (w[0] & 0xFF00) || !(*has & GEN4_HAS_BASE) || !PipelinedPointers(at)) return 0;
            *addresses = Bit(1) | Bit(2) | Bit(3) | Bit(4) | Bit(5) | Bit(6);
            *has |= GEN4_HAS_POINTERS;
            return n;
        case 0x78080000u: // 3DSTATE_VERTEX_BUFFERS
            *addresses = 0;
            if (left < n || n < 5 || (n - 1) % 4 || (n - 1) / 4 > 17 || (w[0] & 0xFF00)) return 0;
            for (UINT32 i = 2; i < n; i += 4)
            {
                // An end before the start is fine: then there are no vertices.
                const IGFX_EXEC_RELOC* a = Find(at + i);
                const IGFX_EXEC_RELOC* b = Find(at + i + 1);
                if (!a || !b || a->Buffer != b->Buffer) return 0;
            }
            return n;
        }
        return GEN4_EXEC_VALIDATOR::Command(at, addresses, has);
    }

    bool Run(const UINT32* words, UINT32 commands, UINT32 tables, UINT32 stateWords, const IGFX_EXEC_RELOC* relocs,
             UINT32 relocCount, const INTEL_EXEC_BUFFER* buffers, UINT32 bufferCount, UINT32* bad)
    {
        Programs = 0;
        return Start(words, commands, tables, stateWords, relocs, relocCount, buffers, bufferCount, bad) && Walk(*this, bad);
    }
};
