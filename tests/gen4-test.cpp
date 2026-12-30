// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// The Gen 4 backend against the simulated PC of sim.cpp: outputs, modes, pictures, the pointer, the ring,
// sleep, resets and the light of a panel. The checks decode the registers by themselves.
// Build it with gen4-test.cmd. -v shows the messages of the driver.
#include "sim.h"
#include "gen4_regs.hxx"
#include "gen4_timing.hxx"
#include <math.h>

static INTEL_HW_DEVICE Dev;
static INTEL_MONITOR Now[INTEL_MAX_MONITORS];
static UCHAR Analog[128], Digital[128];
static int Checks, Failures;
static std::string Case;

static void Check(bool Ok, const char* What, double a = 0, double b = 0)
{
    ++Checks;
    if (!Ok && ++Failures <= 40) printf("FAIL %s: %s (%g, %g)\n", Case.c_str(), What, a, b);
}

static bool Near(double a, double b, double Part) { return fabs(a - b) <= b * Part; }

static void NoFaults()
{
    for (const std::string& f : Sim.Faults) Check(false, f.c_str());
    Sim.Faults.clear();
}

static const USHORT Chips[] = { 0x2972, 0x2982, 0x2992, 0x29A2, 0x2A02, 0x2A12 };
static bool Mobile(USHORT Chip) { return (Chip & 0xFF00) == 0x2A00; }

// Registers of pipe B are at the same distance for each group.
struct PIPE
{
    ULONG Conf, Src, HTotal, Dpll, Fp, Md, Stat, Cntr, Lin, Stride, Pos, Size, Surf, CurCntr, CurBase, CurPos, Palette;
};
static const PIPE Pipes[2] =
{
    { 0x70008, 0x6001C, 0x60000, 0x6014, 0x6040, 0x601C, 0x70024, 0x70180, 0x70184, 0x70188, 0x7018C, 0x70190, 0x7019C, 0x70080, 0x70084, 0x70088, 0xA000 },
    { 0x71008, 0x6101C, 0x61000, 0x6018, 0x6048, 0x6020, 0x71024, 0x71180, 0x71184, 0x71188, 0x7118C, 0x71190, 0x7119C, 0x700C0, 0x700C4, 0x700C8, 0xA800 },
};
static const ULONG ADPA = 0x61100, SDVOB = 0x61140, LVDS = 0x61180, PP = 0x61204, PFIT = 0x61230, PWM2 = 0x61250, PWM = 0x61254;

static double ClockKHz(const PIPE& p, bool Panel, double Reference = 96000)
{
    const ULONG d = Reg(p.Dpll), f = Reg(p.Fp), n = f >> 16 & 63, m1 = f >> 8 & 63, m2 = f & 63;
    const ULONG p2 = d >> 24 & 1 ? (Panel ? 7 : 5) : (Panel ? 14 : 10);
    ULONG p1 = 1;
    while (p1 < 8 && !(d >> (15 + p1) & 1)) ++p1;
    const double Vco = Reference * (5 * (m1 + 2) + m2 + 2) / (n + 2);
    Check(Vco >= 1400000 && Vco <= 2800000, "oscillator", Vco);
    return Vco / (p1 * p2);
}

static INTEL_DISPLAY_TIMING With(INTEL_DISPLAY_TIMING m, ULONG Bits = 32)
{
    m.BitsPerPixel = Bits;
    m.Pitch = (m.HActive * Bits / 8 + 63) & ~63u;
    m.FbOffset = Dev.VidMmApertureOffset;
    return m;
}

static bool Set(ULONG Pipe, ULONG Ports, const INTEL_DISPLAY_TIMING& m) { return NT_SUCCESS(IntelHwSetMode(&Dev, Pipe, Ports, &m)); }

static void CheckTiming(const PIPE& p, const INTEL_DISPLAY_TIMING& t)
{
    Check(Reg(p.HTotal) == ((t.HTotal - 1) << 16 | (t.HActive - 1)), "HTOTAL");
    Check(Reg(p.HTotal + 8) == ((t.HSyncEnd - 1) << 16 | (t.HSyncStart - 1)), "HSYNC");
    Check(Reg(p.HTotal + 12) == ((t.VTotal - 1) << 16 | (t.VActive - 1)), "VTOTAL");
    Check(Reg(p.HTotal + 20) == ((t.VSyncEnd - 1) << 16 | (t.VSyncStart - 1)), "VSYNC");
}

static void Show(ULONG Pipe, ULONG Offset, ULONG Pitch)
{
    const INTEL_PIPE& P = Dev.Pipes[Pipe];
    const PIPE& p = Pipes[P.PipeB ? 1 : 0];
    Check(NT_SUCCESS(IntelHwSetPrimarySurface(&Dev, Pipe, Offset, Pitch, FALSE)), "picture");
    Check(Reg(p.Cntr) >> 31 == 1 && Reg(p.Surf) + Reg(p.Lin) == Offset && !(Reg(p.Surf) & 0x1FFFF) && Reg(p.Stride) == Pitch, "address of the picture", Reg(p.Surf), Reg(p.Lin));
}

