/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_hw.cxx

Abstract:

    Backend for Gen 5, the HD Graphics of Westmere. The ring, the page table and the planes are those of
    the 4 series and come from ../gen4. New are the way from a pipe to its port, which leads
    through the chipset (gen5_link.cxx), and the interrupts.

Environment:

    Kernel mode only

Notes:

    Interrupts, mode setting and workarounds follow i915_irq.c,
    intel_display.c, intel_pm.c and intel_ringbuffer.c of Linux 2.6.39 and
    4.4, which have this license:

    Copyright 2003 Tungsten Graphics, Inc., Cedar Park, Texas.
    Copyright (c) 2006-2012 Intel Corporation

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice (including the next
    paragraph) shall be included in all copies or substantial portions of the
    Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Authors:
       Eric Anholt <eric@anholt.net>
       Jesse Barnes <jesse.barnes@intel.com>
       Eugeni Dodonov <eugeni.dodonov@intel.com>
       Zou Nan hai <nanhai.zou@intel.com>
       Xiang Hai hao <haihao.xiang@intel.com>

--*/

#include "bdd.hxx"
#include "gen5_hw.hxx"
#include "gen5_link.hxx"
#include "gen5_panel.hxx"
#include "gen5_ports.hxx"
#include "gen5_power.hxx"
#include "gen5_render.hxx"
#include "gen5_timing.hxx"
#include "../gen3/gen3_blt.hxx"
#include "../gen3/gen3_sdvo.hxx"
#include "../gen4/gen4_cursor.hxx"
#include "../gen4/gen4_timing.hxx"
#include "../intel_gamma.hxx"

static_assert(GEN5_HWS_SCRATCH_INDEX * 4 + GEN5_FENCE_FLUSHES * 128 <= PAGE_SIZE, "The scratch lines fit in the status page");

#pragma code_seg("PAGE")

// ---- Startup ----

// Called during startup, after sleep and after a reset.
VOID Gen5ProgramRing(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Gen5InterruptsOff(Dev);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    Gen4EmptyRing(Dev);
    IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_TAIL, 0);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);

    IntelWrite32(Dev, INTEL_REG_HWS_PGA, Dev->HwsHwAddress);
    IntelPostingRead32(Dev, INTEL_REG_HWS_PGA);

    IntelWrite32(Dev, INTEL_REG_PRB0_START, Dev->RingGttOffset);
    // The chip may take the head only now.
    if (IntelRead32(Dev, INTEL_REG_PRB0_HEAD) & GEN3_RING_HEAD_ADDR_MASK) IntelWrite32(Dev, INTEL_REG_PRB0_HEAD, 0);
    IntelWrite32(Dev, INTEL_REG_PRB0_CTL, ((Dev->RingSize - PAGE_SIZE) & 0x001FF000u) | GEN3_RING_VALID);
    IntelPostingRead32(Dev, INTEL_REG_PRB0_CTL);
    IntelWrite32(Dev, GEN4_REG_MI_MODE, GEN4_MI_MODE_VS_TIMER << GEN3_MASK_SHIFT | GEN4_MI_MODE_VS_TIMER);
    IntelWrite32(Dev, GEN5_REG_3D_CHICKEN2, GEN5_3D_CHICKEN2_WM_PIPELINED << GEN3_MASK_SHIFT | GEN5_3D_CHICKEN2_WM_PIPELINED);
    IntelWrite32(Dev, INTEL_REG_CACHE_MODE_0, GEN4_CACHE_NO_PIPELINED_FLUSH << GEN3_MASK_SHIFT | GEN4_CACHE_NO_PIPELINED_FLUSH);
    IntelWrite32(Dev, INTEL_REG_CACHE_MODE_0, GEN4_CACHE_RC_OP_FLUSH << GEN3_MASK_SHIFT);

    // The masks decide what gets through. The enables stay, because the handler changes two of them.
    Dev->MonitorIrq = FALSE; // Until Gen5WatchMonitors
    IntelWrite32(Dev, GEN5_REG_GTIMR, ~GEN5_GT_NOTIFY);
    IntelWrite32(Dev, GEN5_REG_GTIER, GEN5_GT_NOTIFY);
    IntelWrite32(Dev, GEN5_REG_SDEIER, GEN5_SDE_MONITORS);
    Gen5MaskDisplay(Dev);
    IntelWrite32(Dev, GEN5_REG_DEIER, GEN5_DE_MASTER | GEN5_DE_PCH | GEN5_DE_VBLANK_A | GEN5_DE_VBLANK_B);
    IntelPostingRead32(Dev, GEN5_REG_DEIER);
}

VOID Gen5InitChip(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    // Units that lose work when their clock stops
    IntelWrite32(Dev, GEN5_REG_CLOCK_GATE_3D_0, GEN5_CLOCK_GATE_3D_0);
    IntelWrite32(Dev, GEN5_REG_CLOCK_GATE_3D_1, GEN5_CLOCK_GATE_3D_1);
    IntelWrite32(Dev, GEN5_REG_DSPCLK_GATE_D, GEN5_DSPCLK_GATE);
    IntelWrite32(Dev, GEN5_REG_PCH_DSPCLK_GATE_D, GEN5_PCH_DPLS_GATE_DISABLE);
    IntelWrite32(Dev, GEN5_REG_CHICKEN2, IntelRead32(Dev, GEN5_REG_CHICKEN2) | GEN5_CHICKEN2);
    IntelWrite32(Dev, GEN5_REG_DISP_ARB_CTL, IntelRead32(Dev, GEN5_REG_DISP_ARB_CTL) | GEN5_DISP_ARB);
    if (Dev->ChipInfo->IsMobile) IntelWrite32(Dev, GEN5_REG_CHICKEN1, IntelRead32(Dev, GEN5_REG_CHICKEN1) | GEN5_CHICKEN1_FBCQ);

    // The memory never sleeps while there is a picture.
    IntelWrite32(Dev, GEN5_REG_WM3_LP, 0);
    IntelWrite32(Dev, GEN5_REG_WM2_LP, 0);
    IntelWrite32(Dev, GEN5_REG_WM1_LP, 0);
    IntelPostingRead32(Dev, GEN5_REG_WM1_LP);

    // Nor does the render engine. Its context is in memory that another driver may have used for that.
    if (!IntelRead32(Dev, GEN5_REG_POWER_CONTEXT)) return;
    IntelWrite32(Dev, GEN5_REG_STANDBY, IntelRead32(Dev, GEN5_REG_STANDBY) | GEN5_STANDBY_EXIT);
    IntelPostingRead32(Dev, GEN5_REG_STANDBY);
    ULONG Waited = 0;
    for (; Waited < 50 && (IntelRead32(Dev, GEN5_REG_STANDBY) & GEN5_STANDBY_STATE_MASK); ++Waited) Gen4SleepMs(1);
    if (Waited == 50) IGFX_LOG_WARN("The render engine does not wake up, RSTDBYCTL=%08X", IntelRead32(Dev, GEN5_REG_STANDBY));
    IntelWrite32(Dev, GEN5_REG_POWER_CONTEXT, 0);
    IntelPostingRead32(Dev, GEN5_REG_POWER_CONTEXT);
    IntelWrite32(Dev, GEN5_REG_STANDBY, IntelRead32(Dev, GEN5_REG_STANDBY) & ~GEN5_STANDBY_EXIT);
    IntelPostingRead32(Dev, GEN5_REG_STANDBY);
}

