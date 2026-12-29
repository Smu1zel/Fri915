// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// fri915-vista.dll without Explorer and without installing it: what it adds to the menu of the desktop and
// that it leaves the menu of a folder alone. Without the driver, it must add nothing on the desktop either.
//   cl /EHsc vista-menu-test.cpp && vista-menu-test.exe <path>\fri915-vista.dll
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")

static const CLSID MenuClass = { 0x2d94c7b1, 0x6e3f, 0x4a08, { 0xb5, 0x1c, 0x83, 0xf9, 0x15, 0xe0, 0xa7, 0x62 } };
static int g_Failed;
static void Check(bool Good, const char* What) { printf("%s  %s\n", Good ? "ok  " : "FAIL", What); g_Failed += !Good; }

static int Added(IClassFactory* Factory, PCIDLIST_ABSOLUTE Folder, UINT Flags, bool Look)
{
    IShellExtInit* Init = NULL;
    IContextMenu* Entry = NULL;
    if (FAILED(Factory->CreateInstance(NULL, IID_PPV_ARGS(&Init))) || FAILED(Init->QueryInterface(IID_PPV_ARGS(&Entry)))) return -1;
    Init->Initialize(Folder, NULL, NULL);
    const HMENU Menu = CreatePopupMenu();
    AppendMenuW(Menu, MF_STRING, 1, L"Before");
    AppendMenuW(Menu, MF_STRING, 2, L"After");
    const HRESULT r = Entry->QueryContextMenu(Menu, 1, 100, 200, Flags);
    const int n = GetMenuItemCount(Menu) - 2;
    Check(SUCCEEDED(r) && HRESULT_CODE(r) == (n ? 1 : 0), "result counts the entries");
    if (Look && n == 3)
    {
        wchar_t Name[64] = L"";
        MENUITEMINFOW Item = { sizeof(Item) };
        Item.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
        Item.dwTypeData = Name;
        Item.cch = 64;
        GetMenuItemInfoW(Menu, 2, TRUE, &Item);
        Check((GetMenuState(Menu, 1, MF_BYPOSITION) & MF_SEPARATOR) != 0, "separator above");
        Check((GetMenuState(Menu, 3, MF_BYPOSITION) & MF_SEPARATOR) != 0, "separator below");
        Check(!wcscmp(Name, L"Fri915 display settings") && Item.wID == 100, "name and number");
        DIBSECTION Icon = {};
        const bool Got = Item.hbmpItem && GetObjectW(Item.hbmpItem, sizeof(Icon), &Icon) == sizeof(Icon);
        Check(Got && Icon.dsBm.bmWidth == GetSystemMetrics(SM_CXSMICON) && Icon.dsBm.bmBitsPixel == 32, "icon");
        int Clear = 0, Solid = 0, Wrong = 0;
        for (int i = 0; Got && i < Icon.dsBm.bmWidth * Icon.dsBm.bmHeight; ++i)
        {
            const BYTE* p = (BYTE*)Icon.dsBm.bmBits + 4 * i;
            Clear += !p[3];
            Solid += p[3] == 255;
            Wrong += p[0] > p[3] || p[1] > p[3] || p[2] > p[3];
        }
        printf("      %d clear and %d solid pixels\n", Clear, Solid);
        Check(Clear && Solid && !Wrong, "transparency of the icon");
        CMINVOKECOMMANDINFO Command = { sizeof(Command) };
        Command.lpVerb = "other";
        Check(FAILED(Entry->InvokeCommand(&Command)), "ignores the commands of others");
    }
    DestroyMenu(Menu);
    Entry->Release();
    Init->Release();
    return n;
}

int wmain(int Count, wchar_t** Text)
{
    CoInitialize(NULL);
    const HMODULE Library = Count > 1 ? LoadLibraryW(Text[1]) : NULL;
    const auto Get = Library ? (HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**))GetProcAddress(Library, "DllGetClassObject") : NULL;
    const auto Unload = Library ? (HRESULT(STDAPICALLTYPE*)())GetProcAddress(Library, "DllCanUnloadNow") : NULL;
    IClassFactory* Factory = NULL;
    if (!Get || !Unload || FAILED(Get(MenuClass, IID_PPV_ARGS(&Factory)))) { puts("FAIL  cannot load it"); return 1; }
    void* None = NULL;
    Check(Get(IID_IUnknown, IID_IUnknown, &None) == CLASS_E_CLASSNOTAVAILABLE, "no other class");

    wchar_t Path[MAX_PATH];
    GetSystemDirectoryW(Path, MAX_PATH);
    PathAppendW(Path, L"fri915-panel.exe");
    const bool Driver = PathFileExistsW(Path) != FALSE;
    PIDLIST_ABSOLUTE Root = NULL, Desktop = NULL, Windows = NULL;
    SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &Root);
    SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOPDIRECTORY, &Desktop);
    SHGetSpecialFolderLocation(NULL, CSIDL_WINDOWS, &Windows);
    printf("      fri915-panel.exe is %sinstalled\n", Driver ? "" : "not ");
    Check(Added(Factory, Root, CMF_NORMAL, true) == (Driver ? 3 : 0), "desktop");
    Check(Added(Factory, Desktop, CMF_NORMAL, false) == (Driver ? 3 : 0), "folder of the desktop");
    Check(Added(Factory, Windows, CMF_NORMAL, false) == 0, "nothing in another folder");
    Check(Added(Factory, NULL, CMF_NORMAL, false) == 0, "nothing without a folder");
    Check(Added(Factory, Root, CMF_DEFAULTONLY, false) == 0, "nothing for a double click");
    Factory->Release();
    Check(Unload() == S_OK, "can be unloaded");
    printf("%d failed\n", g_Failed);
    return g_Failed != 0;
}
