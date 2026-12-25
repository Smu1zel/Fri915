// MS-PL. Texture updates while the GPU still draws with the old contents.
// texture-check         both parts
// texture-check pixels  random updates between draws: each draw must show the texture of its moment
// texture-check time    how long an update waits when the GPU is two frames behind
// gcc -O2 -Wall -static texture-check.c -o texture-check.exe -ld3d9 -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 64, CELLS = 8, TARGET = SIDE * CELLS, WIDTH = 1024, HEIGHT = 768 };

static IDirect3DDevice9* dev;
static int checks, failures;
static unsigned seed = 1;

static unsigned rnd(unsigned n) { seed = seed * 1103515245 + 12345; return (seed >> 16) % n; }

static void expect(int ok, const char* format, ...)
{
    va_list a;
    ++checks;
    if (ok || ++failures > 20) return;
    va_start(a, format);
    printf("FAIL ");
    vprintf(format, a);
    printf("\n");
    va_end(a);
}
#define OK(call) do { const HRESULT hr_ = (call); expect(SUCCEEDED(hr_), "line %d: %08lx", __LINE__, hr_); } while (0)

static double now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return t.QuadPart * 1e3 / f.QuadPart;
}

// How a program changes a texture. Discard locks give new contents for the whole level.
enum way { MANAGED, UPDATE_TEXTURE, UPDATE_SURFACE, DISCARD, LOCK, WAYS };
static const char* const way_names[WAYS] = {"managed", "UpdateTexture", "UpdateSurface", "discard", "lock"};
enum shape { FLAT, CUBE, VOLUME, SHAPES };
static const char* const shape_names[SHAPES] = {"2D", "cube", "volume"};
static const struct { const char* name; D3DFORMAT format; int block, bytes; } formats[] = {
    {"A8R8G8B8", D3DFMT_A8R8G8B8, 1, 4}, {"R5G6B5", D3DFMT_R5G6B5, 1, 2}, {"L8", D3DFMT_L8, 1, 1},
    {"DXT1", D3DFMT_DXT1, 4, 8}, {"DXT5", D3DFMT_DXT5, 4, 16}};
enum { FORMATS = sizeof(formats) / sizeof(formats[0]) };

typedef union {
    IDirect3DBaseTexture9* base;
    IDirect3DTexture9* flat;
    IDirect3DCubeTexture9* cube;
    IDirect3DVolumeTexture9* volume;
} TEXTURE;

static TEXTURE create(enum shape shape, UINT side, UINT mips, DWORD usage, D3DFORMAT format, D3DPOOL pool)
{
    TEXTURE t = {NULL};
    HRESULT hr;
    if (shape == FLAT) hr = IDirect3DDevice9_CreateTexture(dev, side, side, mips, usage, format, pool, &t.flat, NULL);
    else if (shape == CUBE) hr = IDirect3DDevice9_CreateCubeTexture(dev, side, mips, usage, format, pool, &t.cube, NULL);
    else hr = IDirect3DDevice9_CreateVolumeTexture(dev, side, side, 4, mips, usage, format, pool, &t.volume, NULL);
    if (FAILED(hr)) t.base = NULL;
    return t;
}

// One 5-6-5 color, stored exactly in every format. L8 keeps the green bits.
static void block(BYTE* out, D3DFORMAT format, WORD c)
{
    const DWORD r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    if (format == D3DFMT_A8R8G8B8)
        *(DWORD*)out = 0xff000000 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    else if (format == D3DFMT_R5G6B5) *(WORD*)out = c;
    else if (format == D3DFMT_L8) *out = (BYTE)(g << 2 | g >> 4);
    else
    {
        if (format == D3DFMT_DXT5)
        {
            memset(out, 0, 8);
            out[0] = out[1] = 255;
            out += 8;
        }
        ((WORD*)out)[0] = ((WORD*)out)[1] = c;
        *(DWORD*)(out + 4) = 0;
    }
}

