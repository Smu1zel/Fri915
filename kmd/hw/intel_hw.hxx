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
#include "gen3_flip.hxx"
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
    INTEL_GEN_4       = 4
} INTEL_GENERATION;

typedef struct _INTEL_CHIP_INFO
{
    USHORT           DeviceId;
    INTEL_GENERATION Generation;
    BOOLEAN          IsMobile;
    BOOLEAN          IsPineview;
    BOOLEAN          HasSeparateGttBar; // GTT exposed through BAR 3 (all Gen 3)
    BOOLEAN          NeedsGfxHws;       // HWS_PGA holds a GTT offset (G33 family / Pineview)
    BOOLEAN          HasDpllMultiplier; // SDVO pixel multiplier lives in the DPLL (945 and later)
    BOOLEAN          HasPanelPort;      // LVDS for a laptop panel (mobile chips and all Pineview)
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
} INTEL_DISPLAY_TIMING;

// Largest hardware mouse pointer, in both directions
#define INTEL_POINTER_SIDE 64u

// Room for the registers that are kept during sleep
#define INTEL_SAVED_REGS 56u

typedef struct _INTEL_HW_DEVICE INTEL_HW_DEVICE;

// A surface that the display shows on top of the picture
struct INTEL_OVERLAY
{
    IGFX_OVERLAY Info;     // Checked against the size of the allocation
    RECT         Src, Dst; // In the surface and on the screen
    ULONG        Offset;   // Of the allocation in the aperture
};

typedef struct _INTEL_HW_OPS
{
    NTSTATUS (*Init)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo);
    VOID     (*Cleanup)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*DumpState)(_In_ INTEL_HW_DEVICE* Dev);
    NTSTATUS (*SetMode)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing);
    NTSTATUS (*SetPrimarySurface)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate);
    VOID     (*ShowPrimary)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Visible);
    NTSTATUS (*GttMapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ PMDL Mdl, _In_ ULONG MdlPageOffset, _In_ ULONG PageCount, _In_ BOOLEAN Snooped);
    NTSTATUS (*GttUnmapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ ULONG PageCount);
    ULONG    (*GetScanLine)(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    NTSTATUS (*SubmitBlt)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt);
    BOOLEAN  (*HandleInterrupt)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence);
    VOID     (*EnableVSync)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);
    NTSTATUS (*ReadEdid)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);
    ULONG    (*ReadCompletedFence)(_In_ const INTEL_HW_DEVICE* Dev);
    NTSTATUS (*Preempt)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId);
#if DBG
    NTSTATUS (*Smoke)(INTEL_HW_DEVICE* Dev, ULONG Operation, UINT32* Pixels, UINT32* Completed);
#endif
    NTSTATUS (*Reset)(_Inout_ INTEL_HW_DEVICE* Dev);   // Of a hung GPU
    NTSTATUS (*Restart)(_Inout_ INTEL_HW_DEVICE* Dev); // Work comes again
    VOID     (*ReadState)(_In_ const INTEL_HW_DEVICE* Dev, _Out_ struct INTEL_GPU_STATE* State);
    NTSTATUS (*SetPointerShape)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
    NTSTATUS (*SetPointerPosition)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);
    VOID     (*TurnPointer)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Turn);
    VOID     (*KillPointer)(_In_ INTEL_HW_DEVICE* Dev);
    VOID     (*SetGamma)(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(256) const ULONG* Entries);
    VOID     (*SetPower)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);
    VOID     (*SetOutput)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On);
    VOID     (*CopyPicture)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*ReserveShadow)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*ReleaseShadow)(_Inout_ INTEL_HW_DEVICE* Dev);
    NTSTATUS (*SetOverlay)(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay);
    NTSTATUS (*FixTiming)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing);
    BOOLEAN  (*WatchMonitors)(_Inout_ INTEL_HW_DEVICE* Dev);
    ULONG    (*SeenMonitors)(_Inout_ INTEL_HW_DEVICE* Dev);
    BOOLEAN  (*FindMonitor)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);
    BOOLEAN  (*HasBacklight)(_In_ const INTEL_HW_DEVICE* Dev);
    NTSTATUS (*GetBrightness)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
    NTSTATUS (*SetBrightness)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);
} INTEL_HW_OPS;

