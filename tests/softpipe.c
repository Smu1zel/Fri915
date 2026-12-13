// MS-PL. Exercise the application-local Mesa WGL DLL without a visible window.
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    WNDCLASSA wc = {0};
    PIXELFORMATDESCRIPTOR pfd = {0};
    unsigned char center[4], corner[4];
    char path[MAX_PATH];
    HMODULE gl = GetModuleHandleA("opengl32.dll");
    if (!gl || !GetModuleFileNameA(gl, path, MAX_PATH)) return 1;
    printf("OpenGL DLL: %s\n", path);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "Fri915SoftpipeCheck";
    if (!RegisterClassA(&wc)) return 1;
    HWND window = CreateWindowA(wc.lpszClassName, "", WS_POPUP, 0, 0, 64, 64,
                                NULL, NULL, wc.hInstance, NULL);
    if (!window) return 1;
    HDC dc = GetDC(window);
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    int fmt = ChoosePixelFormat(dc, &pfd);
    if (!fmt || !SetPixelFormat(dc, fmt, &pfd)) {
        fprintf(stderr, "Pixel format failed (%lu)\n", GetLastError());
        return 1;
    }
    HGLRC ctx = wglCreateContext(dc);
    if (!ctx || !wglMakeCurrent(dc, ctx)) {
        fprintf(stderr, "WGL context failed (%lu)\n", GetLastError());
        return 1;
    }
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("Renderer: %s\nVersion: %s\n", renderer ? renderer : "(none)", glGetString(GL_VERSION));
    glViewport(0, 0, 64, 64);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_TRIANGLES);
    glColor3ub(255, 0, 0); glVertex2f(0, 0.75f);
    glColor3ub(0, 255, 0); glVertex2f(0.75f, -0.75f);
    glColor3ub(0, 0, 255); glVertex2f(-0.75f, -0.75f);
    glEnd();
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
    GLenum err = glGetError();
    printf("Center RGB %u %u %u, corner RGB %u %u %u, GL error 0x%x\n",
           center[0], center[1], center[2], corner[0], corner[1], corner[2], err);
    int ok = renderer && !strcmp(renderer, "softpipe") && !err &&
             center[0] >= 125 && center[0] <= 135 && center[1] >= 60 && center[1] <= 70 &&
             center[2] >= 55 && center[2] <= 65 && !corner[0] && !corner[1] && corner[2] == 255;
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(ctx);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    puts(ok ? "PASS" : "FAIL");
    return ok ? 0 : 2;
}
