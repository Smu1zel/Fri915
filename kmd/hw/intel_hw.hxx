/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_hw.hxx

Abstract:

    Generation-agnostic Intel GPU hardware abstraction layer and dispatch table.
    Allows Gen 3 (i915) and future generations (e.g., Gen 4 / crocus) to plug
    into the same WDDM miniport core.

Environment:

    Kernel mode only

--*/

#ifndef _INTEL_HW_HXX_
#define _INTEL_HW_HXX_

#include "intel_regs_common.hxx"
#include "intel_blt.hxx"
#include "intel_render.hxx"
#include "intel_exec.hxx"
#include "gen3/gen3_flip.hxx"
#include "../../common/igfx_shared.h"

#define IGFX_LOG_PREFIX "[igfxkmd] "

#define IGFX_LOG_INFO(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_INFO_LEVEL, IGFX_LOG_PREFIX fmt "\n", __VA_ARGS__)

#define IGFX_LOG_WARN(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_WARNING_LEVEL, IGFX_LOG_PREFIX "WARN: " fmt "\n", __VA_ARGS__)

#define IGFX_LOG_ERR(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, IGFX_LOG_PREFIX "ERR: " fmt "\n", __VA_ARGS__)

typedef enum _INTEL_GENERATION
{
    INTEL_GEN_UNKNOWN = 0,
    INTEL_GEN_3       = 3,
    INTEL_GEN_4       = 4,
    INTEL_GEN_5       = 5
} INTEL_GENERATION;

typedef struct _INTEL_CHIP_INFO
{
    USHORT           DeviceId;
    INTEL_GENERATION Generation;
    BOOLEAN          IsMobile;
    BOOLEAN          IsPineview;
    BOOLEAN          HasSeparateGttBar; // GTT exposed through BAR 3 (all Gen 3)
    BOOLEAN          NeedsGfxHws;       // HWS_PGA holds a GTT offset (G33 family, Pineview, 4 series, Gen 5)
    BOOLEAN          HasDpllMultiplier; // SDVO pixel multiplier lives in the DPLL (945 and later)
    BOOLEAN          HasPanelPort;      // LVDS for a laptop panel (mobile chips and all Pineview)
    BOOLEAN          HasTvEncoder;      // Composite video, S-Video and component video
    const CHAR*      Name;
} INTEL_CHIP_INFO;

typedef struct _INTEL_DISPLAY_TIMING
{
    ULONG   PixelClockKHz;
    ULONG   HActive;
    ULONG   HSyncStart;
    ULONG   HSyncEnd;
    ULONG   HTotal;
    ULONG   VActive;
    ULONG   VSyncStart;
    ULONG   VSyncEnd;
    ULONG   VTotal;
    BOOLEAN HSyncPositive;
    BOOLEAN VSyncPositive;
    BOOLEAN Preferred;
    ULONG   Pitch;
    ULONG   BitsPerPixel;
    ULONG   FbOffset;
    // Black, between the picture and blanking. The sync positions count from the picture as always.
    USHORT  Left, Right, Top, Bottom;
    BOOLEAN Custom; // Made by the user
    UCHAR   Scaling; // IGFX_SCALE_*, only for a mode that is smaller than its fixed signal
    // The active size of the signal, if the chip scales the picture to it. Zero if both have the same size.
    // HActive and VActive are always those of the picture, and all other numbers belong to the signal.
    USHORT  ScreenWidth, ScreenHeight;
    // The monitor gets the odd and the even lines in turns, as two fields. All vertical numbers above count
    // the lines of both fields, and VTotal is odd, so that each field begins half a line after the other.
    BOOLEAN Interlaced;
} INTEL_DISPLAY_TIMING;

// Largest hardware mouse pointer, in both directions
#define INTEL_POINTER_SIDE 64u

// Room for the registers that are kept during sleep
#define INTEL_SAVED_REGS 56u

typedef struct _INTEL_HW_DEVICE INTEL_HW_DEVICE;

// Where a monitor can be attached
#define INTEL_PORT_VGA   1u
#define INTEL_PORT_DVI   2u // Behind an SDVO encoder
#define INTEL_PORT_PANEL 4u
#define INTEL_PORT_TV    8u // Never together with another port on one pipe

// Where the signal for the TV comes from. There is one socket at most.
#define INTEL_TV_NOWHERE 0u
#define INTEL_TV_CHIP    1u
#define INTEL_TV_SDVO    2u // The card has it instead of DVI

// The cable in it
#define INTEL_TV_NONE      0u
#define INTEL_TV_COMPOSITE 1u
#define INTEL_TV_SVIDEO    2u
#define INTEL_TV_COMPONENT 3u

// Dev->TvFormat, what the TV understands. Set by the user.
#define INTEL_TV_NTSC_M 0u
#define INTEL_TV_NTSC_J 1u // Japan
#define INTEL_TV_PAL    2u
#define INTEL_TV_SECAM  3u // Only from a card that knows it, else like PAL. The chip has no such color.

// Pictures that can be shown at the same time, and the monitors that can show them
#define INTEL_MAX_PIPES    2u
#define INTEL_MAX_MONITORS 2u

// The first block and one extension, which is zero if there is none or it cannot be read
#define INTEL_EDID_SIZE 256u

// A port without an EDID is Connected if something else tells that there is a monitor
struct INTEL_MONITOR
{
    BOOLEAN Connected;
    BOOLEAN HasEdid;
    ULONG   Cable; // Of a TV, INTEL_TV_*. Another one is like another monitor.
    ULONG   Bus;   // Pins that its EDID came from, for DDC/CI. 0 if there is no such monitor.
    UCHAR   Edid[INTEL_EDID_SIZE];
};

// What a monitor can show. The preferred mode is marked.
#define INTEL_MAX_MODES (104u + IGFX_CUSTOM_MODES)

