// MS-PL. OpenGL feature check through the public WGL interface.
//   gl-check            every test once, comparing pixels
//   gl-check offline    same drawing without comparisons (see exec-offline.cpp)
//   gl-check gl3        also what needs OpenGL 3
//   gl-check spin 10    lit, textured, depth-tested mesh for ten seconds
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 320, H = 240 };
static HDC dc;
static int offline, failures;
static unsigned char pixels[H][W][4];

#define PROCS(X) \
    X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLUSEPROGRAMPROC, glUseProgram) \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) X(PFNGLUNIFORM4FVPROC, glUniform4fv) \
    X(PFNGLGENFRAMEBUFFERSEXTPROC, glGenFramebuffersEXT) X(PFNGLBINDFRAMEBUFFEREXTPROC, glBindFramebufferEXT) \
    X(PFNGLFRAMEBUFFERTEXTURE2DEXTPROC, glFramebufferTexture2DEXT) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSEXTPROC, glCheckFramebufferStatusEXT) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLBUFFERDATAPROC, glBufferData) X(PFNGLTEXIMAGE3DPROC, glTexImage3D) \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLMULTITEXCOORD2FPROC, glMultiTexCoord2f)
#define DECLARE(type, name) static type p_##name;
PROCS(DECLARE)

static void rect(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(x0, y0, z);
    glTexCoord2f(1, 0); glVertex3f(x1, y0, z);
    glTexCoord2f(1, 1); glVertex3f(x1, y1, z);
    glTexCoord2f(0, 1); glVertex3f(x0, y1, z);
    glEnd();
}

static void reset(void)
{
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    p_glUseProgram(0);
    glPopAttrib();
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glViewport(0, 0, W, H);
    glMatrixMode(GL_TEXTURE); glLoadIdentity();
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glMatrixMode(GL_PROJECTION); glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1); // Pixel coordinates. Larger z is nearer.
    glDisable(GL_DITHER);
    glColor4f(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// Points are x, y, RRGGBB, counted from the bottom left.
static void check(const char* name, const unsigned (*want)[3], int count, int slack)
{
    const GLenum error = glGetError();
    int i, bad = error != 0;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (error) printf("  GL error %x\n", error);
    for (i = 0; !offline && i < count; ++i)
    {
        const unsigned char* p = pixels[want[i][1]][want[i][0]];
        const unsigned c = want[i][2];
        if (abs(p[0] - (int)(c >> 16)) > slack || abs(p[1] - (int)(c >> 8 & 255)) > slack ||
            abs(p[2] - (int)(c & 255)) > slack)
        {
            printf("  %u,%u got %02x%02x%02x want %06x\n", want[i][0], want[i][1], p[0], p[1], p[2], c);
            bad = 1;
        }
    }
    printf("%s %s\n", bad ? "FAIL" : "PASS", name);
    failures += bad;
    SwapBuffers(dc);
}
#define CHECK(name, slack, ...) do { static const unsigned w_[][3] = {__VA_ARGS__}; \
    check(name, w_, sizeof(w_) / sizeof(w_[0]), slack); } while (0)

static GLuint texture(GLenum target, GLenum filter)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static unsigned* solid(int count, unsigned abgr)
{
    static unsigned* data;
    int i;
    data = realloc(data, count * 4);
    for (i = 0; i < count; ++i) data[i] = abgr;
    return data;
}

