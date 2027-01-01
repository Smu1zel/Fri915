/* MS-PL. Does the GPU survive a buffer copy between 3D draws of the same batch?
 *
 *   stream-check [seconds] [seed] [options]
 *
 *   sub | map | copy   only this way to overwrite the vertices. All three take turns otherwise.
 *                        sub   glBufferSubData on a part of the buffer
 *                        map   glMapBufferRange with GL_MAP_INVALIDATE_RANGE_BIT
 *                        copy  glCopyBufferSubData, which always copies with the GPU
 *   flush              glFlush before every copy, so that it never shares a batch with the draw before it
 *   other              copies into a buffer that no draw reads (always with glCopyBufferSubData)
 *   size=N             bytes per copy, a multiple of 64. 1130048 otherwise.
 *   count=N            indices of every draw, a multiple of 3. A mixture of sizes otherwise.
 *
 * Streaming programs overwrite a part of a vertex buffer that the batch being built already uses. Mesa's crocus driver
 * then puts the new vertices into a temporary buffer and lets the 3D engine copy them (crocus_transfer_map,
 * crocus_copy_region, and blorp_buffer_copy). On a Q45, such a copy stopped the GPU when a larger draw came right
 * before it. This program repeats that sequence: draw, overwrite 1130048 bytes, draw, and so on, without a flush.
 *
 * Every draw gets a tile of the window, and its colors say which version of the vertices it must have seen. So a copy
 * that overtakes the draw before it or comes too late for the one after it shows up as a wrong picture. The buffer is
 * also read back and compared now and then.
 *
 * The program ends at the first hang, because Windows stops the PC at the sixth one within a minute. Exit codes: 0 for
 * no failures, 1 for failures or a hang, 2 if it could not start, and 3 if it was stuck for 30 seconds.
 *
 * gcc -O2 -static -o stream-check-32.exe stream-check.c -lopengl32 -lgdi32 -luser32 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    TILE = 64, CELL = 8,           // Pixels. A tile has 64 cells, and each cell is made of two triangles.
    ACROSS = 5, DOWN = 4,
    W = ACROSS * TILE, H = DOWN * TILE,
    CELLS = (TILE / CELL) * (TILE / CELL),
    GROUP = CELLS * 6,             // Vertices of a tile. Draws start at a multiple of it, so at the first cell.
    VERTICES = 65536,              // All that 16-bit indices reach
    ROUNDS = 4,                    // Most copies per frame
    SOURCES = 8,                   // Buffers to copy from
    HANG_MS = 1500, STUCK_MS = 30000
};

// 64 bytes, as in the program that showed the problem. The last two only give the vertex shader something to do.
typedef struct { float place[4], tint[4], work1[4], work2[4]; } VERTEX;

enum { SUB, MAP, COPY, METHODS };
static const char* const methods[METHODS] = {"sub", "map", "copy"};

static VERTEX model[VERTICES];     // What the vertex buffer has to contain
static VERTEX back[VERTICES];
static unsigned char pixels[H][W][4];
static unsigned char want[ACROSS * DOWN][CELLS][3];
static unsigned cells[ACROSS * DOWN]; // How many of them are drawn completely
static unsigned tiles;                // Used in this frame

static unsigned seed = 1, version, checks, failures, copies;
static unsigned newest, newestEnd;    // The vertices that were overwritten last. They all have the same version.
static unsigned copyBytes = 1130048, fixedCount;
static int onlyMethod = -1, flushFirst, otherTarget;
static GLuint vertexBuffer, indexBuffer, otherBuffer, sources[SOURCES];
static GLint tileUniform;
static HDC dc;

static char history[1024];            // The commands of this frame, for the report of a hang
static volatile LONG lastStep;        // When the program moved on last, for the watchdog

#define PROCS(X) \
    X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
    X(PFNGLUNIFORM4FPROC, glUniform4f) X(PFNGLUNIFORM4FVPROC, glUniform4fv) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData) X(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData) \
    X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange) X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer) \
    X(PFNGLCOPYBUFFERSUBDATAPROC, glCopyBufferSubData)
#define DECLARE(type, name) static type p_##name;
PROCS(DECLARE)

static unsigned next(unsigned below)
{
    seed = seed * 1664525 + 1013904223;
    return (seed >> 8) % below;
}

static void note(const char* format, ...)
{
    const size_t used = strlen(history);
    va_list args;
    va_start(args, format);
    vsnprintf(history + used, sizeof(history) - used, format, args);
    va_end(args);
    lastStep = (LONG)GetTickCount();
}

// The driver may wait for the GPU without an end. Only another thread can report that, and TerminateProcess ends the
// program without asking the driver to clean up.
static DWORD WINAPI watchdog(void* unused)
{
    (void)unused;
    for (;;)
    {
        Sleep(500);
        if ((LONG)GetTickCount() - lastStep < STUCK_MS) continue;
        printf("HANG: stuck for %d s after:%s\n", STUCK_MS / 1000, history);
        printf("%u checks, %u failures\n", checks, failures + 1);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    return 0;
}

// Gives the vertices from first on a new version. The color depends on it and on the cell.
static void renew(unsigned first, unsigned n)
{
    static const unsigned char corners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
    unsigned i;
    ++version;
    for (i = first; i < first + n; ++i)
    {
        VERTEX* v = &model[i];
        const unsigned cell = i / 6 % CELLS;
        v->place[0] = (float)((cell % (TILE / CELL) + corners[i % 6][0]) * CELL);
        v->place[1] = (float)((cell / (TILE / CELL) + corners[i % 6][1]) * CELL);
        v->place[2] = 0.5f;
        v->place[3] = 1;
        v->tint[0] = (float)((version * 37 + 11) & 255) / 255;
        v->tint[1] = (float)((version * 91 + 5) & 255) / 255;
        v->tint[2] = (float)(cell * 4) / 255;
        v->tint[3] = 1;
        v->work1[0] = (float)i;
        v->work1[1] = (float)version;
        v->work1[2] = (float)(i & 7);
        v->work1[3] = 1;
        v->work2[0] = v->work2[1] = v->work2[2] = v->work2[3] = (float)(version & 1023) / 1024;
    }
    newest = first;
    newestEnd = first + n;
}

// Draws into the next tile from the vertices that were overwritten last, and remembers what has to be there.
static void draw(void)
{
    // The first four numbers are those of the draws in the recorded batches. The copy after the one with 6 worked, and
    // those after the others did not.
    static const unsigned counts[] = {6, 51, 156, 360, 360, 1500, 6000, 12000};
    const unsigned first = (newest + GROUP - 1) / GROUP * GROUP, room = (newestEnd - first) / 3 * 3;
    unsigned count = fixedCount ? fixedCount : counts[next(ARRAYSIZE(counts))], i, c;
    if (count > room) count = room;
    cells[tiles] = count / 6 < CELLS ? count / 6 : CELLS;
    for (i = 0; i < cells[tiles]; ++i)
        for (c = 0; c < 3; ++c) want[tiles][i][c] = (unsigned char)(model[first + i * 6].tint[c] * 255 + 0.5f);
    p_glUniform4f(tileUniform, (float)(tiles % ACROSS * TILE), (float)(tiles / ACROSS * TILE), 0, 0);
    glDrawElements(GL_TRIANGLES, (GLsizei)count, GL_UNSIGNED_SHORT, (const char*)0 + first * 2);
    ++tiles;
    note(" draw %u,", count);
}

static void overwrite(void)
{
    const unsigned n = copyBytes / sizeof(VERTEX);
    const int method = otherTarget ? COPY : onlyMethod >= 0 ? onlyMethod : (int)next(METHODS);
    // Half of the copies go exactly where the last draw has read, the others anywhere.
    const unsigned first = next(2) && newestEnd - newest == n ? newest : next(VERTICES - n + 1);
    const GLintptr at = (GLintptr)(first * sizeof(VERTEX));
    if (flushFirst) { glFlush(); note(" flush,"); }
    if (!otherTarget) renew(first, n);

    if (method == SUB) p_glBufferSubData(GL_ARRAY_BUFFER, at, copyBytes, &model[first]);
    else if (method == MAP)
    {
        void* to = p_glMapBufferRange(GL_ARRAY_BUFFER, at, copyBytes, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (to) { memcpy(to, &model[first], copyBytes); p_glUnmapBuffer(GL_ARRAY_BUFFER); }
        else { ++failures; puts("FAIL glMapBufferRange"); }
    }
    else
    {
        // A source that the batch does not know yet, as the driver would flush a cache before the copy otherwise
        p_glBindBuffer(GL_COPY_READ_BUFFER, sources[copies % SOURCES]);
        p_glBufferData(GL_COPY_READ_BUFFER, copyBytes, &model[first], GL_STREAM_DRAW);
        if (otherTarget) p_glBindBuffer(GL_COPY_WRITE_BUFFER, otherBuffer);
        p_glCopyBufferSubData(GL_COPY_READ_BUFFER, otherTarget ? GL_COPY_WRITE_BUFFER : GL_ARRAY_BUFFER, 0, at, copyBytes);
    }
    ++copies;
    note(" %s %u to %u,", methods[method], copyBytes, (unsigned)at);
}

// Two pixels of every cell, one for each of its triangles
static void checkPicture(unsigned frame)
{
    unsigned t, i, k, wrong = 0;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (t = 0; t < tiles; ++t)
        for (i = 0; i < cells[t]; ++i)
            for (k = 2; k <= 5; k += 3)
            {
                const unsigned x = t % ACROSS * TILE + i % (TILE / CELL) * CELL + k;
                const unsigned y = t / ACROSS * TILE + i / (TILE / CELL) * CELL + k;
                const unsigned char *p = pixels[y][x], *w = want[t][i];
                if (abs(p[0] - w[0]) <= 1 && abs(p[1] - w[1]) <= 1 && abs(p[2] - w[2]) <= 1) continue;
                if (!wrong++)
                    printf("FAIL frame %u, draw %u, cell %u: %02x%02x%02x, not %02x%02x%02x, after:%s\n", frame, t, i,
                           p[0], p[1], p[2], w[0], w[1], w[2], history);
            }
    if (wrong) printf("     %u wrong pixels\n", wrong);
    failures += wrong != 0;
    ++checks;
}

static void checkData(unsigned frame)
{
    unsigned i, wrong = 0, where = 0;
    p_glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(back), back);
    for (i = 0; i < VERTICES; ++i)
        if (memcmp(&back[i], &model[i], sizeof(VERTEX)) && !wrong++) where = i;
    if (wrong) printf("FAIL frame %u: %u wrong vertices from byte %u on\n", frame, wrong, where * (unsigned)sizeof(VERTEX));
    failures += wrong != 0;
    ++checks;
}

static int shaders(void)
{
    static const char* const text[2] = {
        "#version 120\n"
        "attribute vec4 place, tint, work1, work2; uniform vec4 tile, weights[6]; varying vec4 color;\n"
        "void main() { vec4 s = work1;\n"
        "  for (int i = 0; i < 6; i++) { s = fract(s * weights[i] + work2); s = fract(s.yzwx * weights[i] + s); }\n"
        "  color = tint + s * tile.w;\n" // tile.w is zero, which the compiler does not know.
        "  gl_Position = vec4((tile.xy + place.xy) / vec2(160.0, 128.0) - 1.0, 0.0, 1.0); }\n",
        "#version 120\n"
        "varying vec4 color; void main() { gl_FragColor = color; }\n"};
    static const char* const names[4] = {"place", "tint", "work1", "work2"};
    const GLuint program = p_glCreateProgram();
    float weights[6][4];
    GLint ok;
    int i, j;
    for (i = 0; i < 2; ++i)
    {
        char log[1024] = "";
        const GLuint s = p_glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        p_glShaderSource(s, 1, &text[i], NULL);
        p_glCompileShader(s);
        p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { p_glGetShaderInfoLog(s, sizeof(log), NULL, log); printf("FAIL shader: %s\n", log); return 0; }
        p_glAttachShader(program, s);
    }
    for (i = 0; i < 4; ++i) p_glBindAttribLocation(program, (GLuint)i, names[i]);
    p_glLinkProgram(program);
    p_glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) { puts("FAIL link"); return 0; }
    p_glUseProgram(program);
    for (i = 0; i < 6; ++i) for (j = 0; j < 4; ++j) weights[i][j] = 0.37f + 0.11f * (float)(i + j);
    p_glUniform4fv(p_glGetUniformLocation(program, "weights"), 6, &weights[0][0]);
    tileUniform = p_glGetUniformLocation(program, "tile");
    return 1;
}

static void buffers(void)
{
    static unsigned short order[VERTICES];
    unsigned i;
    for (i = 0; i < VERTICES; ++i) order[i] = (unsigned short)i;
    p_glGenBuffers(1, &vertexBuffer);
    p_glGenBuffers(1, &indexBuffer);
    p_glGenBuffers(1, &otherBuffer);
    p_glGenBuffers(SOURCES, sources);
    p_glBindBuffer(GL_COPY_WRITE_BUFFER, otherBuffer);
    p_glBufferData(GL_COPY_WRITE_BUFFER, sizeof(model), model, GL_DYNAMIC_DRAW);
    p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer);
    p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(order), order, GL_STATIC_DRAW);
    // The driver writes into parts that never had any contents without waiting, and so without a copy. That is why the
    // whole buffer is filled here.
    renew(0, VERTICES);
    p_glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(model), model, GL_DYNAMIC_DRAW);
    for (i = 0; i < 4; ++i)
    {
        p_glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(VERTEX), (const char*)0 + i * 16);
        p_glEnableVertexAttribArray(i);
    }
}

static int window(void)
{
    PIXELFORMATDESCRIPTOR pfd = {.nSize = sizeof(pfd), .nVersion = 1,
                                 .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                 .iPixelType = PFD_TYPE_RGBA, .cColorBits = 32, .cAlphaBits = 8, .cDepthBits = 24,
                                 .cStencilBits = 8};
    WNDCLASSA wc = {.style = CS_OWNDC, .lpfnWndProc = DefWindowProcA, .lpszClassName = "Fri915HangCheck"};
    char path[MAX_PATH] = "";
    const char* renderer;
    HGLRC gl;
    HWND w;
    int format;
    RegisterClassA(&wc);
    w = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "stream-check", WS_POPUP | WS_VISIBLE, 40, 40, W, H, NULL, NULL, NULL, NULL);
    dc = GetDC(w);
    format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) { printf("FAIL pixel format, %lu\n", GetLastError()); return 0; }
    gl = wglCreateContext(dc);
    if (!gl || !wglMakeCurrent(dc, gl)) { printf("FAIL context, %lu\n", GetLastError()); return 0; }
    renderer = (const char*)glGetString(GL_RENDERER);
    if (GetModuleHandleA("igfxicd32.dll")) GetModuleFileNameA(GetModuleHandleA("igfxicd32.dll"), path, sizeof(path));
    printf("%s, OpenGL %s\ndriver: %s\n", renderer, glGetString(GL_VERSION), path);
    if (strstr(renderer, "GDI Generic")) { puts("FAIL this is not the driver of the GPU"); return 0; }
#define LOAD(type, name) p_##name = (type)(void*)wglGetProcAddress(#name); \
    if (!p_##name) { puts("FAIL missing " #name); return 0; }
    PROCS(LOAD)
    return 1;
}

static int arguments(int argc, char** argv, unsigned* seconds)
{
    int i, j, numbers = 0;
    for (i = 1; i < argc; ++i)
    {
        const char* a = argv[i];
        int known = 1;
        if (*a >= '0' && *a <= '9')
        {
            if (numbers++) seed = (unsigned)strtoul(a, NULL, 10);
            else *seconds = (unsigned)strtoul(a, NULL, 10);
        }
        else if (!strcmp(a, "flush")) flushFirst = 1;
        else if (!strcmp(a, "other")) otherTarget = 1;
        else if (!strncmp(a, "size=", 5)) copyBytes = (unsigned)strtoul(a + 5, NULL, 10);
        else if (!strncmp(a, "count=", 6)) fixedCount = (unsigned)strtoul(a + 6, NULL, 10);
        else
        {
            for (known = j = 0; j < METHODS; ++j) if (!strcmp(a, methods[j])) { onlyMethod = j; known = 1; }
        }
        if (!known) return 0;
    }
    // A draw has to find its first cell and at least one complete cell within the overwritten vertices. Overwriting
    // everything would make the driver take a new buffer instead of copying.
    return copyBytes % sizeof(VERTEX) == 0 && copyBytes >= 2 * GROUP * sizeof(VERTEX) && copyBytes < sizeof(model) &&
           fixedCount % 3 == 0;
}

int main(int argc, char** argv)
{
    unsigned seconds = 60, frame = 0, firstSeed;
    DWORD begin, before, took, slowest = 0;
    GLenum error;
    MSG m;
    int hung = 0;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!arguments(argc, argv, &seconds))
    {
        puts("stream-check [seconds] [seed] [sub | map | copy] [flush] [other] [size=N] [count=N]");
        return 2;
    }
    firstSeed = seed;
    lastStep = (LONG)GetTickCount();
    CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    note(" start");
    if (!window() || !shaders()) return 2;
    buffers();
    printf("%u s, seed %u, %s, %u bytes per copy%s%s\n", seconds, firstSeed,
           otherTarget ? methods[COPY] : onlyMethod < 0 ? "all methods" : methods[onlyMethod], copyBytes,
           flushFirst ? ", flush before each copy" : "", otherTarget ? ", into another buffer" : "");

    // With a depth buffer and CLIP, VS, and constants in use, a copy has to change as much state as it did in the game.
    glViewport(0, 0, W, H);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDisable(GL_DITHER);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // The first draw compiles the shaders, which must not count as a hang.
    draw();
    glFinish();

    for (begin = GetTickCount(); GetTickCount() - begin < seconds * 1000; ++frame)
    {
        unsigned rounds = 1 + next(ROUNDS);
        history[0] = 0;
        tiles = 0;
        before = GetTickCount();
        // Reading the last frame has submitted everything, so this draw is the first one of a batch, as it was in two
        // of the three recorded hangs.
        draw();
        while (rounds--)
        {
            overwrite();
            if (!next(8)) overwrite(); // A copy right after another one worked in the recorded batches.
            draw();
        }
        checkPicture(frame);
        if (frame % 16 == 15) checkData(frame);
        took = GetTickCount() - before;
        if (took > slowest) slowest = took;
        error = glGetError();
        if (error) { printf("FAIL frame %u: OpenGL error %x\n", frame, error); ++failures; }
        // Windows resets the GPU after two seconds, and the wait for the picture ends then.
        if (took >= HANG_MS)
        {
            printf("HANG frame %u took %lu ms:%s\n", frame, took, history);
            hung = 1;
            ++failures;
            break;
        }
        if (failures >= 20) { puts("too many failures"); break; }
        if (frame % 32 == 31) SwapBuffers(dc);
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    }
    printf("%u frames, %u copies, slowest frame %lu ms, %s\n", frame, copies, slowest, hung ? "HANG" : "no hang");
    printf("%u checks, %u failures\n", checks, failures);
    // Ending an OpenGL context after a reset may wait for a lost GPU, and everything worth knowing is printed already.
    TerminateProcess(GetCurrentProcess(), failures != 0);
    return 1;
}
