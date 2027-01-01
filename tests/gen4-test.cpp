// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// The Gen 4 backend against the simulated PC of sim.cpp: outputs, modes, pictures, the pointer, the ring,
// sleep, resets and the light of a panel. The checks decode the registers by themselves.
// Build it with gen4-test.cmd. -v shows the messages of the driver.
#include "sim.h"
#include "bdd.hxx"
#include "gen4_regs.hxx"
#include "gen4_timing.hxx"
#include "gen4_exec.hxx"
#include "gen4_render.hxx"
#include "intel_gdi.hxx"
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

static const USHORT Chips[] = { 0x2972, 0x2982, 0x2992, 0x29A2, 0x2A02, 0x2A12, 0x2A42, 0x2E02, 0x2E12, 0x2E22, 0x2E32, 0x2E42, 0x2E92 };
static bool Mobile(USHORT Chip) { return (Chip & 0xFF00) == 0x2A00; }
static bool Is4(USHORT Chip) { return Chip == 0x2A42 || (Chip & 0xFF00) == 0x2E00; }
static ULONG* Table() { return Sim.Regs + (Is4(Sim.Device) ? 0x200000 : 0x80000) / 4; }
static const ULONG StatusPage = 9 * 1024 * 1024 - 4096; // Where the 4 series has it in the page table

static void CheckClockGating()
{
    const bool m = Mobile(Sim.Device);
    if (!Is4(Sim.Device)) { Check(Reg(0x6204) == (m ? 0x20000000u : 0x70810000u), "clock gating", Reg(0x6204)); return; }
    Check(!Reg(0x6204) && Reg(0x6208) == 0x2C0 && !Reg(0x6210) && Reg(0x6200) == (m ? 0x1004000Cu : 0x1000000Cu), "clock gating", Reg(0x6208), Reg(0x6200));
    if (!m) Check((Reg(0x14D68) & 15) == 13, "voltage of the ports", Reg(0x14D68));
}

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
    if (Is4(Sim.Device))
    {
        const ULONG m = 5 * (m1 + 2) + m2 + 2;
        Check(Vco >= 1750000 && Vco <= 3500000 && n >= 1 && n <= 4 && m >= 104 && m <= 138 && m1 >= 16 && m1 <= 23 && m2 >= 5 && m2 <= 11, "oscillator", Vco, m);
    }
    else Check(Vco >= 1400000 && Vco <= 2800000, "oscillator", Vco);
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
    // The chip adds half a line to each field.
    Check(Reg(p.HTotal + 12) == ((t.VTotal - 1 - (t.Interlaced ? 1 : 0)) << 16 | (t.VActive - 1)) && Reg(p.HTotal + 16) == Reg(p.HTotal + 12), "VTOTAL and VBLANK");
    Check(Reg(p.HTotal + 20) == ((t.VSyncEnd - 1) << 16 | (t.VSyncStart - 1)), "VSYNC");
}

static void Show(ULONG Pipe, ULONG Offset, ULONG Pitch)
{
    const INTEL_PIPE& P = Dev.Pipes[Pipe];
    const PIPE& p = Pipes[P.PipeB ? 1 : 0];
    Check(NT_SUCCESS(IntelHwSetPrimarySurface(&Dev, Pipe, Offset, Pitch, FALSE)), "picture");
    Check(Reg(p.Cntr) >> 31 == 1 && Reg(p.Surf) + Reg(p.Lin) == Offset && !(Reg(p.Surf) & 0x1FFFF) && Reg(p.Stride) == Pitch, "address of the picture", Reg(p.Surf), Reg(p.Lin));
}

// The DisplayPort monitor that the picture goes to
static const SIM_DP* DpSink() { return Dev.Dp.There ? &Sim.Dp[Dev.SdvoPort == 0x61160] : NULL; }
static bool OwnPort() { return Sim.Dvi[0].There || Sim.Dvi[1].There; }

// What reaches the monitors at these ports
static void CheckPicture(ULONG Pipe, ULONG Ports, const INTEL_DISPLAY_TIMING& m)
{
    const bool Panel = Ports == INTEL_PORT_PANEL, Dvi = (Ports & INTEL_PORT_DVI) != 0;
    INTEL_DISPLAY_TIMING t = Panel ? Dev.PanelTiming : m; // The signal
    if (m.ScreenWidth)
    {
        t.HActive = m.ScreenWidth;
        t.VActive = m.ScreenHeight;
    }
    const ULONG b = Dev.Pipes[Pipe].PipeB ? 1 : 0;
    const PIPE& p = Pipes[b];
    Check(Reg(p.Conf) >> 30 == 2, "pipe with one pixel per clock", Reg(p.Conf));
    Check((Reg(p.Dpll) >> 31) && (Reg(p.Dpll) >> 28 & 1), "clock on, not for VGA text");
    Check((Reg(p.Dpll) >> 26 & 3) == (Panel ? 2u : 1u), "kind of clock");
    const ULONG Times = (Reg(p.Md) >> 8 & 63) + 1;
    const SIM_DP* const Dp = Dvi ? DpSink() : NULL;
    if (Dp)
    {
        const ULONG s = Reg(Dev.Dp.Port), Pipe = 0x70000 + b * 0x1000, Lanes = (s >> 19 & 7) + 1;
        const double Rate = Dp->Dpcd[0x100] == 0x0A ? 268800 : 162000;
        const ULONG Most = (Dp->Dpcd[2] & 0x1F) == 1 ? 1 : (Dp->Dpcd[2] & 0x1F) == 2 ? 2 : 4;
        Check((s >> 28) == (b ? 0xFu : 0xBu) && !(s >> 5 & 0x1FFF), "DisplayPort sends the picture", s);
        Check((s >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (s >> 4 & 1) == (ULONG)(m.VSyncPositive != 0), "sync of DisplayPort", s);
        Check(!(Reg(0x61140) >> 31) && !(Reg(0x61160) >> 31), "no DVI signal");
        Check((Dp->Dpcd[0x101] & 0x1F) == Lanes && Lanes <= Most && !Dp->Dpcd[0x102] && (Dp->Dpcd[0x600] & 3) == 1, "settings of the monitor", Lanes, Dp->Dpcd[0x102]);
        Check((s >> 18 & 1) == (ULONG)(Dp->Dpcd[0] >= 0x11 && (Dp->Dpcd[2] & 0x80)), "longer marks if the monitor knows them", s);
        Check(Dp->Dpcd[0x100] == 6 || (Dp->Dpcd[0x100] == 0x0A && Dp->Dpcd[1] >= 0x0A), "speed of the link", Dp->Dpcd[0x100]);
        Check(Reg(Pipe + 0x50) >> 25 == 63 && Near((double)(Reg(Pipe + 0x50) & 0xFFFFFF) / Reg(Pipe + 0x54), m.PixelClockKHz * 3 / (Rate * Lanes), 1e-6) &&
              (Reg(Pipe + 0x50) & 0xFFFFFF) <= Reg(Pipe + 0x54), "the picture fits into the link", Reg(Pipe + 0x50), Reg(Pipe + 0x54));
        Check(Near((double)Reg(Pipe + 0x60) / Reg(Pipe + 0x64), m.PixelClockKHz / Rate, 1e-6) && !(Reg(Pipe + 0x60) >> 24) && !(Reg(Pipe + 0x54) >> 24), "clock for the monitor", Reg(Pipe + 0x60), Reg(Pipe + 0x64));
        Check(Times == 1 && (Reg(p.Dpll) >> 30 & 1) && (Dp->Dpcd[0x202] & (Lanes == 1 ? 0x0F : 0xFF)) == (Lanes == 1 ? 7 : 0x77) && (Dp->Dpcd[0x204] & 1), "link", Dp->Dpcd[0x202]);
    }
    const double Clock = Dp ? (double)t.PixelClockKHz : ClockKHz(p, Panel);
    Check(Near(Clock, (double)t.PixelClockKHz * Times, 0.006), "clock", Clock, (double)t.PixelClockKHz * Times);
    if (Dp) ; // Done above
    else if (Dvi && OwnPort()) Check(Times == 1 && (Reg(p.Dpll) >> 30 & 1), "clock of the port", Clock);
    else if (Dvi) Check(Clock > 99000 && Clock < 201000 && (Reg(p.Dpll) >> 30 & 1), "clock of the link", Clock);
    else Check(Times == 1 && !(Reg(p.Dpll) >> 30 & 1), "no link");
    Check(!(Reg(p.Md) & ~0x3F00u), "multiplier register");
    const bool Centered = (Panel || m.ScreenWidth) && m.Scaling == IGFX_SCALE_CENTER;
    if (Centered)
    {
        // The borders and the picture together have the size of the panel, and the line has its length.
        const ULONG h = Reg(p.HTotal), hb = Reg(p.HTotal + 4), hs = Reg(p.HTotal + 8), v = Reg(p.HTotal + 12), vb = Reg(p.HTotal + 16), vs = Reg(p.HTotal + 20);
        Check(h == ((t.HTotal - 1) << 16 | (m.HActive - 1)) && v == ((t.VTotal - 1) << 16 | (m.VActive - 1)), "totals around a centered picture", h, v);
        Check(t.HTotal - 1 - (hb >> 16) + (hb & 0xFFFF) + 1 == t.HActive && t.VTotal - 1 - (vb >> 16) + (vb & 0xFFFF) + 1 == t.VActive, "borders", hb, vb);
        Check((hs & 0xFFFF) >= (hb & 0xFFFF) && hs >> 16 <= hb >> 16 && (vs & 0xFFFF) >= (vb & 0xFFFF) && vs >> 16 <= vb >> 16, "sync in blanking", hs, vs);
        if (Panel) Check(Reg(LVDS) >> 15 & 1, "borders on the link", Reg(LVDS));
    }
    else
    {
        CheckTiming(p, t);
        if (Panel) Check(!(Reg(LVDS) >> 15 & 1), "no borders on the link", Reg(LVDS));
    }
    Check(Reg(p.Src) == ((m.HActive - 1) << 16 | (m.VActive - 1)), "size of the pipe");
    // The second field starts half a line later, which a port and an encoder learn in different ways.
    const bool Encoder = Dvi && !OwnPort() && !Dp;
    Check((Reg(p.Conf) >> 21 & 7) == (!m.Interlaced ? 0u : Encoder ? 6u : 5u), "fields of the pipe", Reg(p.Conf));
    Check(Reg(p.HTotal + 40) == (!m.Interlaced ? 0 : Encoder ? (m.HTotal - 1) / 2 : m.HSyncStart - m.HTotal / 2), "start of the second field", Reg(p.HTotal + 40));
    if (Encoder) Check(Sim.Sdvo[0].Input[12] >> 7 == (m.Interlaced ? 1 : 0), "fields for the encoder", Sim.Sdvo[0].Input[12]);
    if (!Panel && !Centered) Check(Dev.Pipes[Pipe].ScanLines == t.VActive / (m.Interlaced ? 2 : 1), "lines until blanking", Dev.Pipes[Pipe].ScanLines);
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
    if (Dvi && !Dp && OwnPort())
    {
        const ULONG s = Reg(Dev.SdvoPort);
        Check(Dev.SdvoPort == (Sim.Dvi[1].There && Sim.Dvi[1].Edid ? 0x61160u : 0x61140u) || !Sim.Dvi[0].Edid, "port with the monitor", Dev.SdvoPort);
        Check(!(Reg(Dev.SdvoPort ^ 0x20) >> 31), "the other one is off");
        Check((s >> 31) && (s >> 30 & 1) == b && (s >> 10 & 3) == 2 && (s >> 7 & 1) && !(s >> 9 & 1) && !(s >> 6 & 1), "DVI port", s);
        Check((s >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (s >> 4 & 1) == (ULONG)(m.VSyncPositive != 0), "sync of DVI", s);
    }
    else if (Dvi && !Dp)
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
        const ULONG l = Reg(LVDS);
        Check((l >> 31) && (l >> 30 & 1) == b && (Reg(PP) & 1), "panel on");
        Check((Reg(PWM) & 0xFFFF) != 0, "light");
    }
    else if (Is4(Sim.Device) && !m.ScreenWidth) Check(!(Reg(PFIT) >> 31) || (Reg(PFIT) >> 29 & 3) != b, "no scaler", Reg(PFIT));
    if (Panel || m.ScreenWidth)
    {
        const ULONG f = Reg(PFIT);
        const bool Same = m.HActive == t.HActive && m.VActive == t.VActive;
        const bool Off = Same || Centered;
        Check((f >> 31) == (Off ? 0u : 1u) && (Off || (f >> 29 & 3) == b), "fitter", f);
        const LONG Wide = (LONG)(t.HActive * m.VActive) - (LONG)(m.HActive * t.VActive);
        if (!Off) Check((f >> 26 & 7) == (m.Scaling == IGFX_SCALE_STRETCH ? 0u : Wide > 0 ? 2u : Wide < 0 ? 3u : 0u), "bars", f >> 26 & 7);
    }
    Check((Dev.PortsOn & Ports) == Ports, "ports on");
    if (Is4(Sim.Device))
    {
        const ULONG w1 = Reg(0x70034), w2 = Reg(0x70038);
        const ULONG Plane = b ? w1 >> 8 & 0x7F : w1 & 0x7F, Pointer = b ? w1 >> 16 & 0x3F : w2 >> 8 & 0x3F;
        // The FIFO has to last for 5 microseconds.
        const double Bytes = (double)t.PixelClockKHz * m.BitsPerPixel / 8 / 1000 * 5;
        Check(Plane <= 0x3F && (Plane * 64 >= Bytes || Plane == 0x3F), "FIFO level", Plane, Bytes / 64);
        Check(Pointer >= 6 && Pointer <= 32 && !(w1 >> 23) && !(Reg(0x7003C) >> 31), "FIFO level of the pointer", Pointer);
        if (!Dev.Pipes[1 - Pipe].ModeSet) Check((b ? w1 & 0x7F : w1 >> 8 & 0x7F) == 2, "FIFO of a dark pipe", w1);
    }
}

enum { VGA = 1, DVI = 2, PANEL_A = 4, PANEL_B = 8, PANEL_DARK = 16, OWN_B = 32, OWN_C = 64, EMPTY_B = 128, DP = 256 };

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
    if (What & (OWN_B | EMPTY_B)) Sim.Dvi[0].There = true;
    if (What & OWN_B) Sim.Dvi[0].Edid = Digital;
    if (What & OWN_C) { Sim.Dvi[1].There = true; Sim.Dvi[1].Edid = Digital; }
    if (What & DP) Sim.Regs[0x64200 / 4] = 1u << 31 | 3u << 28; // Lit from pipe A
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

static ULONG Gen4Seen() { return IntelHwSeenMonitors(&Dev) & 3; }

static void Startup(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    Check(Dev.ChipInfo->Generation == INTEL_GEN_4 && (Dev.ChipInfo->IsMobile != 0) == Mobile(Chip), "chip");
    const bool Four = Is4(Chip);
    if (Four) Check(Reg(0x2020) == 0x7F800007 && !(Reg(0x20C4) & 1) && IntelIs4Series(&Dev), "page table settings", Reg(0x2020));
    Check(Dev.GttSize == (Four ? 0x100000u : 0x80000u) && Dev.VidMmApertureSize == (256u << 20) - Dev.VidMmApertureOffset, "page table", (double)Dev.GttSize, Dev.VidMmApertureSize);
    PHYSICAL_ADDRESS Inside;
    Inside.QuadPart = IntelSurfaceAreaSize(&Dev);
    Check(Dev.CommandAreaSize == 8u << 20 && IntelCommandSegment(&Dev) == INTEL_SEGMENT_COMMANDS, "area for command buffers", Dev.CommandAreaSize);
    Check(IntelStreamAddress(&Dev, INTEL_SEGMENT_COMMANDS, Inside, 0, 4096) == Dev.VidMmApertureOffset + Dev.VidMmApertureSize - (8u << 20), "first command buffer");
    Check(!IntelStreamAddress(&Dev, INTEL_SEGMENT_SURFACES, Inside, 0, 4096) && !IntelStreamAddress(&Dev, INTEL_SEGMENT_COMMANDS, Inside, 0, (8u << 20) + 4), "command buffers elsewhere");
    const ULONG* Gtt = Table();
    Check(Gtt[Dev.VidMmApertureOffset >> 12] == Dev.ScratchPagePte && Gtt[0xFFFF] == Dev.ScratchPagePte, "empty pages");
    Check((Gtt[Dev.RingGttOffset >> 12] & 1) && (Gtt[Dev.Pipes[0].CursorHwAddress >> 12] & 0xFFFFF001) == 0x01000001, "pages of the ring and the pointer");
    if (Four) Check(Reg(0x2080) == StatusPage && Gtt[StatusPage >> 12] == 0x01000001, "status page in the page table", Reg(0x2080));
    else Check(Reg(0x2080) == 0x01000000, "status page at its physical address", Reg(0x2080));
    Check((Reg(0x203C) & 1) && (Reg(0x203C) & 0x1FF000) == Dev.RingSize - 4096 && Reg(0x2038) == Dev.RingGttOffset, "ring");
    Check(Reg(0x209C) == 0x00400040, "MI_MODE");
    CheckClockGating();
    Check(Reg(0x20A0) == ~Reg(0x20A8) && (Reg(0x20A0) & 0x42) == 0x42, "interrupt sources");
    Check(Dev.StolenBase == 0x7F800000 && Dev.StolenSize == (Four ? 0 : (8u << 20) - 0x80000 - 0x1000), "memory of the BIOS", Dev.StolenSize);
    Check(IntelHighestAddress(&Dev) == (Four ? 0xFFFFFFFFFull : 0xFFFFFFFFull), "highest address");

    // Pages of Windows
    PMDL Mdl = SimPages(3 * PAGE_SIZE);
    PPFN_NUMBER Pfn = MmGetMdlPfnArray(Mdl);
    Pfn[0] = 0x12345; Pfn[1] = 0xFFFFF; Pfn[2] = 0x100000;
    const ULONG At = Dev.VidMmApertureOffset + 5 * PAGE_SIZE;
    Check(NT_SUCCESS(IntelHwGttMapPages(&Dev, At, Mdl, 0, 3, FALSE)), "map");
    Check(Gtt[At / 4096] == 0x12345001 && Gtt[At / 4096 + 1] == 0xFFFFF001 && Gtt[At / 4096 + 2] == (Four ? 0x11 : Dev.ScratchPagePte), "entries, and above 4 GB only on the 4 series");
    // The private surfaces come right behind the aperture, and nothing behind them.
    Check(Dev.ShadowArea == 256u << 20, "addresses of the private surfaces", Dev.ShadowArea);
    Check(!NT_SUCCESS(IntelHwGttMapPages(&Dev, Dev.ShadowArea + 2 * GEN3_SHADOW_MAX - PAGE_SIZE, Mdl, 0, 2, FALSE)), "nothing past the end");
    IntelHwGttUnmapPages(&Dev, At, 3);
    Check(Gtt[At / 4096] == Dev.ScratchPagePte, "unmap");
    free(Mdl);
    Check(!IntelCanSnoop(&Dev) && !IntelHasVideo(&Dev) && !IntelHasUnfencedTiles(&Dev) && !IntelIs945(&Dev), "what it cannot do");
    Check(IntelHwSavingCan(&Dev) == (Four ? 1u : 0u) && !Dev.OverlayPage && IntelHasGdi(&Dev), "no overlay, but GDI");
    // With memory that the chip cannot reach, there are no streams, so nothing could turn the picture.
    const BOOLEAN Beyond = Dev.MemoryBeyond;
    Dev.MemoryBeyond = TRUE;
    Check(!IntelHasStretch(&Dev) && !IntelHasTiledWindows(&Dev), "no turned desktop and no tiles for windows without streams");
    Dev.MemoryBeyond = Beyond;
    const ULONG Empty = Dev.ScratchPagePte;
    IntelHwCleanup(&Dev);
    Check(!(Reg(0x203C) & 1) && !Reg(0x20A0) && !Reg(0x2080), "all off at the end");
    if (Four) Check(Gtt[StatusPage >> 12] == Empty, "status page gone from the page table");
    NoFaults();
}

static void AllModes(ULONG Pipe, ULONG Ports, const UCHAR* Edid, UINT32 Scaling = IGFX_SCALE_ASPECT)
{
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, Pipe, Edid, &Modes);
    // Other modes than those of the monitor, and two of them interlaced. A panel takes only their size.
    const IGFX_MONITOR_SETTINGS Own = { Ports == INTEL_PORT_PANEL ? 0u : 2u, { { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 },
                                        { 44900, 7, 1024, 1032, 1208, 1264, 768, 768, 776, 817 } }, Scaling };
    IntelHwAddCustomModes(&Dev, Pipe, &Own, &Modes);
    for (ULONG i = 0; i < Modes.Count; ++i)
    {
        const INTEL_DISPLAY_TIMING& m = Modes.List[i];
        const bool Smaller = Ports == INTEL_PORT_PANEL && (m.HActive != Dev.PanelTiming.HActive || m.VActive != Dev.PanelTiming.VActive);
        Check(m.Scaling == (Smaller ? Scaling : 0), "scaling only of smaller modes", m.HActive, m.Scaling);
    }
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
    if (Start(Chip, 0))
    {
        Check(!IntelHwFindMonitors(&Dev, Now), "no monitor");
        Sim.VgaLoad = true;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && !Now[0].HasEdid, "monitor without an EDID");
        // It must not seem to be gone in an interlaced mode, where the chip cannot look for it.
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 0, NULL, &Modes);
        const IGFX_MONITOR_SETTINGS Own = { 1, { { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 } } };
        IntelHwAddCustomModes(&Dev, 0, &Own, &Modes);
        bool Tried = false;
        for (ULONG i = 0; i < Modes.Count; ++i)
        {
            if (!Modes.List[i].Interlaced) continue;
            Tried = true;
            Check(Set(0, INTEL_PORT_VGA, With(Modes.List[i])), "interlaced mode");
            Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && !Now[0].HasEdid, "still there in an interlaced mode");
        }
        Check(Tried, "an interlaced mode");
        IntelHwCleanup(&Dev);
        NoFaults();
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
        for (UINT32 Scaling = 0; Scaling <= IGFX_SCALE_CENTER; ++Scaling) AllModes(0, INTEL_PORT_PANEL, What == PANEL_DARK ? Digital : NULL, Scaling);
        // Another choice reaches the panel at once, and the picture stays.
        INTEL_DISPLAY_TIMING m = With(Dev.PanelTiming);
        m.HActive = 640; m.VActive = 480;
        Check(Set(0, INTEL_PORT_PANEL, m), "small mode");
        Show(0, Dev.VidMmApertureOffset + 0x5000, m.Pitch);
        for (UCHAR Scaling : { IGFX_SCALE_CENTER, IGFX_SCALE_STRETCH, IGFX_SCALE_ASPECT })
        {
            m.Scaling = Scaling;
            Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)) && Reg(Pipes[b].Cntr) >> 31, "other scaling", Scaling);
            CheckPicture(0, INTEL_PORT_PANEL, m);
        }
        Check(!Set(0, INTEL_PORT_VGA, With(Dev.PanelTiming)), "nothing else");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(!(Reg(PP) & 1) && !(Reg(PWM) & 0xFFFF), "panel off");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check((Reg(PP) & 1) && (Reg(PWM) & 0xFFFF), "panel on again");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
}