// What reaches the monitors at these ports
static void CheckPicture(ULONG Pipe, ULONG Ports, const INTEL_DISPLAY_TIMING& m)
{
    const bool Panel = Ports == INTEL_PORT_PANEL, Dvi = (Ports & INTEL_PORT_DVI) != 0;
    const INTEL_DISPLAY_TIMING& t = Panel ? Dev.PanelTiming : m;
    const ULONG b = Dev.Pipes[Pipe].PipeB ? 1 : 0;
    const PIPE& p = Pipes[b];
    Check(Reg(p.Conf) >> 30 == 2, "pipe with one pixel per clock", Reg(p.Conf));
    Check((Reg(p.Dpll) >> 31) && (Reg(p.Dpll) >> 28 & 1), "clock on, not for VGA text");
    Check((Reg(p.Dpll) >> 26 & 3) == (Panel ? 2u : 1u), "kind of clock");
    const ULONG Times = (Reg(p.Md) >> 8 & 63) + 1;
    const double Clock = ClockKHz(p, Panel);
    Check(Near(Clock, (double)t.PixelClockKHz * Times, 0.006), "clock", Clock, (double)t.PixelClockKHz * Times);
    if (Dvi) Check(Clock > 99000 && Clock < 201000 && (Reg(p.Dpll) >> 30 & 1), "clock of the link", Clock);
    else Check(Times == 1 && !(Reg(p.Dpll) >> 30 & 1), "no link");
    Check(!(Reg(p.Md) & ~0x3F00u), "multiplier register");
    CheckTiming(p, t);
    Check(Reg(p.Src) == ((m.HActive - 1) << 16 | (m.VActive - 1)), "size of the pipe");
    Check(Reg(p.Size) == ((m.VActive - 1) << 16 | (m.HActive - 1)) && !Reg(p.Pos), "size of the plane");
    Check((Reg(p.Cntr) >> 24 & 3) == b, "pipe of the plane");
    Check((Reg(p.Cntr) >> 26 & 15) == (m.BitsPerPixel == 16 ? 5u : 6u), "format");
    Check(Reg(0x71400) >> 31 == 1, "VGA text off");
    if (Ports & INTEL_PORT_VGA)
    {
        const ULONG a = Reg(ADPA);
        Check((a >> 31) && (a >> 30 & 1) == b, "VGA port", a);
        Check((a >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (a >> 4 & 1) == (ULONG)(m.VSyncPositive != 0) && !(a >> 10 & 3), "sync of VGA", a);
    }
    if (Dvi)
    {
        const ULONG s = Reg(SDVOB);
        Check((s >> 31) && (s >> 30 & 1) == b, "DVI port", s);
        Check((s >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (s >> 4 & 1) == (ULONG)(m.VSyncPositive != 0) && !(s >> 19 & 0x1FF), "sync of DVI", s);
        const SIM_SDVO& e = Sim.Sdvo[0];
        Check(e.HasInput && e.HasOutput && e.ActiveOutputs == 1, "encoder");
        Check((ULONG)(e.Input[0] | e.Input[1] << 8) == m.PixelClockKHz / 10, "clock for the encoder", e.Input[0] | e.Input[1] << 8);
        Check(e.Rate == (Times == 1 ? 1 : Times == 2 ? 2 : 8), "rate of the encoder", e.Rate, Times);
    }
    if (Panel)
    {
        const ULONG l = Reg(LVDS), f = Reg(PFIT);
        Check((l >> 31) && (l >> 30 & 1) == b && (Reg(PP) & 1), "panel on");
        const bool Same = m.HActive == t.HActive && m.VActive == t.VActive;
        Check((f >> 31) == (Same ? 0u : 1u) && (Same || (f >> 29 & 3) == b), "fitter", f);
        const LONG Wide = (LONG)(t.HActive * m.VActive) - (LONG)(m.HActive * t.VActive);
        if (!Same) Check((f >> 26 & 7) == (Wide > 0 ? 2u : Wide < 0 ? 3u : 0u), "bars", f >> 26 & 7);
        Check((Reg(PWM) & 0xFFFF) != 0, "light");
    }
    Check((Dev.PortsOn & Ports) == Ports, "ports on");
}

enum { VGA = 1, DVI = 2, PANEL_A = 4, PANEL_B = 8, PANEL_DARK = 16 };

// The BIOS shows its picture on the panel.
static void LightPanel(int b)
{
    const PIPE& p = Pipes[b];
    Sim.Regs[LVDS / 4] = 1u << 31 | (ULONG)b << 30 | 3u << 8;
    Sim.Regs[PP / 4] = 1;
    Sim.Regs[p.Conf / 4] = 1u << 31;
    Sim.Regs[p.Dpll / 4] = 1u << 31 | 1u << 28 | 2u << 26 | 1u << 17;
    Sim.Regs[p.Fp / 4] = 0x21207;
    const INTEL_DISPLAY_TIMING* t = IntelHwFindStandardTiming(1024, 768);
    Sim.Regs[p.HTotal / 4] = Sim.Regs[p.HTotal / 4 + 1] = (t->HTotal - 1) << 16 | (t->HActive - 1);
    Sim.Regs[p.HTotal / 4 + 2] = (t->HSyncEnd - 1) << 16 | (t->HSyncStart - 1);
    Sim.Regs[p.HTotal / 4 + 3] = Sim.Regs[p.HTotal / 4 + 4] = (t->VTotal - 1) << 16 | (t->VActive - 1);
    Sim.Regs[p.HTotal / 4 + 5] = (t->VSyncEnd - 1) << 16 | (t->VSyncStart - 1);
    Sim.Regs[p.Cntr / 4] = 1u << 31 | (ULONG)b << 24 | 6u << 26;
}

static bool Start(USHORT Chip, int What)
{
    char Name[80];
    sprintf_s(Name, "chip %04X, outputs %d", Chip, What);
    Case = Name;
    SimReset(Chip);
    if (What & VGA) Sim.Vga = Analog;
    if (What & DVI)
    {
        SIM_SDVO& e = Sim.Sdvo[0];
        e.There = true;
        e.Outputs = e.Attached = 1;
        e.Edid = Digital;
    }
    if (What & (PANEL_A | PANEL_B | PANEL_DARK))
    {
        Sim.PanelEdid = Digital;
        Sim.Regs[0x61208 / 4] = Sim.Regs[0x6120C / 4] = 0x00C80001;
        Sim.Regs[PWM / 4] = 0x10001000;
    }
    if (What & PANEL_A) LightPanel(0);
    if (What & PANEL_B) LightPanel(1);
    if (!(What & (PANEL_A | PANEL_B | PANEL_DARK)))
    {
        // As from the BIOS: VGA text from pipe A
        Sim.Regs[Pipes[0].Conf / 4] = Sim.Regs[Pipes[0].Dpll / 4] = 1u << 31;
        Sim.Regs[ADPA / 4] = 1u << 31;
    }
    const bool Ok = NT_SUCCESS(SimStart(&Dev));
    Check(Ok, "start");
    return Ok;
}

static void Startup(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    Check(Dev.ChipInfo->Generation == INTEL_GEN_4 && (Dev.ChipInfo->IsMobile != 0) == Mobile(Chip), "chip");
    Check(Dev.GttSize == 0x80000 && Dev.VidMmApertureSize == (256u << 20) - Dev.VidMmApertureOffset, "page table", (double)Dev.GttSize, Dev.VidMmApertureSize);
    const ULONG* Gtt = Sim.Regs + 0x80000 / 4;
    Check(Gtt[Dev.VidMmApertureOffset >> 12] == Dev.ScratchPagePte && Gtt[0xFFFF] == Dev.ScratchPagePte, "empty pages");
    Check((Gtt[Dev.RingGttOffset >> 12] & 1) && (Gtt[Dev.Pipes[0].CursorHwAddress >> 12] & 0xFFFFF001) == 0x01000001, "pages of the ring and the pointer");
    Check(Reg(0x2080) == 0x01000000, "status page at its physical address", Reg(0x2080));
    Check((Reg(0x203C) & 1) && (Reg(0x203C) & 0x1FF000) == Dev.RingSize - 4096 && Reg(0x2038) == Dev.RingGttOffset, "ring");
    Check(Reg(0x209C) == 0x00400040, "MI_MODE");
    Check(Reg(0x6204) == (Mobile(Chip) ? 0x20000000u : 0x70810000u), "clock gating", Reg(0x6204));
    Check(Reg(0x20A0) == ~Reg(0x20A8) && (Reg(0x20A0) & 0x42) == 0x42, "interrupt sources");
    Check(Dev.StolenBase == 0x7F800000 && Dev.StolenSize == (8u << 20) - 0x80000 - 0x1000, "memory of the BIOS", Dev.StolenSize);

    // Pages of Windows
    PMDL Mdl = SimPages(3 * PAGE_SIZE);
    PPFN_NUMBER Pfn = MmGetMdlPfnArray(Mdl);
    Pfn[0] = 0x12345; Pfn[1] = 0xFFFFF; Pfn[2] = 0x100000;
    const ULONG At = Dev.VidMmApertureOffset + 5 * PAGE_SIZE;
    Check(NT_SUCCESS(IntelHwGttMapPages(&Dev, At, Mdl, 0, 3, FALSE)), "map");
    Check(Gtt[At / 4096] == 0x12345001 && Gtt[At / 4096 + 1] == 0xFFFFF001 && Gtt[At / 4096 + 2] == Dev.ScratchPagePte, "entries, and none above 4 GB");
    Check(!NT_SUCCESS(IntelHwGttMapPages(&Dev, (256u << 20) - PAGE_SIZE, Mdl, 0, 2, FALSE)), "nothing past the end");
    IntelHwGttUnmapPages(&Dev, At, 3);
    Check(Gtt[At / 4096] == Dev.ScratchPagePte, "unmap");
    free(Mdl);
    Check(!IntelHasStretch(&Dev) && !IntelCanSnoop(&Dev) && !IntelHasVideo(&Dev) && !IntelHasUnfencedTiles(&Dev) && !IntelIs945(&Dev), "what it cannot do");
    Check(IntelHwSavingCan(&Dev) == 0 && !Dev.OverlayPage && !Dev.Ops->RenderGdi, "nothing of the 3D pipeline");
    IntelHwCleanup(&Dev);
    Check(!(Reg(0x203C) & 1) && !Reg(0x20A0) && !Reg(0x2080), "all off at the end");
    NoFaults();
}

static void AllModes(ULONG Pipe, ULONG Ports, const UCHAR* Edid)
{
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, Pipe, Edid, &Modes);
    Check(Modes.Count > 2, "modes", Modes.Count);
    for (ULONG i = 0; i < Modes.Count; ++i) for (ULONG Bits = 16; Bits <= 32; Bits += 16)
    {
        const INTEL_DISPLAY_TIMING m = With(Modes.List[i], Bits);
        const bool Ok = Set(Pipe, Ports, m);
        Check(Ok, "mode", m.HActive, m.VActive);
        if (!Ok) continue;
        const PIPE& p = Pipes[Dev.Pipes[Pipe].PipeB ? 1 : 0];
        Check(!(Reg(p.Cntr) >> 31), "black until there is a picture");
        Show(Pipe, Dev.VidMmApertureOffset + 0x123000 + i * 0x1000, m.Pitch);
        CheckPicture(Pipe, Ports, m);
        const ULONG Clock = Reg(p.Dpll);
        Sim.Tracing = true;
        Sim.Trace.clear();
        Check(Set(Pipe, Ports, m) && Sim.Trace.find("060") == std::string::npos, "the same mode again changes nothing");
        Sim.Tracing = false;
        Check(Reg(p.Dpll) == Clock && (Reg(p.Cntr) >> 31), "still there");
    }
    NoFaults();
}

static void Outputs(USHORT Chip)
{
    if (Start(Chip, VGA))
    {
        Check(Dev.PipeCount == 1 && Dev.MonitorPorts[0] == INTEL_PORT_VGA, "ports", Dev.MonitorPorts[0]);
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && Now[0].HasEdid, "monitor");
        AllModes(0, INTEL_PORT_VGA, Now[0].Edid);
        AllModes(0, INTEL_PORT_VGA, NULL); // All standard ones
        IntelHwCleanup(&Dev);
    }
    if (Start(Chip, VGA | DVI))
    {
        Check(Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_DVI && Dev.MonitorPorts[1] == INTEL_PORT_VGA && IntelCanClone(&Dev), "ports");
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid && Now[1].HasEdid, "monitors");
        AllModes(0, INTEL_PORT_DVI, NULL);
        const INTEL_DISPLAY_TIMING One = With(*IntelHwFindStandardTiming(800, 600)), Two = With(*IntelHwFindStandardTiming(1280, 1024));
        Check(Set(0, INTEL_PORT_DVI, One), "first of two");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        AllModes(1, INTEL_PORT_VGA, NULL);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Check(Set(1, INTEL_PORT_VGA, Two), "second of two");
        Show(1, Dev.VidMmApertureOffset + (8u << 20), Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        CheckPicture(1, INTEL_PORT_VGA, Two);
        IntelHwStopPipe(&Dev, 0);
        Check(!(Reg(Pipes[0].Conf) >> 31) && !(Reg(Pipes[0].Dpll) >> 31) && !(Reg(SDVOB) >> 31), "first one stops");
        CheckPicture(1, INTEL_PORT_VGA, Two);
        Check(Set(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two), "one picture on both");
        Show(0, Dev.VidMmApertureOffset, Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        Check(!(Reg(Pipes[1].Conf) >> 31), "the other pipe has nothing to do");
        // Standby and back
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI | INTEL_PORT_VGA, FALSE);
        Check(!(Reg(ADPA) >> 31) && (Reg(ADPA) >> 10 & 3) == 3 && !Dev.PortsOn, "monitors off");
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI | INTEL_PORT_VGA, TRUE);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        Check(!Set(0, INTEL_PORT_PANEL, Two) && !Set(0, INTEL_PORT_TV, Two), "ports that are not there");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    if (!Mobile(Chip)) return;
    for (int What : { (int)PANEL_A, (int)PANEL_B, (int)PANEL_DARK, PANEL_A | DVI | VGA })
    {
        if (!Start(Chip, What)) continue;
        Check(Dev.Panel && Dev.PipeCount == 1 && Dev.MonitorPorts[0] == INTEL_PORT_PANEL, "only the panel");
        if (!Dev.Panel) continue;
        const ULONG b = What & PANEL_A ? 0 : 1;
        Check(Dev.Pipes[0].PipeB == (BOOLEAN)b, "pipe of the panel");
        Check(Near(Dev.PanelTiming.PixelClockKHz, What == PANEL_DARK ? 108000 : 93428, 0.02), "its clock", Dev.PanelTiming.PixelClockKHz);
        AllModes(0, INTEL_PORT_PANEL, What == PANEL_DARK ? Digital : NULL);
        Check(!Set(0, INTEL_PORT_VGA, With(Dev.PanelTiming)), "nothing else");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(!(Reg(PP) & 1) && !(Reg(PWM) & 0xFFFF), "panel off");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check((Reg(PP) & 1) && (Reg(PWM) & 0xFFFF), "panel on again");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
}

static void Interrupt(ULONG Pipe, ULONG Expected)
{
    const PIPE& p = Pipes[Dev.Pipes[Pipe].PipeB ? 1 : 0];
    Sim.Time += 16667;
    Sim.Regs[p.Stat / 4] |= 1u << 2;
    Sim.Regs[0x20A4 / 4] = Dev.Pipes[Pipe].PipeB ? 0x10 : 0x40;
    ULONG Events = 0, Fence = 0;
    Check(IntelHwHandleInterrupt(&Dev, &Events, &Fence) && Events == Expected, "interrupt", Events, Expected);
    Check(Reg(p.Stat) >> 2 & 1, "status written back");
    Sim.Regs[p.Stat / 4] &= ~4u;
    Sim.Regs[0x20A4 / 4] = 0;
}

static void Flips(USHORT Chip)
{
    if (!Start(Chip, VGA | DVI)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
    Check(Set(0, INTEL_PORT_DVI, m) && Set(1, INTEL_PORT_VGA, m), "modes");
    const ULONG a = Dev.VidMmApertureOffset + 0x400000, b = a + 0x301000, c = b + 0x301000;
    Show(0, a, m.Pitch);
    Show(1, c, m.Pitch);
    IntelHwEnableVSync(&Dev, TRUE);
    Check((Reg(Pipes[0].Stat) >> 18 & 1) && (Reg(Pipes[1].Stat) >> 18 & 1), "source on");
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Interrupt(1, INTEL_HW_EVENT_VSYNC2);
    Check(Dev.Pipes[0].Flip.Shown.Surface == a && Dev.Pipes[1].Flip.Shown.Surface == c, "pictures");

    // An immediate flip, and then work that draws into the picture that is still visible
    static INTEL_BLT Blt;
    memset(&Blt, 0, sizeof(Blt));
    Blt.Magic = INTEL_BLT_MAGIC;
    Blt.Count = 1;
    Blt.Color = 0xFF112233;
    Blt.Dst.Offset = a - Dev.VidMmApertureOffset;
    Blt.Dst.Pitch = m.Pitch;
    Blt.Dst.Width = 1024;
    Blt.Dst.Height = 768;
    Blt.Dst.Size = m.Pitch * 768;
    Blt.Rects[0].Right = 100;
    Blt.Rects[0].Bottom = 50;
    IntelHwSetPrimarySurface(&Dev, 0, b, m.Pitch, TRUE);
    const ULONG Tail = Reg(0x2030);
    Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 7, &Blt)), "work");
    Check(Reg(0x2030) == Tail && Dev.RingTail != Tail, "it waits for the screen");
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Check(Reg(0x2030) == Dev.RingTail && !Dev.Pipes[0].Flip.Held, "and goes on after the switch");
    for (int i = 0; i < 300; ++i)
    {
        IntelHwSetPrimarySurface(&Dev, 0, i & 1 ? a : b, m.Pitch, TRUE);
        Blt.Dst.Offset = (i & 1 ? b : a) - Dev.VidMmApertureOffset;
        IntelHwSubmitBlt(&Dev, 8 + i, &Blt);
        Interrupt(0, INTEL_HW_EVENT_VSYNC);
        Check(Reg(Pipes[0].Surf) + Reg(Pipes[0].Lin) == (i & 1 ? a : b) && !Dev.Pipes[0].Flip.Held && !Dev.Pipes[0].Flip.CopyWanted, "fast program", i);
    }
    // Only as long as somebody needs it
    IntelHwEnableVSync(&Dev, FALSE);
    for (int i = 0; i < 200 && Dev.Pipes[0].Flip.Watch; ++i) Interrupt(0, 0);
    Check(!Dev.Pipes[0].Flip.Watch && !(Reg(Pipes[0].Stat) >> 18 & 1), "source off");
    // A stop must not leave work behind.
    IntelHwSetPrimarySurface(&Dev, 0, b, m.Pitch, TRUE);
    IntelHwSetPrimarySurface(&Dev, 0, a, m.Pitch, TRUE);
    Blt.Dst.Offset = b - Dev.VidMmApertureOffset;
    IntelHwSubmitBlt(&Dev, 1000, &Blt);
    IntelHwStopPipe(&Dev, 0);
    Check(Reg(0x2030) == Dev.RingTail, "nothing waits for a pipe that is off");
    IntelHwShowPrimary(&Dev, 1, FALSE);
    Check(!(Reg(Pipes[1].Cntr) >> 31), "hidden");
    IntelHwShowPrimary(&Dev, 1, TRUE);
    Check(Reg(Pipes[1].Cntr) >> 31 == 1 && Reg(Pipes[1].Surf) + Reg(Pipes[1].Lin) == c, "visible");
    NoFaults();
    IntelHwCleanup(&Dev);
}

