/* Runs ps_2_0 shaders on the driver and compares every pixel with a small
 * interpreter on the CPU.
 *
 *   gcc -O2 -msse2 -mfpmath=sse -o ps-check.exe ps-check.c -ld3d9 -lgdi32 -luser32
 *   ps-check [file]
 *
 * The built-in shaders need several texture reads whose coordinates are
 * computed first, which is where the i915 runs out of texture phases. The
 * optional file holds more shaders: a 32-bit word count, then the words. */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SIDE 64
static int checks, failures;
static DWORD texel[SIDE][SIDE];
static float consts[32][4];
static const char *what = "start";

static void check(int ok, const char *text)
{
    ++checks;
    if (!ok) { ++failures; printf("FAIL %s: %s\n", what, text); }
}
static DWORD WINAPI watchdog(void *arg)
{
    (void)arg;
    Sleep(50000);
    printf("FAIL %s: still running after 50 s\n", what);
    fflush(stdout);
    ExitProcess(3);
}

/* Shader tokens */
#define SWZ(x, y, z, w) ((x) << 16 | (y) << 18 | (z) << 20 | (w) << 22)
#define SAME SWZ(0, 1, 2, 3)
#define SRC(type, nr, swizzle) (0x80000000u | ((type) & 7u) << 28 | ((type) & 0x18u) << 8 | (nr) | (swizzle))
#define DST(type, nr, mask) (0x80000000u | ((type) & 7u) << 28 | ((type) & 0x18u) << 8 | (nr) | (mask) << 16)
#define NEG 0x01000000u
enum { R = 0, C = 2, T = 3, OC = 8, S = 10 };
#define XY 3u
#define XYZW 15u
#define OP(op, words) ((op) | (words) << 24)
#define MOV(d, s) OP(1u, 2u), d, s
#define ADD(d, a, b) OP(2u, 3u), d, a, b
#define MUL(d, a, b) OP(5u, 3u), d, a, b
#define MAD(d, a, b, c) OP(4u, 4u), d, a, b, c
#define TEX(d, a) OP(66u, 3u), d, a, SRC(S, 0, SAME)
#define DCL_T(n) OP(31u, 2u), 0x80000000u, DST(T, n, XYZW)
#define DCL_S OP(31u, 2u), 0x90000000u, DST(S, 0, XYZW)
#define END 0x0000ffffu

/* The four corners of a rectangle around each pixel, averaged */
static const DWORD corners[] = {
    0xffff0200, DCL_T(0), DCL_S,
    ADD(DST(R, 0, XY), SRC(T, 0, SAME), SRC(C, 0, SAME) | NEG),
    ADD(DST(R, 3, XY), SRC(T, 0, SAME), SRC(C, 0, SAME)),
    MOV(DST(R, 1, 1u), SRC(R, 0, SWZ(0, 0, 0, 0))), MOV(DST(R, 1, 2u), SRC(R, 3, SWZ(1, 1, 1, 1))),
    MOV(DST(R, 2, 1u), SRC(R, 3, SWZ(0, 0, 0, 0))), MOV(DST(R, 2, 2u), SRC(R, 0, SWZ(1, 1, 1, 1))),
    TEX(DST(R, 0, XYZW), SRC(R, 0, SAME)), TEX(DST(R, 1, XYZW), SRC(R, 1, SAME)),
    TEX(DST(R, 2, XYZW), SRC(R, 2, SAME)), TEX(DST(R, 3, XYZW), SRC(R, 3, SAME)),
    MUL(DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(C, 1, SWZ(0, 0, 0, 0))),
    MAD(DST(R, 0, XYZW), SRC(R, 1, SAME), SRC(C, 1, SWZ(1, 1, 1, 1)), SRC(R, 0, SAME)),
    MAD(DST(R, 0, XYZW), SRC(R, 2, SAME), SRC(C, 1, SWZ(2, 2, 2, 2)), SRC(R, 0, SAME)),
    MAD(DST(R, 0, XYZW), SRC(R, 3, SAME), SRC(C, 1, SWZ(3, 3, 3, 3)), SRC(R, 0, SAME)),
    MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END
};
/* Eight reads packed two to a texture coordinate, as in a blur */
#define ZW(n) MOV(DST(R, n, 1u), SRC(T, n, SWZ(2, 2, 2, 2))), MOV(DST(R, n, 2u), SRC(T, n, SWZ(3, 3, 3, 3)))
#define SUM(n, k, c) MAD(DST(R, 0, XYZW), SRC(R, n, SAME), SRC(C, k, SWZ(c, c, c, c)), SRC(R, 0, SAME))
static const DWORD eight[] = {
    0xffff0200, DCL_T(0), DCL_T(1), DCL_T(2), DCL_T(3), DCL_S,
    ZW(0), ZW(1), ZW(2), ZW(3),
    TEX(DST(R, 0, XYZW), SRC(R, 0, SAME)), TEX(DST(R, 4, XYZW), SRC(T, 0, SAME)),
    TEX(DST(R, 1, XYZW), SRC(R, 1, SAME)), TEX(DST(R, 5, XYZW), SRC(T, 1, SAME)),
    TEX(DST(R, 2, XYZW), SRC(R, 2, SAME)), TEX(DST(R, 6, XYZW), SRC(T, 2, SAME)),
    TEX(DST(R, 3, XYZW), SRC(R, 3, SAME)), TEX(DST(R, 7, XYZW), SRC(T, 3, SAME)),
    MUL(DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(C, 1, SWZ(0, 0, 0, 0))),
    SUM(1, 1, 1), SUM(2, 1, 2), SUM(3, 1, 3), SUM(4, 2, 0), SUM(5, 2, 1), SUM(6, 2, 2), SUM(7, 2, 3),
    MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END
};