// Is there a panel, and which port has DVI?
static VOID Gen5DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Display before: HDMI=%08X %08X %08X DP=%08X %08X %08X %08X ADPA=%08X PIPEA=%08X PIPEB=%08X",
                  IntelRead32(Dev, GEN5_REG_HDMI_B), IntelRead32(Dev, GEN5_REG_HDMI_C), IntelRead32(Dev, GEN5_REG_HDMI_D),
                  IntelRead32(Dev, GEN5_REG_DP_A), IntelRead32(Dev, GEN5_REG_DP_B), IntelRead32(Dev, GEN5_REG_DP_C),
                  IntelRead32(Dev, GEN5_REG_DP_D), IntelRead32(Dev, GEN5_REG_ADPA),
                  IntelRead32(Dev, INTEL_REG_PIPEACONF), IntelRead32(Dev, INTEL_REG_PIPEBCONF));
    IGFX_LOG_INFO("Clocks before: DREF=%08X DPLLA=%08X DPLLB=%08X FDI=%08X", IntelRead32(Dev, GEN5_REG_DREF),
                  IntelRead32(Dev, GEN5_REG_DPLL_A), IntelRead32(Dev, GEN5_REG_DPLL_B), IntelRead32(Dev, GEN5_REG_FDI_PLL_BIOS));

    // Release the pins from the hardware I2C engine before bit-banging them.
    IntelWrite32(Dev, GEN5_REG_GMBUS0, 0);

    if (Dev->ChipInfo->HasPanelPort && Gen5PanelLit(Dev)) return;
    Gen5FindDviPort(Dev);
    // Nothing is lit, for example after the monitor was off or another driver was replaced.
    if (Dev->ChipInfo->HasPanelPort && !(IntelRead32(Dev, GEN5_REG_ADPA) & GEN3_ADPA_DAC_ENABLE) &&
        !(Dev->DviPins && Gen3HasDigitalMonitor(Dev, Dev->DviPins)) && Gen5PanelFromEdid(Dev)) Gen3ForgetSdvo(Dev);
}

// Two pictures at once need two ports. A panel is alone.
static VOID Gen5InitPipes(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Dvi = IntelHasDvi(Dev);
    Dev->MonitorPorts[0] = Dev->Panel ? INTEL_PORT_PANEL : Dvi ? INTEL_PORT_DVI : INTEL_PORT_VGA;
    Dev->MonitorPorts[1] = !Dev->Panel && Dvi ? INTEL_PORT_VGA : 0;
    Dev->PipeCount = Dev->MonitorPorts[1] ? 2 : 1;
    for (ULONG i = 0; i < INTEL_MAX_PIPES; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        P->Index = i;
        P->PipeB = Dev->Panel && Gen5PanelOnPipeB(Dev) ? i == 0 : i != 0;
        P->PlaneBase = P->PipeB ? GEN3_PLANE_B : 0; // Planes are fixed to their pipes.
        IntelGammaLinear(P->Gamma);
    }
    IGFX_LOG_INFO("%lu pipes, ports %lx and %lx", Dev->PipeCount, Dev->MonitorPorts[0], Dev->MonitorPorts[1]);
}

static NTSTATUS Gen5Init(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGK_DEVICE_INFO* DeviceInfo)
{
    PAGED_CODE();

    NTSTATUS Status = Gen4MapRegisters(Dev, DeviceInfo, GEN4_GTT_BAR_OFFSET_4S + GEN4_GTT_BAR_SIZE);
    if (!NT_SUCCESS(Status)) return Status;
    if (Gen5OnlyHasEdp(Dev))
    {
        // Better the basic driver of Windows than a black screen
        IGFX_LOG_ERR("The panel is at a DisplayPort of the processor, which is not supported");
        return STATUS_NOT_SUPPORTED;
    }

    const ULONG Control = Gen4TableControl(IntelRead32(Dev, INTEL_REG_PGTBL_CTL), Dev->Ggc);
    Dev->GttBase = Dev->MmioBase + GEN4_GTT_BAR_OFFSET_4S / sizeof(ULONG);
    Dev->GttSize = min(Gen4TableBytes(Control), Dev->MmioSize - GEN4_GTT_BAR_OFFSET_4S);
    Gen4PageTableOn(Dev, Control | GEN3_PGTBL_ENABLED);
    IGFX_LOG_INFO("Gen5Init: registers %p (0x%IX bytes), aperture 0x%08I64X (0x%IX bytes), page table of %lu KB, PGTBL_CTL=%08X, GGC=%04X",
                  Dev->MmioBase, Dev->MmioSize, Dev->AperturePhys.QuadPart, Dev->ApertureSize,
                  (ULONG)(Dev->GttSize / 1024), Control, Dev->Ggc);
    Dev->StolenSize = 0; // As on the 4 series, some of it is in use by units that nobody has documented.

    Status = Gen4InitVidMmGtt(Dev);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Gen4PowerInit(Dev);
    if (!NT_SUCCESS(Status)) return Status;

    Dev->MemoryBeyond = Gen4MemoryBeyond(Dev);
    if (Dev->MemoryBeyond) IGFX_LOG_WARN("There is memory above 64 GB, which this chip does not reach. No 3D");
    Dev->ChipsetFlushPage = NULL; // The memory controller is in the same chip and needs none.
    Gen5InitChip(Dev);
    // The GPU always mixes the address bits like this, whatever memory there is.
    Dev->Swizzle = IGFX_SWIZZLE_9_10 | IGFX_SWIZZLE_9 << 4;
    Dev->CoreClockKHz = 450000;
    Gen5DetectOutput(Dev);
    Gen5InitPipes(Dev);
    Gen4CursorInit(Dev);
    return Gen4InitRingBuffer(Dev, Gen5ProgramRing);
}

static VOID Gen5Cleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Gen4CursorCleanup(Dev);
    Gen4PowerCleanup(Dev);
    if (Dev->MmioBase != NULL) Gen5InterruptsOff(Dev);
    Gen4Release(Dev);
}