struct INTEL_MODES
{
    INTEL_DISPLAY_TIMING List[INTEL_MAX_MODES];
    ULONG                Count;
    BOOLEAN              Native; // The monitor says itself that the preferred mode has its own resolution.
};

// A surface that the display shows on top of the picture
struct INTEL_OVERLAY
{
    ULONG        Pipe;
    IGFX_OVERLAY Info;     // Checked against the size of the allocation
    RECT         Src, Dst; // In the surface and on the screen
    ULONG        Offset;   // Of the allocation in the aperture
};

struct INTEL_GDI_PRESENT; // See intel_gdi.hxx

// What the backend has made of a list of GDI commands, or of a present
struct INTEL_GDI_STREAM
{
    ULONG   Words, Relocs;
    ULONG   Selfs, SelfAddress; // As in INTEL_BLT. Words counts the list as well.
    BOOLEAN Ready; // Every address is known
    BOOLEAN Full;  // Go on at Next, a MultipassOffset, in another DMA buffer
    ULONG   Next;
};

typedef struct _INTEL_HW_OPS
{
    NTSTATUS (*Init)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo);
    VOID     (*Cleanup)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*DumpState)(_In_ INTEL_HW_DEVICE* Dev);
    NTSTATUS (*SetMode)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Ports, _In_ const INTEL_DISPLAY_TIMING* Timing);
    NTSTATUS (*SetPrimarySurface)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate);
    VOID     (*ShowPrimary)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible);
    NTSTATUS (*GttMapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ PMDL Mdl, _In_ ULONG MdlPageOffset, _In_ ULONG PageCount, _In_ BOOLEAN Snooped);
    NTSTATUS (*GttUnmapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ ULONG PageCount);
    ULONG    (*GetScanLine)(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    NTSTATUS (*SubmitBlt)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt);
    BOOLEAN  (*HandleInterrupt)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence);
    VOID     (*EnableVSync)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);
    ULONG    (*ReadCompletedFence)(_In_ const INTEL_HW_DEVICE* Dev);
    NTSTATUS (*Preempt)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId);
#if DBG
    NTSTATUS (*Smoke)(INTEL_HW_DEVICE* Dev, ULONG Operation, UINT32* Pixels, UINT32* Completed);
#endif
    NTSTATUS (*Reset)(_Inout_ INTEL_HW_DEVICE* Dev);   // Of a hung GPU
    NTSTATUS (*Restart)(_Inout_ INTEL_HW_DEVICE* Dev); // Work comes again
    VOID     (*ReadState)(_In_ const INTEL_HW_DEVICE* Dev, _Out_ struct INTEL_GPU_STATE* State);
    NTSTATUS (*SetPointerShape)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
    NTSTATUS (*SetPointerPosition)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);
    VOID     (*TurnPointer)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn);
    VOID     (*KillPointer)(_In_ INTEL_HW_DEVICE* Dev);
    VOID     (*SetGamma)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(256) const ULONG* Entries);
    VOID     (*ShowColors)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    VOID     (*SetPower)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);
    VOID     (*SetOutput)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On);
    VOID     (*StopPipe)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    VOID     (*CopyPicture)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*ReserveShadow)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    VOID     (*ReleaseShadow)(_Inout_ INTEL_HW_DEVICE* Dev);
    NTSTATUS (*SetOverlay)(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay);
    NTSTATUS (*FixTiming)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing);
    NTSTATUS (*Retime)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing);
    BOOLEAN  (*WatchMonitors)(_Inout_ INTEL_HW_DEVICE* Dev);
    ULONG    (*SeenMonitors)(_Inout_ INTEL_HW_DEVICE* Dev);
    BOOLEAN  (*FindMonitors)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors);
    BOOLEAN  (*HasBacklight)(_In_ const INTEL_HW_DEVICE* Dev);
    NTSTATUS (*GetBrightness)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
    NTSTATUS (*SetBrightness)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);
    ULONG    (*BacklightMark)(_In_ const INTEL_HW_DEVICE* Dev);
    ULONG    (*SavingCan)(_In_ const INTEL_HW_DEVICE* Dev);
    ULONG    (*SavePower)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Battery);

    // Commands in the language of the chip. Without BatchValid there are no fixed batches, without
    // LayoutStream and FinishStream no streams, and without RenderGdi no GDI acceleration. Gen 3 needs no
    // RenderPresent, but on later chips the desktop cannot be turned without it.
    INTEL_BATCH_VALID BatchValid; // Up to DISPATCH_LEVEL
    BOOLEAN  (*OverlayValid)(_In_ const IGFX_OVERLAY* Overlay, _In_ ULONG Size);
    VOID     (*LayoutStream)(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video);
    // FALSE if the stream is not safe to run. Otherwise only its addresses are missing.
    BOOLEAN  (*FinishStream)(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream);
    // Into the DMA buffer and the patch list of Args, whose pointers stay as they are
    NTSTATUS (*RenderGdi)(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* Args, _Out_ INTEL_GDI_STREAM* Stream);
    // The same for a present that scales, turns, or converts the picture. Args only describes the buffers. This is
    // NULL on Gen 3, whose backend draws these when it submits an INTEL_BLT_STRETCH.
    NTSTATUS (*RenderPresent)(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* Args, _In_ const INTEL_GDI_PRESENT* Present,
                              _Out_ INTEL_GDI_STREAM* Stream);
} INTEL_HW_OPS;

// A place in the main ring that has to wait for a stream of the bitstream engine
struct INTEL_DECODER_WAIT
{
    ULONG   Sequence, Place;
    ULONG   Address;  // Of the stream
    BOOLEAN Repaired; // The engine has stopped in it, and runs its first part instead.
};

