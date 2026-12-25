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

// Bytes from one row of a surface to the next. With a multiple of 2048 all rows
// share a few lines of the render cache and blending gets 30 times slower.
// Textures cannot go beyond 8192.
static __inline UINT32 IgfxPitch(UINT32 rowBytes)
{
    const UINT32 pitch = (rowBytes + 63u) & ~63u;
    return pitch < 8192u && !(pitch & 2047u) ? pitch + 64u : pitch;
}

// Debug smoke-test ABI. No pointers, GPU addresses or command data in requests.
#define IGFX_SMOKE_MAGIC 0x46523931u
#define IGFX_SMOKE_FILL 1u
#define IGFX_SMOKE_TRIANGLE 2u
#define IGFX_SMOKE_SIDE 64u
#define IGFX_SMOKE_BLUE 0xFF2864C8u
#define IGFX_SMOKE_BACKGROUND 0xFF102030u

// Scheduled probe v1. Slot zero is null, slot one is the sole writable allocation.
// The kernel generates all GPU instructions and resolves the target at patch time.
#define IGFX_RENDER_MAGIC 0x52473931u
#define IGFX_RENDER_VERSION 1u
#define IGFX_RENDER_SLOT 1u
#define IGFX_RENDER_GUARD 4096u
#define IGFX_RENDER_BYTES (IGFX_SMOKE_SIDE * IGFX_SMOKE_SIDE * 4u)
#define IGFX_RENDER_ALLOCATION (IGFX_RENDER_BYTES + 2u * IGFX_RENDER_GUARD)
typedef struct _IGFX_RENDER_COMMAND
{
    UINT32 Magic;
    UINT32 Version;
    UINT32 Operation;
    UINT32 TargetIndex;
} IGFX_RENDER_COMMAND;

// V2 is the 284-byte prefix (64x64, one primitive). V3 allows a full
// linear fill or 52 state words and up to five inline triangle packets.
#define IGFX_BATCH_V2_BYTES 284u
#define IGFX_BATCH_VERSION 3u
#define IGFX_BATCH_MAX_WORDS 117u
#define IGFX_TARGET_MAX_SIDE 1024u
#define IGFX_TARGET_MAX_BYTES (IGFX_TARGET_MAX_SIDE * IGFX_TARGET_MAX_SIDE * 4u)
#define IGFX_BATCH_RENDER 1u
#define IGFX_BATCH_FILL 4u
typedef struct _IGFX_BATCH_COMMAND
{
    UINT32 Magic, Version, TargetIndex, Usage;
    UINT32 Count, RelocWord;
    UINT32 Words[IGFX_BATCH_MAX_WORDS];
} IGFX_BATCH_COMMAND;

// V4 is a general command stream. The buffer holds this header, WordCount
// command words, then RelocCount relocations in ascending Word order. Address
// words are zero. The kernel copies, validates and patches the stream, and
// appends the batch end itself. Buffer indexes the D3DKMT allocation list.
// Buffers written by the GPU need WriteOperation there and IGFX_EXEC_WRITE here.
#define IGFX_EXEC_VERSION 4u
#define IGFX_EXEC_MAX_WORDS 8192u
#define IGFX_EXEC_MAX_RELOCS 512u
#define IGFX_EXEC_MAX_BUFFERS 256u
#define IGFX_EXEC_WRITE 1u
typedef struct _IGFX_EXEC_COMMAND
{
    UINT32 Magic, Version, WordCount, RelocCount;
} IGFX_EXEC_COMMAND;

typedef struct _IGFX_EXEC_RELOC
{
    UINT32 Word, Buffer, Offset, Flags;
} IGFX_EXEC_RELOC;

// V5 is a V4 stream that does nothing but copy a finished picture into a primary, right
// before a flip to it. This record follows the relocations. The kernel may leave the
// stream out and take the picture from the original later, until something draws into that.
// The original has the size and the format of the primary. Needs IGFX_FEATURE_PICTURES.
#define IGFX_EXEC_PICTURE_VERSION 5u
typedef struct _IGFX_EXEC_PICTURE
{
    UINT32 Original, Primary; // In the allocation list
    UINT32 Pitch, Tiled;      // Of the original. Tiled is 1 for X tiles.
} IGFX_EXEC_PICTURE;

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
    UINT32 Features;     // IGFX_FEATURE_*. Older kernel drivers leave it untouched, so clear it
} IGFX_ADAPTER_INFO;
// Size as programs built before Features was added send it
#define IGFX_ADAPTER_INFO_MIN_SIZE 20u
// For test programs. Older kernel drivers fill in only the first part.
typedef struct _IGFX_ADAPTER_STATS
{
    IGFX_ADAPTER_INFO Info;
    UINT32 Copies;       // Pictures copied for the screen since the driver started
    UINT32 Waits;        // Submissions that waited for a surface to leave the screen
} IGFX_ADAPTER_STATS;
// Command streams may name tiled render targets, depth buffers and textures
#define IGFX_FEATURE_TILES 1u
#define IGFX_FEATURE_PICTURES 2u // Knows IGFX_EXEC_PICTURE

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
    // Primaries only. Windows compares this fraction with the display mode exactly,
    // so 60/1 is not the same as 74250000/1237500.
    UINT32 RefreshNumerator;
    UINT32 RefreshDenominator;
    UINT32 GdiType;      // D3DKMDT_GDISURFACETYPE of a GDI surface, else zero
} IGFX_ALLOCATION_PRIVDATA;
// Without the refresh rate, as programs built before it was added send it
#define IGFX_ALLOC_PRIVDATA_MIN_SIZE 32u

#endif // _IGFX_SHARED_H_
