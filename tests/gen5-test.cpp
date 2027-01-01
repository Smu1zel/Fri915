// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// The Gen 5 backend against the simulated PC of sim.cpp: outputs, the link to the chipset, modes, pictures,
// interrupts, the ring, streams, sleep, resets and the light of a panel. The checks decode the registers by
// themselves. Build it with gen5-test.cmd. -v shows the messages of the driver.
#include "sim.h"
#include "gen5_hw.hxx"
#include "gen5_timing.hxx"
#include "gen5_exec.hxx"
#include "gen5_render.hxx"
#include "gen3_render.hxx"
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

static const USHORT Desktop = 0x0042, Laptop = 0x0046;
static ULONG* Table() { return Sim.Regs + 0x200000 / 4; }
static const ULONG StatusPage = 9 * 1024 * 1024 - 4096;

// Pipe B has most of its registers 0x1000 later.
static ULONG Of(int b, ULONG r) { return Reg(r + b * 0x1000); }
static const ULONG CONF = 0x70008, SRC = 0x6001C, CNTR = 0x70180, LIN = 0x70184, STRIDE = 0x70188, SURF = 0x7019C, TX = 0x60100, RX = 0xF000C, TRANS = 0xF0008;
static const ULONG DREF = 0xC6200, ADPA = 0xE1100, LVDS = 0xE1180, PP = 0xC7204, DEIMR = 0x44004;
static ULONG Dpll(int b) { return Reg(0xC6014 + b * 4); }
static ULONG Cursor(int b, ULONG r) { return Reg(0x70080 + b * 0x40 + r); }