// The bitstream engine of the 4 series, see gen4/gen4_decoder.hxx
#define INTEL_DECODER_STREAMS 32u // That can wait or run. Windows never queues that many.
struct INTEL_DECODER
{
    volatile ULONG*    Memory;   // Its status page and its ring. NULL if there is no engine.
    ULONG              Tail;
    ULONG              Sequence; // Of the last stream
    INTEL_DECODER_WAIT Waits[INTEL_DECODER_STREAMS]; // A queue with Count entries from First on
    ULONG              First, Count;
    // Looks after the engine while there is something in the queue
    KTIMER             Timer;
    KDPC               Dpc;
    BOOLEAN            Watched;
    ULONG              SeenSequence, SeenAddress; // Where the engine was the last time
    ULONG              Still;                     // How often it was at the same place
};

// What the GPU was doing when it stopped
struct INTEL_GPU_STATE
{
    ULONG Acthd, Ipehr, Ipeir, InstDone;
    ULONG Head, Tail, Isr, PageErrors;
    ULONG Ring[32];     // Up to four words after the head
    ULONG BatchAddress; // Of the last batch that the ring started before the head
    ULONG Batch[2048];
    ULONG DecoderHead, DecoderTail, DecoderActhd, DecoderIpehr, DecoderIpeir, DecoderWaits; // Zero without this engine
};

// One picture: a pipe, the plane that feeds it, and its pointer. Its number is that of the
// VidPn source.
typedef struct _INTEL_PIPE
{
    ULONG                  Index;
    BOOLEAN                PipeB;           // Laptop panels need pipe B, and plane A feeds it there
    ULONG                  PlaneBase;       // Added to the registers of plane A
    ULONG                  Ports;           // That show it, INTEL_PORT_*

    BOOLEAN                ModeSet;         // Mode is what the pipe runs with
    BOOLEAN                Unused;          // It does, but Windows has no picture for it
    ULONG                  WireKHz;         // Pixel clock and size of a pixel, zero while it is off
    ULONG                  WireBytes;
    volatile BOOLEAN       PlaneWaits;      // Off until Windows says where the picture is
    INTEL_DISPLAY_TIMING   Mode;
    BOOLEAN                ResetMode;       // A reset took the mode away
    ULONG                  HActive;         // Of the picture. The pointer moves in it.
    ULONG                  VActive;
    ULONG                  ScanLines;       // That the pipe sends before vertical blank
    ULONG                  ScanPitch;       // Of the mode
    ULONG                  ScanBits;
    BOOLEAN                Scaled;          // Right now
    ULONG                  ScreenWidth;     // That the pipe sends. The picture has HActive and VActive.
    ULONG                  ScreenHeight;
    ULONG                  PlaceX, PlaceY, PlaceWidth, PlaceHeight; // Of the picture on the screen

    GEN3_FLIP              Flip;            // Offsets in the aperture
    ULONG                  WouldWaitStart;  // Where the work behind Flip.WouldWait begins in the ring
    ULONG                  CopySequence;    // Of its last copy
    LONGLONG               HalfRefresh;     // Half the time of one, performance counter
    LONGLONG               VSyncTime;       // Of the last interrupt

    // Hardware mouse pointer. Positions are of the image's top left corner.
    ULONG*                 CursorCpuBase;   // Images. NULL if there is no hardware pointer.
    ULONG                  CursorHwAddress; // Physical, or a GTT offset on G33
    ULONG                  CursorSlot;      // Image in use
    ULONG                  CursorMode;      // 0 until Windows sets a shape
    ULONG                  CursorWidth;     // As the user sees it
    ULONG                  CursorHeight;
    ULONG                  CursorTurn;      // Quarter turns of the desktop, counterclockwise
    ULONG                  CursorImage[INTEL_POINTER_SIDE * INTEL_POINTER_SIDE]; // Not turned
    LONG                   CursorHotX;      // In the image, as the user sees it
    LONG                   CursorHotY;
    LONG                   CursorX;
    LONG                   CursorY;
    BOOLEAN                CursorWanted;    // By Windows
    BOOLEAN                CursorAllowed;   // The pipe is running and not blanked
    BOOLEAN                CursorShown;

    BOOLEAN                OverlayAllowed;  // The pipe is running and not blanked
    ULONG                  Gamma[256];      // Palette: red << 16 | green << 8 | blue
} INTEL_PIPE;

// How the link to a DisplayPort monitor runs. All zero for any other kind of monitor.
struct INTEL_DP_LINK
{
    ULONG RateKHz;  // Symbols of one lane
    ULONG Lanes;
    ULONG Enhanced; // Longer marks between the parts of a frame
};

// The DisplayPort side of the socket at Dev->SdvoPort, see gen4/gen4_dp.hxx
struct INTEL_DISPLAY_PORT
{
    ULONG         Port;        // Its register. Zero if there is none.
    BOOLEAN       There;       // The last monitor that answered at the socket was a DisplayPort monitor.
    UCHAR         Revision;    // The rest of this group is what that monitor can do.
    BOOLEAN       Enhanced;
    BOOLEAN       Branch;      // It is a converter for another kind of monitor.
    ULONG         WaitMs;      // How long it takes to judge the link. Zero for the usual time.
    ULONG         MaxLanes;
    ULONG         MaxRateKHz;
    ULONG         MaxClockKHz; // Of a picture
    INTEL_DP_LINK Link;        // The one that the mode was set with
    ULONG         Control;     // The port register for it, without the bits that change while the link starts
};

