// MS-PL. Checks the command streams of programs for Gen 4 (IGFX_EXEC_STATE_VERSION).
// Independent of WDK types so the tests can use it on the host.
//
// Only commands for drawing and copying get through, with the length that the chip expects. Every address in
// them has to be a relocation, and nothing else may be one. A primitive needs all the state that it depends
// on in the same stream, because other programs draw in between and the chip hangs on what they left.
// The tables are checked as far as the commands lead to them. What a shader does is not checked:
// it can read and write everything that the page table shows, and one that never ends has to be reset.
//
// The 4 series can also run its media pipeline, whose fixed unit reads the variable-length codes of MPEG-2
// and starts one thread for each macroblock. A stream that switches to it has to flush the chip first, set up
// everything that the unit reads, and return to the 3D pipeline before it ends, because the streams of other
// programs and the kernel driver's own ones expect that pipeline.
//
// The same pipeline draws H.264, in two streams for each picture. In the first one the unit starts one thread for
// each macroblock, following commands that the bitstream engine has written (see gen4_bitstream.hxx). The stream ends with
// a jump to them. They are not checked, like shaders, because the program can write to them as well. In the second
// one a single thread starts others that smooth the edges of all macroblocks.
//
// A macroblock with intra prediction needs its neighbors, which other threads draw at the same time. The first stream
// can therefore start one thread before the jump that keeps track of all the others and tells them when to go on.
//
// VC-1 works in the same way, but without that thread. The passes over the whole picture that follow, such as the loop
// filter, are streams that end with a jump, too. The commands behind it start one simple thread for each macroblock.
//
// Command layouts follow the 965 and G45 programmer's reference manuals and src/intel/genxml of Mesa.
#pragma once
#include "../intel_exec.hxx"

#define GEN4_MI_NOOP 0u
#define GEN4_MI_BATCH_BUFFER_END 0x05000000u
#define GEN4_MI_BATCH_JUMP 0x18800180u // MI_BATCH_BUFFER_START without privileges

// What a primitive needs
#define GEN4_HAS_BASE 1u
#define GEN4_HAS_POINTERS 2u
#define GEN4_HAS_TABLES 4u
#define GEN4_HAS_FENCES 8u
#define GEN4_HAS_CONSTANTS 16u
#define GEN4_HAS_ELEMENTS 32u
#define GEN4_HAS_RECTANGLE 64u
#define GEN4_HAS_ALL 127u

// The state of the media pipeline. These are never set together with the ones above, except for
// GEN4_HAS_BASE and GEN4_HAS_CONSTANTS, which both pipelines need.
#define GEN4_MEDIA 128u             // The media pipeline is selected
#define GEN4_FLUSHED 256u           // Nothing happened since the last MI_FLUSH
#define GEN4_HAS_MEDIA_POINTERS 512u
#define GEN4_HAS_MEDIA_FENCES 1024u
#define GEN4_HAS_BLOCK_BASE 2048u   // The data of the macroblocks is not addressed from zero
#define GEN4_MEDIA_BLOCKS 4096u     // The unit is set up for commands of the bitstream engine
#define GEN4_MEDIA_THREADS 8192u    // The unit is set up for threads that start others
#define GEN4_HAS_ALL_MEDIA (GEN4_MEDIA | GEN4_HAS_BASE | GEN4_HAS_CONSTANTS | GEN4_HAS_MEDIA_POINTERS | GEN4_HAS_MEDIA_FENCES)

struct GEN4_EXEC_VALIDATOR
{
    bool Is4Series;
    bool OwnKernels = false; // Host tests of GDI streams, which have their programs with the tables
    bool HasMedia = false;   // Whether streams may use the media pipeline
    bool HasBitstream = false; // Whether they may do it for H.264 and VC-1 as well

    const UINT32* Words; // Commands, and tables from Tables on
    UINT32 Commands, Tables, StateBytes;
    const IGFX_EXEC_RELOC* Relocs; // Word counts from the start of Words here
    UINT32 RelocCount, Next;       // Next: the first one after the commands so far
    const INTEL_EXEC_BUFFER* Buffers;
    UINT32 BufferCount;