static double ClockKHz(int b, bool Panel, bool Bios, double Reference = 120000)
{
    const ULONG d = Dpll(b), f = Reg(0xC6040 + b * 8), n = (f >> 16 & 63) + 2, m1 = (f >> 8 & 63) + 2, m2 = (f & 63) + 2, m = 5 * m1 + m2;
    const ULONG p2 = d >> 24 & 1 ? (Panel ? 7 : 5) : (Panel ? 14 : 10);
    ULONG p1 = 1;
    while (p1 < 8 && !(d >> (15 + p1) & 1)) ++p1;
    const double Vco = Reference * m / n;
    if (!Bios)
    {
        Check(Vco >= 1760000 && Vco <= 3510000 && m >= 79 && m <= 127 && m1 >= 14 && m1 <= 24 && m2 >= 7 && m2 <= 11 && n >= 3 && n <= 7, "oscillator", Vco, m);
        Check((d >> 16 & 0xFF) == 1u << (p1 - 1) && (d & 0xFF) == (d >> 16 & 0xFF), "dividers of both", d);
        Check((f >> 22 & 3) == (m < 21 * (n - 2) ? 3u : 0u), "current for the divider", f);
    }
    Check(f == Reg(0xC6044 + b * 8), "both sets of divisors", f);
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

// On both ends of the link. The borders are part of the signal.
static void CheckTiming(int b, const INTEL_DISPLAY_TIMING& t)
{
    const ULONG w = t.HActive + t.Left + t.Right, h = t.VActive + t.Top + t.Bottom;
    for (ULONG Base : { 0x60000u, 0xE0000u })
    {
        Check(Of(b, Base) == ((t.HTotal - 1) << 16 | (w - 1)) && Of(b, Base + 4) == Of(b, Base), "HTOTAL and HBLANK", Base);
        Check(Of(b, Base + 8) == ((t.HSyncEnd + t.Left - 1) << 16 | (t.HSyncStart + t.Left - 1)), "HSYNC", Base);
        Check(Of(b, Base + 12) == ((t.VTotal - 1 - (t.Interlaced ? 1 : 0)) << 16 | (h - 1)) && Of(b, Base + 16) == Of(b, Base + 12), "VTOTAL and VBLANK", Base);
        Check(Of(b, Base + 40) == (t.Interlaced ? t.HSyncStart - t.HTotal / 2 : 0), "start of the second field", Base);
        Check(Of(b, Base + 20) == ((t.VSyncEnd + t.Top - 1) << 16 | (t.VSyncStart + t.Top - 1)), "VSYNC", Base);
    }
}

static void Show(ULONG Pipe, ULONG Offset, ULONG Pitch)
{
    const int b = Dev.Pipes[Pipe].PipeB ? 1 : 0;
    Check(NT_SUCCESS(IntelHwSetPrimarySurface(&Dev, Pipe, Offset, Pitch, FALSE)), "picture");
    Check(Of(b, CNTR) >> 31 == 1 && Of(b, SURF) + Of(b, LIN) == Offset && !(Of(b, SURF) & 0xFFF) && Of(b, STRIDE) == Pitch, "address of the picture", Of(b, SURF), Of(b, LIN));
}

static void CheckFit(int b, const INTEL_DISPLAY_TIMING& m, const INTEL_DISPLAY_TIMING& t, bool Panel)
{
    const ULONG c = Reg(0x68080 + b * 0x800), Pos = Reg(0x68070 + b * 0x800), Size = Reg(0x68074 + b * 0x800);
    const bool Same = Panel ? m.HActive == t.HActive && m.VActive == t.VActive : !(m.Left | m.Right | m.Top | m.Bottom);
    Check(c >> 31 == (Same ? 0u : 1u), "fitter", c);
    if (Same) return;
    const ULONG x = Pos >> 16, y = Pos & 0xFFFF, w = Size >> 16, h = Size & 0xFFFF;
    if (!Panel)
    {
        Check(x == m.Left && y == m.Top && w == m.HActive && h == m.VActive, "window of a moved picture", x, y);
        return;
    }
    if (m.Scaling)
    {
        const bool Whole = m.Scaling == IGFX_SCALE_STRETCH;
        Check(w == (Whole ? t.HActive : m.HActive) && h == (Whole ? t.VActive : m.VActive), "window of the chosen size", w, h);
        Check(abs((int)(t.HActive - w) - 2 * (int)x) <= 1 && abs((int)(t.VActive - h) - 2 * (int)y) <= 1, "in the middle", x, y);
        return;
    }
    Check(x + w <= t.HActive && y + h <= t.VActive && (w == t.HActive || h == t.VActive), "window as large as the panel", w, h);
    Check(fabs((double)w * m.VActive - (double)h * m.HActive) <= 2.0 * max(m.VActive, m.HActive), "same shape", w, h);
    Check(abs((int)(t.HActive - w) - 2 * (int)x) <= 1 && abs((int)(t.VActive - h) - 2 * (int)y) <= 1, "in the middle", x, y);
}

static ULONG LightMax() { return Reg(0xC8254) >> 16; }
static ULONG Light() { return Reg(0xC8250) >> 31 && Reg(0x48250) >> 31 ? Reg(0x48254) & 0xFFFF : 0; }
static double PanelReference;

// What reaches the monitors at these ports
static void CheckPicture(ULONG Pipe, ULONG Ports, const INTEL_DISPLAY_TIMING& m)
{
    const bool Panel = Ports == INTEL_PORT_PANEL, Dvi = (Ports & INTEL_PORT_DVI) != 0, Bios = Panel && Dev.PanelDpll;
    const INTEL_DISPLAY_TIMING& t = Panel ? Dev.PanelTiming : m;
    const int b = Dev.Pipes[Pipe].PipeB ? 1 : 0;

    // The pipe
    const ULONG Conf = Of(b, CONF), Bits = Panel && (Reg(LVDS) >> 6 & 3) != 3 ? 18 : 24;
    Check(Conf >> 31 == 1 && (Conf >> 5 & 7) == (Bits == 24 ? 0u : 2u) && (Conf >> 4 & 1) == (Bits == 24 ? 0u : 1u), "pipe", Conf);
    CheckTiming(b, t);
    Check((Conf >> 21 & 7) == (m.Interlaced ? 3u : 0u) && (Of(b, TRANS) >> 21 & 7) == (Conf >> 21 & 7), "fields", Conf, Of(b, TRANS));
    Check(Of(b, SRC) == ((m.HActive - 1) << 16 | (m.VActive - 1)), "size of the pipe");
    Check((Of(b, CNTR) >> 26 & 15) == (m.BitsPerPixel == 16 ? 5u : 6u) && (Of(b, CNTR) >> 14 & 1), "format", Of(b, CNTR));
    Check(Reg(0x41000) >> 31 == 1, "VGA text off");
    CheckFit(b, m, t, Panel);

    // The clock of the port
    const double Clock = ClockKHz(b, Panel, Bios, Bios ? PanelReference : 120000);
    Check((Dpll(b) >> 31) && (Dpll(b) >> 26 & 3) == (Panel ? 2u : 1u), "clock on", Dpll(b));
    Check(Near(Clock, t.PixelClockKHz, 0.006), "clock", Clock, t.PixelClockKHz);
    Check((Dpll(b) >> 30 & 1) == (Dvi ? 1u : 0u) && !(Dpll(b) & 0x700), "kind of clock", Dpll(b));

    // The link. A lane carries 270 MHz * 8 bits.
    const ULONG Tx = Of(b, TX), Rx = Of(b, RX), Lanes = (Tx >> 19 & 7) + 1;
    const double Need = (double)t.PixelClockKHz * Bits, Lane = 270000.0 * 8;
    Check((Tx >> 31) && (Rx >> 31) && (Tx >> 28 & 3) == 3 && (Rx >> 28 & 3) == 3 && Sim.SymbolLock[b], "link trained", Tx, Rx);
    Check((Tx >> 18 & 1) && (Rx >> 6 & 1) && (Rx >> 19 & 7) == Lanes - 1 && (Rx >> 16 & 7) == (Conf >> 5 & 7), "both sides of the link agree", Tx, Rx);
    Check(Lanes <= 4 && Need <= Lane * Lanes && (Lanes == 1 || Need * 1.06 > Lane * (Lanes - 1)), "lanes", Lanes);
    const ULONG DataM = Of(b, 0x60030);
    Check(DataM >> 25 == 63 && Of(b, 0xF0030) == (DataM & 0x7E000000) && Near((double)(DataM & 0xFFFFFF) / Of(b, 0x60034), Need / (Lane * Lanes), 0.0001), "data on the link");
    Check(Near((double)Of(b, 0x60040) / Of(b, 0x60044), t.PixelClockKHz / 270000.0, 0.0001) && !((Of(b, 0x60034) | Of(b, 0x60040) | Of(b, 0x60044)) >> 24), "clock on the link");
    Check((Of(b, TRANS) >> 31) && (Of(b, TRANS) >> 5 & 7) == (Dvi ? 0u : Conf >> 5 & 7), "transcoder", Of(b, TRANS));

    // The ports
    if (Ports & INTEL_PORT_VGA)
    {
        const ULONG a = Reg(ADPA);
        Check((a >> 31) && (int)(a >> 30 & 1) == b, "VGA port", a);
        Check((a >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (a >> 4 & 1) == (ULONG)(m.VSyncPositive != 0) && !(a >> 10 & 3), "sync of VGA", a);
    }
    if (Dvi)
    {
        const ULONG s = Reg(Dev.SdvoPort);
        int On = 0;
        for (int i = 0; i < 3; ++i)
        {
            On += Reg(0xE1140 + i * 16) >> 31;
            if (Dev.SdvoPort == 0xE1140u + i * 16) Check(Sim.Dvi[i].There, "port with a socket", i);
        }
        Check(On == 1 && (s >> 31) && (int)(s >> 30 & 1) == b && (s >> 10 & 3) == 2 && !(s >> 26 & 7) && !(s >> 9 & 1) && !(s >> 6 & 1), "DVI port", s);
        Check((s >> 3 & 1) == (ULONG)(m.HSyncPositive != 0) && (s >> 4 & 1) == (ULONG)(m.VSyncPositive != 0), "sync of DVI", s);
    }
    if (Panel)
    {
        const ULONG l = Reg(LVDS);
        Check((l >> 31) && (int)(l >> 30 & 1) == b && (Reg(PP) & 1) && (l >> 8 & 3) == 3, "panel on", l);
        Check(Light() && (int)(Reg(0x48250) >> 29 & 1) == b && !(Reg(0xC8250) >> 30 & 1), "light", Light());
    }
    Check((Dev.PortsOn & Ports) == Ports, "ports on");
    for (ULONG Dp : { 0xE4100u, 0xE4200u, 0xE4300u }) Check(!(Reg(Dp) >> 31), "DisplayPort off");

    // The FIFO has to last for 0.7 microseconds.
    const ULONG Level = Reg(0x45100 + b * 4), Plane = Level >> 16 & 0x7F, Pointer = Level & 0x1F;
    const double Bytes = (double)t.PixelClockKHz * m.BitsPerPixel / 8 / 1000 * 0.7;
    Check(Plane * 64 >= Bytes && Plane <= 64 && Pointer >= 6 && Pointer <= 16 && !(Level >> 8 & 0xFF), "FIFO levels", Plane, Pointer);
    Check(!(Reg(0x45108) | Reg(0x4510C) | Reg(0x45110)), "memory stays awake");
}

enum { VGA = 1, OWN_B = 2, OWN_C = 4, OWN_D = 8, EMPTY_B = 16, DP = 32, PANEL_A = 64, PANEL_B = 128, PANEL_DARK = 256, SPREAD = 512, WIDE = 1024, CARD = 2048 };

// The BIOS shows something at this port.
static void LightUp(int b, ULONG Port, ULONG PortValue, ULONG Mode, bool Spread)
{
    const ULONG o = b * 0x1000 / 4;
    const INTEL_DISPLAY_TIMING* t = IntelHwFindStandardTiming(1024, 768);
    const ULONG Timing[6] = { (t->HTotal - 1) << 16 | (t->HActive - 1), (t->HTotal - 1) << 16 | (t->HActive - 1), (t->HSyncEnd - 1) << 16 | (t->HSyncStart - 1),
                              (t->VTotal - 1) << 16 | (t->VActive - 1), (t->VTotal - 1) << 16 | (t->VActive - 1), (t->VSyncEnd - 1) << 16 | (t->VSyncStart - 1) };
    memcpy(Sim.Regs + 0x60000 / 4 + o, Timing, sizeof(Timing));
    memcpy(Sim.Regs + 0xE0000 / 4 + o, Timing, sizeof(Timing));
    Sim.Regs[DREF / 4] = Spread ? 2u << 11 | 2u << 9 | 2 : 2u << 9;
    Sim.Regs[0xC6014 / 4 + b] = 1u << 31 | Mode << 26 | 1u << 17 | 1u << 1 | (Spread ? 3u << 13 : 0);
    Sim.Regs[0xC6040 / 4 + b * 2] = Sim.Regs[0xC6044 / 4 + b * 2] = 0x21207;
    Sim.Regs[CONF / 4 + o] = 1u << 31 | (Mode == 2 ? 2u << 5 : 0);
    Sim.Regs[TX / 4 + o] = 1u << 31 | 3u << 28 | 1u << 19 | 1u << 18 | 1u << 14;
    Sim.Regs[RX / 4 + o] = 1u << 31 | 3u << 28 | 1u << 19 | (Mode == 2 ? 2u << 16 : 0) | 1u << 13 | 1u << 6 | 1u << 4;
    Sim.Regs[0xF0018 / 4 + o] = 0xFF;
    Sim.BitLock[b] = Sim.SymbolLock[b] = true;
    Sim.Regs[TRANS / 4 + o] = 1u << 31;
    Sim.Regs[Port / 4] = 1u << 31 | (ULONG)b << 30 | PortValue;
}

static void Prepare(USHORT Chip, int What)
{
    SimReset(Chip);
    if (What & VGA) Sim.Vga = Analog;
    if (What & (OWN_B | EMPTY_B | CARD)) Sim.Dvi[0].There = true;
    if (What & OWN_B) Sim.Dvi[0].Edid = Digital;
    if (What & OWN_C) { Sim.Dvi[1].There = true; Sim.Dvi[1].Edid = Digital; }
    if (What & OWN_D) { Sim.Dvi[2].There = true; Sim.Dvi[2].Edid = Digital; }
    if (What & CARD) { Sim.Sdvo[0].There = true; Sim.Sdvo[0].Outputs = 1; Sim.Dvi[0].There = false; }
    if (What & (PANEL_A | PANEL_B | PANEL_DARK))
    {
        Sim.HasPanel = true;
        Sim.PanelEdid = Digital;
        Sim.Regs[0xC7208 / 4] = Sim.Regs[0xC720C / 4] = 0x00C80001;
        Sim.Regs[0xC8254 / 4] = 0x12340000;
        Sim.Regs[0xC8250 / 4] = 1u << 31;
        Sim.Regs[0x48254 / 4] = 0x1234;
        PanelReference = What & SPREAD ? 100000 : 120000;
    }
    if (What & (PANEL_A | PANEL_B))
    {
        const int b = What & PANEL_B ? 1 : 0;
        LightUp(b, LVDS, 3u << 8 | (What & WIDE ? 3u << 6 : 0), 2, (What & SPREAD) != 0);
        Sim.Regs[PP / 4] = 1;
        Sim.Regs[0x48250 / 4] = 1u << 31 | (ULONG)b << 29;
        Sim.Regs[0x41000 / 4] = 1u << 31;
        Sim.Regs[CNTR / 4 + b * 0x400] = 1u << 31 | 6u << 26;
    }
    else if (!(What & PANEL_DARK)) LightUp(0, What & DP ? 0xE4200 : ADPA, What & DP ? 3u << 28 : 0, 1, false); // Text, or a picture at DisplayPort
}

static bool Start(USHORT Chip, int What)
{
    char Name[80];
    sprintf_s(Name, "chip %04X, outputs %d", Chip, What);
    Case = Name;
    Prepare(Chip, What);
    const bool Ok = NT_SUCCESS(SimStart(&Dev));
    Check(Ok, "start");
    NoFaults();
    return Ok;
}

static void Stop()
{
    IntelHwCleanup(&Dev);
    Check(!(Reg(0x203C) & 1) && !Reg(0x4400C) && !Reg(0x4401C) && !Reg(0xC400C), "interrupts and ring off at the end");
    NoFaults();
}

static void Startup(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
    Check(Dev.ChipInfo->Generation == INTEL_GEN_5 && (Dev.ChipInfo->IsMobile != 0) == (Chip == Laptop) && !IntelIs4Series(&Dev), "chip");
    Check(Reg(0x2020) == 0x7F800007 && !(Reg(0x20C4) & 1), "page table settings", Reg(0x2020), Reg(0x20C4));
    Check(Dev.GttSize == 0x100000 && Dev.VidMmApertureSize == (256u << 20) - Dev.VidMmApertureOffset, "page table", (double)Dev.GttSize, Dev.VidMmApertureSize);
    PHYSICAL_ADDRESS Inside;
    Inside.QuadPart = IntelSurfaceAreaSize(&Dev);
    Check(Dev.CommandAreaSize == 8u << 20 && IntelCommandSegment(&Dev) == INTEL_SEGMENT_COMMANDS, "area for command buffers", Dev.CommandAreaSize);
    Check(IntelStreamAddress(&Dev, INTEL_SEGMENT_COMMANDS, Inside, 0, 4096) == Dev.VidMmApertureOffset + Dev.VidMmApertureSize - (8u << 20), "first command buffer");
    Check(!IntelStreamAddress(&Dev, INTEL_SEGMENT_SURFACES, Inside, 0, 4096) && !IntelStreamAddress(&Dev, INTEL_SEGMENT_COMMANDS, Inside, 0, (8u << 20) + 4), "command buffers elsewhere");
    const ULONG* Gtt = Table();
    Check(Gtt[Dev.VidMmApertureOffset >> 12] == Dev.ScratchPagePte && Gtt[0xFFFF] == Dev.ScratchPagePte, "empty pages");
    Check(Reg(0x2080) == StatusPage && (Gtt[StatusPage >> 12] & 1), "status page in the page table", Reg(0x2080));
    Check((Reg(0x203C) & 1) && (Reg(0x203C) & 0x1FF000) == Dev.RingSize - 4096 && Reg(0x2038) == Dev.RingGttOffset, "ring");
    Check(Reg(0x209C) == 0x00400040 && Reg(0x208C) == 0x40004000, "settings of the render engine", Reg(0x208C));
    Check((Reg(0x46020) & 0x40002) == 0x40002 && (Reg(0x46024) & 0x800) && (Reg(0x42020) & 0x100003A0) == 0x100003A0 && Reg(0xC2020) == 1u << 29, "clock gating");
    Check(Reg(0x4400C) >> 31 && Reg(0x4401C) == 0x10 && Reg(0x44014) == ~0x10u && Reg(DEIMR) == 0xFFFFFFFF && Reg(0xC4004) == 0xFFFFFFFF, "interrupt sources", Reg(DEIMR));
    Check(IntelHighestAddress(&Dev) == 0xFFFFFFFFFull && IntelHasStateStreams(&Dev) && !Dev.ChipsetFlushPage, "memory");
    Check(Dev.Swizzle == (IGFX_SWIZZLE_9_10 | IGFX_SWIZZLE_9 << 4), "bit 6 of tiles");
    Check(!IntelHasStretch(&Dev) && !IntelHasTiledWindows(&Dev) && !IntelCanSnoop(&Dev) && !IntelHasVideo(&Dev) && !IntelHasUnfencedTiles(&Dev) && !IntelIs945(&Dev) && !IntelHwSavingCan(&Dev), "what it cannot do");

    static INTEL_GPU_STATE State;
    Sim.Regs[0x44010 / 4] = 0x123;
    Dev.Ops->ReadState(&Dev, &State);
    Check(State.Isr == 0x123 && State.Tail == Reg(0x2030), "state after a hang", State.Isr);

    // Pages of Windows
    PMDL Mdl = SimPages(3 * PAGE_SIZE);
    PPFN_NUMBER Pfn = MmGetMdlPfnArray(Mdl);
    Pfn[0] = 0x12345; Pfn[1] = 0xFFFFF; Pfn[2] = 0x100000;
    const ULONG At = Dev.VidMmApertureOffset + 5 * PAGE_SIZE;
    Check(NT_SUCCESS(IntelHwGttMapPages(&Dev, At, Mdl, 0, 3, FALSE)), "map");
    Check(Gtt[At / 4096] == 0x12345001 && Gtt[At / 4096 + 1] == 0xFFFFF001 && Gtt[At / 4096 + 2] == 0x11, "entries");
    IntelHwGttUnmapPages(&Dev, At, 3);
    Check(Gtt[At / 4096] == Dev.ScratchPagePte, "unmap");
    free(Mdl);
    Stop();

    // Another driver let the render engine sleep.
    Case = "render engine asleep";
    Prepare(Chip, VGA);
    Sim.Regs[0x2088 / 4] = 0x00123001;
    Check(NT_SUCCESS(SimStart(&Dev)) && !Reg(0x2088) && !(Reg(0x111B8) >> 23 & 1), "awake", Reg(0x2088));
    Stop();

    // Much memory
    for (ULONGLONG End : { 0x240000000ull, 0x1100000000ull })
    {
        Prepare(Chip, VGA);
        Sim.MemoryEnd = End;
        Check(NT_SUCCESS(SimStart(&Dev)) && IntelHasStateStreams(&Dev) == (End < 0x1000000000ull), "3D with much memory");
        Stop();
    }

    // A panel at the DisplayPort of the processor is left to Windows.
    Case = "eDP";
    for (int Fused = 0; Fused < 2; ++Fused)
    {
        Prepare(Chip, VGA);
        Sim.Edp = true;
        Sim.Regs[0x42014 / 4] = Fused ? 1u << 24 : 0;
        const bool Ok = NT_SUCCESS(SimStart(&Dev));
        Check(Ok == (Chip == Desktop || Fused), "start with an eDP panel", Fused);
        if (Ok) Stop();
        else Check(!(Reg(0x4400C) >> 31) && Reg(ADPA) >> 31 == 1, "nothing was touched");
        NoFaults();
    }
}

static void AllModes(ULONG Pipe, ULONG Ports, const UCHAR* Edid, UINT32 Scaling = IGFX_SCALE_ASPECT)
{
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, Pipe, Edid, &Modes);
    // Other modes than those of the monitor, and two of them interlaced. A panel takes only their size.
    const IGFX_MONITOR_SETTINGS Own = { Ports == INTEL_PORT_PANEL ? 0u : 2u, { { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 },
                                        { 44900, 7, 1024, 1032, 1208, 1264, 768, 768, 776, 817 } }, Scaling };
    IntelHwAddCustomModes(&Dev, Pipe, &Own, &Modes);
    Check(Modes.Count > 2, "modes", Modes.Count);
    for (ULONG i = 0; i < Modes.Count; ++i) for (ULONG Bits = 16; Bits <= 32; Bits += 16)
    {
        const INTEL_DISPLAY_TIMING m = With(Modes.List[i], Bits);
        const bool Ok = Set(Pipe, Ports, m);
        Check(Ok, "mode", m.HActive, m.VActive);
        if (!Ok) continue;
        const int b = Dev.Pipes[Pipe].PipeB ? 1 : 0;
        Check(!(Of(b, CNTR) >> 31), "black until there is a picture");
        Show(Pipe, Dev.VidMmApertureOffset + 0x123000 + i * 0x1000, m.Pitch);
        CheckPicture(Pipe, Ports, m);
        const ULONG Clock = Dpll(b);
        Sim.Tracing = true;
        Sim.Trace.clear();
        Check(Set(Pipe, Ports, m) && Sim.Trace.find("C6014") == std::string::npos && Sim.Trace.find("C6018") == std::string::npos && Sim.Trace.find("60000") == std::string::npos,
              "the same mode again changes nothing");
        Sim.Tracing = false;
        Check(Dpll(b) == Clock && (Of(b, CNTR) >> 31), "still there");
    }
    NoFaults();
}

static void Dark(int b)
{
    Check(!(Of(b, CONF) >> 31) && !(Of(b, TRANS) >> 31) && !(Of(b, TX) >> 31) && !(Of(b, RX) >> 31) && !(Dpll(b) >> 31) && !(Of(b, TX) >> 14 & 1) &&
          !(Of(b, RX) >> 13 & 1) && !(Reg(0x68080 + b * 0x800) >> 31), "all of a pipe is off", b);
}

static void Borders(ULONG Pipe, ULONG Ports)
{
    const int b = Dev.Pipes[Pipe].PipeB ? 1 : 0;
    INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1280, 1024));
    m.Left = 40; m.Right = 24; m.Top = 10; m.Bottom = 14;
    m.HActive -= 64; m.HSyncStart -= 40; m.HSyncEnd -= 40;
    m.VActive -= 24; m.VSyncStart -= 10; m.VSyncEnd -= 10;
    m = With(m);
    Check(Set(Pipe, Ports, m), "mode with borders");
    Show(Pipe, Dev.VidMmApertureOffset, m.Pitch);
    CheckPicture(Pipe, Ports, m);
    INTEL_DISPLAY_TIMING Moved = m;
    Moved.Left = 30; Moved.Right = 34; Moved.HSyncStart += 10; Moved.HSyncEnd += 10;
    const LONGLONG Before = Sim.PipeStop[b];
    Check(NT_SUCCESS(IntelHwRetime(&Dev, Pipe, &Moved)) && Sim.PipeStop[b] == Before, "moved without a new signal");
    CheckPicture(Pipe, Ports, Moved);
    Moved.PixelClockKHz = Moved.PixelClockKHz * 9 / 10;
    Check(NT_SUCCESS(IntelHwRetime(&Dev, Pipe, &Moved)) && Sim.PipeStop[b] != Before, "another clock");
    CheckPicture(Pipe, Ports, Moved);
    INTEL_DISPLAY_TIMING Two = m;
    Two.Interlaced = TRUE;
    Two.VTotal |= 1;
    Check(!NT_SUCCESS(IntelHwRetime(&Dev, Pipe, &Two)), "no borders around two fields");
    CheckPicture(Pipe, Ports, Moved);
    Check(NT_SUCCESS(IntelHwRetime(&Dev, Pipe, &m)), "back");
    CheckPicture(Pipe, Ports, m);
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
        Borders(0, INTEL_PORT_VGA);
        Stop();
    }
    if (Start(Chip, 0))
    {
        Check(!IntelHwFindMonitors(&Dev, Now), "no monitor");
        Sim.VgaLoad = true;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && !Now[0].HasEdid, "monitor without an EDID");
        // Measuring without a picture ends with an interrupt that must not look like a new monitor.
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
        Check(Set(0, INTEL_PORT_VGA, m), "mode");
        IntelHwSetOutput(&Dev, INTEL_PORT_VGA, FALSE);
        Check(IntelHwWatchMonitors(&Dev), "waits for monitors");
        Sim.SenseAt = 0;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].Connected && Sim.SenseAt && !SimLine(), "measuring is no event");
        Stop();
    }
    if (Start(Chip, VGA | CARD))
    {
        Check(Dev.PipeCount == 1 && !Dev.SdvoPort, "an SDVO card is left alone", Dev.SdvoPort);
        Stop();
    }
    for (int What : { VGA | OWN_B, VGA | OWN_C, VGA | OWN_D, VGA | EMPTY_B | OWN_C, VGA | OWN_B | DP, OWN_D | DP })
    {
        if (!Start(Chip, What)) continue;
        const int At = What & OWN_B ? 0 : What & OWN_C ? 1 : 2;
        const ULONG Port = 0xE1140 + At * 16;
        Check(Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_DVI && Dev.MonitorPorts[1] == INTEL_PORT_VGA && IntelCanClone(&Dev), "ports");
        Check(Dev.SdvoPort == Port, "port with the monitor", Dev.SdvoPort);
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid && (Now[1].Connected != 0) == ((What & VGA) != 0), "monitors");
        Check((IntelHwSeenMonitors(&Dev) & 3) == (What & VGA ? 3u : 2u), "monitors that answer");
        AllModes(0, INTEL_PORT_DVI, NULL);
        INTEL_DISPLAY_TIMING Fast = With(*IntelHwFindStandardTiming(1920, 1080));
        Fast.PixelClockKHz = 170000;
        Check(!Set(0, INTEL_PORT_DVI, Fast), "too fast for the port");
        Borders(0, INTEL_PORT_DVI);
        const INTEL_DISPLAY_TIMING One = With(*IntelHwFindStandardTiming(1920, 1080)), Two = With(*IntelHwFindStandardTiming(1280, 1024));
        Check(Set(0, INTEL_PORT_DVI, One), "first of two");
        Show(0, Dev.VidMmApertureOffset, One.Pitch);
        AllModes(1, INTEL_PORT_VGA, NULL);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Check(Set(1, INTEL_PORT_VGA, Two), "second of two");
        Show(1, Dev.VidMmApertureOffset + (16u << 20), Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI, One);
        CheckPicture(1, INTEL_PORT_VGA, Two);
        Borders(1, INTEL_PORT_VGA);
        CheckPicture(0, INTEL_PORT_DVI, One);
        Check(Set(1, INTEL_PORT_VGA, Two), "without borders again");
        Show(1, Dev.VidMmApertureOffset + (16u << 20), Two.Pitch);
        IntelHwStopPipe(&Dev, 0);
        Dark(0);
        Check(!(Reg(Port) >> 31), "first one stops");
        CheckPicture(1, INTEL_PORT_VGA, Two);
        // The other way round, so that DVI comes from pipe B
        Check(Set(1, INTEL_PORT_DVI, Two), "DVI from the other pipe");
        Show(1, Dev.VidMmApertureOffset, Two.Pitch);
        CheckPicture(1, INTEL_PORT_DVI, Two);
        Check(Set(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two), "one picture on both");
        Show(0, Dev.VidMmApertureOffset, Two.Pitch);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        Dark(1);
        // Standby and back
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI | INTEL_PORT_VGA, FALSE);
        Check(!(Reg(ADPA) >> 31) && (Reg(ADPA) >> 10 & 3) == 3 && !(Reg(Port) >> 30) && !Dev.PortsOn, "monitors off", Reg(ADPA), Reg(Port));
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI | INTEL_PORT_VGA, TRUE);
        CheckPicture(0, INTEL_PORT_DVI | INTEL_PORT_VGA, Two);
        // From pipe B, the port must not go on selecting it.
        Check(Set(1, INTEL_PORT_DVI, Two), "pipe B again");
        IntelHwSetOutput(&Dev, INTEL_PORT_DVI, FALSE);
        Check(!(Reg(Port) >> 30), "port lets go of pipe B", Reg(Port));
        Check(!Set(0, INTEL_PORT_PANEL, Two) && !Set(0, INTEL_PORT_TV, Two), "ports that are not there");
        // The processor of the monitor
        SIM_DDC& d = Sim.Dvi[At].Ddc;
        d.There = true;
        for (int i = 0; i < 4; ++i) d.Answer[i] = (UCHAR)(0x11 * (i + 1));
        UCHAR Data[4] = { 0x51, 0x82, 0x01, 0x10 };
        static const ULONG Pins[] = { 0xC5020, 0xC501C, 0xC5024 };
        Check(Now[0].Bus == Pins[At] && NT_SUCCESS(IntelHwDdcWrite(&Dev, Now[0].Bus, Data, 4)) && d.Got.size() == 5, "DDC/CI write", Now[0].Bus);
        Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Now[0].Bus, FALSE, Data, 4)) && Data[0] == 0x11 && Data[3] == 0x44, "DDC/CI read", Data[0]);

        // Monitors that come and go. Looking for them must not look like one.
        ULONG Events, Fence;
        Check(IntelHwWatchMonitors(&Dev) && (Reg(0xC4030) >> (4 + At * 8) & 1) && !(Reg(0xC4004) >> (8 + At) & 1) && !(Reg(DEIMR) >> 21 & 1), "waits for monitors", Reg(0xC4004));
        IntelHwFindMonitors(&Dev, Now);
        Check(!SimLine() && !IntelHwHandleInterrupt(&Dev, &Events, &Fence), "looking is no event");
        Dev.MonitorEvents = 0;
        Sim.Dvi[At].Edid = NULL;
        Sim.Regs[0xC4030 / 4] |= 2u << (At * 8);
        SimRaise(0xC4000, 1u << (8 + At));
        Check(SimLine() && IntelHwHandleInterrupt(&Dev, &Events, &Fence) && Events == INTEL_HW_EVENT_MONITOR && Dev.MonitorEvents, "unplugged", Events);
        Check(!SimLine() && !(Reg(0xC4030) & 0x30303) && (Reg(0xC4030) >> (4 + At * 8) & 1) && Reg(0xC400C) && Reg(0x4400C) >> 31, "ready for the next one", Reg(0xC4030));
        Check((IntelHwSeenMonitors(&Dev) & 3) == (What & VGA ? 1u : 0u), "only VGA answers");
        Check((IntelHwFindMonitors(&Dev, Now) != 0) == ((What & VGA) != 0), "only VGA is left");
        SimRaise(0xC4000, 1u << 11);
        Check(SimLine() && IntelHwHandleInterrupt(&Dev, &Events, &Fence) && Events == INTEL_HW_EVENT_MONITOR && !SimLine(), "VGA event", Events);
        Stop();
    }
    if (Start(Chip, EMPTY_B | VGA))
    {
        Check(Dev.PipeCount == 2 && Dev.SdvoPort == 0xE1140, "port without a monitor", Dev.SdvoPort);
        Check(IntelHwFindMonitors(&Dev, Now) && !Now[0].Connected && Now[1].Connected, "only VGA");
        Sim.Dvi[0].Edid = Digital;
        Check(IntelHwFindMonitors(&Dev, Now) && Now[0].HasEdid, "plugged in later");
        Stop();
    }
    if (Chip != Laptop) return;
    for (int What : { (int)PANEL_A, (int)PANEL_B, (int)PANEL_DARK, PANEL_A | SPREAD, PANEL_B | WIDE, PANEL_A | OWN_C | VGA })
    {
        if (!Start(Chip, What)) continue;
        Check(Dev.Panel && Dev.PipeCount == 1 && Dev.MonitorPorts[0] == INTEL_PORT_PANEL, "only the panel");
        if (!Dev.Panel) continue;
        Check(Dev.Pipes[0].PipeB == (BOOLEAN)((What & PANEL_B) != 0), "pipe of the panel");
        const double Expected = What & PANEL_DARK ? 108000 : PanelReference * 109 / 4 / 28;
        Check(Near(Dev.PanelTiming.PixelClockKHz, Expected, 0.001), "its clock", Dev.PanelTiming.PixelClockKHz, Expected);
        for (UINT32 Scaling = 0; Scaling <= IGFX_SCALE_CENTER; ++Scaling) AllModes(0, INTEL_PORT_PANEL, What & PANEL_DARK ? Digital : NULL, Scaling);
        Check((Reg(DREF) >> 11 & 3) == (What & SPREAD ? 2u : 0u) && (Reg(DREF) >> 1 & 1) == (What & SPREAD ? 1u : 0u), "spread clock", Reg(DREF));
        Check(!Set(0, INTEL_PORT_VGA, With(Dev.PanelTiming)), "nothing else");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(!(Reg(PP) & 1) && !Light(), "panel off");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check((Reg(PP) & 1) && Light(), "panel on again");
        Stop();
    }
    // The board says that it has one, but nothing answers, even with power.
    Case = "panel that is missing";
    Prepare(Chip, PANEL_DARK | VGA);
    Sim.PanelEdid = NULL;
    Sim.PanelWakes = true;
    Check(NT_SUCCESS(SimStart(&Dev)) && !Dev.Panel && Dev.MonitorPorts[0] == INTEL_PORT_VGA && !(Reg(PP) & 1), "VGA instead");
    Stop();
}