typedef struct _INTEL_HW_DEVICE
{
    BOOLEAN                Initialized;
    USHORT                 VendorId;
    USHORT                 DeviceId;
    UCHAR                  RevisionId;
    ULONG                  SubsysId;

    const INTEL_CHIP_INFO* ChipInfo;
    const INTEL_HW_OPS*    Ops;
    DXGKRNL_INTERFACE      DxgkInterface;

    // PCI Memory Regions
    PHYSICAL_ADDRESS       MmioPhys;
    SIZE_T                 MmioSize;
    volatile ULONG*        MmioBase;

    PHYSICAL_ADDRESS       AperturePhys;
    SIZE_T                 ApertureSize;

    PHYSICAL_ADDRESS       GttPhys;
    SIZE_T                 GttSize;
    volatile ULONG*        GttBase;

    // VidMm-managed Aperture Segment window (above BIOS stolen memory)
    ULONG                  VidMmApertureOffset;
    ULONG                  VidMmApertureSize;
    ULONG                  CommandAreaSize; // The end of the window, for command buffers only. See IntelCommandSegment.
    KSPIN_LOCK             RingLock;
    BOOLEAN                SubmissionStopped;

    // Single zeroed 4 KB scratch page written into unmapped GTT PTEs
    PMDL                   ScratchPageMdl;
    ULONG                  ScratchPagePte;

    // Primary Render Ringbuffer (PRB0) & Hardware Status Page (HWS_PGA)
    BOOLEAN                RingInitialized;
    PMDL                   RingMdl;
    ULONG                  RingGttOffset;
    ULONG                  RingSize;
    ULONG                  RingTail;
#if DBG
    volatile LONG          SmokeBusy;
    ULONG                  SmokeSequence;
#endif
    volatile ULONG*        RingCpuBase;
    PHYSICAL_ADDRESS       HwsPhys;
    ULONG                  HwsHwAddress;   // Value for HWS_PGA: physical, or a GTT offset on G33
    volatile ULONG*        HwsCpuBase;
    ULONG                  IrqCount;
    volatile ULONG*        ChipsetFlushPage; // Host bridge page. A write drains its CPU write buffers.
    ULONG                  ReportedFence;   // Last values passed to VidSch by the interrupt handler
    ULONG                  ReportedPreempt;
    ULONG                  SubmittedFence;  // Last one that Windows sent, whether or not it ran
    BOOLEAN                VSyncEnabled;
    INTEL_PIPE             Pipes[INTEL_MAX_PIPES];
    ULONG                  PipeCount;       // With one, a second port can only take over from the first
    ULONG                  MonitorPorts[INTEL_MAX_MONITORS]; // One for each pipe, INTEL_PORT_*
    volatile ULONG         PortsOn;         // Signal to the monitor
    ULONG                  SdvoPort;        // SDVOB or SDVOC register of an encoder for DVI or a TV, 0 without one
    USHORT                 SdvoOutput;
    UCHAR                  SdvoSlave;
    UCHAR                  SdvoDdcBus;
    ULONG                  DviPins;         // 4 series: SdvoPort drives a monitor by itself, over these pins. Zero with an encoder.
    INTEL_DISPLAY_PORT     Dp;              // 4 series: the same socket, for DisplayPort
    BOOLEAN                DdcSlow;         // Wait longer for the other side
    USHORT                 SdvoTvOutputs;   // All that are for a TV
    UCHAR                  SdvoInput[16];   // Timing that the TV encoder wants, as it gave it
    ULONG                  Tv;              // INTEL_TV_CHIP or INTEL_TV_SDVO if there is a socket
    ULONG                  TvFormat;
    ULONG                  TvComponent;     // Component video: 0 is 480i or 576i, 1 is 480p or 576p, 2 is 720p, 3 is 1080i
    ULONG                  TvCable;         // The one that was there last, INTEL_TV_*
    ULONG                  TvSeen;          // The one that is there now
    ULONG                  TvLit;           // The one that the encoder is set up for
    IGFX_TV_SETTINGS       TvPicture;       // Size, position and colors. Format and Component are the ones above.
    BOOLEAN                TvPictureSet;    // The SDVO encoder may not have its own values any more
    ULONG                  TvControl;       // What to keep of its registers
    ULONG                  TvDac;
    BOOLEAN                MonitorIrq;      // The chip reports monitors that come and go
    volatile LONG          MonitorEvents;   // That the DPC has not seen yet
    BOOLEAN                Panel;           // Drives the internal panel
    BOOLEAN                PanelDither;
    INTEL_DISPLAY_TIMING   PanelTiming;     // The only one it takes
    ULONG                  PanelDpll;       // As set by the BIOS, zero if the panel was dark
    ULONG                  PanelDivisors;
    ULONG                  PanelPort;       // LVDS register without the border bit
    ULONG                  BacklightCtl;    // Saved BLC_PWM_CTL frequency/mode/polarity bits
    ULONG                  BacklightLevel;  // Current hardware PWM level (0..max)
    UCHAR                  Brightness;      // Current Windows brightness percentage (0..100)
    BOOLEAN                BrightnessSet;   // TRUE once initialized or set by Windows
    BOOLEAN                BacklightUnsure; // The firmware sets the brightness, maybe without this chip

    IGFX_COLOR_SETTINGS    Colors[INTEL_MAX_MONITORS]; // What the user wants, see IntelHwSetColors

    // Power saving while the display is on, see IntelHwSavePower
    IGFX_SAVING_SETTINGS   Saving;          // What the user wants
    BOOLEAN                SelfRefresh;     // Memory may sleep between the lines of the picture
    BOOLEAN                DimWatch;        // The chip counts bright pixels
    ULONG                  DimStep;         // See gen3/gen3_dimming.hxx. Zero is all of BacklightLevel.
    ULONG                  DimLevel;        // What is in the PWM register then
    FAST_MUTEX             PaletteMutex;    // Windows changes the colors at any time
    USHORT                 Gcfgc;           // Clock settings in the configuration space
    USHORT                 Ggc;             // Says how much memory the BIOS keeps for graphics
    ULONG                  StolenBase;      // Physical address of that memory
    ULONG                  StolenSize;      // Zero if unknown
    ULONG                  CoreClockKHz;    // Of the display engine
    // Flip tracking, see gen3/gen3_flip.hxx. Work that must wait stays in the ring, with all
    // that follows it, until the interrupt moves the tail.
    KSPIN_LOCK             FlipLock;        // Taken at HIGH_LEVEL outside the interrupt handler, after RingLock
    ULONG                  LateFlips;
    ULONG                  RingReady;       // Tail to write when held work may start
    ULONG                  RingStarted;     // Gen 4: tail that was written last
    ULONG                  RingHeldAt;      // Gen 4: where the work begins that waits for a flip
    INTEL_DECODER          Decoder;         // Gen 4
    ULONG                  RingHolds;
    // Private surfaces that fast fullscreen programs are shown from. One pipe can have them.
    FAST_MUTEX             ShadowMutex;
    ULONG                  ShadowPipe;
    ULONG                  ShadowArea;      // Addresses kept for them, zero if there are none
    ULONG                  ShadowSize;      // Of each. Zero while there are none.
    PMDL                   ShadowMdl;
    BOOLEAN                ShadowFailed;    // Do not try again in this mode
    // A timing that never changes. Smaller modes are scaled into two private surfaces of its size.
    // There is one pipe then.
    BOOLEAN                Fixed;
    INTEL_DISPLAY_TIMING   FixedTiming;
    PMDL                   ScaleMdl;        // At ShadowArea, for as long as the driver runs
    PVOID                  ScaleCpuBase;
    ULONG                  ScaleSize;       // Of each
    ULONG                  CopySequence;    // Of the last copy for any pipe
    ULONG                  Copies;
    KSPIN_LOCK             CursorLock;      // For the pointers of all pipes
    FAST_MUTEX             CursorMutex;     // For their images, which take too long for a spin lock

    // Hardware overlay. NULL without memory for its settings.
    FAST_MUTEX             OverlayMutex;
    ULONG*                 OverlayPage;     // Read by the display
    ULONG*                 OverlayDraft;    // For the CPU
    ULONG                  OverlayHwAddress; // Physical, or a GTT offset on G33
    ULONG                  OverlaySequence;
    INTEL_OVERLAY          Overlay;         // What Windows wants to show
    BOOLEAN                OverlayWanted;
    BOOLEAN                OverlayOn;
    ULONG                  OverlayPipe;     // While it is on
    ULONG                  OverlayUnderruns;

    // Power. While Powered is FALSE the registers read as all ones.
    volatile BOOLEAN       Powered;
    ULONG                  ResetPorts;      // The monitors that were on before a reset
    ULONG                  Resets;
    BOOLEAN                MemoryBeyond;    // The 965 family: there is memory above IntelHighestAddress
    ULONG                  Swizzle;         // Gen 4: IGFX_SWIZZLE_* of X tiles, and of Y tiles << 4
    ULONG*                 SavedGtt;        // Stands in for the page table during sleep
    ULONG                  SavedPgtblCtl;
    ULONG                  SavedChipsetFlush[2];
    ULONG                  SavedRegs[INTEL_SAVED_REGS];
} INTEL_HW_DEVICE;

