// MS-PL. Vertices that the processor transforms, and dynamic buffers that are filled between the draws.
// For the first, the runtime collects its results in a large buffer and draws from it while it holds it. The
// driver has to notice every new vertex there without searching the whole buffer for each draw.
//
// Each round draws up to 200 patches into the cells of a grid, in random order, some of them in several
// passes that add up, from static, dynamic, and plain memory. Then the color of every cell is compared.
// soft-vertex-check            about a minute, for all kinds of devices
// soft-vertex-check <rounds> <seed>
// gcc -O2 -Wall -static soft-vertex-check.c -o soft-vertex-check.exe -ld3d9 -luser32
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CELL = 20, COLUMNS = 32, ROWS = 24, WIDTH = CELL * COLUMNS, HEIGHT = CELL * ROWS, CELLS = COLUMNS * ROWS };
enum { MOST = 24, MESHES = 6, ROOM = 512 * 1024 }; // Squares along the side of a patch, static patches, bytes of a dynamic buffer
struct vertex { float x, y, z; D3DCOLOR color; };
enum { FVF = D3DFVF_XYZ | D3DFVF_DIFFUSE };
struct mesh { UINT first, side, start; }; // Its vertices and indices in the static buffers

static IDirect3DDevice9* dev;
static IDirect3DSurface9 *target, *copy;
static IDirect3DVertexBuffer9 *fixed, *moving;
static IDirect3DIndexBuffer9* indices;
static IDirect3DVertexShader9* shader;
static IDirect3DQuery9* fence;
static struct mesh meshes[MESHES];
static WORD all_indices[MESHES * MOST * MOST * 6];
static int checks, failures;
static unsigned seed = 1;
#define OK(call) do { const HRESULT hr_ = (call); ++checks; if (FAILED(hr_)) { if (++failures < 20) printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

static unsigned some(unsigned n) { seed = seed * 1664525 + 1013904223; return (seed >> 8) % n; }
static UINT corners(UINT side) { return (side + 1) * (side + 1); }

// A square of the size of a cell around the middle of the picture, or at its place in a cell
static void fill(struct vertex* v, UINT side, int cell, D3DCOLOR color)
{
    const float left = cell < 0 ? 0 : cell % COLUMNS * 2.f / COLUMNS - 1, top = cell < 0 ? 0 : 1 - cell / COLUMNS * 2.f / ROWS;
    UINT x, y;
    for (y = 0; y <= side; ++y)
        for (x = 0; x <= side; ++x, ++v)
        {
            v->x = left + x * 2.f / COLUMNS / side;
            v->y = top - y * 2.f / ROWS / side;
            v->z = .5f;
            v->color = color;
        }
}