/* One texture coordinate set of a pixel: T0 follows the pixel, the others are
 * shifted by whole texels, a different shift in zw. */
static float coord(int set, int c, int x, int y)
{
    static const int shift[8][4] = {{0, 0, 7, 3}, {1, -2, -5, 6}, {4, 4, 9, -1}, {-3, 8, 2, 2}, {5, 0, 0, 5}};
    return ((c & 1 ? y : x) + 0.5f + shift[set][c]) / SIDE;
}
static void sample(float *out, float u, float v)
{
    int x = (int)floorf(u * SIDE), y = (int)floorf(v * SIDE);
    DWORD t;
    x = x < 0 ? 0 : x >= SIDE ? SIDE - 1 : x;
    y = y < 0 ? 0 : y >= SIDE ? SIDE - 1 : y;
    t = texel[y][x];
    out[0] = (t >> 16 & 255) / 255.0f; out[1] = (t >> 8 & 255) / 255.0f;
    out[2] = (t & 255) / 255.0f; out[3] = (t >> 24) / 255.0f;
}

static float r[32][4], t[8][4], c[32][4], oc[4];
static const float *reg(DWORD token)
{
    const unsigned type = (token >> 28 & 7) | (token >> 8 & 0x18), nr = token & 0x7ff;
    return type == R ? r[nr & 31] : type == C ? c[nr & 31] : t[nr & 7];
}
static void source(float *out, DWORD token)
{
    const float *in = reg(token);
    float v[4];
    for (int i = 0; i < 4; ++i)
    {
        v[i] = in[token >> (16 + 2 * i) & 3];
        if ((token >> 24 & 15) == 1) v[i] = -v[i];
    }
    memcpy(out, v, sizeof(v));
}
/* Returns 0 for an instruction it does not know. */
static int run(const DWORD *code, int x, int y)
{
    memcpy(c, consts, sizeof(c));
    memset(r, 0, sizeof(r));
    memset(oc, 0, sizeof(oc));
    for (int s = 0; s < 5; ++s) for (int k = 0; k < 4; ++k) t[s][k] = coord(s, k, x, y);
    for (const DWORD *p = code + 1; *p != END; p += 1 + (*p >> 24 & 15))
    {
        const unsigned op = *p & 0xffff;
        float a[4] = {0}, b[4] = {0}, d[4] = {0}, v[4];
        float *out;
        if (op == 31) continue;
        if (op == 81) { memcpy(c[p[1] & 31], p + 2, 16); continue; }
        source(a, p[2]);
        if (op != 1 && op != 6 && op != 66) source(b, p[3]);
        if (op == 4 || op == 88) source(d, p[4]);
        if (op == 66) sample(v, a[0], a[1]);
        for (int i = 0; i < 4; ++i)
            switch (op)
            {
            case 1: v[i] = a[i]; break;
            case 2: v[i] = a[i] + b[i]; break;
            case 4: v[i] = a[i] * b[i] + d[i]; break;
            case 5: v[i] = a[i] * b[i]; break;
            case 6: v[i] = 1 / a[i]; break;
            case 66: break;
            case 88: v[i] = a[i] >= 0 ? b[i] : d[i]; break;
            default: return 0;
            }
        out = (p[1] >> 8 & 0x18 | p[1] >> 28 & 7) == OC ? oc : r[p[1] & 31];
        for (int i = 0; i < 4; ++i)
            if (p[1] >> (16 + i) & 1) out[i] = p[1] >> 20 & 1 ? v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i] : v[i];
    }
    return 1;
}
static int unorm(float v) { return (int)((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + 0.5f); }

static IDirect3DDevice9 *dev;
static IDirect3DSurface9 *rt, *back;
static void shader(const DWORD *code)
{
    struct { float x, y, z, w, t[5][4]; } q[4];
    IDirect3DPixelShader9 *ps = NULL;
    D3DLOCKED_RECT lr;
    int wrong = 0, seen = 0;
    HRESULT hr = IDirect3DDevice9_CreatePixelShader(dev, code, &ps);
    check(SUCCEEDED(hr), "CreatePixelShader");
    if (FAILED(hr)) return;
    for (int i = 0; i < 4; ++i)
    {
        const int x = i & 1 ? SIDE : 0, y = i & 2 ? SIDE : 0;
        q[i].x = x - 0.5f; q[i].y = y - 0.5f; q[i].z = 0.5f; q[i].w = 1;
        for (int s = 0; s < 5; ++s)
            for (int k = 0; k < 4; ++k) q[i].t[s][k] = coord(s, k, x, y) - 0.5f / SIDE;
    }
    IDirect3DDevice9_SetPixelShader(dev, ps);
    IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, consts[0], 32);
    IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0x12345678, 1, 0);
    IDirect3DDevice9_BeginScene(dev);
    check(SUCCEEDED(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]))), "draw");
    IDirect3DDevice9_EndScene(dev);
    check(SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, rt, back)), "GetRenderTargetData");
    if (FAILED(IDirect3DSurface9_LockRect(back, &lr, NULL, D3DLOCK_READONLY))) { check(0, "lock"); return; }
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x)
        {
            const DWORD got = ((const DWORD *)((const char *)lr.pBits + y * lr.Pitch))[x];
            int want[4], bad = 0;
            if (!run(code, x, y)) { check(0, "the interpreter lacks an instruction"); y = SIDE; break; }
            ++seen;
            want[0] = unorm(oc[2]); want[1] = unorm(oc[1]); want[2] = unorm(oc[0]); want[3] = unorm(oc[3]);
            for (int i = 0; i < 4; ++i) if (abs((int)(got >> 8 * i & 255) - want[i]) > 2) bad = 1;
            if (bad && ++wrong <= 6)
                printf("  %d,%d is %08lx instead of %02x%02x%02x%02x\n", x, y, got, want[3], want[2], want[1], want[0]);
        }
    IDirect3DSurface9_UnlockRect(back);
    if (wrong) printf("  %d of %d pixels are wrong\n", wrong, seen);
    check(!wrong, "pixels");
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DPixelShader9_Release(ps);
}

