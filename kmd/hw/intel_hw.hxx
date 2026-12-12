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
    BOOLEAN          HasSeparateGttBar; // TRUE on 915G/915GM/945G/945GM (BAR 3)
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

typedef struct _INTEL_HW_DEVICE INTEL_HW_DEVICE;

typedef struct _INTEL_HW_OPS
{
    NTSTATUS (*Init)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo);
    VOID     (*Cleanup)(_Inout_ INTEL_HW_DEVICE* Dev);
    VOID     (*DumpState)(_In_ INTEL_HW_DEVICE* Dev);
    NTSTATUS (*SetMode)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing);
    NTSTATUS (*SetPrimarySurface)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch);
    NTSTATUS (*GttMapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ PMDL Mdl, _In_ ULONG MdlPageOffset, _In_ ULONG PageCount);
    NTSTATUS (*GttUnmapPages)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG ApertureByteOffset, _In_ ULONG PageCount);
    ULONG    (*GetScanLine)(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
    NTSTATUS (*SubmitBlt)(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt);
    BOOLEAN  (*HandleInterrupt)(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutCompletedFence);
    ULONG    (*ReadCompletedFence)(_In_ const INTEL_HW_DEVICE* Dev);
#if DBG
    NTSTATUS (*Smoke)(INTEL_HW_DEVICE* Dev, ULONG Operation, UINT32* Pixels, UINT32* Completed);
#endif
    NTSTATUS (*ResetRing)(_Inout_ INTEL_HW_DEVICE* Dev);
} INTEL_HW_OPS;

typedef struct _INTEL_HW_DEVICE
{
    BOOLEAN                Initialized;
    USHORT                 VendorId;
    USHORT                 DeviceId;
    UCHAR                  RevisionId;
    ULONG                  SubsysId;

    const INTEL_CHIP_INFO* ChipInfo;
    const INTEL_HW_OPS*    Ops;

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
    volatile ULONG*        HwsCpuBase;
    ULONG                  IrqCount;
} INTEL_HW_DEVICE;

// Generation-agnostic lifecycle & dispatch entry points
const INTEL_CHIP_INFO* IntelHwLookupChip(_In_ USHORT DeviceId);

NTSTATUS IntelHwInitialize(_Inout_ INTEL_HW_DEVICE*         Dev,
                           _In_    const DXGKRNL_INTERFACE* DxgkInterface,
                           _In_    const DXGK_DEVICE_INFO*  DeviceInfo);

VOID IntelHwCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

VOID IntelHwDumpState(_In_ INTEL_HW_DEVICE* Dev);

NTSTATUS IntelHwSetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                        _In_    ULONG                       Pipe,
                        _In_    const INTEL_DISPLAY_TIMING* Timing);

NTSTATUS IntelHwSetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                  _In_    ULONG            Pipe,
                                  _In_    ULONG            Offset,
                                  _In_    ULONG            Pitch);

NTSTATUS IntelHwGttMapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                            _In_    ULONG            ApertureByteOffset,
                            _In_    PMDL             Mdl,
                            _In_    ULONG            MdlPageOffset,
                            _In_    ULONG            PageCount);

NTSTATUS IntelHwGttUnmapPages(_Inout_ INTEL_HW_DEVICE* Dev,
                              _In_    ULONG            ApertureByteOffset,
                              _In_    ULONG            PageCount);

ULONG IntelHwGetScanLine(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);

NTSTATUS IntelHwSubmitBlt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt);

BOOLEAN IntelHwHandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutCompletedFence);

ULONG IntelHwReadCompletedFence(_In_ const INTEL_HW_DEVICE* Dev);

// Generation-agnostic EDID-less fallback mode table helpers
const INTEL_DISPLAY_TIMING* IntelHwGetFallbackModes(_Out_ ULONG* Count);
const INTEL_DISPLAY_TIMING* IntelHwFindFallbackMode(_In_ ULONG Width, _In_ ULONG Height);
const INTEL_DISPLAY_TIMING* IntelHwGetPreferredFallbackMode(VOID);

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
