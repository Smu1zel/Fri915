// MS-PL. What the render test of GPU-Z does: it fills a dynamic texture as if its rows were packed, and
// draws point sprites with fog, a size from the vertex and a texture that is much larger than the points.
// The pixel shader of its background reads texture coordinates that the vertices do not have.
// gpuz-check            run on the first adapter
// gpuz-check <n>        run on adapter n
// gcc -O2 -Wall -static gpuz-check.c -o gpuz-check.exe -ld3d9 -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 317, HEIGHT = 458, SPOT = 1024 };
static IDirect3DDevice9* dev;
static IDirect3DTexture9* target;
static IDirect3DSurface9 *surface, *copy;
static int checks, failures;
#define OK(call) do { const HRESULT hr_ = (call); ++checks; if (FAILED(hr_)) { ++failures; printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

// Programs that ignore the pitch get away with it on other drivers if the rows are a power of two.
static void rows(void)
{
    static const struct { const char* name; D3DFORMAT format; UINT bytes; } formats[] = {
        {"A8R8G8B8", D3DFMT_A8R8G8B8, 4}, {"R5G6B5", D3DFMT_R5G6B5, 2}, {"L8", D3DFMT_L8, 1}};
    unsigned f, mips;
    UINT side;
    for (f = 0; f < 3; ++f)
        for (side = 64; side <= 2048; side *= 2)
            for (mips = 0; mips < 2; ++mips)
            {
                IDirect3DTexture9* t = NULL;
                D3DLOCKED_RECT l = {0};
                OK(IDirect3DDevice9_CreateTexture(dev, side, side, mips ? 0 : 1, D3DUSAGE_DYNAMIC, formats[f].format, D3DPOOL_DEFAULT, &t, NULL));
                if (!t) continue;
                OK(IDirect3DTexture9_LockRect(t, 0, &l, NULL, 0));
                ++checks;
                if (l.Pitch != (INT)(side * formats[f].bytes))
                    ++failures, printf("FAIL %s %u%s: rows are %d bytes apart\n", formats[f].name, side, mips ? " with mipmaps" : "", l.Pitch);
                IDirect3DTexture9_UnlockRect(t, 0);
                IDirect3DTexture9_Release(t);
            }
}

struct point { float x, y, z, size; D3DCOLOR color; };
enum { FOG = 1, SCALE = 2, DEPTH = 4, TEXTURE = 8, SPRITE = 16, BUFFER = 32, MANY = 64, ALL = 128 };

static DWORD bits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// One large point in the middle. Its texture is white in the center and black at the edges.
static void points(IDirect3DTexture9* spot, IDirect3DVertexBuffer9* vb)
{
    static const D3DMATRIX identity = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    static const D3DMATRIX view = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 50, 1}}};
    static const D3DMATRIX projection = {{{2.64468f, 0, 0, 0, 0, 1.83049f, 0, 0, 0, 0, 1.001f, 1, 0, 0, -1.001f, 0}}};
    int mode;
    OK(IDirect3DDevice9_SetTransform(dev, D3DTS_WORLD, &identity));
    OK(IDirect3DDevice9_SetTransform(dev, D3DTS_VIEW, &view));
    OK(IDirect3DDevice9_SetTransform(dev, D3DTS_PROJECTION, &projection));
    OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZ | D3DFVF_PSIZE | D3DFVF_DIFFUSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGTABLEMODE, D3DFOG_LINEAR));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGEND, bits(200)));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSCALE_A, bits(1)));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSCALE_B, bits(0)));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSCALE_C, bits(1)));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSIZE_MAX, bits(256)));
    OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR));
    OK(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE));
    for (mode = 0; mode < ALL; ++mode)
    {
        const struct point v = {0, 0, 0, mode & SCALE ? 10.f : 80.f, 0xff4080ff};
        D3DLOCKED_RECT l = {0};
        DWORD center, edge, outside;
        int bright = 0, x, y, ok;
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, !!(mode & FOG)));
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSCALEENABLE, !!(mode & SCALE)));
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, !!(mode & DEPTH)));
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSPRITEENABLE, !!(mode & SPRITE)));
        OK(IDirect3DDevice9_SetTexture(dev, 0, mode & TEXTURE ? (IDirect3DBaseTexture9*)spot : NULL));
        OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0));
        OK(IDirect3DDevice9_BeginScene(dev));
        if (mode & BUFFER)
        {
            const UINT count = mode & MANY ? 4468 : 1;
            struct point* p = NULL;
            UINT i;
            OK(IDirect3DVertexBuffer9_Lock(vb, 0, 0, (void**)&p, D3DLOCK_DISCARD));
            for (i = 0; p && i < count; ++i) p[i] = v;
            OK(IDirect3DVertexBuffer9_Unlock(vb));
            OK(IDirect3DDevice9_SetStreamSource(dev, 0, vb, 0, sizeof(v)));
            OK(IDirect3DDevice9_DrawPrimitive(dev, D3DPT_POINTLIST, 0, count));
        }
        else OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_POINTLIST, 1, &v, sizeof(v)));
        OK(IDirect3DDevice9_EndScene(dev));
        OK(IDirect3DDevice9_GetRenderTargetData(dev, surface, copy));
        OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
        if (!l.pBits) continue;