static void Interrupt(ULONG Pipe, ULONG Expected)
{
    Sim.Time += 16667;
    SimRaise(0x44000, Dev.Pipes[Pipe].PipeB ? 1u << 15 : 1u << 7);
    ULONG Events = 0, Fence = 0;
    Check(SimLine() && IntelHwHandleInterrupt(&Dev, &Events, &Fence) && Events == Expected, "interrupt", Events, Expected);
    Check(!SimLine(), "interrupt is over");
}

static void Flips(USHORT Chip)
{
    if (!Start(Chip, VGA | OWN_B)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
    Check(Set(0, INTEL_PORT_DVI, m) && Set(1, INTEL_PORT_VGA, m), "modes");
    const ULONG a = Dev.VidMmApertureOffset + 0x400000, b = a + 0x301000, c = b + 0x301000;
    Show(0, a, m.Pitch);
    Show(1, c, m.Pitch);
    SimRaise(0x44000, 1u << 7);
    Check(!SimLine(), "nobody wants it yet");
    IntelHwEnableVSync(&Dev, TRUE);
    Check(!(Reg(DEIMR) >> 7 & 1) && !(Reg(DEIMR) >> 15 & 1), "source on");
    Interrupt(0, INTEL_HW_EVENT_VSYNC);
    Interrupt(1, INTEL_HW_EVENT_VSYNC2);
    Check(Dev.Pipes[0].Flip.Shown.Surface == a && Dev.Pipes[1].Flip.Shown.Surface == c, "pictures");

    // An immediate flip, and then work that draws into the picture that is still visible
    static INTEL_BLT Blt;
    memset(&Blt, 0, sizeof(Blt));
    Blt.Magic = INTEL_BLT_MAGIC;
    Blt.Count = 1;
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
        Check(Of(0, SURF) + Of(0, LIN) == (i & 1 ? a : b) && !Dev.Pipes[0].Flip.Held, "fast program", i);
    }
    IntelHwEnableVSync(&Dev, FALSE);
    for (int i = 0; i < 200 && Dev.Pipes[0].Flip.Watch; ++i) Interrupt(0, 0);
    Check(!Dev.Pipes[0].Flip.Watch && (Reg(DEIMR) >> 7 & 1) && (Reg(DEIMR) >> 15 & 1), "source off", Reg(DEIMR));
    // A stop must not leave work behind.
    IntelHwSetPrimarySurface(&Dev, 0, b, m.Pitch, TRUE);
    IntelHwSetPrimarySurface(&Dev, 0, a, m.Pitch, TRUE);
    Blt.Dst.Offset = b - Dev.VidMmApertureOffset;
    IntelHwSubmitBlt(&Dev, 1000, &Blt);
    IntelHwStopPipe(&Dev, 0);
    Check(Reg(0x2030) == Dev.RingTail, "nothing waits for a pipe that is off");
    IntelHwShowPrimary(&Dev, 1, FALSE);
    Check(!(Of(1, CNTR) >> 31), "hidden");
    IntelHwShowPrimary(&Dev, 1, TRUE);
    Check(Of(1, CNTR) >> 31 == 1 && Of(1, SURF) + Of(1, LIN) == c, "visible");
    // Another processor turned the interrupts off while this one was on its way.
    ULONG Events, Fence;
    IntelHwEnableVSync(&Dev, TRUE);
    SimRaise(0x44000, 1u << 15);
    const ULONG Enabled = Reg(0x4400C);
    Sim.Regs[0x4400C / 4] = 0;
    Check(!IntelHwHandleInterrupt(&Dev, &Events, &Fence) && !Reg(0x4400C), "stays off");
    Sim.Regs[0x4400C / 4] = Enabled;
    Stop();
}

