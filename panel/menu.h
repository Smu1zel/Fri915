// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Puts "Fri915 display settings" into the new menu of the desktop of Windows 11. An INF can only copy
// fri915-menu.msix, and a package belongs to a user, so a copy of this program installs it: at the first
// logon after a new version (see Active Setup in igfxkmd.inf), or when the panel opens before that.
#pragma once
#include <windows.h>
#include <shlwapi.h>
#include <roapi.h>
#include <windows.management.deployment.h>
#include <string>
#include "saturation.h"

#define MENU_SWITCH L"/menu"
#define MENU_VERSION L"1,0,0,0" // As in menu\AppxManifest.xml and igfxkmd.inf

#ifndef FRI915_PANEL_DEMO

inline std::wstring MenuPackage()
{
    const std::wstring Own = OwnPath();
    return Own.substr(0, Own.rfind(L'\\') + 1) + L"fri915-menu.msix";
}

inline HRESULT InstallMenu()
{
    namespace F = ABI::Windows::Foundation;
    namespace D = ABI::Windows::Management::Deployment;
    // Windows 7 has none of these.
    const HMODULE Library = LoadLibraryW(L"combase.dll");
    const auto Start = Library ? (decltype(&RoInitialize))GetProcAddress(Library, "RoInitialize") : NULL;
    const auto Create = Library ? (decltype(&RoActivateInstance))GetProcAddress(Library, "RoActivateInstance") : NULL;
    const auto Factory = Library ? (decltype(&RoGetActivationFactory))GetProcAddress(Library, "RoGetActivationFactory") : NULL;
    const auto Refer = Library ? (decltype(&WindowsCreateStringReference))GetProcAddress(Library, "WindowsCreateStringReference") : NULL;
    if (!Start || !Create || !Factory || !Refer) return E_NOTIMPL;

    static const wchar_t ManagerClass[] = L"Windows.Management.Deployment.PackageManager", UriClass[] = L"Windows.Foundation.Uri";
    wchar_t Url[2 * MAX_PATH] = L"";
    DWORD Length = ARRAYSIZE(Url);
    HSTRING_HEADER Headers[3];
    HSTRING Manager = NULL, Uri = NULL, Path = NULL;
    IInspectable* Object = NULL;
    D::IPackageManager* Packages = NULL;
    F::IUriRuntimeClassFactory* Uris = NULL;
    F::IUriRuntimeClass* File = NULL;
    __FIAsyncOperationWithProgress_2_Windows__CManagement__CDeployment__CDeploymentResult_Windows__CManagement__CDeployment__CDeploymentProgress* Work = NULL;
    IAsyncInfo* Info = NULL;
    D::IDeploymentResult* Result = NULL;
    HRESULT r = Start(RO_INIT_MULTITHREADED);
    if (r >= 0) r = UrlCreateFromPathW(MenuPackage().c_str(), Url, &Length, 0);
    if (r >= 0) r = Refer(ManagerClass, ARRAYSIZE(ManagerClass) - 1, &Headers[0], &Manager);
    if (r >= 0) r = Refer(UriClass, ARRAYSIZE(UriClass) - 1, &Headers[1], &Uri);
    if (r >= 0) r = Refer(Url, (UINT32)wcslen(Url), &Headers[2], &Path);
    if (r >= 0) r = Factory(Uri, __uuidof(F::IUriRuntimeClassFactory), (void**)&Uris);
    if (r >= 0) r = Uris->CreateUri(Path, &File);
    if (r >= 0) r = Create(Manager, &Object);
    if (r >= 0) r = Object->QueryInterface(__uuidof(D::IPackageManager), (void**)&Packages);
    if (r >= 0) r = Packages->AddPackageAsync(File, NULL, D::DeploymentOptions_None, &Work);
    if (r >= 0) r = Work->QueryInterface(__uuidof(IAsyncInfo), (void**)&Info);
    AsyncStatus Status = AsyncStatus::Started;
    for (int i = 0; r >= 0 && i < 1200 && (r = Info->get_Status(&Status)) >= 0 && Status == AsyncStatus::Started; ++i) Sleep(100);
    if (r >= 0) r = Status == AsyncStatus::Started ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : Work->GetResults(&Result);
    HRESULT Why = S_OK;
    if (r >= 0 && Result && Result->get_ExtendedErrorCode(&Why) >= 0) r = Why;
    if (r >= 0 && Status != AsyncStatus::Completed) r = E_FAIL;
    IUnknown* const All[] = { Result, Info, Work, Packages, Object, File, Uris };
    for (IUnknown* p : All) if (p) p->Release();
    // Once. Whoever removes it from Windows wants it gone.
    if (r >= 0) RegSetKeyValueW(HKEY_CURRENT_USER, SaturationKey, L"Menu", REG_SZ, MENU_VERSION, sizeof(MENU_VERSION));
    return r;
}

// Does not wait. Windows would hold up the logon meanwhile.
inline void PrepareMenu()
{
    wchar_t Have[32] = L"";
    DWORD Size = sizeof(Have);
    RegGetValueW(HKEY_CURRENT_USER, SaturationKey, L"Menu", RRF_RT_REG_SZ, NULL, Have, &Size);
    if (!wcscmp(Have, MENU_VERSION) || !PathFileExistsW(MenuPackage().c_str())) return;
    RTL_OSVERSIONINFOW v = { sizeof(v) };
    const auto Ask = (LONG(WINAPI*)(RTL_OSVERSIONINFOW*))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!Ask || Ask(&v) || v.dwBuildNumber < 22621) return;
    std::wstring Line = L"\"" + OwnPath() + L"\" " MENU_SWITCH L" now";
    STARTUPINFOW Start = { sizeof(Start) };
    PROCESS_INFORMATION p;
    if (!CreateProcessW(NULL, &Line[0], NULL, NULL, FALSE, 0, NULL, NULL, &Start, &p)) return;
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
}

#endif