// The 4 series with sockets that need no encoder
static void OwnPorts(USHORT Chip)
{
    if (!Is4(Chip)) return;
    for (int What : { VGA | OWN_B, VGA | OWN_C, VGA | EMPTY_B | OWN_C, VGA | OWN_B | DP, OWN_C | DP })
    {
        if (!Start(Chip, What)) continue;
        const bool AtC = !(What & OWN_B);
        Check(Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_DVI && Dev.MonitorPorts[1] == INTEL_PORT_VGA && IntelCanClone(&Dev), "ports");
        Check(Dev.SdvoPort == (AtC ? 0x61160u : 0x61140u), "port with the monitor", Dev.SdvoPort);
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid && (Now[1].Connected != 0) == ((What & VGA) != 0), "monitors");
        Check(Gen4Seen() == (What & VGA ? 3u : 2u), "monitors that answer", Gen4Seen());
        Check(IntelHwWatchMonitors(&Dev) && (Reg(0x61110) >> (AtC ? 28 : 29) & 1) && (Reg(0x61110) >> 9 & 1) && (Reg(0x20A0) >> 17 & 1), "waits for monitors", Reg(0x61110));
        AllModes(0, INTEL_PORT_DVI, NULL);
        Check(!(Reg(0x64200) >> 31), "DisplayPort off");
        INTEL_DISPLAY_TIMING Fast = With(*IntelHwFindStandardTiming(1920, 1080));
        Fast.PixelClockKHz = 170000;
        Check(!Set(0, INTEL_PORT_DVI, Fast), "too fast for the port");
        const INTEL_DISPLAY_TIMING One = With(*IntelHwFindStandardTiming(1920, 1080)), Two = With(*IntelHwFindStandardTiming(1280, 1024));
        Check(Set(0, INTEL_PORT_DVI, One) && Set(1, INTEL_PORT_VGA, Two), "two pictures");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        Show(1, Dev.VidMmApertureOffset + (16u << 20), Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        CheckPicture(1, INTEL_PORT_VGA, Two);
        // Moving the picture keeps the signal, another clock does not.
        for (ULONG i = 0; i < 2; ++i)
        {
            const ULONG Ports = i ? INTEL_PORT_VGA : INTEL_PORT_DVI;
            const INTEL_DISPLAY_TIMING Before = i ? Two : One;
            INTEL_DISPLAY_TIMING Moved = Before;
            Moved.HSyncStart += 8;
            Moved.HSyncEnd += 8;
            Moved.VSyncStart += 1;
            Moved.VSyncEnd += 1;
            const auto Stops = Sim.PipeStop[i];
            Check(NT_SUCCESS(IntelHwRetime(&Dev, i, &Moved)) && Sim.PipeStop[i] == Stops, "moved without a new signal");
            CheckTiming(Pipes[i], Moved);
            CheckPicture(i, Ports, Moved);
            Moved.PixelClockKHz = Moved.PixelClockKHz * 9 / 10;
            Check(NT_SUCCESS(IntelHwRetime(&Dev, i, &Moved)) && Sim.PipeStop[i] != Stops, "another clock");
            CheckPicture(i, Ports, Moved);
            Check(NT_SUCCESS(IntelHwRetime(&Dev, i, &Before)), "back");
            CheckPicture(i, Ports, Before);
        }
        IntelHwStopPipe(&Dev, 0);
        Check(!(Reg(Dev.SdvoPort) >> 31) && !(Reg(Pipes[0].Conf) >> 31), "first one stops");
        CheckPicture(1, INTEL_PORT_VGA, Two);
        Check(Set(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two), "one picture on both");
        Show(0, Dev.VidMmApertureOffset, Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, FALSE);
        Check(!(Reg(Dev.SdvoPort) >> 31), "standby");
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, TRUE);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        // Sleep and a reset
        IntelHwSetPower(&Dev, FALSE, FALSE);
        memset(Sim.Regs, 0, sizeof(Sim.Regs));
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(Set(0, INTEL_PORT_DVI, One), "mode after sleep");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)) && NT_SUCCESS(Dev.Ops->Restart(&Dev)), "reset");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        // The processor of the monitor
        SIM_DDC& d = Sim.Dvi[AtC].Ddc;
        d.There = true;
        for (int i = 0; i < 4; ++i) d.Answer[i] = (UCHAR)(0x11 * (i + 1));
        UCHAR Data[4] = { 0x51, 0x82, 0x01, 0x10 };
        Check(Now[0].Bus == (AtC ? 0x501Cu : 0x5020u) && NT_SUCCESS(IntelHwDdcWrite(&Dev, Now[0].Bus, Data, 4)) && d.Got.size() == 5, "DDC/CI write", Now[0].Bus);
        Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Now[0].Bus, FALSE, Data, 4)) && Data[0] == 0x11 && Data[3] == 0x44, "DDC/CI read", Data[0]);
        // The monitor goes away
        Sim.Dvi[AtC].Edid = NULL;
        Check(Gen4Seen() == (What & VGA ? 1u : 0u), "unplugged");
        Check((IntelHwFindMonitors(&Dev, Now) != 0) == ((What & VGA) != 0), "only VGA is left");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    // Nothing there at the start: the first port, for later
    if (Start(Chip, EMPTY_B | VGA))
    {
        Check(Dev.PipeCount == 2 && Dev.SdvoPort == 0x61140, "port without a monitor", Dev.SdvoPort);
        Check(IntelHwFindMonitors(&Dev, Now) && !Now[0].Connected && Now[1].Connected, "only VGA");
        Sim.Dvi[0].Edid = Digital;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid, "plugged in later");
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1280, 1024));
        Check(Set(0, INTEL_PORT_DVI, m), "its mode");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, m);
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    // An encoder that only has a TV next to a socket of its own
    if (Start(Chip, VGA | OWN_C))
    {
        IntelHwCleanup(&Dev);
        SimReset(Chip);
        Sim.Vga = Analog;
        Sim.Dvi[1].There = true;
        Sim.Sdvo[0].There = true;
        Sim.Sdvo[0].Outputs = 4;
        Check(NT_SUCCESS(SimStart(&Dev)) && Dev.SdvoPort == 0x61160 && Dev.DviPins == 0x501C && Dev.Tv == INTEL_TV_NOWHERE, "TV encoder and a socket", Dev.SdvoPort);
        IntelHwCleanup(&Dev);
        NoFaults();
    }
}

// A DisplayPort monitor with these abilities at port B or C. Its EDID names 1920x1080 with 60, 75, 120, 144, and 180 Hz, like that
// of an Acer XF243Y.
static UCHAR Fast[256];
static void PlugDp(bool AtC, UCHAR Rate, UCHAR Lanes, UCHAR Revision = 0x11)
{
    static const UCHAR Preferred[18] = { 0x02, 0x3A, 0x80, 0x18, 0x71, 0x38, 0x2D, 0x40, 0x58, 0x2C, 0x45, 0x00, 0x0F, 0x28, 0x21, 0x00, 0x00, 0x1E };
    static const UCHAR More[4][18] = {
        { 0x56, 0xA2, 0x80, 0xA0, 0x70, 0x38, 0x1E, 0x40, 0x30, 0x20, 0x35, 0x00, 0x0F, 0x28, 0x21, 0x00, 0x00, 0x1A },
        { 0x86, 0x6F, 0x80, 0xA0, 0x70, 0x38, 0x40, 0x40, 0x30, 0x20, 0x35, 0x00, 0x0F, 0x28, 0x21, 0x00, 0x00, 0x1A },
        { 0x5A, 0x87, 0x80, 0xA0, 0x70, 0x38, 0x4D, 0x40, 0x30, 0x20, 0x35, 0x00, 0x0F, 0x28, 0x21, 0x00, 0x00, 0x1A },
        { 0x2A, 0x44, 0x80, 0xA0, 0x70, 0x38, 0x27, 0x40, 0x30, 0x20, 0x35, 0x00, 0x0F, 0x28, 0x21, 0x00, 0x00, 0x1A } };
    memset(Fast, 0, sizeof(Fast));
    memcpy(Fast, Digital, 128);
    memcpy(Fast + 54, Preferred, 18);
    Fast[126] = 1;
    Fast[128] = 2; Fast[129] = 3; Fast[130] = 4;
    memcpy(Fast + 132, More, sizeof(More));
    for (int Block = 0; Block < 256; Block += 128)
    {
        UCHAR Sum = 0;
        Fast[Block + 127] = 0;
        for (int i = 0; i < 127; ++i) Sum = (UCHAR)(Sum + Fast[Block + i]);
        Fast[Block + 127] = (UCHAR)(0 - Sum);
    }
    SIM_DP& d = Sim.Dp[AtC];
    d = SIM_DP();
    d.There = true;
    d.Edid = Fast;
    d.Dpcd[0] = Revision;
    d.Dpcd[1] = Rate;
    d.Dpcd[2] = Lanes;
    d.Dpcd[0x600] = 1;
}

static void Plugged() // The interrupt of a monitor, and what the driver does about it
{
    Check(IntelHwFindMonitors(&Dev, Now) != 0, "looks at the monitors again");
}

static bool StartDp(USHORT Chip, bool AtC, UCHAR Rate, UCHAR Lanes, UCHAR Revision = 0x11)
{
    if (!Start(Chip, VGA)) return false;
    IntelHwCleanup(&Dev);
    SimReset(Chip);
    Sim.Vga = Analog;
    Sim.Dvi[AtC].There = true;
    PlugDp(AtC, Rate, Lanes, Revision);
    char Name[80];
    sprintf_s(Name, "chip %04X, DisplayPort %c, speed %X, lanes %X", Chip, AtC ? 'C' : 'B', Rate, Lanes);
    Case = Name;
    const bool Ok = NT_SUCCESS(SimStart(&Dev));
    Check(Ok && Dev.Dp.There && Dev.SdvoPort == (AtC ? 0x61160u : 0x61140u) && Dev.PipeCount == 2 && !IntelCanClone(&Dev), "DisplayPort monitor found", Dev.SdvoPort);
    return Ok;
}

// The chip enlarges the smaller resolutions of a DisplayPort monitor.
static void ScaledModes(const INTEL_MODES& Plain, ULONG Most)
{
    const INTEL_DISPLAY_TIMING Own = *IntelHwPreferredMode(&Plain);
    // Own resolutions: one with a refresh rate of the monitor, one without, one with borders, and one with its full size
    static const IGFX_MONITOR_SETTINGS Settings = { 4, {
        { 108000, 3, 1600, 1624, 1704, 1800, 900, 901, 904, 1000 },
        { 97750, 3, 1400, 1448, 1480, 1560, 788, 791, 796, 895 },
        { 148500, 3, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, 48, 48, 28, 28 },
        { 125000, 3, 1920, 1968, 2000, 2080, 1080, 1083, 1088, 1111 } } };
    ULONG Rates = 0, Sizes = 0;
    for (ULONG i = 0; i < Plain.Count; ++i)
    {
        const INTEL_DISPLAY_TIMING& m = Plain.List[i];
        Check(!m.ScreenWidth && !m.Scaling, "plain modes");
        if (m.HActive == Own.HActive && m.VActive == Own.VActive && !m.Interlaced) ++Rates;
        else if (!m.Interlaced && (!i || Plain.List[i - 1].HActive != m.HActive || Plain.List[i - 1].VActive != m.VActive)) ++Sizes;
    }
    for (UINT32 Scaling = 0; Scaling <= IGFX_SCALE_MONITOR; ++Scaling)
    {
        INTEL_MODES Modes = Plain;
        IGFX_MONITOR_SETTINGS s = {};
        s.Scaling = Scaling;
        IntelHwAddCustomModes(&Dev, 0, &s, &Modes);
        // A link that is too slow for the monitor's own resolution leaves nothing to scale to.
        Check((Plain.Native != 0) == (Most >= 148500), "resolution of the monitor", Most);
        if (Scaling == IGFX_SCALE_MONITOR || !Plain.Native)
        {
            Check(Modes.Count == Plain.Count && !memcmp(Modes.List, Plain.List, Plain.Count * sizeof(Plain.List[0])), "without scaling, nothing changes");
            continue;
        }
        ULONG Found = 0;
        for (ULONG i = 0; i < Modes.Count; ++i)
        {
            const INTEL_DISPLAY_TIMING& m = Modes.List[i];
            const bool Smaller = m.HActive < Own.HActive || m.VActive < Own.VActive;
            Check((m.ScreenWidth != 0) == Smaller && m.Scaling == (Smaller ? Scaling : 0) && m.PixelClockKHz <= Most && !(Smaller && m.Interlaced), "scaled modes", m.HActive, m.Scaling);
            if (!Smaller) continue;
            ++Found;
            const INTEL_DISPLAY_TIMING* Full = IntelHwFindSignal(&Modes, m.ScreenWidth, m.ScreenHeight, m.HTotal, m.VTotal, m.PixelClockKHz, FALSE);
            Check(m.ScreenWidth == Own.HActive && m.ScreenHeight == Own.VActive && Full && Full->HTotal == m.HTotal && Full->HSyncStart == m.HSyncStart && Full->VSyncEnd == m.VSyncEnd &&
                  m.Pitch == IgfxPitch(m.HActive * 4) && !m.Preferred, "signal of the monitor", m.HActive, m.HTotal);
            if (i) Check(!IntelHwSameMode(&m, &Modes.List[i - 1]), "no mode twice");
            const INTEL_DISPLAY_TIMING t = With(m, i & 1 ? 16 : 32);
            Check(Set(0, INTEL_PORT_DVI, t), "scaled mode", m.HActive, m.PixelClockKHz);
            Show(0, Dev.VidMmApertureOffset + 0x100000, t.Pitch);
            CheckPicture(0, INTEL_PORT_DVI, t);
        }
        Check(Found == Sizes * Rates && IntelHwPreferredMode(&Modes)->HActive == Own.HActive, "every size with every refresh rate", Found, Sizes * Rates);
        // Another kind of scaling needs a new signal, and it goes on after a reset and sleep.
        INTEL_DISPLAY_TIMING t = With(*IntelHwFindMode(&Modes, 1024, 768));
        Check(Set(0, INTEL_PORT_DVI, t), "4:3 on a wide screen");
        Show(0, Dev.VidMmApertureOffset, t.Pitch);
        t.Scaling = (UCHAR)((Scaling + 1) % 3);
        Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &t)), "other scaling");
        CheckPicture(0, INTEL_PORT_DVI, t);
        Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &t)), "the same scaling again");
        CheckPicture(0, INTEL_PORT_DVI, t);
        // A signal that differs only in its size
        INTEL_DISPLAY_TIMING Small = t;
        Small.ScreenWidth = Small.ScreenHeight = 0;
        Check(Set(0, INTEL_PORT_DVI, Small), "the same numbers without scaling");
        Show(0, Dev.VidMmApertureOffset, t.Pitch);
        Small.Scaling = 0;
        CheckPicture(0, INTEL_PORT_DVI, Small);
        Check(Set(0, INTEL_PORT_DVI, t), "scaled again");
        Show(0, Dev.VidMmApertureOffset, t.Pitch);
        Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)) && NT_SUCCESS(Dev.Ops->Restart(&Dev)), "reset while scaled");
        Show(0, Dev.VidMmApertureOffset, t.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, t);
        // VGA on the other pipe is not scaled, and the scaler is off when its picture is gone.
        const INTEL_DISPLAY_TIMING Vga = With(*IntelHwFindStandardTiming(1280, 1024));
        Check(Set(1, INTEL_PORT_VGA, Vga), "VGA next to a scaled picture");
        Show(1, Dev.VidMmApertureOffset + (16u << 20), Vga.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, t);
        CheckPicture(1, INTEL_PORT_VGA, Vga);
        IntelHwStopPipe(&Dev, 0);
        Check(!(Reg(PFIT) >> 31), "scaler off", Reg(PFIT));
        CheckPicture(1, INTEL_PORT_VGA, Vga);
        Check(!Set(1, INTEL_PORT_VGA, t), "VGA cannot be scaled");
        // The other pipe can have the scaler as well.
        Check(Set(1, INTEL_PORT_DVI, t), "scaled on the other pipe");
        Show(1, Dev.VidMmApertureOffset, t.Pitch);
        CheckPicture(1, INTEL_PORT_DVI, t);
        IntelHwStopPipe(&Dev, 1);
        // Back to the full size
        const INTEL_DISPLAY_TIMING Full = With(Own);
        Check(Set(0, INTEL_PORT_DVI, Full), "full size");
        Show(0, Dev.VidMmApertureOffset, Full.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, Full);
                Modes = Plain;
        s = Settings;
        s.Scaling = Scaling;
        IntelHwAddCustomModes(&Dev, 0, &s, &Modes);
        const INTEL_DISPLAY_TIMING* Like = IntelHwFindMode(&Modes, 1600, 900);
        const INTEL_DISPLAY_TIMING* Odd = IntelHwFindMode(&Modes, 1400, 788);
        const INTEL_DISPLAY_TIMING* Framed = IntelHwFindMode(&Modes, 1824, 1024);
        Check(Like && Like->ScreenWidth == 1920 && Like->Custom && Like->HTotal == Own.HTotal && Like->Scaling == Scaling, "own resolution is scaled");
        Check(Odd && !Odd->ScreenWidth && Odd->PixelClockKHz == 97750 && !Odd->Scaling, "own refresh rate keeps its signal");
        Check(Framed && !Framed->ScreenWidth && Framed->Left == 48, "borders stay");
    }
}

