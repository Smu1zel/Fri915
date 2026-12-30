/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_power.cxx

Abstract:

    Sleep, resume and monitor power of Gen 5, and the reset of a hung chip. It works like Gen 4, see
    ../gen4/gen4_power.cxx, but the display is in two chips and a register starts the reset.

Environment:

    Kernel mode only

Notes:

    The register save/restore list and the reset follow i915_suspend.c and
    i915_drv.c of Linux 2.6.39, which have this license:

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
#include "gen5_hw.hxx"
#include "gen5_panel.hxx"
#include "gen5_ports.hxx"
#include "gen5_power.hxx"
#include "../gen4/gen4_cursor.hxx"

#pragma code_seg("PAGE")

// Set up by the BIOS and hardly touched by this driver. The upper half of a masked
// register selects the bits that a write changes.
static const struct { ULONG Reg; BOOLEAN Masked; BOOLEAN MobileOnly; } g_BiosRegs[] =
{
    { INTEL_REG_INSTPM,         TRUE,  FALSE },
    { INTEL_REG_MI_ARB_STATE,   TRUE,  FALSE },
    { INTEL_REG_CACHE_MODE_0,   TRUE,  FALSE },
    { GEN5_REG_STANDBY,         FALSE, FALSE },
    { GEN5_REG_DREF,            FALSE, FALSE },
    { GEN5_REG_PP_ON_DELAYS,    FALSE, TRUE  },
    { GEN5_REG_PP_OFF_DELAYS,   FALSE, TRUE  },
    { GEN5_REG_PP_DIVISOR,      FALSE, TRUE  },
    { GEN5_REG_BLC_PCH_CTL2,    FALSE, TRUE  }, // The highest level before what uses it
    { GEN5_REG_BLC_PCH_CTL1,    FALSE, TRUE  },
    { GEN5_REG_BLC_CPU_CTL,     FALSE, TRUE  },
    { GEN5_REG_BLC_CPU_CTL2,    FALSE, TRUE  },
};
// Scratch registers that the video BIOS keeps its own state in
static const struct { ULONG Reg; ULONG Count; } g_BiosScratch[] =
{
    { INTEL_REG_SWF0, 16 },
    { INTEL_REG_SWF1, 16 },
    { INTEL_REG_SWF3, 3 },
};
static_assert(RTL_NUMBER_OF(g_BiosRegs) + 16 + 16 + 3 <= INTEL_SAVED_REGS, "Room for the BIOS registers");

// One entry for every page of the aperture
static ULONG GttEntries(_In_ const INTEL_HW_DEVICE* Dev)
{
    return (ULONG)min(Dev->GttSize / sizeof(ULONG), Dev->ApertureSize >> PAGE_SHIFT);
}

static BOOLEAN ChipHasReg(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG i)
{
    return !g_BiosRegs[i].MobileOnly || Dev->ChipInfo->HasPanelPort;
}

static VOID SaveBiosRegs(_Inout_ INTEL_HW_DEVICE* Dev)
{
    ULONG n = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosRegs); ++i)
        Dev->SavedRegs[n++] = ChipHasReg(Dev, i) ? IntelRead32(Dev, g_BiosRegs[i].Reg) : 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosScratch); ++i)
        for (ULONG j = 0; j < g_BiosScratch[i].Count; ++j)
            Dev->SavedRegs[n++] = IntelRead32(Dev, g_BiosScratch[i].Reg + j * 4);
}

static VOID RestoreBiosRegs(_Inout_ INTEL_HW_DEVICE* Dev)
{
    ULONG n = 0;
    Gen5PanelUnlock(Dev); // Else the panel delays stay as they are
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosRegs); ++i, ++n)
    {
        if (!ChipHasReg(Dev, i)) continue;
        const ULONG Now = IntelRead32(Dev, g_BiosRegs[i].Reg);
        if (Now == Dev->SavedRegs[n]) continue;
        IGFX_LOG_INFO("  %05X: %08X now, was %08X", g_BiosRegs[i].Reg, Now, Dev->SavedRegs[n]);
        // A mode set brings the reference clocks, step by step.
        if (g_BiosRegs[i].Reg == GEN5_REG_DREF) continue;
        IntelWrite32(Dev, g_BiosRegs[i].Reg,
                     g_BiosRegs[i].Masked ? 0xFFFF0000u | Dev->SavedRegs[n] : Dev->SavedRegs[n]);
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_BiosScratch); ++i)
        for (ULONG j = 0; j < g_BiosScratch[i].Count; ++j)
            IntelWrite32(Dev, g_BiosScratch[i].Reg + j * 4, Dev->SavedRegs[n++]);
}