    static UINT32 Bit(UINT32 n) { return 1u << n; }

    // They are in ascending order.
    const IGFX_EXEC_RELOC* Find(UINT32 word) const
    {
        UINT32 low = 0, high = RelocCount;
        while (low < high)
        {
            const UINT32 mid = (low + high) / 2;
            if (Relocs[mid].Word < word) low = mid + 1;
            else high = mid;
        }
        return low < RelocCount && Relocs[low].Word == word ? &Relocs[low] : 0;
    }

    bool RelocsValid() const
    {
        for (UINT32 i = 0; i < RelocCount; ++i)
        {
            const IGFX_EXEC_RELOC& r = Relocs[i];
            const bool command = r.Word < Commands;
            if (!command && (r.Word < Tables || r.Word - Tables >= StateBytes / 4)) return false;
            if (i && r.Word <= Relocs[i - 1].Word) return false;
            if (Words[r.Word] || (r.Flags & ~IGFX_EXEC_WRITE)) return false;
            if (r.Buffer == IGFX_EXEC_STATE)
            {
                if (r.Offset >= StateBytes || (r.Flags & IGFX_EXEC_WRITE)) return false;
            }
            else if (r.Buffer >= BufferCount || r.Offset >= Buffers[r.Buffer].Size ||
                     ((r.Flags & IGFX_EXEC_WRITE) && !Buffers[r.Buffer].Writable)) return false;
        }
        return true;
    }

    // An address in a table that the chip follows, or none
    bool Pointer(UINT32 state, UINT32 word) const
    {
        const UINT32 at = Tables + state / 4 + word;
        return Find(at) || !(Words[at] & ~31u);
    }

    // The table of a unit. Its address has flags in the low bits.
    bool Unit(UINT32 word, UINT32 words, UINT32 pointers, UINT32* state) const
    {
        const IGFX_EXEC_RELOC* r = Find(word);
        if (!r || r->Buffer != IGFX_EXEC_STATE) return false;
        *state = r->Offset & ~31u;
        if (*state + words * 4 > StateBytes) return false;
        for (UINT32 i = 0; i < words; ++i)
            if ((pointers & Bit(i)) && !Pointer(*state, i)) return false;
        return true;
    }

    // Kernels have to be there while the unit is on.
    bool Kernel(UINT32 state) const
    {
        const IGFX_EXEC_RELOC* r = Find(Tables + state / 4);
        return r && (OwnKernels || r->Buffer != IGFX_EXEC_STATE);
    }

    bool PipelinedPointers(UINT32 at) const
    {
        UINT32 vs, gs, clip, sf, wm, cc;
        if (!Unit(at + 1, 7, Bit(0) | Bit(2) | Bit(5), &vs)) return false;
        const IGFX_EXEC_RELOC* g = Find(at + 2);
        if (g ? !(g->Offset & 1) || !Unit(at + 2, 7, Bit(0) | Bit(2) | Bit(5), &gs) || !Kernel(gs) : Words[at + 2] != 0) return false;
        const IGFX_EXEC_RELOC* c = Find(at + 3);
        if (c ? !Unit(at + 3, 11, Bit(0) | Bit(2) | Bit(6), &clip) : Words[at + 3] != 0) return false;
        if (!Unit(at + 4, 8, Bit(0) | Bit(2) | Bit(5), &sf) || !Kernel(sf)) return false;
        if (!Unit(at + 5, 8, Bit(0) | Bit(2) | Bit(4), &wm)) return false;
        return Unit(at + 6, 8, Bit(4), &cc);
    }

    bool Offsets(UINT32 at, UINT32 count) const
    {
        for (UINT32 i = 1; i <= count; ++i)
            if ((Words[at + i] & 31) || (Words[at + i] && Words[at + i] >= StateBytes)) return false;
        return true;
    }

    // The unit counts entries from one section of the buffer to the next.
    static bool Fences(const UINT32* w)
    {
        const UINT32 vs = w[1] & 0x3FF, gs = w[1] >> 10 & 0x3FF, clip = w[1] >> 20 & 0x3FF;
        const UINT32 sf = w[2] & 0x3FF, cs = w[2] >> 20 & 0x7FF;
        return vs && vs <= gs && gs <= clip && clip <= sf && sf <= cs;
    }