static VOID Gen5DumpState(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->MmioBase == NULL) return;
    IGFX_LOG_INFO("=== Gen5 Hardware State Dump (%s) ===", Dev->ChipInfo->Name);
    IGFX_LOG_INFO("  ADPA %08X HDMI %08X %08X %08X LVDS %08X DREF %08X", IntelRead32(Dev, GEN5_REG_ADPA),
                  IntelRead32(Dev, GEN5_REG_HDMI_B), IntelRead32(Dev, GEN5_REG_HDMI_C), IntelRead32(Dev, GEN5_REG_HDMI_D),
                  IntelRead32(Dev, GEN5_REG_LVDS), IntelRead32(Dev, GEN5_REG_DREF));
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        const INTEL_PIPE* P = &Dev->Pipes[i];
        const BOOLEAN B = P->PipeB;
        IGFX_LOG_INFO("  Picture %lu on pipe %c, ports %lx", i, B ? 'B' : 'A', P->Ports);
        IGFX_LOG_INFO("  PIPECONF %08X SRC %08X HTOTAL %08X VTOTAL %08X fitter %08X %08X %08X", IntelRead32(Dev, Gen5Reg(B, INTEL_REG_PIPEACONF)),
                      IntelRead32(Dev, Gen5Reg(B, INTEL_REG_PIPEASRC)), IntelRead32(Dev, Gen5Reg(B, INTEL_REG_HTOTAL_A)),
                      IntelRead32(Dev, Gen5Reg(B, INTEL_REG_VTOTAL_A)), IntelRead32(Dev, GEN5_REG_FIT_CTL_A + (B ? GEN5_FIT_PIPE_B : 0)),
                      IntelRead32(Dev, GEN5_REG_FIT_POS_A + (B ? GEN5_FIT_PIPE_B : 0)),
                      IntelRead32(Dev, GEN5_REG_FIT_SIZE_A + (B ? GEN5_FIT_PIPE_B : 0)));
        IGFX_LOG_INFO("  FDI %08X/%08X IIR %08X DPLL %08X FP %08X TRANSCONF %08X", IntelRead32(Dev, Gen5Reg(B, GEN5_REG_FDI_TX_CTL)),
                      IntelRead32(Dev, Gen5Reg(B, GEN5_REG_FDI_RX_CTL)), IntelRead32(Dev, Gen5Reg(B, GEN5_REG_FDI_RX_IIR)),
                      IntelRead32(Dev, Gen5DpllReg(B)), IntelRead32(Dev, Gen5DivisorReg(B)), IntelRead32(Dev, Gen5Reg(B, GEN5_REG_TRANSCONF)));
        IGFX_LOG_INFO("  DSPCNTR %08X STRIDE %08X SURF %08X + %08X", IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)),
                      IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE)), IntelRead32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPASURF)),
                      IntelRead32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPALINOFF)));
    }
}

static VOID Gen5ReadState(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_GPU_STATE* State)
{
    PAGED_CODE();

    Gen4ReadState(Dev, State);
    if (Dev->RingInitialized && Dev->Powered) State->Isr = IntelRead32(Dev, GEN5_REG_GTISR);
}

// ---- Colors ----

// The pipe needs its clock for this.
static VOID Gen5WritePalette(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P)
{
    PAGED_CODE();

    ExAcquireFastMutex(&Dev->PaletteMutex);
    const UINT8 (*Curve)[INTEL_GAMMA_ENTRIES] = IntelHwCurvesOf(Dev, P);
    const ULONG Palette = GEN5_REG_PALETTE_A + (P->PipeB ? 0x800 : 0);
    for (ULONG i = 0; i < INTEL_GAMMA_ENTRIES; ++i)
        IntelWrite32(Dev, Palette + i * 4, Curve ? IntelCurveEntry(P->Gamma[i], Curve) : P->Gamma[i]);
    IntelPostingRead32(Dev, Palette);
    ExReleaseFastMutex(&Dev->PaletteMutex);
}

static VOID Gen5SetGamma(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_reads_(INTEL_GAMMA_ENTRIES) const ULONG* Entries)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Entries != P->Gamma) RtlCopyMemory(P->Gamma, Entries, sizeof(P->Gamma));
    // The next mode change does it if the pipe is off.
    if (Dev->MmioBase != NULL && Dev->Powered && Gen4PipeRuns(Dev, P)) Gen5WritePalette(Dev, P);
}

static VOID Gen5ShowColors(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (P->ModeSet) Gen5SetGamma(Dev, Pipe, P->Gamma);
}

// ---- Modes ----

#define GEN5_ALL_PORTS (INTEL_PORT_VGA | INTEL_PORT_DVI | INTEL_PORT_PANEL)

// The picture has borders if it is moved or smaller than the signal. The link sends no borders that are part of
// the blanking, so the fitter makes them.
static GEN5_FIT Gen5FitOf(_In_ const INTEL_DISPLAY_TIMING* Timing, _In_opt_ const INTEL_DISPLAY_TIMING* Panel)
{
    if (Panel) return Gen5FitPanel(Timing->HActive, Timing->VActive, Panel->HActive, Panel->VActive, Timing->Scaling);
    if (!(Timing->Left | Timing->Right | Timing->Top | Timing->Bottom)) return {};
    return Gen5Window(Timing->Left, Timing->Top, Timing->HActive, Timing->VActive);
}

static VOID Gen5SetFit(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const GEN5_FIT& Fit)
{
    PAGED_CODE();

    const ULONG Unit = PipeB ? GEN5_FIT_PIPE_B : 0;
    IntelWrite32(Dev, Unit + GEN5_REG_FIT_CTL_A, Fit.On ? GEN5_FIT_ENABLE | GEN5_FIT_FILTER : 0);
    IntelWrite32(Dev, Unit + GEN5_REG_FIT_POS_A, Fit.Pos);
    IntelWrite32(Dev, Unit + GEN5_REG_FIT_SIZE_A, Fit.Size);
    IntelPostingRead32(Dev, Unit + GEN5_REG_FIT_SIZE_A);
}

BOOLEAN Gen5PipeDown(_In_ const INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    const BOOLEAN Ran = Gen4PipeOff(Dev, PipeB);
    if (IntelRead32(Dev, GEN5_REG_FIT_CTL_A + (PipeB ? GEN5_FIT_PIPE_B : 0))) Gen5SetFit(Dev, PipeB, {});
    Gen5LinkOff(Dev, PipeB);
    return Ran;
}