static DWORD *put(DWORD *at, const DWORD *words, unsigned size) { memcpy(at, words, size); return at + size / 4; }
#define PUT(...) do { const DWORD w_[] = {__VA_ARGS__}; at = put(at, w_, sizeof(w_)); } while (0)
/* Shaders that use most of what the chip has */
static void large(void)
{
    static DWORD code[1024];
    DWORD *at = code;
    /* 30 reads in three groups of ten, like the glow of 3DMark05: one group
     * needs too many registers, 30 groups need too many texture phases. */
    PUT(0xffff0200, DCL_T(0), DCL_S);
    for (int group = 0; group < 3; ++group)
    {
        for (int i = 1; i <= 10; ++i)
            PUT(ADD(DST(R, i, XY), SRC(T, 0, SAME), SRC(C, group * 10 + i, SAME) | (i & 1 ? NEG : 0)));
        for (int i = 1; i <= 10; ++i) PUT(TEX(DST(R, i, XYZW), SRC(R, i, SAME)));
        for (int i = 1; i <= 10; ++i)
        {
            const DWORD weight = SRC(C, group * 10 + i, SWZ(3, 3, 3, 3)) | (i & 1 ? NEG : 0);
            if (group || i > 1) PUT(MAD(DST(R, 0, XYZW), SRC(R, i, SAME), weight, SRC(R, 0, SAME)));
            else PUT(MUL(DST(R, 0, XYZW), SRC(R, i, SAME), weight));
        }
    }
    PUT(ADD(DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(C, 0, SWZ(2, 2, 2, 2))), MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END);
    what = "30 reads in three groups"; shader(code);

    /* 16 divisions, which only fit without a check for 1/0 */
    at = code;
    PUT(0xffff0200, DCL_T(0));
    for (int i = 1; i <= 16; ++i)
    {
        PUT(ADD(DST(R, 1, 1u), SRC(T, 0, SAME), SRC(C, i, SAME)), OP(6u, 2u), DST(R, 1, 1u), SRC(R, 1, 0));
        if (i > 1) PUT(MAD(DST(R, 0, XYZW), SRC(R, 1, 0), SRC(C, i, 0), SRC(R, 0, SAME)));
        else PUT(MUL(DST(R, 0, XYZW), SRC(R, 1, 0), SRC(C, i, 0)));
    }
    PUT(MUL(DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(C, 3, 0)), MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END); /* c3.x is 1/16 */
    what = "16 divisions"; shader(code);

    /* A different comparison in every channel */
    at = code;
    PUT(0xffff0200, DCL_T(0), MOV(DST(R, 1, XYZW), SRC(C, 2, SAME)), MOV(DST(R, 2, XYZW), SRC(C, 0, SAME)),
        ADD(DST(R, 0, XYZW), SRC(T, 0, SAME), SRC(C, 1, SAME) | NEG),
        OP(88u, 4u), DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(R, 1, SAME), SRC(R, 2, SAME),
        MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END);
    what = "comparison"; shader(code);
}