    // The state of the unit that starts the threads, in the layout of struct i965_vfe_state in Intel's VA-API driver:
    // the state of the picture, and that of the unit itself, which leads to one descriptor for each program.
    // Mode gets the bit of the kind of stream, or zero for MPEG-2.
    bool MediaPointers(UINT32 at, UINT32* mode) const
    {
        UINT32 picture, unit;
        if (!Unit(at + 2, 3, 0, &unit) || (Find(at + 2)->Offset & 31)) return false;
        const UINT32* u = Words + Tables + unit / 4;
        if (Find(Tables + unit / 4) || Find(Tables + unit / 4 + 1)) return false;
        const UINT32 entries = u[1] >> 9 & 0x7F, threads = (u[1] >> 25) + 1;
        // The mode for the codes of MPEG-2, the one for the macroblocks of H.264 or VC-1, or none. Without one, there are
        // just threads, and they may start others if the bit for that is set.
        // The threads for macroblocks may want to know their number, which the unit counts from the first one.
        const UINT32 kind = u[1] & 0x1FF, counted = 2;
        if (kind == 1u << 3) *mode = 0;
        else if (((kind & ~counted) == 7u << 3 || (kind & ~counted) == 11u << 3) && HasBitstream) *mode = GEN4_MEDIA_BLOCKS;
        else if ((kind == 1u << 2 || kind == 0) && HasBitstream) *mode = GEN4_MEDIA_THREADS;
        else return false;
        // The state of the picture or a thread can choose any of these. For H.264 the state maps the first 16 numbers to
        // others below 16, so the thread that directs the macroblocks has the one behind them.
        const UINT32 descriptors = *mode == GEN4_MEDIA_BLOCKS ? 17 : 16;
        // No scratch memory. The 4 series has 50 threads.
        if (u[0] != (*mode == GEN4_MEDIA_THREADS ? 0u : 0x80u) || !entries || threads > 50) return false;
        if (*mode == GEN4_MEDIA_THREADS)
        {
            if (Find(at + 1) || Words[at + 1]) return false; // There is no state of the picture.
        }
        else
        {
            // The lowest bit of the first address turns the state of the picture on.
            const UINT32 words = *mode ? 8 : 4;
            if (!Unit(at + 1, words, 0, &picture) || (Find(at + 1)->Offset & 31) != 1) return false;
            for (UINT32 i = 0; i < words; ++i) if (Find(Tables + picture / 4 + i)) return false;
        }
        const IGFX_EXEC_RELOC* r = Find(Tables + unit / 4 + 2);
        if (!r || r->Buffer != IGFX_EXEC_STATE || (r->Offset & 31) || r->Offset + descriptors * 16 > StateBytes) return false;
        for (UINT32 i = 0; i < descriptors; ++i)
        {
            const UINT32 state = r->Offset + i * 16, word = Tables + state / 4;
            // Each one names a program, no samplers, and a binding table with up to 32 entries.
            if (!Kernel(state) || Find(word + 1) || Find(word + 2) || Find(word + 3) || Words[word + 2]) return false;
            const UINT32 table = Words[word + 3] & ~31u;
            if (table >= StateBytes || StateBytes - table < 128) return false;
        }
        return true;
    }

