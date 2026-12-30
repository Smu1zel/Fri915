// MS-PL. Stand-in for the D3DKMT bridge (fri915-kmt.dll) that needs no hardware.
// Mesa runs normally on any PC and every command stream goes through the same
// validator as in the kernel. Nothing is drawn. Refusals are printed.
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "../kmd/hw/gen3/gen3_exec.hxx"
#include "transport.h"

struct Buffer { void* Data; UINT32 Size; };
static Buffer buffers[65536];
static CRITICAL_SECTION guard;
static unsigned streams, refused, live, presents;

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
    io->pci_id = 0x29b2;
    io->aperture_mb = 247;
    io->tiles = 1;
    io->alloc = Alloc;
    io->release = Release;
    io->lock = Lock;
    io->unlock = Unlock;
    io->idle = Idle;
    io->submit = Submit;
    io->wait = Wait;
    io->present = Present;
    io->close = Close;
    return 1;
}