static void DisplayPort(USHORT Chip)
{
    if (!Is4(Chip)) return;
    static const struct { UCHAR Rate, Lanes; } Kinds[] = { { 0x0A, 0x84 }, { 0x14, 0xC4 }, { 0x06, 0x84 }, { 0x0A, 0x82 }, { 0x06, 0x01 } };
    for (int k = 0; k < 10; ++k)
    {
        const bool AtC = k & 1;
        const auto& Kind = Kinds[k / 2];
        if (!StartDp(Chip, AtC, Kind.Rate, Kind.Lanes)) continue;
        SIM_DP& d = Sim.Dp[AtC];
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && Now[0].HasEdid && !memcmp(Now[0].Edid, Fast, 256) && Now[1].HasEdid, "monitors");
        Check(Gen4Seen() == 3, "monitors that answer", Gen4Seen());
        Check(IntelHwWatchMonitors(&Dev) && (Reg(0x61110) >> (AtC ? 28 : 29) & 1), "waits for monitors", Reg(0x61110));
        // Up to 360 MHz, or what the link can carry
        const ULONG Rate = Kind.Rate >= 0x0A ? 268800 : 162000, Most = min(Rate * (Kind.Lanes & 7) / 3, (Mobile(Chip) ? 320000u : 400000u) / 10 * 9);
        Check(IntelHwMaxClock(&Dev, 0) == Most && IntelHwMaxClock(&Dev, 1) == 210000, "fastest picture", IntelHwMaxClock(&Dev, 0), Most);
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 0, Now[0].Edid, &Modes);
        ScaledModes(Modes, Most);
        ULONG Hz = 0;
        for (ULONG i = 0; i < Modes.Count; ++i)
            if (Modes.List[i].HActive == 1920 && Modes.List[i].VActive == 1080 && IntelHwRefreshRate(&Modes.List[i]) > Hz) Hz = IntelHwRefreshRate(&Modes.List[i]);
        Check(Hz == (Most > 346500 ? 144u : Most > 285500 ? 120u : Most > 174500 ? 75u : Most > 148500 ? 60u : 0u), "highest refresh rate", Hz, Most);
        d.NeedVoltage = k % 3;
        d.NeedEmphasis = k % 3 == 2 ? 1 : k % 3;
        d.Defers = k == 3 ? 4 : 0;
        for (ULONG i = 0; i < Modes.Count; ++i) for (ULONG Pipe = 0; Pipe < 1; ++Pipe)
        {
            const INTEL_DISPLAY_TIMING m = With(Modes.List[i], i & 1 ? 16 : 32);
            const bool Ok = Set(0, INTEL_PORT_DVI, m);
            Check(Ok, "mode", m.HActive, m.PixelClockKHz);
            if (!Ok) continue;
            Show(0, Dev.VidMmApertureOffset + 0x100000, m.Pitch);
            CheckPicture(0, INTEL_PORT_DVI, m);
            const int Trained = d.Trained;
            Check(Set(0, INTEL_PORT_DVI, m) && d.Trained == Trained, "the same mode again changes nothing");
        }
        const INTEL_DISPLAY_TIMING Two = With(*IntelHwFindStandardTiming(1280, 1024)), One = With(*IntelHwFindStandardTiming(800, 600));
        INTEL_DISPLAY_TIMING TooFast = With(*IntelHwFindStandardTiming(1920, 1080));
        TooFast.PixelClockKHz = Most + 1000;
        Check(!Set(0, INTEL_PORT_DVI, TooFast), "too fast for the link");
        // Next to VGA, whose clock is its own
        Check(!Set(0, INTEL_PORT_DVI | INTEL_PORT_VGA, One), "no clock for both from one pipe");
        Check(Set(0, INTEL_PORT_DVI, One) && Set(1, INTEL_PORT_VGA, Two), "two pictures");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        Show(1, Dev.VidMmApertureOffset + (16u << 20), Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        CheckPicture(1, INTEL_PORT_VGA, Two);
        INTEL_DISPLAY_TIMING Moved = One;
        Moved.HSyncStart += 8; Moved.HSyncEnd += 8;
        int Trained = d.Trained;
        Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &Moved)) && d.Trained == Trained, "moved without a new signal");
        CheckPicture(0, INTEL_PORT_DVI, Moved);
        Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &One)), "back");
        // Standby, which the monitor hears of
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, FALSE);
        Check(!(Reg(Dev.Dp.Port) >> 31) && d.Dpcd[0x600] == 2, "standby", d.Dpcd[0x600]);
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, TRUE);
        CheckPicture(0, INTEL_PORT_DVI, One);
        // The monitor restarts, or only loses a lane. Without a reason, nothing happens.
        Trained = d.Trained;
        Plugged();
        Check(d.Trained == Trained, "a good link stays");
        d.Dpcd[0x100] = d.Dpcd[0x101] = d.Dpcd[0x108] = 0;
        d.Dpcd[0x201] = 2;
        Plugged();
        Check(d.Trained == Trained + 1 && !d.Dpcd[0x201], "the link starts again", d.Trained, Trained);
        CheckPicture(0, INTEL_PORT_DVI, One);
        // Turned off and on
        d.There = false;
        Check(IntelHwFindMonitors(&Dev, Now) && !Now[0].Connected && Now[1].Connected && Dev.Dp.There && Gen4Seen() == 1, "monitor off");
        d.There = true;
        d.Dpcd[0x100] = d.Dpcd[0x101] = d.Dpcd[0x108] = 0;
        Plugged();
        CheckPicture(0, INTEL_PORT_DVI, One);
        // Sleep and a reset
        IntelHwSetPower(&Dev, FALSE, FALSE);
        memset(Sim.Regs, 0, sizeof(Sim.Regs));
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(Set(0, INTEL_PORT_DVI, One), "mode after sleep");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)) && NT_SUCCESS(Dev.Ops->Restart(&Dev)), "reset");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        // DDC/CI
        d.Ddc.There = true;
        d.Ddc.Got.clear();
        for (int i = 0; i < 64; ++i) d.Ddc.Answer[i] = (UCHAR)(0x11 + i);
        d.Ddc.Answer[1] = 0x80 | 20;
        UCHAR Data[40] = { 0x51, 0x82, 0x01, 0x10 };
        Check(Now[0].HasEdid || IntelHwFindMonitors(&Dev, Now), "monitors");
        Check(Now[0].Bus == (AtC ? 0x64210u : 0x64110u) && NT_SUCCESS(IntelHwDdcWrite(&Dev, Now[0].Bus, Data, 20)) && d.Ddc.Got.size() == 21 && d.Ddc.Got[2] == 0x82, "DDC/CI write", (double)d.Ddc.Got.size());
        Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Now[0].Bus, TRUE, Data, 40)) && Data[0] == 0x11 && Data[22] == 0x11 + 22 && !Data[23] && !d.Open, "DDC/CI read", Data[22]);
        Check(IntelHwDdcRead(&Dev, Now[0].Bus, TRUE, Data, 10) == STATUS_BUFFER_TOO_SMALL && !d.Open, "answer that is too long");
        d.Ddc.There = false;
        Check(!NT_SUCCESS(IntelHwDdcWrite(&Dev, Now[0].Bus, Data, 4)), "no DDC/CI");
        // Another kind of monitor at the same socket, for the same mode, and back
        d.There = false;
        Sim.Dvi[AtC].Edid = Digital;
        Plugged();
        Check(!Dev.Dp.There && Now[0].HasEdid && IntelCanClone(&Dev), "DVI instead of DisplayPort");
        Check(Set(0, INTEL_PORT_DVI, One), "its mode");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Sim.Dvi[AtC].Edid = NULL;
        d.There = true;
        Plugged();
        Check(Dev.Dp.There && Set(0, INTEL_PORT_DVI, One), "DisplayPort again");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        IntelHwStopPipe(&Dev, 0);
        Check(!(Reg(Dev.Dp.Port) >> 31) && d.Dpcd[0x600] == 2, "off");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    // One that never understands the link still gets the picture, and the driver gives up in time.
    if (StartDp(Chip, true, 0x0A, 0x84))
    {
        SIM_DP& d = Sim.Dp[1];
        d.Deaf = true;
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1280, 1024));
        const LONGLONG Before = Sim.Time;
        Check(Set(0, INTEL_PORT_DVI, m) && Reg(0x64200) >> 28 == 0xB && Sim.Time - Before < 1000000, "deaf monitor", (double)(Sim.Time - Before));
        // One without an EDID, and one that sends it in small parts
        d.Deaf = false;
        d.Edid = NULL;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && !Now[0].HasEdid, "no EDID");
        d.Edid = Fast;
        for (d.Most = 1; d.Most < 16; d.Most += 6)
            Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid && !memcmp(Now[0].Edid, Fast, 256), "EDID in parts", d.Most);
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    // A converter for another kind of monitor, with and without one
    if (StartDp(Chip, false, 0x0A, 0x82))
    {
        SIM_DP& d = Sim.Dp[0];
        d.Dpcd[5] = 1;
        d.Dpcd[0x80] = 8;
        d.Dpcd[0x200] = 0;
        Check(IntelHwFindMonitors(&Dev, Now) && !Now[0].Connected, "converter without a monitor");
        d.Dpcd[0x200] = 1;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid, "converter with a monitor");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    // Lit by the BIOS, and the first revision without standby and longer marks
    if (StartDp(Chip, true, 0x0A, 0x04, 0x10))
    {
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1920, 1080));
        Check(Set(0, INTEL_PORT_DVI, m), "mode of the first revision");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, m);
        Check(!(Reg(0x64200) >> 18 & 1), "usual marks");
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, FALSE);
        Check(Sim.Dp[1].Dpcd[0x600] == 1, "standby only without a signal");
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

static ULONG Batch, Forgets, Writes; // What RunRing saw of a stream
static ULONG Picture[8];             // And the last fill or copy in it

// Runs the ring as the chip would. Returns the last fence, and counts the rectangles.
static ULONG RunRing(ULONG From, ULONG* Rects, ULONG* Interrupts, bool* Flushed)
{
    ULONG Fence = 0;
    *Rects = *Interrupts = 0;
    Batch = Forgets = Writes = 0;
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
            memcpy(Picture, d, Length * sizeof(ULONG));
            ++*Rects;
            *Flushed = false;
        }
        else if (v == 0x02000000) *Flushed = true;
        else if (v == (Is4(Sim.Device) ? 0x02000022u : 0x02000002u))
        {
            Check(!Batch, "forgets old state before the stream");
            ++Forgets;
        }
        else if (v == 0x7A004002)
        {
            Length = 4;
            Check((d[1] & 7) == 4 && Table()[d[1] >> 12] == 0x01000001 && (d[1] & 0xFFF) >= 0x100, "write goes to the status page", d[1]);
            ++Writes;
        }
        else if (v == 0x18800180)
        {
            Length = 2;
            Check(Forgets == 2 && Writes == 2, "nothing old left for the stream", Forgets, Writes);
            Batch = d[1];
            *Flushed = false;
        }
        else if (v >> 23 == 0x21)
        {
            Length = 3;
            Check(*Flushed, "fence before the flush");
            Dev.HwsCpuBase[d[1] >> 2] = d[2];
            if (d[1] >> 2 == GEN3_HWS_FENCE_INDEX) Fence = d[2];
        }
        else if (v == 0x01000000) ++*Interrupts;
        else if (v == 0x69040000) Check(Is4(Sim.Device) && Batch && *Flushed, "back to the 3D pipeline after the stream");
        else Check(v == 0, "unknown command", v);
        At += Length * 4;
        Check(At <= Dev.RingSize, "command over the end of the ring");
        At &= Dev.RingSize - 1;
    }
    return Fence;
}

// The screen and the ring go on while the driver waits.
static ULONG PictureTail, PictureRects;
static void PicturesWait()
{
    ULONG Rects, Interrupts, Events, Done;
    bool Flushed;
    const ULONG Tail = Reg(0x2030), Stat = Pipes[Dev.Pipes[0].PipeB ? 1 : 0].Stat / 4;
    RunRing(PictureTail, &Rects, &Interrupts, &Flushed);
    PictureTail = Tail;
    PictureRects += Rects;
    Sim.Regs[Stat] |= 1u << 2;
    Sim.Regs[0x20A4 / 4] = Dev.Pipes[0].PipeB ? 0x10 : 0x40;
    IntelHwHandleInterrupt(&Dev, &Events, &Done);
    Sim.Regs[Stat] &= ~4u;
    Sim.Regs[0x20A4 / 4] = 0;
}