// Also what the BIOS has lit
static VOID DisplayOff(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Gen5DviOff(Dev);
    Gen5DisplayPortOff(Dev);
    Gen5VgaOff(Dev);
    Gen5PanelDark(Dev);
    for (ULONG i = 0; i < 2; ++i)
    {
        Gen4PlaneOff(Dev, i ? GEN3_PLANE_B : 0);
        if (Gen5PipeDown(Dev, i != 0)) Gen4ReleaseRing(Dev);
    }
    Dev->PortsOn = 0;
}

static VOID PowerDown(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN KeepDisplay)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen4CursorAllow(Dev, &Dev->Pipes[i], FALSE);
    if (!KeepDisplay) DisplayOff(Dev);

    Gen5InterruptsOff(Dev);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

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
        Gen4SleepMs(1);
    }
    if (Head != Dev->RingTail) IGFX_LOG_WARN("PRB0 still busy before sleep: head=%x tail=%x", Head, Dev->RingTail);
    Gen4StopSubmission(Dev);
}

static VOID PowerUp(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Entries = GttEntries(Dev);
    IGFX_LOG_INFO("Power up: PGTBL_CTL=%08X was %08X, PIPEA=%08X PIPEB=%08X VGACNTRL=%08X", IntelRead32(Dev, INTEL_REG_PGTBL_CTL),
                  Dev->SavedPgtblCtl, IntelRead32(Dev, INTEL_REG_PIPEACONF), IntelRead32(Dev, INTEL_REG_PIPEBCONF),
                  IntelRead32(Dev, GEN5_REG_VGACNTRL));

    Gen5InterruptsOff(Dev);
    Gen5InitChip(Dev);
    RestoreBiosRegs(Dev);
    Gen4RestoreChipsetFlush(Dev);

    Gen4PageTableOn(Dev, Dev->SavedPgtblCtl);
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

    IntelWrite32(Dev, GEN5_REG_GMBUS0, 0); // The pins are ours again, see Gen5DetectOutput
    Gen4KillPointer(Dev);
    Dev->PortsOn = 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        Dev->Pipes[i].CursorShown = FALSE;
        Dev->Pipes[i].ModeSet = FALSE; // The BIOS may have used the display since
        Dev->Pipes[i].Flip.Watch = 0;  // The interrupt source is off now
    }
    Dev->Powered = TRUE;
    Gen5ProgramRing(Dev);
    Gen5EnableVSync(Dev, Dev->VSyncEnabled);
    Dev->SubmissionStopped = FALSE;
}

VOID Gen5SetPower(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN On, _In_ BOOLEAN KeepDisplay)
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

// Resets this part of the chip. The request goes away when it is done.
static BOOLEAN ResetPart(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Part)
{
    PAGED_CODE();

    IntelWrite32(Dev, GEN5_REG_RESET, Part | GEN5_RESET_REQUEST);
    for (ULONG Waited = 0; Waited < 500; ++Waited)
    {
        if (!(IntelRead32(Dev, GEN5_REG_RESET) & GEN5_RESET_REQUEST)) return TRUE;
        Gen4SleepMs(1);
    }
    return FALSE;
}

NTSTATUS Gen5Reset(_Inout_ INTEL_HW_DEVICE* Dev)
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
    Gen5InterruptsOff(Dev);
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, IntelRead32(Dev, INTEL_REG_PRB0_TAIL));
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    PowerDown(Dev, FALSE);

    const BOOLEAN Ok = ResetPart(Dev, GEN5_RESET_RENDER) && ResetPart(Dev, GEN5_RESET_MEDIA);
    IntelWrite32(Dev, GEN5_REG_RESET, 0);
    if (!Ok)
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
        if (P->ModeSet && (P->Ports & Port) && Gen4PipeRuns(Dev, P)) return P;
    }
    return NULL;
}

VOID Gen5SetOutput(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports, _In_ BOOLEAN On)
{
    PAGED_CODE();

    if (!Dev->Powered) return;
    for (ULONG Port = INTEL_PORT_VGA; Port <= INTEL_PORT_TV; Port <<= 1)
    {
        if (!(Ports & Port) || !(Dev->PortsOn & Port) == !On) continue;
        // Without a running pipe there is nothing to send. Setting a mode turns the output on.
        const INTEL_PIPE* P = On ? PortPipe(Dev, Port) : NULL;
        if (On && !P) continue;
        if (Port == INTEL_PORT_DVI)
        {
            if (On) Gen5DviOn(Dev, P->PipeB, &P->Mode);
            else Gen5DviOff(Dev);
        }
        else if (Port == INTEL_PORT_PANEL) Gen5PanelPower(Dev, On);
        else if (On) Gen5VgaOn(Dev, P->PipeB, &P->Mode);
        else Gen5VgaOff(Dev);
        Dev->PortsOn = On ? Dev->PortsOn | Port : Dev->PortsOn & ~Port;
        IGFX_LOG_INFO("%s monitor %s", Port == INTEL_PORT_DVI ? "DVI" : Port == INTEL_PORT_VGA ? "VGA" : "Panel", On ? "on" : "off");
    }
}
