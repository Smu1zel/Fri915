/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    igfxumd32.c

Abstract:

    Minimal stub D3D9 User-Mode Display Driver (WDDM 1.1) for Milestone 2.
    Logs KMD/UMD handshake and declines HW 3D device creation so Windows 8.1
    DWM falls back cleanly to WARP while Full WDDM 1.1 KMD bring-up proceeds.

--*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <d3d9types.h>
#include <d3dumddi.h>
#include "igfx_shared.h"

typedef struct _IGFX_UMD_ADAPTER
{
    HANDLE            hRuntimeAdapter;
    IGFX_ADAPTER_INFO AdapterInfo;
} IGFX_UMD_ADAPTER;

static void UmdLog(const char* fmt, ...)
{
    char buf[256];
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
    va_end(args);
    OutputDebugStringA(buf);
}

static HRESULT APIENTRY IgfxGetCaps(
    _In_ HANDLE hAdapter,
    _Inout_ CONST D3DDDIARG_GETCAPS* pData)
{
    (void)hAdapter;
    if (pData == NULL)
    {
        return E_INVALIDARG;
    }

    UmdLog("[igfxumd] GetCaps(Type=%d, DataSize=%u)\n", (int)pData->Type, (unsigned)pData->DataSize);
    return E_NOTIMPL;
}

static HRESULT APIENTRY IgfxCreateDevice(
    _In_ HANDLE hAdapter,
    _Inout_ D3DDDIARG_CREATEDEVICE* pCreateData)
{
    (void)hAdapter;
    (void)pCreateData;
    UmdLog("[igfxumd] CreateDevice called -> declining (WARP fallback for Milestone 2)\n");
    return E_FAIL;
}

static HRESULT APIENTRY IgfxCloseAdapter(_In_ HANDLE hAdapter)
{
    UmdLog("[igfxumd] CloseAdapter(%p)\n", hAdapter);
    if (hAdapter != NULL)
    {
        HeapFree(GetProcessHeap(), 0, hAdapter);
    }
    return S_OK;
}

HRESULT APIENTRY OpenAdapter(_Inout_ D3DDDIARG_OPENADAPTER* pOpenData)
{
    if (pOpenData == NULL || pOpenData->pAdapterFuncs == NULL)
    {
        return E_INVALIDARG;
    }

    UmdLog("[igfxumd] OpenAdapter(Interface=0x%X, Version=0x%X)\n",
           pOpenData->Interface, pOpenData->Version);

    IGFX_UMD_ADAPTER* Adapter = (IGFX_UMD_ADAPTER*)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(IGFX_UMD_ADAPTER));
    if (Adapter == NULL)
    {
        return E_OUTOFMEMORY;
    }

    Adapter->hRuntimeAdapter = pOpenData->hAdapter;

    if (pOpenData->pAdapterCallbacks != NULL &&
        pOpenData->pAdapterCallbacks->pfnQueryAdapterInfoCb != NULL)
    {
        D3DDDICB_QUERYADAPTERINFO QueryInfo;
        ZeroMemory(&QueryInfo, sizeof(QueryInfo));
        QueryInfo.pPrivateDriverData = &Adapter->AdapterInfo;
        QueryInfo.PrivateDriverDataSize = sizeof(Adapter->AdapterInfo);

        HRESULT hr = pOpenData->pAdapterCallbacks->pfnQueryAdapterInfoCb(
            pOpenData->hAdapter, &QueryInfo);
        if (SUCCEEDED(hr))
        {
            UmdLog("[igfxumd] KMD AdapterInfo: VEN_%04X&DEV_%04X Rev=0x%02X Gen=%u Aperture=%u MB\n",
                   Adapter->AdapterInfo.VendorId,
                   Adapter->AdapterInfo.DeviceId,
                   Adapter->AdapterInfo.RevisionId,
                   Adapter->AdapterInfo.Generation,
                   Adapter->AdapterInfo.ApertureSize / (1024 * 1024));
        }
    }

    pOpenData->hAdapter = (HANDLE)Adapter;
    pOpenData->pAdapterFuncs->pfnGetCaps = IgfxGetCaps;
    pOpenData->pAdapterFuncs->pfnCreateDevice = IgfxCreateDevice;
    pOpenData->pAdapterFuncs->pfnCloseAdapter = IgfxCloseAdapter;
    pOpenData->DriverVersion = D3D_UMD_INTERFACE_VERSION_WIN7;

    return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    (void)hinstDLL;
    (void)lpvReserved;
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
