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
// The original has the size and the format of the primary. The pitch of a tiled one is a power of two, or on Gen 4
// any multiple of 512. Needs IGFX_FEATURE_PICTURES.
#define IGFX_EXEC_PICTURE_VERSION 5u
typedef struct _IGFX_EXEC_PICTURE
{
    UINT32 Original, Primary; // In the allocation list
    UINT32 Pitch, Tiled;      // Of the original. Tiled is 1 for X tiles.
} IGFX_EXEC_PICTURE;

// V7 is for Gen 4 and 5, whose commands point to tables in memory. The first CommandWords of the words are
// commands and the rest are those tables. The kernel copies both, so programs can reuse their memory at
// once. Word counts through both. A relocation to buffer IGFX_EXEC_STATE names an offset in the tables.
// This record follows the relocations. Needs IGFX_FEATURE_STATE. V4 streams work there as well.
#define IGFX_EXEC_STATE_VERSION 7u
#define IGFX_EXEC_STATE 0xFFFFFFFFu
#define IGFX_EXEC_STATE_MAX_WORDS 32768u  // Of both together
#define IGFX_EXEC_STATE_MAX_PART 16384u   // Of either
#define IGFX_EXEC_STATE_MAX_RELOCS 4096u
#define IGFX_EXEC_STATE_MAX_BUFFERS 1024u
typedef struct _IGFX_EXEC_TABLES
{
    UINT32 CommandWords;
} IGFX_EXEC_TABLES;

// V8 is for the bitstream engine of the 4 series, which reads the slices of an H.264 or VC-1 picture. It has the format of
// V4 with the limits of V7, without tables. The stream runs beside earlier work of the 3D engine, but later work
// waits for it. So whatever it writes to must not be in use any more. It writes the commands that draw the
// macroblocks into a buffer, and a V7 stream can end with a jump to them. Needs IGFX_FEATURE_BITSTREAM.
//
// Damaged slices can stop the engine for good. The first IGFX_EXEC_BITSTREAM_START words are therefore a stream of their
// own, which only runs after that has happened: the same picture without any slices, so that the engine makes up all of
// its macroblocks. It ends with MI_BATCH_BUFFER_END, and zeros fill the rest. The picture itself follows. For VC-1, that
// first stream does nothing.
#define IGFX_EXEC_BITSTREAM_VERSION 8u
#define IGFX_EXEC_BITSTREAM_START 192u

// V6 decodes MPEG-2 macroblocks into three 8-bit planes, with the residuals already
// transformed. The stream holds only GEN3_MPEG_* commands and no relocations. This record
// follows it and the kernel builds all other state from it. Needs IGFX_FEATURE_VIDEO.
#define IGFX_EXEC_VIDEO_VERSION 6u
#define GEN3_MPEG_SET_ORIGIN 0x7E800000u // Column << 8 | row of the next macroblock
#define GEN3_MPEG_INTRA 0x7E080000u      // With all six blocks
#define GEN3_MPEG_FIELD_DCT 0x20u
#define GEN3_MPEG_MACROBLOCK 0x7E880000u // Plus the number of vectors: 0, 2 or 4
typedef struct _IGFX_EXEC_PLANES
{
    UINT32 Buffer, Offset[3]; // In the allocation list, and of Y, Cb and Cr
} IGFX_EXEC_PLANES;

