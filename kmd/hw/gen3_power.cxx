/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_power.cxx

Abstract:

    Sleep, resume and monitor power of Gen 3, and the reset of a hung chip, which works like a
    very short sleep. In S3 the chip loses its registers.
    System memory survives, and with it the ring, the status page, the pointer
    images and on a Q35 also the page table. Nothing promises that for the page
    table on every board, so it is compared with a copy.

Environment:

    Kernel mode only

Notes:

    BIOS/scratch register save/restore lists and PCI reset handling follow
    i915_suspend.c and i915_drv.c of Linux 2.6.39, which have this license:

    Copyright 2003 Tungsten Graphics, Inc., Cedar Park, Texas.
    All Rights Reserved.
    Copyright 2008 (c) Intel Corporation
      Jesse Barnes <jbarnes@virtuousgeek.org>

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sub license,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the
    next paragraph) shall be included in all copies or substantial portions
    of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
    OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
    IN NO EVENT SHALL TUNGSTEN GRAPHICS AND/OR ITS SUPPLIERS BE LIABLE FOR
    ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
    TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
    SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_sdvo.hxx"
#include "gen3_tv.hxx"
#include "gen3_panel.hxx"
#include "gen3_cursor.hxx"
#include "gen3_overlay_hw.hxx"
#include "gen3_power.hxx"

#pragma code_seg("PAGE")

// Set up by the BIOS and hardly touched by this driver. The upper half of a masked
// register selects the bits that a write changes.
enum { ANY_CHIP, PINEVIEW_ONLY, PANEL_ONLY };
static const struct { ULONG Reg; BOOLEAN Masked; UCHAR Chips; } g_BiosRegs[] =
{
    { INTEL_REG_INSTPM,        TRUE  },
    { INTEL_REG_MI_ARB_STATE,  TRUE  },
    { INTEL_REG_CACHE_MODE_0,  TRUE  },
    { INTEL_REG_FW_BLC,        FALSE },
    { INTEL_REG_FW_BLC2,       FALSE },
    { INTEL_REG_DSPARB,        FALSE },
    { INTEL_REG_D_STATE,       FALSE },
    { INTEL_REG_DSPCLK_GATE_D, FALSE },
    { INTEL_REG_RENCLK_GATE_D1, FALSE },
    { INTEL_REG_RENCLK_GATE_D2, FALSE },
    { INTEL_REG_DSPFW1,        FALSE, PINEVIEW_ONLY },
    { INTEL_REG_DSPFW2,        FALSE, PINEVIEW_ONLY },
    { INTEL_REG_DSPFW3,        FALSE, PINEVIEW_ONLY },
    { INTEL_REG_PP_ON_DELAYS,  FALSE, PANEL_ONLY },
    { INTEL_REG_PP_OFF_DELAYS, FALSE, PANEL_ONLY },
    { INTEL_REG_PP_DIVISOR,    FALSE, PANEL_ONLY },
    { INTEL_REG_BLC_PWM_CTL,   FALSE, PANEL_ONLY },
};
// Scratch registers that the video BIOS keeps its own state in
static const struct { ULONG Reg; ULONG Count; } g_BiosScratch[] =
{
    { INTEL_REG_SWF0, 16 },
    { INTEL_REG_SWF1, 16 },
    { INTEL_REG_SWF3, 3 },
};
static_assert(RTL_NUMBER_OF(g_BiosRegs) + 16 + 16 + 3 <= INTEL_SAVED_REGS, "Room for the BIOS registers");

static VOID PowerSleepMs(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

// The BAR is larger than the table: one entry for every page of the aperture
static ULONG GttEntries(_In_ const INTEL_HW_DEVICE* Dev)
{
    return (ULONG)min(Dev->GttSize / sizeof(ULONG), Dev->ApertureSize >> PAGE_SHIFT);
}

NTSTATUS Gen3PowerInit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    // Up front, because going to sleep must not fail
    Dev->SavedGtt = (ULONG*)ExAllocatePoolWithTag(NonPagedPool, GttEntries(Dev) * sizeof(ULONG), 'ttGI');
    if (Dev->SavedGtt == NULL)
    {
        IGFX_LOG_ERR("No memory to keep the page table during sleep");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Dev->Powered = TRUE;
    return STATUS_SUCCESS;
}

VOID Gen3PowerCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->SavedGtt != NULL)
    {
        ExFreePoolWithTag(Dev->SavedGtt, 'ttGI');
        Dev->SavedGtt = NULL;
    }
}

static BOOLEAN ChipHasReg(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG i)
{
    return g_BiosRegs[i].Chips == ANY_CHIP ||
           (g_BiosRegs[i].Chips == PINEVIEW_ONLY ? Dev->ChipInfo->IsPineview : Dev->ChipInfo->HasPanelPort);
}