// What the GPU was doing when it stopped
struct INTEL_GPU_STATE
{
    ULONG Acthd, Ipehr, Ipeir, InstDone;
    ULONG Head, Tail, Isr, PageErrors;
    ULONG Ring[32];     // Up to four words after the head
    ULONG BatchAddress; // Of the last batch that the ring started before the head
    ULONG Batch[2048];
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
    ULONG                  SdvoPort;        // SDVOB or SDVOC register when driving DVI, 0 for analog VGA
    USHORT                 SdvoOutput;
    UCHAR                  SdvoSlave;
    UCHAR                  SdvoDdcBus;
    BOOLEAN                MonitorIrq;      // The chip reports monitors that come and go
    volatile LONG          MonitorEvents;   // That the DPC has not seen yet
    // Laptop panel. On Gen 3 it needs pipe B, everything else runs on pipe A. Plane A feeds both.
    BOOLEAN                PipeB;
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
    USHORT                 Gcfgc;           // Clock settings in the configuration space
    USHORT                 Ggc;             // Says how much memory the BIOS keeps for graphics
    ULONG                  StolenBase;      // Physical address of that memory
    ULONG                  StolenSize;      // Zero if unknown
    ULONG                  CoreClockKHz;    // Of the display engine
    // Flip tracking, see gen3_flip.hxx. Work that must wait stays in the ring, with all
    // that follows it, until the interrupt moves the tail.
    KSPIN_LOCK             FlipLock;        // Taken at HIGH_LEVEL outside the interrupt handler, after RingLock
    GEN3_FLIP              Flip;            // Offsets in the aperture
    ULONG                  LateFlips;
    ULONG                  RingReady;       // Tail to write when held work may start
    ULONG                  RingHolds;
    ULONG                  WouldWaitStart;  // Where the work behind Flip.WouldWait begins in the ring
    ULONG                  HActive;         // Of the picture. The pointer moves in it.
    ULONG                  VActive;
    ULONG                  ScanLines;       // That the pipe sends before vertical blank
    ULONG                  ScanPitch;       // Of the mode
    ULONG                  ScanBits;
    // Private surfaces that fast fullscreen programs are shown from
    FAST_MUTEX             ShadowMutex;
    ULONG                  ShadowArea;      // Aperture range kept for them, zero if there is none
    ULONG                  ShadowSize;      // Of each. Zero while there are none.
    PMDL                   ShadowMdl;
    BOOLEAN                ShadowFailed;    // Do not try again in this mode
    // A timing that never changes. Smaller modes are scaled into two private surfaces of its size.
    BOOLEAN                Fixed;
    BOOLEAN                Scaled;          // Right now
    INTEL_DISPLAY_TIMING   FixedTiming;
    PMDL                   ScaleMdl;        // At ShadowArea, for as long as the driver runs
    PVOID                  ScaleCpuBase;
    ULONG                  ScaleSize;       // Of each
    ULONG                  ScreenWidth;     // That the pipe sends. The picture has HActive and VActive.
    ULONG                  ScreenHeight;
    ULONG                  PlaceX, PlaceY, PlaceWidth, PlaceHeight; // Of the picture on the screen
    ULONG                  CopySequence;
    ULONG                  Copies;
    LONGLONG               VBlankTicks;     // Length of vertical blank, performance counter
    LONGLONG               VSyncTime;       // Of the last interrupt

    // Hardware mouse pointer. Positions are of the image's top left corner.
    KSPIN_LOCK             CursorLock;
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

    // Hardware overlay. NULL without memory for its settings.
    FAST_MUTEX             OverlayMutex;
    ULONG*                 OverlayPage;     // Read by the display
    ULONG*                 OverlayDraft;    // For the CPU
    ULONG                  OverlayHwAddress; // Physical, or a GTT offset on G33
    ULONG                  OverlaySequence;
    INTEL_OVERLAY          Overlay;         // What Windows wants to show
    BOOLEAN                OverlayWanted;
    BOOLEAN                OverlayAllowed;  // The pipe is running and not blanked
    BOOLEAN                OverlayOn;
    ULONG                  OverlayUnderruns;

    ULONG                  Gamma[256];      // Palette of the pipe: red << 16 | green << 8 | blue

    // Power. While Powered is FALSE the registers read as all ones.
    volatile BOOLEAN       Powered;
    BOOLEAN                OutputOn;        // Signal to the monitor
    BOOLEAN                ModeSet;         // Mode is what the pipe runs with
    volatile BOOLEAN       PlaneWaits;      // Off until Windows says where the picture is
    INTEL_DISPLAY_TIMING   Mode;
    BOOLEAN                ResetMode;       // A reset took the mode away
    BOOLEAN                ResetOutput;     // The monitor was on then
    ULONG                  Resets;
    ULONG*                 SavedGtt;        // Stands in for the page table during sleep
    ULONG                  SavedPgtblCtl;
    ULONG                  SavedChipsetFlush[2];
    ULONG                  SavedRegs[INTEL_SAVED_REGS];
} INTEL_HW_DEVICE;

// Generation-agnostic lifecycle & dispatch entry points
const INTEL_CHIP_INFO* IntelHwLookupChip(_In_ USHORT DeviceId);

// The G33 family and Pineview reach tiled surfaces with page alignment and no fence.
// The 915 and 945 want them aligned to their size, which VidMm cannot promise.
static __inline bool IntelHasUnfencedTiles(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->NeedsGfxHws;
}

