// MS-PL. Checks the command streams for the bitstream engine of the 4 series (IGFX_EXEC_BITSTREAM_VERSION).
// Independent of WDK types so the tests can use it on the host.
//
// The engine has its own ring. It reads the slices of one H.264 or VC-1 picture, undoes their variable-length or
// arithmetic coding, and writes three things for the 3D engine: one command for each macroblock, which starts the thread
// that predicts it, the coefficients and motion vectors for those threads, and the data that the deblocking filter needs.
//
// All sizes follow from the state of the picture, which therefore comes first. Every buffer has to be large
// enough for a picture of that size, because the engine itself does not know where a buffer ends.
//
// Every stream holds the picture twice. The first part has no slices, and replaces the picture after damaged data has
// stopped the engine (see IGFX_EXEC_BITSTREAM_START and gen4_decoder.hxx). For VC-1, the first part is empty,
// because the program can write commands for the missing macroblocks by itself.
//
// Command layouts follow volume 2, part 2 of Intel's manual of February 2010 (IHD-OS-022810-R1V2PT2), which also describes
// the 4 series, and i965_avc_bsd.c of Intel's VA-API driver.
#pragma once
#include "gen4_exec.hxx"

#define GEN4_BITSTREAM_PICTURE 0x74000000u // AVC_BSD_IMG_STATE
#define GEN4_BITSTREAM_SCALING 0x74010000u // AVC_BSD_QM_STATE
#define GEN4_BITSTREAM_SLICE   0x74020000u // AVC_BSD_SLICE_STATE
#define GEN4_BITSTREAM_BUFFERS 0x74030000u // AVC_BSD_BUF_BASE_STATE
#define GEN4_BITSTREAM_SOURCE  0x74040000u // BSD_IND_OBJ_BASE_ADDR
#define GEN4_BITSTREAM_OBJECT  0x74080000u // AVC_BSD_OBJECT
#define GEN4_MEDIA_OBJECT_EX   0x7101000Au // What the engine writes for a macroblock, with 12 words

#define GEN4_VC1_SOURCE        0x75000000u // VC1_IND_OBJ_BASE_ADDR
#define GEN4_VC1_PICTURE       0x75010000u // VC1_BSD_PIC_STATE
#define GEN4_VC1_BUFFERS       0x75030000u // VC1_BSD_BUF_BASE_STATE
#define GEN4_VC1_OBJECT        0x75080000u // VC1_BSD_OBJECT

// Bytes for each macroblock of a row, or of the whole picture. Fields leave a gap after the data of each macroblock,
// so theirs takes as much as that of a frame.
#define GEN4_BITSTREAM_ROW_STORE 96u
#define GEN4_BITSTREAM_VECTOR_ROW 64u
#define GEN4_BITSTREAM_COMMANDS 64u
#define GEN4_BITSTREAM_DATA 2048u
#define GEN4_BITSTREAM_EDGES 128u

// Bytes of motion vectors for each row of a picture. The engine always leaves room for 128 macroblocks in a row, however
// narrow the picture is, and it writes four rows at a time.
#define GEN4_BITSTREAM_VECTORS (128u * 64u)
#define GEN4_BITSTREAM_VECTOR_ROWS 4u

// The same for VC-1. Everything is for the picture here, which may be a field.
#define GEN4_VC1_ROW_STORE 64u
#define GEN4_VC1_DATA 1536u
#define GEN4_VC1_EDGES 8u
#define GEN4_VC1_VECTORS 8u
#define GEN4_VC1_OUTPUT 0x71010000u // The start of the commands that the engine writes, which is MEDIA_OBJECT_EX