static int create(DWORD flags)
{
    const DWORD usage = flags & D3DCREATE_HARDWARE_VERTEXPROCESSING ? 0 : D3DUSAGE_SOFTWAREPROCESSING;
    // vs_1_1, dcl_position v0, dcl_color v1, add oPos, v0, c0, mov oD0, v1
    static const DWORD code[] = {0xfffe0101, 0x1f, 0x80000000, 0x900f0000, 0x1f, 0x8000000a, 0x900f0001,
                                 2, 0xc00f0000, 0x90e40000, 0xa0e40000, 1, 0xd00f0000, 0x90e40001, 0xffff};
    struct vertex* v = NULL;
    WORD* to = NULL;
    UINT m, x, y, n = 0, k = 0;
    OK(IDirect3DDevice9_CreateRenderTarget(dev, WIDTH, HEIGHT, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
    OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, WIDTH, HEIGHT, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    OK(IDirect3DDevice9_CreateVertexBuffer(dev, MESHES * (MOST + 1) * (MOST + 1) * sizeof(*v), usage | D3DUSAGE_WRITEONLY, FVF, D3DPOOL_MANAGED, &fixed, NULL));
    OK(IDirect3DDevice9_CreateVertexBuffer(dev, ROOM, usage | D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, FVF, D3DPOOL_DEFAULT, &moving, NULL));
    OK(IDirect3DDevice9_CreateIndexBuffer(dev, sizeof(all_indices), usage | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indices, NULL));
    OK(IDirect3DDevice9_CreateVertexShader(dev, code, &shader));
    OK(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &fence));
    if (!target || !copy || !fixed || !moving || !indices || !shader || !fence) return 0;
    OK(IDirect3DVertexBuffer9_Lock(fixed, 0, 0, (void**)&v, 0));
    for (m = 0; v && m < MESHES; ++m)
    {
        const UINT side = m ? 1 + some(MOST) : MOST;
        meshes[m] = (struct mesh){n, side, k};
        fill(v + n, side, -1, 0xffffffff);
        for (y = 0; y < side; ++y)
            for (x = 0; x < side; ++x, k += 6)
            {
                const WORD a = (WORD)(y * (side + 1) + x), b = (WORD)(a + side + 1);
                const WORD two[6] = {a, (WORD)(a + 1), b, b, (WORD)(a + 1), (WORD)(b + 1)};
                memcpy(all_indices + k, two, sizeof(two));
            }
        n += corners(side);
    }
    OK(IDirect3DVertexBuffer9_Unlock(fixed));
    OK(IDirect3DIndexBuffer9_Lock(indices, 0, 0, (void**)&to, 0));
    if (to) memcpy(to, all_indices, sizeof(all_indices));
    OK(IDirect3DIndexBuffer9_Unlock(indices));
    return 1;
}

// Waits with a query, so the program knows that it may use the dynamic buffer from the start again.
static void wait_for_gpu(void)
{
    const DWORD begin = GetTickCount();
    OK(IDirect3DQuery9_Issue(fence, D3DISSUE_END));
    while (IDirect3DQuery9_GetData(fence, NULL, 0, D3DGETDATA_FLUSH) == S_FALSE && GetTickCount() - begin < 2000) Sleep(0);
}

static void round_of_patches(int mixed, UINT* position, int number)
{
    static const D3DMATRIX one = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    static struct vertex own[(MOST + 1) * (MOST + 1)];
    D3DCOLOR expected[CELLS] = {0};
    D3DLOCKED_RECT l = {0};
    const int draws = 20 + some(180);
    int i, bad = 0;
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0));
    OK(IDirect3DDevice9_SetTransform(dev, D3DTS_VIEW, &one));
    OK(IDirect3DDevice9_SetTransform(dev, D3DTS_PROJECTION, &one));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_ONE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_ONE));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_TFACTOR));
    OK(IDirect3DDevice9_SetFVF(dev, FVF));
    OK(IDirect3DDevice9_BeginScene(dev));
    for (i = 0; i < draws; ++i)
    {
        const struct mesh* m = &meshes[some(MESHES)];
        const int cell = some(CELLS), how = some(5), passes = some(3) ? 1 : 1 + some(3), uses_shader = some(2);
        const D3DCOLOR color = 0xff000000 | some(64) << 16 | some(64) << 8 | some(64);
        const UINT count = corners(m->side), bytes = count * sizeof(struct vertex), triangles = m->side * m->side * 2;
        const int stays = how < 2; // The vertices themselves, or already moved to the cell and colored
        const float place[4] = {stays ? cell % COLUMNS * 2.f / COLUMNS - 1 : 0, stays ? 1 - cell / COLUMNS * 2.f / ROWS : 0, 0, 0};
        UINT first = m->first;
        int pass;
        if (mixed)
        {
            OK(IDirect3DDevice9_SetSoftwareVertexProcessing(dev, some(2)));
            // Windows 7 transforms the vertices with constants of zero if the shader stays set across two switches.
            OK(IDirect3DDevice9_SetVertexShader(dev, NULL));
        }
        if (how == 2 || how == 3)
        {
            struct vertex* v = NULL;
            DWORD flags = D3DLOCK_NOOVERWRITE;
            UINT at;
            if (!some(40)) wait_for_gpu(), *position = 0;
            if (*position + bytes > ROOM) *position = 0, flags = D3DLOCK_DISCARD;
            at = *position;
            if (how == 2) OK(IDirect3DVertexBuffer9_Lock(moving, at, bytes, (void**)&v, flags));
            else // The whole buffer, without saying where the new vertices go
            {
                OK(IDirect3DVertexBuffer9_Lock(moving, 0, 0, (void**)&v, flags));
                if (v) v += at / sizeof(*v);
            }
            if (v) fill(v, m->side, cell, color);
            OK(IDirect3DVertexBuffer9_Unlock(moving));
            first = at / sizeof(*v);
            *position += bytes;
        }
        else if (how == 4) fill(own, m->side, cell, color);
        if (uses_shader)
        {
            OK(IDirect3DDevice9_SetVertexShader(dev, shader));
            OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, place, 1));
        }
        else
        {
            D3DMATRIX world = one;
            world._41 = place[0], world._42 = place[1];
            OK(IDirect3DDevice9_SetVertexShader(dev, NULL));
            OK(IDirect3DDevice9_SetTransform(dev, D3DTS_WORLD, &world));
        }
        OK(IDirect3DDevice9_SetFVF(dev, FVF));
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_TEXTUREFACTOR, stays ? color : 0xffffffff));
        OK(IDirect3DDevice9_SetIndices(dev, indices));
        for (pass = 0; pass < passes; ++pass)
        {
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, pass > 0));
            if (how == 4) // This one also takes the vertex buffer and the indices away.
                OK(IDirect3DDevice9_DrawIndexedPrimitiveUP(dev, D3DPT_TRIANGLELIST, 0, count, triangles, all_indices + m->start, D3DFMT_INDEX16, own, sizeof(*own)));
            else
            {
                OK(IDirect3DDevice9_SetStreamSource(dev, 0, stays ? fixed : moving, 0, sizeof(struct vertex)));
                OK(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, first, 0, count, m->start, triangles));
            }
        }
        expected[cell] = (color & 0xffffff) * passes;
    }
    OK(IDirect3DDevice9_EndScene(dev));
    OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy));
    OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
    for (i = 0; l.pBits && i < CELLS; ++i)
    {
        int x, y, wrong = 0;
        DWORD seen = 0;
        for (y = 1; y < CELL - 1; ++y)
            for (x = 1; x < CELL - 1; ++x)
            {
                const DWORD p = ((const DWORD*)((const BYTE*)l.pBits + (i / COLUMNS * CELL + y) * l.Pitch))[i % COLUMNS * CELL + x] & 0xffffff;
                if (p != expected[i]) ++wrong, seen = p;
            }
        ++checks;
        if (!wrong) continue;
        ++failures;
        if (++bad <= 2) printf("FAIL round %d cell %d: %d pixels, %06lx instead of %06lx\n", number, i, wrong, seen, expected[i]);
    }
    IDirect3DSurface9_UnlockRect(copy);
}

