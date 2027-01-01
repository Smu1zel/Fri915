/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_gdi_stream.hxx

Abstract:

    From the list of GDI commands that Windows passes, or from a present, to a stream in the DMA buffer.
    Only for the gen?_render.cxx files. intel_gdi.hxx writes the commands themselves.

Environment:

    Kernel mode only

--*/

#pragma once
#include "bdd.hxx"
#include "intel_gdi.hxx"

// Receives a GDI command stream. It is written straight to the DMA buffer with the
// addresses known now, and each address is also listed for Patch.
struct INTEL_GDI_SINK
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

    // Lists an address that will be at this byte of the stream, and tells what it is now.
    ULONG List(UINT index, ULONG offset, ULONG at)
    {
        D3DDDI_PATCHLOCATIONLIST& p = Patches[PatchCount];
        RtlZeroMemory(&p, sizeof(p));
        p.AllocationIndex = index;
        p.SlotId = PatchCount++;
        p.AllocationOffset = offset;
        p.PatchOffset = at;
        const ULONG address = IgfxExecAddress(Args->pAllocationList[index], offset, Base, Limit);
        if (!address) Ready = 0;
        return address;
    }

    void Address(UINT index, ULONG offset, bool) { Word(List(index, offset, Count * sizeof(ULONG))); }

    bool Surface(UINT index, INTEL_GDI_SURFACE& s) const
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
        s.Tiled = a->Tiled != 0;
        return true;
    }
};

// Encodes a present from the rectangle MultipassOffset on, as many as there is space for. Fills in Full and Next.
template<class WRITER>
NTSTATUS IntelEncodePresent(_In_ const DXGKARG_RENDER* p, _In_ const INTEL_GDI_PRESENT& Present, _Inout_ WRITER& Writer,
                            _In_ const INTEL_GDI_SINK& Sink, _Inout_ INTEL_GDI_STREAM* Stream)
{
    ULONG next = p->MultipassOffset;
    const INTEL_GDI_RESULT result = Writer.Present(Present, next);
    if (result == INTEL_GDI_BAD) return STATUS_ILLEGAL_INSTRUCTION; // Windows then draws by itself.
    if (result == INTEL_GDI_FULL && !Sink.Count) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    Stream->Full = result == INTEL_GDI_FULL;
    Stream->Next = next;
    return STATUS_SUCCESS;
}

// Encodes the commands from MultipassOffset on, as many as there is space for. Fills in Full and Next.
template<class WRITER>
NTSTATUS IntelEncodeGdi(_In_ const DXGKARG_RENDER* p, _Inout_ WRITER& Writer, _In_ const INTEL_GDI_SINK& Sink, _Inout_ INTEL_GDI_STREAM* Stream)
{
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
        const INTEL_GDI_RESULT result = Writer.Command(*c, rect);
        if (result == INTEL_GDI_FULL)
        {
            if (rect > 0xffff || at / sizeof(ULONG) > 0xffff) return STATUS_INVALID_PARAMETER;
            full = true;
            break;
        }
        if (result == INTEL_GDI_BAD)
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
    if (full && !Sink.Count) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    Stream->Full = full;
    Stream->Next = (at / sizeof(ULONG)) << 16 | rect;
    return STATUS_SUCCESS;
}
