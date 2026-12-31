/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_render.cxx

Abstract:

    Command streams for Gen 4. Those of programs are checked and completed here, and those for GDI
    are written here. core/wddm_render.cxx does everything about Windows: memory, relocations and
    the scheduler.

Environment:

    Kernel mode only

--*/

#include "../intel_gdi_stream.hxx"
#include "gen4_hw.hxx"
#include "gen4_exec.hxx"
#include "gen4_bitstream.hxx"
#include "gen4_gdi.hxx"
#include "gen4_render.hxx"

#pragma code_seg("PAGE")

#define PAGE_WORDS (PAGE_SIZE / (UINT32)sizeof(UINT32))

VOID Gen4LayoutStream(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(Video);

    // The commands with their end, padded to a QWORD. The chip wants the tables at the start of a page.
    Stream->FirstWord = 0;
    Stream->WordCount = (Stream->Commands + 2) & ~1u;
    Stream->StateWord = 0;
    if (Stream->StateWords)
    {
        Stream->StateWord = (Stream->WordCount + PAGE_WORDS - 1) & ~(PAGE_WORDS - 1);
        Stream->WordCount = Stream->StateWord + ((Stream->StateWords + 1) & ~1u);
    }
}

BOOLEAN Gen4FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream)
{
    PAGED_CODE();

    if (Stream->Video != NULL) return FALSE;
    if (Stream->Bitstream)
    {
        GEN4_BITSTREAM_VALIDATOR Validator;
        if (!Validator.Run(Stream->Words, Stream->Commands, Stream->Relocs, Stream->RelocCount, Stream->Buffers,
                           Stream->BufferCount, &Stream->BadWord))
            return FALSE;
        Gen4EndStream(Stream);
        return TRUE;
    }
    GEN4_EXEC_VALIDATOR Validator;
    Validator.Is4Series = IntelIs4Series(Dev);
    Validator.HasMedia = IntelHasMedia(Dev);
    Validator.HasBitstream = IntelHasBitstream(Dev);
    if (!Validator.Run(Stream->Words, Stream->Commands, Stream->StateWord, Stream->StateWords, Stream->Relocs, Stream->RelocCount,
                       Stream->Buffers, Stream->BufferCount, &Stream->BadWord))
        return FALSE;
    Gen4EndStream(Stream);
    return TRUE;
}

VOID Gen4EndStream(_Inout_ INTEL_STREAM* Stream)
{
    PAGED_CODE();

    // What lies between the two belongs to nobody. Do not leave old kernel memory there.
    const UINT32 End = Stream->StateWords ? Stream->StateWord : Stream->WordCount;
    Stream->Words[Stream->Commands] = GEN4_MI_BATCH_BUFFER_END;
    for (UINT32 i = Stream->Commands + 1; i < End; ++i) Stream->Words[i] = GEN4_MI_NOOP;
    if (Stream->StateWords & 1) Stream->Words[Stream->StateWord + Stream->StateWords] = 0;
}

#define GDI_STATE_WORDS 8192u // Kept in memory until the commands are complete and their end is known
#define GDI_SELFS 1024u       // Addresses in the state itself
#define GDI_PLACED 512u       // Addresses of allocations in the state
#define GDI_IN_STATE 0x80000000u

struct GEN4_GDI_SELF
{
    ULONG Word;   // Of the commands, or with GDI_IN_STATE of the state
    ULONG Target; // Byte of the state
};

struct GEN4_GDI_MEMORY
{
    ULONG State[GDI_STATE_WORDS];
    GEN4_GDI_SELF Selfs[GDI_SELFS];
    ULONG Placed[GDI_PLACED]; // In the list for Patch
};

// Also collects the state. Copies and fills alone need none.
struct GEN4_GDI_SINK : INTEL_GDI_SINK
{
    GEN4_GDI_MEMORY* Memory;
    ULONG StateCount, SelfCount, PlacedCount;
    bool Failed;

    // The writer asks for space before it takes anything.
    ULONG StateWords()
    {
        if (Memory == NULL && !Failed)
        {
            Memory = (GEN4_GDI_MEMORY*)ExAllocatePoolWithTag(PagedPool, sizeof(*Memory), 'gEgI');
            Failed = Memory == NULL;
        }
        return Failed ? 0 : GDI_STATE_WORDS - StateCount;
    }

    ULONG Selfs() const { return min(GDI_SELFS - SelfCount, GDI_PLACED - PlacedCount); }
    ULONG At() const { return Count; }

    ULONG Take(ULONG words, ULONG align)
    {
        const ULONG at = (StateCount + align - 1) & ~(align - 1);
        RtlZeroMemory(Memory->State + StateCount, (at + words - StateCount) * sizeof(ULONG));
        StateCount = at + words;
        return at;
    }

    void State(ULONG at, ULONG value) { Memory->State[at] = value; }