static GLuint program(const char* vs, const char* fs)
{
    const char* source[2] = {vs, fs};
    const GLenum type[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    GLuint p = p_glCreateProgram();
    GLint ok;
    int i;
    for (i = 0; i < 2; ++i)
    {
        char log[1024] = "";
        GLuint s = p_glCreateShader(type[i]);
        p_glShaderSource(s, 1, &source[i], NULL);
        p_glCompileShader(s);
        p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { p_glGetShaderInfoLog(s, sizeof(log), NULL, log); printf("  shader: %s\n", log); ++failures; }
        p_glAttachShader(p, s);
    }
    p_glLinkProgram(p);
    p_glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { puts("  link failed"); ++failures; }
    p_glUseProgram(p);
    return p;
}

static void test_basic(void)
{
    reset();
    glColor3ub(255, 128, 0);
    rect(40, 40, 120, 120, 0);
    glColor3ub(0, 64, 255);
    glBegin(GL_TRIANGLES); glVertex2f(160, 40); glVertex2f(300, 40); glVertex2f(230, 200); glEnd();
    CHECK("solid shapes", 1, {80, 80, 0xff8000}, {230, 80, 0x0040ff}, {10, 10, 0}, {40, 40, 0xff8000},
          {119, 119, 0xff8000}, {120, 120, 0}, {39, 39, 0});

    reset();
    glEnable(GL_DEPTH_TEST);
    glColor3ub(255, 0, 0); rect(40, 40, 200, 200, .5f);
    glColor3ub(0, 255, 0); rect(100, 100, 280, 220, -.5f); // Behind
    glColor3ub(0, 0, 255); rect(60, 60, 90, 90, .8f);      // In front
    CHECK("depth test", 1, {150, 150, 0xff0000}, {250, 210, 0x00ff00}, {70, 70, 0x0000ff}, {50, 50, 0xff0000});

    reset();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4ub(255, 0, 0, 255); rect(0, 0, 200, 200, 0);
    glColor4ub(0, 0, 255, 128); rect(100, 100, 300, 230, 0);
    CHECK("blending", 2, {50, 50, 0xff0000}, {150, 150, 0x7f0080}, {250, 150, 0x000080});

    reset();
    glEnable(GL_SCISSOR_TEST);
    glScissor(50, 60, 100, 70);
    glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glColor3ub(255, 0, 255); rect(100, 0, W, H, 0);
    CHECK("scissor", 1, {60, 70, 0x00ff00}, {120, 100, 0xff00ff}, {49, 70, 0}, {150, 100, 0}, {60, 130, 0});

    reset();
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(0, 0, 0, 0); rect(100, 80, 200, 160, 0);
    glColorMask(1, 1, 1, 1);
    glStencilFunc(GL_EQUAL, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glColor3ub(255, 255, 0); rect(0, 0, W, H, 0);
    CHECK("stencil and color mask", 1, {150, 120, 0xffff00}, {50, 120, 0}, {150, 40, 0}, {210, 120, 0});

    reset();
    glEnable(GL_CULL_FACE);
    glColor3ub(9, 200, 90); rect(10, 10, 100, 100, 0);
    glFrontFace(GL_CW); rect(110, 10, 200, 100, 0);
    glDisable(GL_CULL_FACE);
    glLineWidth(1); glColor3ub(255, 255, 255);
    glBegin(GL_LINES); glVertex2f(10, 150.5f); glVertex2f(300, 150.5f); glEnd();
    glPointSize(5); glBegin(GL_POINTS); glVertex2f(250.5f, 50.5f); glEnd();
    CHECK("culling, lines and points", 1, {50, 50, 0x09c85a}, {150, 50, 0}, {150, 150, 0xffffff}, {250, 50, 0xffffff});
}

static void test_textures(void)
{
    static unsigned grid[100 * 50];
    int i, face;
    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    for (i = 0; i < 100 * 50; ++i)
        grid[i] = 0xff000000u | (unsigned)(i % 100 * 2) | (unsigned)(i / 100 * 4) << 8 | (i / 10 & 1) * 0xff0000u;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 100, 50, 0, GL_RGBA, GL_UNSIGNED_BYTE, grid);
    glEnable(GL_TEXTURE_2D);
    rect(20, 20, 220, 120, 0); // 100x50 at two pixels per texel
    CHECK("texture, 100x50", 2, {30, 30, 0x0a1400}, {60, 40, 0x282800}, {42, 40, 0x1628ff}, {210, 110, 0xbeb4ff}, {230, 60, 0});

    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST_MIPMAP_NEAREST);
    {
        static const unsigned level[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff, 0xffffff00, 0xffff00ff, 0xffffffff};
        for (i = 0; i < 7; ++i)
            glTexImage2D(GL_TEXTURE_2D, i, GL_RGBA8, 64 >> i, 64 >> i, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         solid(4096 >> (2 * i), level[i]));
    }
    glEnable(GL_TEXTURE_2D);
    rect(0, 0, 64, 64, 0); rect(100, 0, 132, 32, 0); rect(150, 0, 166, 16, 0); rect(200, 0, 208, 8, 0);
    CHECK("mipmap levels", 1, {30, 30, 0xff0000}, {110, 10, 0x00ff00}, {155, 5, 0x0000ff}, {203, 3, 0xffff00});

    reset();
    texture(GL_TEXTURE_CUBE_MAP, GL_NEAREST);
    for (face = 0; face < 6; ++face)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA8, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     solid(1024, 0xff000000u | 40u * (face + 1) | (face & 1) * 0xff00u));
    glEnable(GL_TEXTURE_CUBE_MAP);
    for (face = 0; face < 6; ++face)
    {
        float d[3] = {0, 0, 0};
        d[face / 2] = face & 1 ? -1.0f : 1.0f;
        glBegin(GL_QUADS);
        for (i = 0; i < 4; ++i)
        {
            glTexCoord3f(d[0], d[1], d[2]);
            glVertex2f(face * 50.0f + (i == 1 || i == 2) * 40, (i > 1) * 40.0f);
        }
        glEnd();
    }
    CHECK("cube map", 1, {20, 20, 0x280000}, {70, 20, 0x50ff00}, {120, 20, 0x780000}, {170, 20, 0xa0ff00},
          {220, 20, 0xc80000}, {270, 20, 0xf0ff00});

    reset();
    texture(GL_TEXTURE_3D, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    {
        static unsigned volume[8 * 16 * 16];
        for (i = 0; i < 8 * 256; ++i) volume[i] = 0xff000000u | (unsigned)(i / 256 * 30) << 8 | 0xff;
        p_glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 16, 16, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, volume);
    }
    glEnable(GL_TEXTURE_3D);
    glBegin(GL_QUADS);
    glTexCoord3f(0, 0, 0); glVertex2f(0, 0); glTexCoord3f(0, 0, 1); glVertex2f(160, 0);
    glTexCoord3f(1, 1, 1); glVertex2f(160, 50); glTexCoord3f(1, 1, 0); glVertex2f(0, 50);
    glEnd();
    CHECK("3D texture", 1, {10, 25, 0xff0000}, {50, 25, 0xff3c00}, {150, 25, 0xffd200});

    reset();
    for (i = 0; i < 2; ++i)
    {
        p_glActiveTexture(GL_TEXTURE0 + i);
        texture(GL_TEXTURE_2D, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     solid(256, i ? 0xff80ff80 : 0xffff8040));
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    }
    p_glMultiTexCoord2f(GL_TEXTURE1, .5f, .5f);
    rect(10, 10, 100, 100, 0);
    glDisable(GL_TEXTURE_2D);
    p_glActiveTexture(GL_TEXTURE0);
    CHECK("two textures", 2, {50, 50, 0x208080});

    reset();
    glColor3ub(200, 100, 50); rect(0, 0, 64, 64, 0);
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, 64, 64, 0);
    glColor3ub(255, 255, 255);
    glEnable(GL_TEXTURE_2D);
    rect(100, 100, 164, 164, 0);
    CHECK("copy screen to texture", 1, {130, 130, 0xc86432}, {180, 130, 0});

    // More texture memory than one batch may reference
    reset();
    glEnable(GL_TEXTURE_2D);
    for (i = 0; i < 12; ++i)
    {
        texture(GL_TEXTURE_2D, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2048, 2048, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     solid(2048 * 2048, 0xff000000u | (20 * i + 10)));
        rect(i * 25.0f, 0, i * 25.0f + 20, 20, 0);
    }
    CHECK("192 MB of textures", 1, {10, 10, 0x0a0000}, {135, 10, 0x6e0000}, {285, 10, 0xe60000});
    {
        GLuint names[64];
        for (i = 0; i < 64; ++i) names[i] = i + 1;
        glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteTextures(64, names);
    }
}

