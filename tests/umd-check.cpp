// MS-PL. Host test of igfxumd32.dll and igfxumd64.dll. It plays the Direct3D 9 runtime and needs
// no graphics hardware:
//   umd-check pixels [dll]   draws with softpipe and checks the results
//   umd-check streams [dll]  runs the i915 driver and passes every command
//                            stream through the kernel's validator. With "gen4" or
//                            "gen5" behind the name it is the crocus driver.
//   umd-check threads [dll]  the same, and deletes vertex shaders and devices
//                            while they are compiled. "exit" ends in the middle.
// "vista" as the last argument tells the driver that this is Windows Vista.
// Build with MinGW: g++ -O2 -static -fpermissive -w, with the WDK's um and shared
// folders as -idirafter.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <windows.h>
#include <winternl.h>
#include <d3d9types.h>
#include <d3d9caps.h>
#include <d3dkmthk.h>
#include <d3dumddi.h>
#include "../kmd/hw/gen3/gen3_video.hxx"
#include "../kmd/hw/gen4/gen4_exec.hxx"
#include "../kmd/hw/gen5/gen5_exec.hxx"

#ifndef MAKEFOURCC
#define MAKEFOURCC(a, b, c, d) ((DWORD)(a) | ((DWORD)(b) << 8) | ((DWORD)(c) << 16) | ((DWORD)(d) << 24))
#endif

static bool pixels, raw_caps, threads;
static bool gen4;  // A G45, or with gen5 a Westmere
static bool gen5;
static bool tiles; // What the kernel driver says about tiled surfaces
static int failures, checks;
static const char* step = "start";

static void expect(bool ok, const char* format, ...)
{
    ++checks;
    if (ok) return;
    ++failures;
    va_list args;
    va_start(args, format);
    printf("FAIL %s: ", step);
    vprintf(format, args);
    printf("\n");
    va_end(args);
    fflush(stdout);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), "line %d: %08lx", __LINE__, (unsigned long)hr_); } while (0)

// ---- The kernel side -------------------------------------------------------

#ifndef DDCAPS_BLT
#define DDCAPS_BLT 0x00000040
#endif
#ifndef DDCAPS_NOHARDWARE
#define DDCAPS_NOHARDWARE 0x02000000
#endif

