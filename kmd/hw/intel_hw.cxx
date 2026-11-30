/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    intel_hw.cxx

Abstract:

    Generation-agnostic Intel GPU detection, PCI config reading, and
    generation backend dispatch.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "intel_hw.hxx"
#include "gen3_hw.hxx"

#pragma code_seg("PAGE")

static const INTEL_CHIP_INFO g_IntelChipTable[] =
{
    // Gen 3 (GMA 900 / 915 family - separate GTT BAR at BAR 3)
    { PCI_DEVICE_ID_INTEL_915G,   INTEL_GEN_3, FALSE, FALSE, TRUE,  "Intel GMA 900 (915G/GV)" },
    { PCI_DEVICE_ID_INTEL_E7221,  INTEL_GEN_3, FALSE, FALSE, TRUE,  "Intel GMA 900 (E7221)" },
    { PCI_DEVICE_ID_INTEL_915GM,  INTEL_GEN_3, TRUE,  FALSE, TRUE,  "Intel GMA 900 (915GM)" },

    // Gen 3 (GMA 950 / 945 family - separate GTT BAR at BAR 3)
    { PCI_DEVICE_ID_INTEL_945G,   INTEL_GEN_3, FALSE, FALSE, TRUE,  "Intel GMA 950 (945G)" },
    { PCI_DEVICE_ID_INTEL_945GM,  INTEL_GEN_3, TRUE,  FALSE, TRUE,  "Intel GMA 950 (945GM)" },
    { PCI_DEVICE_ID_INTEL_945GME, INTEL_GEN_3, TRUE,  FALSE, TRUE,  "Intel GMA 950 (945GME)" },

    // Gen 3.5 (G33 / Pineview - GTT mapped inside MMIO BAR)
    { PCI_DEVICE_ID_INTEL_G33_D,  INTEL_GEN_3, FALSE, FALSE, FALSE, "Intel GMA 3100 (G33)" },
    { PCI_DEVICE_ID_INTEL_Q35_D,  INTEL_GEN_3, FALSE, FALSE, FALSE, "Intel GMA 3100 (Q35)" },
    { PCI_DEVICE_ID_INTEL_Q33_D,  INTEL_GEN_3, FALSE, FALSE, FALSE, "Intel GMA 3100 (Q33)" },
    { PCI_DEVICE_ID_INTEL_PNV_D,  INTEL_GEN_3, FALSE, TRUE,  FALSE, "Intel GMA 3150 (Pineview Desktop)" },
    { PCI_DEVICE_ID_INTEL_PNV_M,  INTEL_GEN_3, TRUE,  TRUE,  FALSE, "Intel GMA 3150 (Pineview Mobile)" },
};

const INTEL_CHIP_INFO* IntelHwLookupChip(_In_ USHORT DeviceId)
{
    PAGED_CODE();

    for (ULONG i = 0; i < RTL_NUMBER_OF(g_IntelChipTable); ++i)
    {
        if (g_IntelChipTable[i].DeviceId == DeviceId)
        {
            return &g_IntelChipTable[i];
        }
    }

    return NULL;
}

NTSTATUS IntelHwInitialize(_Inout_ INTEL_HW_DEVICE*         Dev,
                           _In_    const DXGKRNL_INTERFACE* DxgkInterface,
                           _In_    const DXGK_DEVICE_INFO*  DeviceInfo)
{
    PAGED_CODE();

    if ((Dev == NULL) || (DxgkInterface == NULL) || (DeviceInfo == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Dev, sizeof(*Dev));

    // Read standard PCI configuration header (first 64 bytes)
    PCI_COMMON_HEADER PciHeader;
    RtlZeroMemory(&PciHeader, sizeof(PciHeader));

    ULONG BytesRead = 0;
    NTSTATUS Status = DxgkInterface->DxgkCbReadDeviceSpace(
        DxgkInterface->DeviceHandle,
        DXGK_WHICHSPACE_CONFIG,
        &PciHeader,
        0,
        sizeof(PciHeader),
        &BytesRead);

    if (!NT_SUCCESS(Status) || (BytesRead < sizeof(PciHeader)))
    {
        IGFX_LOG_ERR("DxgkCbReadDeviceSpace(CONFIG) failed: 0x%08X (bytes=%lu)", Status, BytesRead);
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    }

    Dev->VendorId   = PciHeader.VendorID;
    Dev->DeviceId   = PciHeader.DeviceID;
    Dev->RevisionId = PciHeader.RevisionID;
    Dev->SubsysId   = ((ULONG)PciHeader.u.type0.SubSystemID << 16) | PciHeader.u.type0.SubVendorID;

    IGFX_LOG_INFO("Probed PCI device VEN_%04X&DEV_%04X (Rev 0x%02X, Subsys 0x%08X)",
                  Dev->VendorId, Dev->DeviceId, Dev->RevisionId, Dev->SubsysId);

    if (Dev->VendorId != INTEL_PCI_VENDOR_ID)
    {
        IGFX_LOG_ERR("Unsupported PCI vendor 0x%04X (expected 0x%04X)", Dev->VendorId, INTEL_PCI_VENDOR_ID);
        return STATUS_GRAPHICS_DRIVER_MISMATCH;
    }

    Dev->ChipInfo = IntelHwLookupChip(Dev->DeviceId);
    if (Dev->ChipInfo == NULL)
    {
        IGFX_LOG_ERR("Unsupported Intel PCI Device ID 0x%04X", Dev->DeviceId);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Matched hardware: %s (Gen %d)", Dev->ChipInfo->Name, Dev->ChipInfo->Generation);

    switch (Dev->ChipInfo->Generation)
    {
        case INTEL_GEN_3:
            Dev->Ops = Gen3GetHwOps();
            break;

        // Future: case INTEL_GEN_4: Dev->Ops = Gen4GetHwOps(); break;

        default:
            IGFX_LOG_ERR("No backend ops registered for Intel Gen %d", Dev->ChipInfo->Generation);
            return STATUS_NOT_SUPPORTED;
    }

    if ((Dev->Ops == NULL) || (Dev->Ops->Init == NULL))
    {
        return STATUS_NOT_IMPLEMENTED;
    }

    Status = Dev->Ops->Init(Dev, DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        IGFX_LOG_ERR("Hardware backend Init failed: 0x%08X", Status);
        IntelHwCleanup(Dev);
        return Status;
    }

    Dev->Initialized = TRUE;
    return STATUS_SUCCESS;
}

VOID IntelHwCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev == NULL)
    {
        return;
    }

    if ((Dev->Ops != NULL) && (Dev->Ops->Cleanup != NULL))
    {
        Dev->Ops->Cleanup(Dev);
    }

    Dev->Initialized = FALSE;
}

VOID IntelHwDumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if ((Dev != NULL) && Dev->Initialized && (Dev->Ops != NULL) && (Dev->Ops->DumpState != NULL))
    {
        Dev->Ops->DumpState(Dev);
    }
}