static void test_shaders(void)
{
    float c[28][4];
    int i;
    GLuint p;
    reset();
    p = program("varying vec2 v; void main() { v = gl_Vertex.xy; gl_Position = ftransform(); }",
                "uniform vec4 c[28]; varying vec2 v; void main() { vec4 s = vec4(0.0);"
                "s += c[0]; s += c[9]*2.0; s += c[27]; gl_FragColor = v.x < 100.0 ? s : vec4(v.y / 240.0, 0.25, 1.0, 1.0); }");
    memset(c, 0, sizeof(c));
    for (i = 0; i < 28; ++i) c[i][0] = c[i][3] = .1f;
    c[27][1] = .5f;
    p_glUniform4fv(p_glGetUniformLocation(p, "c"), 28, c[0]);
    rect(0, 0, 200, 200, 0);
    CHECK("shader constants and branch", 3, {50, 50, 0x668000}, {150, 120, 0x8040ff}, {250, 50, 0});

    reset();
    program("void main() { gl_FrontColor = vec4(sin(gl_Vertex.x) * 0.0 + 0.5, dot(gl_Normal, vec3(0,0,1)), 0.0, 1.0);"
            "gl_TexCoord[0] = gl_MultiTexCoord0; gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex; }",
            "void main() { vec2 d = gl_TexCoord[0].xy - 0.5; if (dot(d, d) > 0.25) discard; gl_FragColor = gl_Color; }");
    glNormal3f(0, 0, 1);
    rect(50, 50, 150, 150, 0);
    CHECK("vertex shader and discard", 2, {100, 100, 0x80ff00}, {53, 53, 0}, {100, 53, 0x80ff00});

    // One shared constant with many others, before and after a dependent texture
    // read. The driver keeps copies of constants, which end with a texture phase.
    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(256, 0xff0040ff));
    p = program("varying vec4 v; void main() { v = vec4(gl_Vertex.xy / 200.0, 0.5, 2.0); gl_Position = ftransform(); }",
                "uniform vec4 c[28]; uniform sampler2D t; varying vec4 v; void main() { vec4 s = vec4(0.0);"
                "s += c[1] * c[0].x + c[2] * c[0].y; s += c[3] * c[0].x; s += c[4] * c[0].x; s += c[5] * c[26].z;"
                "vec4 a = texture2D(t, v.xy / v.w + c[6].xy * c[0].x); vec4 b = texture2D(t, a.xy + c[7].xy * c[0].x);"
                "s += b * c[8] * c[0].x; s += c[9] * c[0].y; s += c[10] * c[26].z; s += c[11] * -c[0].xxyy;"
                "s += c[18] * c[2].yyyy;" // Constants 16 apart
                "gl_FragColor = s; }");
    for (i = 0; i < 28; ++i) { c[i][0] = i * .01f; c[i][1] = .2f - i * .005f; c[i][2] = (i & 3) * .05f; c[i][3] = .1f; }
    c[0][0] = .5f; c[0][1] = 2; c[26][2] = 1.5f; c[8][0] = c[8][1] = 1;
    p_glUniform4fv(p_glGetUniformLocation(p, "c"), 28, c[0]);
    rect(0, 0, 200, 200, 0);
    {
        // The same sum on the CPU. The texture is 1.0, 0.25, 0.0, 1.0 everywhere.
        static const float texel[] = {1, 64 / 255.0f, 0, 1};
        unsigned want[1][3] = {{100, 100, 0}};
        for (i = 0; i < 3; ++i)
        {
            float s = c[1][i] * .5f + c[2][i] * 2 + (c[3][i] + c[4][i]) * .5f + c[5][i] * 1.5f + texel[i] * c[8][i] * .5f +
                      c[9][i] * 2 + c[10][i] * 1.5f - c[11][i] * (i < 2 ? .5f : 2) + c[18][i] * c[2][1];
            s = s < 0 ? 0 : s > 1 ? 1 : s;
            want[0][2] = want[0][2] << 8 | (unsigned)(s * 255 + .5f);
        }
        printf("  expecting %06x\n", want[0][2]);
        check("constants reused across texture phases", (const unsigned(*)[3])want, 1, 3);
    }

    // Percentage-closer filtering with 12 taps, like the GPU Caps soft shadows
    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    {
        static unsigned depth[64 * 64];
        for (i = 0; i < 64 * 64; ++i) depth[i] = i % 64 < 32 ? 0x40000000u : 0xc0000000u;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 64, 64, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, depth);
    }
    p = program("varying vec4 v; void main() { v = vec4(gl_Vertex.xy / 100.0, 1.0, 2.0); gl_Position = ftransform(); }",
                "uniform sampler2DShadow t; uniform float r; varying vec4 v; vec2 k[12]; void main() {"
                "k[0] = vec2(.61, -.61); k[1] = vec2(-.04, .17); k[2] = vec2(.79, -.29); k[3] = vec2(.49, .64);"
                "k[4] = vec2(.02, .42); k[5] = vec2(-.27, -.81); k[6] = vec2(-.66, -.70); k[7] = vec2(-.10, .97);"
                "k[8] = vec2(.14, .06); k[9] = vec2(.32, -.66); k[10] = vec2(-.29, -.09); k[11] = vec2(.21, -.88);"
                "float s = 0.0; for (int i = 0; i < 12; i++) s += shadow2D(t, v.xyz / v.w + vec3(k[i] * r, 0.0)).x;"
                "gl_FragColor = vec4(s / 12.0, 1.0, 0.0, 1.0); }");
    {
        const float r = .01f;
        ((PFNGLUNIFORM1FVPROC)(void*)wglGetProcAddress("glUniform1fv"))(p_glGetUniformLocation(p, "r"), 1, &r);
    }
    rect(0, 0, 200, 200, 0);
    CHECK("12-tap shadow", 2, {40, 100, 0x00ff00}, {160, 100, 0xffff00}, {250, 100, 0});
}

