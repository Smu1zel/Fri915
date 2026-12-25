// SPDX-License-Identifier: MIT
// Tests the store for compiled vertex shaders. It runs itself again for every
// case, with a folder of its own in place of %LOCALAPPDATA%.
//   shader-check            as a normal user, or elevated: the store must stay unused
// gcc -O2 -Wall -static shader-check.c -o shader-check.exe -ld3d9 -luser32 -ladvapi32
#include <windows.h>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SHADERS = 12 };
static int checks, failures;
static char folder[MAX_PATH], store[3 * MAX_PATH];

static void check(int ok, const char *text)
{
   checks++;
   if (!ok) failures++;
   printf("%s  %s\n", ok ? "ok  " : "FAIL", text);
}

// Shader i adds c0 i times to c1. Exit code: wrong pixels * 65536 + milliseconds.
static int draw(void)
{
   const DWORD dest = 0x800f0000, all = 0x80e40000;
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   HWND window = CreateWindowA("static", "", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
   D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window,
                               .BackBufferWidth = 64, .BackBufferHeight = 64, .BackBufferFormat = D3DFMT_X8R8G8B8};
   IDirect3DDevice9 *dev;
   IDirect3DSurface9 *target, *copy;
   IDirect3DVertexDeclaration9 *decl;
   const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
   const float corners[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {-1, -1, 0, 1}, {1, -1, 0, 1}};
   const float constants[2][4] = {{16 / 255.f, 8 / 255.f, 4 / 255.f, 0}, {10 / 255.f, 20 / 255.f, 30 / 255.f, 1}};
   LARGE_INTEGER a, b, f;
   int wrong = 0;
   if (!d3d || FAILED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev)) ||
       FAILED(IDirect3DDevice9_CreateRenderTarget(dev, 64, 64, D3DFMT_X8R8G8B8, 0, 0, FALSE, &target, NULL)) ||
       FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, 64, 64, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL)) ||
       FAILED(IDirect3DDevice9_CreateVertexDeclaration(dev, elements, &decl))) return 999 << 16;
   IDirect3DDevice9_SetRenderTarget(dev, 0, target);
   IDirect3DDevice9_SetVertexDeclaration(dev, decl);
   IDirect3DDevice9_SetVertexShaderConstantF(dev, 0, constants[0], 2);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
   IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
   IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&a);
   for (int i = 0; i < SHADERS; i++) {
      DWORD code[128], n = 0;
      IDirect3DVertexShader9 *vs;
      D3DLOCKED_RECT r;
      code[n++] = D3DVS_VERSION(2, 0);
      code[n++] = 0x0200001f, code[n++] = 0x80000000, code[n++] = 0x900f0000;    // dcl_position v0
      code[n++] = 0x02000001, code[n++] = 0xc00f0000, code[n++] = 0x90e40000;    // mov oPos, v0
      code[n++] = 0x02000001, code[n++] = dest, code[n++] = 0xa0e40001;          // mov r0, c1
      for (int k = 0; k < i; k++)
         code[n++] = 0x03000002, code[n++] = dest, code[n++] = all, code[n++] = 0xa0e40000; // add r0, r0, c0
      code[n++] = 0x02000001, code[n++] = 0xd00f0000, code[n++] = all;           // mov oD0, r0
      code[n++] = 0x0000ffff;
      if (FAILED(IDirect3DDevice9_CreateVertexShader(dev, code, &vs))) { wrong++; continue; }
      IDirect3DDevice9_SetVertexShader(dev, vs);
      IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff, 1, 0);
      IDirect3DDevice9_BeginScene(dev);
      IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, corners, sizeof(corners[0]));
      IDirect3DDevice9_EndScene(dev);
      if (FAILED(IDirect3DDevice9_GetRenderTargetData(dev, target, copy)) ||
          FAILED(IDirect3DSurface9_LockRect(copy, &r, NULL, D3DLOCK_READONLY))) { wrong++; continue; }
      const DWORD got = ((DWORD *)((char *)r.pBits + 40 * r.Pitch))[20] & 0xffffff;
      const int want[3] = {30 + 4 * i, 20 + 8 * i, 10 + 16 * i};
      for (int c = 0; c < 3; c++)
         if (abs((int)(got >> 8 * c & 255) - want[c]) > 1) { wrong++; break; }
      IDirect3DSurface9_UnlockRect(copy);
      IDirect3DVertexShader9_Release(vs);
   }
   QueryPerformanceCounter(&b);
   return wrong << 16 | (int)((b.QuadPart - a.QuadPart) * 1000 / f.QuadPart);
}