    void Self(ULONG word, ULONG target)
    {
        GEN4_GDI_SELF& self = Memory->Selfs[SelfCount++];
        self.Word = word;
        self.Target = target;
    }

    void StatePointer(ULONG at, ULONG target) { Self(at | GDI_IN_STATE, target); }

    void Pointer(ULONG target)
    {
        Self(Count, target);
        Word(0);
    }

    void StateAddress(ULONG at, UINT index, ULONG offset, bool)
    {
        Memory->Placed[PlacedCount++] = PatchCount;
        State(at, List(index, offset, at * sizeof(ULONG)));
    }
};

// The state goes to the next page after the commands, and then a list of the words with addresses in it.
static void Gen4PlaceGdiState(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _Inout_ GEN4_GDI_SINK& Sink, _Inout_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();

    const ULONG Start = (Sink.Count + PAGE_WORDS - 1) & ~(PAGE_WORDS - 1), List = Start + ((Sink.StateCount + 1) & ~1u);
    Stream->Words = List + Sink.SelfCount;
    Stream->Selfs = Sink.SelfCount;
    Stream->SelfAddress = IntelStreamAddress(Dev, p->DmaBufferSegmentId, p->DmaBufferPhysicalAddress, 0, Stream->Words * sizeof(ULONG));
    const ULONG Address = Stream->SelfAddress + Start * sizeof(ULONG);
    for (ULONG i = 0; i < Sink.SelfCount; ++i)
    {
        const GEN4_GDI_SELF& Self = Sink.Memory->Selfs[i];
        const ULONG Word = Self.Word & ~GDI_IN_STATE;
        if (Self.Word & GDI_IN_STATE) Sink.Memory->State[Word] = Address + Self.Target;
        else Sink.Dma[Word] = Address + Self.Target;
        Sink.Dma[List + i] = Self.Word & GDI_IN_STATE ? Start + Word : Word;
    }
    for (ULONG i = 0; i < Sink.PlacedCount; ++i) Sink.Patches[Sink.Memory->Placed[i]].PatchOffset += Start * sizeof(ULONG);
    RtlZeroMemory(Sink.Dma + Sink.Count, (Start - Sink.Count) * sizeof(ULONG)); // Nobody's
    RtlCopyMemory(Sink.Dma + Start, Sink.Memory->State, Sink.StateCount * sizeof(ULONG));
    if (Sink.StateCount & 1) Sink.Dma[Start + Sink.StateCount] = 0;
}

// Writes the stream of a present, or without one that of the GDI commands in p.
static NTSTATUS Gen4WriteStream(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _In_opt_ const INTEL_GDI_PRESENT* Present,
                                _Out_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();

    // Besides the commands with their end: the state, the page that it starts at, and the list
    const ULONG Words = p->DmaSize / sizeof(ULONG), Rest = GDI_STATE_WORDS + PAGE_WORDS + GDI_SELFS + 2;
    if (Words < Rest + PAGE_WORDS) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    GEN4_GDI_SINK Sink = {};
    Sink.Args = p;
    Sink.Base = Dev->VidMmApertureOffset;
    Sink.Limit = Dev->VidMmApertureSize;
    Sink.Dma = (ULONG*)p->pDmaBuffer;
    Sink.MaxWords = min(Words - Rest, IGFX_EXEC_STATE_MAX_PART);
    Sink.Patches = p->pPatchLocationListOut;
    Sink.MaxPatches = min(p->PatchLocationListOutSize, IntelMaxRelocs(Dev));
    Sink.Ready = 1;
    GEN4_GDI_WRITER<GEN4_GDI_SINK> Writer(Sink, IntelIs4Series(Dev));
    NTSTATUS Status = Present != NULL ? IntelEncodePresent(p, *Present, Writer, Sink, Stream) : IntelEncodeGdi(p, Writer, Sink, Stream);
    if (NT_SUCCESS(Status))
    {
        Sink.Word(GEN4_MI_BATCH_BUFFER_END);
        if (Sink.Count & 1) Sink.Word(GEN4_MI_NOOP);
        Stream->Words = Sink.Count;
        Stream->Relocs = Sink.PatchCount;
        Stream->Ready = Sink.Ready != 0;
        Stream->Selfs = Stream->SelfAddress = 0;
        if (Sink.SelfCount) Gen4PlaceGdiState(Dev, p, Sink, Stream);
    }
    else if (Sink.Failed) Status = STATUS_NO_MEMORY; // A larger buffer would not help.
    if (Sink.Memory != NULL) ExFreePoolWithTag(Sink.Memory, 'gEgI');
    return Status;
}

NTSTATUS Gen4RenderGdi(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _Out_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();
    return Gen4WriteStream(Dev, p, NULL, Stream);
}

NTSTATUS Gen4RenderPresent(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _In_ const INTEL_GDI_PRESENT* Present,
                           _Out_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();
    return Gen4WriteStream(Dev, p, Present, Stream);
}
