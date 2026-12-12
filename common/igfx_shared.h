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

// Debug smoke-test ABI. No pointers, GPU addresses or command data in requests.
#define IGFX_SMOKE_MAGIC 0x46523931u
#define IGFX_SMOKE_FILL 1u
#define IGFX_SMOKE_TRIANGLE 2u
#define IGFX_SMOKE_SIDE 64u
#define IGFX_SMOKE_BLUE 0xFF2864C8u
#define IGFX_SMOKE_BACKGROUND 0xFF102030u
typedef struct _IGFX_SMOKE
{
    UINT32 Magic;
    UINT32 Operation;
    UINT32 Completed;
    UINT32 Pixels[IGFX_SMOKE_SIDE * IGFX_SMOKE_SIDE];
} IGFX_SMOKE;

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