struct GEN4_BITSTREAM_VALIDATOR : GEN4_EXEC_VALIDATOR
{
    UINT32 Width, Macroblocks; // Of the picture. Macroblocks is zero until its state was there.
    UINT32 FrameMacroblocks;   // Twice as many if the picture is a field
    UINT32 FrameRows;          // Of macroblocks
    UINT32 Edges;              // Whether the engine writes data for the deblocking filter
    UINT32 SourceBytes;        // That the slices may lie in. Zero without a buffer for them.
    UINT32 PlaneBytes;         // Of a row of the bitplanes for VC-1. Zero if there are none.
    UINT32 NextRow;            // Where the next slice of VC-1 can start
    bool HasBuffers, Ended;
    bool Vc1;                  // The commands are those for VC-1.
    bool Repair;               // In the part without slices

    // An address of a buffer that has this much room behind it
    bool Room(UINT32 word, unsigned long long bytes, bool write) const
    {
        const IGFX_EXEC_RELOC* r = Find(word);
        if (!r || r->Buffer == IGFX_EXEC_STATE || (r->Offset & 63) || (write && !(r->Flags & IGFX_EXEC_WRITE))) return false;
        return Buffers[r->Buffer].Size - r->Offset >= bytes;
    }

    bool Picture(const UINT32* w)
    {
        const UINT32 width = w[2] & 0xFFFF, height = w[2] >> 16, structure = w[3] >> 8 & 3;
        const bool field = (w[4] & 1) != 0, pairs = (w[4] & 2) != 0; // Of macroblocks, for fields within a frame
        if (Macroblocks || !width || !height || width > 128 || height > 128 || w[1] != width * height) return false;
        // A field needs a structure, and frames have none. Fields are half as high as the frame that is given here.
        if (field ? !(structure & 1) || (height & 1) : structure != 0) return false;
        if (pairs && (field || (height & 1))) return false;
        // Commands in the order of the diagonals, data in the order of the rows, no synchronized threads, and the motion
        // vectors in the buffer for them. Any other number of the picture than 16 would send them to one of the references.
        if ((w[3] & 0xE0E0F8FFu) != 0x5010u || (w[4] >> 24) != 48 || (w[4] & 0x00FFF000u) || (w[4] >> 10 & 3) > 1) return false;
        if (w[5] != GEN4_MEDIA_OBJECT_EX) return false;
        Width = width;
        FrameMacroblocks = w[1];
        FrameRows = height;
        Macroblocks = field ? w[1] / 2 : w[1];
        Edges = w[4] >> 8 & 1;
        return true;
    }

    bool BuffersValid(UINT32 at) const
    {
        const UINT32* w = Words + at;
        const unsigned long long count = Macroblocks;
        if (!Room(at + 1, Width * GEN4_BITSTREAM_ROW_STORE, true) || !Room(at + 2, Width * GEN4_BITSTREAM_VECTOR_ROW, true) ||
            !Room(at + 3, count * GEN4_BITSTREAM_COMMANDS + 8, true) || !Room(at + 4, (unsigned long long)FrameMacroblocks * GEN4_BITSTREAM_DATA, true) ||
            (Edges ? !Room(at + 5, count * GEN4_BITSTREAM_EDGES, true) : Find(at + 5) || w[5])) return false;
        // Motion vectors of the two fields of 16 references, and of this picture. A missing one is zero.
        const UINT32 rows = (FrameRows + GEN4_BITSTREAM_VECTOR_ROWS - 1) & ~(GEN4_BITSTREAM_VECTOR_ROWS - 1);
        for (UINT32 i = 6; i < 40; ++i)
            if ((i >= 38 || Find(at + i) || w[i]) && !Room(at + i, rows * GEN4_BITSTREAM_VECTORS, i >= 38)) return false;
        for (UINT32 i = 40; i < 74; ++i) if (Find(at + i)) return false; // The order counts of the same pictures
        return true;
    }