// A program without VSync that draws into hidden surfaces with tiles and copies each picture into the one of Windows.
// The driver has to show the newest picture of every refresh from a private surface and leave the other copies out.
static void Pictures(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1280, 1024));
    Check(Set(0, INTEL_PORT_VGA, m), "mode");
    const ULONG Size = m.Pitch * 1024, Base = Dev.VidMmApertureOffset, Mine = Base + 0x400000, Hidden = Mine + 4 * Size;
    INTEL_PIPE& P = Dev.Pipes[0];
    const PIPE& p = Pipes[P.PipeB ? 1 : 0];
    Show(0, Mine, m.Pitch);
    IntelHwEnableVSync(&Dev, TRUE);
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Check(IntelHasPictures(&Dev), "offered to programs");

    // The line counter still names the last line for a moment when the blank is over. An address written then shows at
    // the next refresh, and that one's interrupt has to report it. An address written in the blank, before its
    // interrupt has come, is one refresh later.
    volatile ULONG& Line = Sim.Regs[(0x70000 + (P.PipeB ? 0x1000 : 0)) / 4];
    const ULONG Refreshed = m.VTotal * m.HTotal / (m.PixelClockKHz / 1000), Blank = (m.VTotal - m.VActive) * Refreshed / m.VTotal;
    Line = m.VTotal - 1;
    Sim.Time += Blank + 10;
    IntelHwSetPrimarySurface(&Dev, 0, Mine + Size, m.Pitch, FALSE);
    Check(!P.Flip.Late, "a flip right after the blank is in time");
    Sim.Time += Refreshed - Blank;
    IntelHwSetPrimarySurface(&Dev, 0, Mine, m.Pitch, FALSE);
    Check(P.Flip.Late, "a flip before the interrupt of its blank is late");
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Check(P.Flip.Shown.Offset == Mine + Size, "the late one is not reported", P.Flip.Shown.Offset);
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Check(P.Flip.Shown.Offset == Mine, "but at the next refresh", P.Flip.Shown.Offset);
    Line = 0;

    static INTEL_BLT Blt;
    memset(&Blt, 0, sizeof(Blt));
    Blt.Magic = INTEL_BLT_MAGIC;
    Blt.Copy = INTEL_BLT_COPY;
    Blt.Count = 1;
    Blt.Dst.Pitch = Blt.Src.Pitch = m.Pitch;
    Blt.Dst.Width = Blt.Src.Width = Blt.Rects[0].Right = 1280;
    Blt.Dst.Height = Blt.Src.Height = Blt.Rects[0].Bottom = 1024;
    Blt.Dst.Size = Blt.Src.Size = Size;
    Blt.Picture.Set = 1;
    Blt.Picture.Layout = 5120 | INTEL_PICTURE_TILED;
    Blt.Picture.Width = 1280;
    Blt.Picture.Height = 1024;
    Blt.Picture.Pitch = m.Pitch;
    Blt.Picture.Bits = 32;

    ULONG Rects, Interrupts, Events, Done, Fence = 0, Skipped = 0, Shown = 0;
    bool Flushed;
    // Refreshes with up to Each pictures. Surface n of Windows belongs to hidden surface n. Windows only flips to a
    // picture that is finished, so the program stops when its work is held.
    auto Flip = [&] { IntelHwSetPrimarySurface(&Dev, 0, Mine + Fence % 3 * Size, m.Pitch, TRUE); };
    auto Refresh = [&](int Each) {
        for (int i = 0; i < Each && !P.Flip.Held; ++i)
        {
            const ULONG n = ++Fence % 3;
            Blt.Src.Offset = Blt.Picture.OriginalOffset = Hidden + n * Size - Base;
            Blt.Dst.Offset = Blt.Picture.PrimaryOffset = Mine + n * Size - Base;
            const ULONG Before = Reg(0x2030), Copies = Dev.Copies;
            Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence, &Blt)), "submit");
            if (P.Flip.Held) break;
            Check(RunRing(Before, &Rects, &Interrupts, &Flushed) == Fence, "fence", Fence);
            if (Rects == Dev.Copies - Copies) ++Skipped;
            Flip();
        }
        const bool Waited = P.Flip.Held;
        const ULONG Before = Reg(0x2030), Copies = Dev.Copies;
        Sim.Time += 16667;
        Sim.Regs[p.Stat / 4] |= 1u << 2;
        Sim.Regs[0x20A4 / 4] = P.PipeB ? 0x10 : 0x40;
        Check(IntelHwHandleInterrupt(&Dev, &Events, &Done) && (Events & INTEL_HW_EVENT_VSYNC), "interrupt");
        Sim.Regs[p.Stat / 4] &= ~4u;
        if (Events & INTEL_HW_EVENT_COPY) IntelHwCopyPicture(&Dev);
        RunRing(Before, &Rects, &Interrupts, &Flushed);
        if (Dev.Copies != Copies)
        {
            // The newest one, right from the hidden surface
            Check(Dev.Copies == Copies + 1 && Picture[7] == Hidden + Fence % 3 * Size, "copy of the newest picture", Picture[7]);
            Check(Picture[0] == 0x54F08006 && Picture[1] == (0x03CC0000 | m.Pitch) && Picture[6] == 1280 && Picture[3] == (1024u << 16 | 1280), "its form", Picture[0], Picture[6]);
            Check(Picture[4] == Dev.ShadowArea || Picture[4] == Dev.ShadowArea + Dev.ShadowSize, "into a private surface", Picture[4]);
            Check(Picture[4] != P.Flip.Shown.Offset, "but not the visible one");
        }
        Sim.Regs[0x20A4 / 4] = 2; // Done
        IntelHwHandleInterrupt(&Dev, &Events, &Done);
        Sim.Regs[0x20A4 / 4] = 0;
        if (Waited && !P.Flip.Held) Flip();
        const ULONG Seen = Reg(p.Surf) + Reg(p.Lin);
        if (Seen >= Dev.ShadowArea) ++Shown;
    };
    for (int i = 0; i < 40 && !P.Flip.ShadowWanted; ++i) Refresh(3);
    Check(P.Flip.ShadowWanted && !Skipped && !Shown, "waiting is noticed", Skipped, Shown);
    ULONG& First = Table()[Dev.ShadowArea >> 12], & Last = Table()[(Dev.ShadowArea + 2 * Size - 1) >> 12];
    First = Last = 0;
    IntelHwReserveShadow(&Dev, 0);
    Check(Dev.ShadowSize == Size && P.Flip.Shadow[0] == 256u << 20, "private surfaces", Dev.ShadowSize);
    Check((First & 1) && (Last & 1), "their pages", First, Last);
    const ULONG Before = Fence, Holds = Dev.RingHolds;
    for (int i = 0; i < 100; ++i) Refresh(5);
    Check(Dev.RingHolds - Holds < 6 && Skipped > (Fence - Before) * 9 / 10 && Shown > 90, "fast program", Dev.RingHolds - Holds, Skipped);

    // The program ends. Its last picture has to come back to the surface of Windows.
    PictureTail = Reg(0x2030);
    PictureRects = 0;
    First = Last = 0;
    Sim.Waiting = PicturesWait;
    IntelHwReleaseShadow(&Dev);
    Sim.Waiting = NULL;
    Check(PictureRects == 1 && Picture[7] == Hidden + Fence % 3 * Size && Picture[4] == Mine + Fence % 3 * Size, "last picture", PictureRects, Picture[4]);
    Check(!Dev.ShadowSize && Reg(p.Surf) + Reg(p.Lin) == Mine + Fence % 3 * Size, "surface of Windows again", Reg(p.Surf));
    Check(First == Dev.ScratchPagePte && Last == Dev.ScratchPagePte, "their pages are gone");
    NoFaults();
    IntelHwCleanup(&Dev);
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
        Blt.Dst.Tiled = Fence >> 1 & 1;
        Blt.Src.Tiled = Fence >> 2 & 1;
        for (ULONG i = 0; i < Blt.Count; ++i) { Blt.Rects[i].Right = i + 1; Blt.Rects[i].Bottom = 10; }
        const ULONG Before = Reg(0x2030);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence, Fence % 11 ? &Blt : NULL)), "submit", Fence);
        Check(RunRing(Before, &Rects, &Interrupts, &Flushed) == Fence && Interrupts == 1, "fence", Fence);
        Check(Rects == (Fence % 11 ? Blt.Count : 0), "rectangles", Rects, Blt.Count);
        if (Rects)
        {
            // Bits 11 and 15 stand for tiles, and the pitch on that side is then in DWORDs.
            const ULONG First = (Blt.Copy ? 0x54F00006 : 0x54300004) | (Blt.Dst.Tiled ? 0x800 : 0) | (Blt.Copy && Blt.Src.Tiled ? 0x8000 : 0);
            Check(Picture[0] == First && (Picture[1] & 0xFFFF) == (Blt.Dst.Tiled ? 1024u : 4096u), "tiles of the target", Picture[0], Picture[1]);
            if (Blt.Copy) Check(Picture[6] == (Blt.Src.Tiled ? 1024u : 4096u), "tiles of the source", Picture[6]);
        }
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

// A drawing with everything that it needs. The tables follow at their own place.
struct DRAWING
{
    UINT32 Words[2048];
    IGFX_EXEC_RELOC Relocs[32];
    INTEL_EXEC_BUFFER Buffers[2];
    INTEL_STREAM Stream;
    UINT32 n;

    void Reloc(UINT32 Word, UINT32 Buffer, UINT32 Offset, UINT32 Flags = 0)
    {
        const IGFX_EXEC_RELOC r = { Word, Buffer, Offset, Flags };
        Relocs[n++] = r;
    }
    UINT32* State(UINT32 Offset) { return Words + Stream.StateWord + Offset / 4; }
    IGFX_EXEC_RELOC& At(UINT32 Word)
    {
        for (UINT32 i = 0; i < n; ++i) if (Relocs[i].Word == Word) return Relocs[i];
        return Relocs[31];
    }

    DRAWING()
    {
        memset(this, 0, sizeof(*this));
        const UINT32 Commands[] = {
            Is4(Sim.Device) ? 0x69040000u : 0x61040000u,
            0x61010004, 1, 0, 1, 0, 0,              // 1: where the tables are
            0x78000005, 0, 0, 0, 0, 0, 0,           // 7: units
            0x78010004, 0, 0, 0, 0, 256,            // 14: binding tables
            0x60003F01, 8 | 8 << 10 | 8 << 20, 16 | 32 << 20, // 20: fences
            0x60010000, 0,                          // 23
            0x78080003, 0, 0, 0, 0,                 // 25: vertices
            0x78090001, 0, 0,                       // 30
            0x79000002, 0, 0x00FF00FF, 0,           // 33
            0x7B001004, 3, 0, 1, 0, 0,              // 37
            0x02000000 };
        memcpy(Words, Commands, sizeof(Commands));
        Stream.Commands = RTL_NUMBER_OF(Commands);
        Stream.StateWords = 96;
        Gen4LayoutStream(&Stream, FALSE);
        Words[Stream.StateWord + 64] = 288; // The only entry of the binding table
        Buffers[0].Size = 65536; Buffers[0].Writable = true;
        Buffers[1].Size = 4096;
        Reloc(3, IGFX_EXEC_STATE, 1);
        Reloc(8, IGFX_EXEC_STATE, 0);
        Reloc(11, IGFX_EXEC_STATE, 64);
        Reloc(12, IGFX_EXEC_STATE, 128);
        Reloc(13, IGFX_EXEC_STATE, 192);
        Reloc(27, 1, 0);
        Reloc(Stream.StateWord + 16, 1, 0x40);                 // The program of the setup unit
        Reloc(Stream.StateWord + 32, 1, 0x80);                 // And of the pixels
        Reloc(Stream.StateWord + 73, 0, 0, IGFX_EXEC_WRITE);   // The picture
    }
    bool Passes()
    {
        Stream.Words = Words;
        Stream.Relocs = Relocs;
        Stream.RelocCount = n;
        Stream.Buffers = Buffers;
        Stream.BufferCount = 2;
        return Gen4FinishStream(&Dev, &Stream) != FALSE;
    }
};

// Two slices of a picture for the media pipeline, and the way back to the 3D pipeline
struct DECODING : DRAWING
{
    enum { UNIT = 32, DESCRIPTORS = 64, TABLE = 320, CONSTANTS = 384 };

    DECODING()
    {
        memset(this, 0, sizeof(*this));
        const UINT32 Commands[] = {
            0x79050004, 0xE0040000, 0, 0, 0, 0,     // No depth buffer
            0x02000000,
            0x69040001,                             // 7: media
            0x61010004, 1, 0, 1, 0, 0,              // 8: where the tables are
            0, 0,                                   // 14
            0x60003001, 0, 364 << 10 | 384 << 20,   // 16: fences
            0x70000001, 0, 0,                       // 19: units
            0x60010000, 15 << 4 | 1,                // 22
            0x60020100, 0,                          // 24: constants
            0x71000004, 0, 1000, 0, 0x7F00, 1 << 24, // 26: slices
            0x71000004, 0, 3000, 0, 0x17F00, 1 << 24, // 32
            0x02000000,                             // 38
            0x69040000 };
        memcpy(Words, Commands, sizeof(Commands));
        Stream.Commands = RTL_NUMBER_OF(Commands);
        Stream.StateWords = 192;
        Gen4LayoutStream(&Stream, FALSE);
        Buffers[0].Size = 65536; Buffers[0].Writable = true;
        Buffers[1].Size = 4096;
        State(UNIT)[0] = 0x80;
        State(UNIT)[1] = 1 << 3 | 28 << 9 | 12 << 16 | 27 << 25;
        for (UINT32 i = 0; i < 16; ++i) State(DESCRIPTORS + i * 16)[3] = TABLE;
        Reloc(10, IGFX_EXEC_STATE, 1);
        Reloc(20, IGFX_EXEC_STATE, 1);
        Reloc(21, IGFX_EXEC_STATE, UNIT);
        Reloc(25, IGFX_EXEC_STATE, CONSTANTS | 15);
        Reloc(29, 1, 0);
        Reloc(35, 1, 1096);
        Reloc(Stream.StateWord + UNIT / 4 + 2, IGFX_EXEC_STATE, DESCRIPTORS);
        for (UINT32 i = 0; i < 16; ++i) Reloc(Stream.StateWord + (DESCRIPTORS + i * 16) / 4, 1, i * 64 | 15);
    }
    void Drop(UINT32 From, UINT32 Count) // Commands with everything that they name
    {
        UINT32 Kept = 0;
        for (UINT32 i = 0; i < n; ++i) if (Relocs[i].Word < From || Relocs[i].Word >= From + Count) Relocs[Kept++] = Relocs[i];
        n = Kept;
        for (UINT32 i = 0; i < Count; ++i) Words[From + i] = 0;
    }
};

static void MediaStreams(bool Can)
{
    Check(IntelHasMedia(&Dev) == Can, "who has the media pipeline");
    Case += ", media";
    static DECODING d;
    d = DECODING();
    Check(d.Passes() == Can, "decoding", d.Stream.BadWord);
    if (!Can) return;
#define NO(What, ...) do { d = DECODING(); __VA_ARGS__; Check(!d.Passes(), "refuses " What); } while (0)
#define YES(What, ...) do { d = DECODING(); __VA_ARGS__; Check(d.Passes(), What, d.Stream.BadWord); } while (0)
    const UINT32 S = d.Stream.StateWord, U = S + DECODING::UNIT / 4, D = S + DECODING::DESCRIPTORS / 4;
    YES("one slice", d.Drop(32, 6));
    YES("all of the buffer", d.Words[28] = 4096);
    // The order of things
    NO("media without a flush", d.Words[6] = 0);
    NO("work between the flush and the switch", d.Drop(0, 7); d.Words[5] = 0x02000000; d.Words[6] = 0x680B0000);
    NO("3D without a flush", d.Words[38] = 0);
    NO("an end in the media pipeline", d.Words[39] = 0);
    NO("an end in the media pipeline without a flush", d.Words[38] = d.Words[39] = 0);
    NO("a slice without a base", d.Drop(8, 6));
    NO("a slice without fences", d.Drop(16, 3));
    NO("a slice without units", d.Drop(19, 3));
    NO("a slice without the size of the constants", d.Drop(22, 2));
    NO("a slice in the 3D pipeline", d.Drop(0, 8));
    NO("a slice after the way back", d.Words[30] = d.Words[31] = 0; d.Drop(26, 6); d.Words[26] = 0x02000000; d.Words[27] = 0x69040000);
    NO("units from before another base", d.Drop(26, 6); d.Words[26] = 0x61010004; d.Words[27] = d.Words[29] = 1; d.Reloc(28, IGFX_EXEC_STATE, 1);
       for (UINT32 i = d.n - 1; i && d.Relocs[i].Word < d.Relocs[i - 1].Word; --i) { const IGFX_EXEC_RELOC r = d.Relocs[i]; d.Relocs[i] = d.Relocs[i - 1]; d.Relocs[i - 1] = r; });
    NO("3D commands in between", d.Words[14] = 0x680B0000);
    NO("a drawing in between", d.Drop(26, 6); d.Words[26] = 0x7B001004);
    // Slices
    NO("a slice past the end of its buffer", d.Words[28] = 4097);
    NO("a slice past the end from the middle", d.Words[34] = 3001);
    NO("an empty slice", d.Words[28] = 0);
    NO("a slice in the tables", d.At(29).Buffer = IGFX_EXEC_STATE);
    NO("a slice that is written", d.At(29).Buffer = 0; d.At(29).Flags = IGFX_EXEC_WRITE);
    NO("a slice at a fixed address", d.Words[29] = 0x1000; d.At(29).Word = 28);
    NO("another program for the unit", d.Words[27] = 1);
    NO("a slice with the wrong length", d.Words[26] = 0x71000005);
    NO("a slice that is cut off", d.Stream.Commands = 36);
    // Fences
    NO("no room for the unit", d.Words[18] = 384 << 20);
    NO("no room for the constants", d.Words[18] = 384 << 10 | 384 << 20);
    NO("more than the buffer has", d.Words[18] = 364 << 10 | 385 << 20);
    NO("fences of the 3D pipeline", d.Words[16] = 0x60003F01);
    // The state of the unit
    NO("the picture without its switch", d.At(20).Offset = 0);
    NO("the unit between two places", d.At(21).Offset = DECODING::UNIT + 1);
    NO("the unit past the end", d.At(21).Offset = 192 * 4 - 8);
    NO("scratch memory", d.Words[U] = 0x81);
    NO("an address for scratch memory", d.Words[U] = 0; d.At(U + 2).Word = U);
    NO("threads that start others", d.Words[U + 1] |= 4);
    NO("another mode", d.Words[U + 1] ^= 3 << 3);
    NO("a unit without entries", d.Words[U + 1] &= ~(127u << 9));
    NO("more threads than there are", d.Words[U + 1] |= 63u << 25);
    NO("descriptors past the end", d.At(U + 2).Offset = 192 * 4 - 240);
    NO("descriptors in a buffer", d.At(U + 2).Buffer = 1);
    // The descriptors
    NO("no program", d.At(D + 60).Word = D + 61);
    NO("a program in the tables", d.At(D).Buffer = IGFX_EXEC_STATE);
    NO("samplers", d.Words[D + 2] = 32);
    YES("a binding table at the end", d.Words[D + 3] = 192 * 4 - 128);
    NO("a binding table past the end", d.Words[D + 3] = 192 * 4 - 96);
#undef YES
#undef NO
    // What was set up for a drawing is gone after a visit to the media pipeline, which uses the same buffer.
    static DRAWING g;
    g = DRAWING();
    const UINT32 Visit[] = { 0x02000000, 0x69040001, 0x02000000, 0x69040000, 0x7B001004, 3, 0, 1, 0, 0, 0x02000000 };
    memcpy(g.Words + 37, Visit, sizeof(Visit));
    g.Stream.Commands = 37 + RTL_NUMBER_OF(Visit);
    Check(g.Stream.StateWord >= g.Stream.Commands && !g.Passes() && g.Stream.BadWord == 41, "refuses a drawing with the state from before", g.Stream.BadWord);
}