static void test_targets(void)
{
    GLuint fb, color, depth;
    reset();
    p_glGenFramebuffersEXT(1, &fb);
    color = texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    p_glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, color, 0);
    if (p_glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) { puts("FAIL color target"); ++failures; }
    glViewport(0, 0, 128, 128);
    glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT);
    glColor3ub(255, 200, 0); rect(0, 0, W / 2, H / 2, 0);
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glViewport(0, 0, W, H);
    glColor3ub(255, 255, 255);
    glEnable(GL_TEXTURE_2D);
    rect(100, 50, 228, 178, 0);
    CHECK("render to texture", 1, {120, 70, 0xffc800}, {200, 150, 0x0000ff}, {50, 50, 0});

    // Depth-only target that is larger than the color target before it
    reset();
    depth = texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 512, 512, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glClear(GL_COLOR_BUFFER_BIT);
    p_glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, 0, 0);
    p_glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, depth, 0);
    glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
    if (p_glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) { puts("FAIL depth target"); ++failures; }
    glViewport(0, 0, 512, 512);
    glEnable(GL_DEPTH_TEST);
    glClear(GL_DEPTH_BUFFER_BIT);
    rect(0, 0, W / 2, H, 0); // Depth 0.5 on the left half
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glViewport(0, 0, W, H);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);
    rect(0, 0, W, H, 0);
    CHECK("depth texture target", 2, {60, 120, 0x808080}, {260, 120, 0xffffff});
    glBindTexture(GL_TEXTURE_2D, 0);
}

static float* mesh;
static unsigned* indices;
enum { GRID = 200 };