#define AT(X, Y) (((const DWORD*)((const BYTE*)l.pBits + (Y) * l.Pitch))[X] & 0xffffff)
        for (y = 0; y < HEIGHT; ++y) for (x = 0; x < WIDTH; ++x) bright += (AT(x, y) & 0xff) > 64;
        center = AT(WIDTH / 2, HEIGHT / 2);
        edge = AT(WIDTH / 2, HEIGHT / 2 - 25);
        outside = AT(WIDTH / 2, HEIGHT / 2 - 70);
        IDirect3DSurface9_UnlockRect(copy);
        // Without sprites a point has one texture coordinate, so the texture proves nothing there.
        if ((mode & TEXTURE) && !(mode & SPRITE)) continue;
        ++checks;
        ok = (center & 0xff) > 128 && (center >> 16) > 24 && (center & 0xff) > (center >> 16) && !outside && bright > 1000 &&
             (!(mode & TEXTURE) || (edge & 0xff) < (center & 0xff));
        if (ok) continue;
        ++failures;
        printf("FAIL%s%s%s%s%s%s%s: center %06lx, 25 above %06lx, 70 above %06lx, %d bright pixels\n", mode & FOG ? " fog" : "",
               mode & SCALE ? " scale" : "", mode & DEPTH ? " depth" : "", mode & TEXTURE ? " texture" : "",
               mode & SPRITE ? " sprite" : "", mode & BUFFER ? " buffer" : "", mode & MANY ? " many" : "", center, edge, outside, bright);
    }
}

// Programs expect zero from texture coordinates that are missing in the vertices. The shader adds
// them to a constant, so the constant alone has to arrive.
static void missing(void)
{
    static const float color[4] = {0.25f, 0.5f, 0.75f, 1};
    unsigned set, transformed;
    for (set = 1; set < 8; ++set)
    {
        const DWORD code[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb00f0000 | set, // dcl t<set>
                              0x03000002, 0x800f0000, 0xb0e40000 | set, 0xa0e40000, // add r0, t<set>, c0
                              0x02000001, 0x800f0800, 0x80e40000, 0xffff};          // mov oC0, r0
        IDirect3DPixelShader9* ps = NULL;
        OK(IDirect3DDevice9_CreatePixelShader(dev, code, &ps));
        for (transformed = 0; transformed < 2; ++transformed)
        {
            const float r = transformed ? WIDTH : 1, b = transformed ? HEIGHT : 1, l0 = transformed ? 0 : -1;
            const float quad[4][6] = {{l0, l0, 0, 1, 5, 6}, {r, l0, 0, 1, 7, 8}, {l0, b, 0, 1, 9, 10}, {r, b, 0, 1, 11, 12}};
            const float flat[4][5] = {{l0, l0, 0, 5, 6}, {r, l0, 0, 7, 8}, {l0, b, 0, 9, 10}, {r, b, 0, 11, 12}};
            static const D3DMATRIX identity = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
            D3DLOCKED_RECT l = {0};
            DWORD got = 0;
            OK(IDirect3DDevice9_SetTransform(dev, D3DTS_WORLD, &identity));
            OK(IDirect3DDevice9_SetTransform(dev, D3DTS_VIEW, &identity));
            OK(IDirect3DDevice9_SetTransform(dev, D3DTS_PROJECTION, &identity));
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE));
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, FALSE));
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE));
            OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE));
            OK(IDirect3DDevice9_SetPixelShader(dev, ps));
            OK(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, color, 1));
            OK(IDirect3DDevice9_SetFVF(dev, (transformed ? D3DFVF_XYZRHW : D3DFVF_XYZ) | D3DFVF_TEX1));
            OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0));
            OK(IDirect3DDevice9_BeginScene(dev));
            OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, transformed ? (const void*)quad : flat, transformed ? sizeof(quad[0]) : sizeof(flat[0])));
            OK(IDirect3DDevice9_EndScene(dev));
            OK(IDirect3DDevice9_GetRenderTargetData(dev, surface, copy));
            OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
            if (l.pBits) got = ((const DWORD*)((const BYTE*)l.pBits + HEIGHT / 3 * l.Pitch))[WIDTH / 3] & 0xffffff;
            IDirect3DSurface9_UnlockRect(copy);
            ++checks;
            if (abs((int)(got >> 16) - 64) > 1 || abs((int)(got >> 8 & 255) - 128) > 1 || abs((int)(got & 255) - 191) > 1)
                ++failures, printf("FAIL missing t%u%s: %06lx instead of 4080bf\n", set, transformed ? " with transformed vertices" : "", got);
        }
        IDirect3DDevice9_SetPixelShader(dev, NULL);
        if (ps) IDirect3DPixelShader9_Release(ps);
    }
}