static void fill(BYTE* bits, int pitch, int f, int w, int h, WORD c)
{
    const int size = formats[f].block;
    int x, y;
    for (y = 0; y < (h + size - 1) / size; ++y)
        for (x = 0; x < (w + size - 1) / size; ++x) block(bits + y * pitch + x * formats[f].bytes, formats[f].format, c);
}

// layer: cube face or slice
static void write_rect(TEXTURE t, enum shape shape, int f, int level, int layer, const RECT* r, DWORD flags, WORD c)
{
    if (shape == VOLUME)
    {
        const D3DBOX box = {r->left, r->top, r->right, r->bottom, layer, layer + 1};
        D3DLOCKED_BOX l;
        const HRESULT hr = IDirect3DVolumeTexture9_LockBox(t.volume, level, &l, flags & D3DLOCK_DISCARD ? NULL : &box, flags);
        OK(hr);
        if (FAILED(hr)) return;
        // A discard lock covers all four slices.
        for (layer = 0; layer < (flags & D3DLOCK_DISCARD ? 4 : 1); ++layer)
            fill((BYTE*)l.pBits + layer * l.SlicePitch, l.RowPitch, f, r->right - r->left, r->bottom - r->top, c);
        OK(IDirect3DVolumeTexture9_UnlockBox(t.volume, level));
    }
    else
    {
        // Direct3D takes no rectangle with a discard lock.
        const RECT* part = flags & D3DLOCK_DISCARD ? NULL : r;
        D3DLOCKED_RECT l;
        const HRESULT hr = shape == CUBE ? IDirect3DCubeTexture9_LockRect(t.cube, layer, level, &l, part, flags)
                                         : IDirect3DTexture9_LockRect(t.flat, level, &l, part, flags);
        OK(hr);
        if (FAILED(hr)) return;
        fill(l.pBits, l.Pitch, f, r->right - r->left, r->bottom - r->top, c);
        if (shape == CUBE) OK(IDirect3DCubeTexture9_UnlockRect(t.cube, layer, level));
        else OK(IDirect3DTexture9_UnlockRect(t.flat, level));
    }
}

static IDirect3DSurface9* level_of(TEXTURE t, enum shape shape, int level, int layer)
{
    IDirect3DSurface9* s = NULL;
    if (shape == CUBE) OK(IDirect3DCubeTexture9_GetCubeMapSurface(t.cube, layer, level, &s));
    else OK(IDirect3DTexture9_GetSurfaceLevel(t.flat, level, &s));
    return s;
}

struct vertex { float x, y, z, w; DWORD color; float u, v, q; };

static void quad(float x, float y, float w, float h, enum shape shape, int layer, DWORD color)
{
    struct vertex v[4];
    int i;
    for (i = 0; i < 4; ++i)
    {
        const float s = (float)(i & 1), t = (float)(i >> 1), a = 2 * s - 1, b = 2 * t - 1;
        v[i].x = x + w * s - 0.5f;
        v[i].y = y + h * t - 0.5f;
        v[i].z = 0;
        v[i].w = 1;
        v[i].color = color;
        v[i].u = s;
        v[i].v = t;
        v[i].q = (layer + 0.5f) / 4;
        if (shape != CUBE) continue;
        switch (layer)
        {
        case 0: v[i].u = 1, v[i].v = -b, v[i].q = -a; break;
        case 1: v[i].u = -1, v[i].v = -b, v[i].q = a; break;
        case 2: v[i].u = a, v[i].v = 1, v[i].q = b; break;
        case 3: v[i].u = a, v[i].v = -1, v[i].q = -b; break;
        case 4: v[i].u = a, v[i].v = -b, v[i].q = 1; break;
        default: v[i].u = -a, v[i].v = -b, v[i].q = -1; break;
        }
    }
    OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
}

static void state(DWORD mips)
{
    DWORD s;
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0));
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    for (s = D3DSAMP_ADDRESSU; s <= D3DSAMP_ADDRESSW; ++s) IDirect3DDevice9_SetSamplerState(dev, 0, s, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, mips);
}

static WORD model[2][6][SIDE][SIDE];