// Does the pipe already run with this mode? Where the picture lies does not matter.
static BOOLEAN Gen5HasMode(_In_ const INTEL_HW_DEVICE* Dev, _In_ const INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* t)
{
    const INTEL_DISPLAY_TIMING* m = &P->Mode;
    return P->ModeSet && Dev->Powered &&
           m->PixelClockKHz == t->PixelClockKHz &&
           m->HActive == t->HActive && m->HSyncStart == t->HSyncStart && m->HSyncEnd == t->HSyncEnd && m->HTotal == t->HTotal &&
           m->VActive == t->VActive && m->VSyncStart == t->VSyncStart && m->VSyncEnd == t->VSyncEnd && m->VTotal == t->VTotal &&
           m->HSyncPositive == t->HSyncPositive && m->VSyncPositive == t->VSyncPositive &&
           m->Left == t->Left && m->Right == t->Right && m->Top == t->Top && m->Bottom == t->Bottom &&
           m->Pitch == t->Pitch && m->BitsPerPixel == t->BitsPerPixel && m->Scaling == t->Scaling && m->Interlaced == t->Interlaced &&
           Gen4PipeRuns(Dev, P) &&
           (IntelRead32(Dev, Gen5DpllReg(P->PipeB)) & GEN3_DPLL_VCO_ENABLE) &&
           IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC)) ==
               (((P->ScreenWidth - 1) << 16) | (P->ScreenHeight - 1));
}

// No signal at these ports
static VOID Gen5DarkPorts(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Ports)
{
    PAGED_CODE();

    if (Ports & INTEL_PORT_DVI)
    {
        Gen5DviOff(Dev);
        Gen5DisplayPortOff(Dev);
    }
    if (Ports & INTEL_PORT_PANEL) Gen5PanelDark(Dev);
    if (Ports & INTEL_PORT_VGA) Gen5VgaOff(Dev);
    Dev->PortsOn &= ~Ports;
}

// A pipe whose picture is gone while the other one goes on
static VOID Gen5HaltPipe(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Picture %lu stops, ports %lx", P->Index, P->Ports);
    P->ModeSet = P->Unused = FALSE;
    Gen4CursorAllow(Dev, P, FALSE);
    Gen5DarkPorts(Dev, P->Ports);
    P->Ports = 0;
    Gen4PlaneOff(Dev, P->PlaneBase);
    P->PlaneWaits = FALSE;
    Gen4StopFlips(Dev, P); // There will be no more interrupts
    Gen5PipeDown(Dev, P->PipeB);
}

static VOID Gen5StopPipe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet || !Dev->Powered) return;
    const INTEL_PIPE* Other = Dev->PipeCount > 1 ? &Dev->Pipes[1 - Pipe] : NULL;
    if (Other && Other->ModeSet && !Other->Unused)
    {
        Gen5HaltPipe(Dev, P);
        return;
    }
    // The last one goes on without a signal, so that its picture can be back soon.
    P->Unused = TRUE;
    Gen5SetOutput(Dev, P->Ports, FALSE);
}