// The size of a point can come from the vertex shader or, if that does not write one, from a render state. 3DMark06
// draws its waterfalls this way.
static void shaderPoints(void)
{
    static const float color[4] = {0.25f, 0.5f, 0.75f, 1};
    static const DWORD paint3[] = {0xffff0300, 0x02000001, 0x800f0800, 0xa0e40000, 0xffff}; // mov oC0, c0
    static const DWORD paint2[] = {0xffff0200, 0x02000001, 0x800f0800, 0xa0e40000, 0xffff};
    static const unsigned sizes[] = {1, 3, 16, 40, 100, 200};
    static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
    static const float place[3] = {0, 0, 0.5f};
    IDirect3DVertexDeclaration9* declaration = NULL;
    unsigned model, writes, i;
    D3DCAPS9 caps;
    OK(IDirect3DDevice9_CreateVertexDeclaration(dev, elements, &declaration));
    OK(IDirect3DDevice9_SetVertexDeclaration(dev, declaration));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSIZE_MIN, bits(0)));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSIZE_MAX, bits(256)));
    OK(IDirect3DDevice9_GetDeviceCaps(dev, &caps));
    // Gen 3 only has shader model 2.
    for (model = 1; model <= (caps.VertexShaderVersion >= D3DVS_VERSION(3, 0) ? 3u : 2u); ++model)
        for (writes = 0; writes < 2; ++writes)
        {
            const DWORD two = model > 1 ? 0x02000000 : 0;
            const DWORD old[] = {model == 1 ? 0xfffe0101 : 0xfffe0200, two | 0x1f, 0x80000000, 0x900f0000, // dcl_position v0
                                 two | 0x01, 0xc00f0000, 0x90e40000,                   // mov oPos, v0
                                 writes ? two | 0x01 : 0xffff, 0xc00f0002, 0xa0000000, // mov oPts, c0.x
                                 0xffff};
            const DWORD recent[] = {0xfffe0300, 0x0200001f, 0x80000000, 0x900f0000,      // dcl_position v0
                                    0x0200001f, 0x80000000, 0xe00f0000,                  // dcl_position o0
                                    0x0200001f, 0x80000004, 0xe00f0001,                  // dcl_psize o1
                                    0x02000001, 0xe00f0000, 0x90e40000,                  // mov o0, v0
                                    0x02000001, 0xe00f0001, 0xa0000000, 0xffff};         // mov o1, c0.x
            const DWORD recentWithout[] = {0xfffe0300, 0x0200001f, 0x80000000, 0x900f0000, 0x0200001f, 0x80000000, 0xe00f0000,
                                           0x02000001, 0xe00f0000, 0x90e40000, 0xffff};
            IDirect3DVertexShader9* vs = NULL;
            IDirect3DPixelShader9* ps = NULL;
            OK(IDirect3DDevice9_CreateVertexShader(dev, model < 3 ? old : writes ? recent : recentWithout, &vs));
            OK(IDirect3DDevice9_CreatePixelShader(dev, model < 3 ? paint2 : paint3, &ps));
            OK(IDirect3DDevice9_SetVertexShader(dev, vs));
            OK(IDirect3DDevice9_SetPixelShader(dev, ps));
            OK(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, color, 1));
            for (i = 0; i < 2 * ARRAYSIZE(sizes); ++i)
            {
                const unsigned size = sizes[i / 2];
                const float wanted[4] = {(float)size, 0, 0, 0};
                D3DLOCKED_RECT l = {0};
                unsigned found = 0, x, y;
                OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, wanted, 1));
                // What the shader writes takes precedence over the state, so the state says something else then.
                OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSIZE, bits(writes ? 7 : (float)size)));
                OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSPRITEENABLE, i & 1));
                OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0));
                OK(IDirect3DDevice9_BeginScene(dev));
                OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_POINTLIST, 1, place, sizeof(place)));
                OK(IDirect3DDevice9_EndScene(dev));
                OK(IDirect3DDevice9_GetRenderTargetData(dev, surface, copy));
                OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
                if (!l.pBits) continue;
                for (y = 0; y < HEIGHT; ++y) for (x = 0; x < WIDTH; ++x) found += (AT(x, y) & 0xff) > 64;
                IDirect3DSurface9_UnlockRect(copy);
                ++checks;
                if (found == size * size) continue;
                ++failures;
                printf("FAIL shader model %u, size %u from %s%s: %u pixels, not %u\n", model, size, writes ? "the shader" : "the state",
                       i & 1 ? ", sprite" : "", found, size * size);
            }
            IDirect3DDevice9_SetVertexShader(dev, NULL);
            IDirect3DDevice9_SetPixelShader(dev, NULL);
            if (vs) IDirect3DVertexShader9_Release(vs);
            if (ps) IDirect3DPixelShader9_Release(ps);
        }
    if (declaration) IDirect3DVertexDeclaration9_Release(declaration);
}