// Does the driver put the parts of a stream for GDI where its addresses say?
static void GdiStream()
{
    static ULONG Dma[208 * 256];
    static D3DDDI_PATCHLOCATIONLIST Patches[64];
    IGFX_ALLOCATION Surfaces[2] = {};
    DXGK_ALLOCATIONLIST List[2] = {};
    for (int i = 0; i < 2; ++i)
    {
        Surfaces[i].Width = Surfaces[i].Height = 256;
        Surfaces[i].Pitch = 1024;
        Surfaces[i].BitsPerPixel = 32;
        Surfaces[i].Size = 256 * 1024;
        List[i].hDeviceSpecificAllocation = &Surfaces[i];
        List[i].SegmentId = 1;
        List[i].PhysicalAddress.LowPart = (i + 1) << 20;
    }
    RECT All = { 0, 0, 256, 256 }, Half = { 0, 0, 128, 128 };
    DXGK_RENDERKM_COMMAND Commands[2] = {};
    Commands[0].OpCode = DXGK_GDIOP_COLORFILL;
    Commands[0].CommandSize = Commands[1].CommandSize = sizeof(Commands[0]);
    Commands[0].Command.ColorFill.DstRect = All;
    Commands[0].Command.ColorFill.NumSubRects = 1;
    Commands[0].Command.ColorFill.pSubRects = &All;
    Commands[0].Command.ColorFill.Rop = DXGK_GDIROPCF_PATCOPY;
    Commands[1].OpCode = DXGK_GDIOP_STRETCHBLT;
    Commands[1].Command.StretchBlt.SrcRect = Half;
    Commands[1].Command.StretchBlt.DstRect = All;
    Commands[1].Command.StretchBlt.SrcAllocationIndex = 1;
    Commands[1].Command.StretchBlt.NumSubRects = 1;
    Commands[1].Command.StretchBlt.pSubRects = &All;

    DXGKARG_RENDER Args = {};
    Args.pCommand = Commands;
    Args.CommandLength = sizeof(Commands[0]);
    Args.pDmaBuffer = Dma;
    Args.DmaSize = sizeof(Dma);
    Args.DmaBufferSegmentId = IntelCommandSegment(&Dev);
    Args.DmaBufferPhysicalAddress.LowPart = 0x300000;
    Args.pAllocationList = List;
    Args.AllocationListSize = 2;
    Args.pPatchLocationListOut = Patches;
    Args.PatchLocationListOutSize = RTL_NUMBER_OF(Patches);
    INTEL_GDI_STREAM Stream;
    Check(NT_SUCCESS(Dev.Ops->RenderGdi(&Dev, &Args, &Stream)) && Stream.Words == 8 && Stream.Relocs == 1 && !Stream.Selfs && Stream.Ready && !Stream.Full, "a fill alone");
    Check(Dma[4] == Dev.VidMmApertureOffset + (1 << 20) && Dma[6] == GEN4_MI_BATCH_BUFFER_END, "its words", Dma[4]);

    memset(Dma, 0xCC, sizeof(Dma));
    Args.CommandLength = sizeof(Commands);
    Check(NT_SUCCESS(Dev.Ops->RenderGdi(&Dev, &Args, &Stream)) && Stream.Relocs == 3 && Stream.Selfs > 8 && Stream.Ready && !Stream.Full, "with a stretch");
    const ULONG Base = Dev.VidMmApertureOffset + 0x300000, Bytes = Stream.Words * 4;
    Check(Stream.SelfAddress == Base && Bytes < sizeof(Dma) && Dma[Stream.Words] == 0xCCCCCCCC, "size", Stream.Words);
    ULONG End = 0;
    while (End < 1024 && Dma[End] != GEN4_MI_BATCH_BUFFER_END) ++End;
    Check(End > 6 && End < 1024 && Stream.Words > 1024, "end of the commands", End);
    // Every listed word has an address behind the commands. The rest is none of ours.
    bool Inside = true;
    ULONG Bases = 0;
    for (ULONG i = Stream.Words - Stream.Selfs; i < Stream.Words; ++i)
    {
        const ULONG Word = Dma[i];
        if (Word >= Stream.Words - Stream.Selfs || (Word >= End && Word < 1024)) { Inside = false; break; }
        if (Dma[Word] < Base + 4096 || Dma[Word] >= Base + Bytes) Inside = false;
        if (Dma[Word] == Base + 4096 + 1) ++Bases;
    }
    Check(Inside && Bases == 1, "addresses in the stream", Bases);
    for (ULONG i = 0; i < Stream.Relocs; ++i)
    {
        const ULONG Word = Patches[i].PatchOffset / 4;
        Check(Word < Stream.Words && (!i || Word > 1024) && Dma[Word] == Dev.VidMmApertureOffset + ((Patches[i].AllocationIndex + 1) << 20) + Patches[i].AllocationOffset,
              "address of a surface", i, Word);
    }

    // A present on a turned screen writes to surface 0 and reads from surface 1.
    INTEL_GDI_PRESENT Present = {};
    Present.Src = 1;
    Present.From = Half;
    Present.To = All;
    Present.Turn = Present.RectTurn = 1;
    Present.Rects = &All;
    Present.Count = 1;
    Check(IntelHasStretch(&Dev) && IntelHasPresentStreams(&Dev), "the desktop can be turned");
    Check(NT_SUCCESS(Dev.Ops->RenderPresent(&Dev, &Args, &Present, &Stream)) && Stream.Relocs == 2 && Stream.Selfs > 8 && Stream.Ready && !Stream.Full, "a turned present");
    Check(Patches[0].AllocationIndex == 0 && Patches[1].AllocationIndex == 1, "its surfaces", Patches[0].AllocationIndex, Patches[1].AllocationIndex);
    Present.From.right = 257;
    Check(Dev.Ops->RenderPresent(&Dev, &Args, &Present, &Stream) == STATUS_ILLEGAL_INSTRUCTION, "refuses to read beside the surface");
    Present.From = Half;

    // The same with X tiles on both sides. The source starts at pixel 2 of the second tile and in its second row.
    const RECT InTiles = { 130, 9, 250, 100 };
    Surfaces[0].Tiled = Surfaces[1].Tiled = TRUE;
    Commands[1].Command.StretchBlt.SrcRect = Present.From = InTiles;
    for (int Presents = 0; Presents < 2; ++Presents)
    {
        memset(Dma, 0xCC, sizeof(Dma));
        Check(NT_SUCCESS(Presents ? Dev.Ops->RenderPresent(&Dev, &Args, &Present, &Stream) : Dev.Ops->RenderGdi(&Dev, &Args, &Stream)) && Stream.Ready, "with tiles", Presents);
        if (!Presents) Check(Dma[0] == 0x54300804 && Dma[1] == 0x03F00100, "a fill in tiles", Dma[0], Dma[1]);
        ULONG Tables = 0;
        for (ULONG i = 0; i < Stream.Relocs; ++i)
        {
            const ULONG Word = Patches[i].PatchOffset / 4;
            if (Word < 1024) continue;
            ++Tables;
            const bool Source = Patches[i].AllocationIndex == 1;
            Check(Patches[i].AllocationOffset == (Source ? 1024 * 8 + 4096 : 0), "address of a tile", Patches[i].AllocationOffset);
            Check(Dma[Word + 2] == (1023u << 3 | 2), "X tiles in the table", Dma[Word + 2]);
            Check(Dma[Word + 1] == (Source ? (1u + 91 - 1) << 19 | (2u + 120 - 1) << 6 : 255u << 19 | 255u << 6), "size of the table", Dma[Word + 1]);
        }
        Check(Tables == 2, "two tables", Tables);
    }
    Surfaces[1].Size -= 4096;
    Check(Dev.Ops->RenderPresent(&Dev, &Args, &Present, &Stream) == STATUS_ILLEGAL_INSTRUCTION, "refuses tiles that are not there");
    Surfaces[1].Size += 4096;
    Surfaces[0].Tiled = Surfaces[1].Tiled = FALSE;
    Commands[1].Command.StretchBlt.SrcRect = Present.From = Half;

    // Too small for the tables: nothing, and Windows has to come with a larger one.
    Args.DmaSize = 16384;
    Check(Dev.Ops->RenderGdi(&Dev, &Args, &Stream) == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER, "small buffer");
    Check(Dev.Ops->RenderPresent(&Dev, &Args, &Present, &Stream) == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER, "small buffer for a present");
    NoFaults();
}

// A picture of 4 by 2 macroblocks for the bitstream engine, with one slice. The same without the slice comes first.
struct BITSTREAM
{
    enum { FIRST = 192, PICTURE = FIRST, SCALING = FIRST + 6, SOURCE = FIRST + 32, BUFFERS = FIRST + 35, SLICE = FIRST + 109, END = FIRST + 117, WORDS = FIRST + 126, COMMANDS = 1, DATA = 2, INPUT = 3,
           VECTORS = 4 * 128 * 64 }; // Motion vectors of one picture: four rows of 128 macroblocks
    UINT32 Words[2048];
    IGFX_EXEC_RELOC Relocs[24];
    INTEL_EXEC_BUFFER Buffers[4]; // Rows and vectors, the commands, the data and edges, and the slices
    INTEL_STREAM Stream;
    UINT32 n;

    void Reloc(UINT32 Word, UINT32 Buffer, UINT32 Offset, UINT32 Flags)
    {
        const IGFX_EXEC_RELOC r = { Word, Buffer, Offset, Flags };
        Relocs[n++] = r;
    }
    IGFX_EXEC_RELOC& At(UINT32 Word)
    {
        for (UINT32 i = 0; i < n; ++i) if (Relocs[i].Word == Word) return Relocs[i];
        return Relocs[23];
    }
    // Copies the state of the picture and its end to the first part.
    void Repeat()
    {
        memcpy(Words, Words + FIRST, (SLICE - FIRST) * 4);
        memcpy(Words + SLICE - FIRST, Words + END, 36);
        Words[END - FIRST + 1] = 0x05000000;
        for (UINT32 i = 0; i < n / 2; ++i)
        {
            Relocs[i] = Relocs[n / 2 + i];
            Relocs[i].Word -= FIRST;
        }
    }
    BITSTREAM()
    {
        memset(this, 0, sizeof(*this));
        const UINT32 Picture[] = { 0x74000004, 8, 2 << 16 | 4, 0x5010, 48u << 24 | 1 << 10 | 1 << 8 | 1 << 7 | 1 << 2, 0x7101000A };
        memcpy(Words + PICTURE, Picture, sizeof(Picture));
        Words[SCALING] = 0x74010018;
        Words[SCALING + 1] = 0x3F;
        Words[SOURCE] = 0x74040001;
        Words[BUFFERS] = 0x74030048;
        const UINT32 Slice[] = { 0x74080006, 1000, 64, 2, 0, 26 << 16, 0, 0x87 };
        memcpy(Words + SLICE, Slice, sizeof(Slice));
        Words[END] = 0x74080006;
        Words[END + 6] = 8;
        Words[END + 8] = 0x02000000;
        Stream.Commands = WORDS;
        Stream.Bitstream = 1;
        Gen4LayoutStream(&Stream, FALSE);
        Buffers[0].Size = 4096 + 2 * VECTORS; Buffers[1].Size = 8 * 64 + 8; Buffers[2].Size = 8 * (2048 + 128); Buffers[3].Size = 1064;
        Buffers[0].Writable = Buffers[1].Writable = Buffers[2].Writable = true;
        Reloc(SOURCE + 1, INPUT, 0, 0);
        Reloc(BUFFERS + 1, 0, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 2, 0, 384, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 3, COMMANDS, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 4, DATA, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 5, DATA, 8 * 2048, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 6, 0, 4096, 0); // A reference
        Reloc(BUFFERS + 38, 0, 4096 + VECTORS, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 39, 0, 4096 + VECTORS, IGFX_EXEC_WRITE);
        memcpy(Relocs + n, Relocs, n * sizeof(Relocs[0]));
        n *= 2;
        Repeat();
    }
    bool Passes()
    {
        Stream.Words = Words;
        Stream.Relocs = Relocs;
        Stream.RelocCount = n;
        Stream.Buffers = Buffers;
        Stream.BufferCount = 4;
        return Gen4FinishStream(&Dev, &Stream) != FALSE;
    }
};

static void BitstreamStreams()
{
    Case += ", bitstream";
    static BITSTREAM b;
#define NO(What, ...) do { b = BITSTREAM(); __VA_ARGS__; Check(!b.Passes(), "refuses " What); } while (0)
#define YES(What, ...) do { b = BITSTREAM(); __VA_ARGS__; Check(b.Passes(), What, b.Stream.BadWord); } while (0)
    enum { P = BITSTREAM::PICTURE, B = BITSTREAM::BUFFERS, S = BITSTREAM::SLICE, E = BITSTREAM::END };
    YES("a picture", (void)0);
    Check(b.Words[BITSTREAM::WORDS] == 0x05000000, "end of the commands");
    // The state of the picture
    NO("a picture without its state", memset(b.Words + P, 0, 24));
    NO("the state of two pictures", memcpy(b.Words + BITSTREAM::SCALING, b.Words + P, 24); b.Words[P + 12] = 0x74010012);
    NO("a wrong number of macroblocks", b.Words[P + 1] = 9);
    NO("a picture without height", b.Words[P + 1] = 0; b.Words[P + 2] = 4);
    NO("a picture that is too wide", b.Words[P + 1] = 129; b.Words[P + 2] = 1 << 16 | 129);
    NO("another command for the macroblocks", b.Words[P + 5] = 0x18800180);
    NO("a longer command for the macroblocks", b.Words[P + 5] = 0x7101000B);
    NO("synchronized threads", b.Words[P + 4] |= 1 << 16);
    NO("4:2:2", b.Words[P + 4] ^= 3 << 10);
    NO("a field without a structure", b.Words[P + 4] |= 1);
    NO("a frame with the structure of a field", b.Words[P + 3] |= 1 << 8);
    YES("a frame with pairs of macroblocks", b.Words[P + 4] |= 2);
    NO("pairs in a field", b.Words[P + 4] |= 3; b.Words[P + 3] |= 1 << 8; b.Words[E + 6] = 4);
    NO("pairs in an odd number of rows", b.Words[P + 4] |= 2; b.Words[P + 1] = 4; b.Words[P + 2] = 1 << 16 | 4; b.Words[E + 6] = 4; b.Repeat());
    YES("an odd number of rows", b.Words[P + 1] = 4; b.Words[P + 2] = 1 << 16 | 4; b.Words[E + 6] = 4; b.Repeat());
    NO("vectors to a reference", b.Words[P + 3] ^= 0x10);
    YES("a field", b.Words[P + 4] |= 1; b.Words[P + 3] |= 3 << 8; b.Words[E + 6] = 4);
    NO("a field with the end of a frame", b.Words[P + 4] |= 1; b.Words[P + 3] |= 3 << 8);
    NO("a field with half of the data", b.Words[P + 4] |= 1; b.Words[P + 3] |= 3 << 8; b.Words[E + 6] = 4; b.At(B + 4).Offset = 4 * 2048);
    // Its buffers
    NO("commands without room for their end", b.Buffers[1].Size -= 1);
    NO("a larger picture than the buffers are for", b.Words[P + 1] = 12; b.Words[P + 2] = 3 << 16 | 4; b.Words[E + 6] = 12);
    NO("data past the end", b.At(B + 4).Offset = 1088);
    NO("edges past the end", b.At(B + 5).Offset += 64);
    NO("edges that nobody asked for", b.Words[P + 4] &= ~(1u << 8));
    NO("no buffer for the edges", b.At(B + 5).Word = B + 40);
    NO("a row past the end", b.At(B + 1).Offset = b.Buffers[0].Size - 320);
    NO("vectors past the end", b.At(B + 38).Offset += 64);
    NO("vectors of a reference past the end", b.At(B + 6).Offset += BITSTREAM::VECTORS + 64);
    NO("no vectors of its own", b.At(B + 38).Word = B + 37);
    NO("output without saying so", b.At(B + 3).Flags = 0);
    NO("output into what is only read", b.At(B + 3).Buffer = BITSTREAM::INPUT);
    NO("output between two lines", b.At(B + 2).Offset = 392);
    NO("a fixed address", b.Words[B + 7] = 0x1000);
    NO("an address among the order counts", b.At(B + 39).Word = B + 40);
    // The slices
    NO("a slice before its buffers", memmove(b.Words + B, b.Words + S, 32); memset(b.Words + B + 8, 0, 74 * 4); b.n = 10);
    NO("no slices to read", b.Words[S - 77] = 0; b.At(S - 76).Word = S - 75);
    NO("a slice past the end", b.Words[S + 1] = 1001);
    NO("a slice that starts past the end", b.Words[S + 2] = 1064);
    NO("a slice that starts far away", b.Words[S + 2] = 0xFFFFFF00);
    NO("a slice below the picture", b.Words[S + 6] = 2 << 24 | 8);
    NO("a slice at the wrong place", b.Words[S + 6] = 1 << 24 | 3);
    YES("a slice in the second row", b.Words[S + 6] = 1 << 24 | 1 << 16 | 5);
    NO("a slice of no kind", b.Words[S + 3] = 3);
    NO("too many references", b.Words[S + 4] = 33 << 16);
    NO("a picture without an end", memset(b.Words + E, 0, 32));
    NO("a slice after the end", memcpy(b.Words + E + 9, b.Words + S, 32); b.Stream.Commands = E + 17);
    NO("an end for another size", b.Words[E + 6] = 7);
    NO("a command that is cut off", b.Stream.Commands = E + 7);
    for (UINT32 Command : { 0x18800180u, 0x05000000u, 0x10400002u, 0x01000000u, 0x11000001u, 0x70000001u, 0x74050000u, 0x69040001u, 0xFFFFFFFFu })
        NO("other commands", b.Words[E + 8] = Command);
    NO("an address in place of a command", b.Words[E + 9] = b.Words[E + 10] = 0; b.Stream.Commands = E + 11; b.Reloc(E + 10, BITSTREAM::INPUT, 0, 0));
    YES("empty words at the end", b.Words[E + 9] = b.Words[E + 10] = 0; b.Stream.Commands = E + 11);
    // The part that runs after the engine has stopped
    enum { R = BITSTREAM::SLICE - BITSTREAM::FIRST, R_END = R + 9 };
    YES("both parts for a field", b.Words[P + 4] |= 1; b.Words[P + 3] |= 3 << 8; b.Words[E + 6] = 4; b.Repeat());
    NO("no first part", memset(b.Words, 0, 192 * 4); memmove(b.Relocs, b.Relocs + 9, 9 * sizeof(b.Relocs[0])); b.n = 9);
    NO("only the first part", b.Stream.Commands = 192; b.n = 9);
    NO("a first part that does not end", b.Words[R_END] = 0);
    NO("a first part that runs on", b.Words[191] = 0x02000000);
    NO("a jump out of the first part", b.Words[R_END] = 0x18800180);
    NO("a first part without its picture", b.Words[R] = 0; memset(b.Words + R, 0, 32));
    NO("a first part that starts late", b.Words[0] = 0x05000000);
    NO("slices in the first part", memcpy(b.Words + R, b.Words + S, 32); memcpy(b.Words + R + 8, b.Words + E, 36); b.Words[R + 17] = 0x05000000);
    NO("vectors past the end in the first part", b.At(B - 192 + 38).Offset += 64);
    NO("an address behind the first part", b.Reloc(150, BITSTREAM::INPUT, 0, 0); std::rotate(b.Relocs + 9, b.Relocs + 18, b.Relocs + 19));
#undef YES
#undef NO
    // Damage to a single word must not crash.
    for (int i = 0; i < 20000; ++i)
    {
        b = BITSTREAM();
        const UINT32 Value = rand() & 1 ? (UINT32)rand() << 17 ^ (UINT32)rand() << 8 ^ rand() : 1u << rand() % 32;
        if (rand() & 1) b.Words[rand() % BITSTREAM::WORDS] ^= Value;
        else ((UINT32*)b.Relocs)[rand() % (b.n * 4)] ^= Value;
        if (!b.Passes()) continue;
        bool Good = true;
        for (UINT32 r = 0; r < b.n; ++r) Good &= b.Relocs[r].Word < BITSTREAM::WORDS && b.Relocs[r].Buffer < 4 && b.Relocs[r].Offset < b.Buffers[b.Relocs[r].Buffer].Size;
        Check(Good, "addresses of a damaged stream");
    }
}

