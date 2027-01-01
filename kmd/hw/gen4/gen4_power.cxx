/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_power.cxx

Abstract:

    Sleep, resume and monitor power of Gen 4, and the reset of a hung chip, which works like a
    very short sleep. In S3 the chip loses its registers. System memory survives, and with it
    the ring, the status page and the pointer images. Nothing promises that for the page
    table, so it is compared with a copy.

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
#include "gen4_hw.hxx"
#include "gen4_regs.hxx"
#include "gen4_panel.hxx"
#include "gen4_cursor.hxx"
#include "gen4_decoder.hxx"
#include "gen4_dvi.hxx"
#include "gen4_power.hxx"
#include "../gen3/gen3_sdvo.hxx"

#pragma code_seg("PAGE")

// Set up by the BIOS and hardly touched by this driver. The upper half of a masked
// register selects the bits that a write changes.
static const struct { ULONG Reg; BOOLEAN Masked; BOOLEAN MobileOnly; } g_BiosRegs[] =
{
    { INTEL_REG_INSTPM,         TRUE,  FALSE },
    { INTEL_REG_MI_ARB_STATE,   TRUE,  FALSE },
    { INTEL_REG_CACHE_MODE_0,   TRUE,  FALSE },
    { INTEL_REG_DSPARB,         FALSE, FALSE },
    { INTEL_REG_D_STATE,        FALSE, FALSE },
    { INTEL_REG_DSPCLK_GATE_D,  FALSE, FALSE },
    { INTEL_REG_PP_ON_DELAYS,   FALSE, TRUE  },
    { INTEL_REG_PP_OFF_DELAYS,  FALSE, TRUE  },
    { INTEL_REG_PP_DIVISOR,     FALSE, TRUE  },
    { GEN4_REG_BLC_PWM_CTL2,    FALSE, TRUE  }, // Before the other one, which it gives a meaning
    { INTEL_REG_BLC_PWM_CTL,    FALSE, TRUE  },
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

// One entry for every page of the aperture
static ULONG GttEntries(_In_ const INTEL_HW_DEVICE* Dev)
{
    return (ULONG)min(Dev->GttSize / sizeof(ULONG), Dev->ApertureSize >> PAGE_SHIFT);
}

NTSTATUS Gen4PowerInit(_Inout_ INTEL_HW_DEVICE* Dev)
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

VOID Gen4PowerCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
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
    return !g_BiosRegs[i].MobileOnly || Dev->ChipInfo->HasPanelPort;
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
    Gen4PanelUnlock(Dev); // Else the panel delays stay as they are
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
    PAGED_CODE();

    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        const ULONG Dpll = Gen3PipeReg(P, INTEL_REG_DPLL_A);
        Gen4PlaneOff(Dev, P->PlaneBase);
        if (Gen4PipeOff(Dev, P->PipeB)) Gen4ReleaseRing(Dev);
        if (Dev->Panel && i == 0) Gen4PanelDark(Dev);
        IntelWrite32(Dev, Dpll, IntelRead32(Dev, Dpll) & ~GEN3_DPLL_VCO_ENABLE);
        IntelPostingRead32(Dev, Dpll);
    }
}

static VOID PowerDown(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN KeepDisplay)
{
    PAGED_CODE();

    Gen4StopSelfRefresh(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4CursorAllow(Dev, &Dev->Pipes[i], FALSE);
    if (!KeepDisplay)
    {
        Gen4SetOutput(Dev, Dev->PortsOn, FALSE);
        DisplayOff(Dev);
    }

    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    Gen4DecoderOff(Dev);

    SaveBiosRegs(Dev);
    Dev->SavedPgtblCtl = IntelRead32(Dev, INTEL_REG_PGTBL_CTL);
    Gen4GetChipsetFlush(Dev->SavedChipsetFlush);
    // From here on page table changes go to the copy, and interrupts are not ours.
    READ_REGISTER_BUFFER_ULONG((PULONG)Dev->GttBase, Dev->SavedGtt, GttEntries(Dev));
    Dev->Powered = FALSE;
}

// Windows has stopped sending work. Let the chip finish what it has.
static VOID FinishWork(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Head = 0, Waited = 0;
    for (; Waited < 100; ++Waited)
    {
        Head = IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK;
        if (Head == Dev->RingTail) break;
        PowerSleepMs(1);
    }
    if (Head != Dev->RingTail) IGFX_LOG_WARN("PRB0 still busy before sleep: head=%x tail=%x", Head, Dev->RingTail);
    Gen4StopSubmission(Dev);
}

static VOID PowerUp(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Entries = GttEntries(Dev);
    const ULONG Control = IntelRead32(Dev, INTEL_REG_PGTBL_CTL);
    IGFX_LOG_INFO("Power up: PGTBL_CTL=%08X was %08X, DPLL=%08X PIPE=%08X SDVOB=%08X VGACNTRL=%08X",
                  Control, Dev->SavedPgtblCtl, IntelRead32(Dev, Gen3PipeReg(&Dev->Pipes[0], INTEL_REG_DPLL_A)),
                  IntelRead32(Dev, Gen3PipeReg(&Dev->Pipes[0], INTEL_REG_PIPEACONF)), IntelRead32(Dev, INTEL_REG_SDVOB),
                  IntelRead32(Dev, INTEL_REG_VGACNTRL));

    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_IMR, 0xFFFFFFFFu);
    RestoreBiosRegs(Dev);
    Gen4InitClockGating(Dev);
    Gen4RestoreChipsetFlush(Dev);

    if (Control != Dev->SavedPgtblCtl || IntelIs4Series(Dev)) Gen4PageTableOn(Dev, Dev->SavedPgtblCtl);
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

    IntelWrite32(Dev, INTEL_REG_GMBUS0, 0); // The pins are ours again, see Gen4DetectOutput
    Gen4KillPointer(Dev);
    Dev->PortsOn = 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        Dev->Pipes[i].CursorShown = FALSE;
        Dev->Pipes[i].ModeSet = FALSE; // The BIOS may have used the display since
        Dev->Pipes[i].WireKHz = 0;
    }
    Dev->Powered = TRUE;
    Gen4ProgramRing(Dev);
    for (ULONG i = 0; i < Dev->PipeCount; ++i) Dev->Pipes[i].Flip.Watch = 0; // The interrupt source is off now
    Gen4EnableVSync(Dev, Dev->VSyncEnabled);
    Dev->SubmissionStopped = FALSE;
}

