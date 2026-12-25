// MS-PL. Two things that 3DMark03's planes showed: a changed cull mode counts from the next draw on,
// and a point whose center lies outside the viewport still shows the part that reaches in.
// draw-check            run on the first adapter
// draw-check <n>        run on adapter n
// gcc -O2 -Wall -static draw-check.c -o draw-check.exe -ld3d9 -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 64 };
static IDirect3DDevice9* dev;
static IDirect3DSurface9 *target, *copy;
static int checks, failures;
#define OK(call) do { const HRESULT hr_ = (call); ++checks; if (FAILED(hr_)) { ++failures; printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

static const DWORD vs_code[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000, // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001, // dcl_color v1
    0x00000001, 0xc00f0000, 0x90e40000, // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001, // mov oD0, v1
    0x00000001, 0xc00f0002, 0xa0000000, // mov oPts, c0.x
    0x0000ffff};

struct vertex { float x, y, z, w; D3DCOLOR color; };
static const D3DCOLOR RED = 0xffff0000, GREEN = 0xff00ff00, BLACK = 0xff000000;

static const D3DCOLOR* read_back(int* pitch)
{
    D3DLOCKED_RECT l = {0};
    OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy));
    OK(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY));
    *pitch = l.Pitch / 4;
    return l.pBits;
}

// Clockwise seen from the front. A size above 1 leaves the viewport, so that it has to be clipped.
static void triangle(D3DCOLOR color, int back, float size)
{
    const struct vertex v[3] = {{-size, -size, .5f, 1, color}, {-size, size, .5f, 1, color}, {size, size, .5f, 1, color}};
    const struct vertex r[3] = {v[0], v[2], v[1]};
    OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, back ? r : v, sizeof(v[0])));
}

// Point sprites must not matter to triangles, but the driver's stage for them stays in use after clipping.
static void cull(void)
{
    static const D3DCULL modes[] = {D3DCULL_NONE, D3DCULL_CW, D3DCULL_CCW};
    static const char* const names[] = {"none", "CW", "CCW"};
    int before, now, back, big;
    for (before = 0; before < 3; ++before)
        for (now = 0; now < 3; ++now)
            for (back = 0; back < 2; ++back)
                for (big = 0; big < 8; ++big)
                {
                    // CCW removes the triangles that are counterclockwise, the back.
                    const int shown = modes[now] == D3DCULL_NONE || (modes[now] == D3DCULL_CCW) == !back;
                    const D3DCOLOR* p;
                    int pitch, bad;
                    OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, BLACK, 1, 0));
                    OK(IDirect3DDevice9_BeginScene(dev));
                    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSPRITEENABLE, big >> 2));
                    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, modes[before]));
                    triangle(BLACK, 0, big & 1 ? 1.5f : .9f);
                    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, modes[now]));
                    triangle(GREEN, back, big & 2 ? 1.5f : .9f);
                    OK(IDirect3DDevice9_EndScene(dev));
                    p = read_back(&pitch);
                    ++checks;
                    bad = p && (p[SIDE / 4 * pitch + SIDE / 4] & 0xffffff) != (shown ? GREEN & 0xffffff : 0);
                    IDirect3DSurface9_UnlockRect(copy);
                    if (!bad) continue;
                    ++failures;
                    printf("FAIL cull %s after %s, %s side, sizes %d, point sprites %d: %s\n", names[now], names[before],
                           back ? "back" : "front", big & 3, big >> 2, shown ? "missing" : "drawn");
                }
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_POINTSPRITEENABLE, FALSE));
}