// Runs the ring as the chip would. Returns the last fence, and counts the rectangles.
static ULONG RunRing(ULONG From, ULONG* Rects, ULONG* Interrupts, bool* Flushed)
{
    ULONG Fence = 0;
    *Rects = *Interrupts = 0;
    *Flushed = true;
    for (ULONG At = From; At != Reg(0x2030);)
    {
        const ULONG* d = (const ULONG*)Dev.RingCpuBase + At / 4;
        ULONG Length = 1;
        const ULONG v = d[0];
        if (v >> 29 == 2)
        {
            Length = (v & 0xFF) + 2;
            const bool Copy = (v >> 22 & 0x7F) == 0x53;
            Check((v >> 22) == (Copy ? 0x153u : 0x150u) && Length == (Copy ? 8u : 6u), "command", v);
            Check((d[1] >> 16 & 0xFF) == (Copy ? 0xCCu : 0xF0u), "raster operation", d[1]);
            Check(d[4] >= Dev.VidMmApertureOffset, "target");
            ++*Rects;
            *Flushed = false;
        }
        else if (v == 0x02000000) *Flushed = true;
        else if (v >> 23 == 0x21)
        {
            Length = 3;
            Check(*Flushed, "fence before the flush");
            Dev.HwsCpuBase[d[1] >> 2] = d[2];
            if (d[1] >> 2 == GEN3_HWS_FENCE_INDEX) Fence = d[2];
        }
        else if (v == 0x01000000) ++*Interrupts;
        else Check(v == 0, "unknown command", v);
        At += Length * 4;
        Check(At <= Dev.RingSize, "command over the end of the ring");
        At &= Dev.RingSize - 1;
    }
    return Fence;
}