static NTSTATUS Gen5SetMode(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Ports, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if ((Dev->MmioBase == NULL) || (Timing == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    INTEL_PIPE* Other = Dev->PipeCount > 1 ? &Dev->Pipes[1 - Pipe] : NULL;
    const BOOLEAN Panel = (Ports & INTEL_PORT_PANEL) != 0;
    const BOOLEAN Dvi = (Ports & INTEL_PORT_DVI) != 0;
    if ((Ports & ~GEN5_ALL_PORTS) || !Ports || (Dev->Panel ? Ports != INTEL_PORT_PANEL : Panel) || (Dvi && !IntelHasDvi(Dev)) ||
        ((Ports & (Ports - 1)) && !IntelCanClone(Dev)))
    {
        IGFX_LOG_ERR("Gen5SetMode: no ports %lx here", Ports);
        return STATUS_NOT_SUPPORTED;
    }

    // Windows commits the same mode again when it shows the UAC prompt or the logon screen, for
    // example. Setting it anew would leave the monitor without a signal for a moment.
    if (P->Ports == Ports && Gen5HasMode(Dev, P, Timing))
    {
        P->Unused = FALSE;
        P->PlaneWaits = !(IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE);
        Gen5SetOutput(Dev, Ports, TRUE);
        Gen4CursorAllow(Dev, P, TRUE);
        IGFX_LOG_INFO("Gen5SetMode: %lux%lu is already set", Timing->HActive, Timing->VActive);
        return STATUS_SUCCESS;
    }

    // A panel gets its own timing in every mode, and the fitter fills it.
    const INTEL_DISPLAY_TIMING Signal = Panel ? Dev->PanelTiming : Gen3WholeTiming(*Timing);
    if (Timing->HActive > Signal.HActive || Timing->VActive > Signal.VActive) return STATUS_NOT_SUPPORTED;
    const GEN3_PIPE_TIMING Wire = Gen3PipeTiming(Signal);
    // The fitter makes the borders here, and it would have to know about the fields.
    if (Wire.Interlaced && (Timing->Left | Timing->Right | Timing->Top | Timing->Bottom)) return STATUS_NOT_SUPPORTED;
    const ULONG ClockKHz = Signal.PixelClockKHz;
    if (ClockKHz > Dev->CoreClockKHz * 9 / 10 && !Panel) return STATUS_NOT_SUPPORTED;
    if (Dvi && (ClockKHz < GEN5_DVI_MIN_KHZ || ClockKHz > GEN5_DVI_MAX_KHZ)) return STATUS_NOT_SUPPORTED;
    const BOOLEAN BiosClock = Panel && Dev->PanelDpll;
    const GEN5_CLOCK Kind = !Panel ? GEN5_CLOCK_MONITOR : Dev->PanelPort & GEN3_LVDS_CLOCK_B ? GEN5_CLOCK_PANEL_DUAL : GEN5_CLOCK_PANEL;
    GEN3_PLL Pll = {};
    if (!BiosClock && !Gen5FindPll(Kind, ClockKHz, &Pll))
    {
        IGFX_LOG_ERR("Gen5SetMode: Failed to find DPLL parameters for %lu kHz", ClockKHz);
        return STATUS_NOT_SUPPORTED;
    }
    GEN5_LINK Link;
    if (!Gen5FindLink(ClockKHz, Panel ? Gen5PanelBits(Dev) : 24, Gen5LaneClock(IntelRead32(Dev, GEN5_REG_FDI_PLL_BIOS)), &Link))
    {
        IGFX_LOG_ERR("Gen5SetMode: %lu kHz are too much for the link", ClockKHz);
        return STATUS_NOT_SUPPORTED;
    }

    IGFX_LOG_INFO("Gen5SetMode: picture %lu, ports %lx, %lux%lu (clk=%lu kHz, actual=%lu kHz, N=%lu M1=%lu M2=%lu P1=%lu P2=%lu, stride=%lu, off=0x%X)",
                  Pipe, Ports, Timing->HActive, Timing->VActive, ClockKHz, BiosClock ? ClockKHz : Pll.DotKHz,
                  Pll.N, Pll.M1, Pll.M2, Pll.P1, Pll.P2, Timing->Pitch, Timing->FbOffset);

    // A port shows one picture. The other pipe stops if it has nothing left to do.
    if (Other && Other->ModeSet)
    {
        if (Other->Unused || !(Other->Ports & ~Ports)) Gen5HaltPipe(Dev, Other);
        else
        {
            Gen5DarkPorts(Dev, Other->Ports & Ports);
            Other->Ports &= ~Ports;
        }
    }

    P->ModeSet = P->Unused = FALSE;
    Gen4CursorAllow(Dev, P, FALSE);

    // The BIOS may have lit any port from either pipe. Only the other picture keeps its own.
    const ULONG OtherPorts = Other && Other->ModeSet ? Other->Ports : 0;
    Gen5DarkPorts(Dev, GEN5_ALL_PORTS & ~OtherPorts);

    // 1. The plane, then the pipe and what follows it
    Gen4PlaneOff(Dev, P->PlaneBase);
    if (!OtherPorts) Gen4PlaneOff(Dev, GEN3_PLANE_B - P->PlaneBase);
    const ULONG VgaCntrl = IntelRead32(Dev, GEN5_REG_VGACNTRL);
    if (!(VgaCntrl & GEN3_VGA_DISP_DISABLE))
    {
        // The sequencer must blank first.
        WRITE_PORT_UCHAR((PUCHAR)0x3C4, 1);
        const UCHAR Sr1 = READ_PORT_UCHAR((PUCHAR)0x3C5);
        WRITE_PORT_UCHAR((PUCHAR)0x3C5, (UCHAR)(Sr1 | 0x20));
        KeStallExecutionProcessor(300);
    }
    IntelWrite32(Dev, GEN5_REG_VGACNTRL, VgaCntrl | GEN3_VGA_DISP_DISABLE);
    IntelPostingRead32(Dev, GEN5_REG_VGACNTRL);
    if (Gen5PipeDown(Dev, P->PipeB)) Gen4LetGo(Dev, P);
    if (!OtherPorts)
    {
        Gen5PipeDown(Dev, !P->PipeB);
        Gen5ReferenceClock(Dev, BiosClock && (Dev->PanelDpll & GEN3_DPLL_REF_SEL_MASK) == GEN3_DPLL_REF_SEL_SSC);
    }

    // 2. The timing, and how much of it the link carries
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HTOTAL_A), ((Wire.HTotal - 1) << 16) | (Wire.HActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HBLANK_A), ((Wire.HBlankEnd - 1) << 16) | (Wire.HBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_HSYNC_A),  ((Wire.HSyncEnd - 1) << 16) | (Wire.HSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VTOTAL_A), ((Wire.VTotal - 1) << 16) | (Wire.VActive - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VBLANK_A), ((Wire.VBlankEnd - 1) << 16) | (Wire.VBlankStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_VSYNC_A),  ((Wire.VSyncEnd - 1) << 16) | (Wire.VSyncStart - 1));
    IntelWrite32(Dev, Gen3PipeReg(P, GEN4_REG_VSYNCSHIFT_A), Gen4SyncShift(Wire, FALSE));
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEASRC), ((Timing->HActive - 1) << 16) | (Timing->VActive - 1));
    IntelWrite32(Dev, Gen5Reg(P->PipeB, GEN5_REG_DATA_M), Link.DataM);
    IntelWrite32(Dev, Gen5Reg(P->PipeB, GEN5_REG_DATA_N), Link.DataN);
    IntelWrite32(Dev, Gen5Reg(P->PipeB, GEN5_REG_LINK_M), Link.LinkM);
    IntelWrite32(Dev, Gen5Reg(P->PipeB, GEN5_REG_LINK_N), Link.LinkN);
    const ULONG Conf = Gen3PipeReg(P, INTEL_REG_PIPEACONF);
    const ULONG ConfVal = (Link.Bits == 24 ? 0 : GEN5_PIPECONF_6_BITS | GEN5_PIPECONF_DITHER) |
                          (Wire.Interlaced ? GEN5_PIPECONF_INTERLACED : 0);
    IntelWrite32(Dev, Conf, ConfVal);
    IntelPostingRead32(Dev, Conf);

    // 3. The pipe. It gets its clock from the link.
    P->Ports = Ports;
    Gen5LinkClockOn(Dev, P->PipeB, &Link);
    Gen5SetFit(Dev, P->PipeB, Gen5FitOf(Timing, Panel ? &Dev->PanelTiming : NULL));
    Gen5WritePalette(Dev, P);
    IntelWrite32(Dev, P->PipeB ? GEN5_REG_WM0_B : GEN5_REG_WM0_A,
                 Gen5PlaneLevel(ClockKHz, Timing->HActive, Timing->BitsPerPixel / 8) << GEN5_WM0_PLANE_SHIFT |
                     Gen5PointerLevel(ClockKHz, Timing->HActive, Signal.HTotal));
    IntelWrite32(Dev, Conf, ConfVal | GEN3_PIPECONF_ENABLE);
    IntelPostingRead32(Dev, Conf);
    Gen4SleepMs(50); // For a frame

    // 4. The link, the PLL for the port, and the transcoder
    Gen5LinkTrain(Dev, P->PipeB, &Link); // Goes on in any case, as Linux does
    const ULONG P1 = BiosClock ? 0 : 1u << (Pll.P1 - 1);
    const ULONG Dpll = BiosClock ? Dev->PanelDpll
                                 : (Panel ? GEN3_DPLL_MODE_LVDS : GEN3_DPLL_MODE_DAC_SERIAL) | GEN3_DPLL_REF_SEL_DREFCLK |
                                       (Dvi ? GEN3_DPLL_SDVO_HIGH_SPEED : 0) |
                                       ((Pll.P2 == 5 || Pll.P2 == 7) ? GEN3_DPLL_P2_FAST : 0) | P1 << GEN3_DPLL_P1_DIV_SHIFT | P1;
    Gen5PllOn(Dev, P->PipeB, Dpll, BiosClock ? Dev->PanelDivisors : Gen5PllDivisors(Kind, Pll), Panel);
    Gen5TranscoderOn(Dev, P->PipeB, Dvi);

    // 5. The primary plane (linear). The memory at FbOffset is not the picture yet, so the
    // plane stays black until SetVidPnSourceAddress.
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPASTRIDE), Timing->Pitch);
    IntelWrite32(Dev, Gen3PlaneReg(P, GEN4_REG_DSPATILEOFF), 0);
    IntelWrite32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR), GEN3_DISPPLANE_GAMMA_ENABLE | GEN5_DISPPLANE_NO_TRICKLE |
                     (Timing->BitsPerPixel == 16 ? GEN3_DISPPLANE_BGRX565 : GEN3_DISPPLANE_BGRX888));
    LARGE_INTEGER Frequency;
    KeQueryPerformanceCounter(&Frequency);
    P->HActive = Timing->HActive;
    P->VActive = Timing->VActive;
    P->ScanLines = Gen3FieldLines(Wire, Wire.VBlankStart);
    P->HalfRefresh = Frequency.QuadPart * Gen3FieldLines(Wire, Wire.VTotal) * Wire.HTotal / ((LONGLONG)ClockKHz * 2000);
    P->ScanPitch = Timing->Pitch;
    P->ScanBits = Timing->BitsPerPixel;
    P->PlaceX = P->PlaceY = 0;
    P->PlaceWidth = P->ScreenWidth = Timing->HActive;
    P->PlaceHeight = P->ScreenHeight = Timing->VActive;
    Gen4ResetFlip(Dev, P, Timing->FbOffset);

    // 6. The ports
    if (Ports & INTEL_PORT_VGA) Gen5VgaOn(Dev, P->PipeB, &Signal);
    if (Dvi) Gen5DviOn(Dev, P->PipeB, &Signal);
    if (Panel) Gen5PanelPower(Dev, TRUE);
    Dev->PortsOn |= Ports;
    P->Mode = *Timing;
    P->ModeSet = TRUE;
    P->PlaneWaits = TRUE;
    if (OtherPorts) Gen5WritePalette(Dev, Other); // It may have lost a monitor.
    Gen4CursorAllow(Dev, P, TRUE);
    Gen5DumpState(Dev);
    return STATUS_SUCCESS;
}