// A field of VC-1 with 4 by 2 macroblocks and two slices. The first part of the stream is empty.
struct VC1
{
    enum { PICTURE = 192, SOURCE = PICTURE + 8, BUFFERS = SOURCE + 3, SLICE = BUFFERS + 8, SECOND = SLICE + 7, WORDS = SECOND + 7,
           ROWS = 0, COMMANDS = 1, DATA = 2, INPUT = 3 };
    UINT32 Words[2048];
    IGFX_EXEC_RELOC Relocs[24];
    INTEL_EXEC_BUFFER Buffers[4]; // Rows and vectors, the commands, the data and edges, and the planes with the slices
    INTEL_STREAM Stream;
    UINT32 n;

    void Reloc(UINT32 Word, UINT32 Buffer, UINT32 Offset, UINT32 Flags)
    {
        const IGFX_EXEC_RELOC r = { Word, Buffer, Offset, Flags };
        Relocs[n++] = r;
    }
    IGFX_EXEC_RELOC& At(UINT32 Word)
    {
        for (UINT32 i = 0; i < n; ++i) if (Relocs[i].Word == Word) return Relocs[i];
        return Relocs[23];
    }
    void Drop(UINT32 Word)
    {
        const UINT32 i = (UINT32)(&At(Word) - Relocs);
        memmove(Relocs + i, Relocs + i + 1, (--n - i) * sizeof(Relocs[0]));
        Words[Word] = 0;
    }
    VC1()
    {
        memset(this, 0, sizeof(*this));
        Words[0] = 0x02000000;
        Words[1] = 0x05000000;
        const UINT32 Picture[] = { 0x75010006, 2 << 16 | 4, 1u << 29 | 3 << 16, 1 << 23, 0, 1 << 13 | 64, 0x71010000, 0, 0x75000001, 0, 0, 0x75030006 };
        memcpy(Words + PICTURE, Picture, sizeof(Picture));
        const UINT32 Slices[] = { 0x75080004, 400, 128, 5, 1 << 24, 0, 0x02000000, 0x75080004, 300, 700, 1 << 24 | 7, 2 << 24, 0, 0x02000000 };
        memcpy(Words + SLICE, Slices, sizeof(Slices));
        Stream.Commands = WORDS;
        Stream.Bitstream = 1;
        Gen4LayoutStream(&Stream, FALSE);
        Buffers[ROWS].Size = 256 + 2 * 64; Buffers[COMMANDS].Size = 8 * 64 + 8; Buffers[DATA].Size = 8 * (1536 + 8); Buffers[INPUT].Size = 1000;
        Buffers[ROWS].Writable = Buffers[COMMANDS].Writable = Buffers[DATA].Writable = true;
        Reloc(SOURCE + 1, INPUT, 0, 0);
        Reloc(BUFFERS + 1, INPUT, 0, 0);
        Reloc(BUFFERS + 2, ROWS, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 3, ROWS, 256, 0);
        Reloc(BUFFERS + 4, COMMANDS, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 5, DATA, 0, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 6, DATA, 8 * 1536, IGFX_EXEC_WRITE);
        Reloc(BUFFERS + 7, ROWS, 256 + 64, IGFX_EXEC_WRITE);
    }
    bool Passes()
    {
        Stream.Words = Words;
        Stream.Relocs = Relocs;
        Stream.RelocCount = n;
        Stream.Buffers = Buffers;
        Stream.BufferCount = 4;
        return Gen4FinishStream(&Dev, &Stream) != FALSE;
    }
};

static void Vc1Streams()
{
    Case += ", VC-1";
    static VC1 b;
#define NO(What, ...) do { b = VC1(); __VA_ARGS__; Check(!b.Passes(), "refuses " What); } while (0)
#define YES(What, ...) do { b = VC1(); __VA_ARGS__; Check(b.Passes(), What, b.Stream.BadWord); } while (0)
    enum { P = VC1::PICTURE, B = VC1::BUFFERS, S = VC1::SLICE, S2 = VC1::SECOND };
    YES("a VC-1 picture", (void)0);
    Check(b.Words[VC1::WORDS] == 0x05000000, "end of the commands");
    YES("one slice", b.Words[S + 4] = 2 << 24; memset(b.Words + S2, 0, 28));
    YES("a picture without vectors to read", b.Drop(B + 3));
    YES("a picture without planes", b.Words[P + 3] = 0; b.Drop(B + 1));
    // The state of the picture
    NO("a picture without its state", memset(b.Words + P, 0, 32));
    NO("the state of two pictures", b.Words[S] = 0x75010006; memcpy(b.Words + S, b.Words + P, 32); memset(b.Words + S + 8, 0, 24));
    NO("a picture without height", b.Words[P + 1] = 4);
    NO("a picture without width", b.Words[P + 1] = 2 << 16);
    NO("a picture that is too wide", b.Words[P + 1] = 1 << 16 | 129);
    NO("a picture that is too high", b.Words[P + 1] = 129 << 16 | 1);
    NO("a picture larger than its buffers", b.Words[P + 1] = 3 << 16 | 4);
    NO("another command for the macroblocks", b.Words[P + 6] = 0x18800000);
    NO("bits below the command for the macroblocks", b.Words[P + 6] |= 1);
    NO("another second word for the macroblocks", b.Words[P + 7] = 1);
    NO("a short state", b.Words[P] = 0x75010005);
    NO("planes that are too narrow", b.Words[P + 5] = 1);
    NO("an address in the state", b.Reloc(P + 2, VC1::INPUT, 0, 0); std::rotate(b.Relocs, b.Relocs + b.n - 1, b.Relocs + b.n));
    // The buffers
    NO("missing planes", b.Drop(B + 1));
    NO("planes past the end", b.At(B + 1).Offset = 896);
    NO("vectors to read past the end", b.At(B + 3).Offset = 384 - 64 + 64);
    NO("a row past the end", b.At(B + 2).Offset = 192);
    NO("commands past the end", b.Buffers[VC1::COMMANDS].Size -= 8);
    NO("data past the end", b.At(B + 5).Offset = 128);
    NO("edges past the end", b.At(B + 6).Offset += 64);
    NO("vectors past the end", b.Buffers[VC1::ROWS].Size -= 8);
    NO("an address between two lines", b.At(B + 7).Offset -= 8);
    for (UINT32 Word : { 2u, 4u, 5u, 6u, 7u })
    {
        NO("a missing buffer", b.Drop(B + Word));
        NO("output without the flag for it", b.At(B + Word).Flags = 0);
        NO("output into what is only read", b.At(B + Word).Buffer = VC1::INPUT; b.At(B + Word).Offset = 0; b.Buffers[VC1::INPUT].Size = 65536);
    }
    NO("a source in the middle of a page", b.At(VC1::SOURCE + 1).Offset = 64);
    NO("a missing source", b.Drop(VC1::SOURCE + 1));
    NO("a limit for the source", b.Words[VC1::SOURCE + 2] = 4096);
    // The slices
    NO("no slices", memset(b.Words + S, 0, 56));
    NO("a slice past the end", b.Words[S2 + 1] = 301);
    NO("a slice behind the end", b.Words[S2 + 2] = 1000);
    NO("a slice whose size overflows", b.Words[S2 + 1] = 0xFFFFFFF0);
    NO("an empty slice", b.Words[S + 1] = 0);
    NO("a slice that starts below the picture", b.Words[S2 + 3] = 2 << 24; b.Words[S2 + 4] = 3 << 24);
    NO("a slice that ends below the picture", b.Words[S2 + 4] = 3 << 24);
    NO("a slice that ends before it starts", b.Words[S + 4] = 0);
    NO("slices that overlap", b.Words[S2 + 3] = 7);
    NO("other bits of a slice", b.Words[S + 3] |= 8);
    NO("other bits at the end of a slice", b.Words[S + 4] |= 1);
    NO("a last word of a slice", b.Words[S + 5] = 1);
    NO("a slice that is cut off", b.Stream.Commands = S2 + 5);
    // Everything else
    NO("commands for H.264", b.Words[S2 + 6] = 0x74080006);
    for (UINT32 Command : { 0x18800180u, 0x05000000u, 0x10400002u, 0x75020000u, 0x75090004u, 0x69040001u, 0xFFFFFFFFu })
        NO("other commands", b.Words[S2 + 6] = Command);
    NO("a first part that does not end", b.Words[1] = 0);
    NO("a first part with a state", memcpy(b.Words + 1, b.Words + P, 32); b.Words[9] = 0x05000000);
#undef YES
#undef NO
    // Damage to a single word must not crash, and must leave all slices inside of their buffer.
    for (int i = 0; i < 20000; ++i)
    {
        b = VC1();
        const UINT32 Value = rand() & 1 ? (UINT32)rand() << 17 ^ (UINT32)rand() << 8 ^ rand() : 1u << rand() % 32;
        if (rand() & 1) b.Words[rand() % VC1::WORDS] ^= Value;
        else ((UINT32*)b.Relocs)[rand() % (b.n * 4)] ^= Value;
        if (!b.Passes()) continue;
        bool Good = true;
        for (UINT32 r = 0; r < b.n; ++r) Good &= b.Relocs[r].Word < VC1::WORDS && b.Relocs[r].Buffer < 4 && b.Relocs[r].Offset < b.Buffers[b.Relocs[r].Buffer].Size;
        for (UINT32 s : { (UINT32)S, (UINT32)S2 })
            Good &= b.Words[s] != 0x75080004 || (b.Words[s + 2] < 1000 && b.Words[s + 1] <= 1000 - b.Words[s + 2]);
        Check(Good, "a damaged VC-1 stream");
    }
}
// The two streams that draw what the bitstream engine has read
static void MacroblockStreams()
{
    Case += ", macroblocks";
    static DECODING d;
    const UINT32 Jump = 26;
    const auto Blocks = [&] // The threads for the macroblocks, with a jump at the end
    {
        d = DECODING();
        d.Drop(26, 14);
        d.Words[10] = 0; d.Words[11] = 0; // The data has a base of its own.
        IGFX_EXEC_RELOC Data = { 11, 1, 1, 0 };
        memmove(d.Relocs + 2, d.Relocs + 1, (d.n - 1) * sizeof(Data));
        d.Relocs[1] = Data;
        ++d.n;
        d.State(DECODING::UNIT)[1] = 7 << 3 | 23 << 9 | 15 << 16 | 21 << 25;
        d.Words[Jump] = 0x18800180;
        IGFX_EXEC_RELOC To = { Jump + 1, 1, 1024, 0 };
        UINT32 i = d.n++;
        for (; i && d.Relocs[i - 1].Word > To.Word; --i) d.Relocs[i] = d.Relocs[i - 1];
        d.Relocs[i] = To;
        d.Stream.Commands = Jump + 2;
        d.State(DECODING::DESCRIPTORS + 16 * 16)[3] = DECODING::TABLE; // Where the binding table was, which is empty here
        d.Reloc(d.Stream.StateWord + (DECODING::DESCRIPTORS + 16 * 16) / 4, 1, 1024 | 15);
    };
    const auto Threads = [&] // One thread that starts all others
    {
        d = DECODING();
        d.Drop(26, 12);
        d.Drop(20, 1);
        d.State(DECODING::UNIT)[0] = 0;
        d.State(DECODING::UNIT)[1] = 1 << 2 | 1 << 9;
        d.Words[26] = 0x71000004;
        d.Words[27] = 4;
    };
#define NO(Kind, What, ...) do { Kind(); __VA_ARGS__; Check(!d.Passes(), "refuses " What); } while (0)
    const UINT32 U = d.Stream.StateWord + DECODING::UNIT / 4;
    Blocks();
    Check(d.Passes(), "macroblocks", d.Stream.BadWord);
    const UINT32 Unit = d.Stream.StateWord + DECODING::UNIT / 4;
    (void)U;
    NO(Blocks, "commands after the jump", d.Stream.Commands = Jump + 3);
    NO(Blocks, "less than 17 programs", --d.n);
    NO(Blocks, "a jump into the tables", d.At(Jump + 1).Buffer = IGFX_EXEC_STATE);
    NO(Blocks, "a jump between two lines", d.At(Jump + 1).Offset = 1032);
    NO(Blocks, "a jump with privileges", d.Words[Jump] = 0x18800080);
    NO(Blocks, "a jump to a fixed address", d.At(Jump + 1).Word = Jump; d.Words[Jump + 1] = 0x1000);
    NO(Blocks, "a jump without units", d.Drop(19, 3));
    NO(Blocks, "a jump without fences", d.Drop(16, 3));
    NO(Blocks, "a jump without a base for the data", d.At(11).Word = 28; d.Words[11] = 1);
    NO(Blocks, "a base for the data in the middle of a page", d.At(11).Offset = 65);
    NO(Blocks, "a jump with the unit for MPEG-2", d.Words[Unit + 1] = 1 << 3 | 28 << 9 | 12 << 16);
    NO(Blocks, "a jump with threads that start others", d.Words[Unit + 1] |= 4);
    Blocks();
    d.Words[Unit + 1] |= 2;
    Check(d.Passes(), "threads with a number", d.Stream.BadWord);
    NO(Blocks, "threads with a number that never changes", d.Words[Unit + 1] |= 1);
    Blocks();
    d.Words[Unit + 1] = (d.Words[Unit + 1] & ~0x1FFu) | 11 << 3;
    Check(d.Passes(), "macroblocks of VC-1", d.Stream.BadWord);
    const auto Passes = [&] // Threads that change a whole picture, which are in the commands behind the jump
    {
        Blocks();
        d.Drop(20, 1);
        d.Words[Unit] = 0;
        d.Words[Unit + 1] &= ~0x1FFu;
    };
    Passes();
    Check(d.Passes(), "a pass over a picture", d.Stream.BadWord);
    NO(Passes, "a pass that does not end the stream", d.Stream.Commands = Jump + 3);
    NO(Passes, "a pass without units", d.Drop(19, 3));
    const auto Directed = [&] // With a thread that directs the others
    {
        Blocks();
        d.Words[Jump + 12] = d.Words[Jump];
        d.Words[Jump + 13] = 0;
        d.At(Jump + 1).Word = Jump + 13;
        const UINT32 Director[12] = { 0x7102000A, 0, 16 << 24 | 1 << 23, 0, 3 | 1 << 16, 8 };
        memcpy(d.Words + Jump, Director, sizeof(Director));
        d.Stream.Commands = Jump + 14;
    };
    Directed();
    Check(d.Passes(), "a thread that directs the others", d.Stream.BadWord);
    NO(Directed, "a director that does not exist", d.Words[Jump + 2] = 17 << 24);
    NO(Directed, "a director that waits for another one", d.Words[Jump + 2] |= 1 << 20);
    NO(Directed, "a director with data from an address", d.Words[Jump + 3] = 64);
    NO(Directed, "a director that is too long", d.Words[Jump] += 5);
    NO(Directed, "a director for MPEG-2", d.Words[Unit + 1] = 1 << 3 | 28 << 9 | 12 << 16);
    NO(Directed, "a director and no macroblocks", d.Drop(Jump + 12, 2); d.Stream.Commands = Jump + 12);
    Threads();
    Check(d.Passes(), "threads that start others", d.Stream.BadWord);
    NO(Threads, "scratch memory", d.Words[Unit] = 1);
    NO(Threads, "a program that does not exist", d.Words[27] = 16);
    NO(Threads, "data from an address", d.Words[28] = 64);
    NO(Threads, "another mode", d.Words[Unit + 1] |= 7 << 3);
    NO(Threads, "an end in the media pipeline", d.Words[39] = 0);
#undef NO
    static DRAWING g;
    g = DRAWING();
    g.Words[43] = 0x18800180;
    Check(!g.Passes(), "refuses a jump from a drawing");
}