static VOID SaveBiosRegs(_Inout_ INTEL_HW_DEVICE* Dev)
{
    ULONG n = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosRegs); ++i)
    {
        Dev->SavedRegs[n++] = ChipHasReg(Dev, i) ? IntelRead32(Dev, g_BiosRegs[i].Reg) : 0;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosScratch); ++i)
    {
        for (ULONG j = 0; j < g_BiosScratch[i].Count; ++j)
        {
            Dev->SavedRegs[n++] = IntelRead32(Dev, g_BiosScratch[i].Reg + j * 4);
        }
    }
}

static VOID RestoreBiosRegs(_Inout_ INTEL_HW_DEVICE* Dev)
{
    ULONG n = 0;
    Gen3PanelUnlock(Dev); // Else the panel delays stay as they are
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosRegs); ++i, ++n)
    {
        if (!ChipHasReg(Dev, i)) continue;
        const ULONG Now = IntelRead32(Dev, g_BiosRegs[i].Reg);
        if (Now == Dev->SavedRegs[n]) continue;
        IGFX_LOG_INFO("  %05X: %08X now, was %08X", g_BiosRegs[i].Reg, Now, Dev->SavedRegs[n]);
        IntelWrite32(Dev, g_BiosRegs[i].Reg,
                     g_BiosRegs[i].Masked ? 0xFFFF0000u | Dev->SavedRegs[n] : Dev->SavedRegs[n]);
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosScratch); ++i)
    {
        for (ULONG j = 0; j < g_BiosScratch[i].Count; ++j)
        {
            IntelWrite32(Dev, g_BiosScratch[i].Reg + j * 4, Dev->SavedRegs[n++]);
        }
    }
}

static VOID DisplayOff(_Inout_ INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        const ULONG Plane = Gen3PlaneReg(P, INTEL_REG_DSPACNTR), Base = Gen3PlaneReg(P, INTEL_REG_DSPABASE);
        const ULONG Conf = Gen3PipeReg(P, INTEL_REG_PIPEACONF), Dpll = Gen3PipeReg(P, INTEL_REG_DPLL_A);
        ULONG Value = IntelRead32(Dev, Plane);
        if (Value & GEN3_DISPPLANE_ENABLE)
        {
            IntelWrite32(Dev, Plane, Value & ~GEN3_DISPPLANE_ENABLE);
            IntelWrite32(Dev, Base, IntelRead32(Dev, Base));
            IntelPostingRead32(Dev, Base);
            PowerSleepMs(20);
        }
        Value = IntelRead32(Dev, Conf);
        if (Value & GEN3_PIPECONF_ENABLE)
        {
            IntelWrite32(Dev, Conf, Value & ~GEN3_PIPECONF_ENABLE);
            IntelPostingRead32(Dev, Conf);
            Gen3ReleaseRing(Dev);
            PowerSleepMs(20);
        }
        if (Dev->Panel && P->PipeB) Gen3PanelDark(Dev);
        IntelWrite32(Dev, Dpll, IntelRead32(Dev, Dpll) & ~GEN3_DPLL_VCO_ENABLE);
        IntelPostingRead32(Dev, Dpll);
    }
}

static VOID PowerDown(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN KeepDisplay)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3CursorAllow(Dev, &Dev->Pipes[i], FALSE);
    Gen3StopSelfRefresh(Dev);
    Gen3PanelStopDimming(Dev);
    if (Dev->SubmissionStopped) Gen3OverlayLost(Dev);
    if (!KeepDisplay)
    {
        Gen3SetOutput(Dev, Dev->PortsOn, FALSE);
        DisplayOff(Dev);
    }

    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

    SaveBiosRegs(Dev);
    Dev->SavedPgtblCtl = IntelRead32(Dev, INTEL_REG_PGTBL_CTL);
    Gen3GetChipsetFlush(Dev, Dev->SavedChipsetFlush);
    // From here on page table changes go to the copy, and interrupts are not ours.
    READ_REGISTER_BUFFER_ULONG((PULONG)Dev->GttBase, Dev->SavedGtt, GttEntries(Dev));
    Dev->Powered = FALSE;
}

// Windows has stopped sending work. Let the chip finish what it has.
static VOID FinishWork(_Inout_ INTEL_HW_DEVICE* Dev)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3OverlayAllow(Dev, &Dev->Pipes[i], FALSE);
    ULONG Head = 0, Waited = 0;
    for (; Waited < 100; ++Waited)
    {
        Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
        if (Head == Dev->RingTail) break;
        PowerSleepMs(1);
    }
    if (Head != Dev->RingTail) IGFX_LOG_WARN("PRB0 still busy before sleep: head=%x tail=%x", Head, Dev->RingTail);
    Gen3StopSubmission(Dev);
}