/* Shrinking a texture without mipmaps with the mip filter on must not read
 * past its only level. */
static void single_level(void)
{
    static const DWORD copy[] = {0xffff0200, DCL_T(0), DCL_S, TEX(DST(R, 0, XYZW), SRC(T, 0, SAME)),
                                 MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END};
    static const DWORD colour = 0xfffab400;
    struct { float x, y, z, w, t[5][4]; } q[4] = {{0}};
    IDirect3DTexture9 *one = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    D3DLOCKED_RECT lr;
    what = "single level";
    IDirect3DDevice9_CreateTexture(dev, 256, 256, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &one, NULL);
    IDirect3DDevice9_CreatePixelShader(dev, copy, &ps);
    check(one && ps, "create");
    if (!one || !ps) return;
    IDirect3DTexture9_LockRect(one, 0, &lr, NULL, 0);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) ((DWORD *)((char *)lr.pBits + y * lr.Pitch))[x] = colour;
    IDirect3DTexture9_UnlockRect(one, 0);
    for (int i = 0; i < 4; ++i)
    {
        q[i].x = (i & 1 ? SIDE : 0) - 0.5f; q[i].y = (i & 2 ? SIDE : 0) - 0.5f; q[i].w = 1;
        q[i].t[0][0] = (float)(i & 1); q[i].t[0][1] = (float)(i >> 1);
    }
    for (int mip = D3DTEXF_NONE; mip <= D3DTEXF_LINEAR; ++mip)
    {
        int wrong = 0;
        IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)one);
        IDirect3DDevice9_SetPixelShader(dev, ps);
        IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, mip);
        IDirect3DDevice9_BeginScene(dev);
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
        IDirect3DDevice9_EndScene(dev);
        IDirect3DDevice9_GetRenderTargetData(dev, rt, back);
        if (FAILED(IDirect3DSurface9_LockRect(back, &lr, NULL, D3DLOCK_READONLY))) { check(0, "lock"); break; }
        for (int y = 0; y < SIDE; ++y)
            for (int x = 0; x < SIDE; ++x)
            {
                const DWORD got = ((const DWORD *)((const char *)lr.pBits + y * lr.Pitch))[x];
                if (got != colour && ++wrong == 1) printf("  mip filter %d gives %08lx instead of %08lx\n", mip, got, colour);
            }
        IDirect3DSurface9_UnlockRect(back);
        check(!wrong, "colour");
    }
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DTexture9_Release(one);
    IDirect3DPixelShader9_Release(ps);
}