// The ring of the bitstream engine, and how the main one waits for it
static void Decoder(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    Check(IntelHasBitstream(&Dev) == Is4(Chip), "who has the engine");
    if (!Is4(Chip))
    {
        Check(!Reg(0x403C) && !(Reg(0x20A0) >> 25 & 1), "nothing on for it");
        IntelHwCleanup(&Dev);
        return;
    }
    BitstreamStreams();
    Vc1Streams();
    MacroblockStreams();
    Start(Chip, VGA);
    volatile ULONG* Page = Dev.Decoder.Memory;
    const ULONG Place = 8 * 1024 * 1024 + 65536; // In the page table: its status, and then the ring
    Check(Reg(0x4080) == Place && Reg(0x4038) == Place + 4096 && Reg(0x403C) == 1 && !Reg(0x4030), "ring of the engine");
    Check((Table()[Place >> 12] & 1) && (Table()[(Place >> 12) + 1] & 1), "its pages");
    Check((Reg(0x20A0) >> 25 & 1) && !(Reg(0x20A8) >> 25 & 1), "its interrupt");
    static INTEL_BLT Stream, Work;
    memset(&Stream, 0, sizeof(Stream));
    Stream.Magic = INTEL_BLT_MAGIC;
    Stream.RenderOp = INTEL_RENDER_EXEC;
    Stream.ExecReady = 1;
    Work = Stream;
    Stream.Bitstream = 1;
    ULONG Rects, Interrupts, Events, Done;
    bool Flushed;
    const auto Ready = [&](ULONG Number, bool Claimed = true)
    {
        Page[0x40] = Number;
        Sim.Regs[0x20A4 / 4] = 1u << 25;
        Check(!!IntelHwHandleInterrupt(&Dev, &Events, &Done) == Claimed && !Events, "interrupt of the engine", Events);
        Sim.Regs[0x20A4 / 4] = 0;
    };
    ULONG Fence = 0, Number = Page[0x40];
    for (int i = 0; i < 700; ++i) // Several times around both rings
    {
        const ULONG Before = Reg(0x2030), Tail = Reg(0x4030);
        Stream.ExecAddress = 0x03000000 + i * 4096;
        Work.ExecAddress = 0x04000000 + i * 4096;
        IntelHwSubmitBlt(&Dev, ++Fence, &Work);
        const ULONG First = Reg(0x2030);
        Check(First == Dev.RingTail, "earlier work runs");
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, ++Fence, &Stream)), "stream for the engine");
        Check(Reg(0x2030) == First && Reg(0x4030) == ((Tail + 64) & 4095), "only the engine starts", Reg(0x4030), Tail);
        const volatile ULONG* w = Page + 1024 + Tail / 4;
        ++Number;
        Check(w[0] == 0x18800180 && w[1] == Stream.ExecAddress + 768 && w[2] == 0x02000000 && w[4] == 0x10800001 && w[5] == 0x100 && w[6] == Number && w[8] == 0x01000000 && !w[10] && !w[15], "commands of the engine");
        IntelHwSubmitBlt(&Dev, ++Fence, &Work);
        IntelHwSubmitBlt(&Dev, ++Fence, &Stream);
        IntelHwSubmitBlt(&Dev, ++Fence, &Work);
        Check(Reg(0x2030) == First, "later work waits");
        Check(RunRing(Before, &Rects, &Interrupts, &Flushed) == Fence - 4 && Batch == Work.ExecAddress, "what came before");
        Ready(Number - 1);
        Check(Reg(0x2030) == First, "an old number changes nothing");
        Ready(Number);
        const ULONG Second = Reg(0x2030);
        Check(Second != First && Second != Dev.RingTail, "goes on up to the next one");
        Check(RunRing(First, &Rects, &Interrupts, &Flushed) == Fence - 2 && Interrupts == 2, "two fences");
        Ready(++Number);
        Check(Reg(0x2030) == Dev.RingTail && RunRing(Second, &Rects, &Interrupts, &Flushed) == Fence && Interrupts == 2, "all of it");
        Check(!Dev.Decoder.Count, "nothing left");
    }
    // More than the engine takes at once
    for (ULONG i = 0; i < INTEL_DECODER_STREAMS; ++i) Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, ++Fence, &Stream)), "a long queue", i);
    const ULONG Tail = Reg(0x4030);
    Check(!NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence + 1, &Stream)) && Reg(0x4030) == Tail, "a full queue");
    Dev.SubmissionStopped = FALSE; // Only a reset does this otherwise.
    Ready(Number += INTEL_DECODER_STREAMS);
    Check(Reg(0x2030) == Dev.RingTail && !Dev.Decoder.Count, "all at once");

    // Damaged data stops the engine. The timer notices that, and the 3D engine keeps running.
    const auto Tick = [&]
    {
        PKDPC Dpc = Sim.Timer;
        Sim.Timer = NULL;
        if (Dpc) Dpc->DeferredRoutine(Dpc, Dpc->DeferredContext, NULL, NULL);
        return Dpc != NULL;
    };
    while (Tick()) {}
    Check(!Dev.Decoder.Watched && !Sim.Timer, "nobody looks at an empty queue");
    for (int Ahead = 0; Ahead < 40; ++Ahead) // From every place in the ring
    {
        for (int i = 0; i < Ahead; ++i)
        {
            IntelHwSubmitBlt(&Dev, ++Fence, &Stream);
            Ready(++Number);
        }
        while (Tick()) {}
        Sim.Resets.clear();
        for (ULONG i = 0; i < 3; ++i)
        {
            Stream.ExecAddress = 0x05000000 + i * 4096;
            IntelHwSubmitBlt(&Dev, ++Fence, &Stream);
            IntelHwSubmitBlt(&Dev, ++Fence, &Work);
        }
        const ULONG Held = Reg(0x2030);
        Check(Sim.Timer != NULL, "the timer runs");
        // Neither while the 3D engine is busy nor while this one moves
        Sim.Busy = true;
        Sim.Regs[0x2034 / 4] = Held ^ 64;
        for (int i = 0; i < 20; ++i) Tick();
        Sim.Busy = false;
        for (int i = 0; i < 20; ++i) Sim.Regs[0x4074 / 4] += 4, Tick();
        Check(Sim.Resets.empty() && Reg(0x4030) != 192, "patience");
        for (int i = 0; i < 4; ++i) Tick();
        Check(Sim.Resets.size() == 2 && Sim.Resets[0] == 3 && Sim.Resets[1] == 0xFF && !(Reg(0x620C) >> 4 & 1), "resets only this engine", (ULONG)Sim.Resets.size());
        Check(Reg(0x403C) == 1 && !Reg(0x4034) && Reg(0x4030) == 192 && Reg(0x4038) == Place + 4096 && Reg(0x4080) == Place, "it runs again", Reg(0x4030));
        Check(Reg(0x2030) == Held && (Reg(0x203C) & 1) && (Reg(0x20A8) >> 25 & 1) == 0 && Dev.Resets == 0, "the 3D engine does not notice");
        for (ULONG i = 0; i < 3; ++i)
        {
            const volatile ULONG* w = Page + 1024 + i * 16;
            Check(w[0] == 0x18800180 && w[1] == 0x05000000 + i * 4096 + (i ? 768 : 0) && w[6] == Number + 1 + i, "without slices, and then the others", (double)w[1], (double)i);
        }
        if (Ahead == 39) break;
        Ready(++Number);
        Check(Reg(0x2030) != Held, "the picture is drawn");
        Ready(Number += 2);
        Check(Reg(0x2030) == Dev.RingTail, "and the others");
        Sim.Regs[0x2034 / 4] = Reg(0x2030);
        while (Tick()) {}
    }
    // If that did not help either, Windows has to reset everything.
    Sim.Resets.clear();
    for (int i = 0; i < 20; ++i) Tick();
    Check(Sim.Resets.empty(), "only once for a picture");
    Ready(Number += 3);
    while (Tick()) {}
    Sim.Regs[0x2034 / 4] = Reg(0x2030);

    // A hang. The engine starts again, and nothing waits for what was lost.
    IntelHwSubmitBlt(&Dev, ++Fence, &Stream);
    IntelHwSubmitBlt(&Dev, ++Fence, &Work);
    Check(Reg(0x2030) != Dev.RingTail, "waits for a picture that never comes");
    INTEL_GPU_STATE* State = (INTEL_GPU_STATE*)calloc(1, sizeof(INTEL_GPU_STATE));
    Dev.Ops->ReadState(&Dev, State);
    Check(State->DecoderWaits == 1 && State->DecoderTail == Reg(0x4030), "the report names the engine", State->DecoderWaits);
    free(State);
    Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)), "reset");
    Check(Reg(0x403C) == 1 && !Reg(0x4030) && !Dev.Decoder.Count && Reg(0x2030) == Dev.RingTail && Dev.HwsCpuBase[GEN3_HWS_FENCE_INDEX] == Fence, "both rings are empty");
    Check(NT_SUCCESS(Dev.Ops->Restart(&Dev)), "restart");
    Number = Page[0x40];
    IntelHwSubmitBlt(&Dev, ++Fence, &Stream);
    Check(Reg(0x2030) != Dev.RingTail, "a new number");
    Ready(++Number);
    Check(Reg(0x2030) == Dev.RingTail, "works again");
    // Sleep
    IntelHwSetPower(&Dev, FALSE, FALSE);
    Check(!Reg(0x403C) && !Sim.Timer, "off in sleep");
    memset(Sim.Regs, 0, sizeof(Sim.Regs));
    IntelHwSetPower(&Dev, TRUE, FALSE);
    Check(Reg(0x4080) == Place && Reg(0x4038) == Place + 4096 && Reg(0x403C) == 1 && (Table()[Place >> 12] & 1), "back after sleep");
    NoFaults();
    const ULONG Entry = Table()[Place >> 12], Scratch = Dev.ScratchPagePte;
    IntelHwCleanup(&Dev);
    Check(!Reg(0x403C) && !Dev.Decoder.Memory && Entry != Scratch && Table()[Place >> 12] == Scratch, "off at the end", Table()[Place >> 12], Scratch);

    // A flip and a picture at the same time. What was submitted before both of them must run.
    if (!Start(Chip, DVI)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
    Check(Set(0, INTEL_PORT_DVI, m), "mode");
    const ULONG a = Dev.VidMmApertureOffset + 0x400000, b = a + 0x301000;
    Show(0, a, m.Pitch);
    IntelHwEnableVSync(&Dev, TRUE);
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    static INTEL_BLT Draw;
    memset(&Draw, 0, sizeof(Draw));
    Draw.Magic = INTEL_BLT_MAGIC;
    Draw.Count = 1;
    Draw.Dst.Offset = a - Dev.VidMmApertureOffset;
    Draw.Dst.Pitch = m.Pitch;
    Draw.Dst.Width = 1024;
    Draw.Dst.Height = 768;
    Draw.Dst.Size = m.Pitch * 768;
    Draw.Rects[0].Right = Draw.Rects[0].Bottom = 10;
    Number = Dev.Decoder.Memory[0x40];
    Page = Dev.Decoder.Memory;
    for (int Order = 0; Order < 2; ++Order)
    {
        // The work after the picture is for a surface that is still visible.
        IntelHwSubmitBlt(&Dev, 1, &Stream);
        const ULONG Held = Reg(0x2030);
        Draw.Dst.Offset = (Order ? b : a) - Dev.VidMmApertureOffset;
        IntelHwSetPrimarySurface(&Dev, 0, Order ? a : b, m.Pitch, TRUE);
        const ULONG Drawing = Dev.RingTail;
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 2, &Draw)) && Reg(0x2030) == Held && Dev.Pipes[0].Flip.Held, "waits for both");
        if (Order == 0)
        {
            Ready(++Number);
            Check(Reg(0x2030) == Drawing && Drawing != Held, "the fence of the picture does not wait for the screen");
            Interrupt(0, INTEL_HW_EVENT_VSYNC);
        }
        else
        {
            Interrupt(0, INTEL_HW_EVENT_VSYNC);
            Check(Reg(0x2030) == Held, "the screen alone is not enough");
            Ready(++Number);
        }
        Check(Reg(0x2030) == Dev.RingTail && !Dev.Pipes[0].Flip.Held, "goes on after both");
    }
    NoFaults();
    IntelHwCleanup(&Dev);
}

static void Streams(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    ULONG Rects, Interrupts;
    bool Flushed;
    static INTEL_BLT Blt;
    for (ULONG Fence = 1; Fence < 1000; ++Fence) // Several times around the ring
    {
        memset(&Blt, 0, sizeof(Blt));
        Blt.Magic = INTEL_BLT_MAGIC;
        Blt.RenderOp = INTEL_RENDER_EXEC;
        Blt.ExecReady = 1;
        Blt.ExecAddress = 0x02345000 + Fence * 4096;
        const ULONG Before = Reg(0x2030);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence, &Blt)), "stream submitted", Fence);
        Check(RunRing(Before, &Rects, &Interrupts, &Flushed) == Fence && Interrupts == 1, "fence after a stream", Fence);
        Check(Batch == Blt.ExecAddress && !Rects, "address of the stream", Batch);
    }
    GdiStream();
    MediaStreams(Is4(Chip));

#define REFUSED(What, ...) do { static DRAWING d; d = DRAWING(); __VA_ARGS__; Check(!d.Passes(), "refuses " What); } while (0)
#define ACCEPTED(What, ...) do { static DRAWING d; d = DRAWING(); __VA_ARGS__; Check(d.Passes(), What, d.Stream.BadWord); } while (0)
    ACCEPTED("a complete drawing");
    // The color keys of textures, as the entry of the chip's table with the lowest and the highest color
    ACCEPTED("a color key", d.Words[43] = 0x79040002; d.Words[44] = 1u << 30; d.Words[45] = d.Words[46] = 0xF800; d.Stream.Commands = 47);
    REFUSED("a color key that is cut off", d.Words[43] = 0x79040002; d.Stream.Commands = 46);
    REFUSED("a color key of the wrong length", d.Words[43] = 0x79040003; d.Stream.Commands = 48);
    {
        static DRAWING d;
        d = DRAWING();
        const UINT32 End = d.Stream.Commands;
        for (UINT32 i = End; i < d.Stream.StateWord; ++i) d.Words[i] = 0x12345678;
        Check(d.Passes() && d.Stream.StateWord == 1024 && d.Words[End] == 0x05000000, "end of the commands", d.Words[End]);
        bool Clean = true;
        for (UINT32 i = End + 1; i < d.Stream.StateWord; ++i) Clean &= !d.Words[i];
        Check(Clean, "nothing of the kernel between commands and tables");
    }
    const UINT32 S = 1024;
    // What a drawing needs, one after another
    REFUSED("a drawing without tables", d.Words[1] = d.Words[2] = d.Words[4] = 0; d.At(3).Word = 0);
    REFUSED("a drawing without units", for (UINT32 i = 7; i < 14; ++i) d.Words[i] = 0; memmove(d.Relocs + 1, d.Relocs + 5, 5 * sizeof(d.Relocs[0])); d.n -= 4);
    REFUSED("a drawing without binding tables", for (UINT32 i = 14; i < 20; ++i) d.Words[i] = 0);
    REFUSED("a drawing without fences", for (UINT32 i = 20; i < 23; ++i) d.Words[i] = 0);
    REFUSED("a drawing without constants", d.Words[23] = 0);
    REFUSED("a drawing without elements", for (UINT32 i = 30; i < 33; ++i) d.Words[i] = 0);
    REFUSED("a drawing without a rectangle", for (UINT32 i = 33; i < 37; ++i) d.Words[i] = 0);
    // Addresses
    REFUSED("an address without a relocation", d.Words[27] = 0x1000; d.At(27).Word = 26);
    REFUSED("a number where the address goes", d.Words[27] = 0x1000);
    REFUSED("a relocation in a word that is none", d.At(27).Word = 28);
    REFUSED("tables somewhere else", d.At(3).Buffer = 1);
    REFUSED("tables from the middle", d.At(3).Offset = 65);
    REFUSED("another base for the surfaces", d.Words[2] = 0x1001);
    REFUSED("another base for the indirect objects", d.Words[4] = 0x1001);
    REFUSED("a unit past the end", d.Stream.StateWords = 90; d.At(13).Offset = 352);
    REFUSED("an offset past the end of the tables", d.At(13).Offset = 96 * 4);
    REFUSED("a unit in a buffer", d.At(11).Buffer = 1);
    REFUSED("setup without a program", d.At(S + 16).Word = S + 17);
    REFUSED("a program at a fixed address", d.State(128)[0] = 0x1000; d.At(S + 32).Word = S + 33);
    REFUSED("a buffer that does not exist", d.At(27).Buffer = 2);
    REFUSED("an address past the end of a buffer", d.At(27).Offset = 4096);
    REFUSED("a write to what is only read", d.At(27).Flags = IGFX_EXEC_WRITE);
    REFUSED("a write to the tables", d.At(13).Flags = IGFX_EXEC_WRITE);
    REFUSED("unknown flags", d.At(27).Flags = 2);
    REFUSED("relocations out of order", d.At(8).Word = 14);
    REFUSED("a relocation between commands and tables", d.At(S + 16).Word = S - 1);
    REFUSED("a relocation after the tables", d.At(S + 73).Word = S + 96);
    REFUSED("a binding table past the end", d.Words[19] = 96 * 4);
    REFUSED("a binding table between two places", d.Words[19] = 260);
    // The buffer of the pipeline
    REFUSED("fences that go backwards", d.Words[21] = 8 | 4 << 10 | 8 << 20);
    REFUSED("no room for vertices", d.Words[21] = 8 << 10 | 8 << 20);
    REFUSED("fences across a line of the cache", memmove(d.Words + 30, d.Words + 20, 3 * 4); d.Words[20] = d.Words[21] = d.Words[22] = 0);
    // Lengths and commands
    REFUSED("a drawing that is cut off", d.Stream.Commands = 41);
    REFUSED("the wrong length", d.Words[37] = 0x7B001003);
    REFUSED("an indirect drawing", d.Words[37] |= 0x200);
    REFUSED("the media pipeline", d.Words[0] |= 1);
    REFUSED("the command of the other chips", d.Words[0] ^= 0x08000000);
    REFUSED("a handler for exceptions", d.Words[30] = 0x61020000; d.Words[31] = 0x1000; d.Words[32] = 0);
    static const UINT32 Bad[] = { 0x05000000, 0x18800100, 0x0A000000, 0x11000001, 0x10400002, 0x01000000, 0x03000000, 0x02000040, 0x54400004,
        0x44000000, 0x70000000, 0x71000000, 0x7C000000, 0x79020000, 0x20000000, 0xE0000000, 0xFFFFFFFF, 0x7A004002, 0x7A000002 | 1 << 16 };
    for (UINT32 Command : Bad) REFUSED("other commands", d.Words[43] = Command);

    // Copies and writes, which need no pipeline
    static DRAWING d;
    static const struct { UINT32 Words[8], Count; UINT32 Buffer, Offset, Flags, SrcBuffer, SrcOffset; bool Ok; const char* Name; } Copies[] =
    {
        { { 0x54300004, 0x03F00400, 0, 0x00400100, 0, 0xFF }, 6, 0, 0, 1, 0, 0, true, "fills a buffer exactly" },
        { { 0x54300004, 0x03F00400, 0, 0x00410100, 0, 0xFF }, 6, 0, 0, 1, 0, 0, false, "fills a line too many" },
        { { 0x54300004, 0x03F00400, 0, 0x00400100, 0, 0xFF }, 6, 0, 4, 1, 0, 0, false, "fills from too far in" },
        { { 0x54300004, 0x03F00400, 0, 0x00400100, 0, 0xFF }, 6, 0, 0, 0, 0, 0, false, "fills without saying so" },
        { { 0x54300004, 0x03F00400, 0, 0x00400101, 0, 0xFF }, 6, 0, 0, 1, 0, 0, false, "fills more than the pitch" },
        { { 0x54300004, 0x03F08400, 0, 0x00400100, 0, 0xFF }, 6, 0, 0, 1, 0, 0, false, "fills backwards" },
        { { 0x54F00006, 0x03CC0400, 0, 0x00040100, 0, 0, 0x400, 0 }, 8, 0, 0, 1, 1, 0, true, "copies all of the source" },
        { { 0x54F00006, 0x03CC0400, 0, 0x00050100, 0, 0, 0x400, 0 }, 8, 0, 0, 1, 1, 0, false, "copies more than the source has" },
        { { 0x54F00006, 0x03CC0400, 0, 0x00040100, 0, 0x00010000, 0x400, 0 }, 8, 0, 0, 1, 1, 0, false, "copies from a line further down" },
        { { 0x7A004002, 0, 0, 0 }, 4, 0, 8, 1, 0, 0, true, "a write to a buffer" },
        { { 0x7A004002, 0, 0, 0 }, 4, 1, 8, 0, 0, 0, false, "a write to what is only read" },
        { { 0x7A00C002, 0, 0, 0 }, 4, 0, 8, 1, 0, 0, true, "the time to a buffer" },
        { { 0x7A00C002, 0, 0, 0 }, 4, 1, 8, 0, 0, 0, false, "the time to what is only read" },
    };
    for (const auto& c : Copies)
    {
        d = DRAWING();
        memset(d.Words, 0, sizeof(d.Words));
        memcpy(d.Words, c.Words, c.Count * 4);
        d.Stream.Commands = c.Count;
        d.Stream.StateWords = 0;
        Gen4LayoutStream(&d.Stream, FALSE);
        d.n = 0;
        d.Reloc(c.Count == 4 ? 1 : 4, c.Buffer, c.Offset, c.Flags);
        if (c.Count == 8) d.Reloc(7, c.SrcBuffer, c.SrcOffset);
        Check(d.Passes() == c.Ok, c.Name);
    }

    // Any damage to a single word: it must not crash, and what still passes has all its addresses in place
    srand(Chip);
    for (int i = 0; i < 20000; ++i)
    {
        d = DRAWING();
        const int What = rand() % 3;
        const UINT32 Value = rand() & 1 ? (UINT32)rand() << 17 ^ (UINT32)rand() << 8 ^ rand() : 1u << rand() % 32;
        if (What == 0) d.Words[rand() % d.Stream.Commands] ^= Value;
        else if (What == 1) d.State(0)[rand() % 96] ^= Value;
        else ((UINT32*)d.Relocs)[rand() % (d.n * 4)] ^= Value;
        if (!d.Passes()) continue;
        bool Good = true;
        for (UINT32 r = 0; r < d.n; ++r)
            Good &= d.Relocs[r].Word < d.Stream.WordCount && !d.Words[d.Relocs[r].Word] &&
                (d.Relocs[r].Buffer == IGFX_EXEC_STATE ? d.Relocs[r].Offset < 96 * 4 : d.Relocs[r].Buffer < 2 && d.Relocs[r].Offset < d.Buffers[d.Relocs[r].Buffer].Size);
        Check(Good, "addresses of a damaged stream");
    }
    NoFaults();
    IntelHwCleanup(&Dev);
}