// Generation-agnostic lifecycle & dispatch entry points
const INTEL_CHIP_INFO* IntelHwLookupChip(_In_ USHORT DeviceId);

// The later half of Gen 4: G41, G43, G45, Q43, Q45, B43 and GM45. They have ports of their own for DVI.
static __inline bool IntelIs4Series(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->Generation == INTEL_GEN_4 && Dev->ChipInfo->NeedsGfxHws;
}

// The G33 family and Pineview reach tiled surfaces with page alignment and no fence.
// The 915 and 945 want them aligned to their size, which VidMm cannot promise. Only the 3D pipeline
// makes use of them. Gen 4 and later never need a fence for their commands, as those name the tiling themselves.
static __inline bool IntelHasUnfencedTiles(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->Generation == INTEL_GEN_3 && Dev->ChipInfo->NeedsGfxHws;
}

// Highest memory address the page table reaches: 36 bits on the G33 family and Pineview, 32 on
// the 915 and 945. Gen 4 and 5 have 36 as well, but some units of the 965 family lose the upper ones.
// Where memory goes beyond this, Windows gives the GPU copies of the pages. A program that keeps a
// buffer mapped while the GPU works with it never sees what the GPU wrote to the copies.
static __inline ULONGLONG IntelHighestAddress(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->NeedsGfxHws ? 0xFFFFFFFFFull : 0xFFFFFFFFull;
}

// Can the page table make the chip look into the caches of the processor? The 965 family cannot, and nobody has tried what came later.
static __inline bool IntelCanSnoop(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->Generation == INTEL_GEN_3;
}

// The commands of Gen 4 and 5 point to tables in memory, so their streams need more of everything.
// Mesa keeps its buffers mapped, so there is no 3D where Windows would work with copies.
static __inline bool IntelHasStateStreams(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->Generation >= INTEL_GEN_4 && !Dev->MemoryBeyond;
}

// Whether streams may use the media pipeline to decode MPEG-2. The 965 family has no unit for its codes. The one
// of Gen 5 has never been tested, so it is not offered.
static __inline bool IntelHasMedia(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelIs4Series(Dev) && IntelHasStateStreams(Dev);
}

// Whether there is a ring for the bitstream engine, which reads H.264 and VC-1
static __inline bool IntelHasBitstream(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasMedia(Dev) && Dev->Decoder.Memory != NULL;
}

// Whether the kernel driver may leave out the copy of a finished picture, see IGFX_EXEC_PICTURE. It then shows the
// picture from a private surface, which on Gen 3 takes tiles without fences.
static __inline bool IntelHasPictures(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasUnfencedTiles(Dev) || (IntelHasStateStreams(Dev) && Dev->Ops != NULL && Dev->Ops->CopyPicture != NULL);
}