static VOID PowerUp(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const ULONG Entries = GttEntries(Dev);
    const ULONG Control = IntelRead32(Dev, INTEL_REG_PGTBL_CTL);
    IGFX_LOG_INFO("Power up: PGTBL_CTL=%08X was %08X, DPLL=%08X PIPE=%08X SDVOB=%08X VGACNTRL=%08X",
                  Control, Dev->SavedPgtblCtl, IntelRead32(Dev, Gen3PipeReg(&Dev->Pipes[0], INTEL_REG_DPLL_A)),
                  IntelRead32(Dev, Gen3PipeReg(&Dev->Pipes[0], INTEL_REG_PIPEACONF)), IntelRead32(Dev, INTEL_REG_SDVOB),
                  IntelRead32(Dev, INTEL_REG_VGACNTRL));

    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    RestoreBiosRegs(Dev);
    Gen3RestoreChipsetFlush(Dev);

    if (Control != Dev->SavedPgtblCtl)
    {
        IntelWrite32(Dev, INTEL_REG_PGTBL_CTL, Dev->SavedPgtblCtl);
        IntelPostingRead32(Dev, INTEL_REG_PGTBL_CTL);
    }
    ULONG Changed = 0, Wrong = 0;
    for (ULONG i = 0; i < Entries; ++i)
    {
        if (READ_REGISTER_ULONG(&Dev->GttBase[i]) == Dev->SavedGtt[i]) continue;
        WRITE_REGISTER_ULONG(&Dev->GttBase[i], Dev->SavedGtt[i]);
        if (READ_REGISTER_ULONG(&Dev->GttBase[i]) != Dev->SavedGtt[i]) ++Wrong;
        ++Changed;
    }
    if (Wrong) IGFX_LOG_ERR("%lu page table entries did not take", Wrong);
    IGFX_LOG_INFO("Restored %lu of %lu page table entries", Changed, Entries);

    IntelWrite32(Dev, INTEL_REG_GMBUS0, 0); // The pins are ours again, see Gen3DetectOutput
    Gen3KillPointer(Dev);
    Dev->PortsOn = 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        Dev->Pipes[i].CursorShown = FALSE;
        Dev->Pipes[i].ModeSet = FALSE; // The BIOS may have used the display since
        Dev->Pipes[i].WireKHz = 0;
    }
    Dev->Powered = TRUE;
    Gen3ProgramRing(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].Flip.Watch = 0; // The interrupt source is off now
    Gen3EnableVSync(Dev, Dev->VSyncEnabled);
    Dev->SubmissionStopped = FALSE;
}

VOID Gen3SetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay)
{
    PAGED_CODE();

    if (!Dev->RingInitialized || Dev->Powered == On) return;
    const LONGLONG Start = KeQueryPerformanceCounter(NULL).QuadPart;
    if (On) PowerUp(Dev);
    else
    {
        FinishWork(Dev);
        PowerDown(Dev, KeepDisplay);
    }
    LARGE_INTEGER Frequency;
    const LONGLONG End = KeQueryPerformanceCounter(&Frequency).QuadPart;
    IGFX_LOG_INFO("Power %s in %lu ms", On ? "up" : "down", (ULONG)((End - Start) * 1000 / Frequency.QuadPart));
}

// Wait until these bits of the reset register read as Value.
static BOOLEAN ResetReached(_In_ PCI_SLOT_NUMBER Slot, _In_ UCHAR Bits, _In_ UCHAR Value)
{
    for (ULONG Waited = 0; Waited < 500; ++Waited)
    {
        UCHAR Now = 0xFF;
#pragma warning(suppress : 4996)
        HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Now, GEN3_PCI_RESET, 1);
        if ((Now & Bits) == Value) return TRUE;
        PowerSleepMs(1);
    }
    return FALSE;
}

// Everything restarts except the configuration space: the 3D engine, the blitter and the display.
static BOOLEAN ResetChip(_In_ const INTEL_HW_DEVICE* Dev)
{
    PCI_SLOT_NUMBER Slot;
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 2; // The graphics are always here
    UCHAR Control = 0;
#pragma warning(suppress : 4996)
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1) != 1) return FALSE;
    Control |= GEN3_PCI_RESET_REQUEST;
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1);
    KeStallExecutionProcessor(50);
    // The G33 class takes the request back itself when it is done.
    if (Dev->ChipInfo->NeedsGfxHws) return ResetReached(Slot, GEN3_PCI_RESET_REQUEST, 0);
    // Older chips stay in reset until told otherwise.
    const BOOLEAN Entered = ResetReached(Slot, GEN3_PCI_RESET_ACTIVE, GEN3_PCI_RESET_ACTIVE);
    Control &= ~GEN3_PCI_RESET_REQUEST;
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1);
    KeStallExecutionProcessor(50);
    return ResetReached(Slot, GEN3_PCI_RESET_ACTIVE, 0) && Entered;
}