static ULONG Batch, Forgets, Writes; // What RunRing saw of a stream
static ULONG Copied[8];              // And the last fill or copy in it

// Runs the ring as the chip would. Returns the last fence, and counts the rectangles.
static ULONG RunRing(ULONG From, ULONG* Rects, ULONG* Interrupts)
{
    ULONG Fence = 0, Lines = 0;
    bool Flushed = true;
    *Rects = *Interrupts = 0;
    Batch = Forgets = Writes = 0;
    for (ULONG At = From; At != Reg(0x2030);)
    {
        const ULONG* d = (const ULONG*)Dev.RingCpuBase + At / 4;
        const ULONG v = d[0];
        ULONG Length = 1;
        if (v >> 29 == 2)
        {
            Length = (v & 0xFF) + 2;
            const bool Copy = (v >> 22 & 0x7F) == 0x53;
            Check((v >> 22) == (Copy ? 0x153u : 0x150u) && Length == (Copy ? 8u : 6u) && d[4] >= Dev.VidMmApertureOffset, "command", v);
            memcpy(Copied, d, Length * sizeof(ULONG));
            ++*Rects;
            Flushed = false;
        }
        else if (v == 0x02000000) Flushed = true;
        else if (v == 0x02000022) { Check(!Batch, "forgets old state before the stream"); ++Forgets; }
        else if (v == 0x18800180)
        {
            Length = 2;
            Check(Forgets == 2 && Writes == 2, "nothing old left for the stream", Forgets, Writes);
            Batch = d[1];
            Flushed = false;
        }
        else if ((v & 0xFFFF00FF) == 0x7A000002)
        {
            // A write of 8 bytes to the status page
            Length = 4;
            const ULONG Offset = d[1] & 0xFF8, Kind = v >> 8 & 0xFF;
            Check((d[1] & 7) == 4 && (d[1] & ~0xFFFu) == StatusPage && (Kind >> 6 & 3) == 1, "write goes to the status page", d[1]);
            if (Kind == 0x60) { Check(Offset >= 0x400 && Offset % 128 == 0, "line of its own", Offset); Lines |= 1u << (Offset - 0x400) / 128; }
            else if (Kind == 0x40) { Check(Offset >= 0x100 && Offset < 0x400, "scratch", Offset); ++Writes; }
            else
            {
                Check((Kind & ~1u) == 0x54 && (Offset == 0x80 || Offset == 0x88), "fence", Kind, Offset);
                Check(Flushed, "fence before the flush");
                Dev.HwsCpuBase[Offset / 4] = d[2];
                Dev.HwsCpuBase[Offset / 4 + 1] = d[3];
                if (Offset == 0x80) Fence = d[2];
                if (Kind & 1) { Check(Lines == 0x3F, "interrupt that is early", Lines); ++*Interrupts; }
                Lines = 0;
            }
        }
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
    for (ULONG Fence = 1; Fence < 1000; ++Fence)
    {
        memset(&Blt, 0, sizeof(Blt));
        Blt.Magic = INTEL_BLT_MAGIC;
        const bool Stream = Fence % 3 == 0;
        if (Stream)
        {
            Blt.RenderOp = INTEL_RENDER_EXEC;
            Blt.ExecReady = 1;
            Blt.ExecAddress = 0x02345000 + Fence * 4096;
        }
        else
        {
            Blt.Count = Fence * 7 % (INTEL_BLT_MAX_RECTS + 1);
            Blt.Copy = Fence & 1 ? INTEL_BLT_COPY : 0;
            Blt.Dst.Pitch = Blt.Src.Pitch = 4096;
            Blt.Dst.Offset = 0x100000;
            Blt.Src.Offset = 0x900000;
            Blt.Dst.Tiled = Fence >> 1 & 1;
            Blt.Src.Tiled = Fence >> 2 & 1;
            for (ULONG i = 0; i < Blt.Count; ++i) { Blt.Rects[i].Right = i + 1; Blt.Rects[i].Bottom = 10; }
        }
        const ULONG Before = Reg(0x2030);
        const bool Nothing = Fence % 11 == 0;
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, Fence, Nothing ? NULL : &Blt)), "submit", Fence);
        Check(RunRing(Before, &Rects, &Interrupts) == Fence && Interrupts == 1, "fence", Fence, Interrupts);
        Check(Rects == (Nothing || Stream ? 0 : Blt.Count) && Batch == (Nothing || !Stream ? 0 : Blt.ExecAddress), "work", Rects, Batch);
        if (Rects)
        {
            // Bits 11 and 15 stand for tiles, and the pitch on that side is then in DWORDs.
            const ULONG First = (Blt.Copy ? 0x54F00006 : 0x54300004) | (Blt.Dst.Tiled ? 0x800 : 0) | (Blt.Copy && Blt.Src.Tiled ? 0x8000 : 0);
            Check(Copied[0] == First && (Copied[1] & 0xFFFF) == (Blt.Dst.Tiled ? 1024u : 4096u), "tiles of the target", Copied[0], Copied[1]);
            if (Blt.Copy) Check(Copied[6] == (Blt.Src.Tiled ? 1024u : 4096u), "tiles of the source", Copied[6]);
        }
        SimRaise(0x44010, 1u << 4);
        Check(SimLine() && IntelHwHandleInterrupt(&Dev, &Events, &Done) && Events == INTEL_HW_EVENT_FENCE && Done == Fence && !SimLine(), "fence reported", Done, Fence);
    }
    ULONG Before = Reg(0x2030);
    Check(NT_SUCCESS(IntelHwPreempt(&Dev, 77)), "preempt");
    RunRing(Before, &Rects, &Interrupts);
    SimRaise(0x44010, 1u << 4);
    Check(IntelHwHandleInterrupt(&Dev, &Events, &Done) && Events == INTEL_HW_EVENT_PREEMPT && Dev.ReportedPreempt == 77 && Done == 999, "preemption reported", Events, Done);
    Check(!IntelHwHandleInterrupt(&Dev, &Events, &Done), "interrupt of another device");
    Stop();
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
    void Remove(UINT32 Word)
    {
        for (UINT32 i = 0; i < n; ++i)
            if (Relocs[i].Word == Word) { memmove(Relocs + i, Relocs + i + 1, (n - i - 1) * sizeof(Relocs[0])); --n; return; }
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
        static const UINT32 Commands[] = {
            0x69040000,
            0x61010006, 1, 0, 1, 0, 0xFFFFF001, 1, 1,  // 1: where the tables and programs are
            0x78000005, 0, 0, 0, 0, 0, 0,              // 9: units
            0x78010004, 0, 0, 0, 0, 256,               // 16: binding tables
            0x60003F01, 8 | 8 << 10 | 8 << 20, 16 | 32 << 20, // 22: fences
            0x60010000, 0,                             // 25
            0x78080003, 0, 0, 0, 0,                    // 27: vertices
            0x78090001, 0, 0,                          // 32
            0x79000002, 0, 0x00FF00FF, 0,              // 35
            0x7B001004, 3, 0, 1, 0, 0,                 // 39
            0x02000000 };
        memcpy(Words, Commands, sizeof(Commands));
        Stream.Commands = RTL_NUMBER_OF(Commands);
        Stream.StateWords = 96;
        Gen4LayoutStream(&Stream, FALSE);
        State(0)[0] = 0x40;    // Where the programs start, with a number of registers in the low bits
        State(64)[0] = 0x82;
        State(128)[0] = 0xC1;
        State(256)[0] = 288;   // The only entry of the binding table
        Buffers[0].Size = 65536; Buffers[0].Writable = true;
        Buffers[1].Size = 4096;
        Reloc(3, IGFX_EXEC_STATE, 1);
        Reloc(5, 1, 1);
        Reloc(10, IGFX_EXEC_STATE, 0);
        Reloc(13, IGFX_EXEC_STATE, 64);
        Reloc(14, IGFX_EXEC_STATE, 128);
        Reloc(15, IGFX_EXEC_STATE, 192);
        Reloc(29, 1, 0);
        Reloc(30, 1, 0xFFF);
        Reloc(Stream.StateWord + 73, 0, 0, IGFX_EXEC_WRITE); // The picture
    }
    // Another base for the programs right before the drawing
    void NewBase()
    {
        memmove(Words + 47, Words + 39, 7 * 4);
        memcpy(Words + 39, Words + 1, 8 * 4);
        Stream.Commands += 8;
        --n; // The picture comes last.
        Reloc(41, IGFX_EXEC_STATE, 1);
        Reloc(43, 0, 1);
        Reloc(Stream.StateWord + 73, 0, 0, IGFX_EXEC_WRITE);
    }
    bool Passes()
    {
        Stream.Words = Words;
        Stream.Relocs = Relocs;
        Stream.RelocCount = n;
        Stream.Buffers = Buffers;
        Stream.BufferCount = 2;
        return Dev.Ops->FinishStream(&Dev, &Stream) != FALSE;
    }
};

