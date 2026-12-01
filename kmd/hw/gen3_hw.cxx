/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_hw.cxx

Abstract:

    Intel Gen 3 (GMA 900 / 915G / 945G / G33 / Pineview) hardware backend.
    Handles PCI BAR discovery, MMIO/GTT mapping, GTT-backed framebuffer
    allocation, DPLL calculation, and Pipe A analog CRT modesetting.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"

#pragma code_seg("PAGE")

typedef struct _GEN3_DPLL_PARAMS
{
    ULONG N;
    ULONG M1;
    ULONG M2;
    ULONG P1;
    ULONG P2;
    ULONG VcoKHz;
    ULONG DotKHz;
} GEN3_DPLL_PARAMS;

static VOID Gen3SleepMs(_In_ ULONG Milliseconds)
{
    PAGED_CODE();

    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static BOOLEAN Gen3FindBestPll(_In_ ULONG TargetKHz, _Out_ GEN3_DPLL_PARAMS* Best)
{
    PAGED_CODE();

    if ((TargetKHz < GEN3_DOT_MIN_KHZ) || (TargetKHz > GEN3_DOT_MAX_KHZ))
    {
        return FALSE;
    }

    ULONG P2 = (TargetKHz < GEN3_P2_SLOW_LIMIT_KHZ) ? GEN3_P2_SLOW : GEN3_P2_FAST;
    ULONG BestError = MAXULONG;
    BOOLEAN Found = FALSE;

    RtlZeroMemory(Best, sizeof(*Best));

    for (ULONG N = GEN3_N_MIN; N <= GEN3_N_MAX; ++N)
    {
        for (ULONG M1 = GEN3_M1_MIN; M1 <= GEN3_M1_MAX; ++M1)
        {
            for (ULONG M2 = GEN3_M2_MIN; M2 <= GEN3_M2_MAX; ++M2)
            {
                if (M2 >= M1)
                {
                    continue;
                }

                ULONG M = 5 * (M1 + 2) + (M2 + 2);
                if ((M < GEN3_M_MIN) || (M > GEN3_M_MAX))
                {
                    continue;
                }

                ULONG Vco = (ULONG)(((ULONGLONG)GEN3_REFCLK_KHZ * M) / (N + 2));
                if ((Vco < GEN3_VCO_MIN_KHZ) || (Vco > GEN3_VCO_MAX_KHZ))
                {
                    continue;
                }

                for (ULONG P1 = GEN3_P1_MIN; P1 <= GEN3_P1_MAX; ++P1)
                {
                    ULONG P = P1 * P2;
                    if ((P < GEN3_P_MIN) || (P > GEN3_P_MAX))
                    {
                        continue;
                    }

                    ULONG Dot = Vco / P;
                    if ((Dot < GEN3_DOT_MIN_KHZ) || (Dot > GEN3_DOT_MAX_KHZ))
                    {
                        continue;
                    }

                    ULONG Error = (Dot > TargetKHz) ? (Dot - TargetKHz) : (TargetKHz - Dot);
                    if (Error < BestError)
                    {
                        BestError = Error;
                        Best->N = N;
                        Best->M1 = M1;
                        Best->M2 = M2;
                        Best->P1 = P1;
                        Best->P2 = P2;
                        Best->VcoKHz = Vco;
                        Best->DotKHz = Dot;
                        Found = TRUE;
                    }
                }
            }
        }
    }

    return Found;
}

static NTSTATUS Gen3AllocateGttFramebuffer(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Dev->FbMdl = NULL;
    Dev->FbApertureOffset = 0;
    Dev->FbSizeBytes = 0;

    if ((Dev->GttBase == NULL) || (Dev->AperturePhys.QuadPart == 0))
    {
        IGFX_LOG_WARN("Gen3: Separate GTT not mapped; falling back to stolen memory at offset 0");
        return STATUS_SUCCESS;
    }

    ULONG StartPage = GEN3_GTT_FB_OFFSET >> PAGE_SHIFT;
    ULONG NumPages  = GEN3_GTT_FB_MAX_SIZE >> PAGE_SHIFT;
    ULONG MaxGttPages = (ULONG)(Dev->GttSize / sizeof(ULONG));

    if (((StartPage + NumPages) > MaxGttPages) ||
        ((GEN3_GTT_FB_OFFSET + GEN3_GTT_FB_MAX_SIZE) > Dev->ApertureSize))
    {
        IGFX_LOG_WARN("Gen3: Aperture/GTT too small for 8 MB FB at 0x%X; falling back to offset 0",
                      GEN3_GTT_FB_OFFSET);
        return STATUS_SUCCESS;
    }

    PHYSICAL_ADDRESS LowAddr;
    PHYSICAL_ADDRESS HighAddr;
    PHYSICAL_ADDRESS SkipBytes;
    LowAddr.QuadPart = 0;
    HighAddr.QuadPart = 0xFFFFFFFFULL; // Gen 3 32-bit physical address space
    SkipBytes.QuadPart = 0;

    PMDL Mdl = MmAllocatePagesForMdlEx(LowAddr,
                                       HighAddr,
                                       SkipBytes,
                                       GEN3_GTT_FB_MAX_SIZE,
                                       MmWriteCombined,
                                       MM_ALLOCATE_FULLY_REQUIRED);
    if (Mdl == NULL)
    {
        IGFX_LOG_WARN("Gen3: MmAllocatePagesForMdlEx(%u bytes) failed; falling back to stolen memory at offset 0",
                      GEN3_GTT_FB_MAX_SIZE);
        return STATUS_SUCCESS;
    }

    PPFN_NUMBER PfnArray = MmGetMdlPfnArray(Mdl);
    for (ULONG i = 0; i < NumPages; ++i)
    {
        ULONG Pte = ((ULONG)(PfnArray[i] << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID;
        WRITE_REGISTER_ULONG(&Dev->GttBase[StartPage + i], Pte);
    }

    // Posting read to flush GTT writes
    (VOID)READ_REGISTER_ULONG(&Dev->GttBase[StartPage + NumPages - 1]);

    Dev->FbMdl = Mdl;
    Dev->FbApertureOffset = GEN3_GTT_FB_OFFSET;
    Dev->FbSizeBytes = GEN3_GTT_FB_MAX_SIZE;

    IGFX_LOG_INFO("Gen3: Mapped %u KB GTT framebuffer at Aperture+0x%08X (Phys=0x%08I64X)",
                  GEN3_GTT_FB_MAX_SIZE / 1024,
                  Dev->FbApertureOffset,
                  Dev->AperturePhys.QuadPart + Dev->FbApertureOffset);

    return STATUS_SUCCESS;
}

static NTSTATUS Gen3Init(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo)
{
    PAGED_CODE();

    if ((DeviceInfo->TranslatedResourceList == NULL) || (DeviceInfo->TranslatedResourceList->Count == 0))
    {
        IGFX_LOG_ERR("Gen3Init: Missing TranslatedResourceList");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    // Walk translated PCI memory resources.
    // On 915G/945G (HasSeparateGttBar == TRUE):
    //   - Memory resource 0: MMIO (512 KB, BAR 0)
    //   - Memory resource 1: GMADR aperture (128 MB / 256 MB, BAR 2)
    //   - Memory resource 2: GTT PTEs (256 KB / 512 KB, BAR 3)
    // On G33/Pineview (HasSeparateGttBar == FALSE):
    //   - Memory resource 0: GTTMMADR (MMIO + GTT combined, 512 KB / 1 MB)
    //   - Memory resource 1: GMADR aperture (256 MB)
    ULONG MemBarIndex = 0;
    const CM_FULL_RESOURCE_DESCRIPTOR* FullDesc = &DeviceInfo->TranslatedResourceList->List[0];
    const CM_PARTIAL_RESOURCE_LIST* PartialList = &FullDesc->PartialResourceList;

    for (ULONG i = 0; i < PartialList->Count; ++i)
    {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR* Desc = &PartialList->PartialDescriptors[i];
        if (Desc->Type != CmResourceTypeMemory)
        {
            continue;
        }

        IGFX_LOG_INFO("Gen3 Memory Resource #%lu: Phys=0x%08I64X Len=0x%08X",
                      MemBarIndex,
                      Desc->u.Memory.Start.QuadPart,
                      Desc->u.Memory.Length);

        if (MemBarIndex == 0)
        {
            Dev->MmioPhys = Desc->u.Memory.Start;
            Dev->MmioSize = Desc->u.Memory.Length;
        }
        else if (MemBarIndex == 1)
        {
            Dev->AperturePhys = Desc->u.Memory.Start;
            Dev->ApertureSize = Desc->u.Memory.Length;
        }
        else if ((MemBarIndex == 2) && Dev->ChipInfo->HasSeparateGttBar)
        {
            Dev->GttPhys = Desc->u.Memory.Start;
            Dev->GttSize = Desc->u.Memory.Length;
        }

        MemBarIndex++;
    }

    if ((Dev->MmioPhys.QuadPart == 0) || (Dev->MmioSize < GEN3_MMIO_SIZE))
    {
        IGFX_LOG_ERR("Gen3Init: Invalid MMIO BAR (Phys=0x%08I64X, Size=0x%IX)",
                     Dev->MmioPhys.QuadPart, Dev->MmioSize);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Dev->MmioBase = (volatile ULONG*)MmMapIoSpace(Dev->MmioPhys, Dev->MmioSize, MmNonCached);
    if (Dev->MmioBase == NULL)
    {
        IGFX_LOG_ERR("Gen3Init: MmMapIoSpace failed for MMIO");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Dev->ChipInfo->HasSeparateGttBar && (Dev->GttPhys.QuadPart != 0) && (Dev->GttSize > 0))
    {
        Dev->GttBase = (volatile ULONG*)MmMapIoSpace(Dev->GttPhys, Dev->GttSize, MmNonCached);
        if (Dev->GttBase == NULL)
        {
            IGFX_LOG_WARN("Gen3Init: MmMapIoSpace failed for separate GTT BAR (non-fatal for Milestone 1)");
        }
    }

    IGFX_LOG_INFO("Gen3Init: Mapped MMIO=%p (0x%IX bytes), AperturePhys=0x%08I64X (0x%IX bytes), GTT=%p (0x%IX bytes)",
                  Dev->MmioBase, Dev->MmioSize,
                  Dev->AperturePhys.QuadPart, Dev->ApertureSize,
                  Dev->GttBase, Dev->GttSize);

    (VOID)Gen3AllocateGttFramebuffer(Dev);

    return STATUS_SUCCESS;
}

static VOID Gen3Cleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->FbMdl != NULL)
    {
        // Point Plane A back to offset 0 before clearing GTT entries so scanout never touches freed pages
        if (Dev->MmioBase != NULL)
        {
            IntelWrite32(Dev, INTEL_REG_DSPABASE, 0);
            IntelPostingRead32(Dev, INTEL_REG_DSPABASE);
            Gen3SleepMs(20);
        }

        if (Dev->GttBase != NULL)
        {
            ULONG StartPage = Dev->FbApertureOffset >> PAGE_SHIFT;
            ULONG NumPages  = Dev->FbSizeBytes >> PAGE_SHIFT;
            for (ULONG i = 0; i < NumPages; ++i)
            {
                WRITE_REGISTER_ULONG(&Dev->GttBase[StartPage + i], 0);
            }
            (VOID)READ_REGISTER_ULONG(&Dev->GttBase[StartPage + NumPages - 1]);
        }

        MmFreePagesFromMdl(Dev->FbMdl);
        ExFreePool(Dev->FbMdl);
        Dev->FbMdl = NULL;
        Dev->FbApertureOffset = 0;
        Dev->FbSizeBytes = 0;
    }

    if (Dev->GttBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->GttBase, Dev->GttSize);
        Dev->GttBase = NULL;
    }

    if (Dev->MmioBase != NULL)
    {
        MmUnmapIoSpace((PVOID)Dev->MmioBase, Dev->MmioSize);
        Dev->MmioBase = NULL;
    }
}

static VOID Gen3DumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL)
    {
        return;
    }

    IGFX_LOG_INFO("=== Gen3 Hardware State Dump (%s) ===", Dev->ChipInfo->Name);
    IGFX_LOG_INFO("  PGTBL_CTL  = 0x%08X   VGACNTRL   = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_PGTBL_CTL),
                  IntelRead32(Dev, INTEL_REG_VGACNTRL));
    IGFX_LOG_INFO("  ADPA       = 0x%08X   DPLL_A     = 0x%08X   FPA0 = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_ADPA),
                  IntelRead32(Dev, INTEL_REG_DPLL_A),
                  IntelRead32(Dev, INTEL_REG_FPA0));
    IGFX_LOG_INFO("  PIPEACONF  = 0x%08X   PIPEASRC   = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_PIPEACONF),
                  IntelRead32(Dev, INTEL_REG_PIPEASRC));
    IGFX_LOG_INFO("  HTOTAL_A   = 0x%08X   VTOTAL_A   = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_HTOTAL_A),
                  IntelRead32(Dev, INTEL_REG_VTOTAL_A));
    IGFX_LOG_INFO("  DSPACNTR   = 0x%08X   DSPASTRIDE = 0x%08X   DSPABASE = 0x%08X",
                  IntelRead32(Dev, INTEL_REG_DSPACNTR),
                  IntelRead32(Dev, INTEL_REG_DSPASTRIDE),
                  IntelRead32(Dev, INTEL_REG_DSPABASE));
}