static void Ring(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    static INTEL_BLT Blt;
    ULONG Rects, Interrupts, Events, Done;
    bool Flushed;
    for (ULONG Fence = 1; Fence < 400; ++Fence)
    {
        memset(&Blt, 0, sizeof(Blt));
        Blt.Magic = INTEL_BLT_MAGIC;
        Blt.Count = Fence * 7 % (INTEL_BLT_MAX_RECTS + 1);
        Blt.Copy = Fence & 1 ? INTEL_BLT_COPY : 0;
        Blt.Dst.Pitch = Blt.Src.Pitch = 4096;
        Blt.Dst.Offset = 0x100000;
        Blt.Src.Offset = 0x900000;
        for (ULONG i = 0; i < Blt.Count; ++i) { Blt.Rects[i].Right = i + 1; Blt.Rects[i].Bottom = 10; }
        const ULONG Before = Reg(0x2030);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence, Fence % 11 ? &Blt : NULL)), "submit", Fence);
        Check(RunRing(Before, &Rects, &Interrupts, &Flushed) == Fence && Interrupts == 1, "fence", Fence);
        Check(Rects == (Fence % 11 ? Blt.Count : 0), "rectangles", Rects, Blt.Count);
        Sim.Regs[0x20A4 / 4] = 2;
        Check(IntelHwHandleInterrupt(&Dev, &Events, &Done) && (Events & INTEL_HW_EVENT_FENCE) && Done == Fence, "fence reported", Done, Fence);
    }
    ULONG Before = Reg(0x2030);
    Check(NT_SUCCESS(IntelHwPreempt(&Dev, 77)), "preempt");
    RunRing(Before, &Rects, &Interrupts, &Flushed);
    Sim.Regs[0x20A4 / 4] = 2;
    Check(IntelHwHandleInterrupt(&Dev, &Events, &Done) && Events == INTEL_HW_EVENT_PREEMPT && Dev.ReportedPreempt == 77, "preemption reported", Events);
    // What needs the 3D pipeline only gets its fence.
    Blt.Copy = INTEL_BLT_STRETCH;
    Blt.Count = 3;
    Before = Reg(0x2030);
    Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 500, &Blt)) && RunRing(Before, &Rects, &Interrupts, &Flushed) == 500 && !Rects, "no stretching");
    Sim.Regs[0x20A4 / 4] = 0;
    Check(!IntelHwHandleInterrupt(&Dev, &Events, &Done), "interrupt of another device");
    NoFaults();
    IntelHwCleanup(&Dev);
}

