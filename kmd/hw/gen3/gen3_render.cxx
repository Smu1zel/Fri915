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

#include "bdd.hxx"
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

// Receives a GDI command stream. It is written straight to the DMA buffer with the
// addresses known now, and each address is also listed for Patch.
struct GEN3_GDI_SINK
{
    const DXGKARG_RENDER* Args;
    ULONG Base, Limit;       // Aperture segment in the GTT
    ULONG* Dma;
    ULONG MaxWords, Count;
    D3DDDI_PATCHLOCATIONLIST* Patches;
    ULONG MaxPatches, PatchCount;
    ULONG Ready;

    ULONG Words() const { return MaxWords - Count; }
    ULONG Relocs() const { return MaxPatches - PatchCount; }
    void Word(ULONG value) { Dma[Count++] = value; }

    void Address(UINT index, ULONG offset, bool)
    {
        D3DDDI_PATCHLOCATIONLIST& p = Patches[PatchCount];
        RtlZeroMemory(&p, sizeof(p));
        p.AllocationIndex = index;
        p.SlotId = PatchCount++;
        p.AllocationOffset = offset;
        p.PatchOffset = Count * sizeof(ULONG);
        const ULONG address = IgfxExecAddress(Args->pAllocationList[index], offset, Base, Limit);
        if (!address) Ready = 0;
        Word(address);
    }

    bool Surface(UINT index, GEN3_GDI_SURFACE& s) const
    {
        if (index >= Args->AllocationListSize) return false;
        const IGFX_ALLOCATION* a = (const IGFX_ALLOCATION*)Args->pAllocationList[index].hDeviceSpecificAllocation;
        if (!a) return false;
        s.Width = a->Width;
        s.Height = a->Height;
        s.Pitch = a->Pitch;
        s.Size = a->Size;
        s.BitsPerPixel = a->BitsPerPixel;
        s.Identity = (ULONG)(ULONG_PTR)a;
        s.CallerPitch = a->GdiType == D3DKMDT_GDISURFACE_STAGING_CPUVISIBLE ||
                        a->GdiType == D3DKMDT_GDISURFACE_EXISTINGSYSMEM;
        return true;
    }
};

NTSTATUS Gen3RenderGdi(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* p, _Out_ INTEL_GDI_STREAM* Stream)
{
    PAGED_CODE();

    // Leave room for the batch end and its padding.
    GEN3_GDI_SINK sink = { p, Dev->VidMmApertureOffset, Dev->VidMmApertureSize,
                           (ULONG*)p->pDmaBuffer, min(p->DmaSize / 4, IGFX_EXEC_MAX_WORDS) - 2, 0,
                           p->pPatchLocationListOut, min(p->PatchLocationListOutSize, IGFX_EXEC_MAX_RELOCS), 0, 1 };
    GEN3_GDI_WRITER<GEN3_GDI_SINK> writer(sink);
    ULONG at = (p->MultipassOffset >> 16) * sizeof(ULONG), rect = p->MultipassOffset & 0xffff;
    const ULONG header = FIELD_OFFSET(DXGK_RENDERKM_COMMAND, Command);
    bool full = false;
    while (at < p->CommandLength)
    {
        const DXGK_RENDERKM_COMMAND* c = (const DXGK_RENDERKM_COMMAND*)((const UCHAR*)p->pCommand + at);
        if (p->CommandLength - at < header || c->CommandSize < header || (c->CommandSize & 3) ||
            c->CommandSize > p->CommandLength - at)
        {
            IGFX_LOG_ERR("RenderKm: bad command at %lu of %u", at, p->CommandLength);
            return STATUS_INVALID_PARAMETER;
        }
        const GEN3_GDI_RESULT result = writer.Command(*c, rect);
        if (result == GEN3_GDI_FULL)
        {
            if (rect > 0xffff || at / sizeof(ULONG) > 0xffff) return STATUS_INVALID_PARAMETER;
            full = true;
            break;
        }
        if (result == GEN3_GDI_BAD)
        {
            static LONG samples = 0;
            const ULONG* w = (const ULONG*)&c->Command;
            if (InterlockedIncrement(&samples) <= 32)
                IGFX_LOG_ERR("RenderKm: skipped op %u: %x %x %x %x  %x %x %x %x  %x %x %x", c->OpCode,
                             w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10]);
        }
        at += c->CommandSize;
        rect = 0;
    }
    if (full && !sink.Count) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    sink.Word(GEN3_MI_BATCH_BUFFER_END);
    if (sink.Count & 1) sink.Word(GEN3_MI_NOOP);
    Stream->Words = sink.Count;
    Stream->Relocs = sink.PatchCount;
    Stream->Ready = sink.Ready != 0;
    Stream->Full = full;
    Stream->Next = (at / sizeof(ULONG)) << 16 | rect;
    return STATUS_SUCCESS;
}