// How the memory is built up decides how tiles look to a processor.
static void Swizzle(USHORT Chip)
{
    static const struct { ULONG Dcc, Dcc2, X, Y; } Laptops[] =
    {
        { 0x000, 1 << 20, 0, 0 }, { 0x001, 1 << 20, 0, 0 }, { 0x402, 1 << 20, IGFX_SWIZZLE_9_10, IGFX_SWIZZLE_9 },
        { 0x002, 1 << 20, IGFX_SWIZZLE_9_10_11, IGFX_SWIZZLE_9_11 }, { 0x202, 1 << 20, IGFX_SWIZZLE_UNKNOWN, IGFX_SWIZZLE_UNKNOWN },
        { 0xFFFFFFFF, 1 << 20, IGFX_SWIZZLE_UNKNOWN, IGFX_SWIZZLE_UNKNOWN }
    };
    for (int i = 0; i < (Mobile(Chip) ? 6 : 2); ++i)
    {
        SimReset(Chip);
        Sim.Vga = Analog;
        ULONG X, Y;
        if (Mobile(Chip))
        {
            Sim.Regs[0x10200 / 4] = Laptops[i].Dcc;
            Sim.Regs[0x10204 / 4] = Laptops[i].Dcc2;
            X = Laptops[i].X; Y = Laptops[i].Y;
        }
        else
        {
            Sim.Regs[0x10204 / 4] = 0x00400010;
            Sim.Regs[0x10604 / 4] = i ? 0x00200010 : 0x00400020;
            X = i ? IGFX_SWIZZLE_NONE : IGFX_SWIZZLE_9_10;
            Y = i ? IGFX_SWIZZLE_NONE : IGFX_SWIZZLE_9;
        }
        Check(NT_SUCCESS(SimStart(&Dev)) && Dev.Swizzle == (X | Y << 4), "bit 6 of tiles", Dev.Swizzle, X | Y << 4);
        Check(IntelHasTiledWindows(&Dev) == (X != IGFX_SWIZZLE_UNKNOWN), "tiles for windows unless they depend on the physical address", X);
        IntelHwCleanup(&Dev);
    }
}

// The driver finds a place for the flush page if the BIOS has not.
static void FlushPage(USHORT Chip)
{
    const ULONG Lpc = 31, Engine = 3, Bridge = 30 | 1 << 5;
    for (int i = 0; i < 6; ++i)
    {
        SimReset(Chip);
        Sim.Vga = Analog;
        auto Put = [](ULONG Slot, ULONG Offset, ULONG Value) { Sim.Config[Slot << 8 | Offset] = Value; };
        // As in an OptiPlex 780
        Put(0, 0, 0x2E108086); Put(0, 0x40, 0xFEDA5001); Put(0, 0x48, 0xFEDA0001); Put(0, 0x68, 0xFEDA4001);
        Put(Engine, 0, 0x2E148086); Put(Engine, 0x10, 0xFEDA6004);
        Put(Lpc, 0, 0x3A148086); Put(Lpc, 0xF0, 0xFED1C001);
        ULONG Page = 0xFEDA7000;
        if (i == 1) { Sim.Answers = 0xFEDA7000; Page = 0xFEDA8000; }      // Something without a BAR
        if (i == 2) { Put(0, 0x40, 0); Page = 0; }                        // No window to go by
        if (i == 3) { Put(0, 0x40, 0xFED19001); Put(0, 0x48, 0xFED14001); Put(0, 0x68, 0xFED18001); Page = 0xFED1A000; }
        if (i == 4) { Put(Bridge, 0, 0x244E8086); Put(Bridge, 0xC, 0x00010000); Put(Bridge, 0x18, 0xFEDA7000); } // Not a BAR
        if (i == 5) { Put(0, 0x70, 0xFED13001); Page = 0xFED13000; }      // The BIOS did it
        const bool Four = IntelHwLookupChip(Chip)->NeedsGfxHws;
        if (Four && i != 5) Page = 0; // It has no such register, so it is not looked for.
        Check(NT_SUCCESS(SimStart(&Dev)), "start without a flush page");
        Check((Dev.ChipsetFlushPage != NULL) == (Page != 0) && Sim.Config[0x70] == (Page ? Page | 1 : 0) && !Sim.Config[0x74],
              "flush page", i, Sim.Config[0x70]);
        for (ULONG Address : Sim.Probed)
            Check(Address >> 16 != 0xFEDA && Address >> 16 != 0xFED1 || !Four && Address >= (Address >> 16 == 0xFEDA ? 0xFEDA7000 : 0xFED1A000), "probe of a page that belongs to somebody", i, Address);
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    SimReset(Chip);
}

// Memory above 4 GB is out of reach for the 965 family, which then has no 3D.
static void Memory(USHORT Chip)
{
    const bool Four = IntelHwLookupChip(Chip)->NeedsGfxHws;
    for (ULONGLONG End : { 0ull, 0x100001000ull, 0x11C000000ull, 0x240000000ull })
    {
        SimReset(Chip);
        Sim.Vga = Analog;
        Sim.MemoryEnd = End;
        Check(NT_SUCCESS(SimStart(&Dev)), "start with much memory");
        const bool Wanted = Four || !End;
        Check(IntelHasStateStreams(&Dev) == Wanted, "3D with memory above 4 GB");
        Check(IntelMaxRelocs(&Dev) == (Wanted ? IGFX_EXEC_STATE_MAX_RELOCS : IGFX_EXEC_MAX_RELOCS), "its limits");
        IntelHwCleanup(&Dev);
        NoFaults();
    }
    SimReset(Chip);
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

    // On a turned desktop, Windows counts from the corner that the user sees at the top left. The image is wider than
    // high, and its first pixel differs from the others, so that a wrong turn shows. It must also survive the turn
    // without a new image from Windows.
    Shape.Height = 16;
    Image[0] = 0x80112233;
    Check(NT_SUCCESS(IntelHwSetPointerShape(&Dev, 0, &Shape)), "wide pointer");
    static const struct { ULONG X, Y, Row, Column, Width, Height; } Turned[4] = {
        { 100, 200, 0, 0, 32, 16 }, { 200, 768 - 100 - 32, 31, 0, 16, 32 },
        { 1024 - 100 - 32, 768 - 200 - 16, 15, 31, 32, 16 }, { 1024 - 200 - 16, 100, 0, 15, 16, 32 } };
    for (ULONG n = 1; n <= 4; ++n)
    {
        const ULONG Turn = n & 3; // Back to the start at the end
        const auto& t = Turned[Turn];
        IntelHwTurnPointer(&Dev, 0, Turn);
        IntelHwSetPointerPosition(&Dev, 0, 100, 200, TRUE);
        Check(Reg(Pipes[0].CurPos) == (t.Y << 16 | t.X), "place on a turned screen", Turn, Reg(Pipes[0].CurPos));
        const ULONG* Pixels = Dev.Pipes[0].CursorCpuBase + (Reg(Pipes[0].CurBase) - Dev.Pipes[0].CursorHwAddress) / 4;
        ULONG Filled = 0;
        for (ULONG k = 0; k < 64 * 64; ++k) Filled += Pixels[k] != 0;
        Check(Pixels[t.Row * 64 + t.Column] == 0x80112233 && Filled == 32 * 16 && Pixels[(t.Height - 1) * 64 + t.Width - 1], "turned image", Turn, Filled);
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
        ULONG* Gtt = Table();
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
        Check((Reg(0x203C) & 1) && Reg(0x2080) == (Is4(Chip) ? StatusPage : 0x01000000) && Reg(0x209C) == 0x00400040 && Reg(0x20A0), "ring is back");
        CheckClockGating();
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
        Check(Sim.Resets.size() == (Is4(Chip) ? 3u : 2u) && Sim.Resets[0] == 1 && Sim.Resets[1] == 3 && Sim.Resets.back() == (Is4(Chip) ? 0xFF : 3), "render and then media");
        Check(!(Reg(0x620C) & 0x10), "the clock of the video unit may stop again");
        Check(Dev.HwsCpuBase[GEN3_HWS_FENCE_INDEX] == 42 && (Reg(0x203C) & 1) && Reg(0x2030) == Dev.RingTail, "work counts as done");
        Check(NT_SUCCESS(Dev.Ops->Restart(&Dev)), "restart");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, Port, m);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 43, NULL)), "work again");
        NoFaults();
        IntelHwCleanup(&Dev);
    }
}

// Memory that sleeps between the lines of the picture
static void SelfRefresh(USHORT Chip)
{
    if (!Start(Chip, Is4(Chip) ? VGA | OWN_B : VGA | DVI)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1920, 1080)), Small = With(*IntelHwFindStandardTiming(640, 480), 16);
    const ULONG At = Dev.VidMmApertureOffset;
    IntelHwFindMonitors(&Dev, Now);
    if (Mobile(Chip) || Is4(Chip)) // As if the BIOS had turned it on
    {
        Sim.Regs[0x20E0 / 4] = 0x8000;
        Sim.Sleeps = true;
    }
    Check(Set(0, INTEL_PORT_DVI, m) && !Sim.Sleeps, "off after the first mode");
    Dev.Saving.Features = 3;
    IntelHwSavePower(&Dev, FALSE);
    Check(!Sim.Sleeps, "not before there is a picture");
    Show(0, At, m.Pitch);
    const ULONG Wait = IntelHwSavePower(&Dev, FALSE);
    if (!Is4(Chip))
    {
        Check(!Wait && !Sim.Sleeps && !IntelHwSavingNow(&Dev), "this chip does not do it");
        NoFaults();
        IntelHwCleanup(&Dev);
        return;
    }
    const auto On = [&] { IntelHwSavePower(&Dev, FALSE); return Sim.Sleeps && IntelHwSavingNow(&Dev) == 1; };
    Check(Wait && On(), "on");
    // 12 microseconds of the picture, and the lines that pass meanwhile for the pointer
    Check((Reg(0x70034) >> 23) * 64 >= 148.5 * 4 * 12 && (Reg(0x7003C) >> 24 & 63) * 64 >= 64 * 4, "levels", Reg(0x70034) >> 23, Reg(0x7003C) >> 24);
    Check((Reg(0x70034) & 0x7F) == Gen4PlaneLevel(m.PixelClockKHz, m.HActive, 4), "the usual level stays", Reg(0x70034));
    Check(Set(0, INTEL_PORT_DVI, m) && Sim.Sleeps, "the same mode again");
    IntelHwSetPrimarySurface(&Dev, 0, At + 0x100000, m.Pitch, FALSE);
    IntelHwTurnPointer(&Dev, 0, 0);
    Check(Sim.Sleeps, "still on after a flip");
    Check(Set(0, INTEL_PORT_DVI, Small) && !Sim.Sleeps, "off after another mode");
    Show(0, At, Small.Pitch);
    Check(On(), "on with a small mode");
    IntelHwShowPrimary(&Dev, 0, FALSE);
    Check(!Sim.Sleeps && !On(), "off without a picture");
    IntelHwShowPrimary(&Dev, 0, TRUE);
    Check(!Sim.Sleeps && On(), "on when it is back");
    INTEL_DISPLAY_TIMING Moved = Small;
    Moved.HSyncStart += 8;
    Moved.HSyncEnd += 8;
    Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &Moved)) && !Sim.Sleeps && On(), "the picture moves");
    Check(Set(1, INTEL_PORT_VGA, m) && !Sim.Sleeps, "off with two pictures");
    Show(1, At, m.Pitch);
    Check(!On(), "not with two pictures");
    IntelHwStopPipe(&Dev, 0);
    Check(!Sim.Sleeps && On(), "on with the second one alone");
    Check((Reg(0x70034) & 0x7F) == 2, "the other pipe needs nothing", Reg(0x70034));
    IntelHwSetPower(&Dev, FALSE, FALSE);
    Check(!Sim.Sleeps && !On(), "off for sleep");
    IntelHwSetPower(&Dev, TRUE, FALSE);
    Check(!Sim.Sleeps && Set(1, INTEL_PORT_VGA, m), "mode after sleep");
    Show(1, At, m.Pitch);
    Check(On(), "on after sleep");
    Dev.Saving.Features = 0;
    Check(!IntelHwSavePower(&Dev, FALSE) && !Sim.Sleeps && !IntelHwSavingNow(&Dev), "off when nobody wants it");
    Dev.Saving.Features = 1;
    Check(On(), "on again");
    IntelHwCleanup(&Dev);
    Check(!Sim.Sleeps, "off at the end");
    NoFaults();
    if (Mobile(Chip) && Start(Chip, PANEL_B))
    {
        const INTEL_DISPLAY_TIMING Low = With(*IntelHwFindStandardTiming(800, 600));
        Check(Set(0, INTEL_PORT_PANEL, Low), "panel");
        Show(0, At, Low.Pitch);
        Dev.Saving.Features = 1;
        ULONG Plane, Pointer;
        Check(Gen4SleepLevels(Dev.PanelTiming.PixelClockKHz, 800, Dev.PanelTiming.HTotal, &Plane, &Pointer) && On() &&
              Reg(0x70034) >> 23 == Plane && Reg(0x7003C) >> 24 == Pointer, "levels for the clock of the panel", Reg(0x70034) >> 23, Plane);
        IntelHwCleanup(&Dev);
        NoFaults();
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
    Check(Gen4TableControl(0x7F80000F, 0x0130) == 0x7F800007 && Gen4TableControl(1, 0x0930) == 7 && Gen4TableControl(1, 0x0330) == 9 &&
          Gen4TableControl(1, 0x0C30) == 9 && Gen4TableControl(1, 0x0A30) == 11 && Gen4TableControl(5, 0x0030) == 5, "size from the bridge");
    Check(Gen4TableBytes(7) == 0x100000 && Gen4TableBytes(9) == 0x200000 && Gen4TableBytes(11) == 0x180000 && Gen4TableBytes(1) == 0x80000, "size of the later page table");
    Check(Gen4PlaneLevel(148500, 1920, 4) == 49 && Gen4PlaneLevel(25175, 640, 4) == 57 && Gen4PlaneLevel(230000, 1920, 4) == 63, "FIFO levels");
    Check(Gen4PointerLevel(148500, 1920, 2200) == 6 && Gen4PointerLevel(25175, 640, 800) == 6, "FIFO levels of the pointer", Gen4PointerLevel(148500, 1920, 2200), Gen4PointerLevel(25175, 640, 800));
    // Every clock that something can ask for
    static const struct { GEN4_CLOCK Kind; ULONG From, To; } Clocks[] =
        { { GEN4_CLOCK_MONITOR, 22000, 400000 }, { GEN4_CLOCK_ENCODER, 100000, 200000 }, { GEN4_CLOCK_PANEL, 25000, 112000 }, { GEN4_CLOCK_PANEL_DUAL, 84000, 224000 } };
    for (const auto& c : Clocks) for (ULONG k = c.From; k <= c.To; k += 250)
    {
        GEN3_PLL p;
        const bool Ok = Gen4FindPll(c.Kind, k, &p) != 0;
        Check(Ok, "clock of the 4 series", c.Kind, k);
        if (Ok) Check(Near(96000.0 * (5 * (p.M1 + 2) + p.M2 + 2) / (p.N + 2) / (p.P1 * p.P2), k, 0.006), "exact clock", p.DotKHz, k);
    }
    ULONG Plane, Pointer;
    Check(Gen4SleepLevels(148500, 1920, 2200, &Plane, &Pointer) && Plane == 114 && Pointer == 37, "levels while memory sleeps", Plane, Pointer);
    Check(Gen4SleepLevels(40000, 800, 1056, &Plane, &Pointer) && Plane == 143, "levels for short lines", Plane);
    Check(Gen4SleepLevels(350000, 2560, 2720, &Plane, &Pointer) && Plane == 265, "levels for a fast clock", Plane);
    Check(!Gen4SleepLevels(0, 1920, 2200, &Plane, &Pointer) && !Plane && !Pointer, "no levels without a clock");
    Check(Gen4PixelMultiplier(1) == 0 && Gen4PixelMultiplier(2) == 0x100 && Gen4PixelMultiplier(4) == 0x300, "multiplier");
    auto Fit = [](ULONG Width, ULONG Height, ULONG Scaling, BOOLEAN PipeB)
    {
        GEN3_PIPE_TIMING t = Gen3PipeTiming({ 71000, 1280, 1328, 1360, 1440, 800, 803, 809, 823 });
        return Gen4FitPanel(Width, Height, Scaling, PipeB, &t).Control;
    };
    Check(Fit(1280, 800, IGFX_SCALE_ASPECT, FALSE) == 0, "whole panel");
    Check(Fit(1024, 768, IGFX_SCALE_ASPECT, FALSE) == 0x88000000 && Fit(1280, 720, IGFX_SCALE_ASPECT, TRUE) == 0xAC000000, "bars");
    Check(Fit(640, 400, IGFX_SCALE_ASPECT, FALSE) == 0x80000000 && Fit(1024, 768, IGFX_SCALE_STRETCH, TRUE) == 0xA0000000, "no bars");
    Check(Fit(1024, 768, IGFX_SCALE_CENTER, FALSE) == 0, "not scaled");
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
        OwnPorts(Chip);
        DisplayPort(Chip);
        Flips(Chip);
        Pictures(Chip);
        Ring(Chip);
        Streams(Chip);
        Decoder(Chip);
        Swizzle(Chip);
        FlushPage(Chip);
        Memory(Chip);
        Pointer(Chip);
        Power(Chip);
        SelfRefresh(Chip);
        Brightness(Chip);
    }
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
