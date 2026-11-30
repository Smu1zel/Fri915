/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_hw.cxx

Abstract:

    Intel Gen 3 (GMA 900 / 915G / 945G / G33 / Pineview) hardware backend.
    Handles PCI BAR discovery, MMIO/GTT mapping, diagnostic state dumps,
    and Gen 3 display modesetting.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"

#pragma code_seg("PAGE")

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

    return STATUS_SUCCESS;
}

static VOID Gen3Cleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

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

    UNREFERENCED_PARAMETER(Dev);
    UNREFERENCED_PARAMETER(Pipe);
    UNREFERENCED_PARAMETER(Timing);

    // Implemented in Milestone 1.5 (DPLL, Pipe timings, ADPA, Plane A)
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS Gen3SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev,
                                      _In_    ULONG            Pipe,
                                      _In_    ULONG            Offset,
                                      _In_    ULONG            Pitch)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(Dev);
    UNREFERENCED_PARAMETER(Pipe);
    UNREFERENCED_PARAMETER(Offset);
    UNREFERENCED_PARAMETER(Pitch);

    // Implemented in Milestone 1.5
    return STATUS_NOT_IMPLEMENTED;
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