/* A shader that reads all 16 samplers, each with a texture of its own colour */
static void all_samplers(void)
{
#define DCL_SN(n) OP(31u, 2u), 0x90000000u, DST(S, n, XYZW)
/* Two groups of eight: a texture read into a used register starts a new phase. */
#define TEX_S(r, n) OP(66u, 3u), DST(R, r, XYZW), SRC(T, 0, SAME), SRC(S, n, SAME)
#define ADD_S(r, n) MAD(DST(R, 0, XYZW), SRC(R, r, SAME), SRC(C, n, SAME), SRC(R, 0, SAME))
#define GROUP(n) TEX_S(1, n), TEX_S(2, n + 1), TEX_S(3, n + 2), TEX_S(4, n + 3), \
                 TEX_S(5, n + 4), TEX_S(6, n + 5), TEX_S(7, n + 6), TEX_S(8, n + 7), \
                 ADD_S(1, n), ADD_S(2, n + 1), ADD_S(3, n + 2), ADD_S(4, n + 3), \
                 ADD_S(5, n + 4), ADD_S(6, n + 5), ADD_S(7, n + 6), ADD_S(8, n + 7)
    static const DWORD code[] = {
        0xffff0200, DCL_T(0), DCL_SN(0), DCL_SN(1), DCL_SN(2), DCL_SN(3), DCL_SN(4), DCL_SN(5), DCL_SN(6), DCL_SN(7),
        DCL_SN(8), DCL_SN(9), DCL_SN(10), DCL_SN(11), DCL_SN(12), DCL_SN(13), DCL_SN(14), DCL_SN(15),
        MOV(DST(R, 0, XYZW), SRC(C, 16, SAME)),
        GROUP(0), GROUP(8),
        MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END};
    struct { float x, y, z, w, t[5][4]; } q[4] = {{0}};
    IDirect3DTexture9 *tex[16] = {0};
    IDirect3DPixelShader9 *ps = NULL;
    D3DLOCKED_RECT lr;
    what = "16 samplers";
    IDirect3DDevice9_CreatePixelShader(dev, code, &ps);
    check(ps != NULL, "create");
    if (!ps) return;
    for (int i = 0; i < 16; ++i)
    {
        IDirect3DDevice9_CreateTexture(dev, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex[i], NULL);
        IDirect3DTexture9_LockRect(tex[i], 0, &lr, NULL, 0);
        *(DWORD *)lr.pBits = 0xff000000 | (i * 16 + 8) << 16 | (255 - i * 9) << 8 | (i * 57 & 255);
        IDirect3DTexture9_UnlockRect(tex[i], 0);
        IDirect3DDevice9_SetTexture(dev, i, (IDirect3DBaseTexture9 *)tex[i]);
    }
    for (int i = 0; i < 4; ++i)
    {
        q[i].x = (i & 1 ? SIDE : 0) - 0.5f; q[i].y = (i & 2 ? SIDE : 0) - 0.5f; q[i].w = 1;
        q[i].t[0][0] = q[i].t[0][1] = 0.5f;
    }
    IDirect3DDevice9_SetPixelShader(dev, ps);
    for (int one = 0; one < 16; ++one)
    {
        /* Only one texture has a weight, so a wrong one shows. */
        float weights[17][4] = {{0}};
        const DWORD want = 0xff000000 | (one * 16 + 8) << 16 | (255 - one * 9) << 8 | (one * 57 & 255);
        DWORD got = 0;
        for (int k = 0; k < 4; ++k) weights[one][k] = 1;
        IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, weights[0], 17);
        IDirect3DDevice9_BeginScene(dev);
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
        IDirect3DDevice9_EndScene(dev);
        IDirect3DDevice9_GetRenderTargetData(dev, rt, back);
        if (SUCCEEDED(IDirect3DSurface9_LockRect(back, &lr, NULL, D3DLOCK_READONLY)))
        {
            got = ((const DWORD *)((const char *)lr.pBits + 20 * lr.Pitch))[20];
            IDirect3DSurface9_UnlockRect(back);
        }
        if (got != want) printf("  sampler %d gives %08lx instead of %08lx\n", one, got, want);
        check(got == want, "colour");
    }
    for (int i = 0; i < 16; ++i)
    {
        IDirect3DDevice9_SetTexture(dev, i, NULL);
        IDirect3DTexture9_Release(tex[i]);
    }
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DPixelShader9_Release(ps);
}

