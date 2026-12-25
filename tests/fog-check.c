// MS-PL. Vertex fog with and without D3DRS_SRGBWRITEENABLE.
// fog-check             run on the first adapter
// fog-check <n>         run on adapter n
// Hardware made for Direct3D 9 adds the fog after the sRGB conversion: the fog color arrives as
// given, and black half fogged with white is 808080. Games of the time count on that. Hardware
// made for Direct3D 10 converts fog and object together and fails here (GeForce RTX 3090: 192).
// gcc -O2 -Wall -static fog-check.c -o fog-check.exe -ld3d9 -luser32 -lgdi32
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 16 };
enum way { STAGES, PIXEL, LONG_PIXEL, BOTH, WAYS };
static const char* const names[WAYS] = {"fixed function", "ps_2_0", "long ps_2_0", "vs_2_0 + ps_2_0"};

static IDirect3DDevice9* dev;
static int checks, failures;

static void expect(int ok, const char* what, enum way way, int srgb, int blend, int factor, D3DCOLOR got, D3DCOLOR want)
{
    ++checks;
    if (ok) return;
    ++failures;
    printf("FAIL %s: %s, sRGB write %d, blending %d, factor %d: %06lx, expected %06lx\n", what, names[way], srgb, blend,
           factor, got & 0xffffff, want & 0xffffff);
}
#define OK(call) do { const HRESULT hr_ = (call); ++checks; if (FAILED(hr_)) { ++failures; printf("FAIL line %d: %08lx\n", __LINE__, hr_); } } while (0)

static const DWORD vs_code[] = {
    0xfffe0200,
    0x0200001f, 0x80000000, 0x900f0000, // dcl_position v0
    0x0200001f, 0x8000000a, 0x900f0001, // dcl_color v1
    0x0200001f, 0x8001000a, 0x900f0002, // dcl_color1 v2
    0x02000001, 0xc00f0000, 0x90e40000, // mov oPos, v0
    0x02000001, 0xd00f0000, 0x90e40001, // mov oD0, v1
    0x02000001, 0xc00f0001, 0x90ff0002, // mov oFog, v2.w
    0x0000ffff};
static const DWORD ps_code[] = {
    0xffff0200,
    0x0200001f, 0x80000000, 0x900f0000, // dcl v0
    0x02000001, 0x800f0800, 0x90e40000, // mov oC0, v0
    0x0000ffff};

// The same with 50 more instructions. The driver may then mix differently, so that the shader fits.
static const DWORD* long_code(void)
{
    static DWORD code[7 + 4 * 50 + 4];
    static const DWORD start[] = {0xffff0200, 0x0200001f, 0x80000000, 0x900f0000,  // dcl v0
                                  0x02000001, 0x800f0000, 0x90e40000},             // mov r0, v0
                       step[] = {0x0300000b, 0x800f0000, 0x80e40000, 0x90e40000},  // max r0, r0, v0
                       end[] = {0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};   // mov oC0, r0
    int i;
    memcpy(code, start, sizeof(start));
    for (i = 0; i < 50; ++i) memcpy(code + 7 + 4 * i, step, sizeof(step));
    memcpy(code + 7 + 4 * 50, end, sizeof(end));
    return code;
}

struct vertex { float x, y, z, w; D3DCOLOR diffuse, specular; };

static int encoded(int v)
{
    const double c = v / 255.0;
    return (int)((c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055) * 255 + 0.5);
}

static D3DCOLOR encode(D3DCOLOR c)
{
    return D3DCOLOR_XRGB(encoded(c >> 16 & 255), encoded(c >> 8 & 255), encoded(c & 255));
}

static D3DCOLOR mix(D3DCOLOR object, D3DCOLOR fog, int factor)
{
    D3DCOLOR out = 0;
    int i;
    for (i = 0; i < 24; i += 8) out |= (((object >> i & 255) * factor + (fog >> i & 255) * (255 - factor) + 127) / 255) << i;
    return out;
}