// After Gen5Reset. Windows sends work again and still counts on the mode.
static NTSTATUS Gen5Restart(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    NTSTATUS Status = STATUS_SUCCESS;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        if (!P->ResetMode) continue;
        P->ResetMode = FALSE;
        if (P->ModeSet) continue; // Windows was faster
        const INTEL_DISPLAY_TIMING Timing = P->Mode;
        const ULONG Ports = P->Ports;
        const BOOLEAN Unused = P->Unused;
        const NTSTATUS Set = Gen5SetMode(Dev, i, Ports, &Timing);
        if (!NT_SUCCESS(Set))
        {
            Status = Set;
            continue;
        }
        P->Unused = Unused;
        if (Ports & ~Dev->ResetPorts) Gen5SetOutput(Dev, Ports & ~Dev->ResetPorts, FALSE);
    }
    return Status;
}

static NTSTATUS Gen5SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate);

// Sets the mode anew while Windows goes on with its picture
static NTSTATUS Gen5SetAgain(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Ports, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    const INTEL_DISPLAY_TIMING Next = *Timing; // It may be P->Mode
    const BOOLEAN Visible = (IntelRead32(Dev, Gen3PlaneReg(P, INTEL_REG_DSPACNTR)) & GEN3_DISPPLANE_ENABLE) != 0;
    const ULONG Offset = P->Flip.Front.Surface, Pitch = P->Flip.Front.Pitch;
    P->ModeSet = FALSE;
    const NTSTATUS Status = Gen5SetMode(Dev, Pipe, Ports, &Next);
    if (NT_SUCCESS(Status) && Visible) Gen5SetPrimarySurface(Dev, Pipe, Offset, Pitch, FALSE);
    return Status;
}

// Moves the picture inside the same signal, so that the monitor stays on while the user looks for the
// right place. FALSE if this change needs more than that.
static BOOLEAN Gen5MovePicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    if (P->Ports & ~(INTEL_PORT_VGA | INTEL_PORT_DVI)) return FALSE;
    const INTEL_DISPLAY_TIMING Was = Gen3WholeTiming(P->Mode), Whole = Gen3WholeTiming(*Timing);
    if (!Gen5HasMode(Dev, P, &P->Mode) || Whole.HActive != Was.HActive || Whole.VActive != Was.VActive ||
        Whole.HTotal != Was.HTotal || Whole.VTotal != Was.VTotal || Whole.PixelClockKHz != Was.PixelClockKHz ||
        Whole.HSyncStart != Was.HSyncStart || Whole.HSyncEnd != Was.HSyncEnd ||
        Whole.VSyncStart != Was.VSyncStart || Whole.VSyncEnd != Was.VSyncEnd ||
        Whole.HSyncPositive != Was.HSyncPositive || Whole.VSyncPositive != Was.VSyncPositive) return FALSE;
    const GEN5_FIT Fit = Gen5FitOf(Timing, NULL);
    if (Fit.On != Gen5FitOf(&P->Mode, NULL).On) return FALSE;
    if (Fit.On) Gen5SetFit(Dev, P->PipeB, Fit);
    P->Mode = *Timing;
    return TRUE;
}

static NTSTATUS Gen5Retime(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (!P->ModeSet || !Dev->Powered) return STATUS_DEVICE_NOT_READY;
    const INTEL_DISPLAY_TIMING Before = P->Mode;
    const ULONG Ports = P->Ports, Dark = Ports & ~Dev->PortsOn;
    const BOOLEAN Unused = P->Unused;
    if (Timing->HActive != Before.HActive || Timing->VActive != Before.VActive) return STATUS_INVALID_PARAMETER;
    INTEL_DISPLAY_TIMING Next = *Timing;
    Next.Pitch = Before.Pitch;
    Next.BitsPerPixel = Before.BitsPerPixel;
    Next.FbOffset = Before.FbOffset;
    if (Gen5MovePicture(Dev, P, &Next)) return STATUS_SUCCESS;
    const NTSTATUS Status = Gen5SetAgain(Dev, Pipe, Ports, &Next);
    if (!NT_SUCCESS(Status) && !NT_SUCCESS(Gen5SetAgain(Dev, Pipe, Ports, &Before))) return Status;
    P->Unused = Unused;
    if (Dark) Gen5SetOutput(Dev, Dark, FALSE);
    return Status;
}

#pragma code_seg(push)
#pragma code_seg()
// Non-paged Gen 5 hardware ops

// ---- Interrupts. FlipLock guards all their registers, and the handler takes it as well. ----

static __forceinline ULONG Gen5VBlankOf(_In_ const INTEL_PIPE* P)
{
    return P->PipeB ? GEN5_DE_VBLANK_B : GEN5_DE_VBLANK_A;
}

// With FlipLock held
static VOID Gen5WriteMask(_In_ const INTEL_HW_DEVICE* Dev)
{
    ULONG Open = Dev->MonitorIrq ? GEN5_DE_PCH : 0;
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
        if (Gen4VBlankWanted(Dev, &Dev->Pipes[i])) Open |= Gen5VBlankOf(&Dev->Pipes[i]);
    IntelWrite32(Dev, GEN5_REG_DEIMR, ~Open);
    IntelPostingRead32(Dev, GEN5_REG_DEIMR);
}

VOID Gen5MaskDisplay(_Inout_ INTEL_HW_DEVICE* Dev)
{
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    Gen5WriteMask(Dev);
    Gen4UnlockFlip(Dev, OldIrql);
}