// GDI acceleration, in the same kind of streams as the programs' ones
static __inline bool IntelHasGdi(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->Ops != NULL && Dev->Ops->RenderGdi != NULL && Dev->ChipInfo != NULL &&
           (Dev->ChipInfo->Generation == INTEL_GEN_3 || IntelHasStateStreams(Dev));
}

// Whether a present becomes a stream of its own if the blitter cannot do it
static __inline bool IntelHasPresentStreams(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->Ops != NULL && Dev->Ops->RenderPresent != NULL && IntelHasStateStreams(Dev);
}

// Whether the kernel driver can draw a picture as a texture: scaled, turned, or into another format. That takes the
// 3D pipeline. Without it, the desktop cannot be turned.
static __inline bool IntelHasStretch(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasPresentStreams(Dev) || (Dev->ChipInfo != NULL && Dev->ChipInfo->Generation == INTEL_GEN_3);
}

// Whether the surfaces of windows may have X tiles, and a present may come from a surface with them (IGFX_FEATURE_TILED_WINDOWS).
//
// A present from tiles has to work in every case, because Windows would read the tiles as if they were rows if it had to draw
// by itself. This therefore takes more than the blitter of Gen 4 and 5, which only copies: the 3D pipeline has to do the rest.
//
// On some laptops, bit 17 of the physical address decides where a part of a tile lies. Windows may move the pages of a window
// out of memory and back to another address, and the picture would be scrambled afterwards.
static __inline bool IntelHasTiledWindows(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasPresentStreams(Dev) && IntelHasGdi(Dev) && (Dev->Swizzle & 15u) != IGFX_SWIZZLE_UNKNOWN;
}

// The segments of the aperture that Windows knows. Without an area for command buffers, they share the first one.
enum { INTEL_SEGMENT_SURFACES = 1, INTEL_SEGMENT_COMMANDS = 2 };

// Returns the segment for command buffers. Windows cannot move one while it waits for the GPU, and a fullscreen program
// easily has 50 of them. Spread between the surfaces, they left no gap for a texture of 16 MB, and Windows then took the
// device away from 3DMark06. Gen 3 has smaller command buffers and keeps them between the surfaces.
static __inline UINT IntelCommandSegment(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->CommandAreaSize ? INTEL_SEGMENT_COMMANDS : INTEL_SEGMENT_SURFACES;
}

// How much of the aperture is left for the surfaces
static __inline ULONG IntelSurfaceAreaSize(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->VidMmApertureSize - Dev->CommandAreaSize;
}

// Where a stream lies for the GPU, or zero if nobody knows yet
static __inline ULONG IntelStreamAddress(_In_ const INTEL_HW_DEVICE* Dev, _In_ UINT SegmentId, _In_ PHYSICAL_ADDRESS Address, _In_ ULONG Start, _In_ ULONG Bytes)
{
    const ULONG low = Address.LowPart, limit = Dev->VidMmApertureSize;
    if (SegmentId != IntelCommandSegment(Dev) || Address.HighPart || low > limit || Start > limit - low || Bytes > limit - low - Start) return 0;
    return Dev->VidMmApertureOffset + low + Start;
}

static __inline ULONG IntelMaxRelocs(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasStateStreams(Dev) ? IGFX_EXEC_STATE_MAX_RELOCS : IGFX_EXEC_MAX_RELOCS;
}

static __inline ULONG IntelMaxBuffers(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasStateStreams(Dev) ? IGFX_EXEC_STATE_MAX_BUFFERS : IGFX_EXEC_MAX_BUFFERS;
}

// The largest stream with its relocations has to fit, on both ways through the kernel.
static __inline ULONG IntelDmaBufferSize(_In_ const INTEL_HW_DEVICE* Dev)
{
    return IntelHasStateStreams(Dev) ? 208u * 1024u : 64u * 1024u;
}

// Motion compensation loads its state from graphics addresses. The 915 only takes physical
// ones there, and the stream has none.
static __inline bool IntelHasVideo(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->Generation == INTEL_GEN_3 && Dev->ChipInfo->HasDpllMultiplier;
}

NTSTATUS IntelHwInitialize(_Inout_ INTEL_HW_DEVICE*         Dev,
                           _In_    const DXGKRNL_INTERFACE* DxgkInterface,
                           _In_    const DXGK_DEVICE_INFO*  DeviceInfo);

VOID IntelHwCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

VOID IntelHwDumpState(_In_ INTEL_HW_DEVICE* Dev);

// Ports: INTEL_PORT_*, at least one. They leave the pipe that had them before.
NTSTATUS IntelHwSetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                        _In_    ULONG                       Pipe,
                        _In_    ULONG                       Ports,
                        _In_    const INTEL_DISPLAY_TIMING* Timing);

// Immediate: Windows will not wait for the switch before it reuses the old surface.
NTSTATUS IntelHwSetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            Pipe,
                                  _In_    ULONG            Offset,
                                  _In_    ULONG            Pitch,
                                  _In_    BOOLEAN          Immediate);

// The picture stays, but its signal gets other details: sync, borders, or what the TV encoder does.
// Windows does not notice. If that fails, the old signal comes back.
NTSTATUS IntelHwRetime(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing);

// Private surfaces for programs that flip faster than the screen. Reserve them when
// Flip.ShadowWanted of the pipe is set and release them when the program ends, both at PASSIVE_LEVEL.
VOID IntelHwReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
VOID IntelHwReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev);
VOID IntelHwCopyPicture(_Inout_ INTEL_HW_DEVICE* Dev);

// A hidden primary shows black. Its memory belongs to Windows and stays as it is.
VOID IntelHwShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ BOOLEAN Visible);

NTSTATUS IntelHwGttMapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                            _In_    ULONG            ApertureByteOffset,
                            _In_    PMDL             Mdl,
                            _In_    ULONG            MdlPageOffset,
                            _In_    ULONG            PageCount,
                            _In_    BOOLEAN          Snooped);