static void Streams(USHORT Chip)
{
    if (!Start(Chip, VGA)) return;
#define REFUSED(What, ...) do { static DRAWING d; d = DRAWING(); __VA_ARGS__; Check(!d.Passes(), "refuses " What); } while (0)
#define ACCEPTED(What, ...) do { static DRAWING d; d = DRAWING(); __VA_ARGS__; Check(d.Passes(), What, d.Stream.BadWord); } while (0)
    ACCEPTED("a complete drawing");
    ACCEPTED("no vertices", d.At(30).Offset = 0);
    ACCEPTED("a program at the end of its buffer", d.State(64)[0] = 4096 - 64);
    const UINT32 S = 1024;
    // Addresses of programs
    REFUSED("a program past the end", d.State(0)[0] = 4096);
    REFUSED("setup past the end", d.State(64)[0] = 0xFFFFFFC0);
    REFUSED("pixels past the end", d.State(128)[0] = 0x7FFFFFC0);
    for (UINT32 i = 8; i <= 10; ++i) REFUSED("other pixels past the end", d.State(128)[i] = 4096);
    REFUSED("a program with an address of its own", d.State(64)[0] = 0; d.At(S + 73).Word = S + 16);
    REFUSED("no base for programs", d.Remove(5));
    REFUSED("programs in the tables", d.At(5).Buffer = IGFX_EXEC_STATE);
    REFUSED("programs from the middle", d.At(5).Offset = 65);
    REFUSED("programs in a buffer that does not exist", d.At(5).Buffer = 2);
    REFUSED("the base of the 4 series", d.Words[1] = 0x61010004);
    // The units were checked against the programs of before.
    REFUSED("new programs without new units", d.NewBase());
    // Vertices
    REFUSED("vertices without an end", d.Remove(30));
    REFUSED("an end in another buffer", d.At(30).Buffer = 0);
    REFUSED("vertices without a start", d.Remove(29));
    REFUSED("an end past the end", d.At(30).Offset = 4096);
    // The rest is as on Gen 4.
    REFUSED("tables somewhere else", d.At(3).Buffer = 1);
    REFUSED("another base for the surfaces", d.Words[2] = 0x1001);
    REFUSED("another base for the indirect objects", d.Words[4] = 0x1001);
    REFUSED("a drawing without units", for (UINT32 i = 9; i < 16; ++i) d.Words[i] = 0; for (UINT32 i : { 10, 13, 14, 15 }) d.Remove(i));
    REFUSED("a drawing without fences", for (UINT32 i = 22; i < 25; ++i) d.Words[i] = 0);
    REFUSED("a write to what is only read", d.At(29).Flags = IGFX_EXEC_WRITE);
    REFUSED("a drawing that is cut off", d.Stream.Commands = 43);
    static const UINT32 Bad[] = { 0x05000000, 0x18800100, 0x0A000000, 0x11000001, 0x10400002, 0x01000000, 0x03000000, 0x02000040, 0x70000000, 0x71000000,
        0x7C000000, 0x20000000, 0xE0000000, 0xFFFFFFFF, 0x7A004002, 0x7A004102 };
    for (UINT32 Command : Bad) REFUSED("other commands", d.Words[45] = Command);

    // Any damage to a single word: it must not crash, and what still passes has all its addresses in place
    static DRAWING d;
    srand(Chip);
    for (int i = 0; i < 50000; ++i)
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
        for (UINT32 Unit : { 0, 64, 128, 160, 164, 168 }) Good &= (d.State(Unit)[0] & ~63u) < 65536;
        Check(Good, "addresses of a damaged stream");
    }
    Stop();
}