int main(int argc, char** argv)
{
    const UINT adapter = argc > 1 ? atoi(argv[1]) : 0;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferWidth = WIDTH, .BackBufferHeight = HEIGHT};
    D3DADAPTER_IDENTIFIER9 id;
    IDirect3DTexture9* spot = NULL;
    IDirect3DVertexBuffer9* vb = NULL;
    IDirect3DSurface9* depth = NULL;
    D3DLOCKED_RECT l = {0};
    int x, y, before;
    HRESULT hr;
    const HWND window = CreateWindowA("static", "gpuz-check", WS_POPUP, 0, 0, WIDTH, HEIGHT, NULL, NULL, NULL, NULL);
    if (!d3d) return printf("no Direct3D 9\n"), 2;
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, adapter, 0, &id))) printf("%s, %s\n", id.Description, id.Driver);
    hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return printf("CreateDevice %08lx\n", hr), 2;
    OK(IDirect3DDevice9_CreateTexture(dev, WIDTH, HEIGHT, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &target, NULL));
    OK(IDirect3DDevice9_CreateDepthStencilSurface(dev, WIDTH, HEIGHT, D3DFMT_D24S8, 0, 0, TRUE, &depth, NULL));
    OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, WIDTH, HEIGHT, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    OK(IDirect3DDevice9_CreateVertexBuffer(dev, 5242880, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY | D3DUSAGE_POINTS, 0, D3DPOOL_DEFAULT, &vb, NULL));
    // Only the largest level gets contents, like in GPU-Z.
    OK(IDirect3DDevice9_CreateTexture(dev, SPOT, SPOT, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &spot, NULL));
    if (failures) return 2;
    OK(IDirect3DTexture9_GetSurfaceLevel(target, 0, &surface));
    OK(IDirect3DTexture9_LockRect(spot, 0, &l, NULL, 0));
    for (y = 0; y < SPOT; ++y)
        for (x = 0; x < SPOT; ++x)
        {
            const float dx = (x - SPOT / 2) / (SPOT / 2.f), dy = (y - SPOT / 2) / (SPOT / 2.f), d = 1 - dx * dx - dy * dy;
            ((DWORD*)((BYTE*)l.pBits + y * l.Pitch))[x] = d > 0 ? 0xff000000 | (DWORD)(d * 255) * 0x10101 : 0;
        }
    OK(IDirect3DTexture9_UnlockRect(spot, 0));
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, surface));
    OK(IDirect3DDevice9_SetDepthStencilSurface(dev, depth));
    rows();
    printf("rows: %d failures\n", failures);
    before = failures;
    points(spot, vb);
    printf("points: %d failures\n", failures - before);
    before = failures;
    shaderPoints();
    printf("points of shaders: %d failures\n", failures - before);
    before = failures;
    missing();
    printf("missing inputs: %d failures\n", failures - before);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