VOID Gen5InterruptsOff(_Inout_ INTEL_HW_DEVICE* Dev)
{
    static const ULONG Sets[] = { GEN5_REG_DEIMR, GEN5_REG_GTIMR, GEN5_REG_SDEIMR };
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    IntelWrite32(Dev, INTEL_REG_HWSTAM, 0xFFFFFFFFu); // The status page gets no copies of them.
    for (ULONG i = 0; i < RTL_NUMBER_OF(Sets); ++i)
    {
        IntelWrite32(Dev, Sets[i], 0xFFFFFFFFu);
        IntelWrite32(Dev, Sets[i] + 8, 0);
        IntelPostingRead32(Dev, Sets[i] + 8);
        // Each one can wait behind another.
        for (ULONG j = 0; j < 2; ++j)
        {
            IntelWrite32(Dev, Sets[i] + 4, 0xFFFFFFFFu);
            IntelPostingRead32(Dev, Sets[i] + 4);
        }
    }
    Gen4UnlockFlip(Dev, OldIrql);
}

VOID Gen5EnableVSync(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Enable)
{
    if (Dev->MmioBase == NULL) return;
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    Dev->VSyncEnabled = Enable;
    // Without power the mask is written on the way up.
    if (Dev->Powered)
    {
        // Where immediate flips are watched the source is on already, and a status must not get lost.
        for (ULONG i = 0; i < Dev->PipeCount; ++i)
            if (!Dev->Pipes[i].Flip.Watch) IntelWrite32(Dev, GEN5_REG_DEIIR, Gen5VBlankOf(&Dev->Pipes[i]));
        Gen5WriteMask(Dev);
    }
    Gen4UnlockFlip(Dev, OldIrql);
}

static BOOLEAN Gen5HandleInterrupt(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* OutEvents, _Out_ ULONG* OutCompletedFence)
{
    *OutEvents = 0;
    *OutCompletedFence = 0;

    // Other devices on the same line may interrupt while the chip sleeps.
    if (!Dev->RingInitialized || !Dev->Powered || (Dev->MmioBase == NULL) || (Dev->HwsCpuBase == NULL))
    {
        return FALSE;
    }

    KeAcquireSpinLockAtDpcLevel(&Dev->FlipLock);
    const ULONG Enabled = IntelRead32(Dev, GEN5_REG_DEIER);
    if (!(Enabled & GEN5_DE_MASTER)) // Off on another processor in the meantime
    {
        KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
        return FALSE;
    }
    // Close both chips while their events are read. Opening them again brings what came in between.
    IntelWrite32(Dev, GEN5_REG_DEIER, Enabled & ~GEN5_DE_MASTER);
    IntelPostingRead32(Dev, GEN5_REG_DEIER);
    const ULONG PchEnabled = IntelRead32(Dev, GEN5_REG_SDEIER);
    IntelWrite32(Dev, GEN5_REG_SDEIER, 0);
    IntelPostingRead32(Dev, GEN5_REG_SDEIER);

    const ULONG Gt = IntelRead32(Dev, GEN5_REG_GTIIR), De = IntelRead32(Dev, GEN5_REG_DEIIR);
    if (Gt) IntelWrite32(Dev, GEN5_REG_GTIIR, Gt);
    if (De & GEN5_DE_PCH)
    {
        // The chipset first, or it is reported again
        const ULONG Pch = IntelRead32(Dev, GEN5_REG_SDEIIR);
        if (Pch & GEN5_SDE_MONITORS)
        {
            IntelWrite32(Dev, GEN5_REG_PORT_HOTPLUG, IntelRead32(Dev, GEN5_REG_PORT_HOTPLUG));
            InterlockedExchange(&Dev->MonitorEvents, 1);
            *OutEvents |= INTEL_HW_EVENT_MONITOR;
        }
        IntelWrite32(Dev, GEN5_REG_SDEIIR, Pch);
    }
    for (ULONG i = 0; i < Dev->PipeCount; ++i)
    {
        INTEL_PIPE* P = &Dev->Pipes[i];
        if (!(De & Gen5VBlankOf(P)) || !Gen4VBlankWanted(Dev, P)) continue;
        if (Dev->VSyncEnabled) *OutEvents |= i ? INTEL_HW_EVENT_VSYNC2 : INTEL_HW_EVENT_VSYNC;
        P->VSyncTime = KeQueryPerformanceCounter(NULL).QuadPart;
        // Only follows the screen. It has no pictures to copy here, and so none to ask for.
        Gen3FlipVBlank(P->Flip, false);
        if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
    }
    if (De)
    {
        IntelWrite32(Dev, GEN5_REG_DEIIR, De);
        Gen5WriteMask(Dev); // Nobody may want the blanks any more
    }
    IntelWrite32(Dev, GEN5_REG_DEIER, Enabled);
    IntelPostingRead32(Dev, GEN5_REG_DEIER);
    IntelWrite32(Dev, GEN5_REG_SDEIER, PchEnabled);
    IntelPostingRead32(Dev, GEN5_REG_SDEIER);
    KeReleaseSpinLockFromDpcLevel(&Dev->FlipLock);
    if (!Gt && !De) return FALSE;

    if (Gt & GEN5_GT_NOTIFY)
    {
        Dev->IrqCount++;
        // Read the marker first. If it has landed, so has every fence before it.
        const ULONG Preempted = Dev->HwsCpuBase[GEN3_HWS_PREEMPT_INDEX];
        KeMemoryBarrier();
        const ULONG Fence = Dev->HwsCpuBase[GEN3_HWS_FENCE_INDEX];
        *OutCompletedFence = Fence;
        // Interrupts can coalesce, so a later one may find nothing new.
        if (Fence != Dev->ReportedFence)
        {
            Dev->ReportedFence = Fence;
            *OutEvents |= INTEL_HW_EVENT_FENCE;
        }
        if (Preempted != Dev->ReportedPreempt)
        {
            Dev->ReportedPreempt = Preempted;
            *OutEvents |= INTEL_HW_EVENT_PREEMPT;
        }
    }
    return TRUE;
}

// ---- Flips ----

// With FlipLock held
static VOID Gen5WatchFlips(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    if (Gen4VBlankWanted(Dev, P)) return;
    // Nobody followed the flips until now. The last one is on the screen.
    P->Flip.Shown = P->Flip.Primary;
    P->Flip.Late = FALSE;
    IntelWrite32(Dev, GEN5_REG_DEIIR, Gen5VBlankOf(P));
    IntelWrite32(Dev, GEN5_REG_DEIMR, IntelRead32(Dev, GEN5_REG_DEIMR) & ~Gen5VBlankOf(P));
    IntelPostingRead32(Dev, GEN5_REG_DEIMR);
}