// Windows maps allocations at whole pages, and the aligned SSE copies count on that.
template <class T> struct Pages
{
    typedef T value_type;
    Pages() {}
    template <class U> Pages(const Pages<U>&) {}
    T* allocate(size_t n) { return (T*)VirtualAlloc(NULL, n * sizeof(T), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
    void deallocate(T* p, size_t) { VirtualFree(p, 0, MEM_RELEASE); }
    template <class U> bool operator==(const Pages<U>&) const { return true; }
    template <class U> bool operator!=(const Pages<U>&) const { return false; }
};

struct Allocation { std::vector<BYTE, Pages<BYTE>> Data; HANDLE Resource; bool Locked; bool Opened; };
static std::vector<Allocation*> table(1);
static unsigned live, streams, refused, presents, denied;
static D3DKMT_HANDLE presented;
static unsigned videos;           // Streams for the MPEG-2 decoder
static unsigned pictures;         // Streams that say they only copy a finished picture
static D3DKMT_HANDLE picture_to;  // The surface of the last one
static BYTE commands[256 * 1024];
static D3DDDI_ALLOCATIONLIST list[IGFX_EXEC_STATE_MAX_BUFFERS];
static D3DDDI_PATCHLOCATIONLIST patches[1024];
static int contexts;

static Allocation* get(D3DKMT_HANDLE h) { return h < table.size() ? table[h] : NULL; }

static HRESULT APIENTRY cbAllocate(HANDLE, D3DDDICB_ALLOCATE* a)
{
    for (UINT i = 0; i < a->NumAllocations; ++i)
    {
        const IGFX_ALLOCATION_PRIVDATA* p = (const IGFX_ALLOCATION_PRIVDATA*)a->pAllocationInfo[i].pPrivateDriverData;
        expect(p->Magic == IGFX_ALLOC_PRIVDATA_MAGIC && p->Size && !(p->Size & 4095) &&
               p->Pitch * p->Height <= p->Size, "allocation %ux%u pitch %u size %u", p->Width, p->Height, p->Pitch, p->Size);
        if (p->IsPrimary) // Windows compares the fraction, not its value
            expect(a->pAllocationInfo[i].PrivateDriverDataSize >= sizeof(*p) && p->RefreshNumerator == 74250000 &&
                   p->RefreshDenominator == 1237500, "primary with %u/%u Hz", p->RefreshNumerator, p->RefreshDenominator);
        Allocation* n = new Allocation;
        n->Data.assign(p->Size, 0xcd);
        n->Resource = a->hResource;
        n->Locked = n->Opened = false;
        table.push_back(n);
        a->pAllocationInfo[i].hAllocation = (D3DKMT_HANDLE)(table.size() - 1);
        ++live;
    }
    return S_OK;
}

static void drop(size_t h) { delete table[h]; table[h] = NULL; --live; }

static HRESULT APIENTRY cbDeallocate(HANDLE, const D3DDDICB_DEALLOCATE* d)
{
    if (d->hResource)
    {
        for (size_t i = 1; i < table.size(); ++i) if (table[i] && table[i]->Resource == d->hResource) drop(i);
        return S_OK;
    }
    for (UINT i = 0; i < d->NumAllocations; ++i)
    {
        Allocation* a = get(d->HandleList[i]);
        expect(a && !a->Resource, "deallocated handle %u", d->HandleList[i]);
        if (a) drop(d->HandleList[i]);
    }
    return S_OK;
}

static HRESULT APIENTRY cbLock(HANDLE, D3DDDICB_LOCK* l)
{
    Allocation* a = get(l->hAllocation);
    expect(a != NULL, "locked dead handle %u", l->hAllocation);
    if (!a) return E_INVALIDARG;
    if (a->Opened) { ++denied; return E_INVALIDARG; } // Windows 7 lets only the creator lock a surface
    l->pData = a->Data.data();
    return S_OK;
}
static HRESULT APIENTRY cbUnlock(HANDLE, const D3DDDICB_UNLOCK*) { return S_OK; }

static HRESULT APIENTRY cbCreateContext(HANDLE, D3DDDICB_CREATECONTEXT* c)
{
    ++contexts;
    c->hContext = (HANDLE)0x77;
    c->pCommandBuffer = commands;
    c->CommandBufferSize = sizeof(commands);
    c->pAllocationList = list;
    c->AllocationListSize = ARRAYSIZE(list);
    c->pPatchLocationList = patches;
    c->PatchLocationListSize = 1024;
    return S_OK;
}
static HRESULT APIENTRY cbDestroyContext(HANDLE, const D3DDDICB_DESTROYCONTEXT*) { --contexts; return S_OK; }

// The kernel puts the tables behind the commands, see gen4_render.cxx.
static bool gen4_valid(const IGFX_EXEC_COMMAND* h, const UINT32* words, const INTEL_EXEC_BUFFER* buffers, UINT count, UINT32* bad)
{
    const IGFX_EXEC_RELOC* from = (const IGFX_EXEC_RELOC*)(words + h->WordCount);
    const UINT32 commands = h->Version == IGFX_EXEC_STATE_VERSION ? ((const IGFX_EXEC_TABLES*)(from + h->RelocCount))->CommandWords : h->WordCount;
    if (!commands || commands > h->WordCount) return false;
    const UINT32 state = h->WordCount - commands;
    if (commands > IGFX_EXEC_STATE_MAX_PART || state > IGFX_EXEC_STATE_MAX_PART || h->RelocCount > IGFX_EXEC_STATE_MAX_RELOCS) return false;
    const UINT32 start = (commands + 2 + 1023) & ~1023u;
    std::vector<UINT32> all(start + state + 2);
    memcpy(&all[0], words, commands * 4);
    memcpy(&all[start], words + commands, state * 4);
    std::vector<IGFX_EXEC_RELOC> relocs(from, from + h->RelocCount);
    for (size_t i = 0; i < relocs.size(); ++i) if (relocs[i].Word >= commands) relocs[i].Word += start - commands;
    if (gen5)
    {
        GEN5_EXEC_VALIDATOR v;
        return v.Run(&all[0], commands, start, state, relocs.data(), h->RelocCount, buffers, count, bad);
    }
    GEN4_EXEC_VALIDATOR v;
    v.Is4Series = true;
    return v.Run(&all[0], commands, start, state, relocs.data(), h->RelocCount, buffers, count, bad);
}

static HRESULT APIENTRY cbRender(HANDLE, D3DDDICB_RENDER* a)
{
    const IGFX_EXEC_COMMAND* h = (const IGFX_EXEC_COMMAND*)commands;
    const UINT32* words = (const UINT32*)(h + 1);
    static INTEL_EXEC_BUFFER buffers[IGFX_EXEC_STATE_MAX_BUFFERS];
    ++streams;
    const bool picture = h->Version == IGFX_EXEC_PICTURE_VERSION && tiles && !gen4;
    const bool video = h->Version == IGFX_EXEC_VIDEO_VERSION && tiles && !gen4;
    const bool state = h->Version == IGFX_EXEC_STATE_VERSION && gen4;
    bool ok = h->Magic == IGFX_RENDER_MAGIC && (h->Version == IGFX_EXEC_VERSION || picture || video || state) &&
              a->CommandLength == sizeof(*h) + h->WordCount * 4 + h->RelocCount * sizeof(IGFX_EXEC_RELOC) +
                                  (picture ? sizeof(IGFX_EXEC_PICTURE) : video ? sizeof(IGFX_EXEC_VIDEO) :
                                   state ? sizeof(IGFX_EXEC_TABLES) : 0) &&
              a->NumAllocations <= (gen4 ? IGFX_EXEC_STATE_MAX_BUFFERS : IGFX_EXEC_MAX_BUFFERS) && a->hContext == (HANDLE)0x77;
    for (UINT i = 0; ok && i < a->NumAllocations; ++i)
    {
        const Allocation* n = get(list[i].hAllocation);
        ok = n != NULL;
        if (!n) printf("stream names dead handle %u\n", list[i].hAllocation);
        else buffers[i] = {(UINT32)n->Data.size(), list[i].WriteOperation};
    }
    UINT32 bad = 0;
    if (ok && video)
    {
        const IGFX_EXEC_VIDEO* v = (const IGFX_EXEC_VIDEO*)(words + h->WordCount);
        ++videos;
        ok = !h->RelocCount && h->WordCount && h->WordCount <= IGFX_EXEC_MAX_WORDS &&
             Gen3VideoValid(*v, buffers, a->NumAllocations) &&
             Gen3VideoCommands(*v, buffers[v->Residual].Size, words, h->WordCount, &bad);
    }
    else if (ok && gen4) ok = gen4_valid(h, words, buffers, a->NumAllocations, &bad);
    else if (ok)
    {
        GEN3_EXEC_VALIDATOR v;
        v.Tiles = tiles;
        ok = v.Run(words, h->WordCount, (const IGFX_EXEC_RELOC*)(words + h->WordCount), h->RelocCount,
                   buffers, a->NumAllocations, &bad);
    }
    if (ok && picture)
    {
        const IGFX_EXEC_PICTURE* c = (const IGFX_EXEC_PICTURE*)(words + h->WordCount + h->RelocCount * 4);
        ++pictures;
        ok = c->Original < a->NumAllocations && c->Primary < a->NumAllocations && c->Original != c->Primary &&
             !buffers[c->Original].Writable && buffers[c->Primary].Writable &&
             c->Pitch && c->Tiled <= 1 && c->Pitch * 480 <= buffers[c->Original].Size;
        if (ok) picture_to = list[c->Primary].hAllocation;
    }
    if (!ok && ++refused <= 5)
    {
        printf("REFUSED stream %u in %s: %u words, at word %u:", streams, step, h->WordCount, bad);
        for (UINT i = bad; i < h->WordCount && i < bad + 8; ++i) printf(" %08x", words[i]);
        printf("\n");
    }
    a->pNewCommandBuffer = commands;
    a->NewCommandBufferSize = sizeof(commands);
    a->pNewAllocationList = list;
    a->NewAllocationListSize = ARRAYSIZE(list);
    a->pNewPatchLocationList = patches;
    a->NewPatchLocationListSize = 1024;
    return ok ? S_OK : E_INVALIDARG;
}

static HRESULT APIENTRY cbPresent(HANDLE, const D3DDDICB_PRESENT* p)
{
    ++presents;
    presented = p->hSrcAllocation;
    expect(get(p->hSrcAllocation) != NULL, "presented handle %u", p->hSrcAllocation);
    return S_OK;
}
static HRESULT APIENTRY cbSetDisplayMode(HANDLE, const D3DDDICB_SETDISPLAYMODE*) { return S_OK; }
static HRESULT APIENTRY cbQuery(HANDLE, const D3DDDICB_QUERYADAPTERINFO* q)
{
    IGFX_ADAPTER_INFO info = {0x8086, 0x29b2, 2, 3, 247u << 20, IGFX_FEATURE_TILES | IGFX_FEATURE_PICTURES | IGFX_FEATURE_VIDEO};
    if (gen4) info = {0x8086, gen5 ? 0x0042u : 0x2e12u, 3, gen5 ? 5u : 4u, 240u << 20, IGFX_FEATURE_STATE |
                      (IGFX_SWIZZLE_9_10 | IGFX_SWIZZLE_9 << 4) << IGFX_FEATURE_SWIZZLE_SHIFT};
    memcpy(q->pPrivateDriverData, &info, tiles ? sizeof(info) : IGFX_ADAPTER_INFO_MIN_SIZE);
    return S_OK;
}

// ---- The runtime side ------------------------------------------------------

static HANDLE adapter, dev;
static D3DDDI_ADAPTERFUNCS adapter_functions;
static D3DDDI_DEVICEFUNCS f;
static UINT_PTR next_resource = 0x1000;
enum { SIDE = 64 };

struct Surface { UINT Width, Height, Depth; };

static HANDLE create(D3DFORMAT format, UINT pool, UINT flags, std::vector<D3DDDI_SURFACEINFO> info, UINT mips = 1)
{
    D3DDDIARG_CREATERESOURCE a = {};
    a.Format = (D3DDDIFORMAT)format;
    a.Pool = (D3DDDI_POOL)pool;
    a.pSurfList = info.data();
    a.SurfCount = (UINT)info.size();
    a.MipLevels = mips;
    a.Flags.Value = flags;
    a.RefreshRate.Numerator = 74250000;
    a.RefreshRate.Denominator = 1237500;
    a.hResource = (HANDLE)++next_resource;
    const HANDLE before = a.hResource;
    const HRESULT hr = f.pfnCreateResource(dev, &a);
    expect(SUCCEEDED(hr) && a.hResource != before, "create format %u flags %x: %08lx", format, flags, (unsigned long)hr);
    return SUCCEEDED(hr) ? a.hResource : NULL;
}

static D3DDDI_SURFACEINFO surf(UINT w, UINT h, UINT d = 0, void* data = NULL, UINT pitch = 0, UINT slice = 0)
{
    D3DDDI_SURFACEINFO s = {};
    s.Width = w;
    s.Height = h;
    s.Depth = d;
    s.pSysMem = data;
    s.SysMemPitch = pitch;
    s.SysMemSlicePitch = slice;
    return s;
}

static UINT flag(void (*set)(D3DDDI_RESOURCEFLAGS&))
{
    D3DDDI_RESOURCEFLAGS v = {};
    set(v);
    return v.Value;
}
#define FLAG(name) flag([](D3DDDI_RESOURCEFLAGS& v) { v.name = 1; })

static void rs(D3DRENDERSTATETYPE s, DWORD v)
{
    const D3DDDIARG_RENDERSTATE a = {(D3DDDIRENDERSTATETYPE)s, v};
    OK(f.pfnSetRenderState(dev, &a));
}
static void tss(UINT stage, D3DDDITEXTURESTAGESTATETYPE s, DWORD v)
{
    const D3DDDIARG_TEXTURESTAGESTATE a = {stage, s, v};
    OK(f.pfnSetTextureStageState(dev, &a));
}

static void target(HANDLE rt, UINT sub = 0, UINT side = SIDE)
{
    const D3DDDIARG_SETRENDERTARGET a = {0, rt, sub};
    OK(f.pfnSetRenderTarget(dev, &a));
    const D3DDDIARG_VIEWPORTINFO v = {0, 0, side, side};
    OK(f.pfnSetViewport(dev, &v));
    const D3DDDIARG_ZRANGE z = {0.0f, 1.0f};
    OK(f.pfnSetZRange(dev, &z));
}

static void clear(DWORD color, float z = 1.0f, UINT flags = D3DCLEAR_TARGET)
{
    const D3DDDIARG_CLEAR a = {flags, color, z, 0};
    const RECT all = {0, 0, SIDE, SIDE};
    OK(f.pfnClear(dev, &a, 1, &all));
}

static DWORD pixel(HANDLE r, UINT x, UINT y, UINT sub = 0)
{
    D3DDDIARG_LOCK l = {};
    l.hResource = r;
    l.SubResourceIndex = sub;
    l.Flags.ReadOnly = 1;
    const HRESULT hr = f.pfnLock(dev, &l);
    expect(SUCCEEDED(hr) && l.pSurfData, "lock: %08lx", (unsigned long)hr);
    if (FAILED(hr) || !l.pSurfData) return 0;
    const DWORD v = *(const DWORD*)((const BYTE*)l.pSurfData + y * l.Pitch + x * 4);
    const D3DDDIARG_UNLOCK u = {r, sub};
    OK(f.pfnUnlock(dev, &u));
    return v;
}

static void is(HANDLE r, UINT x, UINT y, DWORD want, UINT sub = 0, int slack = 2)
{
    const DWORD got = pixel(r, x, y, sub);
    if (!pixels) return; // Nothing executes the streams
    bool ok = true;
    for (int s = 0; s < 24; s += 8) ok = ok && abs((int)(got >> s & 255) - (int)(want >> s & 255)) <= slack;
    expect(ok, "pixel %u,%u is %06lx instead of %06lx", x, y, got & 0xffffff, want & 0xffffff);
}

struct Vertex { float x, y, z, w; DWORD color; float u, v; };
static HANDLE screen_decl, model_decl;

static HANDLE decl(std::vector<D3DDDIVERTEXELEMENT> e)
{
    D3DDDIARG_CREATEVERTEXSHADERDECL a = {(UINT)e.size(), NULL};
    OK(f.pfnCreateVertexShaderDecl(dev, &a, e.data()));
    expect(a.ShaderHandle != NULL, "no declaration");
    return a.ShaderHandle;
}

static void um(const void* data, UINT stride)
{
    const D3DDDIARG_SETSTREAMSOURCEUM a = {0, stride};
    OK(f.pfnSetStreamSourceUm(dev, &a, data));
}

static void draw(D3DPRIMITIVETYPE type, UINT count, UINT start = 0)
{
    const D3DDDIARG_DRAWPRIMITIVE a = {type, start, count};
    OK(f.pfnDrawPrimitive(dev, &a, NULL));
}

static void rect(float x0, float y0, float x1, float y1, float z, DWORD color)
{
    const Vertex v[4] = {
        {x0, y0, z, 1, color, 0, 0}, {x1, y0, z, 1, color, 1, 0},
        {x0, y1, z, 1, color, 0, 1}, {x1, y1, z, 1, color, 1, 1},
    };
    OK(f.pfnSetVertexShaderDecl(dev, screen_decl));
    um(v, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
}

static void fixed()
{
    OK(f.pfnSetVertexShaderFunc(dev, NULL));
    OK(f.pfnSetPixelShader(dev, NULL));
    for (UINT i = 0; i < 8; ++i) OK(f.pfnSetTexture(dev, i, NULL));
    rs(D3DRS_LIGHTING, FALSE);
    rs(D3DRS_CULLMODE, D3DCULL_NONE);
    rs(D3DRS_ZENABLE, FALSE);
    rs(D3DRS_ALPHABLENDENABLE, FALSE);
    rs(D3DRS_SCISSORTESTENABLE, FALSE);
    tss(0, D3DDDITSS_COLOROP, D3DTOP_MODULATE);
    tss(0, D3DDDITSS_COLORARG1, D3DTA_TEXTURE);
    tss(0, D3DDDITSS_COLORARG2, D3DTA_DIFFUSE);
    tss(0, D3DDDITSS_ALPHAOP, D3DTOP_SELECTARG1);
    tss(0, D3DDDITSS_ALPHAARG1, D3DTA_DIFFUSE);
    tss(0, D3DDDITSS_MINFILTER, D3DTEXF_POINT);
    tss(0, D3DDDITSS_MAGFILTER, D3DTEXF_POINT);
    tss(0, D3DDDITSS_MIPFILTER, D3DTEXF_NONE);
    tss(0, D3DDDITSS_ADDRESSU, D3DTADDRESS_CLAMP);
    tss(0, D3DDDITSS_ADDRESSV, D3DTADDRESS_CLAMP);
    tss(1, D3DDDITSS_COLOROP, D3DTOP_DISABLE);
}

static void destroy(HANDLE r) { if (r) OK(f.pfnDestroyResource(dev, r)); }

// "Required Direct3D 9 capabilities" and "Required DXGI formats" for feature level 9_1.
// Level 9_2 needs more than this hardware has. Below 9_1 Windows offers no Direct3D 10 or 11 device, and no Aero.
static void level9(const D3DCAPS9& c, const std::vector<FORMATOP>& ops)
{
#define HAS(member, bits) expect((c.member & (bits)) == (bits), #member " lacks %08lx", (DWORD)(bits) & ~c.member)
    HAS(Caps, DDCAPS_BLT); // Or the runtime creates no primary surface and fullscreen programs crash
    expect(!(c.Caps & DDCAPS_NOHARDWARE), "Caps claims no hardware");
    HAS(Caps2, D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA);
    HAS(PresentationIntervals, D3DPRESENT_INTERVAL_IMMEDIATE | D3DPRESENT_INTERVAL_ONE);
    HAS(PrimitiveMiscCaps, D3DPMISCCAPS_COLORWRITEENABLE);
    HAS(ShadeCaps, D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_FOGGOURAUD |
                   D3DPSHADECAPS_SPECULARGOURAUDRGB);
    const DWORD filters = D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFLINEAR |
                          D3DPTFILTERCAPS_MAGFPOINT;
    HAS(TextureFilterCaps, filters);
    HAS(StretchRectFilterCaps, filters);
    HAS(TextureCaps, D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_PERSPECTIVE);
    const DWORD sides = D3DPTEXTURECAPS_NONPOW2CONDITIONAL | D3DPTEXTURECAPS_POW2;
    expect((c.TextureCaps & sides) == sides || !(c.TextureCaps & sides), "TextureCaps %08lx", c.TextureCaps);
    HAS(TextureAddressCaps, D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV | D3DPTADDRESSCAPS_MIRROR |
                            D3DPTADDRESSCAPS_WRAP);
    HAS(TextureOpCaps, D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2);
    HAS(SrcBlendCaps, D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_INVSRCALPHA |
                      D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_ZERO);
    HAS(DestBlendCaps, D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_INVSRCCOLOR |
                       D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_ZERO);
    HAS(ZCmpCaps, D3DPCMPCAPS_ALWAYS | D3DPCMPCAPS_LESSEQUAL);
    HAS(RasterCaps, D3DPRASTERCAPS_DEPTHBIAS | D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS);
    HAS(StencilCaps, D3DSTENCILCAPS_TWOSIDED);
#undef HAS
    expect(c.MaxTextureWidth >= 2048 && c.MaxTextureHeight >= 2048, "texture size");
    expect(c.NumSimultaneousRTs >= 1 && c.MaxSimultaneousTextures >= 8 && c.MaxTextureBlendStages >= 8, "stages");
    expect(c.MaxPrimitiveCount >= 65535 && c.MaxVertexIndex >= 65534, "primitives %lu indices %lu",
           c.MaxPrimitiveCount, c.MaxVertexIndex);
    expect(c.MaxVolumeExtent >= 256, "volume %lu", c.MaxVolumeExtent);
    expect(!c.MaxTextureRepeat || c.MaxTextureRepeat >= 128, "repeat %lu", c.MaxTextureRepeat);
    expect(c.MaxAnisotropy >= 2, "anisotropy %lu", c.MaxAnisotropy);
    expect(c.MaxVertexW >= 0, "vertex w %g", c.MaxVertexW);

    enum { TEX = 1, VOLUME = 2, CUBE = 4, TARGET = 8, SRGB_IN = 0x8000, SRGB_OUT = 0x100000, NO_BLEND = 0x200000, NO_FILTER = 0x40000, NO_WRAP = 0x1000000 };
    static const struct { UINT format, bits; } wanted[] = {
        {D3DFMT_A8R8G8B8, TEX | VOLUME | CUBE | TARGET | SRGB_IN | SRGB_OUT},
        {D3DFMT_X8R8G8B8, TEX | VOLUME | CUBE | TARGET | SRGB_IN | SRGB_OUT},
        {D3DFMT_Q8W8V8U8, TEX | CUBE}, {D3DFMT_V16U16, TEX}, {D3DFMT_V8U8, TEX}, {D3DFMT_L8, TEX | VOLUME | CUBE},
        {D3DFMT_DXT1, TEX | CUBE | SRGB_IN}, {D3DFMT_DXT2, TEX | CUBE | SRGB_IN}, {D3DFMT_DXT4, TEX | CUBE | SRGB_IN},
        {D3DFMT_D16, 0}, {D3DFMT_D24S8, 0},
    };
    for (const auto& w : wanted)
    {
        UINT have = 0;
        for (const FORMATOP& o : ops) if ((UINT)o.Format == w.format) have = o.Operations;
        expect(have && (have & w.bits) == w.bits && !(have & (NO_BLEND | NO_FILTER | NO_WRAP)),
               "level 9_1 needs %x of format %u, which has %x", w.bits, w.format, have);
    }
}

static void caps(D3DDDI_ADAPTERFUNCS& af)
{
    step = "caps";
    D3DCAPS9 c = {};
    D3DDDIARG_GETCAPS a = {};
    a.Type = D3DDDICAPS_GETD3D9CAPS;
    a.pData = &c;
    a.DataSize = sizeof(c);
    OK(af.pfnGetCaps(adapter, &a));
    // Gen 3 cannot run shader model 3.0, and reporting it would make programs fail.
    const DWORD model = gen4 ? 3 : 2;
    expect(c.VertexShaderVersion == D3DVS_VERSION(model, 0) && c.PixelShaderVersion == D3DPS_VERSION(model, 0),
           "shaders %lx %lx", c.VertexShaderVersion, c.PixelShaderVersion);
    expect(c.MaxTextureWidth == (gen4 ? 8192 : 2048) || pixels, "texture width %lu", c.MaxTextureWidth);
    printf("caps: Caps2 %08lx DevCaps %08lx DevCaps2 %08lx Raster %08lx Texture %08lx Misc %08lx\n"
           "  max %lux%lu volume %lu blend matrices %lu streams %lu primitives %lu point %g\n",
           c.Caps2, c.DevCaps, c.DevCaps2, c.RasterCaps, c.TextureCaps, c.PrimitiveMiscCaps, c.MaxTextureWidth,
           c.MaxTextureHeight, c.MaxVolumeExtent, c.MaxVertexBlendMatrices, c.MaxStreams, c.MaxPrimitiveCount,
           c.MaxPointSize);
    if (raw_caps) for (UINT i = 0; i < sizeof(c) / 4; ++i) printf("  dword %u: %08x\n", i, ((UINT*)&c)[i]);
    UINT n = 0;
    a.Type = D3DDDICAPS_GETFORMATCOUNT;
    a.pData = &n;
    a.DataSize = sizeof(n);
    OK(af.pfnGetCaps(adapter, &a));
    expect(n >= 10 && n < 64, "%u formats", n);
    std::vector<FORMATOP> ops(n);
    a.Type = D3DDDICAPS_GETFORMATDATA;
    a.pData = ops.data();
    a.DataSize = n * sizeof(FORMATOP);
    OK(af.pfnGetCaps(adapter, &a));
    // Windows 7 refuses the driver when any other format joins the group.
    static const UINT group[] = {20, 21, 22, 23, 24, 25, 31, 32, 33, 35, 36, 113, 116};
    for (const FORMATOP& o : ops)
    {
        bool member = false;
        for (UINT g : group) member = member || g == (UINT)o.Format;
        expect(member || !(o.Operations & 0x80000), "format %u in the ARGB group", (UINT)o.Format);
    }
    level9(c, ops);
    for (const FORMATOP& o : ops) printf("  format %u: %08x\n", (unsigned)o.Format, (unsigned)o.Operations);
}

static const DWORD vs_code[] = {
    0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,       // vs_2_0, dcl_position v0
    0x03000002, 0xc00f0000, 0x90e40000, 0xa0e40000,       // add oPos, v0, c0
    0x02000001, 0xd00f0000, 0xa0e40001, 0x0000ffff,       // mov oD0, c1
};
static const DWORD ps_code[] = {
    0xffff0200, 0x0200001f, 0x80000000, 0x900f0000,       // ps_2_0, dcl v0
    0x03000005, 0x800f0000, 0x90e40000, 0xa0e40000,       // mul r0, v0, c0
    0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff,       // mov oC0, r0
};

static const DWORD vs_relative_code[] = {
    0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,       // vs_2_0, dcl_position v0
    0x0200001f, 0x80000005, 0x900f0001,                   // dcl_texcoord v1
    0x0200002e, 0xb0010000, 0x90000001,                   // mova a0.x, v1.x
    0x02000001, 0xc00f0000, 0x90e40000,                   // mov oPos, v0
    0x03000001, 0xd00f0000, 0xa0e42001, 0xb0000000,       // mov oD0, c1[a0.x]
    0x0000ffff,
};

#include "umd-check-video.hxx"

static void scenes()
{
    const UINT RT = FLAG(RenderTarget), TEX = FLAG(Texture);
    step = "declarations";
    screen_decl = decl({{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITIONT, 0},
                        {0, 16, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
                        {0, 20, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}});
    model_decl = decl({{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0},
                       {0, 16, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
                       {0, 20, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}});

    step = "clear";
    HANDLE rt = create(D3DFMT_X8R8G8B8, 0, RT, {surf(SIDE, SIDE)});
    HANDLE z = create(D3DFMT_D24S8, 0, FLAG(ZBuffer), {surf(SIDE, SIDE)});
    target(rt);
    fixed();
    clear(0xff204060);
    is(rt, 0, 0, 0x204060);
    is(rt, 63, 63, 0x204060);

    step = "screen-space rectangle";
    rect(16, 16, 48, 48, 0.5f, 0xffff8000);
    is(rt, 32, 32, 0xff8000);
    is(rt, 16, 16, 0xff8000);
    is(rt, 47, 47, 0xff8000);
    is(rt, 15, 15, 0x204060);
    is(rt, 48, 48, 0x204060);

    step = "partial clear";
    const RECT part = {8, 8, 16, 16};
    const D3DDDIARG_CLEAR ca = {D3DCLEAR_TARGET, 0xff00ff00, 1, 0};
    OK(f.pfnClear(dev, &ca, 1, &part));
    is(rt, 8, 8, 0x00ff00);
    is(rt, 16, 16, 0xff8000);
    is(rt, 7, 7, 0x204060);

    step = "depth";
    const D3DDDIARG_SETDEPTHSTENCIL ds = {z};
    OK(f.pfnSetDepthStencil(dev, &ds));
    clear(0xff000000, 1.0f, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    rs(D3DRS_ZENABLE, TRUE);
    rs(D3DRS_ZWRITEENABLE, TRUE);
    rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    rect(0, 0, 32, 64, 0.25f, 0xffff0000);
    rect(0, 0, 64, 64, 0.75f, 0xff0000ff);
    is(rt, 10, 30, 0xff0000);
    is(rt, 50, 30, 0x0000ff);

    // Chess Titans writes the text of its balloon this way. The tests have to pass.
    step = "depth and stencil test without a depth buffer";
    const D3DDDIARG_SETDEPTHSTENCIL none = {NULL};
    OK(f.pfnSetDepthStencil(dev, &none));
    HANDLE text = create(D3DFMT_A8R8G8B8, 0, RT | TEX, {surf(SIDE, SIDE)});
    target(text);
    clear(0);
    rect(0, 0, 32, 64, 0.5f, 0xffffff00);
    is(text, 10, 30, 0xffff00);
    is(text, 50, 30, 0);
    rs(D3DRS_ZENABLE, FALSE);
    rs(D3DRS_STENCILENABLE, TRUE);
    rs(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
    rect(32, 0, 64, 64, 0.5f, 0xff00ffff);
    is(text, 50, 30, 0x00ffff);
    rs(D3DRS_STENCILENABLE, FALSE);
    target(rt);
    OK(f.pfnSetDepthStencil(dev, &ds));
    destroy(text);

    step = "blending";
    clear(0xff0000ff);
    rs(D3DRS_ALPHABLENDENABLE, TRUE);
    rs(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    rect(0, 0, 64, 64, 0, 0x80ff0000);
    is(rt, 30, 30, 0x80007f);
    rs(D3DRS_ALPHABLENDENABLE, FALSE);

    step = "scissor";
    clear(0xff000000);
    const RECT sc = {20, 20, 40, 40};
    OK(f.pfnSetScissorRect(dev, &sc));
    rs(D3DRS_SCISSORTESTENABLE, TRUE);
    rect(0, 0, 64, 64, 0, 0xffffffff);
    is(rt, 20, 20, 0xffffff);
    is(rt, 19, 19, 0);
    is(rt, 40, 40, 0);
    rs(D3DRS_SCISSORTESTENABLE, FALSE);

    step = "texture upload";
    DWORD image[16 * 16], level1[8 * 8];
    for (int i = 0; i < 256; ++i) image[i] = i % 16 < 8 ? 0xffff0000 : 0xff00ff00;
    for (DWORD& p : level1) p = 0xff123456;
    HANDLE sys = create(D3DFMT_A8R8G8B8, 1, TEX, {surf(16, 16, 0, image, 64), surf(8, 8, 0, level1, 32)}, 2);
    HANDLE tex = create(D3DFMT_A8R8G8B8, 0, TEX, {surf(16, 16), surf(8, 8)}, 2);
    D3DDDIARG_TEXBLT tb = {};
    tb.hDstResource = tex;
    tb.hSrcResource = sys;
    tb.SrcRect = {0, 0, 16, 16};
    OK(f.pfnTexBlt(dev, &tb));
    is(tex, 0, 0, 0xff0000);
    is(tex, 15, 15, 0x00ff00);
    is(tex, 3, 3, 0x123456, 1);
    OK(f.pfnSetTexture(dev, 0, tex));
    clear(0xff000000);
    rect(0, 0, 64, 64, 0, 0xffffffff);
    is(rt, 10, 30, 0xff0000);
    is(rt, 50, 30, 0x00ff00);

    step = "texture partial upload";
    for (DWORD& p : image) p = 0xff0000ff;
    tb.SrcRect = {4, 4, 8, 8};
    tb.DstPoint = {4, 4};
    OK(f.pfnTexBlt(dev, &tb));
    is(tex, 4, 4, 0x0000ff);
    is(tex, 7, 7, 0x0000ff);
    is(tex, 3, 3, 0xff0000);
    is(tex, 8, 8, 0x00ff00);

    step = "texture lock";
    D3DDDIARG_LOCK l = {};
    l.hResource = tex;
    l.Flags.AreaValid = 1;
    l.Area = {12, 12, 16, 16};
    OK(f.pfnLock(dev, &l));
    if (l.pSurfData)
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
            ((DWORD*)((BYTE*)l.pSurfData + y * l.Pitch))[x] = 0xffabcdef;
    D3DDDIARG_UNLOCK ul = {tex, 0};
    OK(f.pfnUnlock(dev, &ul));
    is(tex, 12, 12, 0xabcdef);
    is(tex, 11, 12, 0x00ff00);

    step = "smaller mip level";
    tss(0, D3DDDITSS_MIPFILTER, D3DTEXF_POINT);
    rect(0, 0, 8, 8, 0, 0xffffffff);
    is(rt, 4, 4, 0x123456);
    tss(0, D3DDDITSS_MIPFILTER, D3DTEXF_NONE);

    step = "vertex and index buffers";
    OK(f.pfnSetTexture(dev, 0, NULL));
    const Vertex quad[4] = {{-1, 1, 0.5f, 1, 0xff00ffff, 0, 0}, {1, 1, 0.5f, 1, 0xff00ffff, 1, 0},
                            {-1, -1, 0.5f, 1, 0xff00ffff, 0, 1}, {1, -1, 0.5f, 1, 0xff00ffff, 1, 1}};
    const WORD index[8] = {9, 9, 0, 1, 2, 2, 1, 3};
    HANDLE vb = create((D3DFORMAT)100, 0, FLAG(VertexBuffer), {surf(sizeof(Vertex) * 2 + sizeof(quad), 1)});
    HANDLE ib = create(D3DFMT_INDEX16, 0, FLAG(IndexBuffer), {surf(sizeof(index), 1)});
    l = {};
    l.hResource = vb;
    l.Flags.RangeValid = 1;
    l.Range.Offset = 2 * sizeof(Vertex);
    l.Range.Size = sizeof(quad);
    OK(f.pfnLock(dev, &l));
    memcpy(l.pSurfData, quad, sizeof(quad));
    ul.hResource = vb;
    OK(f.pfnUnlock(dev, &ul));
    HANDLE sys_ib = create(D3DFMT_INDEX16, 1, FLAG(IndexBuffer), {surf(sizeof(index), 1, 0, (void*)index)});
    D3DDDIARG_BUFFERBLT bb = {};
    bb.hDstResource = ib;
    bb.hSrcResource = sys_ib;
    bb.SrcRange.Size = sizeof(index);
    OK(f.pfnBufBlt(dev, &bb));
    const D3DDDIARG_SETSTREAMSOURCE ss = {0, vb, sizeof(Vertex), sizeof(Vertex)};
    OK(f.pfnSetStreamSource(dev, &ss));
    const D3DDDIARG_SETINDICES si = {ib, 2};
    OK(f.pfnSetIndices(dev, &si));
    OK(f.pfnSetVertexShaderDecl(dev, model_decl));
    clear(0xff000000);
    const D3DDDIARG_DRAWINDEXEDPRIMITIVE dip = {D3DPT_TRIANGLELIST, 1, 0, 4, 2, 2};
    OK(f.pfnDrawIndexedPrimitive(dev, &dip));
    is(rt, 1, 1, 0x00ffff);
    is(rt, 62, 62, 0x00ffff);

    step = "indexed draw from user memory";
    clear(0xff000000);
    um(quad, sizeof(Vertex));
    const D3DDDIARG_DRAWINDEXEDPRIMITIVE2 dip2 = {D3DPT_TRIANGLELIST, 0, 0, 4, 4, 2};
    OK(f.pfnDrawIndexedPrimitive2(dev, &dip2, 2, index, NULL));
    is(rt, 1, 1, 0x00ffff);

    step = "transforms";
    D3DDDIARG_SETTRANSFORM tr = {};
    tr.TransformType = D3DTS_PROJECTION;
    tr.Matrix._11 = 0.5f; tr.Matrix._22 = 0.5f; tr.Matrix._33 = 1; tr.Matrix._44 = 1;
    OK(f.pfnSetTransform(dev, &tr));
    clear(0xff000000);
    um(quad, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
    is(rt, 32, 32, 0x00ffff);
    is(rt, 12, 32, 0);
    tr.Matrix._11 = tr.Matrix._22 = 1;
    OK(f.pfnSetTransform(dev, &tr));

    step = "lighting";
    D3DDDIARG_SETLIGHT li = {0, D3DDDI_SETLIGHT_DATA};
    D3DDDI_LIGHT light = {};
    light.Type = (D3DLIGHTTYPE)D3DLIGHT_DIRECTIONAL;
    light.Diffuse = {1, 1, 1, 1};
    light.Direction = {0, 0, 1};
    const D3DDDIARG_CREATELIGHT cl = {0};
    OK(f.pfnCreateLight(dev, &cl));
    OK(f.pfnSetLight(dev, &li, &light));
    li.DataType = D3DDDI_SETLIGHT_ENABLE;
    OK(f.pfnSetLight(dev, &li, NULL));
    D3DDDIARG_SETMATERIAL mat = {};
    mat.Diffuse = {0, 1, 0, 1};
    mat.Emissive = {0.5f, 0, 0, 0};
    OK(f.pfnSetMaterial(dev, &mat));
    rs(D3DRS_LIGHTING, TRUE);
    rs(D3DRS_COLORVERTEX, FALSE);
    struct Lit { float x, y, z, nx, ny, nz; };
    const Lit lit[3] = {{-1, 3, 0.5f, 0, 0, -1}, {3, -1, 0.5f, 0, 0, -1}, {-1, -1, 0.5f, 0, 0, -1}};
    HANDLE lit_decl = decl({{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
                            {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0}});
    OK(f.pfnSetVertexShaderDecl(dev, lit_decl));
    um(lit, sizeof(Lit));
    draw(D3DPT_TRIANGLELIST, 1);
    is(rt, 32, 32, 0x80ff00, 0, 3);
    li.DataType = D3DDDI_SETLIGHT_DISABLE;
    OK(f.pfnSetLight(dev, &li, NULL));
    rs(D3DRS_LIGHTING, FALSE);

    step = "shaders";
    D3DDDIARG_CREATEVERTEXSHADERFUNC cv = {sizeof(vs_code), NULL};
    OK(f.pfnCreateVertexShaderFunc(dev, &cv, (const UINT*)vs_code));
    D3DDDIARG_CREATEPIXELSHADER cp = {sizeof(ps_code), NULL};
    OK(f.pfnCreatePixelShader(dev, &cp, (const UINT*)ps_code));
    OK(f.pfnSetVertexShaderFunc(dev, cv.ShaderHandle));
    OK(f.pfnSetPixelShader(dev, cp.ShaderHandle));
    const float vc[8] = {1, 0, 0, 0, 1, 0.5f, 0, 1}, pc[4] = {1, 1, 1, 1}, pc2[4] = {0, 1, 0, 1};
    const D3DDDIARG_SETVERTEXSHADERCONST vk = {0, 2};
    OK(f.pfnSetVertexShaderConst(dev, &vk, vc));
    const D3DDDIARG_SETPIXELSHADERCONST pk = {0, 1};
    OK(f.pfnSetPixelShaderConst(dev, &pk, pc));
    OK(f.pfnSetVertexShaderDecl(dev, model_decl));
    clear(0xff000000);
    um(quad, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
    is(rt, 50, 32, 0xff8000);
    is(rt, 20, 32, 0);
    OK(f.pfnSetPixelShaderConst(dev, &pk, pc2));
    um(quad, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
    is(rt, 50, 32, 0x008000);

    // A bone number that does not exist must not be read from behind the constants. Unused
    // vertices at the end of a group of four have any number.
    step = "relative constants";
    D3DDDIARG_CREATEVERTEXSHADERFUNC cr = {sizeof(vs_relative_code), NULL};
    OK(f.pfnCreateVertexShaderFunc(dev, &cr, (const UINT*)vs_relative_code));
    OK(f.pfnSetVertexShaderFunc(dev, cr.ShaderHandle));
    OK(f.pfnSetPixelShaderConst(dev, &pk, pc));
    const float bone[4] = {0, 0.5f, 1, 1};
    const D3DDDIARG_SETVERTEXSHADERCONST bk = {3, 1};
    OK(f.pfnSetVertexShaderConst(dev, &bk, bone));
    for (const float number : {2.0f, 30000.0f, 900000.0f, 5e8f, -30000.0f, -5e8f, 2.0f})
    {
        const Vertex v[5] = {{-1, 1, 0.5f, 1, 0, number, 0}, {1, 1, 0.5f, 1, 0, number, 0},
                             {-1, -1, 0.5f, 1, 0, number, 0}, {1, -1, 0.5f, 1, 0, number, 0},
                             {1, -1, 0.5f, 1, 0, number, 0}};
        clear(0xff400000);
        um(v, sizeof(Vertex));
        draw(D3DPT_TRIANGLESTRIP, 3);
        is(rt, 32, 32, number == 2.0f ? 0x0080ff : 0);
    }
    OK(f.pfnSetVertexShaderFunc(dev, cv.ShaderHandle));
    OK(f.pfnSetPixelShaderConst(dev, &pk, pc2));
    OK(f.pfnDeleteVertexShaderFunc(dev, cr.ShaderHandle));

    step = "state sets";
    D3DDDIARG_STATESET st = {};
    st.Operation = 0;
    OK(f.pfnStateSet(dev, &st));
    const HANDLE set = st.hStateSet;
    OK(f.pfnSetPixelShaderConst(dev, &pk, pc));
    st.Operation = 1;
    OK(f.pfnStateSet(dev, &st));
    um(quad, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
    is(rt, 50, 32, 0x008000);
    st.hStateSet = set;
    st.Operation = 3;
    OK(f.pfnStateSet(dev, &st));
    um(quad, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
    is(rt, 50, 32, 0xff8000);
    st.Operation = 2;
    OK(f.pfnStateSet(dev, &st));
    OK(f.pfnSetVertexShaderFunc(dev, NULL));
    OK(f.pfnSetPixelShader(dev, NULL));
    OK(f.pfnDeleteVertexShaderFunc(dev, cv.ShaderHandle));
    OK(f.pfnDeletePixelShader(dev, cp.ShaderHandle));

    step = "render to texture";
    HANDLE rtt = create(D3DFMT_A8R8G8B8, 0, RT | TEX, {surf(SIDE, SIDE)});
    target(rtt);
    clear(0xff00ff00);
    rect(0, 0, 32, 64, 0, 0xffff00ff);
    target(rt);
    OK(f.pfnSetTexture(dev, 0, rtt));
    rect(0, 0, 64, 64, 0, 0xffffffff);
    is(rt, 10, 10, 0xff00ff);
    is(rt, 50, 10, 0x00ff00);
    OK(f.pfnSetTexture(dev, 0, NULL));

    step = "color fill and blits";
    D3DDDIARG_COLORFILL cf = {};
    cf.hResource = rt;
    cf.DstRect = {0, 0, 32, 32};
    cf.Color = 0xff112233;
    OK(f.pfnColorFill(dev, &cf));
    is(rt, 31, 31, 0x112233);
    is(rt, 50, 10, 0x00ff00);
    D3DDDIARG_BLT b = {};
    b.hSrcResource = rt;
    b.SrcRect = {0, 0, 32, 32};
    b.hDstResource = rtt;
    b.DstRect = {0, 0, 64, 64};
    OK(f.pfnBlt(dev, &b));
    is(rtt, 60, 60, 0x112233);
    b.DstRect = {32, 32, 64, 64};
    b.SrcRect = {32, 0, 64, 32};
    OK(f.pfnBlt(dev, &b));
    is(rtt, 60, 60, 0x00ff00);
    is(rtt, 10, 10, 0x112233);
    std::vector<DWORD> back(SIDE * SIDE);
    HANDLE plain = create(D3DFMT_A8R8G8B8, 1, 0, {surf(SIDE, SIDE, 0, back.data(), SIDE * 4)});
    b.hSrcResource = rtt;
    b.hDstResource = plain;
    b.SrcRect = b.DstRect = {0, 0, 64, 64};
    OK(f.pfnBlt(dev, &b));
    is(plain, 60, 60, 0x00ff00);
    is(plain, 10, 10, 0x112233);
    for (DWORD& p : back) p = 0xff445566;
    b.hSrcResource = plain;
    b.hDstResource = rtt;
    OK(f.pfnBlt(dev, &b));
    is(rtt, 20, 40, 0x445566);

    step = "color key and slow blits";
    for (int i = 0; i < SIDE * SIDE; ++i) back[i] = i % SIDE < 32 ? 0x00ff00ff : 0xff00ffff;
    cf.hResource = rtt;
    cf.DstRect = {0, 0, 64, 64};
    cf.Color = 0xff010101;
    OK(f.pfnColorFill(dev, &cf));
    b.Flags.SrcColorKey = 1;
    b.ColorKey = 0xff00ff;
    b.SrcRect = {0, 0, 64, 64};
    b.DstRect = {0, 0, 32, 32};
    OK(f.pfnBlt(dev, &b));
    is(rtt, 10, 10, 0x010101);
    is(rtt, 20, 10, 0x00ffff);
    is(rtt, 40, 10, 0x010101);
    b.Flags.Value = 0;
    b.Flags.MirrorLeftRight = 1;
    b.SrcRect = b.DstRect = {0, 0, 64, 64};
    OK(f.pfnBlt(dev, &b));
    is(rtt, 10, 10, 0x00ffff);
    is(rtt, 50, 10, 0xff00ff);
    b.Flags.Value = 0;
    std::vector<WORD> back16(SIDE * SIDE);
    HANDLE plain16 = create(D3DFMT_R5G6B5, 1, 0, {surf(SIDE, SIDE, 0, back16.data(), SIDE * 2)});
    b.hSrcResource = rtt;
    b.hDstResource = plain16;
    OK(f.pfnBlt(dev, &b));
    if (pixels) expect(back16[10 * SIDE + 10] == 0x07ff && back16[10 * SIDE + 50] == 0xf81f, "16-bit copy %04x %04x", back16[10 * SIDE + 10], back16[10 * SIDE + 50]);
    destroy(plain16);

    step = "mip generation";
    HANDLE gen = create(D3DFMT_A8R8G8B8, 0, TEX | FLAG(AutogenMipmap) | RT, {surf(16, 16)});
    cf.hResource = gen;
    cf.DstRect = {0, 0, 16, 16};
    cf.Color = 0xff800080;
    OK(f.pfnColorFill(dev, &cf));
    const D3DDDIARG_GENERATEMIPSUBLEVELS gm = {gen, D3DDDITEXF_LINEAR};
    OK(f.pfnGenerateMipSubLevels(dev, &gm));
    OK(f.pfnSetTexture(dev, 0, gen));
    tss(0, D3DDDITSS_MIPFILTER, D3DTEXF_POINT);
    clear(0xff000000);
    rect(0, 0, 4, 4, 0, 0xffffffff);
    is(rt, 2, 2, 0x800080);
    tss(0, D3DDDITSS_MIPFILTER, D3DTEXF_NONE);

    step = "cube texture";
    DWORD faces[6][16 * 16];
    std::vector<D3DDDI_SURFACEINFO> fs, fv;
    for (int i = 0; i < 6; ++i)
    {
        for (DWORD& p : faces[i]) p = 0xff000000 | (0x202020 * (i + 1));
        fs.push_back(surf(16, 16, 0, faces[i], 64));
        fv.push_back(surf(16, 16));
    }
    HANDLE cube_sys = create(D3DFMT_A8R8G8B8, 1, FLAG(CubeMap) | TEX, fs);
    HANDLE cube = create(D3DFMT_A8R8G8B8, 0, FLAG(CubeMap) | TEX, fv);
    for (UINT i = 0; i < 6; ++i)
    {
        tb = {};
        tb.hDstResource = cube;
        tb.hSrcResource = cube_sys;
        tb.CubeMapFace = i;
        tb.SrcRect = {0, 0, 16, 16};
        OK(f.pfnTexBlt(dev, &tb));
        is(cube, 5, 5, 0x202020 * (i + 1), i);
    }
    struct Dir { float x, y, z, w, s, t, r; };
    const Dir dir[3] = {{0, 0, 0, 1, 0, 0, 1}, {128, 0, 0, 1, 0.1f, 0, 1}, {0, 128, 0, 1, 0, 0.1f, 1}};
    HANDLE dir_decl = decl({{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITIONT, 0},
                            {0, 16, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_TEXCOORD, 0}});
    OK(f.pfnSetVertexShaderDecl(dev, dir_decl));
    OK(f.pfnSetTexture(dev, 0, cube));
    um(dir, sizeof(Dir));
    draw(D3DPT_TRIANGLELIST, 1);
    is(rt, 20, 20, 0xa0a0a0); // +Z

    step = "volume texture";
    DWORD bricks[4][8 * 8];
    for (int k = 0; k < 4; ++k) for (DWORD& p : bricks[k]) p = 0xff000000 | (0x40 * k);
    HANDLE vol_sys = create(D3DFMT_A8R8G8B8, 1, FLAG(Volume) | TEX, {surf(8, 8, 4, bricks, 32, 256)});
    HANDLE vol = create(D3DFMT_A8R8G8B8, 0, FLAG(Volume) | TEX, {surf(8, 8, 4)});
    D3DDDIARG_VOLUMEBLT vblt = {};
    vblt.hDstResource = vol;
    vblt.hSrcResource = vol_sys;
    vblt.SrcBox.Right = vblt.SrcBox.Bottom = 8;
    vblt.SrcBox.Back = 4;
    OK(f.pfnVolBlt(dev, &vblt));
    l = {};
    l.hResource = vol;
    OK(f.pfnLock(dev, &l));
    if (pixels && l.pSurfData)
        for (UINT k = 0; k < 4; ++k)
            expect(*(DWORD*)((BYTE*)l.pSurfData + k * l.SlicePitch + 3 * l.Pitch + 12) == (0xff000000 | (0x40 * k)), "slice %u", k);
    ul.hResource = vol;
    OK(f.pfnUnlock(dev, &ul));
    const Dir vdir[3] = {{0, 0, 0, 1, 0, 0, 0.6f}, {128, 0, 0, 1, 1, 0, 0.6f}, {0, 128, 0, 1, 0, 1, 0.6f}};
    OK(f.pfnSetTexture(dev, 0, vol));
    um(vdir, sizeof(Dir));
    draw(D3DPT_TRIANGLELIST, 1);
    is(rt, 20, 20, 0x000080);

    step = "compressed and 16-bit textures";
    const DWORD dxt[8] = {0x07e0f800, 0, 0x07e0f800, 0, 0x07e0f800, 0x55555555, 0x07e0f800, 0x55555555};
    HANDLE d_sys = create(D3DFMT_DXT1, 1, TEX, {surf(8, 8, 0, (void*)dxt, 16)});
    HANDLE d_vid = create(D3DFMT_DXT1, 0, TEX, {surf(8, 8)});
    tb = {};
    tb.hDstResource = d_vid;
    tb.hSrcResource = d_sys;
    tb.SrcRect = {0, 0, 8, 8};
    OK(f.pfnTexBlt(dev, &tb));
    OK(f.pfnSetTexture(dev, 0, d_vid));
    rect(0, 0, 64, 64, 0, 0xffffffff);
    is(rt, 32, 10, 0xff0000);
    is(rt, 32, 50, 0x00ff00);
    WORD half[16];
    for (WORD& p : half) p = 0x07e0;
    HANDLE h_sys = create(D3DFMT_R5G6B5, 1, TEX, {surf(4, 4, 0, half, 8)});
    HANDLE h_vid = create(D3DFMT_R5G6B5, 0, TEX, {surf(4, 4)});
    tb.hDstResource = h_vid;
    tb.hSrcResource = h_sys;
    tb.SrcRect = {0, 0, 4, 4};
    OK(f.pfnTexBlt(dev, &tb));
    OK(f.pfnSetTexture(dev, 0, h_vid));
    rect(0, 0, 64, 64, 0, 0xffffffff);
    is(rt, 32, 10, 0x00ff00);

    step = "query";
    D3DDDIARG_CREATEQUERY cq = {D3DDDIQUERYTYPE_EVENT, NULL};
    OK(f.pfnCreateQuery(dev, &cq));
    D3DDDIARG_ISSUEQUERY iq = {};
    iq.hQuery = cq.hQuery;
    iq.Flags.End = 1;
    OK(f.pfnIssueQuery(dev, &iq));
    BOOL done = FALSE;
    const D3DDDIARG_GETQUERYDATA gq = {cq.hQuery, &done};
    expect(f.pfnGetQueryData(dev, &gq) == S_OK && done, "event did not finish");
    OK(f.pfnDestroyQuery(dev, cq.hQuery));

    step = "present and share";
    destroy(create(D3DFMT_A8R8G8B8, 0, RT | FLAG(Primary), {surf(1280, 720)}));
    HANDLE shared = create(D3DFMT_X8R8G8B8, 0, RT | FLAG(SharedResource), {surf(100, 50)});
    const HANDLE shared_runtime = (HANDLE)next_resource;
    target(shared);
    rect(0, 0, 64, 50, 0, 0xffffffff);
    D3DDDIARG_PRESENT p = {};
    p.hSrcResource = shared;
    p.Flags.Blt = 1;
    OK(f.pfnPresent(dev, &p));
    if (!pixels)
    {
        expect(presents == 1 && get(presented) && get(presented)->Resource == shared_runtime, "presented the wrong allocation");
        IGFX_ALLOCATION_PRIVDATA meta = {IGFX_ALLOC_PRIVDATA_MAGIC, 40, 30, 192, 32, D3DDDIFMT_A8R8G8B8, 8192, 0};
        Allocation* foreign = new Allocation;
        foreign->Data.assign(8192, 0x5a);
        foreign->Resource = (HANDLE)0x5555;
        foreign->Locked = false;
        foreign->Opened = true;
        table.push_back(foreign);
        ++live;
        D3DDDI_OPENALLOCATIONINFO oi = {};
        oi.hAllocation = (D3DKMT_HANDLE)(table.size() - 1);
        oi.pPrivateDriverData = &meta;
        oi.PrivateDriverDataSize = sizeof(meta);
        D3DDDIARG_OPENRESOURCE oa = {};
        oa.NumAllocations = 1;
        oa.pOpenAllocationInfo = &oi;
        oa.hResource = foreign->Resource;
        OK(f.pfnFlush(dev));
        const unsigned quiet = streams;
        OK(f.pfnOpenResource(dev, &oa));
        OK(f.pfnFlush(dev));
        expect(streams == quiet, "opening a surface draws on it"); // It may be the desktop
        pixel(oa.hResource, 39, 29); // Through a copy, which this side doesn't draw
        pixel(oa.hResource, 0, 0);
        expect(denied == !gen4, "asked %u times to lock an opened surface", denied);
        denied = 0;
        target(rt);
        OK(f.pfnSetTexture(dev, 0, oa.hResource));
        rect(0, 0, 64, 64, 0, 0xffffffff);
        const unsigned before = live;
        destroy(oa.hResource); // Still bound
        expect(live == before - 1, "opened surface not closed");

        // One back buffer without VSync: the driver draws elsewhere, and tells the kernel
        // driver which stream only copies the result.
        step = "fullscreen flips";
        HANDLE screen = create(D3DFMT_X8R8G8B8, 0, RT | FLAG(Primary), {surf(640, 480)});
        p = {};
        p.hSrcResource = screen;
        p.Flags.Flip = 1;
        p.FlipInterval = D3DDDI_FLIPINTERVAL_IMMEDIATE;
        for (unsigned i = 0; i < 4; ++i)
        {
            const unsigned old = pictures;
            target(screen);
            rect(0, 0, 64, 64, 0, 0xffffffff);
            OK(f.pfnPresent(dev, &p));
            expect(pictures == old + (tiles && !gen4 && i), "flip %u: %u streams copy the picture", i, pictures - old);
            expect(!i || !tiles || gen4 || picture_to == presented, "the picture goes to another surface");
        }
        const unsigned old = pictures;
        p.Flags.Value = 0;
        p.Flags.Blt = 1;
        rect(0, 0, 64, 64, 0, 0xffffffff);
        OK(f.pfnPresent(dev, &p));
        expect(pictures == old, "not a flip, but %u streams", pictures - old);
        target(rt);
        destroy(screen);

        // The program fills buffers while another thread of the runtime draws.
        step = "buffers of two threads";
        HANDLE dynamic = create((D3DFORMAT)100, 0, FLAG(VertexBuffer) | FLAG(Dynamic), {surf(256, 1)});
        void* seen[20];
        HANDLE cookie[20];
        unsigned got = 0;
        for (; got < 20; ++got)
        {
            D3DDDIARG_LOCKASYNC la = {};
            la.hResource = dynamic;
            la.Flags.Discard = 1;
            const HRESULT hr = f.pfnLockAsync(dev, &la);
            if (hr == (HRESULT)0x8876021cL) break; // Still drawing: no memory left until Rename
            OK(hr);
            if (FAILED(hr)) break;
            for (unsigned i = 0; i < got; ++i) expect(seen[i] != la.pSurfData, "two locks share their memory");
            seen[got] = la.pSurfData;
            cookie[got] = la.hCookie;
            memset(la.pSurfData, got + 1, 256);
            D3DDDIARG_UNLOCKASYNC ua = {};
            ua.hResource = dynamic;
            OK(f.pfnUnlockAsync(dev, &ua));
        }
        expect(got >= 8 && got < 20, "%u pending locks", got);
        for (unsigned i = 0; i < got; ++i)
        {
            const D3DDDIARG_RENAME rn = {dynamic, 0, cookie[i]};
            OK(f.pfnRename(dev, &rn));
            D3DDDIARG_LOCKASYNC la = {};
            la.hResource = dynamic;
            la.Flags.NoOverwrite = 1;
            OK(f.pfnLockAsync(dev, &la));
            expect(la.pSurfData == seen[got - 1], "adds to lock %u", i); // Not to what is drawn now
        }
        expect((pixel(dynamic, 5, 0) & 255) == got, "contents of the last lock"); // The runtime waits before it calls Lock
        D3DDDIARG_LOCKASYNC la = {};
        la.hResource = dynamic;
        la.Flags.Discard = 1;
        OK(f.pfnLockAsync(dev, &la)); // Rename gave the memory back
        destroy(dynamic);
    }

    step = "destroy bound resources";
    target(shared);
    destroy(shared);
    destroy(vb);
    destroy(ib);
    destroy(z);
    destroy(vol);
    clear(0); // Goes nowhere
    target(rt);
    clear(0xff010203);
    is(rt, 5, 5, 0x010203);
    HANDLE rest[] = {rt, sys, tex, sys_ib, rtt, plain, gen, cube_sys, cube, vol_sys, d_sys, d_vid, h_sys, h_vid};
    for (HANDLE r : rest) destroy(r);
    HANDLE decls[] = {screen_decl, model_decl, lit_decl, dir_decl};
    for (HANDLE d : decls) OK(f.pfnDeleteVertexShaderDecl(dev, d));
}

// A vertex shader that takes a while to compile, and differs with every call
static HANDLE new_shader()
{
    static DWORD length = 20;
    std::vector<DWORD> c = {
        0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,   // vs_2_0, dcl_position v0
        0x02000001, 0x800f0000, 0x90e40000,               // mov r0, v0
    };
    const DWORD mad[] = {0x04000004, 0x800f0000, 0x80e40000, 0xa0e40000, 0xa0e40001}; // mad r0, r0, c0, c1
    const DWORD end[] = {0x02000001, 0xc00f0000, 0x80e40000,                          // mov oPos, r0
                         0x02000001, 0xd00f0000, 0xa0e40001, 0x0000ffff};             // mov oD0, c1
    length = length < 120 ? length + 1 : 20;
    for (DWORD i = 0; i < length; ++i) c.insert(c.end(), mad, mad + 5);
    c.insert(c.end(), end, end + 7);
    D3DDDIARG_CREATEVERTEXSHADERFUNC a = {(UINT)(c.size() * sizeof(DWORD)), NULL};
    OK(f.pfnCreateVertexShaderFunc(dev, &a, (const UINT*)c.data()));
    return a.ShaderHandle;
}

struct Device { HANDLE Dev, Rt, Decl; D3DDDI_DEVICEFUNCS F; std::vector<HANDLE> Shaders; };

static void use(const Device& d) { dev = d.Dev; f = d.F; }

static void draw_with(HANDLE shader)
{
    static const Vertex v[4] = {{-1, 1, 0.5f, 1, 0, 0, 0}, {1, 1, 0.5f, 1, 0, 1, 0},
                                {-1, -1, 0.5f, 1, 0, 0, 1}, {1, -1, 0.5f, 1, 0, 1, 1}};
    OK(f.pfnSetVertexShaderFunc(dev, shader));
    um(v, sizeof(Vertex));
    draw(D3DPT_TRIANGLESTRIP, 2);
}

static void compiling(D3DDDI_ADAPTERFUNCS& af, D3DDDI_DEVICECALLBACKS& cb, bool leave)
{
    for (int round = 0; round < 12; ++round)
    {
        Device d[2];
        for (Device& i : d)
        {
            step = "create two devices";
            D3DDDIARG_CREATEDEVICE cd = {};
            cd.hDevice = (HANDLE)2;
            cd.Interface = 9;
            cd.Version = D3D_UMD_INTERFACE_VERSION;
            cd.pCallbacks = &cb;
            cd.pDeviceFuncs = &i.F;
            OK(af.pfnCreateDevice(adapter, &cd));
            i.Dev = cd.hDevice;
            use(i);
            i.Rt = create(D3DFMT_X8R8G8B8, 0, FLAG(RenderTarget), {surf(SIDE, SIDE)});
            i.Decl = decl({{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0}});
            target(i.Rt);
            fixed();
            OK(f.pfnSetVertexShaderDecl(dev, i.Decl));
        }
        step = "draw with new shaders";
        for (int n = 0; n < 6; ++n)
            for (Device& i : d)
            {
                use(i);
                i.Shaders.push_back(new_shader());
                draw_with(i.Shaders.back());
            }
        if (leave) return;

        step = "delete shaders";
        Sleep(round * 5); // Another moment every time
        for (Device& i : d)
        {
            use(i);
            OK(f.pfnSetVertexShaderFunc(dev, NULL));
            for (int n = 0; n < 6; n += 2)
            {
                OK(f.pfnDeleteVertexShaderFunc(dev, i.Shaders[n]));
                i.Shaders[n] = NULL;
            }
        }
        step = "draw while they are compiled";
        use(d[1]);
        for (int n = 0; n < 50; ++n)
            for (HANDLE s : d[1].Shaders) if (s) draw_with(s);
        step = "destroy devices";
        for (Device& i : d)
        {
            use(i);
            OK(f.pfnSetVertexShaderFunc(dev, NULL));
            for (HANDLE s : i.Shaders) if (s) OK(f.pfnDeleteVertexShaderFunc(dev, s));
            OK(f.pfnDeleteVertexShaderDecl(dev, i.Decl));
            destroy(i.Rt);
            OK(f.pfnDestroyDevice(dev));
        }
        expect(!live && !contexts, "%u allocations and %d contexts left", live, contexts);
    }
}

static LONG WINAPI crashed(EXCEPTION_POINTERS* e)
{
    char name[MAX_PATH] = "";
    HMODULE m = NULL;
#ifdef _WIN64
    void** frame = (void**)e->ContextRecord->Rbp; // Often used for something else, then only the first line is right
#else
    void** frame = (void**)e->ContextRecord->Ebp;
#endif
    void* at = e->ExceptionRecord->ExceptionAddress;
    printf("CRASH %08lx in \"%s\"\n", e->ExceptionRecord->ExceptionCode, step);
    for (int i = 0; i < 12 && at; ++i)
    {
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m);
        if (m) GetModuleFileNameA(m, name, sizeof(name));
        printf("  %s+%lx\n", m ? strrchr(name, '\\') + 1 : "?", (unsigned long)((BYTE*)at - (BYTE*)m));
        if (IsBadReadPtr(frame, 2 * sizeof(void*))) break;
        at = frame[1];
        frame = (void**)frame[0];
    }
    fflush(stdout);
    ExitProcess(3);
}

static DWORD WINAPI watchdog(void*)
{
    Sleep(45000);
    printf("TIMEOUT in \"%s\"\n", step);
    fflush(stdout);
    ExitProcess(4);
}

static LONG WINAPI vista_version(OSVERSIONINFOW* v)
{
    v->dwMajorVersion = 6;
    v->dwMinorVersion = 0;
    v->dwBuildNumber = 6002;
    v->dwPlatformId = VER_PLATFORM_WIN32_NT;
    return 0;
}

// Only in this process
static bool pretend_vista()
{
    BYTE* p = (BYTE*)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    BYTE code[12] = { 0x48, 0xB8 }; // mov rax, address; jmp rax
    size_t bytes = 12;
    void* to = (void*)vista_version;
    DWORD old;
    if (sizeof(void*) == 8) memcpy(code + 2, &to, sizeof(to)), code[10] = 0xFF, code[11] = 0xE0;
    else // mov eax, address; jmp eax
    {
        code[0] = 0xB8;
        memcpy(code + 1, &to, sizeof(to));
        code[5] = 0xFF;
        code[6] = 0xE0;
        bytes = 7;
    }
    if (!p || !VirtualProtect(p, bytes, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(p, code, bytes);
    FlushInstructionCache(GetCurrentProcess(), p, bytes);
    OSVERSIONINFOW v = {};
    v.dwOSVersionInfoSize = sizeof(v);
    return VirtualProtect(p, bytes, old, &old) && ((LONG (WINAPI*)(OSVERSIONINFOW*))(void*)p)(&v) == 0 && v.dwBuildNumber == 6002;
}

int main(int argc, char** argv)
{
    const bool vista = argc > 1 && !strcmp(argv[argc - 1], "vista");
    if (vista && !pretend_vista())
    {
        printf("cannot pretend to be Windows Vista\n");
        return 2;
    }
    pixels = argc > 1 && !strcmp(argv[1], "pixels");
    raw_caps = argc > 3 && !strcmp(argv[3], "caps");
    tiles = argc <= 3 || strcmp(argv[3], "linear");
    gen5 = argc > 3 && !strcmp(argv[3], "gen5");
    gen4 = gen5 || (argc > 3 && !strcmp(argv[3], "gen4"));
    threads = argc > 1 && !strcmp(argv[1], "threads");
    if (threads) SetEnvironmentVariableA("FRI915_SHADER_CACHE", "0");
    SetUnhandledExceptionFilter(crashed);
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    SetEnvironmentVariableA("FRI915_UMD", pixels ? "softpipe" : NULL);
    const char* path = argc > 2 ? argv[2] : sizeof(void*) == 8 ? "igfxumd64.dll" : "igfxumd32.dll";
    HMODULE dll = LoadLibraryA(path);
    PFND3DDDI_OPENADAPTER open = dll ? (PFND3DDDI_OPENADAPTER)(void*)GetProcAddress(dll, "OpenAdapter") : NULL;
    if (!open)
    {
        printf("cannot load the driver: %lu\n", GetLastError());
        return 2;
    }
    D3DDDI_ADAPTERCALLBACKS ac = {};
    ac.pfnQueryAdapterInfoCb = cbQuery;
    D3DDDI_ADAPTERFUNCS af = {};
    D3DDDIARG_OPENADAPTER oa = {};
    oa.hAdapter = (HANDLE)1;
    oa.Interface = 9;
    oa.Version = D3D_UMD_INTERFACE_VERSION;
    oa.pAdapterCallbacks = &ac;
    oa.pAdapterFuncs = &af;
    step = "open";
    OK(open(&oa));
    if (failures) return 1;
    expect(oa.DriverVersion == (vista ? 0x000C : 0x2003), "driver version %x", oa.DriverVersion);
    adapter = oa.hAdapter;
    adapter_functions = af;
    caps(af);

    D3DDDI_DEVICECALLBACKS cb = {};
    cb.pfnAllocateCb = cbAllocate;
    cb.pfnDeallocateCb = cbDeallocate;
    cb.pfnLockCb = cbLock;
    cb.pfnUnlockCb = cbUnlock;
    cb.pfnCreateContextCb = cbCreateContext;
    cb.pfnDestroyContextCb = cbDestroyContext;
    cb.pfnRenderCb = cbRender;
    cb.pfnPresentCb = (PFND3DDDI_PRESENTCB)cbPresent; // Only some versions of the header say const
    cb.pfnSetDisplayModeCb = (PFND3DDDI_SETDISPLAYMODECB)cbSetDisplayMode;
    if (threads)
    {
        const bool leave = argc > 3 && !strcmp(argv[3], "exit");
        compiling(af, cb, leave);
        if (leave)
        {
            printf("exit: %d checks, %d failures\n", checks, failures);
            return failures != 0;
        }
    }
    for (int round = 0; round < 2 && !threads; ++round)
    {
        presents = 0;
        step = "create device";
        D3DDDIARG_CREATEDEVICE cd = {};
        cd.hDevice = (HANDLE)2;
        cd.Interface = 9;
        cd.Version = D3D_UMD_INTERFACE_VERSION;
        cd.pCallbacks = &cb;
        cd.pDeviceFuncs = &f;
        memset(&f, 0xCC, sizeof(f));
        const HRESULT hr = af.pfnCreateDevice(adapter, &cd);
        // What is behind the table of this Windows belongs to somebody else.
        const size_t end = vista ? offsetof(D3DDDI_DEVICEFUNCS, pfnCreateVideoProcessor)
                                 : offsetof(D3DDDI_DEVICEFUNCS, pfnResolveSharedResource) + sizeof(void*);
        for (size_t i = end; i < sizeof(f); ++i)
            if (((BYTE*)&f)[i] != 0xCC)
            {
                expect(false, "byte %u of the function table is %02x", (unsigned)i, ((BYTE*)&f)[i]);
                break;
            }
        expect(SUCCEEDED(hr), "%08lx", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        dev = cd.hDevice;
        scenes();
        if (!pixels) video();
        step = "destroy device";
        OK(f.pfnDestroyDevice(dev));
        expect(!live && !contexts, "%u allocations and %d contexts left", live, contexts);
    }
    step = "close";
    OK(af.pfnCloseAdapter(adapter));
    expect(!refused, "%u of %u streams refused", refused, streams);
    if (!pixels) expect(streams > 0, "nothing was submitted");
    if (threads)
    {
        step = "unload";
        FreeLibrary(dll); // A thread that still compiles keeps it for a moment
        int wait = 0;
        while (GetModuleHandleA(path) && wait < 500) Sleep(10), ++wait;
        expect(wait < 500, "the driver is still loaded");
    }
    printf("%s: %d checks, %d failures, %u streams\n", pixels ? "pixels" : threads ? "threads" : "streams", checks, failures, streams);
    return failures != 0;
}