NTSTATUS IntelHwGttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                              _In_    ULONG            ApertureByteOffset,
                              _In_    ULONG            PageCount);

ULONG IntelHwGetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);

NTSTATUS IntelHwSubmitBlt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt);

// Queue a marker behind all submitted work. The interrupt handler reports it.
NTSTATUS IntelHwPreempt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId);

// OutEvents bits returned by HandleInterrupt
#define INTEL_HW_EVENT_FENCE 1u
#define INTEL_HW_EVENT_VSYNC 2u // Of the first pipe
#define INTEL_HW_EVENT_PREEMPT 4u // Dev->ReportedPreempt holds the request that finished
#define INTEL_HW_EVENT_COPY 8u    // Call IntelHwCopyPicture from the DPC
#define INTEL_HW_EVENT_MONITOR 16u // A monitor came or went. Dev->MonitorEvents is set until the DPC clears it.
#define INTEL_HW_EVENT_VSYNC2 32u  // Of the second pipe

BOOLEAN IntelHwHandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence);

VOID IntelHwEnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);

NTSTATUS IntelHwSetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
NTSTATUS IntelHwSetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);

// The desktop is shown with this number of quarter turns, counterclockwise. The pointer has to follow.
VOID IntelHwTurnPointer(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn);
VOID IntelHwKillPointer(_In_ INTEL_HW_DEVICE* Dev); // Before a bug check, at any IRQL

// NULL turns it off. What cannot be shown for now appears as soon as that changes. Fails if
// there is no overlay, or none in this mode. At PASSIVE_LEVEL.
NTSTATUS IntelHwSetOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay);

// Can the display read an overlay like this from an allocation of this size?
BOOLEAN IntelHwOverlayValid(_In_ const INTEL_HW_DEVICE* Dev, _In_ const IGFX_OVERLAY* Overlay, _In_ ULONG Size);

// For the picture and the pointer. Stays through mode changes and sleep.
VOID IntelHwSetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(256) const ULONG* Entries);

// The user's own curves for a monitor, on top of that. They work at once and stay as well. FALSE if they
// make no sense.
BOOLEAN IntelHwSetColors(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_ const IGFX_COLOR_SETTINGS* Colors);

// The curves that belong to the picture of this pipe, for IntelCurveEntry. NULL if the user has none.
// The caller holds PaletteMutex until it no longer needs them.
const UINT8 (*IntelHwCurvesOf(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P))[256];

// Going down keeps what is needed to come back up. KeepDisplay leaves the screen on, for hibernation.
VOID IntelHwSetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);

// Signal to the monitors at these ports. Setting a mode turns it on.
VOID IntelHwSetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On);

// Windows has no picture for this pipe. Its ports go dark.
VOID IntelHwStopPipe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);

// Internal panel backlight brightness (0..100) for DXGK_BRIGHTNESS_INTERFACE.
BOOLEAN  IntelHwHasBacklight(_In_ const INTEL_HW_DEVICE* Dev);
NTSTATUS IntelHwGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
NTSTATUS IntelHwSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);

// Changes with the light of the panel, whoever changes that
ULONG IntelHwBacklightMark(_In_ const INTEL_HW_DEVICE* Dev);

// Power saving while the display is on, IGFX_SAVE_*. Dev->Saving says what the user wants. Mode
// changes, sleep and the overlay turn it off, and only this function turns it on. It also moves
// the light of the panel a step at a time. Call it again after the milliseconds that it returns, or
// after a change of Dev->Saving if that is zero. With the display locked, at PASSIVE_LEVEL.
ULONG IntelHwSavingCan(_In_ const INTEL_HW_DEVICE* Dev);
ULONG IntelHwSavingNow(_In_ const INTEL_HW_DEVICE* Dev);
ULONG IntelHwSavePower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Battery);

// The output always gets this timing, and there is only one. Before the mode list is filled. Fails without room for two
// pictures of its size in the aperture.
NTSTATUS IntelHwFixTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing);

// The standard timing of this size, or NULL
const INTEL_DISPLAY_TIMING* IntelHwFindStandardTiming(_In_ ULONG Width, _In_ ULONG Height);

// For monitors that come later. Not at the same time as mode setting, all at PASSIVE_LEVEL.
// Watch returns FALSE if there will be no INTEL_HW_EVENT_MONITOR. Then ask Seen now and then,
// a new bit in its answer means a new monitor. Call Watch again after sleep.
BOOLEAN IntelHwWatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG IntelHwSeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
// Look at all outputs, Monitors goes with Dev->MonitorPorts. With one pipe and two ports it also
// changes to the port that has a monitor with an EDID, and the mode stays. FALSE: nothing answers
// anywhere, nothing has changed.
BOOLEAN IntelHwFindMonitors(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(INTEL_MAX_MONITORS) INTEL_MONITOR* Monitors);

// Talk to the processor of a monitor. Bus is the one in INTEL_MONITOR. Data starts after the address.
#define INTEL_DDC_CI 0x6Eu
NTSTATUS IntelHwDdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size);
// Counted: the answer has its length in it, as all of DDC/CI.
NTSTATUS IntelHwDdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size);

// Fill the mode list. The first detailed timing of a validated EDID becomes the preferred mode. The list
// is too big for the kernel stack.
// A laptop panel or a fixed output has one timing. Smaller modes are scaled up to it.
// Monitor is an index into Dev->MonitorPorts.
VOID IntelHwSetupModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_reads_opt_(INTEL_EDID_SIZE) const UCHAR* Edid, _Out_ INTEL_MODES* Modes);
// Its part for a monitor with an EDID. Common are modes that every monitor gets.
VOID IntelHwEdidModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_reads_(INTEL_EDID_SIZE) const UCHAR* Edid,
                      _In_reads_(CommonCount) const INTEL_DISPLAY_TIMING* Common, _In_ ULONG CommonCount, _Inout_ INTEL_MODES* Modes);