// With FlipLock held
static VOID Gen5ShowPicture(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ const GEN3_PICTURE& Picture)
{
    const ULONG Before = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    Gen4WriteSurface(Dev, P, Picture);
    // Has this frame's switch already happened, with its interrupt still to come?
    // Then that interrupt must not report the new address. The one before it was almost a whole
    // refresh ago. Right after the blank the line counter can still be behind, but then the
    // interrupt of this blank has come already.
    const ULONG After = IntelRead32(Dev, Gen3PipeReg(P, INTEL_REG_PIPEADSL)) & GEN3_PIPEDSL_LINE_MASK;
    BOOLEAN Late = (IntelRead32(Dev, GEN5_REG_DEIIR) & Gen5VBlankOf(P)) != 0;
    if (!Late && (After + 1 >= P->ScanLines || After < Before))
        Late = KeQueryPerformanceCounter(NULL).QuadPart - P->VSyncTime > P->HalfRefresh;
    if (!Gen4VBlankWanted(Dev, P)) Late = FALSE;
    if (Late) Dev->LateFlips++;
    Gen3FlipWritten(P->Flip, Picture, Late != FALSE);
}

static NTSTATUS Gen5SetPrimarySurface(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Offset, _In_ ULONG Pitch, _In_ BOOLEAN Immediate)
{
    if ((Dev->MmioBase == NULL) || (Pipe >= Dev->PipeCount))
    {
        return STATUS_INVALID_PARAMETER;
    }

    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (Pitch == 0) Pitch = P->ScanPitch;
    const ULONG Control = Gen3PlaneReg(P, INTEL_REG_DSPACNTR);
    const KIRQL OldIrql = Gen4LockFlip(Dev);
    if (Immediate) Gen5WatchFlips(Dev, P);
    // Takes effect together with the address
    if (P->PlaneWaits) IntelWrite32(Dev, Control, IntelRead32(Dev, Control) | GEN3_DISPPLANE_ENABLE);
    P->PlaneWaits = FALSE;
    // Without private surfaces the register always gets the new picture. See gen3_flip.hxx.
    if (Gen3FlipTo(P->Flip, Offset, Pitch, Immediate != FALSE, false)) Gen5ShowPicture(Dev, P, P->Flip.Front);
    if (Gen3FlipCanRelease(P->Flip)) Gen4Unhold(Dev, P);
    Gen4UnlockFlip(Dev, OldIrql);
    return STATUS_SUCCESS;
}

// ---- Work ----

// MI_USER_INTERRUPT can overtake the write of the fence here, so PIPE_CONTROL does both. Its interrupt can still
// come early, unless enough writes to other lines went before it.
static VOID Gen5EmitFence(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_ ULONG Slot)
{
    const ULONG Write = GEN5_PIPE_CONTROL | GEN5_PIPE_CONTROL_QWORD | GEN5_PIPE_CONTROL_FLUSH | GEN5_PIPE_CONTROL_TEXTURES;
    const ULONG Address = (GEN3_GTT_HWS_OFFSET + Slot * sizeof(ULONG)) | GEN4_PIPE_CONTROL_GTT;
    Gen4RingEmit(Dev, Write);
    Gen4RingEmit(Dev, Address);
    Gen4RingEmit(Dev, FenceId);
    Gen4RingEmit(Dev, 0);
    for (ULONG i = 0; i < GEN5_FENCE_FLUSHES; ++i)
    {
        Gen4RingEmit(Dev, GEN5_PIPE_CONTROL | GEN5_PIPE_CONTROL_QWORD | GEN5_PIPE_CONTROL_DEPTH_STALL);
        Gen4RingEmit(Dev, (GEN3_GTT_HWS_OFFSET + GEN5_HWS_SCRATCH_INDEX * sizeof(ULONG) + i * 128) | GEN4_PIPE_CONTROL_GTT);
        Gen4RingEmit(Dev, 0);
        Gen4RingEmit(Dev, 0);
    }
    Gen4RingEmit(Dev, Write | GEN5_PIPE_CONTROL_NOTIFY);
    Gen4RingEmit(Dev, Address);
    Gen4RingEmit(Dev, FenceId);
    Gen4RingEmit(Dev, 0);
}

static const GEN4_FENCE g_Gen5Fence = { GEN5_FENCE_WORDS, Gen5EmitFence };

static NTSTATUS Gen5SubmitBlt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG FenceId, _In_opt_ const INTEL_BLT* Blt)
{
    return Gen4SubmitPacket(Dev, FenceId, Blt, GEN3_HWS_FENCE_INDEX, &g_Gen5Fence);
}

// The ring drains in order, so once this marker lands every earlier submission has finished.
static NTSTATUS Gen5Preempt(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG PreemptionFenceId)
{
    return Gen4SubmitPacket(Dev, PreemptionFenceId, NULL, GEN3_HWS_PREEMPT_INDEX, &g_Gen5Fence);
}

#pragma code_seg(pop)

// What is NULL has not been written for these chips.
static const INTEL_HW_OPS g_Gen5HwOps =
{
    Gen5Init,
    Gen5Cleanup,
    Gen5DumpState,
    Gen5SetMode,
    Gen5SetPrimarySurface,
    Gen4ShowPrimary,
    Gen4GttMapPages,
    Gen4GttUnmapPages,
    Gen4GetScanLine,
    Gen5SubmitBlt,
    Gen5HandleInterrupt,
    Gen5EnableVSync,
    Gen4ReadCompletedFence,
    Gen5Preempt,
#if DBG
    NULL, // Smoke
#endif
    Gen5Reset,
    Gen5Restart,
    Gen5ReadState,
    Gen4SetPointerShape,
    Gen4SetPointerPosition,
    NULL, // TurnPointer
    Gen4KillPointer,
    Gen5SetGamma,
    Gen5ShowColors,
    Gen5SetPower,
    Gen5SetOutput,
    Gen5StopPipe,
    NULL, // CopyPicture
    NULL, // ReserveShadow
    NULL, // ReleaseShadow
    NULL, // SetOverlay
    NULL, // FixTiming
    Gen5Retime,
    Gen5WatchMonitors,
    Gen5SeenMonitors,
    Gen5FindMonitors,
    Gen5PanelHasBacklight,
    Gen5PanelGetBrightness,
    Gen5PanelSetBrightness,
    Gen5PanelBacklightMark,
    NULL, // SavingCan
    NULL, // SavePower
    NULL, // BatchValid
    NULL, // OverlayValid
    Gen4LayoutStream,
    Gen5FinishStream,
    NULL, // RenderGdi
    NULL  // RenderPresent
};

const INTEL_HW_OPS* Gen5GetHwOps(VOID)
{
    PAGED_CODE();
    return &g_Gen5HwOps;
}