typedef struct _IGFX_EXEC_VIDEO
{
    UINT32 Width, Height; // Of the frame in macroblocks, also for a field
    UINT32 Pitch;         // Of all planes
    UINT32 Flags;         // IGFX_VIDEO_*
    IGFX_EXEC_PLANES Target, Forward, Backward; // Name the target again for a missing reference
    UINT32 Residual, ResidualOffset; // Coded blocks one after another
} IGFX_EXEC_VIDEO;
#define IGFX_VIDEO_TOP 1u        // Decode one field
#define IGFX_VIDEO_BOTTOM 2u
#define IGFX_VIDEO_FRAME 3u
#define IGFX_VIDEO_TYPE_SHIFT 2u // 1 for I pictures, 2 for P and 3 for B
#define IGFX_VIDEO_TOP_FIRST 16u
#define IGFX_VIDEO_INTRA8 32u    // Residuals are 8 bits instead of 16
#define IGFX_VIDEO_FLAGS 63u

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
#define IGFX_FEATURE_VIDEO 4u // Knows IGFX_EXEC_VIDEO
#define IGFX_FEATURE_OVERLAY 8u
#define IGFX_FEATURE_SCALED 16u // The screen may show a scaled copy, made whenever the GPU draws
#define IGFX_FEATURE_STATE 32u // Knows IGFX_EXEC_STATE_VERSION
#define IGFX_FEATURE_MEDIA 64u // Streams with tables may use the media pipeline to decode MPEG-2
#define IGFX_FEATURE_BITSTREAM 128u // Knows IGFX_EXEC_BITSTREAM_VERSION, and media streams for H.264
// Gen 4 and 5: how the memory controller mixes address bits into bit 6 of tiled surfaces, which a processor that
// reads them has to do as well. IGFX_SWIZZLE_* for X tiles and, four bits further, for Y tiles.
#define IGFX_FEATURE_SWIZZLE_SHIFT 8u
#define IGFX_SWIZZLE_NONE 0u
#define IGFX_SWIZZLE_9 1u
#define IGFX_SWIZZLE_9_10 2u
#define IGFX_SWIZZLE_9_11 3u
#define IGFX_SWIZZLE_9_10_11 4u
#define IGFX_SWIZZLE_UNKNOWN 5u // Or it depends on physical addresses
#define IGFX_FEATURE_VC1 65536u // Streams for the bitstream engine and the media pipeline may also decode VC-1
// The surfaces that Windows keeps for windows may have tiles (IGFX_ALLOCATION_PRIVDATA.Tiled says so), and a present may
// come from an allocation with tiles. No primary has any. Only Gen 4 reports this so far.
#define IGFX_FEATURE_TILED_WINDOWS 131072u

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
    UINT32 Overlay;      // May be shown as an IGFX_OVERLAY
    UINT32 Tiled;        // 1 for X tiles, which need IGFX_FEATURE_TILED_WINDOWS. Pitch is then a multiple of 512.
} IGFX_ALLOCATION_PRIVDATA;
// Without the refresh rate, as programs built before it was added send it
#define IGFX_ALLOC_PRIVDATA_MIN_SIZE 32u

// The hardware overlay shows a surface on top of the picture without changing it. Private data
// of the overlay functions. Needs IGFX_FEATURE_OVERLAY and an allocation made for it.
#define IGFX_OVERLAY_MAGIC 0x4F474658u
#define IGFX_OVERLAY_YUY2 0u
#define IGFX_OVERLAY_UYVY 1u
#define IGFX_OVERLAY_PLANAR 2u     // Color planes with half the width and height
#define IGFX_OVERLAY_RGB32 3u
#define IGFX_OVERLAY_KEY 1u        // Only where the picture has this color
#define IGFX_OVERLAY_TOP 2u        // Every other row, for interlaced films
#define IGFX_OVERLAY_BOTTOM 4u
typedef struct _IGFX_OVERLAY
{
    UINT32 Magic, Format, Flags;
    UINT32 Width, Height;       // Of the surface
    UINT32 Pitch, ColorPitch;
    UINT32 OffsetU, OffsetV;
    UINT32 Key;                 // X8R8G8B8 or R5G6B5, like the picture
    UINT32 Luma, Chroma;        // Contrast << 18 | brightness, and sine << 16 | cosine of the hue
} IGFX_OVERLAY;

// Settings of a monitor, for fri915-panel.exe. Private data of D3DKMTEscape, both ways.
#define IGFX_DISPLAY_MAGIC 0x44464658u
#define IGFX_DISPLAY_VERSION 5u
#define IGFX_DISPLAY_GET 0u
#define IGFX_DISPLAY_SET 1u  // Settings, Tv, Saving and Colors, until the driver starts again. Only for administrators.
#define IGFX_DISPLAY_SAVE 2u // Keeps what is set now. Only for administrators.

// A signal and the desktop in it. The active part of the signal includes the black borders, which
// lie between it and the desktop. All horizontal numbers except HTotal, HSyncStart and HSyncEnd are even.
#define IGFX_TIMING_HSYNC_POSITIVE 1u
#define IGFX_TIMING_VSYNC_POSITIVE 2u
#define IGFX_TIMING_INTERLACED 4u // Two fields with every second line. The numbers count the lines of both, and VTotal is odd.
typedef struct _IGFX_TIMING
{
    UINT32 ClockKHz, Flags;
    UINT16 HActive, HSyncStart, HSyncEnd, HTotal;
    UINT16 VActive, VSyncStart, VSyncEnd, VTotal;
    UINT16 Left, Right, Top, Bottom;
} IGFX_TIMING;

// These modes come on top of those that the driver finds by itself. One with the same size and the
// same refresh rate in whole Hz takes the place of the other one.
#define IGFX_CUSTOM_MODES 8u
// Scaling says how a screen with IGFX_DISPLAY_FIXED or IGFX_DISPLAY_SCALES shows resolutions below its own.
#define IGFX_SCALE_ASPECT 0u  // As large as possible without a change of the shape
#define IGFX_SCALE_STRETCH 1u // On the whole screen
#define IGFX_SCALE_CENTER 2u  // Pixel by pixel in the middle
#define IGFX_SCALE_MONITOR 3u // Only with IGFX_DISPLAY_SCALES: the monitor gets a signal of each size and scales it by itself
typedef struct _IGFX_MONITOR_SETTINGS
{
    UINT32 Count;
    IGFX_TIMING Modes[IGFX_CUSTOM_MODES];
    UINT32 Scaling;
} IGFX_MONITOR_SETTINGS;