static void Pointer(USHORT Chip)
{
    if (!Start(Chip, VGA | OWN_B)) return;
    const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(1024, 768));
    Check(Set(0, INTEL_PORT_DVI, m) && Set(1, INTEL_PORT_VGA, m), "modes");
    static ULONG Image[32 * 32];
    for (ULONG& i : Image) i = 0x80402010;
    DXGKARG_SETPOINTERSHAPE Shape = {};
    Shape.Flags.Color = 1;
    Shape.Width = Shape.Height = 32;
    Shape.Pitch = 128;
    Shape.pPixels = Image;
    for (int i = 0; i < 2; ++i)
    {
        Check(NT_SUCCESS(IntelHwSetPointerShape(&Dev, i, &Shape)) && NT_SUCCESS(IntelHwSetPointerPosition(&Dev, i, 100, 200, TRUE)), "pointer");
        Check((Cursor(i, 0) & 0x27) == 0x27 && Cursor(i, 8) == (200u << 16 | 100), "shown", Cursor(i, 0));
        const ULONG Base = Cursor(i, 4);
        Check(Base >= Dev.Pipes[i].CursorHwAddress && Base < Dev.VidMmApertureOffset, "image", Base);
        IntelHwSetPointerPosition(&Dev, i, -5, -6, TRUE);
        Check(Cursor(i, 8) == 0x80068005, "left of the screen", Cursor(i, 8));
    }
    Check(Cursor(0, 4) != Cursor(1, 4), "images of their own");
    IntelHwStopPipe(&Dev, 0);
    Check(!(Cursor(0, 0) & 0x27) && (Cursor(1, 0) & 0x27), "stops with its pipe");
    ULONG Gamma[256];
    for (ULONG i = 0; i < 256; ++i) Gamma[i] = (255 - i) * 0x010101;
    IntelHwSetGamma(&Dev, 1, Gamma);
    Check(Reg(0x4A800) == 0xFFFFFF && Reg(0x4A800 + 255 * 4) == 0, "colors");
    IntelHwKillPointer(&Dev);
    Check(!Cursor(1, 0) && !Cursor(1, 4), "off before a bug check");
    Stop();
}