// For a monitor that the chip scales for: every smaller size gets the signals of the monitor's own resolution,
// so the monitor always shows that one. A size is then there with all refresh rates of the monitor.
VOID IntelHwScaleModes(_Inout_ INTEL_MODES* Modes);
// The same for one mode. FALSE if it is not smaller, or if the monitor's own resolution does not have its refresh rate.
BOOLEAN IntelHwScaleMode(_In_ const INTEL_MODES* Modes, _Inout_ INTEL_DISPLAY_TIMING* Mode);

// Applies the settings of the user to the list: the kind of scaling and the own modes. Those that do not work
// here are left out.
VOID IntelHwAddCustomModes(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor, _In_ const IGFX_MONITOR_SETTINGS* Settings, _Inout_ INTEL_MODES* Modes);
BOOLEAN IntelHwCheckTiming(_In_ const IGFX_TIMING* Timing, _In_ ULONG MaxClockKHz);
ULONG IntelHwMaxClock(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor);
// The mode of this size with this signal, or if there is none any of this size
const INTEL_DISPLAY_TIMING* IntelHwFindSignal(_In_ const INTEL_MODES* Modes, _In_ ULONG Width, _In_ ULONG Height, _In_ ULONG HTotal, _In_ ULONG VTotal, _In_ ULONG ClockKHz, _In_ BOOLEAN Interlaced);
// Do both look the same to Windows?
BOOLEAN IntelHwSameMode(_In_ const INTEL_DISPLAY_TIMING* a, _In_ const INTEL_DISPLAY_TIMING* b);
// FALSE if they make no sense or the encoder does not know this signal. Then nothing changes.
BOOLEAN IntelHwSetTv(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const IGFX_TV_SETTINGS* Settings);
ULONG IntelHwTvControls(_Inout_ INTEL_HW_DEVICE* Dev); // IGFX_TV_*

// The first detailed timing of an EDID. FALSE if this chip cannot send it.
BOOLEAN IntelHwParseEdid(_In_reads_(128) const UCHAR* Edid, _Out_ INTEL_DISPLAY_TIMING* Timing);
BOOLEAN IntelHwParseTiming(_In_reads_(18) const UCHAR* Descriptor, _Out_ INTEL_DISPLAY_TIMING* Timing);
ULONG IntelHwRefreshRate(_In_ const INTEL_DISPLAY_TIMING* Timing); // In whole Hz

static __inline BOOLEAN IntelHwHasExtension(_In_reads_(INTEL_EDID_SIZE) const UCHAR* Edid)
{
    return Edid[126] != 0 && Edid[128] != 0;
}

// What two monitors can show together, with a timing that both know if there is one, else of the first
VOID IntelHwSharedModes(_In_ const INTEL_MODES* First, _In_ const INTEL_MODES* Second, _Out_ INTEL_MODES* Modes);
ULONG IntelHwReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev);

const INTEL_DISPLAY_TIMING* IntelHwFindMode(_In_ const INTEL_MODES* Modes, _In_ ULONG Width, _In_ ULONG Height);
const INTEL_DISPLAY_TIMING* IntelHwPreferredMode(_In_ const INTEL_MODES* Modes);

// One pipe can feed two ports if the chip repeats the pixels for the encoder by itself. TVs and
// panels have timings of their own, and a pipe for DisplayPort runs with a clock that no other port can use.
static __inline bool IntelCanClone(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->PipeCount > 1 && Dev->ChipInfo->HasDpllMultiplier && !Dev->Dp.There &&
           !((Dev->MonitorPorts[0] | Dev->MonitorPorts[1]) & (INTEL_PORT_PANEL | INTEL_PORT_TV));
}

// The chip has one scaler, which can take its picture from either pipe. Here it serves the DisplayPort socket.
static __inline bool IntelCanScale(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Monitor)
{
    return Dev->Dp.There && !Dev->Panel && Dev->MonitorPorts[Monitor] == INTEL_PORT_DVI;
}

// The signal of a mode, without what the scaler does
static __inline INTEL_DISPLAY_TIMING IntelHwSignalOf(_In_ const INTEL_DISPLAY_TIMING& Mode)
{
    INTEL_DISPLAY_TIMING Signal = Mode;
    if (!Mode.ScreenWidth) return Signal;
    Signal.HActive = Mode.ScreenWidth;
    Signal.VActive = Mode.ScreenHeight;
    Signal.ScreenWidth = Signal.ScreenHeight = 0;
    return Signal;
}

static __inline bool IntelHasDvi(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->SdvoPort != 0 && Dev->Tv != INTEL_TV_SDVO;
}

static __inline bool IntelHasTvEncoder(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo->HasTvEncoder != FALSE;
}

static __inline bool IntelIsPanelOn(_In_ const INTEL_HW_DEVICE* Dev)
{
    return (Dev->PortsOn & INTEL_PORT_PANEL) != 0;
}

static __inline bool IntelIs945(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo->Generation == INTEL_GEN_3 && Dev->ChipInfo->HasDpllMultiplier && !Dev->ChipInfo->NeedsGfxHws;
}

static __inline bool IntelIs915Mobile(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo->IsMobile && !Dev->ChipInfo->HasDpllMultiplier;
}

// MMIO helpers (valid when Dev->MmioBase != NULL)
static __inline ULONG IntelRead32(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG RegOffset)
{
    return READ_REGISTER_ULONG((volatile ULONG*)((const UCHAR*)Dev->MmioBase + RegOffset));
}

static __inline VOID IntelWrite32(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG RegOffset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG*)((UCHAR*)Dev->MmioBase + RegOffset), Value);
}

static __inline VOID IntelPostingRead32(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG RegOffset)
{
    (VOID)IntelRead32(Dev, RegOffset);
}

#endif // _INTEL_HW_HXX_