static void Pointer(USHORT Chip)
{
    if (!Start(Chip, VGA | DVI)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
    Set(0, INTEL_PORT_DVI, m);
    Set(1, INTEL_PORT_VGA, m);
    static ULONG Image[32 * 32];
    for (ULONG& i : Image) i = 0x80402010;
    DXGKARG_SETPOINTERSHAPE Shape = {};
    Shape.Flags.Color = 1;
    Shape.Width = Shape.Height = 32;
    Shape.Pitch = 128;
    Shape.pPixels = Image;
    for (ULONG i = 0; i < 2; ++i)
    {
        const PIPE& p = Pipes[i];
        Check(NT_SUCCESS(IntelHwSetPointerShape(&Dev, i, &Shape)) && NT_SUCCESS(IntelHwSetPointerPosition(&Dev, i, 100, 200, TRUE)), "pointer");
        Check((Reg(p.CurCntr) & 0x27) == 0x27 && (Reg(p.CurCntr) >> 28 & 3) == i && Reg(p.CurPos) == (200u << 16 | 100), "shown", Reg(p.CurCntr));
        const ULONG Base = Reg(p.CurBase);
        Check(Base >= Dev.Pipes[i].CursorHwAddress && Base < Dev.VidMmApertureOffset, "image", Base);
        const ULONG* Pixels = Dev.Pipes[i].CursorCpuBase + (Base - Dev.Pipes[i].CursorHwAddress) / 4;
        Check(Pixels[0] == 0x80402010 && Pixels[31 * 64 + 31] == 0x80402010 && !Pixels[32] && !Pixels[32 * 64], "pixels");
        IntelHwSetPointerPosition(&Dev, i, -5, -6, TRUE);
        Check(Reg(p.CurPos) == 0x80068005, "left of the screen", Reg(p.CurPos));
        IntelHwSetPointerPosition(&Dev, i, -40, 0, TRUE);
        Check(!(Reg(p.CurCntr) & 0x27), "gone");
        IntelHwSetPointerPosition(&Dev, i, 5, 5, TRUE);
    }
    Check(Reg(Pipes[0].CurBase) != Reg(Pipes[1].CurBase), "images of their own");
    IntelHwStopPipe(&Dev, 0);
    Check(!(Reg(Pipes[0].CurCntr) & 0x27) && (Reg(Pipes[1].CurCntr) & 0x27), "stops with its pipe");
    ULONG Gamma[256];
    for (ULONG i = 0; i < 256; ++i) Gamma[i] = (255 - i) * 0x010101;
    IntelHwSetGamma(&Dev, 1, Gamma);
    Check(Reg(Pipes[1].Palette) == 0xFFFFFF && Reg(Pipes[1].Palette + 255 * 4) == 0, "colors");
    IntelHwKillPointer(&Dev);
    Check(!Reg(Pipes[1].CurCntr) && !Reg(Pipes[1].CurBase), "off before a bug check");
    NoFaults();
    IntelHwCleanup(&Dev);
}

static void Power(USHORT Chip)
{
    for (int What : { VGA | DVI, (int)PANEL_A })
    {
        if ((What & PANEL_A) && !Mobile(Chip)) continue;
        if (!Start(Chip, What)) continue;
        const ULONG Port = What & PANEL_A ? INTEL_PORT_PANEL : INTEL_PORT_DVI;
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
        Check(Set(0, Port, m), "mode");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        ULONG* Gtt = Sim.Regs + 0x80000 / 4;
        const ULONG Entry = (Dev.VidMmApertureOffset >> 12) + 9, Light = Reg(PWM), Delays = Reg(0x61208);
        Gtt[Entry] = 0x55555001;
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(!Dev.Powered && !(Reg(Pipes[0].Conf) >> 31) && !(Reg(Pipes[0].Dpll) >> 31) && !Reg(0x20A0), "asleep");
        ULONG Events, Fence;
        Check(!IntelHwHandleInterrupt(&Dev, &Events, &Fence), "no interrupts in sleep");
        PMDL Mdl = SimPages(PAGE_SIZE);
        MmGetMdlPfnArray(Mdl)[0] = 0x77777;
        IntelHwGttMapPages(&Dev, (Entry + 1) * 4096, Mdl, 0, 1, FALSE); // Into the copy
        free(Mdl);
        Check(Gtt[Entry + 1] == Dev.ScratchPagePte, "page table alone");
        memset(Sim.Regs, 0, sizeof(Sim.Regs));
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(Dev.Powered && Gtt[Entry] == 0x55555001 && Gtt[Entry + 1] == 0x77777001 && Reg(0x2020) == Dev.SavedPgtblCtl, "page table is back");
        Check((Reg(0x203C) & 1) && Reg(0x2080) == 0x01000000 && Reg(0x209C) == 0x00400040 && Reg(0x20A0), "ring is back");
        Check(Reg(0x6204) == (Mobile(Chip) ? 0x20000000u : 0x70810000u), "clock gating is back");
        if (What & PANEL_A) Check(Reg(0x61208) == Delays, "panel delays are back");
        Check(Set(0, Port, m), "mode after sleep");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, Port, m);
        if (What & PANEL_A) Check(Reg(PWM) == Light, "light after sleep", Reg(PWM), Light);
        NoFaults();

        // The chip hangs.
        IntelHwSubmitBlt(&Dev, 42, NULL);
        const ULONG Resets = Dev.Resets;
        Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)) && Dev.Resets == Resets + 1, "reset");
        Check(Sim.Resets.size() == 2 && Sim.Resets[0] == 1 && Sim.Resets[1] == 3, "render and then media");
        Check(Dev.HwsCpuBase[GEN3_HWS_FENCE_INDEX] == 42 && (Reg(0x203C) & 1) && Reg(0x2030) == Dev.RingTail, "work counts as done");
        Check(NT_SUCCESS(Dev.Ops->Restart(&Dev)), "restart");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, Port, m);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 43, NULL)), "work again");
        NoFaults();
        IntelHwCleanup(&Dev);
    }
}

