/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_render.cxx

Abstract:

    Command streams of programs for Gen 4 are checked and completed here. core/wddm_render.cxx does
    everything about Windows: memory, relocations and the scheduler.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen4_hw.hxx"
#include "gen4_exec.hxx"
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
    GEN4_EXEC_VALIDATOR Validator;
    Validator.Is4Series = IntelIs4Series(Dev);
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