static void make_mesh(void)
{
    int x, y, n = 0;
    mesh = malloc((GRID + 1) * (GRID + 1) * 8 * sizeof(float));
    indices = malloc(GRID * GRID * 6 * sizeof(unsigned));
    for (y = 0; y <= GRID; ++y) for (x = 0; x <= GRID; ++x)
    {
        // A torus: texture coordinate, normal, position
        const float a = x * 6.2831853f / GRID, b = y * 6.2831853f / GRID;
        float* v = mesh + (y * (GRID + 1) + x) * 8;
        v[0] = x * 4.0f / GRID; v[1] = y * 2.0f / GRID;
        v[2] = cosf(a) * cosf(b); v[3] = sinf(a) * cosf(b); v[4] = sinf(b);
        v[5] = cosf(a) * (1 + .4f * cosf(b)); v[6] = sinf(a) * (1 + .4f * cosf(b)); v[7] = .4f * sinf(b);
    }
    for (y = 0; y < GRID; ++y) for (x = 0; x < GRID; ++x)
    {
        const unsigned i = y * (GRID + 1) + x;
        indices[n++] = i; indices[n++] = i + 1; indices[n++] = i + GRID + 1;
        indices[n++] = i + 1; indices[n++] = i + GRID + 2; indices[n++] = i + GRID + 1;
    }
}

static void draw_mesh(float angle, int step)
{
    static const float light[] = {.3f, .5f, 1, 0};
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glFrustum(-.4, .4, -.3, .3, 1, 10);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity(); glTranslatef(0, 0, -4.5f);
    glLightfv(GL_LIGHT0, GL_POSITION, light);
    glRotatef(angle, 1, .6f, .2f);
    glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glEnable(GL_NORMALIZE);
    glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE);
    glInterleavedArrays(GL_T2F_N3F_V3F, 0, mesh);
    glDrawElements(GL_TRIANGLES, GRID * GRID * 6 / step, GL_UNSIGNED_INT, indices);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY); glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

// Vertex shaders that read textures. Each strip gets the color that its vertices read.
static void strip(int n, float s, float t, float r, float q)
{
    glTexCoord4f(s, t, r, q);
    glVertex2f(n * 20.f, 0); glVertex2f(n * 20.f + 20, 0); glVertex2f(n * 20.f + 20, 200); glVertex2f(n * 20.f, 200);
}

static GLuint vertex_reader(const char* declaration, const char* expression)
{
    char vs[600];
    sprintf(vs, "%s varying vec4 c; void main() { vec4 v = gl_MultiTexCoord0; c = %s; gl_Position = ftransform(); }",
            declaration, expression);
    return program(vs, "varying vec4 c; void main() { gl_FragColor = c; }");
}