// Like CPU Test 2 of 3DMark03: many patches, each of them drawn again for several lights
static void speed(const char* name)
{
    LARGE_INTEGER f, a, b;
    int frame, pass, i;
    const float place[4] = {0};
    OK(IDirect3DDevice9_SetVertexShader(dev, shader));
    OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, place, 1));
    OK(IDirect3DDevice9_SetFVF(dev, FVF));
    OK(IDirect3DDevice9_SetStreamSource(dev, 0, fixed, 0, sizeof(struct vertex)));
    OK(IDirect3DDevice9_SetIndices(dev, indices));
    wait_for_gpu();
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&a);
    for (frame = 0; frame < 20; ++frame)
    {
        OK(IDirect3DDevice9_BeginScene(dev));
        for (pass = 0; pass < 3; ++pass)
        {
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, pass > 0));
            for (i = 0; i < 100; ++i)
                OK(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, meshes[0].first, 0, corners(MOST), meshes[0].start, MOST * MOST * 2));
        }
        OK(IDirect3DDevice9_EndScene(dev));
        wait_for_gpu();
    }
    QueryPerformanceCounter(&b);
    printf("speed %-9s %7.1f pictures/s\n", name, 20. * f.QuadPart / (b.QuadPart - a.QuadPart));
}

int main(int argc, char** argv)
{
    static const struct { const char* name; DWORD flags; } kinds[] = {
        {"processor", D3DCREATE_SOFTWARE_VERTEXPROCESSING}, {"mixed", D3DCREATE_MIXED_VERTEXPROCESSING}, {"chip", D3DCREATE_HARDWARE_VERTEXPROCESSING}};
    const int rounds = argc > 1 ? atoi(argv[1]) : 150;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    HWND window = CreateWindowA("STATIC", "soft-vertex-check", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    unsigned k;
    int i;
    if (argc > 2) seed = strtoul(argv[2], NULL, 0);
    for (k = 0; d3d && k < 3; ++k)
    {
        D3DPRESENT_PARAMETERS p = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = 64, .BackBufferHeight = 64};
        const HRESULT hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, kinds[k].flags, &p, &dev);
        UINT position = 0;
        const int before = failures;
        if (FAILED(hr) && kinds[k].flags != D3DCREATE_SOFTWARE_VERTEXPROCESSING) { printf("%s: not supported\n", kinds[k].name); continue; }
        OK(hr);
        if (FAILED(hr)) break;
        if (create(kinds[k].flags))
        {
            for (i = 0; i < rounds; ++i) round_of_patches(k == 1, &position, i);
            printf("%s: %d failures\n", kinds[k].name, failures - before);
            if (k == 1) OK(IDirect3DDevice9_SetSoftwareVertexProcessing(dev, TRUE));
            speed(kinds[k].name);
        }
        if (fence) IDirect3DQuery9_Release(fence);
        if (shader) IDirect3DVertexShader9_Release(shader);
        if (indices) IDirect3DIndexBuffer9_Release(indices);
        if (moving) IDirect3DVertexBuffer9_Release(moving);
        if (fixed) IDirect3DVertexBuffer9_Release(fixed);
        if (copy) IDirect3DSurface9_Release(copy);
        if (target) IDirect3DSurface9_Release(target);
        IDirect3DDevice9_Release(dev);
    }
    if (!d3d) ++failures, puts("FAIL no Direct3D 9");
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