static ULONG Light() { return (Reg(PWM2) >> 30 & 1 ? Sim.Factor : 1u) * (Reg(PWM) & 0xFFFF); }

static void Brightness(USHORT Chip)
{
    if (!Mobile(Chip))
    {
        if (Start(Chip, VGA)) Check(!IntelHwHasBacklight(&Dev), "no backlight");
        return;
    }
    for (int Combined = 0; Combined < 2; ++Combined)
    {
        SimReset(Chip);
        // Start sets everything up from nothing, so the mode of the light has to come between.
        Case = Combined ? "light in two parts" : "light";
        Sim.PanelEdid = Digital;
        Sim.Regs[0x61208 / 4] = 0x00C80001;
        LightPanel(1);
        Sim.Regs[PWM / 4] = 0x12340000 | (Combined ? 0x1234 : 0x91A);
        Sim.Regs[PWM2 / 4] = Combined ? 1u << 31 | 1u << 30 : 1u << 31;
        Sim.Factor = Combined ? 0x80 : 0xFF;
        Check(NT_SUCCESS(SimStart(&Dev)) && IntelHwHasBacklight(&Dev), "backlight");
        UCHAR Percent = 0;
        Check(NT_SUCCESS(IntelHwGetBrightness(&Dev, &Percent)) && Percent >= 46 && Percent <= 50, "of the BIOS", Percent);
        const ULONG Max = Combined ? 0x1234 * 255 : 0x1234;
        const INTEL_DISPLAY_TIMING m = With(Dev.PanelTiming);
        Check(Set(0, INTEL_PORT_PANEL, m) && Near(Light(), Max / 2, 0.02), "stays with the mode", Light(), Max / 2);
        ULONG Last = 0;
        for (ULONG i = 0; i <= 100; ++i)
        {
            Check(NT_SUCCESS(IntelHwSetBrightness(&Dev, (UCHAR)i)) && Light() > Last && Reg(PWM) >> 16 == 0x1234, "brighter", i, Light());
            Last = Light();
            Check(NT_SUCCESS(IntelHwGetBrightness(&Dev, &Percent)) && Percent == i, "what was set", Percent, i);
        }
        Check(Near(Last, Max, 0.01), "all of it", Last, Max);
        Check(!NT_SUCCESS(IntelHwSetBrightness(&Dev, 101)), "too much");
        IntelHwSetBrightness(&Dev, 30);
        const ULONG Low = Light();
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(!Light(), "dark", Light());
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check(Near(Light(), Low, 0.01), "the same after standby", Light(), Low);
        // Changed in standby
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        IntelHwSetBrightness(&Dev, 70);
        Check(!Light(), "still dark", Light());
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check(Near(Light(), Max * 0.715, 0.02), "changed in standby", Light(), Max * 0.715);
        // Changed in sleep
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(NT_SUCCESS(IntelHwSetBrightness(&Dev, 40)), "taken in sleep");
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Set(0, INTEL_PORT_PANEL, m);
        Check(Near(Light(), Max * 0.43, 0.02), "changed in sleep", Light(), Max * 0.43);
        NoFaults();
        IntelHwCleanup(&Dev);
    }
}