VOID Gen4SetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay)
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

#pragma code_seg(push)
#pragma code_seg()

// Resets this part of the chip. The request goes away when it is done, which takes far less than a millisecond.
static BOOLEAN ResetPart(_In_ UCHAR Part)
{
    PCI_SLOT_NUMBER Slot;
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 2; // The graphics are always here
    UCHAR Control = 0;
#pragma warning(suppress : 4996)
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1) != 1) return FALSE;
    Control = (UCHAR)((Control & ~GEN4_PCI_RESET_PARTS) | Part | GEN3_PCI_RESET_REQUEST);
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1);
    KeStallExecutionProcessor(50);
    for (ULONG Waited = 0; Waited < 500; ++Waited)
    {
        UCHAR Now = 0xFF;
#pragma warning(suppress : 4996)
        HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Now, GEN3_PCI_RESET, 1);
        if (!(Now & GEN3_PCI_RESET_REQUEST)) return TRUE;
        // Nothing may sleep in a DPC, so there it gets at most 10 ms.
        if (KeGetCurrentIrql() < DISPATCH_LEVEL) PowerSleepMs(1);
        else KeStallExecutionProcessor(20);
    }
    return FALSE;
}

BOOLEAN Gen4ResetDecoder(_In_ const INTEL_HW_DEVICE* Dev)
{
    // The video unit needs its clock for that, and the register goes back to zero at the end.
    IntelWrite32(Dev, GEN4_REG_VDECCLK_GATE_D, IntelRead32(Dev, GEN4_REG_VDECCLK_GATE_D) | GEN4_VDECCLK_DISABLE_VCP);
    IntelPostingRead32(Dev, GEN4_REG_VDECCLK_GATE_D);
    const BOOLEAN Ok = ResetPart(GEN4_PCI_RESET_MEDIA);
    IntelWrite32(Dev, GEN4_REG_VDECCLK_GATE_D, IntelRead32(Dev, GEN4_REG_VDECCLK_GATE_D) & ~GEN4_VDECCLK_DISABLE_VCP);
    IntelPostingRead32(Dev, GEN4_REG_VDECCLK_GATE_D);
    PCI_SLOT_NUMBER Slot;
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 2;
    UCHAR Control = 0;
#pragma warning(suppress : 4996)
    HalSetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Control, GEN3_PCI_RESET, 1);
    return Ok;
}

#pragma code_seg(pop)

// Everything that runs commands
static BOOLEAN ResetEngines(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!ResetPart(GEN4_PCI_RESET_RENDER)) return FALSE;
    return IntelIs4Series(Dev) ? Gen4ResetDecoder(Dev) : ResetPart(GEN4_PCI_RESET_MEDIA);
}

NTSTATUS Gen4Reset(_Inout_ INTEL_HW_DEVICE* Dev)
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
    Gen4StopSubmission(Dev);
    IGFX_LOG_WARN("Reset %lu of the GPU: head=%x tail=%x completed=%lu submitted=%lu", Dev->Resets,
                  IntelRead32(Dev, INTEL_REG_PRB0_HEAD), Dev->RingTail,
                  Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX], Dev->SubmittedFence);

    // Take the rest of the work away before anything waits or writes the tail.
    IntelWrite32(Dev, INTEL_REG_IER, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, IntelRead32(Dev, INTEL_REG_PRB0_TAIL));
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    PowerDown(Dev, FALSE);

    // The display goes with it.
    if (!ResetEngines(Dev))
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

VOID Gen4SetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!Dev->Powered) return;
    for (ULONG Port = INTEL_PORT_VGA; Port <= INTEL_PORT_TV; Port <<= 1)
    {
        if (!(Ports & Port) || !(Dev->PortsOn & Port) == !On) continue;
        // Without a running pipe there is nothing to send. Setting a mode turns the output on.
        if (On && !PortPipe(Dev, Port)) continue;
        if (Port == INTEL_PORT_DVI)
        {
            if (On) Gen4DviEnable(Dev);
            else Gen4DviDisable(Dev, TRUE);
        }
        else if (Port == INTEL_PORT_PANEL) Gen4PanelPower(Dev, On);
        else
        {
            // Monitors go to standby when both sync signals stop.
            const ULONG Off = GEN3_ADPA_HSYNC_CNTL_DIS | GEN3_ADPA_VSYNC_CNTL_DIS;
            const ULONG Adpa = IntelRead32(Dev, INTEL_REG_ADPA) & ~(GEN3_ADPA_DAC_ENABLE | Off);
            IntelWrite32(Dev, INTEL_REG_ADPA, Adpa | (On ? GEN3_ADPA_DAC_ENABLE : Off));
            IntelPostingRead32(Dev, INTEL_REG_ADPA);
        }
        Dev->PortsOn = On ? Dev->PortsOn | Port : Dev->PortsOn & ~Port;
        IGFX_LOG_INFO("%s monitor %s", Port == INTEL_PORT_DVI ? "DVI" : Port == INTEL_PORT_VGA ? "VGA" : "Panel", On ? "on" : "off");
    }
}