static void Power(USHORT Chip)
{
    for (int What : { VGA | OWN_C, (int)PANEL_A, PANEL_B | SPREAD })
    {
        if ((What & (PANEL_A | PANEL_B)) && Chip != Laptop) continue;
        if (!Start(Chip, What)) continue;
        const bool Panel = !(What & VGA);
        const int b = Dev.Pipes[0].PipeB ? 1 : 0;
        const ULONG Port = Panel ? INTEL_PORT_PANEL : INTEL_PORT_DVI;
        const INTEL_DISPLAY_TIMING m = With(*IntelHwFindStandardTiming(800, 600));
        Check(Set(0, Port, m), "mode");
        if (!Panel) Check(Set(1, INTEL_PORT_VGA, m), "second mode");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        ULONG* Gtt = Table();
        const ULONG Entry = (Dev.VidMmApertureOffset >> 12) + 9, Bright = Light(), Delays = Reg(0xC7208);
        Gtt[Entry] = 0x55555001;
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(!Dev.Powered && !Reg(0x4400C) && !Reg(0x4401C) && !Reg(0xC400C), "asleep");
        Dark(b);
        NoFaults();
        ULONG Events, Fence;
        Check(!IntelHwHandleInterrupt(&Dev, &Events, &Fence), "no interrupts in sleep");
        memset(Sim.Regs, 0, sizeof(Sim.Regs));
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(Dev.Powered && Gtt[Entry] == 0x55555001 && Reg(0x2020) == Dev.SavedPgtblCtl, "page table is back");
        Check((Reg(0x203C) & 1) && Reg(0x2080) == StatusPage && Reg(0x209C) == 0x00400040 && Reg(0x4400C) >> 31 && Reg(0xC2020) == 1u << 29, "ring is back");
        if (Panel) Check(Reg(0xC7208) == Delays && LightMax() == 0x1234, "panel settings are back", Reg(0xC7208), LightMax());
        Check(Set(0, Port, m), "mode after sleep");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, Port, m);
        if (Panel) Check(Light() == Bright, "light after sleep", Light(), Bright);
        if (!Panel)
        {
            Check(Set(1, INTEL_PORT_VGA, m), "second mode after sleep");
            Show(1, Dev.VidMmApertureOffset, m.Pitch);
            CheckPicture(1, INTEL_PORT_VGA, m);
        }
        NoFaults();

        // The chip hangs.
        IntelHwSubmitBlt(&Dev, 42, NULL);
        const ULONG Resets = Dev.Resets;
        Check(NT_SUCCESS(Dev.Ops->Reset(&Dev)) && Dev.Resets == Resets + 1, "reset");
        Check(Sim.Resets.size() == 3 && Sim.Resets[0] == 1 && Sim.Resets[1] == 3 && Sim.Resets[2] == 0xFF, "render and then media", (double)Sim.Resets.size());
        Check(Dev.HwsCpuBase[0x20] == 42 && (Reg(0x203C) & 1) && Reg(0x2030) == Dev.RingTail, "work counts as done");
        Check(NT_SUCCESS(Dev.Ops->Restart(&Dev)), "restart");
        Show(0, Dev.VidMmApertureOffset, m.Pitch);
        CheckPicture(0, Port, m);
        if (!Panel) CheckPicture(1, INTEL_PORT_VGA, m);
        Check(NT_SUCCESS(IntelHwSubmitBlt(&Dev, 43, NULL)), "work again");
        Stop();
    }
}