// Highest memory address the page table reaches: 36 bits on the G33 family and Pineview, 32 on
// the 915 and 945.
static __inline ULONGLONG IntelHighestAddress(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo != NULL && Dev->ChipInfo->NeedsGfxHws ? 0xFFFFFFFFFull : 0xFFFFFFFFull;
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

NTSTATUS IntelHwSetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                        _In_    ULONG                       Pipe,
                        _In_    const INTEL_DISPLAY_TIMING* Timing);

// Immediate: Windows will not wait for the switch before it reuses the old surface.
NTSTATUS IntelHwSetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            Pipe,
                                  _In_    ULONG            Offset,
                                  _In_    ULONG            Pitch,
                                  _In_    BOOLEAN          Immediate);

// Private surfaces for programs that flip faster than the screen. Reserve them when
// Dev->Flip.ShadowWanted is set and release them when the program ends, both at PASSIVE_LEVEL.
VOID IntelHwReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev);
VOID IntelHwReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev);
VOID IntelHwCopyPicture(_Inout_ INTEL_HW_DEVICE* Dev);

// A hidden primary shows black. Its memory belongs to Windows and stays as it is.
VOID IntelHwShowPrimary(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Visible);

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
#define INTEL_HW_EVENT_VSYNC 2u
#define INTEL_HW_EVENT_PREEMPT 4u // Dev->ReportedPreempt holds the request that finished
#define INTEL_HW_EVENT_COPY 8u    // Call IntelHwCopyPicture from the DPC
#define INTEL_HW_EVENT_MONITOR 16u // A monitor came or went. Dev->MonitorEvents is set until the DPC clears it.

BOOLEAN IntelHwHandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence);

VOID IntelHwEnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable);

NTSTATUS IntelHwReadEdid(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

NTSTATUS IntelHwSetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
NTSTATUS IntelHwSetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);

// The desktop is shown with this number of quarter turns, counterclockwise. The pointer has to follow.
VOID IntelHwTurnPointer(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Turn);
VOID IntelHwKillPointer(_In_ INTEL_HW_DEVICE* Dev); // Before a bug check, at any IRQL

// NULL turns it off. What cannot be shown for now appears as soon as that changes. Fails if
// there is no overlay, or none in this mode. At PASSIVE_LEVEL.
NTSTATUS IntelHwSetOverlay(_Inout_ INTEL_HW_DEVICE* Dev, _In_opt_ const INTEL_OVERLAY* Overlay);

// For the picture and the pointer. Stays through mode changes and sleep.
VOID IntelHwSetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(256) const ULONG* Entries);

// Going down keeps what is needed to come back up. KeepDisplay leaves the screen on, for hibernation.
VOID IntelHwSetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay);

// Signal to the monitor. Setting a mode turns it on.
VOID IntelHwSetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On);

// Internal panel backlight brightness (0..100) for DXGK_BRIGHTNESS_INTERFACE.
BOOLEAN  IntelHwHasBacklight(_In_ const INTEL_HW_DEVICE* Dev);
NTSTATUS IntelHwGetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ PUCHAR Brightness);
NTSTATUS IntelHwSetBrightness(_Inout_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Brightness);

// The output always gets this timing, before the mode list is filled. Fails without room for two
// pictures of its size in the aperture.
NTSTATUS IntelHwFixTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing);

// The standard timing of this size, or NULL
const INTEL_DISPLAY_TIMING* IntelHwFindStandardTiming(_In_ ULONG Width, _In_ ULONG Height);

// For monitors that come later. Not at the same time as mode setting, all at PASSIVE_LEVEL.
// Watch returns FALSE if there will be no INTEL_HW_EVENT_MONITOR. Then ask Seen now and then,
// a new bit in its answer means a new monitor. Call Watch again after sleep.
BOOLEAN IntelHwWatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
ULONG IntelHwSeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev);
// Read the EDID, and change to the other output if only that one has a monitor with an EDID. The
// mode stays. FALSE: none was found, nothing has changed.
BOOLEAN IntelHwFindMonitor(_Inout_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid);

// Fill the mode list. The first detailed timing of a validated EDID becomes the preferred mode.
// A laptop panel or a fixed output has one timing. Smaller modes are scaled up to it.
VOID IntelHwSetupModes(_In_ const INTEL_HW_DEVICE* Dev, _In_reads_opt_(128) const UCHAR* Edid);
BOOLEAN IntelHwParseEdid(_In_reads_(128) const UCHAR* Edid, _Out_ INTEL_DISPLAY_TIMING* Timing);

ULONG IntelHwReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev);

// Generation-agnostic EDID-less fallback mode table helpers
const INTEL_DISPLAY_TIMING* IntelHwGetFallbackModes(_Out_ ULONG* Count);
const INTEL_DISPLAY_TIMING* IntelHwFindFallbackMode(_In_ ULONG Width, _In_ ULONG Height);
const INTEL_DISPLAY_TIMING* IntelHwGetPreferredFallbackMode(VOID);

static __inline bool IntelIs945(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->ChipInfo->HasDpllMultiplier && !Dev->ChipInfo->NeedsGfxHws;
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