/* Fog from the vertex shader next to all eight texture coordinates. The i915
 * has only eight, so fog must not take one of them. */
static void fog_and_eight_coords(void)
{
    enum { V = 1, RAST = 4, OT = 6 };
#define DCL_V(usage, n) OP(31u, 2u), 0x80000000u | (usage), DST(V, n, XYZW)
#define OUT_T(n) MOV(DST(OT, n, XYZW), SRC(C, n, SAME))
#define ADD_T(n) ADD(DST(R, 0, XYZW), SRC(R, 0, SAME), SRC(T, n, SAME))
    static const DWORD vs_code[] = {
        0xfffe0200, DCL_V(0u, 0), DCL_V(5u, 1), MOV(DST(RAST, 0, XYZW), SRC(V, 0, SAME)),
        MOV(DST(RAST, 1, XYZW), SRC(V, 1, SWZ(0, 0, 0, 0))),
        OUT_T(0), OUT_T(1), OUT_T(2), OUT_T(3), OUT_T(4), OUT_T(5), OUT_T(6), OUT_T(7), END};
    static const DWORD ps_code[] = {
        0xffff0200, DCL_T(0), DCL_T(1), DCL_T(2), DCL_T(3), DCL_T(4), DCL_T(5), DCL_T(6), DCL_T(7),
        MOV(DST(R, 0, XYZW), SRC(T, 0, SAME)), ADD_T(1),
        ADD_T(2), ADD_T(3), ADD_T(4), ADD_T(5), ADD_T(6), ADD_T(7), MOV(DST(OC, 0, XYZW), SRC(R, 0, SAME)), END};
    static const float fog_colour[3] = {0x20 / 255.0f, 0x40 / 255.0f, 0xc0 / 255.0f};
    /* Clip coordinates and fog: w and fog grow from left to right. */
    static const float q[4][5] = {{-1, 1, 0, 1, 0}, {4, 4, 0, 4, 1}, {-1, -1, 0, 1, 0}, {4, -4, 0, 4, 1}};
    float coords[8][4], sum[3] = {0};
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    D3DLOCKED_RECT lr;
    int wrong = 0;
    what = "fog and eight coordinates";
    IDirect3DDevice9_CreateVertexShader(dev, vs_code, &vs);
    IDirect3DDevice9_CreatePixelShader(dev, ps_code, &ps);
    check(vs && ps, "create");
    if (!vs || !ps) return;
    for (int i = 0; i < 8; ++i)
    {
        coords[i][0] = (i + 1) / 64.0f; coords[i][1] = (8 - i) / 48.0f; coords[i][2] = (i & 1) / 16.0f; coords[i][3] = 1;
        for (int k = 0; k < 3; ++k) sum[k] += coords[i][k];
    }
    IDirect3DDevice9_SetVertexShader(dev, vs);
    IDirect3DDevice9_SetPixelShader(dev, ps);
    IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, coords[0], 8);
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE1(0));
    IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGCOLOR, 0xff2040c0);
    for (int fog = 0; fog < 2; ++fog)
    {
        IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, fog);
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0x12345678, 1, 0);
        IDirect3DDevice9_BeginScene(dev);
        check(SUCCEEDED(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]))), "draw");
        IDirect3DDevice9_EndScene(dev);
        IDirect3DDevice9_GetRenderTargetData(dev, rt, back);
        if (FAILED(IDirect3DSurface9_LockRect(back, &lr, NULL, D3DLOCK_READONLY))) { check(0, "lock"); break; }
        wrong = 0;
        for (int y = 0; y < SIDE; ++y)
            for (int x = 0; x < SIDE; ++x)
            {
                const DWORD got = ((const DWORD *)((const char *)lr.pBits + y * lr.Pitch))[x];
                const float u = (float)x / SIDE, f = fog ? u / 4 / (1 - u + u / 4) : 1;
                int bad = 0;
                for (int k = 0; k < 3; ++k)
                    if (abs((int)(got >> (16 - 8 * k) & 255) - unorm(f * sum[k] + (1 - f) * fog_colour[k])) > 3) bad = 1;
                if (bad && ++wrong <= 4) printf("  fog %d: %d,%d is %08lx, factor %.3f\n", fog, x, y, got, f);
            }
        IDirect3DSurface9_UnlockRect(back);
        if (wrong) printf("  %d of %d pixels are wrong\n", wrong, SIDE * SIDE);
        check(!wrong, fog ? "pixels with fog" : "pixels without fog");
    }
    IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetVertexShader(dev, NULL);
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DVertexShader9_Release(vs);
    IDirect3DPixelShader9_Release(ps);
}

