// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// fri915-menu.dll: "Fri915 display settings" in the new menu of the desktop of Windows 11 (22H2 and later).
// That menu ignores the registry and only asks classes of installed app packages, so this library lives in
// fri915-menu.msix. See AppxManifest.xml, and ..\menu.h for who installs it.
#define __WRL_CLASSIC_COM_STRICT__
#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/module.h>
#include <wrl/implements.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
using namespace Microsoft::WRL;

static bool PanelPath(wchar_t (&Path)[MAX_PATH])
{
    const UINT n = GetSystemDirectoryW(Path, MAX_PATH);
    return n && n < MAX_PATH && PathAppendW(Path, L"fri915-panel.exe");
}

class __declspec(uuid("5C0F3A67-94E1-4B7D-8A52-6D1E70F915A4")) MenuEntry : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IExplorerCommand>
{
public:
    IFACEMETHODIMP GetTitle(IShellItemArray*, LPWSTR* Name) override { return SHStrDupW(L"Fri915 display settings", Name); }
    IFACEMETHODIMP GetIcon(IShellItemArray*, LPWSTR* Icon) override
    {
        wchar_t Path[MAX_PATH];
        *Icon = NULL;
        return PanelPath(Path) ? SHStrDupW(Path, Icon) : E_FAIL;
    }
    IFACEMETHODIMP GetToolTip(IShellItemArray*, LPWSTR* Tip) override { *Tip = NULL; return E_NOTIMPL; }
    IFACEMETHODIMP GetCanonicalName(GUID* Name) override { *Name = __uuidof(MenuEntry); return S_OK; }
    IFACEMETHODIMP GetState(IShellItemArray*, BOOL, EXPCMDSTATE* State) override
    {
        wchar_t Path[MAX_PATH]; // The package may outlive the driver.
        *State = PanelPath(Path) && PathFileExistsW(Path) ? ECS_ENABLED : ECS_HIDDEN;
        return S_OK;
    }
    IFACEMETHODIMP Invoke(IShellItemArray*, IBindCtx*) override
    {
        wchar_t Path[MAX_PATH];
        if (!PanelPath(Path)) return E_FAIL;
        SHELLEXECUTEINFOW e = { sizeof(e) };
        e.fMask = SEE_MASK_NOASYNC;
        e.lpFile = Path;
        e.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&e) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    IFACEMETHODIMP GetFlags(EXPCMDFLAGS* Flags) override { *Flags = ECF_DEFAULT; return S_OK; }
    IFACEMETHODIMP EnumSubCommands(IEnumExplorerCommand** List) override { *List = NULL; return E_NOTIMPL; }
};
CoCreatableClass(MenuEntry);

STDAPI DllGetClassObject(REFCLSID Class, REFIID Interface, void** Object) { return Module<InProc>::GetModule().GetClassObject(Class, Interface, Object); }
STDAPI DllCanUnloadNow() { return Module<InProc>::GetModule().GetObjectCount() ? S_FALSE : S_OK; }