static void test_vertex_textures(void)
{
    static const unsigned four[4] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff}; // Red, green, blue, white
    static const float border[4] = {1, 0, 1, 1};
    unsigned big[16], depth[2] = {0x40000000u, 0xc0000000u};
    GLint units = 0;
    GLuint t, fb;
    int i;

    glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &units);
    printf("vertex texture units: %d\n", units);
    if (!units && strstr((const char*)glGetString(GL_VERSION), "Mesa 25.1")) { puts("skipped: branch 25.1 has none"); return; }
    if (units < 4) { puts("FAIL no vertex textures"); ++failures; return; }

    reset();
    t = texture(GL_TEXTURE_2D, GL_NEAREST_MIPMAP_LINEAR);
    for (i = 0; i < 16; ++i) big[i] = four[(i & 2) / 2 + (i & 8) / 4];
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, big);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(4, 0xff00ffff));
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(1, 0xffffff00));
    vertex_reader("uniform sampler2D t;", "texture2DLod(t, v.xy, v.z)");
    glBegin(GL_QUADS);
    strip(0, .1f, .1f, 0, 1); strip(1, .9f, .1f, 0, 1); strip(2, .1f, .9f, 0, 1); strip(3, .9f, .9f, 0, 1);
    strip(4, .5f, .5f, 1, 1); strip(5, .5f, .5f, 2, 1); strip(6, .5f, .5f, 9, 1); strip(7, .1f, .1f, .5f, 1);
    strip(8, 7.f, -7.f, 0, 1); strip(9, .1f, .1f, -3, 1);
    glEnd();
    CHECK("vertex texture, nearest and levels", 1, {10, 100, 0xff0000}, {30, 100, 0x00ff00}, {50, 100, 0x0000ff},
          {70, 100, 0xffffff}, {90, 100, 0xffff00}, {110, 100, 0x00ffff}, {130, 100, 0x00ffff}, {150, 100, 0xff8000},
          {170, 100, 0x00ff00}, {190, 100, 0xff0000});

    // The same texture after the processor has changed a part of it, and then the graphics chip
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, solid(1, 0xff204060));
    glBegin(GL_QUADS); strip(0, .1f, .1f, 0, 1); strip(1, .4f, .1f, 0, 1); glEnd();
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, solid(1, 0xff608010));
    glBegin(GL_QUADS); strip(2, .1f, .1f, 0, 1); strip(3, .4f, .1f, 0, 1); glEnd();
    CHECK("vertex texture after updates", 1, {10, 100, 0x604020}, {30, 100, 0xff0000}, {50, 100, 0x604020},
          {70, 100, 0x108060});
    t = texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(64 * 64, 0xff0000ff));
    vertex_reader("uniform sampler2D t;", "texture2DLod(t, v.xy, 0.0)");
    glBegin(GL_QUADS); strip(0, .2f, .5f, 0, 1); strip(1, .8f, .5f, 0, 1); glEnd();
    p_glGenFramebuffersEXT(1, &fb);
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, t, 0);
    glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glBindTexture(GL_TEXTURE_2D, t);
    glBegin(GL_QUADS); strip(2, .2f, .5f, 0, 1); strip(3, .8f, .5f, 0, 1); glEnd();
    {
        GLint now;
        glGetIntegerv(GL_CURRENT_PROGRAM, &now);
        p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
        p_glUseProgram(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glViewport(0, 0, 64, 64);
        glColor3f(0, 0, 1); rect(W / 2, 0, W, H, 0);
        glViewport(0, 0, W, H);
        p_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        glBindTexture(GL_TEXTURE_2D, t);
        p_glUseProgram(now);
    }
    glBegin(GL_QUADS); strip(4, .2f, .5f, 0, 1); strip(5, .8f, .5f, 0, 1); glEnd();
    CHECK("vertex texture after rendering into it", 1, {10, 100, 0xff0000}, {30, 100, 0xff0000}, {50, 100, 0x00ff00},
          {70, 100, 0x00ff00}, {90, 100, 0x00ff00}, {110, 100, 0x0000ff});

    reset();
    texture(GL_TEXTURE_2D, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, four); // Red, green
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    vertex_reader("uniform sampler2D t;", "texture2DLod(t, v.xy, 0.0)");
#define WRAP(first, mode) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, mode); glBegin(GL_QUADS); \
    strip(first, .375f, .5f, 0, 1); strip(first + 1, 0, .5f, 0, 1); strip(first + 2, 1.5f, .5f, 0, 1); glEnd()
    WRAP(0, GL_CLAMP_TO_EDGE); WRAP(3, GL_REPEAT); WRAP(6, GL_MIRRORED_REPEAT); WRAP(9, GL_CLAMP_TO_BORDER);
    CHECK("vertex texture, linear and wrapping", 2, {10, 100, 0xbf4000}, {30, 100, 0xff0000}, {50, 100, 0x00ff00},
          {70, 100, 0xbf4000}, {90, 100, 0x808000}, {110, 100, 0x808000},
          {130, 100, 0xbf4000}, {150, 100, 0xff0000}, {170, 100, 0x808000},
          {190, 100, 0xbf4000}, {210, 100, 0xff0080}, {230, 100, 0xff00ff});

    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8_ALPHA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(16, 0x80c08040));
    vertex_reader("uniform sampler2D t;", "texture2DLod(t, v.xy, 0.0).rgab");
    glBegin(GL_QUADS); strip(0, .5f, .5f, 0, 1); glEnd();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB5, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(16, 0xff00ff00));
    glBegin(GL_QUADS); strip(1, .5f, .5f, 0, 1); glEnd();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 solid(16, 0xffff0000));
    glBegin(GL_QUADS); strip(2, .5f, .5f, 0, 1); glEnd();
    CHECK("vertex texture, other formats", 1, {10, 100, 0x404080}, {30, 100, 0x00ffff}, {50, 100, 0x0000ff});

    reset();
    texture(GL_TEXTURE_3D, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    p_glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four);
    vertex_reader("uniform sampler3D t;", "texture3DLod(t, v.xyz, 0.0)");
    glBegin(GL_QUADS);
    strip(0, 0, 0, 0, 1); strip(1, 0, 1, 0, 1); strip(2, 0, 0, 1, 1); strip(3, 0, 1, 1, 1);
    glEnd();
    texture(GL_TEXTURE_CUBE_MAP, GL_NEAREST);
    for (i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     solid(16, 0xff000000u | (i + 1) * 0x20));
    vertex_reader("uniform samplerCube t;", "textureCubeLod(t, v.xyz, 0.0)");
    glBegin(GL_QUADS);
    strip(4, 1, .2f, 0, 1); strip(5, -1, .2f, 0, 1); strip(6, 0, 3, 0, 1); strip(7, 0, -3, 0, 1);
    strip(8, .1f, .1f, 1, 1); strip(9, .1f, .1f, -1, 1);
    glEnd();
    CHECK("vertex texture, 3D and cube", 1, {10, 100, 0xff0000}, {30, 100, 0x00ff00}, {50, 100, 0x0000ff},
          {70, 100, 0xffffff}, {90, 100, 0x200000}, {110, 100, 0x400000}, {130, 100, 0x600000}, {150, 100, 0x800000},
          {170, 100, 0xa00000}, {190, 100, 0xc00000});

    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 2, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, depth);
    vertex_reader("uniform sampler2DShadow t;", "vec4(shadow2DLod(t, v.xyz, 0.0).x, 1.0, 0.0, 1.0)");
    glBegin(GL_QUADS); strip(0, 0, .5f, .5f, 1); strip(1, 1, .5f, .5f, 1); glEnd();
    CHECK("vertex texture, shadow", 1, {10, 100, 0x00ff00}, {30, 100, 0xffff00});

    // Inside a condition and a loop that depend on the vertex
    reset();
    texture(GL_TEXTURE_2D, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four);
    program("uniform sampler2D t; varying vec4 c; void main() { c = vec4(0.0, 0.0, 0.0, 1.0);"
            "for (int i = 0; i < int(gl_MultiTexCoord0.z); i++) c += texture2DLod(t, vec2(0.75, float(i)), 0.0) * 0.25;"
            "if (gl_MultiTexCoord0.x > 0.5) c.xyz = texture2DLod(t, gl_MultiTexCoord0.yx, 0.0).xyz;"
            "gl_Position = ftransform(); }", "varying vec4 c; void main() { gl_FragColor = c; }");
    glBegin(GL_QUADS); strip(0, 0, 0, 0, 1); strip(1, 0, 0, 1, 1); strip(2, 0, 0, 2, 1); strip(3, 1, 0, 2, 1); glEnd();
    CHECK("vertex texture in branches", 2, {10, 100, 0}, {30, 100, 0x004000}, {50, 100, 0x408040}, {70, 100, 0x0000ff});
}

