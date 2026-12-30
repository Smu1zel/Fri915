/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_render.cxx

Abstract:

    Command streams for Gen 3. Those of programs are checked and completed here, and those for GDI
    are written here. core/wddm_render.cxx does everything about Windows: memory, relocations and
    the scheduler.

Environment:

    Kernel mode only

--*/

#include "../intel_gdi_stream.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_exec.hxx"
#include "gen3_video.hxx"
#include "gen3_gdi.hxx"
#include "gen3_overlay.hxx"
#include "gen3_render.hxx"

#pragma code_seg("PAGE")

BOOLEAN Gen3IsOverlayValid(_In_ const IGFX_OVERLAY* Overlay, _In_ ULONG Size)
{
    PAGED_CODE();

    return Gen3OverlayValid(*Overlay, Size);
}

VOID Gen3LayoutStream(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video)
{
    PAGED_CODE();

    if (Video)
    {
        Stream->RelocCount = GEN3_VIDEO_RELOCS;
        Stream->FirstWord = GEN3_VIDEO_PROLOGUE;
        Stream->WordCount = Gen3VideoWords(Stream->Commands);
        Stream->StateWord = Gen3VideoStateWord(Stream->Commands);
    }
    else
    {
        // The commands plus MI_BATCH_BUFFER_END, padded to a QWORD
        Stream->FirstWord = 0;
        Stream->WordCount = (Stream->Commands + 2) & ~1u;
        Stream->StateWord = 0;
    }
}

BOOLEAN Gen3FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream)
{
    PAGED_CODE();

    UINT32* Commands = Stream->Words + Stream->FirstWord;
    Stream->BadWord = 0;
    if (Stream->Video != NULL)
    {
        const IGFX_EXEC_VIDEO& Video = *Stream->Video;
        if (!Gen3VideoValid(Video, Stream->Buffers, Stream->BufferCount) ||
            !Gen3VideoCommands(Video, Stream->Buffers[Video.Residual].Size, Commands, Stream->Commands, &Stream->BadWord))
            return FALSE;
        Gen3BuildVideo(Video, Stream->Commands, Stream->Words, Stream->Relocs);
        return TRUE;
    }

    GEN3_EXEC_VALIDATOR Validator;
    Validator.Tiles = IntelHasUnfencedTiles(Dev);
    if (!Validator.Run(Commands, Stream->Commands, Stream->Relocs, Stream->RelocCount, Stream->Buffers, Stream->BufferCount, &Stream->BadWord))
        return FALSE;
    Commands[Stream->Commands] = GEN3_MI_BATCH_BUFFER_END;
    if (Stream->WordCount > Stream->Commands + 1) Commands[Stream->Commands + 1] = GEN3_MI_NOOP;
    return TRUE;
}

NTSTATUS Gen3RenderGdi(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _Out_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();

    // Leave room for the batch end and its padding.
    INTEL_GDI_SINK sink = { p, Dev->VidMmApertureOffset, Dev->VidMmApertureSize,
                            (ULONG*)p->pDmaBuffer, min(p->DmaSize / 4, IGFX_EXEC_MAX_WORDS) - 2, 0,
                            p->pPatchLocationListOut, min(p->PatchLocationListOutSize, IGFX_EXEC_MAX_RELOCS), 0, 1 };
    GEN3_GDI_WRITER<INTEL_GDI_SINK> writer(sink);
    const NTSTATUS status = IntelEncodeGdi(p, writer, sink, Stream);
    if (!NT_SUCCESS(status)) return status;

    sink.Word(GEN3_MI_BATCH_BUFFER_END);
    if (sink.Count & 1) sink.Word(GEN3_MI_NOOP);
    Stream->Words = sink.Count;
    Stream->Relocs = sink.PatchCount;
    Stream->Ready = sink.Ready != 0;
    Stream->Selfs = Stream->SelfAddress = 0;
    return STATUS_SUCCESS;
}