// All from -100 to 100, zero is how the driver or the encoder would do it, except:
typedef struct _IGFX_TV_SETTINGS
{
    UINT32 Format;        // 0 NTSC, 1 NTSC-J, 2 PAL, 3 SECAM
    UINT32 Component;     // Component video: 0 is 480i or 576i, 1 is 480p or 576p, 2 is 720p, 3 is 1080i
    INT32  Width, Height; // Part of the signal that the picture fills, 50 to 100 %. Zero is 87.
    INT32  X, Y;          // In the room that is left around the picture
    INT32  Brightness, Contrast, Saturation, Hue, Sharpness, Flicker;
} IGFX_TV_SETTINGS;

// Power saving while the display is on. For the whole adapter, off until the user turns it on.
#define IGFX_SAVE_SELF_REFRESH 1u // Memory sleeps between the lines of the picture. Only with one monitor.
#define IGFX_SAVE_DIMMING 2u      // On battery, dark pictures get less light and brighter colors
typedef struct _IGFX_SAVING_SETTINGS
{
    UINT32 Features;
    UINT32 Dimming;       // 0 to 2, how much the picture may change for it
} IGFX_SAVING_SETTINGS;

// Colors of a monitor, behind what Windows and programs do with its gamma ramp. The driver only applies
// the curves. It keeps the sliders so that the panel can show them again. All zero is a plain picture.
#define IGFX_COLORS 3u // Red, green, and blue, in this order
typedef struct _IGFX_COLOR_SLIDERS
{
    INT32  Brightness, Contrast; // -100 to 100
    UINT32 Gamma;                // In hundredths. Zero for all colors: there are no curves.
} IGFX_COLOR_SLIDERS;
typedef struct _IGFX_COLOR_SETTINGS
{
    IGFX_COLOR_SLIDERS Sliders[IGFX_COLORS];
    UINT8  Curve[IGFX_COLORS][256];
} IGFX_COLOR_SETTINGS;
#define IGFX_GAMMA_LEAST 30u
#define IGFX_GAMMA_MOST 300u

#define IGFX_PORT_VGA 1u
#define IGFX_PORT_DVI 2u
#define IGFX_PORT_PANEL 4u
#define IGFX_PORT_TV 8u

#define IGFX_DISPLAY_CONNECTED 1u
#define IGFX_DISPLAY_SHOWN 2u // It has a picture, and Timing is its signal
#define IGFX_DISPLAY_EDID 4u
#define IGFX_DISPLAY_FIXED 8u // The signal never changes. Custom modes only have a size, and are scaled.
#define IGFX_DISPLAY_CLONE 16u // Shares its picture with the other monitor
#define IGFX_DISPLAY_DP 32u // The monitor at IGFX_PORT_DVI is connected through DisplayPort, so the limits of DVI do not apply
#define IGFX_DISPLAY_SCALES 64u // The graphics chip can scale smaller resolutions to the one of this monitor
#define IGFX_DISPLAY_SCALED 128u // It does so now. Timing has the size of the desktop, and otherwise the numbers of the signal.

// What the encoder of the TV can change
#define IGFX_TV_SIZE 1u
#define IGFX_TV_POSITION 2u
#define IGFX_TV_BRIGHTNESS 4u
#define IGFX_TV_CONTRAST 8u
#define IGFX_TV_SATURATION 16u
#define IGFX_TV_HUE 32u
#define IGFX_TV_SHARPNESS 64u
#define IGFX_TV_FLICKER 128u

typedef struct _IGFX_DISPLAY
{
    UINT32 Magic, Version, Command;
    UINT32 Monitor;     // VidPn target. The rest comes back, but Settings, Tv, Saving and Colors also go in.
    UINT32 Monitors;
    UINT32 Port, State;
    UINT32 Cable;       // Of the TV: 0 none, 1 composite video, 2 S-Video, 3 component video
    UINT32 TvControls;
    UINT32 MaxClockKHz;
    UINT32 Replugged;   // Set changed the list of modes. Windows sees the monitor leave and come back for it.
    IGFX_TIMING Timing;
    IGFX_MONITOR_SETTINGS Settings;
    IGFX_TV_SETTINGS Tv;
    UINT32 SavingCan;   // IGFX_SAVE_*: what this chip has, and what works right now
    UINT32 SavingNow;
    IGFX_SAVING_SETTINGS Saving;
    IGFX_COLOR_SETTINGS Colors;
    UINT32 CoreClockKHz; // Of the display engine
    UINT8 Edid[128];
} IGFX_DISPLAY;

#endif // _IGFX_SHARED_H_
