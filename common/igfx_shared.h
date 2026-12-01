/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    igfx_shared.h

Abstract:

    Shared definitions between the kernel-mode display miniport (igfxkmd.sys)
    and user-mode display drivers (igfxumd32.dll / Mesa WDDM winsys).

--*/

#ifndef _IGFX_SHARED_H_
#define _IGFX_SHARED_H_

#define IGFX_ALLOC_PRIVDATA_MAGIC   0x49474658u // 'IGFX'

typedef struct _IGFX_ADAPTER_INFO
{
    UINT32 VendorId;
    UINT32 DeviceId;
    UINT32 RevisionId;
    UINT32 Generation;
    UINT32 ApertureSize;
} IGFX_ADAPTER_INFO;

typedef struct _IGFX_ALLOCATION_PRIVDATA
{
    UINT32 Magic;
    UINT32 Width;
    UINT32 Height;
    UINT32 Pitch;
    UINT32 BitsPerPixel;
    UINT32 Format;       // D3DDDIFORMAT
    UINT32 Size;         // Page-aligned byte size
    UINT32 IsPrimary;
} IGFX_ALLOCATION_PRIVDATA;

#endif // _IGFX_SHARED_H_
