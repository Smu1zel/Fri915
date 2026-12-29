// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// fri915-vista.dll: "Fri915 display settings" in the menu of the desktop of Windows Vista, which does not
// know the DesktopBackground key of Windows 7. A plain entry of Directory\Background would work without a
// library, but without separator and icon, and it would be in the menu of every folder as well.
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <new>
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")
#ifdef _M_IX86
#pragma comment(linker, "/EXPORT:DllGetClassObject=_DllGetClassObject@12,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow=_DllCanUnloadNow@0,PRIVATE")
#else
#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
#endif

// As in igfxkmd.inf
static const CLSID MenuClass = { 0x2d94c7b1, 0x6e3f, 0x4a08, { 0xb5, 0x1c, 0x83, 0xf9, 0x15, 0xe0, 0xa7, 0x62 } };
static HINSTANCE g_Library;
static LONG g_Objects;

static bool PanelPath(wchar_t (&Path)[MAX_PATH])
{
    const UINT n = GetSystemDirectoryW(Path, MAX_PATH);
    return n && n < MAX_PATH && PathAppendW(Path, L"fri915-panel.exe");
}

// The menus of Vista take the transparency of an icon from a bitmap with premultiplied alpha.
static HBITMAP MenuIcon()
{
    const int Width = GetSystemMetrics(SM_CXSMICON), Height = GetSystemMetrics(SM_CYSMICON);
    const HICON Icon = (HICON)LoadImageW(g_Library, L"IDI_PANEL", IMAGE_ICON, Width, Height, LR_DEFAULTCOLOR);
    ICONINFO Parts = {};
    if (!Icon || !GetIconInfo(Icon, &Parts))
    {
        if (Icon) DestroyIcon(Icon);
        return NULL;
    }
    BITMAPINFO Info = {};
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    BYTE* Pixels = NULL;
    const HDC Screen = GetDC(NULL);
    HBITMAP Bitmap = CreateDIBSection(Screen, &Info, DIB_RGB_COLORS, (void**)&Pixels, NULL, 0);
    if (Bitmap && GetDIBits(Screen, Parts.hbmColor, 0, Height, Pixels, &Info, DIB_RGB_COLORS) == Height)
    {
        for (BYTE* p = Pixels; p < Pixels + 4 * Width * Height; p += 4)
            for (int i = 0; i < 3; ++i) p[i] = (BYTE)((p[i] * p[3] + 127) / 255);
    }
    else if (Bitmap)
    {
        DeleteObject(Bitmap);
        Bitmap = NULL;
    }
    ReleaseDC(NULL, Screen);
    if (Parts.hbmColor) DeleteObject(Parts.hbmColor);
    DeleteObject(Parts.hbmMask);
    DestroyIcon(Icon);
    return Bitmap;
}

class MenuEntry : public IShellExtInit, public IContextMenu
{
    LONG m_Count = 1;
    bool m_Desktop = false;
    HBITMAP m_Icon = NULL;
    ~MenuEntry()
    {
        if (m_Icon) DeleteObject(m_Icon);
        InterlockedDecrement(&g_Objects);
    }
public:
    MenuEntry() { InterlockedIncrement(&g_Objects); }

    IFACEMETHODIMP QueryInterface(REFIID Interface, void** Object) override
    {
        static const QITAB Table[] = { QITABENT(MenuEntry, IShellExtInit), QITABENT(MenuEntry, IContextMenu), { 0 } };
        return QISearch(this, Table, Interface, Object);
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_Count); }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        const LONG n = InterlockedDecrement(&m_Count);
        if (!n) delete this;
        return n;
    }

    IFACEMETHODIMP Initialize(PCIDLIST_ABSOLUTE Folder, IDataObject*, HKEY) override
    {
        wchar_t Path[MAX_PATH], Desktop[MAX_PATH];
        m_Desktop = Folder && SHGetPathFromIDListW(Folder, Path) &&
            SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, Desktop) == S_OK && !lstrcmpiW(Path, Desktop);
        return S_OK;
    }

    IFACEMETHODIMP QueryContextMenu(HMENU Menu, UINT Index, UINT First, UINT Last, UINT Flags) override
    {
        wchar_t Path[MAX_PATH], Name[] = L"Fri915 display settings";
        if (!m_Desktop || (Flags & CMF_DEFAULTONLY) || First > Last || !PanelPath(Path) || !PathFileExistsW(Path)) return S_OK;
        if (!m_Icon) m_Icon = MenuIcon();
        MENUITEMINFOW Item = { sizeof(Item) };
        Item.fMask = MIIM_ID | MIIM_STRING | (m_Icon ? MIIM_BITMAP : 0);
        Item.wID = First;
        Item.dwTypeData = Name;
        Item.hbmpItem = m_Icon;
        // Windows removes separators that end up next to each other.
        InsertMenuW(Menu, Index, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
        if (!InsertMenuItemW(Menu, Index + 1, TRUE, &Item)) return HRESULT_FROM_WIN32(GetLastError());
        InsertMenuW(Menu, Index + 2, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 1);
    }

    IFACEMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* Command) override
    {
        wchar_t Path[MAX_PATH];
        if (!IS_INTRESOURCE(Command->lpVerb) || LOWORD(Command->lpVerb)) return E_INVALIDARG;
        if (!PanelPath(Path)) return E_FAIL;
        SHELLEXECUTEINFOW e = { sizeof(e) };
        e.fMask = SEE_MASK_NOASYNC;
        e.hwnd = Command->hwnd;
        e.lpFile = Path;
        e.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&e); // Windows shows errors itself.
        return S_OK;
    }

    IFACEMETHODIMP GetCommandString(UINT_PTR, UINT, UINT*, LPSTR, UINT) override { return E_NOTIMPL; }
};

class MenuFactory : public IClassFactory // Never deleted
{
public:
    IFACEMETHODIMP QueryInterface(REFIID Interface, void** Object) override
    {
        static const QITAB Table[] = { QITABENT(MenuFactory, IClassFactory), { 0 } };
        return QISearch(this, Table, Interface, Object);
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP CreateInstance(IUnknown* Outer, REFIID Interface, void** Object) override
    {
        *Object = NULL;
        if (Outer) return CLASS_E_NOAGGREGATION;
        MenuEntry* const Entry = new (std::nothrow) MenuEntry;
        if (!Entry) return E_OUTOFMEMORY;
        const HRESULT r = Entry->QueryInterface(Interface, Object);
        Entry->Release();
        return r;
    }
    IFACEMETHODIMP LockServer(BOOL Lock) override
    {
        if (Lock) InterlockedIncrement(&g_Objects);
        else InterlockedDecrement(&g_Objects);
        return S_OK;
    }
};

static MenuFactory g_Factory;

STDAPI DllGetClassObject(REFCLSID Class, REFIID Interface, void** Object)
{
    *Object = NULL;
    return Class == MenuClass ? g_Factory.QueryInterface(Interface, Object) : CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow() { return g_Objects ? S_FALSE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE Library, DWORD Reason, void*)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_Library = Library;
        DisableThreadLibraryCalls(Library);
    }
    return TRUE;
}