static void Brightness(USHORT Chip)
{
    if (Chip != Laptop)
    {
        if (Start(Chip, VGA)) { Check(!IntelHwHasBacklight(&Dev), "no backlight"); Stop(); }
        return;
    }
    // Level from the processor, from the chipset, and upside down
    for (int Kind = 0; Kind < 3; ++Kind)
    {
        Prepare(Chip, PANEL_B);
        Case = Kind == 0 ? "light" : Kind == 1 ? "light from the chipset" : "light upside down";
        const ULONG Max = 0x1234;
        Sim.Regs[0x48254 / 4] = Kind == 1 ? 0 : 0x91A;
        if (Kind == 1) { Sim.Regs[0xC8254 / 4] |= 0x91A; Sim.Regs[0xC8250 / 4] |= 1u << 30; }
        if (Kind == 2) Sim.Regs[0xC8250 / 4] |= 1u << 29;
        auto Now2 = [&]() { return !(Reg(0xC8250) >> 31) ? 0 : Kind == 2 ? Max - Light() : Light(); };
        Check(NT_SUCCESS(SimStart(&Dev)) && IntelHwHasBacklight(&Dev), "backlight");
        UCHAR Percent = 0;
        Check(NT_SUCCESS(IntelHwGetBrightness(&Dev, &Percent)) && Percent >= 46 && Percent <= 50, "of the BIOS", Percent);
        const INTEL_DISPLAY_TIMING m = With(Dev.PanelTiming);
        Check(Set(0, INTEL_PORT_PANEL, m) && Near(Now2(), Max / 2, 0.02), "stays with the mode", Now2(), Max / 2);
        ULONG Last = 0;
        for (ULONG i = 0; i <= 100; ++i)
        {
            Check(NT_SUCCESS(IntelHwSetBrightness(&Dev, (UCHAR)i)) && Now2() > Last && LightMax() == Max, "brighter", i, Now2());
            Last = Now2();
            Check(NT_SUCCESS(IntelHwGetBrightness(&Dev, &Percent)) && Percent == i, "what was set", Percent, i);
        }
        Check(Last == Max && !NT_SUCCESS(IntelHwSetBrightness(&Dev, 101)), "all of it", Last, Max);
        IntelHwSetBrightness(&Dev, 30);
        const ULONG Low = Now2();
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(!Now2(), "dark", Now2());
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check(Now2() == Low, "the same after standby", Now2(), Low);
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        IntelHwSetBrightness(&Dev, 70);
        Check(!Now2(), "still dark", Now2());
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check(Near(Now2(), Max * 0.715, 0.02), "changed in standby", Now2(), Max * 0.715);
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(NT_SUCCESS(IntelHwSetBrightness(&Dev, 40)), "taken in sleep");
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Set(0, INTEL_PORT_PANEL, m);
        Check(Near(Now2(), Max * 0.43, 0.02), "changed in sleep", Now2(), Max * 0.43);
        Stop();
    }
}

static void Formulas()
{
    Case = "formulas";
    // Every clock that something can ask for
    static const struct { GEN5_CLOCK Kind; ULONG From, To, PMin, PMax; } Clocks[] =
        { { GEN5_CLOCK_MONITOR, 25000, 350000, 5, 80 }, { GEN5_CLOCK_PANEL, 25000, 112000, 28, 112 }, { GEN5_CLOCK_PANEL_DUAL, 80000, 224000, 14, 56 } };
    for (const auto& c : Clocks) for (ULONG k = c.From; k <= c.To; k += 250)
    {
        GEN3_PLL p;
        const bool Ok = Gen5FindPll(c.Kind, k, &p) != 0;
        Check(Ok, "clock", c.Kind, k);
        if (!Ok) continue;
        const double m = 5.0 * (p.M1 + 2) + p.M2 + 2, Vco = 120000 * m / (p.N + 2);
        Check(Near(Vco / (p.P1 * p.P2), k, 0.006) && p.P1 * p.P2 >= c.PMin && p.P1 * p.P2 <= c.PMax && Vco >= 1759000 && Vco <= 3511000, "exact clock", p.DotKHz, k);
    }
    Check(Gen5LaneClock(25) == 270000 && Gen5LaneClock(0) == 270000 && Gen5LaneClock(0x119) == 270000, "clock of a lane");
    GEN5_LINK l;
    Check(Gen5FindLink(148500, 24, 270000, &l) && l.Lanes == 2 && l.Bits == 24, "two lanes", l.Lanes);
    Check(Gen5FindLink(65000, 18, 270000, &l) && l.Lanes == 1, "one lane", l.Lanes);
    Check(Gen5FindLink(400000, 24, 270000, &l) && l.Lanes == 4 && l.Bits == 18, "fewer colors", l.Lanes, l.Bits);
    Check(!Gen5FindLink(500000, 24, 270000, &l), "too much");
    for (ULONG k = 25000; k < 340000; k += 1000)
        Check(Gen5FindLink(k, 24, 270000, &l) && l.DataN < 1u << 24 && l.LinkM < 1u << 24 && l.LinkN < 1u << 24 && (l.DataM & 0xFFFFFF) <= l.DataN, "numbers of the link", k);
}

int main(int Count, char**)
{
    SimReset(Desktop);
    Sim.Verbose = Count > 1;
    SimMakeEdid(Analog, false);
    SimMakeEdid(Digital, true);
    Formulas();
    for (USHORT Chip : { Desktop, Laptop })
    {
        Startup(Chip);
        Outputs(Chip);
        Flips(Chip);
        Ring(Chip);
        Streams(Chip);
        Pointer(Chip);
        Power(Chip);
        Brightness(Chip);
    }
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