    // Commands that only the media pipeline takes. Zero refuses the command.
    UINT32 MediaCommand(UINT32 at, UINT32 n, UINT32* addresses, UINT32* has) const
    {
        const UINT32* w = Words + at;
        if (Commands - at < n) return 0;
        switch (w[0] & 0xFFFF0000u)
        {
        case 0x60000000u: // URB_FENCE. The buffer has a section for the unit and one for the constants.
        {
            const UINT32 unit = w[2] >> 10 & 0x3FF, constants = w[2] >> 20 & 0x7FF;
            if (n != 3 || !(*has & GEN4_HAS_BASE) || (at & 15) > 13 || (w[0] & 0xFF00) != 0x3000) return 0;
            if (w[1] || (w[2] & 0x3FF) || !unit || unit >= constants || constants > 384) return 0;
            *has |= GEN4_HAS_MEDIA_FENCES;
            return n;
        }
        case 0x70000000u: // MEDIA_STATE_POINTERS
        {
            UINT32 mode;
            if (n != 3 || (w[0] & 0xFF00) || !(*has & GEN4_HAS_BASE) || !MediaPointers(at, &mode)) return 0;
            *addresses = Bit(1) | Bit(2);
            *has = (*has & ~(GEN4_MEDIA_BLOCKS | GEN4_MEDIA_THREADS)) | GEN4_HAS_MEDIA_POINTERS | mode;
            return n;
        }
        case 0x71000000u: // MEDIA_OBJECT. One slice of MPEG-2, which the unit reads from a buffer, or one thread
        {
            if (*has == (GEN4_HAS_ALL_MEDIA | GEN4_MEDIA_THREADS))
                return n >= 6 && n <= 20 && !(w[0] & 0xFF00) && w[1] < 16 && !w[2] && !w[3] ? n : 0;
            const IGFX_EXEC_RELOC* r = n == 6 ? Find(at + 3) : 0;
            if (!r || (w[0] & 0xFF00) || w[1] || *has != GEN4_HAS_ALL_MEDIA) return 0;
            if (r->Buffer == IGFX_EXEC_STATE || (r->Flags & IGFX_EXEC_WRITE)) return 0;
            if (!w[2] || w[2] > Buffers[r->Buffer].Size - r->Offset) return 0;
            *addresses = Bit(3);
            return n;
        }
        case 0x71020000u: // MEDIA_OBJECT_PRT. The thread that directs those of the macroblocks, which may have to wait for it
            if (*has != (GEN4_HAS_ALL_MEDIA | GEN4_HAS_BLOCK_BASE | GEN4_MEDIA_BLOCKS)) return 0;
            return n >= 5 && n <= 16 && !(w[0] & 0xFF00) && !w[1] && w[2] >> 24 <= 16 && !(w[2] & 0x7FFFFFu) && !w[3] ? n : 0;
        }
        return 0;
    }

    // One side of a copy. The pitch of tiles counts in words.
    bool Surface(UINT32 word, UINT32 pitch, bool tiled, UINT32 bytes, UINT32 right, UINT32 bottom, bool write) const
    {
        const IGFX_EXEC_RELOC* r = Find(word);
        if (!r || r->Buffer == IGFX_EXEC_STATE || (write && !(r->Flags & IGFX_EXEC_WRITE))) return false;
        if (!pitch || pitch > 0x7FFF || !right || !bottom || right > 0x7FFF || bottom > 0x7FFF) return false;
        const unsigned long long size = Buffers[r->Buffer].Size;
        if (tiled)
        {
            // The offset may be of any tile in the first row of them.
            const UINT32 row = pitch * 4 * 8;
            return !(r->Offset & 4095) && !(pitch & 127) &&
                   (unsigned long long)row * ((bottom + 7) / 8) + (r->Offset - r->Offset % row) <= size;
        }
        return right * bytes <= pitch && (unsigned long long)pitch * (bottom - 1) + right * bytes + r->Offset <= size;
    }

    bool Blit(UINT32 at, bool copy) const
    {
        const UINT32* w = Words + at;
        const UINT32 depth = w[1] >> 24 & 3, bytes = depth == 3 ? 4 : depth ? 2 : 1;
        const UINT32 left = w[2] & 0xFFFF, top = w[2] >> 16, right = w[3] & 0xFFFF, bottom = w[3] >> 16;
        // No clipping, no transparency, and no pitch that goes backwards
        if (w[1] >> 26 || (w[0] & 0xF7700u)) return false;
        if (left >= right || top >= bottom || !Surface(at + 4, w[1] & 0xFFFF, (w[0] >> 11 & 1) != 0, bytes, right, bottom, true)) return false;
        if (!copy) return true;
        const UINT32 x = w[5] & 0xFFFF, y = w[5] >> 16;
        return Surface(at + 7, w[6] & 0xFFFF, (w[0] >> 15 & 1) != 0, bytes, x + right - left, y + bottom - top, false);
    }