    bool Slice(const UINT32* w)
    {
        const UINT32 first = w[6] & 0x7FFF, start = w[2], bytes = w[1];
        if (!Macroblocks || !HasBuffers || !SourceBytes || Ended) return false;
        if (Repair && bytes) return false;
        if (!bytes)
        {
            // A slice without data behind the last macroblock completes the picture.
            Ended = !start && !w[3] && !w[4] && !w[5] && w[6] == Macroblocks && !w[7];
            return Ended;
        }
        if (start >= SourceBytes || bytes > SourceBytes - start) return false;
        if (first >= Macroblocks || (w[6] >> 24) * Width + (w[6] >> 16 & 0xFF) != first || (w[6] >> 16 & 0xFF) >= Width) return false;
        return (w[3] & 0xF) <= 2 && (w[4] >> 24 & 0x3F) <= 32 && (w[4] >> 16 & 0x3F) <= 32;
    }

    // The commands for VC-1. Zero refuses the command.
    UINT32 Vc1Command(UINT32 at, UINT32 n)
    {
        const UINT32* w = Words + at;
        const UINT32 op = w[0] & 0xFFFF0000u;
        switch (op)
        {
        case GEN4_VC1_PICTURE:
        {
            const UINT32 width = w[1] & 0xFFFF, rows = w[1] >> 16, pitch = w[5] & 0x7F;
            if (n != 8 || Repair || Macroblocks || !width || !rows || width > 128 || rows > 128) return 0;
            for (UINT32 i = 0; i < n; ++i) if (Find(at + i)) return 0;
            if (w[6] != GEN4_VC1_OUTPUT || w[7]) return 0;
            const bool planes = (w[3] >> 23 & 1) != 0;
            if (planes && pitch * 2 < width) return 0;
            Vc1 = true;
            Width = width;
            PlaneBytes = planes ? pitch : 0;
            Macroblocks = width * rows;
            FrameRows = rows;
            return n;
        }
        case GEN4_VC1_SOURCE:
        {
            const IGFX_EXEC_RELOC* r = Find(at + 1);
            if (n != 3 || !Vc1 || !r || r->Buffer == IGFX_EXEC_STATE || (r->Offset & 4095) || Find(at + 2) || w[2]) return 0;
            SourceBytes = Buffers[r->Buffer].Size - r->Offset;
            return n;
        }
        case GEN4_VC1_BUFFERS:
        {
            if (n != 8 || !Vc1) return 0;
            const unsigned long long count = Macroblocks;
            // The planes and the motion vectors of the picture that a B picture refers to may be missing.
            const bool planes = Find(at + 1) || w[1] || PlaneBytes, vectors = Find(at + 3) || w[3];
            if ((planes && !Room(at + 1, PlaneBytes * FrameRows, false)) || !Room(at + 2, Width * GEN4_VC1_ROW_STORE, true) ||
                (vectors && !Room(at + 3, count * GEN4_VC1_VECTORS, false)) ||
                !Room(at + 4, count * GEN4_BITSTREAM_COMMANDS + 8, true) || !Room(at + 5, count * GEN4_VC1_DATA, true) ||
                !Room(at + 6, count * GEN4_VC1_EDGES, true) || !Room(at + 7, count * GEN4_VC1_VECTORS, true)) return 0;
            HasBuffers = true;
            return n;
        }
        case GEN4_VC1_OBJECT:
        {
            const UINT32 bytes = w[1], start = w[2], row = w[3] >> 24, next = w[4] >> 24;
            if (n != 6 || !Vc1 || !HasBuffers || !SourceBytes) return 0;
            for (UINT32 i = 0; i < n; ++i) if (Find(at + i)) return 0;
            if (!bytes || bytes >> 22 || start >= SourceBytes || bytes > SourceBytes - start) return 0;
            if ((w[3] & 0x00FFFFF8u) || (w[4] & 0x00FFFFFFu) || w[5] || row < NextRow || next <= row || next > FrameRows) return 0;
            NextRow = next;
            Ended = true;
            return n;
        }
        }
        return 0;
    }

