// MS-PL. Lights of the fixed function pipeline: the driver against the software of the Direct3D 9 runtime.
// light-check             400 random scenes on the first adapter
// light-check <n> [first] n scenes
// Each scene is a wavy surface with up to eight lights of all kinds, a material and the states that
// belong to it. Drawn twice, once with vertices that the runtime has lit. The pixels must be the same
// but for rounding. Scenes change what a compiled shader may count on: the number and kind of lights,
// and materials with and without a shine.
// gcc -O2 -Wall -static light-check.c -o light-check.exe -ld3d9 -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { SIDE = 64, GRID = 17 };
static IDirect3DDevice9* dev;
static int checks, failures;
#define OK(call) do { const HRESULT hr_ = (call); ++checks; if (FAILED(hr_)) { ++failures; printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

struct vertex { float x, y, z, nx, ny, nz; D3DCOLOR diffuse, specular; };

static unsigned seed;
static unsigned pick(unsigned n) { seed = seed * 214013 + 2531011; return (seed >> 16 & 0x7fff) % n; }
static float number(float a, float b) { return a + (b - a) * pick(1001) / 1000.f; }
static D3DCOLORVALUE color(void)
{
    const D3DCOLORVALUE c = {number(0, 1), number(0, 1), number(0, 1), 1};
    return c;
}

static void state(D3DRENDERSTATETYPE s, DWORD v) { OK(IDirect3DDevice9_SetRenderState(dev, s, v)); }

static void scene(char* what, size_t size)
{
    static const char kinds[] = " psd";
    D3DMATERIAL9 m = {color(), color(), color(), {0, 0, 0, 1}, 0};
    int i, n = 0;
    // The numbers of the enabled lights have gaps.
    const unsigned lights = pick(9);
    m.Emissive.r = number(0, .2f);
    m.Power = pick(3) ? number(1, 60) : 0;
    OK(IDirect3DDevice9_SetMaterial(dev, &m));
    n += snprintf(what, size, "power %.1f lights ", m.Power);
    for (i = 0; i < 8; ++i)
    {
        D3DLIGHT9 l = {0};
        const int on = pick(8) < lights;
        l.Type = 1 + pick(3);
        l.Diffuse = color();
        l.Specular = color();
        l.Ambient = color();
        l.Ambient.r *= .2f;
        l.Position.x = number(-2, 2);
        l.Position.y = number(-2, 2);
        l.Position.z = number(-3, -.5f);
        l.Direction.x = number(-.7f, .7f);
        l.Direction.y = number(-.7f, .7f);
        l.Direction.z = 1;
        l.Range = pick(3) ? 100 : number(1, 4);
        l.Attenuation0 = number(.5f, 2);
        l.Attenuation1 = pick(2) ? number(0, 1) : 0;
        l.Attenuation2 = pick(2) ? number(0, .5f) : 0;
        l.Theta = number(.1f, .8f);
        l.Phi = l.Theta + number(.2f, 1);
        l.Falloff = pick(2) ? 1 : number(.5f, 3);
        OK(IDirect3DDevice9_SetLight(dev, i, &l));
        OK(IDirect3DDevice9_LightEnable(dev, i, on));
        if (on) n += snprintf(what + n, size - n, "%c", kinds[l.Type]);
    }
    const int specular = pick(3) > 0, viewer = pick(2), normalize = pick(2), vertex = pick(2), source = pick(3), shine = pick(3);
    state(D3DRS_SPECULARENABLE, specular);
    state(D3DRS_LOCALVIEWER, viewer);
    state(D3DRS_NORMALIZENORMALS, normalize);
    state(D3DRS_COLORVERTEX, vertex);
    state(D3DRS_DIFFUSEMATERIALSOURCE, source);
    state(D3DRS_SPECULARMATERIALSOURCE, shine);
    state(D3DRS_AMBIENTMATERIALSOURCE, pick(3));
    state(D3DRS_AMBIENT, D3DCOLOR_XRGB(pick(80), pick(80), pick(80)));
    snprintf(what + n, size - n, " specular %d viewer %d normalize %d color vertex %d sources %d %d", specular, viewer, normalize,
             vertex, source, shine);
}