// Needs MESA_GL_VERSION_OVERRIDE=3.0 and MESA_GLSL_VERSION_OVERRIDE=130. Minecraft 1.17 reads its light like this.
static void test_gl3(void)
{
    static const short light[4][2] = {{0, 0}, {240, 0}, {0, 240}, {240, 240}};
    static short corners[16][2];
    unsigned map[256];
    GLuint p, t;
    int i;
    PFNGLVERTEXATTRIBIPOINTERPROC attribute = (PFNGLVERTEXATTRIBIPOINTERPROC)(void*)wglGetProcAddress("glVertexAttribIPointer");
    PFNGLENABLEVERTEXATTRIBARRAYPROC enable = (PFNGLENABLEVERTEXATTRIBARRAYPROC)(void*)wglGetProcAddress("glEnableVertexAttribArray");
    PFNGLBINDATTRIBLOCATIONPROC bind = (PFNGLBINDATTRIBLOCATIONPROC)(void*)wglGetProcAddress("glBindAttribLocation");
    printf("OpenGL %s, GLSL %s\n", glGetString(GL_VERSION), glGetString(GL_SHADING_LANGUAGE_VERSION));
    if (!attribute || !enable || !bind) { puts("FAIL no OpenGL 3"); ++failures; return; }

    reset();
    for (i = 0; i < 256; ++i) map[i] = 0xff000000u | (i & 15) * 17 | (i >> 4) * 17 << 8;
    t = texture(GL_TEXTURE_2D, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, map);
    (void)t;
    p = program("#version 130\nin ivec2 uv; in vec4 at; uniform sampler2D t; out vec4 c; void main() {"
                "c = texelFetch(t, uv / 16, 0) + vec4(0.0, 0.0, float(textureSize(t, 0).x) / 32.0, 0.0);"
                "gl_Position = vec4(at.xy / vec2(160.0, 120.0) - 1.0, 0.0, 1.0); }",
                "#version 130\nin vec4 c; out vec4 color; void main() { color = c; }");
    bind(p, 0, "at"); bind(p, 1, "uv");
    p_glLinkProgram(p); p_glUseProgram(p);
    for (i = 0; i < 4; ++i)
    {
        static short uv[16][2];
        int j;
        for (j = 0; j < 4; ++j)
        {
            corners[i * 4 + j][0] = i * 20 + (j == 1 || j == 2 ? 20 : 0);
            corners[i * 4 + j][1] = j > 1 ? 200 : 0;
            uv[i * 4 + j][0] = light[i][0]; uv[i * 4 + j][1] = light[i][1];
        }
        attribute(1, 2, GL_SHORT, 0, uv);
    }
    ((PFNGLVERTEXATTRIBPOINTERPROC)(void*)wglGetProcAddress("glVertexAttribPointer"))(0, 2, GL_SHORT, 0, 0, corners);
    enable(0); enable(1);
    glDrawArrays(GL_QUADS, 0, 16);
    CHECK("texelFetch with whole numbers", 1, {10, 100, 0x000080}, {30, 100, 0xff0080}, {50, 100, 0x00ff80},
          {70, 100, 0xffff80});
    ((PFNGLDISABLEVERTEXATTRIBARRAYPROC)(void*)wglGetProcAddress("glDisableVertexAttribArray"))(0);
    ((PFNGLDISABLEVERTEXATTRIBARRAYPROC)(void*)wglGetProcAddress("glDisableVertexAttribArray"))(1);
}

static void test_mesh(void)
{
    int x, y, covered = 0;
    reset();
    draw_mesh(0, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) covered += (pixels[y][x][0] | pixels[y][x][1]) != 0;
    // Mesa softpipe draws 40544. Edge rules may differ by a few pixels.
    printf("  torus covers %d pixels\n", covered);
    if (!offline && (abs(covered - 40544) > 100)) { puts("FAIL mesh coverage"); ++failures; }
    CHECK("80,000 triangle mesh", 1, {160, 120, 0}, {2, 2, 0});
}

// CPU time used by this process so far, in milliseconds
static double cpu_ms(double *in_kernel)
{
    FILETIME made, ended;
    ULARGE_INTEGER kernel, user;
    GetProcessTimes(GetCurrentProcess(), &made, &ended, (FILETIME*)&kernel, (FILETIME*)&user);
    *in_kernel = kernel.QuadPart / 1e4;
    return user.QuadPart / 1e4;
}