static NTSTATUS Gen3SetMode(_Inout_ INTEL_HW_DEVICE*            Dev,
                            _In_    ULONG                       Pipe,
                            _In_    const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev->MmioBase == NULL) || (Timing == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Pipe != 0)
    {
        IGFX_LOG_ERR("Gen3SetMode: Only Pipe A (0) is currently implemented (requested Pipe %lu)", Pipe);
        return STATUS_NOT_SUPPORTED;
    }

    GEN3_DPLL_PARAMS Pll;
    if (!Gen3FindBestPll(Timing->PixelClockKHz, &Pll))
    {
        IGFX_LOG_ERR("Gen3SetMode: Failed to find DPLL parameters for %lu kHz", Timing->PixelClockKHz);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Gen3SetMode: %lux%lu (clk=%lu kHz -> actual=%lu kHz, N=%lu M1=%lu M2=%lu P1=%lu P2=%lu, stride=%lu, off=0x%X)",
                  Timing->HActive, Timing->VActive,
                  Timing->PixelClockKHz, Pll.DotKHz,
                  Pll.N, Pll.M1, Pll.M2, Pll.P1, Pll.P2,
                  Timing->Pitch, Timing->FbOffset);

    // 1. Disable Primary Plane A and flush with DSPABASE write
    ULONG DspCntr = IntelRead32(Dev, INTEL_REG_DSPACNTR);
    if (DspCntr & GEN3_DISPPLANE_ENABLE)
    {
        IntelWrite32(Dev, INTEL_REG_DSPACNTR, DspCntr & ~GEN3_DISPPLANE_ENABLE);
        IntelWrite32(Dev, INTEL_REG_DSPABASE, IntelRead32(Dev, INTEL_REG_DSPABASE));
        IntelPostingRead32(Dev, INTEL_REG_DSPABASE);
        Gen3SleepMs(20);
    }

    // 2. Disable Pipe A before reprogramming DPLL and timings
    ULONG PipeConf = IntelRead32(Dev, INTEL_REG_PIPEACONF);
    if (PipeConf & GEN3_PIPECONF_ENABLE)
    {
        IntelWrite32(Dev, INTEL_REG_PIPEACONF, PipeConf & ~GEN3_PIPECONF_ENABLE);
        IntelPostingRead32(Dev, INTEL_REG_PIPEACONF);
        Gen3SleepMs(20);
    }

    // 3. Ensure legacy VGA display is disabled
    ULONG VgaCntrl = IntelRead32(Dev, INTEL_REG_VGACNTRL);
    IntelWrite32(Dev, INTEL_REG_VGACNTRL, VgaCntrl | GEN3_VGA_DISP_DISABLE);
    IntelPostingRead32(Dev, INTEL_REG_VGACNTRL);

    // 4. Program FPA0 / FPA1 divisors
    ULONG FpVal = (Pll.N << GEN3_FP_N_SHIFT) | (Pll.M1 << GEN3_FP_M1_SHIFT) | (Pll.M2 << GEN3_FP_M2_SHIFT);
    IntelWrite32(Dev, INTEL_REG_FPA0, FpVal);
    IntelWrite32(Dev, INTEL_REG_FPA1, FpVal);

    // 5. Program DPLL_A and wait 150 us for PLL warmup
    ULONG P1Shift = Dev->ChipInfo->IsPineview ? GEN3_DPLL_P1_DIV_SHIFT_PNV : GEN3_DPLL_P1_DIV_SHIFT;
    ULONG DpllVal = GEN3_DPLL_VCO_ENABLE
                  | GEN3_DPLL_VGA_MODE_DIS
                  | GEN3_DPLL_MODE_DAC_SERIAL
                  | ((Pll.P2 == GEN3_P2_FAST) ? GEN3_DPLL_P2_DAC_DIV_5 : GEN3_DPLL_P2_DAC_DIV_10)
                  | ((1u << (Pll.P1 - 1)) << P1Shift)
                  | GEN3_DPLL_REF_SEL_DREFCLK;

    IntelWrite32(Dev, INTEL_REG_DPLL_A, DpllVal & ~GEN3_DPLL_VCO_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_DPLL_A);
    KeStallExecutionProcessor(150);

    IntelWrite32(Dev, INTEL_REG_DPLL_A, DpllVal);
    IntelPostingRead32(Dev, INTEL_REG_DPLL_A);
    KeStallExecutionProcessor(150);

    // 6. Program Pipe A horizontal & vertical timings
    IntelWrite32(Dev, INTEL_REG_HTOTAL_A, ((Timing->HTotal - 1) << 16) | (Timing->HActive - 1));
    IntelWrite32(Dev, INTEL_REG_HBLANK_A, ((Timing->HTotal - 1) << 16) | (Timing->HActive - 1));
    IntelWrite32(Dev, INTEL_REG_HSYNC_A,  ((Timing->HSyncEnd - 1) << 16) | (Timing->HSyncStart - 1));
    IntelWrite32(Dev, INTEL_REG_VTOTAL_A, ((Timing->VTotal - 1) << 16) | (Timing->VActive - 1));
    IntelWrite32(Dev, INTEL_REG_VBLANK_A, ((Timing->VTotal - 1) << 16) | (Timing->VActive - 1));
    IntelWrite32(Dev, INTEL_REG_VSYNC_A,  ((Timing->VSyncEnd - 1) << 16) | (Timing->VSyncStart - 1));
    IntelWrite32(Dev, INTEL_REG_PIPEASRC, ((Timing->HActive - 1) << 16) | (Timing->VActive - 1));

    // 7. Enable Pipe A
    IntelWrite32(Dev, INTEL_REG_PIPEACONF, GEN3_PIPECONF_ENABLE);
    IntelPostingRead32(Dev, INTEL_REG_PIPEACONF);
    Gen3SleepMs(5);

    // 8. Program Analog CRT port (ADPA) on Pipe A with mode sync polarities
    ULONG AdpaVal = GEN3_ADPA_DAC_ENABLE | GEN3_ADPA_PIPE_SELECT_A;
    if (Timing->HSyncPositive)
    {
        AdpaVal |= GEN3_ADPA_HSYNC_ACTIVE_HIGH;
    }
    if (Timing->VSyncPositive)
    {
        AdpaVal |= GEN3_ADPA_VSYNC_ACTIVE_HIGH;
    }
    IntelWrite32(Dev, INTEL_REG_ADPA, AdpaVal);
    IntelPostingRead32(Dev, INTEL_REG_ADPA);

    // 9. Program and enable Primary Plane A (32bpp BGRX8888, linear)
    IntelWrite32(Dev, INTEL_REG_DSPASTRIDE, Timing->Pitch);
    IntelWrite32(Dev, INTEL_REG_DSPACNTR,
                 GEN3_DISPPLANE_ENABLE | GEN3_DISPPLANE_BGRX888 | GEN3_DISPPLANE_SEL_PIPE_A);
    IntelWrite32(Dev, INTEL_REG_DSPABASE, Timing->FbOffset);
    IntelPostingRead32(Dev, INTEL_REG_DSPABASE);

    Gen3DumpState(Dev);
    return STATUS_SUCCESS;
}

static NTSTATUS Gen3SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                      _In_    ULONG            Pipe,
                                      _In_    ULONG            Offset,
                                      _In_    ULONG            Pitch)
{
    PAGED_CODE();

    if ((Dev->MmioBase == NULL) || (Pipe != 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    IntelWrite32(Dev, INTEL_REG_DSPASTRIDE, Pitch);
    IntelWrite32(Dev, INTEL_REG_DSPABASE, Offset);
    IntelPostingRead32(Dev, INTEL_REG_DSPABASE);

    return STATUS_SUCCESS;
}

static const INTEL_HW_OPS g_Gen3HwOps =
{
    Gen3Init,
    Gen3Cleanup,
    Gen3DumpState,
    Gen3SetMode,
    Gen3SetPrimarySurface
};

const INTEL_HW_OPS* Gen3GetHwOps(VOID)
{
    PAGED_CODE();
    return &g_Gen3HwOps;
}