static void Formulas()
{
    Case = "formulas";
    Check(Gen4GttBytes(1) == 512 * 1024 && Gen4GttBytes(3) == 256 * 1024 && Gen4GttBytes(5) == 128 * 1024, "size of the page table");
    Check(Gen4PixelMultiplier(1) == 0 && Gen4PixelMultiplier(2) == 0x100 && Gen4PixelMultiplier(4) == 0x300, "multiplier");
    Check(Gen4FitPanel(1280, 800, 1280, 800, FALSE) == 0, "whole panel");
    Check(Gen4FitPanel(1024, 768, 1280, 800, FALSE) == 0x88000000 && Gen4FitPanel(1280, 720, 1280, 800, TRUE) == 0xAC000000, "bars");
    Check(Gen4FitPanel(640, 400, 1280, 800, FALSE) == 0x80000000, "same shape");
    // Both parts of the light together, for every level of some panels
    for (ULONG Max : { 1u, 100u, 0x1234u, 0x7FFFu }) for (int Combined = 0; Combined < 2; ++Combined)
    {
        const ULONG Ctl = Max << 16, All = Gen4LightMax(Ctl, (BOOLEAN)Combined);
        for (ULONG Level = 0; Level <= All + 5; Level += 1 + All / 5000)
        {
            const GEN4_LIGHT l = Gen4SplitLight(Ctl, (BOOLEAN)Combined, Level);
            const ULONG Wanted = min(Level, All), Made = l.Duty * (Combined ? l.Factor : 1);
            if (l.Duty > Max || !l.Factor || Made > Wanted || Made + 255 + All / 250 < Wanted) { Check(false, "light", Level, Made); break; }
        }
        ++Checks;
    }
}

int main(int Count, char**)
{
    SimReset(0x29A2);
    Sim.Verbose = Count > 1;
    SimMakeEdid(Analog, false);
    SimMakeEdid(Digital, true);
    Formulas();
    for (USHORT Chip : Chips)
    {
        Startup(Chip);
        Outputs(Chip);
        Flips(Chip);
        Ring(Chip);
        Pointer(Chip);
        Power(Chip);
        Brightness(Chip);
    }
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