NTSTATUS Gen3Reset(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->RingInitialized || !Dev->Powered) return STATUS_DEVICE_NOT_READY;
    const LONGLONG Start = KeQueryPerformanceCounter(NULL).QuadPart;
    Dev->Resets++;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        P->ResetMode = P->ResetMode || P->ModeSet;
    }
    Dev->ResetPorts = Dev->PortsOn;
    Gen3StopSubmission(Dev);
    IGFX_LOG_WARN("Reset %lu of the GPU: head=%x tail=%x completed=%lu submitted=%lu", Dev->Resets,
                  IntelRead32(Dev, INTEL_REG_PRB0_HEAD), Dev->RingTail,
                  Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX], Dev->SubmittedFence);

    // Take the rest of the work away before anything waits or writes the tail.
    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, IntelRead32(Dev, INTEL_REG_PRB0_TAIL));
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    PowerDown(Dev, FALSE);

    if (!ResetChip(Dev))
    {
        IGFX_LOG_ERR("The GPU did not come out of the reset");
        return STATUS_IO_TIMEOUT; // Windows stops with bug check 0x116
    }
    PowerUp(Dev);
    // Windows counts all work up to here as done. An interrupt must not report it once more.
    Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX] = Dev->ReportedFence = Dev->SubmittedFence;
    Dev->ReportedPreempt = Dev->HwsCpuBase[GEN3_HWS_PREEMPT_INDEX];

    LARGE_INTEGER Frequency;
    const LONGLONG End = KeQueryPerformanceCounter(&Frequency).QuadPart;
    IGFX_LOG_WARN("The GPU is back after %lu ms, head=%x CTL=%x", (ULONG)((End - Start) * 1000 / Frequency.QuadPart),
                  IntelRead32(Dev, INTEL_REG_PRB0_HEAD), IntelRead32(Dev, INTEL_REG_PRB0_CTL));
    return STATUS_SUCCESS;
}

// Which pipe sends to this port, if any does
static const INTEL_PIPE* PortPipe(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Port)
{
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        if (P->ModeSet && (P->Ports & Port) &&
            (IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEACONF)) & GEN3_PIPECONF_ENABLE)) return P;
    }
    return NULL;
}

VOID Gen3SetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!Dev->Powered) return;
    for (ULONG Port = INTEL_PORT_VGA; Port <= INTEL_PORT_TV; Port <<= 1)
    {
        if (!(Ports & Port) || !(Dev->PortsOn & Port) == !On) continue;
        // Without a running pipe there is nothing to send. Setting a mode turns the output on.
        if (On && !PortPipe(Dev, Port)) continue;
        if (Port == INTEL_PORT_TV && Dev->Tv == INTEL_TV_CHIP)
        {
            if (On) Gen3TvEnable(Dev);
            else Gen3TvDisable(Dev);
        }
        else if (Port == INTEL_PORT_DVI || Port == INTEL_PORT_TV)
        {
            if (On) Gen3SdvoEnable(Dev);
            else if (Port == INTEL_PORT_TV) Gen3SdvoTvOff(Dev);
            else Gen3SdvoDisable(Dev);
        }
        else if (Port == INTEL_PORT_PANEL) Gen3PanelPower(Dev, On);
        else
        {
            // Monitors go to standby when both sync signals stop.
            const ULONG Off = GEN3_ADPA_HSYNC_CNTL_DIS | GEN3_ADPA_VSYNC_CNTL_DIS;
            const ULONG Adpa = IntelRead32(Dev, INTEL_REG_ADPA) & ~(GEN3_ADPA_DAC_ENABLE | Off);
            IntelWrite32(Dev, INTEL_REG_ADPA, Adpa | (On ? GEN3_ADPA_DAC_ENABLE : Off));
            IntelPostingRead32(Dev, INTEL_REG_ADPA);
        }
        Dev->PortsOn = On ? Dev->PortsOn | Port : Dev->PortsOn & ~Port;
        IGFX_LOG_INFO("%s monitor %s", Port == INTEL_PORT_DVI ? "DVI" : Port == INTEL_PORT_VGA ? "VGA" : Port == INTEL_PORT_TV ? "TV" : "Panel", On ? "on" : "off");
    }
}