    // Tells how long the command is and which of its words are addresses. Zero refuses it.
    UINT32 Command(UINT32 at, UINT32* addresses, UINT32* has) const
    {
        const UINT32* w = Words + at;
        const UINT32 op = w[0] & 0xFFFF0000u, left = Commands - at, n = (w[0] & 0xFF) + 2;
        const bool flushed = (*has & GEN4_FLUSHED) != 0;
        *addresses = 0;
#define GEN4_NEED(words) if (left < (words)) return 0
#define GEN4_FIXED(words) if (n != (words) || left < n) return 0
        switch (w[0] >> 29)
        {
        case 0:
            if (w[0] == GEN4_MI_NOOP) return 1;
            if (w[0] == GEN4_MI_BATCH_JUMP)
            {
                // To the commands of the macroblocks, or to those of a pass over the picture. They end the stream, and the
                // kernel driver then selects the 3D pipeline.
                const IGFX_EXEC_RELOC* r = left == 2 ? Find(at + 1) : 0;
                if (!r || r->Buffer == IGFX_EXEC_STATE || (r->Offset & 63)) return 0;
                if ((*has & ~GEN4_FLUSHED) != (GEN4_HAS_ALL_MEDIA | GEN4_HAS_BLOCK_BASE | GEN4_MEDIA_BLOCKS) &&
                    (*has & ~(GEN4_FLUSHED | GEN4_HAS_BLOCK_BASE)) != (GEN4_HAS_ALL_MEDIA | GEN4_MEDIA_THREADS)) return 0;
                *addresses = Bit(1);
                *has = 0;
                return 2;
            }
            if ((w[0] & ~0x3Fu) != 0x02000000u) return 0;
            *has |= GEN4_FLUSHED; // MI_FLUSH
            return 1;

        case 2: // Copies
            *has &= ~GEN4_FLUSHED;
            GEN4_NEED(2);
            if ((w[0] & 0x1FC00000u) == 0x14000000u) // XY_COLOR_BLT
            {
                GEN4_FIXED(6);
                *addresses = Bit(4);
                return Blit(at, false) ? n : 0;
            }
            if ((w[0] & 0x1FC00000u) == 0x14C00000u) // XY_SRC_COPY_BLT
            {
                GEN4_FIXED(8);
                *addresses = Bit(4) | Bit(7);
                return Blit(at, true) ? n : 0;
            }
            return 0;

        case 3:
            break;
        default:
            return 0;
        }

        *has &= ~GEN4_FLUSHED;
        if (*has & GEN4_MEDIA)
        {
            // Of the commands below, only these work for both pipelines.
            const bool noDepth = op == 0x79050000u && left > 1 && w[1] >> 29 == 7;
            if (op != 0x69040000u && op != 0x61010000u && op != 0x60010000u && op != 0x60020000u && !noDepth)
                return MediaCommand(at, n, addresses, has);
        }
        switch (op)
        {
        case 0x61040000u: // PIPELINE_SELECT, and its place on the 4 series
        case 0x69040000u:
        {
            const UINT32 pipeline = w[0] & 0xFFFF;
            if ((op == 0x69040000u) != Is4Series || pipeline > (HasMedia ? 1u : 0u)) return 0;
            // Both pipelines use the same buffer, so the new one starts without any of the old state.
            if (pipeline != (*has & GEN4_MEDIA ? 1u : 0u))
            {
                if (!flushed) return 0;
                *has = pipeline ? GEN4_MEDIA : 0;
            }
            return 1;
        }
        case 0x780B0000u: // 3DSTATE_VF_STATISTICS
        case 0x680B0000u:
            return (op == 0x680B0000u) == Is4Series && !(w[0] & 0xFFFE) ? 1 : 0;

        case 0x60000000u: // URB_FENCE, which must not cross a line of the cache. The commands start on a page.
            GEN4_FIXED(3);
            if (!(*has & GEN4_HAS_BASE) || (at & 15) > 13 || (w[0] & 0xC000) || !Fences(w)) return 0;
            *has |= GEN4_HAS_FENCES;
            return n;
        case 0x60010000u: // CS_URB_STATE
            GEN4_FIXED(2);
            *has |= GEN4_HAS_CONSTANTS;
            return n;
        case 0x60020000u: // CONSTANT_BUFFER
            GEN4_FIXED(2);
            if (w[0] & 0xFE00) return 0;
            *addresses = Bit(1);
            return !(w[0] & 0x100) || Find(at + 1) ? n : 0;

        case 0x61010000u: // STATE_BASE_ADDRESS. The tables are ours, and the other two start at zero.
        {
            GEN4_FIXED(6);
            if (w[0] & 0xFF00) return 0;
            const IGFX_EXEC_RELOC* r = Find(at + 2);
            if (w[1] != 1 || !r || r->Buffer != IGFX_EXEC_STATE || r->Offset != 1) return 0;
            // Only the bitstream engine counts the data of the macroblocks from the start of their buffer.
            const IGFX_EXEC_RELOC* data = Find(at + 3);
            if (data ? !HasBitstream || !(*has & GEN4_MEDIA) || data->Buffer == IGFX_EXEC_STATE || (data->Offset & 4095) != 1 : w[3] != 1) return 0;
            *addresses = Bit(2) | (data ? Bit(3) : 0);
            *has = (*has | GEN4_HAS_BASE) & ~(GEN4_HAS_POINTERS | GEN4_HAS_TABLES | GEN4_HAS_MEDIA_POINTERS | GEN4_HAS_BLOCK_BASE);
            if (data) *has |= GEN4_HAS_BLOCK_BASE;
            return n;
        }
        case 0x61020000u: // STATE_SIP, without a handler
            GEN4_FIXED(2);
            return w[1] ? 0 : n;

        case 0x78000000u: // 3DSTATE_PIPELINED_POINTERS
            GEN4_FIXED(7);
            if ((w[0] & 0xFF00) || !PipelinedPointers(at)) return 0;
            *addresses = Bit(1) | Bit(2) | Bit(3) | Bit(4) | Bit(5) | Bit(6);
            *has |= GEN4_HAS_POINTERS;
            return n;
        case 0x78010000u: // 3DSTATE_BINDING_TABLE_POINTERS
            GEN4_FIXED(6);
            if ((w[0] & 0xFF00) || !Offsets(at, 5)) return 0;
            *has |= GEN4_HAS_TABLES;
            return n;
        case 0x78080000u: // 3DSTATE_VERTEX_BUFFERS
            if (left < n || n < 5 || (n - 1) % 4 || (n - 1) / 4 > 17 || (w[0] & 0xFF00)) return 0;
            for (UINT32 i = 2; i < n; i += 4)
                if (!Find(at + i)) return 0;
            return n; // Its addresses are too far for the mask, see Run
        case 0x78090000u: // 3DSTATE_VERTEX_ELEMENTS
            if (left < n || n < 3 || (n - 1) % 2 || (n - 1) / 2 > 18 || (w[0] & 0xFF00)) return 0;
            *has |= GEN4_HAS_ELEMENTS;
            return n;
        case 0x780A0000u: // 3DSTATE_INDEX_BUFFER
        {
            GEN4_FIXED(3);
            const IGFX_EXEC_RELOC* a = Find(at + 1);
            const IGFX_EXEC_RELOC* b = Find(at + 2);
            if ((w[0] & 0xF800) || !a || !b || a->Buffer != b->Buffer || a->Offset > b->Offset) return 0;
            *addresses = Bit(1) | Bit(2);
            return n;
        }
        case 0x79000000u: // 3DSTATE_DRAWING_RECTANGLE
            GEN4_FIXED(4);
            if (w[0] & 0xFF00) return 0;
            *has |= GEN4_HAS_RECTANGLE;
            return n;
        case 0x79010000u: // 3DSTATE_CONSTANT_COLOR
            GEN4_FIXED(5);
            return n;
        case 0x79040000u: // 3DSTATE_CHROMA_KEY
            GEN4_FIXED(4);
            return n;
        case 0x79050000u: // 3DSTATE_DEPTH_BUFFER
        {
            GEN4_FIXED(Is4Series ? 6u : 5u);
            const IGFX_EXEC_RELOC* r = Find(at + 2);
            *addresses = Bit(2);
            if (w[1] >> 29 == 7) return !r && !w[2] ? n : 0; // None
            return r && r->Buffer != IGFX_EXEC_STATE && (r->Flags & IGFX_EXEC_WRITE) ? n : 0;
        }
        case 0x79060000u: // 3DSTATE_POLY_STIPPLE_OFFSET
        case 0x79090000u: // 3DSTATE_GLOBAL_DEPTH_OFFSET_CLAMP
            GEN4_FIXED(2);
            return n;
        case 0x79070000u: // 3DSTATE_POLY_STIPPLE_PATTERN
            GEN4_FIXED(33);
            return n;
        case 0x79080000u: // 3DSTATE_LINE_STIPPLE
            GEN4_FIXED(3);
            return n;
        case 0x790A0000u: // 3DSTATE_AA_LINE_PARAMETERS
            GEN4_FIXED(3);
            return Is4Series ? n : 0;

        case 0x7A000000u: // PIPE_CONTROL, with or without something to write
        {
            GEN4_FIXED(4);
            const IGFX_EXEC_RELOC* r = Find(at + 1);
            *addresses = Bit(1);
            if (!(w[0] & 0xC000)) return !r && !(w[1] & ~7u) ? n : 0;
            return r && r->Buffer != IGFX_EXEC_STATE && (r->Flags & IGFX_EXEC_WRITE) ? n : 0;
        }
        case 0x7B000000u: // 3DPRIMITIVE
            GEN4_FIXED(6);
            return (w[0] & 0x300) == 0 && *has == GEN4_HAS_ALL ? n : 0;
        }
#undef GEN4_NEED
#undef GEN4_FIXED
        return 0;
    }