static void spin(int seconds)
{
    LARGE_INTEGER f, start, now;
    double user, kernel, user_end, kernel_end;
    int frames = 0;
    MSG msg;
    BOOL(WINAPI *interval)(int) = (BOOL(WINAPI*)(int))wglGetProcAddress("wglSwapIntervalEXT");
    if (interval) interval(0); // measure the driver, not the frame limiter
    reset();
    texture(GL_TEXTURE_2D, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 (unsigned[]){0xffffffff, 0xff4080ff, 0xff4080ff, 0xffffffff});
    glEnable(GL_TEXTURE_2D);
    QueryPerformanceFrequency(&f);
    draw_mesh(0, 8); // compile shaders before timing
    glFinish();
    user = cpu_ms(&kernel);
    QueryPerformanceCounter(&start);
    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        glClearColor(.06f, .12f, .19f, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        draw_mesh(frames * 2.0f, 8);
        SwapBuffers(dc);
        ++frames;
        QueryPerformanceCounter(&now);
    } while (now.QuadPart - start.QuadPart < seconds * f.QuadPart && (!offline || frames < 300));
    user_end = cpu_ms(&kernel_end);
    printf("%s spin %d frames, %.1f FPS, CPU per frame %.2f ms user, %.2f ms kernel, GL error %x\n", glGetError() ? "FAIL" : "PASS", frames,
           frames * (double)f.QuadPart / (now.QuadPart - start.QuadPart), (user_end - user) / frames,
           (kernel_end - kernel) / frames, glGetError());
}

int main(int argc, char** argv)
{
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                 PFD_TYPE_RGBA, 32};
    RECT r = {0, 0, W, H};
    char path[MAX_PATH];
    WNDCLASSA wc = {CS_OWNDC, DefWindowProcA};
    HWND w;
    HGLRC gl;
    int format;
    setvbuf(stdout, NULL, _IONBF, 0);
    offline = argc > 1 && !strcmp(argv[1], "offline");
    GetModuleFileNameA(GetModuleHandleA("opengl32.dll"), path, MAX_PATH);
    printf("OpenGL DLL: %s\n", path);
    wc.lpszClassName = "Fri915Check";
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION, FALSE);
    w = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "Fri915 OpenGL check", WS_OVERLAPPED | WS_CAPTION | WS_VISIBLE,
                        offline ? 700 : 200, 100, r.right - r.left, r.bottom - r.top, NULL, NULL, NULL, NULL);
    dc = GetDC(w);
    pfd.cAlphaBits = 8; pfd.cDepthBits = 24; pfd.cStencilBits = 8;
    format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) { printf("FAIL pixel format, %lu\n", GetLastError()); return 1; }
    DescribePixelFormat(dc, format, sizeof(pfd), &pfd);
    printf("format %d, color %d, depth %d, stencil %d, flags %lx\n", format, pfd.cColorBits, pfd.cDepthBits,
           pfd.cStencilBits, pfd.dwFlags);
    gl = wglCreateContext(dc);
    if (!gl || !wglMakeCurrent(dc, gl)) { printf("FAIL context, %lu\n", GetLastError()); return 1; }
    printf("%s\n%s\nOpenGL %s, GLSL %s\n", glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION),
           glGetString(GL_SHADING_LANGUAGE_VERSION));
    // A copy next to this program would be loaded instead of the installed one.
    if (GetModuleFileNameA(GetModuleHandleA("igfxicd32.dll"), path, sizeof(path)) && GetModuleHandleA("igfxicd32.dll"))
        printf("driver: %s\n", path);
#define LOAD(type, name) p_##name = (type)(void*)wglGetProcAddress(#name); \
    if (!p_##name) { puts("FAIL missing " #name); return 1; }
    PROCS(LOAD)
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    make_mesh();
    if (argc > 1 && !strcmp(argv[1], "spin")) spin(argc > 2 ? atoi(argv[2]) : 10);
    else
    {
        test_basic();
        test_textures();
        test_shaders();
        test_targets();
        test_vertex_textures();
        if (argc > 1 && !strcmp(argv[1], "gl3")) test_gl3();
        test_mesh();
        if (offline) spin(5);
        // The window itself, after a final swap
        reset();
        glColor3ub(12, 200, 34); rect(0, 0, W / 2, H, 0);
        SwapBuffers(dc);
        glFinish();
        Sleep(200);
        if (!offline)
        {
            POINT at = {0, 0};
            HDC screen = GetDC(NULL);
            COLORREF a, b;
            ClientToScreen(w, &at);
            a = GetPixel(screen, at.x + 40, at.y + 100);
            b = GetPixel(screen, at.x + 280, at.y + 100);
            if (a != RGB(12, 200, 34) || b) { printf("FAIL window shows %06lx %06lx\n", a, b); ++failures; }
            else puts("PASS window contents");
            ReleaseDC(NULL, screen);
        }
        printf("%s, %d failures\n", failures ? "FAIL" : "PASS all", failures);
    }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(gl);
    DestroyWindow(w);
    return failures != 0;
}