static HANDLE start(void)
{
   char self[MAX_PATH], line[MAX_PATH + 16];
   STARTUPINFOA si = {.cb = sizeof(si)};
   PROCESS_INFORMATION pi;
   GetModuleFileNameA(NULL, self, sizeof(self));
   snprintf(line, sizeof(line), "\"%s\" draw", self);
   if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return NULL;
   CloseHandle(pi.hThread);
   return pi.hProcess;
}

static int finish(HANDLE process, const char *text)
{
   char line[200];
   DWORD code = 999 << 16;
   if (process && WaitForSingleObject(process, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
   snprintf(line, sizeof(line), "%s: pixels are right (%lu wrong, %lu ms)", text, code >> 16, code & 0xffff);
   check(code < 0x10000, line);
   return code & 0xffff;
}

static int run(const char *text) { return finish(start(), text); }

static int find_store(void)
{
   char path[2 * MAX_PATH];
   WIN32_FIND_DATAA f;
   int n = 0;
   snprintf(path, sizeof(path), "%s\\Fri915\\*.shaders", folder);
   HANDLE h = FindFirstFileA(path, &f);
   if (h == INVALID_HANDLE_VALUE) return 0;
   do n++, snprintf(store, sizeof(store), "%s\\Fri915\\%s", folder, f.cFileName); while (FindNextFileA(h, &f));
   FindClose(h);
   return n;
}

static uint8_t *load(size_t *size)
{
   FILE *f = fopen(store, "rb");
   uint8_t *data = calloc(1, 1 << 20);
   *size = f ? fread(data, 1, 1 << 20, f) : 0;
   if (f) fclose(f);
   return data;
}

static void save(const void *data, size_t size)
{
   FILE *f = fopen(store, "wb");
   if (f) fwrite(data, 1, size, f), fclose(f);
}

// Header of 28 bytes, then key of 20 bytes, size, checksum and the code
static int records(const uint8_t *data, size_t size)
{
   size_t at = 28;
   int n = 0;
   while (at + 28 <= size) {
      uint32_t bytes;
      memcpy(&bytes, data + at + 20, 4);
      at += 28 + bytes;
      n++;
   }
   return at == size ? n : -1;
}

static int same(const uint8_t *good, size_t size)
{
   size_t now;
   uint8_t *data = load(&now);
   const int ok = now == size && !memcmp(data, good, size);
   free(data);
   return ok;
}

static int is_elevated(void)
{
   HANDLE token;
   TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
   DWORD size;
   OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
   GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
   CloseHandle(token);
   return type == TokenElevationTypeFull;
}

static void clean(void)
{
   char path[2 * MAX_PATH];
   while (find_store() && DeleteFileA(store)) {}
   snprintf(path, sizeof(path), "%s\\Fri915", folder);
   RemoveDirectoryA(path);
}

int main(int argc, char **argv)
{
   char temp[MAX_PATH - 48], path[2 * MAX_PATH];
   size_t size, now;
   if (argc > 1 && !strcmp(argv[1], "draw")) return draw();
   setvbuf(stdout, NULL, _IONBF, 0);
   GetTempPathA(sizeof(temp), temp);
   snprintf(folder, sizeof(folder), "%sfri915-shader-check-%lu", temp, GetCurrentProcessId());
   CreateDirectoryA(folder, NULL);
   SetEnvironmentVariableA("LOCALAPPDATA", folder);
   SetEnvironmentVariableA("FRI915_SHADER_CACHE", NULL);
   SetEnvironmentVariableA("DRAW_LLVM_THREAD", "0"); // draw() deletes shaders before a thread is done

   if (is_elevated()) {
      run("elevated");
      check(find_store() == 0, "elevated: no store");
   } else {
      const int cold = run("empty store");
      if (!find_store()) { // 8.14.1.24 and later compile without LLVM and keep nothing
         clean();
         RemoveDirectoryA(folder);
         printf("no store in this driver, only the pixels were checked: %d failures\n", failures);
         return failures != 0;
      }
      check(find_store() == 1, "one file");
      uint8_t *good = load(&size), *bad = malloc(size + 1);
      check(records(good, size) >= SHADERS, "all shaders are in it");
      const int warm = run("filled store");
      check(same(good, size), "filled store: nothing added");
      check(warm * 3 < cold, "filled store: at least three times as fast");

      SetEnvironmentVariableA("FRI915_SHADER_CACHE", "0");
      check(run("switched off") > 2 * warm, "switched off: compiles");
      SetEnvironmentVariableA("FRI915_SHADER_CACHE", NULL);

      memcpy(bad, good, size);
      for (size_t at = 28; at < size;) { // One wrong bit in each shader
         uint32_t bytes;
         memcpy(&bytes, bad + at + 20, 4);
         bad[at + 28 + bytes / 2] ^= 1;
         at += 28 + bytes;
      }
      save(bad, size);
      run("wrong bits");
      check(same(good, size), "wrong bits: repaired");

      memcpy(bad, good, size);
      memset(bad + 28 + 20, 0xff, 4);
      save(bad, size);
      run("impossible size");
      check(same(good, size), "impossible size: repaired");

      save(good, size - 7);
      run("cut off");
      check(same(good, size), "cut off: repaired");

      memcpy(bad, good, size);
      bad[8] ^= 1;
      save(bad, size);
      run("other driver");
      check(same(good, size), "other driver: written again");

      memset(bad, 0, size);
      save(bad, size);
      run("zeros");
      check(same(good, size), "zeros: written again");

      save(bad, 0);
      run("no content");
      check(same(good, size), "no content: written again");

      DeleteFileA(store);
      HANDLE two[2] = {start(), start()};
      finish(two[0], "two at once, first");
      finish(two[1], "two at once, second");
      free(good);
      good = load(&now);
      check(records(good, now) >= SHADERS, "two at once: the file is whole");
      run("after two at once");
      check(same(good, now), "after two at once: nothing added");
      free(good);
      free(bad);

      // Nine more files of 8 MB, one too many. The oldest is in use.
      clean();
      HANDLE used = INVALID_HANDLE_VALUE;
      snprintf(path, sizeof(path), "%s\\Fri915", folder);
      CreateDirectoryA(path, NULL);
      for (int i = 0; i < 9; i++) {
         FILETIME time = {i, 28000000};
         snprintf(path, sizeof(path), "%s\\Fri915\\old%d.shaders", folder, i);
         HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
         SetFilePointer(h, 8 << 20, NULL, FILE_BEGIN);
         SetEndOfFile(h);
         SetFileTime(h, NULL, NULL, &time);
         if (i) CloseHandle(h);
         else used = h;
      }
      run("full folder");
      check(find_store() == 9, "full folder: one old file is gone");
      snprintf(path, sizeof(path), "%s\\Fri915\\old1.shaders", folder);
      check(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES, "full folder: it is the oldest that is not in use");
      CloseHandle(used);

      clean();
      snprintf(path, sizeof(path), "%s\\Fri915", folder);
      fclose(fopen(path, "wb"));
      run("folder cannot be made");
      DeleteFileA(path);
   }
   clean();
   RemoveDirectoryA(folder);
   printf("Shader store%s: %d checks, %d failures\n", is_elevated() ? ", elevated" : "", checks, failures);
   return failures != 0;
}