    // Words has the tables at their final place, tables words after the start.
    bool Start(const UINT32* words, UINT32 commands, UINT32 tables, UINT32 stateWords, const IGFX_EXEC_RELOC* relocs,
             UINT32 relocCount, const INTEL_EXEC_BUFFER* buffers, UINT32 bufferCount, UINT32* bad)
    {
        Words = words;
        Commands = commands;
        Tables = tables;
        StateBytes = stateWords * 4;
        Relocs = relocs;
        RelocCount = relocCount;
        Buffers = buffers;
        BufferCount = bufferCount;
        Next = 0;
        *bad = 0;
        return RelocsValid();
    }

    // In a buffer of vertices, counted from the start of the command
    static bool VertexAddress(UINT32 i) { return i % 4 == 2; }

    // V: the validator itself, or one for another chip that is built on it
    template <class V> static bool Walk(V& v, UINT32* bad)
    {
        UINT32 has = 0;
        for (UINT32 at = 0; at < v.Commands; )
        {
            UINT32 addresses = 0;
            *bad = at;
            const UINT32 n = v.Command(at, &addresses, &has);
            if (!n) return false;
            const bool buffersOfVertices = (v.Words[at] & 0xFFFF0000u) == 0x78080000u;
            for (; v.Next < v.RelocCount && v.Relocs[v.Next].Word < at + n; ++v.Next)
            {
                const UINT32 i = v.Relocs[v.Next].Word - at;
                if (buffersOfVertices ? !V::VertexAddress(i) : i > 31 || !(addresses & Bit(i))) return false;
            }
            at += n;
        }
        return !(has & GEN4_MEDIA);
    }

    // Bad is the command that is wrong.
    bool Run(const UINT32* words, UINT32 commands, UINT32 tables, UINT32 stateWords, const IGFX_EXEC_RELOC* relocs,
             UINT32 relocCount, const INTEL_EXEC_BUFFER* buffers, UINT32 bufferCount, UINT32* bad)
    {
        return Start(words, commands, tables, stateWords, relocs, relocCount, buffers, bufferCount, bad) && Walk(*this, bad);
    }
};