// The picture has one cell per draw. Each cell keeps what the model held at that moment.
static void pixels(int f, enum shape shape, enum way way, IDirect3DSurface9* target, IDirect3DSurface9* copy)
{
    static WORD want[CELLS * CELLS][SIDE][SIDE];
    int size[CELLS * CELLS], cell, x, y, l, k, bad = 0;
    const int layers = shape == FLAT ? 1 : shape == CUBE ? 6 : 4;
    const int levels = shape == VOLUME || way == DISCARD ? 1 : 2, step = formats[f].block;
    const DWORD usage = way == DISCARD || way == LOCK ? D3DUSAGE_DYNAMIC : 0;
    TEXTURE t, source = {NULL};
    D3DLOCKED_RECT lock;
    if (shape == VOLUME && way == UPDATE_SURFACE) return;
    if (shape == CUBE && way == DISCARD) return; // Direct3D allows it for the first face only
    t = create(shape, SIDE, levels, usage, formats[f].format, way == MANAGED ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT);
    if (!t.base) return; // Not every format has every kind
    if (way == UPDATE_TEXTURE || way == UPDATE_SURFACE)
    {
        source = create(shape, SIDE, levels, 0, formats[f].format, D3DPOOL_SYSTEMMEM);
        expect(source.base != NULL, "source texture");
        if (!source.base) return;
    }
    memset(model, 0, sizeof(model));
    for (l = 0; l < levels; ++l)
        for (k = 0; k < layers; ++k)
        {
            const RECT all = {0, 0, SIDE >> l, SIDE >> l};
            write_rect(source.base ? source : t, shape, f, l, k, &all, way == DISCARD ? D3DLOCK_DISCARD : 0, 0);
        }
    if (source.base) OK(IDirect3DDevice9_UpdateTexture(dev, source.base, t.base));

    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff123456, 1, 0));
    state(D3DTEXF_POINT);
    OK(IDirect3DDevice9_SetTexture(dev, 0, t.base));
    OK(IDirect3DDevice9_BeginScene(dev));
    for (cell = 0; cell < CELLS * CELLS; ++cell)
    {
        int n = 1 + rnd(3), level = 0, layer = 0;
        while (n--)
        {
            const WORD c = (WORD)rnd(65536);
            RECT r;
            int side;
            level = rnd(levels);
            layer = rnd(layers);
            side = SIDE >> level;
            r.left = rnd(side / step) * step;
            r.top = rnd(side / step) * step;
            r.right = r.left + (1 + rnd((side - r.left) / step)) * step;
            r.bottom = r.top + (1 + rnd((side - r.top) / step)) * step;
            if (way == DISCARD) r.left = r.top = 0, r.right = r.bottom = side;
            write_rect(source.base ? source : t, shape, f, level, layer, &r, way == DISCARD ? D3DLOCK_DISCARD : 0, c);
            if (level && (way == MANAGED || way == UPDATE_TEXTURE))
            {
                // Only locks of the first level are recorded.
                const RECT d = {r.left * 2, r.top * 2, r.right * 2, r.bottom * 2};
                if (shape == CUBE) OK(IDirect3DCubeTexture9_AddDirtyRect((source.base ? source : t).cube, layer, &d));
                else OK(IDirect3DTexture9_AddDirtyRect((source.base ? source : t).flat, &d));
            }
            if (way == UPDATE_TEXTURE) OK(IDirect3DDevice9_UpdateTexture(dev, source.base, t.base));
            if (way == UPDATE_SURFACE)
            {
                const POINT at = {r.left, r.top};
                IDirect3DSurface9 *from = level_of(source, shape, level, layer), *to = level_of(t, shape, level, layer);
                OK(IDirect3DDevice9_UpdateSurface(dev, from, &r, to, &at));
                IDirect3DSurface9_Release(from);
                IDirect3DSurface9_Release(to);
            }
            for (k = 0; k < layers; ++k)
                if (k == layer || (shape == VOLUME && way == DISCARD))
                    for (y = r.top; y < r.bottom; ++y)
                        for (x = r.left; x < r.right; ++x) model[level][k][y][x] = c;
        }
        // A quad of half the size picks the second level.
        size[cell] = SIDE >> level;
        quad((float)(cell % CELLS * SIDE), (float)(cell / CELLS * SIDE), (float)size[cell], (float)size[cell], shape, layer, ~0u);
        memcpy(want[cell], model[level][layer], sizeof(want[cell]));
    }
    OK(IDirect3DDevice9_EndScene(dev));
    OK(IDirect3DDevice9_SetTexture(dev, 0, NULL));
    OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy));
    if (SUCCEEDED(IDirect3DSurface9_LockRect(copy, &lock, NULL, D3DLOCK_READONLY)))
    {
        for (cell = 0; cell < CELLS * CELLS; ++cell)
            for (y = 0; y < size[cell]; ++y)
                for (x = 0; x < size[cell]; ++x)
                {
                    const BYTE* p = (BYTE*)lock.pBits + (cell / CELLS * SIDE + y) * lock.Pitch + (cell % CELLS * SIDE + x) * 4;
                    BYTE q[4];
                    if (formats[f].format == D3DFMT_L8)
                    {
                        block(q, D3DFMT_L8, want[cell][y][x]);
                        q[1] = q[2] = q[0];
                    }
                    else block(q, D3DFMT_A8R8G8B8, want[cell][y][x]);
                    // DXT decoders and 16-bit formats may round by a few steps
                    if (abs(p[0] - q[0]) > 6 || abs(p[1] - q[1]) > 6 || abs(p[2] - q[2]) > 6)
                        if (!bad++)
                            printf("     first bad pixel: draw %d, %d,%d of %d: %02x%02x%02x, not %02x%02x%02x\n", cell, x, y,
                                   size[cell], p[2], p[1], p[0], q[2], q[1], q[0]);
                }
        IDirect3DSurface9_UnlockRect(copy);
    }
    else bad = -1;
    expect(!bad, "%s %s %s: %d wrong pixels", formats[f].name, shape_names[shape], way_names[way], bad);
    if (source.base) IDirect3DBaseTexture9_Release(source.base);
    IDirect3DBaseTexture9_Release(t.base);
}