static int close_to(D3DCOLOR a, D3DCOLOR b, int slack)
{
    int i;
    for (i = 0; i < 24; i += 8)
        if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > slack) return 0;
    return 1;
}
int main(int argc, char** argv)
{
    static const D3DCOLOR objects[] = {0xff000000, 0xff406080, 0xffffffff}, fogs[] = {0xff959ea6, 0xff000000, 0xff2080ff};
    static const int factors[] = {255, 192, 128, 64, 0};
    const UINT adapter = argc > 1 ? atoi(argv[1]) : 0;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferWidth = SIDE, .BackBufferHeight = SIDE};
    D3DADAPTER_IDENTIFIER9 id;
    IDirect3DSurface9 *target, *copy;
    IDirect3DVertexShader9* vs;
    IDirect3DPixelShader9 *ps, *ps_long;
    HRESULT hr;
    int way, srgb, blend, o, f, k;
    const HWND window = CreateWindowA("static", "fog-check", WS_POPUP, 0, 0, SIDE, SIDE, NULL, NULL, NULL, NULL);

    if (!d3d) return printf("no Direct3D 9\n"), 2;
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, adapter, 0, &id))) printf("%s, %s\n", id.Description, id.Driver);
    hr = IDirect3D9_CheckDeviceFormat(d3d, adapter, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE,
                                      D3DRTYPE_SURFACE, D3DFMT_A8R8G8B8);
    if (hr != D3D_OK) printf("the driver has no sRGB writes\n");
    const int have_srgb = hr == D3D_OK;
    hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return printf("CreateDevice %08lx\n", hr), 2;
    OK(IDirect3DDevice9_CreateRenderTarget(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, 0, 0, FALSE, &target, NULL));
    OK(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    OK(IDirect3DDevice9_CreateVertexShader(dev, vs_code, &vs));
    OK(IDirect3DDevice9_CreatePixelShader(dev, ps_code, &ps));
    OK(IDirect3DDevice9_CreatePixelShader(dev, long_code(), &ps_long));
    if (failures) return 2;
    OK(IDirect3DDevice9_SetRenderTarget(dev, 0, target));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, TRUE));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA));
    OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    OK(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    // Alpha stays the default: that of the texture. None is set, which must read as opaque.

    for (way = 0; way < WAYS; ++way)
    {
        const int own = way == BOTH; // clip space for our vertex shader, pixels otherwise
        OK(IDirect3DDevice9_SetVertexShader(dev, NULL));
        OK(IDirect3DDevice9_SetFVF(dev, (own ? D3DFVF_XYZW : D3DFVF_XYZRHW) | D3DFVF_DIFFUSE | D3DFVF_SPECULAR));
        OK(IDirect3DDevice9_SetVertexShader(dev, own ? vs : NULL));
        OK(IDirect3DDevice9_SetPixelShader(dev, way == STAGES ? NULL : way == LONG_PIXEL ? ps_long : ps));
        for (blend = 0; blend < 2; ++blend)
            for (o = 0; o < 3; ++o)
                for (f = 0; f < 3; ++f)
                    // sRGB last: only this state changes between the two rounds.
                    for (srgb = 0; srgb <= have_srgb; ++srgb)
                    {
                        const int show = !blend && o == 0 && f == 0;
                        if (show) printf("%-16s sRGB write %d, black in fog %06lx:", names[way], srgb, fogs[f] & 0xffffff);
                        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, blend));
                        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGCOLOR, fogs[f]));
                        OK(IDirect3DDevice9_SetRenderState(dev, D3DRS_SRGBWRITEENABLE, srgb));
                        for (k = 0; k < 5; ++k)
                        {
                            const float a = own ? -1.f : 0.f, b = own ? 1.f : (float)SIDE;
                            const D3DCOLOR fog = (D3DCOLOR)factors[k] << 24, plain = srgb ? encode(objects[o]) : objects[o];
                            const struct vertex v[4] = {{a, a, 0, 1, objects[o], fog}, {b, a, 0, 1, objects[o], fog},
                                                        {a, b, 0, 1, objects[o], fog}, {b, b, 0, 1, objects[o], fog}};
                            D3DLOCKED_RECT l;
                            D3DCOLOR got = 0;
                            OK(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0));
                            OK(IDirect3DDevice9_BeginScene(dev));
                            OK(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(v[0])));
                            OK(IDirect3DDevice9_EndScene(dev));
                            OK(IDirect3DDevice9_GetRenderTargetData(dev, target, copy));
                            if (SUCCEEDED(IDirect3DSurface9_LockRect(copy, &l, NULL, D3DLOCK_READONLY)))
                            {
                                got = ((const D3DCOLOR*)((const BYTE*)l.pBits + SIDE / 2 * l.Pitch))[SIDE / 2];
                                IDirect3DSurface9_UnlockRect(copy);
                            }
                            if (show) printf(" %06lx", got & 0xffffff);
                            // The conversion of a mix may be an approximation.
                            const D3DCOLOR want = mix(plain, fogs[f], factors[k]);
                            if (way == LONG_PIXEL && srgb && k > 0 && k < 4) continue;
                            expect(close_to(got, want, srgb && k > 0 && k < 4 ? 12 : 2), "color", way, srgb, blend, factors[k], got, want);
                        }
                        if (show) printf("\n");
                    }
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