int main(int argc, char **argv)
{
    static DWORD words[4096];
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3D9 *d3d;
    IDirect3DTexture9 *tex = NULL;
    D3DLOCKED_RECT lr;
    unsigned seed = 1;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 2;
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = pp.BackBufferHeight = SIDE;
    pp.hDeviceWindow = GetDesktopWindow();
    check(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, GetDesktopWindow(),
                                            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)), "CreateDevice");
    if (!dev) return 1;
    IDirect3DDevice9_CreateRenderTarget(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, NULL);
    IDirect3DDevice9_CreateOffscreenPlainSurface(dev, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &back, NULL);
    IDirect3DDevice9_CreateTexture(dev, SIDE, SIDE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL);
    check(rt && back && tex, "surfaces");
    if (!rt || !back || !tex) return 1;
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) { seed = seed * 1103515245u + 12345; texel[y][x] = seed ^ seed >> 13; }
    IDirect3DTexture9_LockRect(tex, 0, &lr, NULL, 0);
    for (int y = 0; y < SIDE; ++y) memcpy((char *)lr.pBits + y * lr.Pitch, texel[y], sizeof(texel[y]));
    IDirect3DTexture9_UnlockRect(tex, 0);
    /* c0 moves by whole texels, the rest are weights */
    for (int i = 0; i < 32; ++i)
        for (int k = 0; k < 4; ++k) consts[i][k] = (float)((i * 5 + k * 3) % 7 + 1) / 32;
    consts[0][0] = 3.0f / SIDE; consts[0][1] = 5.0f / SIDE; consts[0][2] = 0.5f; consts[0][3] = 0.25f;

    IDirect3DDevice9_SetRenderTarget(dev, 0, rt);
    IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_TEX5 | D3DFVF_TEXCOORDSIZE4(0) | D3DFVF_TEXCOORDSIZE4(1) |
                            D3DFVF_TEXCOORDSIZE4(2) | D3DFVF_TEXCOORDSIZE4(3) | D3DFVF_TEXCOORDSIZE4(4));
    for (int i = 0; i < 4; ++i)
    {
        static const char *const names[4] = {"corner -x -y", "corner -x +y", "corner +x -y", "corner +x +y"};
        float keep[4];
        memcpy(keep, consts[1], sizeof(keep));
        for (int k = 0; k < 4; ++k) consts[1][k] = i == k;
        what = names[i]; shader(corners);
        memcpy(consts[1], keep, sizeof(keep));
    }
    what = "four corners"; shader(corners);
    what = "eight reads"; shader(eight);
    large();
    if (argc > 1)
    {
        FILE *f = fopen(argv[1], "rb");
        DWORD n;
        int which = 0;
        check(f != NULL, "shader file");
        while (f && fread(&n, 4, 1, f) == 1 && n <= 4096 && fread(words, 4, n, f) == n)
        {
            char name[40];
            sprintf(name, "shader %d of the file", which++);
            what = name;
            shader(words);
        }
        if (f) fclose(f);
        what = "end";
    }
    single_level();
    all_samplers();
    fog_and_eight_coords();
    IDirect3DTexture9_Release(tex);
    IDirect3DSurface9_Release(rt);
    IDirect3DSurface9_Release(back);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