// One square point per case. The viewport is smaller than the target, and nothing may land outside it.
static void points(void)
{
    static const float centers[][2] = {{0, 0}, {-1.2f, 0}, {1.2f, 0}, {0, 1.2f}, {0, -1.2f}, {-1.1f, 1.1f},
                                       {1.1f, -1.1f}, {-4, 0}, {0, 5000}, {-3e6f, 3e6f}};
    static const int sizes[] = {4, 12, 16};
    const D3DVIEWPORT9 view = {16, 8, 32, 40, 0, 1}, full = {0, 0, SIDE, SIDE, 0, 1};
    const RECT cut = {20, 10, 40, 30};
    unsigned c, s, scissor;
    int x, y;
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_CCW));
    for (scissor = 0; scissor < 2; ++scissor)
        for (c = 0; c < sizeof(centers) / sizeof(centers[0]); ++c)
            for (s = 0; s < 3; ++s)
            {
                const struct vertex v = {centers[c][0], centers[c][1], .5f, 1, GREEN};
                const float constant[4] = {(float)sizes[s]};
                // Direct3D 9 puts the pixel centers at whole numbers.
                const float cx = view.X + (1 + v.x) * view.Width / 2, cy = view.Y + (1 - v.y) * view.Height / 2, h = sizes[s] / 2.f;
                const D3DCOLOR* p;
                int pitch, wrong = 0, seen = 0, want = 0;
                OK(IDirect3DDevice9_SetViewport(dev, &full));
                OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, FALSE));
                OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, BLACK, 1, 0));
                OK(IDirect3DDevice9_SetViewport(dev, &view));
                OK(IDirect3DDevice9_SetScissorRect(dev, &cut));
                OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, scissor));
                OK(IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, constant, 1));
                OK(IDirect3DDevice9_BeginScene(dev));
                OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_POINTLIST, 1, &v, sizeof(v)));
                OK(IDirect3DDevice9_EndScene(dev));
                p = read_back(&pitch);
                for (y = 0; p && y < SIDE; ++y)
                    for (x = 0; x < SIDE; ++x)
                    {
                        const int inside = x >= (int)view.X && x < (int)(view.X + view.Width) && y >= (int)view.Y &&
                                           y < (int)(view.Y + view.Height) &&
                                           (!scissor || (x >= cut.left && x < cut.right && y >= cut.top && y < cut.bottom));
                        const int green = (p[y * pitch + x] & 0xffffff) == (GREEN & 0xffffff);
                        const int core = inside && x > cx - h + 1 && x < cx + h - 1 && y > cy - h + 1 && y < cy + h - 1;
                        const int touched = inside && x > cx - h - 1 && x < cx + h + 1 && y > cy - h - 1 && y < cy + h + 1;
                        seen += green;
                        want += core;
                        wrong += (core && !green) || (green && !touched);
                    }
                IDirect3DSurface9_UnlockRect(copy);
                ++checks;
                if (!wrong) continue;
                ++failures;
                printf("FAIL point at %g %g, size %d, scissor %u: %d pixels wrong, %d seen, at least %d expected\n", v.x, v.y,
                       sizes[s], scissor, wrong, seen, want);
            }
    // The limits of points must not stay for what comes next.
    {
        const D3DCOLOR* p;
        int pitch;
        OK(IDirect3DDevice9_SetViewport(dev, &full));
        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, FALSE));
        OK(IDirect3DDevice9_BeginScene(dev));
        triangle(RED, 0, 3);
        OK(IDirect3DDevice9_EndScene(dev));
        p = read_back(&pitch);
        ++checks;
        if (p && (p[2 * pitch + 2] & 0xffffff) != (RED & 0xffffff)) ++failures, printf("FAIL a triangle after the points is cut off\n");
        IDirect3DSurface9_UnlockRect(copy);
    }
}

int main(int argc, char** argv)
{
    const UINT adapter = argc > 1 ? atoi(argv[1]) : 0;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferWidth = SIDE, .BackBufferHeight = SIDE};
    D3DADAPTER_IDENTIFIER9 id;
    IDirect3DVertexShader9* vs;
    int before;
    HRESULT hr;
    const HWND window = CreateWindowA("static", "draw-check", WS_POPUP, 0, 0, SIDE, SIDE, NULL, NULL, NULL, NULL);
    if (!d3d) return printf("no Direct3D 9\n"), 2;
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, adapter, 0, &id))) printf("%s, %s\n", id.Description, id.Driver);
    hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return printf("CreateDevice %08lx\n", hr), 2;
    OK(IDirect3DDevice9_CreateRenderTarget(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, 0, 0, FALSE, &target, NULL));
    OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    OK(IDirect3DDevice9_CreateVertexShader(dev, vs_code, &vs));
    if (failures) return 2;
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE));
    OK(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZW | D3DFVF_DIFFUSE));
    OK(IDirect3DDevice9_SetVertexShader(dev, vs));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    cull();
    printf("cull modes: %d failures\n", failures);
    before = failures;
    points();
    printf("points: %d failures\n", failures - before);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