// Layers of a big blended quad with the texture, then the update. The program stays two frames
// ahead of the GPU, as games do. An update that waits for the GPU takes at least a frame.
static void timing(enum way way, int side, int part, int updates)
{
    enum { FRAMES = 60, SKIP = 10, LAYERS = 14 };
    IDirect3DQuery9* done[2];
    IDirect3DSurface9* target;
    TEXTURE t = create(FLAT, side, 1, way == DISCARD || way == LOCK ? D3DUSAGE_DYNAMIC : 0, D3DFMT_A8R8G8B8,
                       way == MANAGED ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT), source = {NULL};
    double total = 0, worst = 0, longest = 0, start = 0, last = 0, frame;
    int n, i;
    if (way == UPDATE_TEXTURE || way == UPDATE_SURFACE) source = create(FLAT, side, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM);
    OK(IDirect3DDevice9_CreateRenderTarget(dev, WIDTH, HEIGHT, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
    OK(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &done[0]));
    OK(IDirect3DDevice9_CreateQuery(dev, D3DQUERYTYPE_EVENT, &done[1]));
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    state(D3DTEXF_NONE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    for (n = 0; n < FRAMES; ++n)
    {
        double begin, cost;
        OK(IDirect3DDevice9_SetTexture(dev, 0, t.base));
        begin = now();
        for (i = 0; i < updates; ++i)
        {
            const int x = i * part % side, y = i * part / side * part % side;
            const RECT r = {x, y, x + part, y + part};
            const POINT at = {x, y};
            write_rect(source.base ? source : t, FLAT, 0, 0, 0, &r, way == DISCARD ? D3DLOCK_DISCARD : 0, (WORD)(n * 977 + i));
            if (way == UPDATE_TEXTURE) IDirect3DDevice9_UpdateTexture(dev, source.base, t.base);
            if (way == UPDATE_SURFACE)
            {
                IDirect3DSurface9 *from = level_of(source, FLAT, 0, 0), *to = level_of(t, FLAT, 0, 0);
                IDirect3DDevice9_UpdateSurface(dev, from, &r, to, &at);
                IDirect3DSurface9_Release(from);
                IDirect3DSurface9_Release(to);
            }
            // The upload of a managed texture happens at the draw.
            quad((float)(i * 8 % WIDTH), 0, 4, 4, FLAT, 0, ~0u);
        }
        cost = now() - begin;
        for (i = 0; i < LAYERS; ++i) quad(0, 0, WIDTH, HEIGHT, FLAT, 0, 0x20ffffff);
        IDirect3DQuery9_Issue(done[n & 1], D3DISSUE_END);
        if (n)
            while (IDirect3DQuery9_GetData(done[~n & 1], NULL, 0, D3DGETDATA_FLUSH) == S_FALSE) SwitchToThread();
        frame = now();
        if (n == SKIP) start = frame;
        if (n > SKIP)
        {
            total += cost;
            if (cost > worst) worst = cost;
            if (frame - last > longest) longest = frame - last;
        }
        last = frame;
    }
    frame = (last - start) / (FRAMES - SKIP - 1);
    total /= FRAMES - SKIP - 1;
    // Changing a texture that the program also reads has to wait. That case is only shown.
    if (way != LOCK) expect(total < frame / 3, "%s waits for the GPU", way_names[way]);
    printf("%s %-13s %4d of %4d, %3d per frame: %6.2f ms per frame, %6.2f at most. Frame %.1f ms, %.1f at most\n",
           way == LOCK ? "    " : total < frame / 3 ? "ok  " : "SLOW", way_names[way], part, side, updates, total, worst, frame, longest);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    IDirect3DQuery9_Release(done[0]);
    IDirect3DQuery9_Release(done[1]);
    IDirect3DSurface9_Release(target);
    if (source.base) IDirect3DBaseTexture9_Release(source.base);
    IDirect3DBaseTexture9_Release(t.base);
}

int main(int argc, char** argv)
{
    const char* only = argc > 1 ? argv[1] : "";
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DSurface9 *back, *target, *copy;
    HWND wnd = CreateWindowA("STATIC", "texture-check", WS_POPUP | WS_VISIBLE | WS_DISABLED, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    HRESULT hr;
    setvbuf(stdout, NULL, _IONBF, 0);
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev) : E_FAIL;
    if (FAILED(hr))
    {
        printf("FAIL device %08lx\n", hr);
        return 1;
    }
    OK(IDirect3DDevice9_GetRenderTarget(dev, 0, &back));
    if (strcmp(only, "time"))
    {
        int f, s, w, round, before;
        OK(IDirect3DDevice9_CreateRenderTarget(dev, TARGET, TARGET, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL));
        OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, TARGET, TARGET, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
        for (s = 0; s < SHAPES; ++s)
            for (f = 0; f < FORMATS; ++f)
            {
                before = failures;
                for (w = 0; w < WAYS; ++w)
                    for (round = 0; round < 3; ++round) pixels(f, s, w, target, copy);
                printf("%s %s %s\n", failures == before ? "ok  " : "FAIL", formats[f].name, shape_names[s]);
            }
        OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
        IDirect3DSurface9_Release(target);
        IDirect3DSurface9_Release(copy);
    }
    if (strcmp(only, "pixels"))
    {
        int w;
        for (w = 0; w < WAYS; ++w) timing(w, 256, 256, 1);
        for (w = 0; w < WAYS; ++w) timing(w, 1024, 1024, 1);
        timing(MANAGED, 1024, 32, 48);
        timing(UPDATE_SURFACE, 1024, 32, 48);
        OK(IDirect3DDevice9_SetRenderTarget(dev, 0, back));
    }
    IDirect3DSurface9_Release(back);
    expect(!IDirect3DDevice9_Release(dev), "device still in use");
    IDirect3D9_Release(d3d);
    DestroyWindow(wnd);
    printf("texture-check: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
