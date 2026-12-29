/* MS-PL. Which programs get a Direct3D 11 device from the driver. WinUI 3 does not work on
 * feature level 9_1: from Windows 11 (build 22000) on its programs must not get one, so
 * that Windows draws them in software. Everybody else must.
 * The driver knows WinUI by the names of its DLLs, so this loads others with these names. */
#define COBJMACROS
#include <initguid.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>
#pragma warning(disable: 4201) /* In d3d11.h */
#include <d3d11.h>

static int failures, checks;
static void expect(int ok, const char *when, const char *what, unsigned long value)
{
   checks++;
   if (!ok) { failures++; printf("FAIL %s: %s: %08lx\n", when, what, value); }
   fflush(stdout);
}

static HRESULT create(D3D_DRIVER_TYPE type)
{
   const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_9_3, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1};
   ID3D11Device *d = NULL;
   const HRESULT hr = D3D11CreateDevice(NULL, type, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3,
                                        D3D11_SDK_VERSION, &d, NULL, NULL);
   if (d) ID3D11Device_Release(d);
   return hr;
}

static void look(const char *when, int hardware)
{
   HRESULT hr = create(D3D_DRIVER_TYPE_HARDWARE);
   expect(SUCCEEDED(hr) == hardware, when, hardware ? "Direct3D 11 has no device" : "Direct3D 11 has a device", hr);
   hr = create(D3D_DRIVER_TYPE_WARP);
   expect(SUCCEEDED(hr), when, "no software device", hr);
   /* Direct3D 9 cannot draw in software. It must always work. */
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *d = NULL;
   D3DPRESENT_PARAMETERS pp = {0};
   pp.Windowed = TRUE;
   pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
   pp.BackBufferWidth = pp.BackBufferHeight = 64;
   pp.BackBufferFormat = D3DFMT_X8R8G8B8;
   const HWND w = CreateWindowA("STATIC", "winui-check", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
   hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &d) : E_FAIL;
   expect(SUCCEEDED(hr), when, "Direct3D 9 has no device", hr);
   if (d) IDirect3DDevice9_Release(d);
   if (d3d) IDirect3D9_Release(d3d);
   DestroyWindow(w);
}

static char folder[MAX_PATH];
static HMODULE load(const char *name)
{
   char from[MAX_PATH], to[MAX_PATH + 64];
   GetSystemDirectoryA(from, sizeof(from) - 16);
   strcat_s(from, sizeof(from), "\\version.dll");
   sprintf_s(to, sizeof(to), "%s\\%s", folder, name);
   const HMODULE m = CopyFileA(from, to, FALSE) ? LoadLibraryA(to) : NULL;
   expect(m && GetModuleHandleA(name) == m, name, "not loaded", GetLastError());
   return m;
}

static void unload(HMODULE m, const char *name)
{
   char path[MAX_PATH + 64];
   if (m) FreeLibrary(m);
   sprintf_s(path, sizeof(path), "%s\\%s", folder, name);
   DeleteFileA(path);
}

int main(void)
{
   OSVERSIONINFOW v = {sizeof(v)};
   LONG (WINAPI *get)(OSVERSIONINFOW *) =
      (LONG (WINAPI *)(OSVERSIONINFOW *))(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
   if (get) get(&v);
   const int windows10 = v.dwBuildNumber < 22000;
   GetTempPathA(sizeof(folder) - 32, folder);
   sprintf_s(folder + strlen(folder), 32, "winui-check-%lu", GetCurrentProcessId());
   CreateDirectoryA(folder, NULL);

   static const char xaml[] = "Microsoft.UI.Xaml.dll", sdk[] = "Microsoft.Internal.FrameworkUdk.dll",
                     compositor[] = "dcompi.dll";
   look("an ordinary program", 1);
   const HMODULE a = load(xaml);
   look("WinUI 2", 1);
   const HMODULE b = load(sdk);
   look("WinUI 3", windows10);
   unload(a, xaml);
   look("Windows App SDK without an interface", 1);
   const HMODULE c = load(compositor);
   look("the compositor of WinUI 3 alone", windows10);
   unload(b, sdk);
   unload(c, compositor);
   look("afterwards", 1);
   RemoveDirectoryA(folder);
   printf("winui-check, Windows build %lu: %d checks, %d failures\n", v.dwBuildNumber, checks, failures);
   return failures != 0;
}