int main(int argc, char** argv)
{
    static struct vertex v[GRID * GRID];
    static WORD index[(GRID - 1) * (GRID - 1) * 6];
    static D3DCOLOR result[2][SIDE * SIDE];
    const unsigned count = argc > 1 ? atoi(argv[1]) : 400, first = argc > 2 ? atoi(argv[2]) : 1;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferWidth = SIDE, .BackBufferHeight = SIDE};
    // One unit of the view is half the target. The surface is larger than that.
    const D3DMATRIX projection = {.m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, .1f, 0}, {0, 0, 0, 1}}};
    IDirect3DSurface9 *target, *copy;
    unsigned s, bad = 0, histogram[4] = {0};
    int x, y, i, way, worst = 0;
    HRESULT hr;
    const HWND window = CreateWindowA("static", "light-check", WS_POPUP, 0, 0, SIDE, SIDE, NULL, NULL, NULL, NULL);

    if (!d3d) return printf("no Direct3D 9\n"), 2;
    hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_MIXED_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return printf("CreateDevice %08lx\n", hr), 2;
    OK(IDirect3DDevice9_CreateRenderTarget(dev, SIDE, SIDE, D3DFMT_X8R8G8B8, 0, 0, FALSE, &target, NULL));
    OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    if (failures) return 2;
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR));
    state(D3DRS_ZENABLE, FALSE);
    state(D3DRS_CULLMODE, D3DCULL_NONE);
    state(D3DRS_LIGHTING, TRUE);
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    for (y = i = 0; y < GRID - 1; ++y)
        for (x = 0; x < GRID - 1; ++x, i += 6)
        {
            const WORD a = y * GRID + x;
            const WORD q[6] = {a, a + 1, a + GRID, a + GRID, a + 1, a + GRID + 1};
            CopyMemory(index + i, q, sizeof(q));
        }

    for (s = first; s < first + count; ++s)
    {
        D3DMATRIX world = {.m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 2, 1}}}, view = {.m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 1, 1}}};
        char what[200];
        int most = 0, at = 0;
        seed = s * 7919;
        pick(2);
        world._11 = world._22 = world._33 = pick(2) ? 1 : number(1, 1.5f);
        for (y = 0; y < GRID; ++y)
            for (x = 0; x < GRID; ++x)
            {
                struct vertex* p = &v[y * GRID + x];
                float l;
                p->x = (x * 2.f / (GRID - 1) - 1) * 1.1f;
                p->y = (y * 2.f / (GRID - 1) - 1) * 1.1f;
                p->z = .1f * sinf(p->x * 5) * cosf(p->y * 4);
                p->nx = .5f * cosf(p->x * 5) * cosf(p->y * 4);
                p->ny = -.4f * sinf(p->x * 5) * sinf(p->y * 4);
                p->nz = -1;
                l = 1 / sqrtf(p->nx * p->nx + p->ny * p->ny + 1);
                p->nx *= l;
                p->ny *= l;
                p->nz *= l;
                p->diffuse = D3DCOLOR_XRGB(pick(256), pick(256), pick(256));
                p->specular = D3DCOLOR_XRGB(pick(256), pick(256), pick(256));
            }
        OK(IDirect3DDevice9_SetTransform(dev, D3DTS_WORLD, &world));
        OK(IDirect3DDevice9_SetTransform(dev, D3DTS_VIEW, &view));
        OK(IDirect3DDevice9_SetTransform(dev, D3DTS_PROJECTION, &projection));
        scene(what, sizeof(what));
        for (way = 0; way < 2; ++way)
        {
            D3DLOCKED_RECT l;
            OK(IDirect3DDevice9_SetSoftwareVertexProcessing(dev, way));
            OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0));
            OK(IDirect3DDevice9_BeginScene(dev));
            OK(IDirect3DDevice9_DrawIndexedPrimitiveUP(dev, D3DPT_TRIANGLELIST, 0, GRID * GRID, ARRAYSIZE(index) / 3, index,
                                                       D3DFMT_INDEX16, v, sizeof(v[0])));
            OK(IDirect3DDevice9_EndScene(dev));
            OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy));
            hr = IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY);
            OK(hr);
            if (FAILED(hr)) return 2;
            for (y = 0; y < SIDE; ++y) CopyMemory(result[way] + y * SIDE, (const BYTE*)l.pBits + y * l.Pitch, SIDE * 4);
            IDirect3DSurface9_UnlockRect(copy);
        }
        for (i = 0; i < SIDE * SIDE; ++i)
            for (x = 0; x < 24; x += 8)
            {
                const int d = abs((int)(result[0][i] >> x & 255) - (int)(result[1][i] >> x & 255));
                if (d > most) most = d, at = i;
            }
        ++checks;
        ++histogram[most < 3 ? most : 3];
        if (most > worst) worst = most;
        if (most > 3)
        {
            ++failures;
            if (++bad <= 20)
                printf("FAIL scene %u: up to %d, at %d,%d %06lx instead of %06lx; %s\n", s, most, at % SIDE, at / SIDE,
                       result[0][at] & 0xffffff, result[1][at] & 0xffffff, what);
        }
    }
    printf("largest difference %d; scenes with 0, 1, 2 and more: %u %u %u %u\n", worst, histogram[0], histogram[1], histogram[2], histogram[3]);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