    // Tells how long the command is. Zero refuses it.
    UINT32 Command(UINT32 at)
    {
        const UINT32* w = Words + at;
        const UINT32 left = Commands - at, n = (w[0] & 0xFFFF) + 2;
        if (Find(at)) return 0; // An address would replace the command itself.
        if (w[0] == GEN4_MI_NOOP || w[0] == 0x02000000u) return 1; // MI_FLUSH
        if (left < n) return 0;
        const UINT32 op = w[0] & 0xFFFF0000u;
        if ((op & 0xFF000000u) == GEN4_VC1_SOURCE) return Vc1Command(at, n);
        if (Vc1) return 0;
        // Only two of the commands contain addresses.
        for (UINT32 i = 0; i < n && op != GEN4_BITSTREAM_SOURCE && op != GEN4_BITSTREAM_BUFFERS; ++i)
            if (Find(at + i)) return 0;
        switch (op)
        {
        case GEN4_BITSTREAM_PICTURE:
            return n == 6 && Picture(w) ? n : 0;
        case GEN4_BITSTREAM_SCALING: // Six matrices for 4x4 blocks, and maybe two for 8x8
            return (n == 26 && w[1] == 0x3F) || (n == 58 && w[1] == 0xFF) ? n : 0;
        case GEN4_BITSTREAM_SLICE: // Two lists of references, and their weights
        {
            const UINT32 has = n > 2 ? w[1] : 0, lists = (has & 1) + (has >> 1 & 1), weights = (has >> 2 & 1) + (has >> 3 & 1);
            return lists && !(has & ~15u) && n == 2 + lists * 8 + weights * 48 ? n : 0;
        }
        case GEN4_BITSTREAM_SOURCE:
        {
            const IGFX_EXEC_RELOC* r = Find(at + 1);
            if (n != 3 || !r || r->Buffer == IGFX_EXEC_STATE || (r->Offset & 63) || Find(at + 2) || w[2]) return 0;
            SourceBytes = Buffers[r->Buffer].Size - r->Offset;
            return n;
        }
        case GEN4_BITSTREAM_BUFFERS:
            if (n != 74 || !Macroblocks || !BuffersValid(at)) return 0;
            HasBuffers = true;
            return n;
        case GEN4_BITSTREAM_OBJECT:
            return n == 8 && Slice(w) ? n : 0;
        }
        return 0;
    }

    // Checks one of the two parts. Commands is where it ends, and nothing may reach past that.
    bool Part(UINT32 at, UINT32* bad)
    {
        Width = Macroblocks = FrameMacroblocks = FrameRows = Edges = SourceBytes = PlaneBytes = NextRow = 0;
        HasBuffers = Ended = Vc1 = false;
        while (at < Commands)
        {
            *bad = at;
            const UINT32 n = Command(at);
            if (!n) return false;
            at += n;
        }
        return true;
    }

    // One picture with all of its slices, after the one without them. Bad is the command that is wrong.
    bool Run(const UINT32* words, UINT32 commands, const IGFX_EXEC_RELOC* relocs, UINT32 relocCount,
             const INTEL_EXEC_BUFFER* buffers, UINT32 bufferCount, UINT32* bad)
    {
        if (!Start(words, commands, commands, 0, relocs, relocCount, buffers, bufferCount, bad)) return false;
        if (commands <= IGFX_EXEC_BITSTREAM_START) return false;
        // The last word before the zeros that fill the first part is its end.
        UINT32 end = IGFX_EXEC_BITSTREAM_START - 1;
        while (end && !words[end] && !Find(end)) --end;
        *bad = end;
        if (words[end] != GEN4_MI_BATCH_BUFFER_END) return false;
        Commands = end;
        Repair = true;
        if (!Part(0, bad)) return false;
        const bool repairs = Ended;
        if (!repairs && (Macroblocks || SourceBytes)) return false;
        Commands = commands;
        Repair = false;
        return Part(IGFX_EXEC_BITSTREAM_START, bad) && Ended && (repairs || Vc1);
    }
};
