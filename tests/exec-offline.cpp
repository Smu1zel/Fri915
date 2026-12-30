// MS-PL. Stand-in for the D3DKMT bridge (fri915-kmt.dll) that needs no hardware.
// Mesa runs normally on any PC and every command stream goes through the same
// validator as in the kernel. Nothing is drawn. Refusals are printed.
// FRI915_OFFLINE is the PCI ID of the chip in hex, 29b2 (Q35) without it.
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "../kmd/hw/gen3/gen3_exec.hxx"
#include "../kmd/hw/gen5/gen5_exec.hxx"
#include "transport.h"

struct Buffer { void* Data; UINT32 Size; };
static Buffer buffers[65536];
static CRITICAL_SECTION guard;
static unsigned streams, refused, live, presents, generation = 3;
static bool is4Series;

static i915_handle Alloc(void*, unsigned bytes, unsigned stride)
{
    unsigned h = 0;
    EnterCriticalSection(&guard);
    for (unsigned i = 1; i < ARRAYSIZE(buffers) && !h; ++i) if (!buffers[i].Data) h = i;
    if (h && stride >= 4 && (buffers[h].Data = calloc(1, bytes)) != NULL)
    {
        buffers[h].Size = (bytes + 4095) & ~4095u;
        ++live;
    }
    else h = 0;
    LeaveCriticalSection(&guard);
    return h;
}

static void Release(void*, i915_handle h)
{
    EnterCriticalSection(&guard);
    free(buffers[h].Data);
    buffers[h].Data = NULL;
    --live;
    LeaveCriticalSection(&guard);
}

static void* Lock(void*, i915_handle h, int) { return buffers[h].Data; }
static int Unlock(void*, i915_handle) { return 1; }
static int Idle(void*, i915_handle) { return 1; }
static int Wait(void*) { return 1; }
static int Present(void*, i915_handle, void*, unsigned, unsigned) { ++presents; return 1; }

static int Submit(void*, const uint32_t* words, unsigned count, const i915_reloc* relocs, unsigned nr,
                  const i915_handle* handles, const uint8_t* written, unsigned nh)
{
    INTEL_EXEC_BUFFER list[IGFX_EXEC_MAX_BUFFERS] = {};
    if (nh > IGFX_EXEC_MAX_BUFFERS) return 0;
    for (unsigned i = 0; i < nh; ++i)
    {
        list[i].Size = buffers[handles[i]].Size;
        list[i].Writable = written[i];
    }
    UINT32 bad = 0;
    GEN3_EXEC_VALIDATOR validator;
    validator.Tiles = true;
    EnterCriticalSection(&guard);
    ++streams;
    const bool ok = validator.Run((const UINT32*)words, count, (const IGFX_EXEC_RELOC*)relocs, nr, list, nh, &bad);
    if (!ok && ++refused <= 8)
    {
        printf("REFUSED stream %u, %u words, at word %u:", streams, count, bad);
        for (unsigned i = bad; i < count && i < bad + 8; ++i) printf(" %08x", words[i]);
        printf("\n  buffers:");
        for (unsigned i = 0; i < nh; ++i) printf(" %u%s", list[i].Size, written[i] ? "w" : "");
        printf("\n  stream:");
        for (unsigned i = 0; i < bad; ++i) printf("%s%08x", i % 12 ? " " : "\n    ", words[i]);
        printf("\n");
    }
    LeaveCriticalSection(&guard);
    return ok;
}

// Gen 4 and 5. Here the tables follow right after the commands.
static int SubmitState(void*, const uint32_t* words, unsigned commands, unsigned tables, const i915_reloc* relocs, unsigned nr,
                       const i915_handle* handles, const uint8_t* written, unsigned nh)
{
    static INTEL_EXEC_BUFFER list[IGFX_EXEC_STATE_MAX_BUFFERS];
    if (nh > IGFX_EXEC_STATE_MAX_BUFFERS || nr > IGFX_EXEC_STATE_MAX_RELOCS ||
        commands > IGFX_EXEC_STATE_MAX_PART || tables > IGFX_EXEC_STATE_MAX_PART) return 0;
    EnterCriticalSection(&guard);
    for (unsigned i = 0; i < nh; ++i)
    {
        list[i].Size = buffers[handles[i]].Size;
        list[i].Writable = written[i];
    }
    ++streams;
    UINT32 bad = 0;
    bool ok;
    if (generation == 5)
    {
        GEN5_EXEC_VALIDATOR validator;
        ok = validator.Run((const UINT32*)words, commands, commands, tables, (const IGFX_EXEC_RELOC*)relocs, nr, list, nh, &bad);
    }
    else
    {
        GEN4_EXEC_VALIDATOR validator;
        validator.Is4Series = is4Series;
        ok = validator.Run((const UINT32*)words, commands, commands, tables, (const IGFX_EXEC_RELOC*)relocs, nr, list, nh, &bad);
    }
    if (!ok && ++refused <= 8)
    {
        printf("REFUSED stream %u, %u + %u words, at word %u:", streams, commands, tables, bad);
        for (unsigned i = bad; i < commands && i < bad + 12; ++i) printf(" %08x", words[i]);
        printf("\n");
        for (unsigned i = 0; i < nr; ++i)
            if (relocs[i].word >= bad && relocs[i].word < bad + 12)
                printf("  +%u: buffer %d + %x%s\n", relocs[i].word - bad, (int)relocs[i].buffer, relocs[i].offset,
                       relocs[i].write ? "w" : "");
    }
    LeaveCriticalSection(&guard);
    return ok;
}

static void Report()
{
    printf("offline: %u streams, %u refused, %u presents, %u buffers left\n", streams, refused, presents, live);
    fflush(stdout);
}

static void Close(void*) {}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) InitializeCriticalSection(&guard);
    if (reason == DLL_PROCESS_DETACH && streams) Report();
    return TRUE;
}

extern "C" __declspec(dllexport) int __cdecl fri915_open(i915_transport* io)
{
    if (io->version != I915_TRANSPORT_VERSION) return 0;
    io->device = buffers;
    char text[16];
    io->pci_id = GetEnvironmentVariableA("FRI915_OFFLINE", text, sizeof(text)) ? strtoul(text, NULL, 16) : 0x29b2;
    const unsigned family = io->pci_id & 0xFF00;
    is4Series = family == 0x2E00 || (io->pci_id & 0xFFF0) == 0x2A40;
    if (io->pci_id == 0x0042 || io->pci_id == 0x0046) generation = 5;
    else if (is4Series || (io->pci_id & 0xFFF0) == 0x2A00 || (family == 0x2900 && io->pci_id < 0x29B0)) generation = 4;
    io->generation = generation;
    io->swizzle[0] = IGFX_SWIZZLE_9_10;
    io->swizzle[1] = IGFX_SWIZZLE_9;
    io->aperture_mb = 247;
    io->tiles = 1;
    io->alloc = Alloc;
    io->release = Release;
    io->lock = Lock;
    io->unlock = Unlock;
    io->idle = Idle;
    io->submit = Submit;
    io->submit_state = SubmitState;
    io->wait = Wait;
    io->present = Present;
    io->close = Close;
    return 1;
}
