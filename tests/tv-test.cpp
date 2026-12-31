// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Composite video, S-Video and component video against the simulated PC of sim.cpp: finding the
// cable, the modes, and what the encoders are told. The expected numbers come from the TV standards.
// Also the modes from an EDID, DDC/CI, and what fri915-panel.exe can change: the picture on the TV, the user's own modes and power saving.
// Build it with tv-test.cmd. -v shows the messages of the driver.
#include "sim.h"
#include "gen3_tv.hxx"
#include "gen3_dimming.hxx"
#include "intel_gamma.hxx"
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

static bool Has(const INTEL_MODES& m, ULONG w, ULONG h)
{
    for (ULONG i = 0; i < m.Count; ++i) if (m.List[i].HActive == w && m.List[i].VActive == h) return true;
    return false;
}

// Decodes a PLL of these chips: 96 MHz reference
static double PllKHz(ULONG Dpll, ULONG Fp, double Reference)
{
    const ULONG n = Fp >> 16 & 63, m1 = Fp >> 8 & 63, m2 = Fp & 63, p2 = Dpll >> 24 & 1 ? 5 : 10;
    ULONG p1 = 1;
    while (p1 < 8 && !(Dpll >> (15 + p1) & 1)) ++p1;
    return Reference * (5 * (m1 + 2) + m2 + 2) / (n + 2) / (p1 * p2);
}

static const USHORT TvChips[] = { PCI_DEVICE_ID_INTEL_915GM, PCI_DEVICE_ID_INTEL_945GM, PCI_DEVICE_ID_INTEL_945GME };
static const ULONG Pins[] = { 0, 1, 6, 7 }; // Loads for each cable: A, B and C, all
static const char* const Cables[] = { "nothing", "composite", "S-Video", "component" };

struct SIGNAL { double Lines, Fields; bool Wide, Progressive; ULONG Total; };
static const SIGNAL Signals[4][2] = // By Dev.TvComponent, 60 Hz and 50 Hz. Lines per second and per frame.
{
    { { 15734.27, 59.94, false, false, 525 }, { 15625, 50, false, false, 625 } },
    { { 31468.53, 59.94, false, true, 525 }, { 31250, 50, false, true, 625 } },
    { { 45000, 60, true, true, 750 }, { 37500, 50, true, true, 750 } },
    { { 33750, 60, true, false, 1125 }, { 28125, 50, true, false, 1125 } },
};

// What the TV would get from the encoder in the chip
static void CheckChip(ULONG Cable, ULONG Format, ULONG Component, bool PipeB, const INTEL_DISPLAY_TIMING& m)
{
    const bool Pal = Format >= INTEL_TV_PAL, Yuv = Cable == INTEL_TV_COMPONENT;
    const SIGNAL& e = Signals[Yuv ? Component : 0][Pal];
    const ULONG c = Reg(0x68000);
    Check(c >> 31 == 1, "encoder on");
    Check((c >> 30 & 1) == (ULONG)PipeB, "pipe of the encoder");
    Check((c >> 28 & 3) == (Cable == INTEL_TV_COMPOSITE ? 0u : Cable == INTEL_TV_SVIDEO ? 1u : 2u), "kind of output", c);
    Check((c & 7) == 0, "test mode off");
    Check((c >> 17 & 1) == (ULONG)e.Progressive, "progressive");
    Check((c >> 21 & 1) == (ULONG)e.Wide, "three-level sync");
    Check((c >> 16 & 1) == (ULONG)(Pal && !Yuv), "PAL burst");
    Check(!(Sim.TvAtPipe >> 31), "pipe on before the encoder");
    Check((Reg(0x68004) & 0x8F000080) == 0, "converters measure nothing", Reg(0x68004));

    // The clock of the encoder, and how many of its cycles make a sample
    const ULONG Dpll = Reg(PipeB ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A), Fp = Reg(PipeB ? INTEL_REG_FPB0 : INTEL_REG_FPA0);
    const double Clock = PllKHz(Dpll, Fp, 96000) * 1000, Exact = e.Wide ? 148.5e6 : 108e6;
    Check(Near(Clock, Exact, 0.006), "clock", Clock, Exact);
    Check((Dpll >> 13 & 3) == 0, "clock from the board");
    const ULONG Samples = c >> 18 & 3;
    Check(Samples == (e.Wide ? 1u : e.Progressive ? 0u : 3u), "samples", Samples);
    const ULONG Total = (Reg(0x68030) & 0xFFFF) + 1;
    const double Lines = Exact / (e.Wide ? 2 : 4) / Total;
    // 480i and 480p count 858 or 1716 samples of 27 MHz, 576 has 864 or 1728.
    Check(Near(Lines, e.Lines, 0.0002) || Near(Lines * 2, e.Lines, 0.0002) || Near(Lines / 2, e.Lines, 0.0002), "lines per second", Lines, e.Lines);

    // Where the picture is, inside of what the signal has
    const ULONG Pos = Reg(0x68070), Size = Reg(0x68074), Blank = Reg(0x68038);
    const ULONG Width = (Blank & 0xFFFF) - (Blank >> 16), Height = (Reg(0x6803C) >> 16 & 0x7FF) * (e.Progressive ? 1 : 2);
    const ULONG x = Pos >> 16, y = Pos & 0xFFFF, w = Size >> 16, h = Size & 0xFFFF;
    Check(x + w <= Width && w > Width / 2, "width of the picture", w, Width);
    Check(y + h <= Height + 2 && h > Height / 2, "height of the picture", h, Height);
    Check(abs((int)(2 * x + w) - (int)Width) <= 2, "picture in the middle", x, w);
    if (e.Wide && m.HActive <= 1024) Check(Near((double)w / h, (double)m.HActive / m.VActive, 0.02), "shape of the picture", w, h);
    if (m.HActive > 1024) Check(w == m.HActive && h <= m.VActive && (Reg(0x68080) >> 29 & 1), "long lines go out as they are", w, h);
    else Check(!(Reg(0x68080) >> 29 & 1), "scaler");
    Check(Reg(0x68080) >> 31 == 1, "automatic scaling");

    // Color
    const ULONG Carrier = Reg(0x68060), Two = Reg(0x68064), Three = Reg(0x68068);
    if (Yuv) Check(!Carrier && !Two && !Three && !Reg(0x68034) && !Reg(0x68048), "no color carrier");
    else
    {
        const double Size2 = Two >> 16, Step2 = Two & 0x7FFF, Size3 = Three >> 16, Step3 = Three & 0x7FFF;
        const double Fraction = (Step2 + (Carrier >> 29 & 1 ? Step3 / Size3 : 0)) / Size2;
        const double Hz = 108e6 * ((Carrier & 0xFFF) + Fraction) / 4096, Wanted = Pal ? 4433618.75 : 3579545.45;
        Check(fabs(Hz - Wanted) < 1, "color carrier", Hz, Wanted);
        Check((Carrier >> 30) == 3, "carrier steps");
        Check((Carrier >> 24 & 3) == (Pal ? 2u : 1u), "carrier reset", Carrier >> 24 & 3);
        Check(Reg(0x68034) >> 31 == 1, "burst");
        // Black is above blank only where the standard has that.
        const ULONG Level = Reg(0x6802C), Black = Level >> 16 & 0x1FF, Low = Level & 0x1FF;
        Check(Format == INTEL_TV_NTSC_M ? Black > Low : Black == Low, "black", Black, Low);
    }
    // The pipe has the size of the mode, in both of its registers.
    const ULONG Source = Reg(PipeB ? INTEL_REG_PIPEBSRC : INTEL_REG_PIPEASRC), H = Reg(PipeB ? INTEL_REG_HTOTAL_B : INTEL_REG_HTOTAL_A);
    Check(Source == ((m.HActive - 1) << 16 | (m.VActive - 1)) && (H & 0xFFFF) == m.HActive - 1, "size of the pipe");
    Check(Reg(0x68100) != 0 && Reg(0x68100) == Reg(0x68200) && Reg(0x68300) == Reg(0x68400) && Reg(0x68300 + 42 * 4) != 0, "filters");
}

static bool Set(ULONG Pipe, ULONG Ports, const INTEL_DISPLAY_TIMING& m) { return NT_SUCCESS(IntelHwSetMode(&Dev, Pipe, Ports, &m)); }

static void ChipSignals()
{
    for (USHORT Chip : TvChips) for (ULONG Cable = 1; Cable < 4; ++Cable)
        for (ULONG Format = 0; Format < 4; ++Format) for (ULONG Component = 0; Component < 4; ++Component)
        {
            char Name[100];
            sprintf_s(Name, "chip %04X, %s, format %lu, component %lu", Chip, Cables[Cable], Format, Component);
            Case = Name;
            SimReset(Chip);
            Sim.Vga = Analog;
            Sim.TvPins = Pins[Cable];
            Check(NT_SUCCESS(SimStart(&Dev)), "start");
            Dev.TvFormat = Format;
            Dev.TvComponent = Component;
            Check(Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_TV && Dev.MonitorPorts[1] == INTEL_PORT_VGA, "ports");
            Check(!IntelCanClone(&Dev), "no clone");
            // As from the BIOS: VGA from pipe A
            Sim.Regs[INTEL_REG_PIPEACONF / 4] = 1u << 31;
            Sim.Regs[INTEL_REG_DPLL_A / 4] = 1u << 31;
            IntelHwFindMonitors(&Dev, Now);
            Check(Now[0].Connected && Now[0].Cable == Cable && Now[1].Connected && Now[1].HasEdid, "monitors", Now[0].Cable);
            INTEL_MODES Modes;
            IntelHwSetupModes(&Dev, 0, NULL, &Modes);
            const SIGNAL& e = Signals[Cable == INTEL_TV_COMPONENT ? Component : 0][Format >= INTEL_TV_PAL];
            Check(Has(Modes, 640, 480) && Has(Modes, 800, 600), "small modes");
            Check(Has(Modes, 1280, 720) == (e.Wide && e.Progressive), "1280x720");
            ULONG Preferred = 0;
            for (ULONG i = 0; i < Modes.Count; ++i)
            {
                const INTEL_DISPLAY_TIMING& m = Modes.List[i];
                Preferred += m.Preferred;
                Check(Near(1000.0 * m.PixelClockKHz / m.HTotal / m.VTotal, e.Fields, 0.0005), "refresh rate", 1000.0 * m.PixelClockKHz / m.HTotal / m.VTotal, e.Fields);
                const bool Ok = Set(0, INTEL_PORT_TV, m);
                Check(Ok, "mode", m.HActive, m.VActive);
                if (Ok) CheckChip(Cable, Format, Component, Dev.Pipes[0].PipeB != 0, m);
            }
            Check(Preferred == 1, "one preferred mode", Preferred);
            // The other picture on VGA
            const INTEL_DISPLAY_TIMING* v = IntelHwFindStandardTiming(1024, 768);
            INTEL_DISPLAY_TIMING Second = *v;
            Second.Pitch = 4096;
            Second.BitsPerPixel = 32;
            const ULONG Before = Reg(0x68000);
            Check(Set(1, INTEL_PORT_VGA, Second), "VGA beside it");
            Check(Reg(0x68000) == Before && (Reg(INTEL_REG_ADPA) >> 30) == 3, "TV goes on");
            Check(!Set(1, INTEL_PORT_TV | INTEL_PORT_VGA, Second), "no clone in one pipe");
            // Off and on again, like the power saving of Windows
            IntelHwSetOutput(&Dev, INTEL_PORT_TV, FALSE);
            Check(!(Reg(0x68000) >> 31) && (Reg(INTEL_REG_ADPA) >> 31), "TV off");
            IntelHwSetOutput(&Dev, INTEL_PORT_TV, TRUE);
            Check(Reg(0x68000) == Before, "TV back");
            // Sleep takes all registers.
            IntelHwSetPower(&Dev, FALSE, FALSE);
            Check(IntelHwSeenMonitors(&Dev) >> 2 == 0, "no look during sleep");
            for (ULONG i = 0x68000 / 4; i < 0x69000 / 4; ++i) Sim.Regs[i] = 0;
            Sim.Regs[INTEL_REG_PIPEACONF / 4] = Sim.Regs[INTEL_REG_PIPEBCONF / 4] = Sim.Regs[INTEL_REG_DPLL_A / 4] = Sim.Regs[INTEL_REG_DPLL_B / 4] = 0;
            IntelHwSetPower(&Dev, TRUE, FALSE);
            Check(Set(0, INTEL_PORT_TV, Modes.List[0]), "mode after sleep");
            CheckChip(Cable, Format, Component, Dev.Pipes[0].PipeB != 0, Modes.List[0]);
            NoFaults();
        }
}

static void Plugging()
{
    Case = "plugging";
    SimReset(PCI_DEVICE_ID_INTEL_945GM);
    Sim.Vga = Analog;
    SimStart(&Dev);
    Sim.Regs[INTEL_REG_PIPEACONF / 4] = 1u << 31;
    Sim.Regs[INTEL_REG_DPLL_A / 4] = 1u << 31;
    IntelHwFindMonitors(&Dev, Now);
    Check(!Now[0].Connected && Now[1].Connected, "no TV yet");
    const ULONG None = IntelHwSeenMonitors(&Dev);
    ULONG Last = None;
    for (ULONG Cable = 3; Cable >= 1; --Cable)
    {
        Case = std::string("plugging ") + Cables[Cable];
        Sim.TvPins = Pins[Cable];
        Sim.TvBounce = 2; // Only one contact at first
        const ULONG Seen = IntelHwSeenMonitors(&Dev);
        Check(Seen != Last && Seen != None, "seen", Seen, Last);
        IntelHwFindMonitors(&Dev, Now);
        Check(Now[0].Connected && Now[0].Cable == Cable, "found", Now[0].Cable, Cable);
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 0, NULL, &Modes);
        Check(Set(0, INTEL_PORT_TV, Modes.List[1]), "mode");
        const ULONG Control = Reg(0x68000);
        for (int i = 0; i < 3; ++i) Check(IntelHwSeenMonitors(&Dev) == Seen, "still there");
        Check(Reg(0x68000) == Control && !(Reg(0x68004) & 0x0F000000), "picture goes on during the look");
        // Another cable in the same socket has to count as a change, by way of nothing.
        Sim.TvPins = 0;
        Check(IntelHwSeenMonitors(&Dev) == None, "gone");
        IntelHwSetOutput(&Dev, INTEL_PORT_TV, FALSE);
        Last = None;
    }
    NoFaults();

    Case = "BIOS picture on the TV";
    SimReset(PCI_DEVICE_ID_INTEL_945GM);
    Sim.TvPins = Pins[2];
    Sim.Regs[INTEL_REG_PIPEACONF / 4] = Sim.Regs[INTEL_REG_DPLL_A / 4] = 1u << 31;
    Sim.Regs[0x68000 / 4] = 1u << 31 | 1u << 28;
    SimStart(&Dev);
    IntelHwFindMonitors(&Dev, Now);
    Check(Now[0].Connected && Now[0].Cable == INTEL_TV_SVIDEO, "found", Now[0].Cable);
    NoFaults();
}

static UCHAR Rom[0x10000];
static void MakeRom(int Kind) // 0: no list, 1: TV with a connector, 2: TV entry without, 3: no TV entry
{
    memset(Rom, 0, sizeof(Rom));
    UCHAR* v = Rom + 0x5000;
    memcpy(v, "$VBT 945GM", 10);
    v[28] = 48;
    UCHAR* b = v + 48;
    memcpy(b, "BIOS_DATA_BLOCK", 15);
    b[18] = 22;
    UCHAR* p = b + 22;
    *p = 1; p[1] = 5; p += 8; // Another block first
    p[0] = 2;
    const int Length = 5 + 3 * 33;
    p[1] = Length;
    p[7] = Kind ? 33 : 0;
    UCHAR* d = p + 8;
    d[2] = 0x22; d[3] = 0x10; // A panel
    if (Kind == 1 || Kind == 2) { d[33 + 2] = 0x09; d[33 + 3] = 0x10; }
    if (Kind == 1) d[33 + 14] = 0x20;
    const ULONG Size = (ULONG)(p + 3 + Length - b);
    b[20] = (UCHAR)Size; b[21] = (UCHAR)(Size >> 8);
}

static void Boards()
{
    static const bool Expected[] = { true, true, false, false };
    for (int Kind = 0; Kind < 4; ++Kind)
    {
        Case = "BIOS table " + std::to_string(Kind);
        MakeRom(Kind);
        Check((Gen3BiosHasTv(Rom, sizeof(Rom)) != 0) == Expected[Kind], "socket");
        SimReset(PCI_DEVICE_ID_INTEL_945GM);
        Sim.Rom = Rom;
        Sim.Vga = Analog;
        SimStart(&Dev);
        Check(Dev.Tv == (Expected[Kind] ? INTEL_TV_CHIP : INTEL_TV_NOWHERE) && Dev.PipeCount == (Expected[Kind] ? 2u : 1u), "ports");
        NoFaults();
    }
    Case = "broken BIOS table";
    MakeRom(1);
    // Whatever is in there, it must not be read past its end.
    srand(915);
    for (int i = 0; i < 200000; ++i)
    {
        UCHAR Bad[512];
        const ULONG Size = 40 + rand() % 400;
        memcpy(Bad, Rom + 0x5000, sizeof(Bad));
        for (int k = 0; k < 6; ++k) Bad[4 + rand() % 200] = (UCHAR)rand();
        UCHAR* Exact = (UCHAR*)malloc(Size);
        memcpy(Exact, Bad, Size);
        Gen3BiosHasTv(Exact, Size);
        free(Exact);
    }
    Check(true, "survived");
    Case = "encoder turned off in the chip";
    SimReset(PCI_DEVICE_ID_INTEL_915GM);
    Sim.TvFused = true;
    Sim.Vga = Analog;
    SimStart(&Dev);
    Check(Dev.Tv == INTEL_TV_NOWHERE && Dev.PipeCount == 1 && Dev.MonitorPorts[0] == INTEL_PORT_VGA, "ports");
    NoFaults();
}

// The BIOS shows its picture on the panel, from pipe B.
static void LightPanel(bool Pineview)
{
    Sim.PanelEdid = Digital;
    Sim.Regs[INTEL_REG_LVDS / 4] = 1u << 31 | 1u << 30 | 3u << 8;
    Sim.Regs[INTEL_REG_PP_CONTROL / 4] = 1;
    Sim.Regs[INTEL_REG_PIPEBCONF / 4] = 1u << 31;
    Sim.Regs[INTEL_REG_DPLL_B / 4] = 1u << 31 | 2u << 26 | 1u << (Pineview ? 16 : 17);
    Sim.Regs[INTEL_REG_FPB0 / 4] = Pineview ? 1u << 19 | 55 : 0x21207;
    const INTEL_DISPLAY_TIMING* p = IntelHwFindStandardTiming(1024, 768);
    Sim.Regs[INTEL_REG_HTOTAL_B / 4] = (p->HTotal - 1) << 16 | (p->HActive - 1);
    Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 1] = Sim.Regs[INTEL_REG_HTOTAL_B / 4];
    Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 2] = (p->HSyncEnd - 1) << 16 | (p->HSyncStart - 1);
    Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 3] = (p->VTotal - 1) << 16 | (p->VActive - 1);
    Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 4] = Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 3];
    Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 5] = (p->VSyncEnd - 1) << 16 | (p->VSyncStart - 1);
}

static void Laptop()
{
    for (USHORT Chip : TvChips)
    {
        Case = "laptop";
        SimReset(Chip);
        Sim.TvPins = Pins[2];
        LightPanel(false);
        SimStart(&Dev);
        Check(Dev.Panel && Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_PANEL && Dev.MonitorPorts[1] == INTEL_PORT_TV,
              "ports", Dev.MonitorPorts[0], Dev.MonitorPorts[1]);
        if (!Dev.Panel || Dev.PipeCount < 2) continue;
        Check(Dev.Pipes[0].PipeB && !Dev.Pipes[1].PipeB, "pipes");
        IntelHwFindMonitors(&Dev, Now);
        Check(Now[0].Connected && !Now[0].Cable && Now[1].Connected && Now[1].Cable == INTEL_TV_SVIDEO, "monitors");
        INTEL_DISPLAY_TIMING m = Dev.PanelTiming;
        m.Pitch = 4096;
        m.BitsPerPixel = 32;
        Check(Set(0, INTEL_PORT_PANEL, m), "panel");
        Check(!Set(1, INTEL_PORT_PANEL, m), "the other pipe cannot feed it");
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 1, NULL, &Modes);
        Check(Has(Modes, 800, 600) && !Has(Modes, 1280, 720), "modes of the TV");
        const ULONG Lvds = Reg(INTEL_REG_LVDS), Clock = Reg(INTEL_REG_DPLL_B);
        Check(Set(1, INTEL_PORT_TV, Modes.List[1]), "TV");
        CheckChip(INTEL_TV_SVIDEO, 0, 0, false, Modes.List[1]);
        Check(Reg(INTEL_REG_LVDS) == Lvds && Reg(INTEL_REG_DPLL_B) == Clock && (Reg(INTEL_REG_PIPEBCONF) >> 31) && (Reg(INTEL_REG_PP_CONTROL) & 1), "panel goes on");
        IntelHwStopPipe(&Dev, 1);
        Check(!(Reg(0x68000) >> 31) && !(Reg(INTEL_REG_PIPEACONF) >> 31) && (Reg(INTEL_REG_PP_CONTROL) & 1), "only the TV stops");
        Check(Set(1, INTEL_PORT_TV, Modes.List[0]), "TV again");
        IntelHwStopPipe(&Dev, 0);
        Check((Reg(0x68000) >> 31) && !(Reg(INTEL_REG_PP_CONTROL) & 1), "only the panel stops");
        NoFaults();
    }
}

// A card with TV outputs. Bits: composite 2, S-Video 3, component 4.
static void Card(USHORT Chip, USHORT Output, ULONG Cable, ULONG Format, ULONG Component, bool Old, bool Stall)
{
    char Name[120];
    sprintf_s(Name, "card in %04X, %s, format %lu, component %lu%s%s", Chip, Cables[Cable], Format, Component, Old ? ", old" : "", Stall ? ", stall" : "");
    Case = Name;
    SimReset(Chip);
    SIM_SDVO& e = Sim.Sdvo[0];
    e.There = true;
    e.Outputs = 0x1C;
    e.Attached = Output;
    e.Formats = 0x0BFFFFFF; // The color systems, 1080i as 23 and 25
    e.Formats2 = Old ? 0 : 0xE0;
    e.Formats3 = Old ? 0 : 0x07;
    if (Old) e.Formats &= 0xFFFFF;
    e.Stall = Stall;
    Sim.Vga = Analog;
    Check(NT_SUCCESS(SimStart(&Dev)), "start");
    Dev.TvFormat = Format;
    Dev.TvComponent = Component;
    Check(Dev.Tv == INTEL_TV_SDVO && !IntelHasDvi(&Dev) && Dev.PipeCount == 2 && Dev.MonitorPorts[0] == INTEL_PORT_TV, "ports");
    IntelHwFindMonitors(&Dev, Now);
    Check(Now[0].Connected && Now[0].Cable == Cable && Now[1].Connected, "monitors", Now[0].Cable);
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, 0, NULL, &Modes);
    Check(Modes.Count > 0, "modes");
    const bool Yuv = Cable == INTEL_TV_COMPONENT;
    const ULONG Used = Old ? 0 : Component;
    static const int Yuvs[4][2] = { { 40, 41 }, { 39, 42 }, { 37, 38 }, { 25, 23 } }, Colors[] = { 0, 1, 3, 3 };
    // The new card knows SECAM D and L, the old one none.
    if (Old) e.Formats &= ~0x3F000u;
    else e.Formats = (e.Formats & ~0x3F000u) | 1 << 13 | 1 << 17;
    const int Wanted = Format == INTEL_TV_SECAM && !Yuv && !Old ? 13 : Yuv && !Old ? Yuvs[Used][Format >= INTEL_TV_PAL] : Colors[Format];
    for (ULONG i = 0; i < Modes.Count; ++i)
    {
        const INTEL_DISPLAY_TIMING& m = Modes.List[i];
        e.HasInput = e.HasOutput = false;
        const bool Ok = Set(0, INTEL_PORT_TV, m);
        Check(Ok, "mode", m.HActive, m.VActive);
        if (!Ok) continue;
        Check(e.Format[Wanted / 8] == 1 << Wanted % 8, "signal", Wanted);
        Check(e.ActiveOutputs == Output && e.Map == Output && e.TargetOutput == Output, "output", e.ActiveOutputs, Output);
        Check(e.HasInput && !memcmp(e.Input, e.Preferred, 16), "input timing is the one that it wants");
        Check(e.HasOutput && (ULONG)(e.Output[2] | (e.Output[4] & 0xF0) << 4) == m.HActive && (ULONG)(e.Output[5] | (e.Output[7] & 0xF0) << 4) == m.VActive, "output timing");
        const ULONG Port = Reg(INTEL_REG_SDVOB), Dpll = Reg(INTEL_REG_DPLL_A);
        Check((Port >> 31) && (Port >> 29 & 1) == (ULONG)Stall, "port", Port);
        // The encoder sends the clock, and the PLL gives it back as it is.
        const ULONG Times = e.Rate == 8 ? 4 : e.Rate; // 8 stands for four times
        const double Wire = (e.Preferred[0] | e.Preferred[1] << 8) * 10.0 * Times, Out = PllKHz(Dpll, Reg(INTEL_REG_FPA0), Wire);
        Check((Dpll >> 13 & 3) == 2 && (Dpll >> 30 & 1), "clock comes from the encoder");
        Check(Near(Out, Wire, 0.0001), "PLL", Out, Wire);
        Check(Wire >= 100000 && Wire <= 200000, "speed of the link", Wire);
        const ULONG Multiplier = Chip == PCI_DEVICE_ID_INTEL_915G ? (Port >> 23 & 7) + 1 : (Dpll >> 4 & 15) + 1;
        Check(Multiplier == Times, "multiplier", Multiplier, Times);
        Check((Reg(INTEL_REG_HTOTAL_A) >> 16) + 1 == m.HActive + 200 && (Reg(INTEL_REG_VTOTAL_A) >> 16) + 1 == m.VActive + 45, "timing of the pipe");
        for (int k = 0; k < 2; ++k) Check((IntelHwSeenMonitors(&Dev) & 2u << Cable) != 0, "still there");
    }
    // The link has to go on, because the pipe has its clock from there.
    IntelHwSetOutput(&Dev, INTEL_PORT_TV, FALSE);
    Check(!e.ActiveOutputs && (Reg(INTEL_REG_SDVOB) >> 31), "off");
    IntelHwSetOutput(&Dev, INTEL_PORT_TV, TRUE);
    Check(e.ActiveOutputs == Output, "on");
    e.Attached = 0;
    IntelHwFindMonitors(&Dev, Now);
    Check(!Now[0].Connected && Now[1].Connected, "gone");
    NoFaults();
}

static void Cards()
{
    static const USHORT Chips[] = { PCI_DEVICE_ID_INTEL_915G, PCI_DEVICE_ID_INTEL_945G, PCI_DEVICE_ID_INTEL_Q35_D };
    static const USHORT Outputs[] = { 0, 4, 8, 16 };
    for (USHORT Chip : Chips) for (ULONG Cable = 1; Cable < 4; ++Cable) for (ULONG Format = 0; Format < 4; ++Format)
        for (ULONG Component = 0; Component < (Cable == INTEL_TV_COMPONENT ? 4u : 1u); ++Component)
            for (int k = 0; k < 4; ++k) Card(Chip, Outputs[Cable], Cable, Format, Component, (k & 1) != 0, (k & 2) != 0);

    Case = "card that wants another size";
    SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
    Sim.Sdvo[0].There = Sim.Sdvo[0].OddSize = true;
    Sim.Sdvo[0].Outputs = 0x0C;
    Sim.Sdvo[0].Attached = 8;
    Sim.Sdvo[0].Formats = 0xF;
    Sim.Vga = Analog;
    SimStart(&Dev);
    IntelHwFindMonitors(&Dev, Now);
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, 0, NULL, &Modes);
    Check(!Set(0, INTEL_PORT_TV, Modes.List[0]), "refused");
    IntelHwSetupModes(&Dev, 1, Now[1].Edid, &Modes);
    Check(Set(1, INTEL_PORT_VGA, Modes.List[0]), "VGA works");
    NoFaults();

    // Cards with DVI and a TV output: what is connected decides, and DVI if nothing is.
    static const struct { USHORT Attached; bool Dvi; } Both[] = { { 0, true }, { 1, true }, { 8, false }, { 9, true } };
    for (const auto& b : Both)
    {
        Case = "card with DVI and S-Video, attached " + std::to_string(b.Attached);
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        Sim.Sdvo[0].There = true;
        Sim.Sdvo[0].Outputs = 9;
        Sim.Sdvo[0].Attached = b.Attached;
        Sim.Sdvo[0].Formats = 0xF;
        if (b.Attached & 1) Sim.Sdvo[0].Edid = Digital;
        Sim.Vga = Analog;
        SimStart(&Dev);
        Check(IntelHasDvi(&Dev) == b.Dvi && Dev.MonitorPorts[0] == (b.Dvi ? INTEL_PORT_DVI : INTEL_PORT_TV), "port", Dev.MonitorPorts[0]);
        NoFaults();
    }
    // Two cards
    for (int k = 0; k < 4; ++k)
    {
        Case = "two cards " + std::to_string(k);
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        Sim.Sdvo[0].There = Sim.Sdvo[1].There = true;
        Sim.Sdvo[0].Outputs = 8;
        Sim.Sdvo[1].Outputs = 1;
        if (k & 1) Sim.Sdvo[0].Attached = 8;
        if (k & 2) { Sim.Sdvo[1].Attached = 1; Sim.Sdvo[1].Edid = Digital; }
        SimStart(&Dev);
        const bool Tv = k == 1 || k == 0; // Without anything the first one
        Check((Dev.Tv == INTEL_TV_SDVO) == Tv && Dev.SdvoPort == (Tv ? INTEL_REG_SDVOB : INTEL_REG_SDVOC), "port", Dev.SdvoPort);
        NoFaults();
    }
}

// Size, position and colors, in the chip
static void ChipPicture()
{
    for (ULONG Cable = 1; Cable < 4; ++Cable) for (ULONG Component = 0; Component < (Cable == INTEL_TV_COMPONENT ? 4u : 1u); ++Component)
    {
        Case = std::string("picture ") + Cables[Cable] + " " + std::to_string(Component);
        SimReset(PCI_DEVICE_ID_INTEL_945GM);
        Sim.TvPins = Pins[Cable];
        SimStart(&Dev);
        Sim.Regs[INTEL_REG_PIPEACONF / 4] = Sim.Regs[INTEL_REG_DPLL_A / 4] = 1u << 31;
        IntelHwFindMonitors(&Dev, Now);
        IGFX_TV_SETTINGS p = { INTEL_TV_PAL, Component };
        Check(IntelHwSetTv(&Dev, &p), "usual settings");
        Check(IntelHwTvControls(&Dev) == (IGFX_TV_SIZE | IGFX_TV_POSITION | IGFX_TV_BRIGHTNESS | IGFX_TV_CONTRAST | IGFX_TV_SATURATION), "controls");
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 0, NULL, &Modes);
        const INTEL_DISPLAY_TIMING m = Modes.List[1]; // 800x600
        Check(Set(0, INTEL_PORT_TV, m), "mode");
        const ULONG Blank = Reg(0x68038), FullX = (Blank & 0xFFFF) - (Blank >> 16);
        const ULONG FullY = (Reg(0x6803C) >> 16 & 0x7FF) * (Signals[Cable == INTEL_TV_COMPONENT ? Component : 0][1].Progressive ? 1 : 2);
        const ULONG Size = Reg(0x68074), Pos = Reg(0x68070);
        Check(Reg(0x68028) == 0x00606000, "colors stay", Reg(0x68028));

        // The room around the picture is used up to both ends, and never more of it.
        for (int x = -100; x <= 100; x += 25) for (int y = -100; y <= 100; y += 25)
        {
            p.X = x; p.Y = y;
            Check(IntelHwSetTv(&Dev, &p) && NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "position");
            const ULONG At = Reg(0x68070), w = Size >> 16, h = Size & 0xFFFF;
            Check(Reg(0x68074) == Size, "size stays");
            Check((At >> 16) + w <= FullX && (At & 0xFFFF) + h <= FullY + 2, "inside", At >> 16, At & 0xFFFF);
            if (x == -100) Check(!(At >> 16), "left");
            if (x == 100) Check((At >> 16) + w == FullX, "right", (At >> 16) + w, FullX);
            if (y == -100) Check(!(At & 0xFFFF), "top");
            if (!x && !y) Check(At == Pos, "middle", At, Pos);
            Check(Reg(0x68000) >> 31 == 1, "encoder on");
        }
        p.X = p.Y = 0;
        ULONG LastW = 0, LastH = 0;
        for (int Part = 50; Part <= 100; ++Part)
        {
            p.Width = p.Height = Part;
            Check(IntelHwSetTv(&Dev, &p) && NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "size");
            const ULONG w = Reg(0x68074) >> 16, h = Reg(0x68074) & 0xFFFF, At = Reg(0x68070);
            Check(w >= LastW && h >= LastH && (At >> 16) + w <= FullX && (At & 0xFFFF) + h <= FullY + 2, "grows inside of the signal", w, h);
            if (Part == 87) Check(Reg(0x68074) == Size && At == Pos, "87 % is the usual size");
            LastW = w; LastH = h;
        }
        Check(LastH + 3 >= FullY, "100 % is all", LastH, FullY);
        p.Width = p.Height = 0;

        // Exponent and mantissa back to a number
        auto Number = [](ULONG v) { v &= 0xFF; const double M = v & 63; return v >> 6 == 0 ? M / 64 : v >> 6 == 1 ? M / 32 : M / 16; };
        double LastC = -1, LastS = -1;
        int LastB = -129;
        for (int v = -100; v <= 100; ++v)
        {
            p.Brightness = p.Contrast = p.Saturation = v;
            Check(IntelHwSetTv(&Dev, &p) && NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "colors");
            const ULONG k = Reg(0x68028);
            const double c = Number(k >> 16), sat = Number(k >> 8);
            const int b = (signed char)(k >> 24);
            Check(Near(c, 1 + v / 200.0, 0.035) && c >= LastC, "contrast", c, 1 + v / 200.0);
            Check(fabs(sat - (1 + v / 100.0)) < 0.065 && sat >= LastS, "saturation", sat, 1 + v / 100.0);
            Check(b >= LastB && abs(b - max(v * 127 / 100, -78)) <= 1, "brightness", b);
            LastC = c; LastS = sat; LastB = b;
        }
        const IGFX_TV_SETTINGS Good = p;
        p.X = 101; Check(!IntelHwSetTv(&Dev, &p), "too far"); p = Good;
        p.Width = 49; Check(!IntelHwSetTv(&Dev, &p), "too small"); p = Good;
        p.Format = 4; Check(!IntelHwSetTv(&Dev, &p), "no such format"); p = Good;
        p.Hue = -101; Check(!IntelHwSetTv(&Dev, &p), "hue");
        Check(!memcmp(&Dev.TvPicture, &Good, sizeof(Good)), "old settings stay");
        NoFaults();
    }
}

static void CardPicture()
{
    static const struct { const char* Name; USHORT Bits; } Kinds[] = { { "all", 0xFFF }, { "2D filter", 0xFFE }, { "position only", 0x600 }, { "none", 0 } };
    for (const auto& k : Kinds)
    {
        Case = std::string("card, picture: ") + k.Name;
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        SIM_SDVO& e = Sim.Sdvo[0];
        e.There = true;
        e.Outputs = 0x1C;
        e.Attached = 8;
        e.Formats = 0xF;
        e.Controls = k.Bits;
        auto Forget = [&] { for (int& v : e.Values) v = -1; };
        auto Is = [&](int Bit, int Value) { Check(e.Values[Bit] == (k.Bits >> Bit & 1 ? Value : -1), "value of a control", Bit, e.Values[Bit]); };
        Forget();
        SimStart(&Dev);
        IntelHwFindMonitors(&Dev, Now);
        const ULONG Controls = IntelHwTvControls(&Dev);
        Check(Controls == (k.Bits == 0x600 ? (ULONG)IGFX_TV_POSITION : k.Bits ? 255u : 0u), "controls", Controls);
        INTEL_MODES Modes;
        IntelHwSetupModes(&Dev, 0, NULL, &Modes);
        const INTEL_DISPLAY_TIMING m = Modes.List[1];
        Check(Set(0, INTEL_PORT_TV, m), "mode");
        for (int v : e.Values) Check(v == -1, "an encoder without settings is left alone");
        IGFX_TV_SETTINGS p = {};
        p.Width = 100; p.Height = 50; p.X = -100; p.Y = 100; p.Brightness = 50; p.Contrast = -50; p.Hue = 100; p.Sharpness = -100; p.Flicker = 10;
        Check(IntelHwSetTv(&Dev, &p) && NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "settings");
        Is(7, 200); Is(8, 60 - 60 * 42 / 100); Is(9, 0); Is(10, 200); Is(5, 130); Is(6, 30); Is(3, 60); Is(4, 200); Is(11, 0);
        if (k.Bits & 1) { Is(0, 74); Check(e.Values[2] == -1, "one flicker filter"); }
        else Is(2, 74);
        Check(e.Values[1] == -1 && e.Values[12] == -1, "others are left alone");
        // Back to the usual ones, which the encoder must hear about
        p = {};
        Check(IntelHwSetTv(&Dev, &p) && NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "usual settings");
        Is(7, 60); Is(9, 60); Is(5, 60); Is(11, 60);
        Forget();
        Check(NT_SUCCESS(IntelHwRetime(&Dev, 0, &m)), "once more");
        for (int v : e.Values) Check(v == -1, "nothing left to say");
        // A component signal that it does not know
        e.Attached = 0;
        IntelHwFindMonitors(&Dev, Now);
        IntelHwSetOutput(&Dev, INTEL_PORT_TV, FALSE);
        p.Component = 2;
        Check(IntelHwSetTv(&Dev, &p), "no cable, so nobody knows yet");
        e.Attached = 16;
        IntelHwFindMonitors(&Dev, Now);
        Check(Now[0].Cable == INTEL_TV_COMPONENT && !Dev.TvComponent && !Dev.TvPicture.Component, "back to 480i");
        Check(!IntelHwSetTv(&Dev, &p) && !Dev.TvComponent, "720p refused");
        NoFaults();
    }
}

// ---- Modes of a monitor ----

struct EDID
{
    UCHAR b[256];
    int Next;
    EDID(bool IsDigital, UCHAR Features = 2) : Next(54)
    {
        memset(b, 0, sizeof(b));
        SimMakeEdid(b, IsDigital);
        memset(b + 38, 1, 16);
        memset(b + 54, 0, 72);
        for (int d = 54; d < 126; d += 18) b[d + 3] = 0x10; // Nothing
        b[24] = Features;
    }
    static void Timing(UCHAR* d, const INTEL_DISPLAY_TIMING& t, UCHAR Flags = 0x1E)
    {
        const ULONG hb = t.HTotal - t.HActive, vb = t.VTotal - t.VActive, hf = t.HSyncStart - t.HActive, hs = t.HSyncEnd - t.HSyncStart,
                    vf = t.VSyncStart - t.VActive, vs = t.VSyncEnd - t.VSyncStart, c = t.PixelClockKHz / 10;
        const UCHAR n[18] = { (UCHAR)c, (UCHAR)(c >> 8), (UCHAR)t.HActive, (UCHAR)hb, (UCHAR)(t.HActive >> 8 << 4 | hb >> 8), (UCHAR)t.VActive, (UCHAR)vb,
                              (UCHAR)(t.VActive >> 8 << 4 | vb >> 8), (UCHAR)hf, (UCHAR)hs, (UCHAR)(vf << 4 | (vs & 15)),
                              (UCHAR)(hf >> 8 << 6 | hs >> 8 << 4 | vf >> 4 << 2 | vs >> 4), 0, 0, 0, 0, 0, Flags };
        memcpy(d, n, 18);
    }
    void Add(const INTEL_DISPLAY_TIMING& t, UCHAR Flags = 0x1E) { Timing(b + Next, t, Flags); Next += 18; }
    void Add(UCHAR Tag, const std::vector<UCHAR>& Data)
    {
        b[Next + 3] = Tag;
        for (size_t i = 0; i < Data.size(); ++i) b[Next + 4 + i] = Data[i];
        Next += 18;
    }
    void Standard(int i, UCHAR x, UCHAR y) { b[38 + 2 * i] = x; b[39 + 2 * i] = y; }
    void Extend(const std::vector<UCHAR>& Data) { b[126] = 1; for (size_t i = 0; i < Data.size(); ++i) b[128 + i] = Data[i]; }
    const UCHAR* Done()
    {
        for (int k = 0; k < 256; k += 128)
        {
            b[k + 127] = 0;
            for (int i = 0; i < 127; ++i) b[k + 127] = (UCHAR)(b[k + 127] - b[k + i]);
        }
        return b;
    }
};

static const INTEL_DISPLAY_TIMING Hd1080 = { 148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, TRUE, TRUE };

static std::string Names(const INTEL_MODES& m)
{
    std::string All;
    for (ULONG i = 0; i < m.Count; ++i)
    {
        const INTEL_DISPLAY_TIMING& t = m.List[i];
        char One[40];
        sprintf_s(One, "%s%lux%lu@%lu%s", i ? " " : "", t.HActive, t.VActive, IntelHwRefreshRate(&t), t.Preferred ? "*" : "");
        if (t.Interlaced) strcat_s(One, "i");
        All += One;
    }
    return All;
}

static void Expect(const INTEL_MODES& m, const char* Wanted)
{
    const std::string Got = Names(m);
    ++Checks;
    if (Got != Wanted) { ++Failures; printf("FAIL %s:\n  got    %s\n  wanted %s\n", Case.c_str(), Got.c_str(), Wanted); }
    ULONG Preferred = 0;
    for (ULONG i = 0; i < m.Count; ++i)
    {
        const INTEL_DISPLAY_TIMING& t = m.List[i];
        Preferred += t.Preferred;
        const IGFX_TIMING g = { t.PixelClockKHz, t.Interlaced ? IGFX_TIMING_INTERLACED : 0, (UINT16)t.HActive, (UINT16)t.HSyncStart, (UINT16)t.HSyncEnd, (UINT16)t.HTotal,
                                (UINT16)t.VActive, (UINT16)t.VSyncStart, (UINT16)t.VSyncEnd, (UINT16)t.VTotal };
        Check(IntelHwCheckTiming(&g, 210000), "timing", t.HActive, t.PixelClockKHz);
        Check(t.Pitch == IgfxPitch(t.HActive * 4) && t.BitsPerPixel == 32 && !t.Custom && !t.Left, "other fields", t.HActive);
    }
    Check(Preferred == 1, "one preferred mode", Preferred);
    Check(m.Count <= INTEL_MAX_MODES - IGFX_CUSTOM_MODES, "room for own modes", m.Count);
}

// What this monitor can show at that port of a Q35, read over the wires
static void Plug(const UCHAR* Edid, bool Dvi, INTEL_MODES* m)
{
    SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
    SIM_SDVO& e = Sim.Sdvo[0];
    e.There = true;
    e.Outputs = 1;
    e.Attached = Dvi ? 1 : 0;
    if (Dvi) e.Edid = Edid; else Sim.Vga = Edid;
    Check(NT_SUCCESS(SimStart(&Dev)), "start");
    IntelHwFindMonitors(&Dev, Now);
    const ULONG Child = Dvi ? 0 : 1;
    Check(Now[Child].Connected && Now[Child].HasEdid && Now[Child].Bus == (ULONG)(Dvi ? INTEL_REG_GPIOE : INTEL_REG_GPIOA), "monitor", Now[Child].Bus);
    Check(!memcmp(Now[Child].Edid, Edid, Edid[126] ? 256 : 128), "EDID");
    IntelHwSetupModes(&Dev, Child, Now[Child].Edid, m);
}

static void MonitorModes()
{
    static INTEL_MODES m, Other, Shared;
    Case = "flat screen, 1920x1080";
    {
        EDID e(true);
        e.b[35] = 0x25; e.b[36] = 0x08; // 640x480 at 60 and 75, 800x600 at 60, 1024x768 at 60
        e.Add(Hd1080);
        e.Standard(0, 0x71, 0x4F); e.Standard(1, 0x81, 0x80); e.Standard(2, 0x81, 0x40); e.Standard(3, 0x90, 0x40); // 1152x864@75, 1280x1024, 1280x960, 1400x1050
        e.Standard(4, 0x95, 0x00); e.Standard(5, 0xA9, 0xC0); e.Standard(6, 0xB3, 0x00); e.Standard(7, 0xD1, 0xC0); // 1440x900, 1600x900, 1680x1050, 1920x1080
        Plug(e.Done(), true, &m);
        Expect(m, "640x480@60 640x480@75 800x600@60 1024x768@60 1152x864@75 1280x720@60 1280x960@60 1280x1024@60 1400x1050@60 "
                  "1440x900@60 1600x900@60 1680x1050@60 1920x1080@60*");
        NoFaults();
    }
    Case = "CRT with a range";
    {
        // 1024x768 at 85 Hz is its best one, 1600x1200 the biggest. 50 to 120 Hz, 30 to 95 kHz, 200 MHz
        EDID e(false, 3);
        e.b[35] = 0x20; e.b[36] = 0x08;
        const INTEL_DISPLAY_TIMING Own = { 94500, 1024, 1072, 1168, 1376, 768, 769, 772, 808, TRUE, TRUE };
        e.Add(Own);
        e.Add(0xFD, { 0, 50, 120, 30, 95, 20, 0, 0x0A });
        e.Standard(0, 0xA9, 0x40); // 1600x1200 at 60
        e.Standard(1, 0x81, 0x59); // 1280x960 at 85
        e.Standard(2, 0x71, 0x63); // 1152x864 at 95 is not in the table.
        Plug(e.Done(), false, &m);
        const INTEL_DISPLAY_TIMING* c = IntelHwFindSignal(&m, 1152, 864, 0, 0, 0, FALSE);
        Expect(m, "640x480@60 640x480@67 640x480@73 640x480@75 640x480@85 800x600@60 800x600@56 800x600@72 800x600@75 800x600@85 832x624@75 "
                  "848x480@60 1024x768@85* 1024x768@60 1024x768@70 1024x768@75 1152x864@75 1152x864@95 1280x720@60 1280x768@75 1280x768@85 "
                  "1280x800@75 1280x800@85 1280x960@85 1280x1024@75 1280x1024@85 1366x768@60 1400x1050@75 1400x1050@85 1440x900@75 1440x900@85 "
                  "1600x1200@60 1600x1200@65 1600x1200@70");
        Check(c != NULL, "made timing");
        NoFaults();
    }
    Case = "TV with an extension";
    {
        EDID e(true);
        const INTEL_DISPLAY_TIMING Uhd = { 594000, 3840, 4016, 4104, 4400, 2160, 2168, 2178, 2250, TRUE, TRUE };
        e.Add(Uhd); // Too much for these chips
        std::vector<UCHAR> x = { 2, 3, 13, 0, 0x48, 0x90, 5, 4, 3, 31, 34, 63, 20 }; // One is marked, two are interlaced, one is too fast.
        x.resize(31);
        const INTEL_DISPLAY_TIMING Own = { 85500, 1366, 1436, 1579, 1792, 768, 771, 774, 798, TRUE, TRUE };
        EDID::Timing(&x[13], Own);
        e.Extend(x);
        Plug(e.Done(), true, &m);
        Expect(m, "640x480@60 720x480@60 800x600@60 1024x768@60 1280x720@60 1366x768@60* 1920x1080@60 1920x1080@50 1920x1080@30 1920x1080@60i 1920x1080@50i");
        // A broken extension
        e.b[200] ^= 1;
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        Sim.Vga = e.b;
        SimStart(&Dev);
        IntelHwFindMonitors(&Dev, Now);
        Check(Now[0].HasEdid && !IntelHwHasExtension(Now[0].Edid), "the first block still counts"); // One output now
        IntelHwSetupModes(&Dev, 0, Now[0].Edid, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60* 1280x720@60");
        NoFaults();
    }
    Case = "no timing of its own that works";
    {
        EDID e(true);
        const INTEL_DISPLAY_TIMING Qhd = { 241500, 2560, 2608, 2640, 2720, 1440, 1443, 1448, 1481, TRUE, FALSE };
        e.Add(Qhd);
        e.Standard(0, 0xD1, 0x00); e.Standard(1, 0xD1, 0xC0); e.Standard(2, 0x81, 0x80); // 1920x1200, 1920x1080, 1280x1024
        Plug(e.Done(), true, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60 1280x720@60 1280x1024@60 1920x1080@60 1920x1200@60*");
        const INTEL_DISPLAY_TIMING* w = IntelHwFindMode(&m, 1920, 1200);
        Check(w->PixelClockKHz == 154000, "reduced blanking for DVI", w->PixelClockKHz);
        Plug(e.Done(), false, &m);
        w = IntelHwFindMode(&m, 1920, 1200);
        Check(w->PixelClockKHz == 193250, "whole blanking for VGA", w->PixelClockKHz);
        NoFaults();
    }
    Case = "interlaced TV";
    for (int Field = 0; Field < 2; ++Field)
    {
        // The lines of a field, as the standard says, or those of the frame. Both mean the same signal.
        INTEL_DISPLAY_TIMING Own = { 74250, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125, TRUE, TRUE };
        if (Field) { Own.VActive = 540; Own.VSyncStart = 542; Own.VSyncEnd = 547; Own.VTotal = 562; }
        EDID e(true);
        e.Add(Own, 0x9E);
        std::vector<UCHAR> x = { 2, 3, 8, 0, 0x43, 5, 20, 4 };
        x.resize(31);
        e.Extend(x);
        Plug(e.Done(), true, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60 1280x720@60* 1920x1080@60i 1920x1080@50i");
        const INTEL_DISPLAY_TIMING* t = IntelHwFindMode(&m, 1920, 1080);
        Check(t->VActive == 1080 && t->VSyncStart == 1084 && t->VSyncEnd == 1094 && t->VTotal == 1125 && t->Interlaced, "lines of the frame", t->VTotal);
        Check(IntelHwFindSignal(&m, 1920, 1080, 2640, 1125, 74250, TRUE)->HTotal == 2640 && IntelHwFindSignal(&m, 1920, 1080, 2640, 1125, 74250, FALSE) == t, "both kinds of signals");
        INTEL_DISPLAY_TIMING Fixed;
        Check(!IntelHwParseEdid(Now[0].Edid, &Fixed), "no fixed signal with two fields");
        // Without anything else, the usual size of a monitor is better.
        EDID f(true);
        f.Add(Own, 0x9E);
        Plug(f.Done(), true, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60* 1280x720@60 1920x1080@60i");
        NoFaults();
    }
    Case = "every established timing";
    {
        EDID e(false);
        e.b[35] = e.b[36] = e.b[37] = 0xFF;
        e.Add(Hd1080);
        Plug(e.Done(), false, &m);
        Expect(m, "640x480@60 640x480@67 640x480@73 640x480@75 800x600@60 800x600@56 800x600@72 800x600@75 832x624@75 1024x768@60 1024x768@70 "
                  "1024x768@75 1152x864@75 1280x720@60 1280x1024@75 1920x1080@60*");
        EDID f(false);
        f.Add(Hd1080);
        f.Add(0xF7, { 0, 0x0A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF });
        Plug(f.Done(), false, &m);
        Expect(m, "640x480@60 640x480@85 800x600@60 800x600@85 848x480@60 1024x768@60 1024x768@85 1152x864@75 1280x720@60 1280x768@60 1280x768@75 "
                  "1280x768@85 1280x960@60 1280x960@85 1280x1024@60 1280x1024@85 1360x768@60 1400x1050@60 1400x1050@75 1400x1050@85 1440x900@60 "
                  "1440x900@75 1440x900@85 1600x1200@60 1600x1200@65 1600x1200@70 1600x1200@75 1680x1050@60 1680x1050@75 1792x1344@60 "
                  "1920x1080@60* 1920x1200@60");
        NoFaults();
    }
    Case = "PiKVM";
    {
        static const UCHAR Real[2][128] =
        {
            {
                0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00,0x31,0xD8,0x70,0x77,0x01,0x01,0x01,0x01,0x23,0x1A,0x01,0x03,0x80,0x35,0x1E,0x78,0x0E,0x05,0x65,0xA7,0x56,0x52,0x9C,0x27,
                0x0F,0x50,0x54,0x3F,0xED,0x00,0xB3,0x00,0xA9,0xC0,0x95,0x00,0x90,0x40,0x81,0x80,0x81,0x40,0x81,0xC0,0x71,0x4F,0xEE,0x2C,0x80,0xA0,0x70,0x38,0x1A,0x40,0x30,0x20,
                0x35,0x00,0x40,0x44,0x21,0x00,0x00,0x02,0x00,0x00,0x00,0xFF,0x00,0x43,0x41,0x46,0x45,0x42,0x41,0x42,0x45,0x0A,0x20,0x20,0x20,0x20,0x00,0x00,0x00,0xFD,0x00,0x32,
                0x4B,0x0F,0x52,0x11,0x00,0x0A,0x20,0x20,0x20,0x20,0x20,0x20,0x00,0x00,0x00,0xFC,0x00,0x50,0x69,0x4B,0x56,0x4D,0x0A,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x01,0x8B,
            },
            {
                0x02,0x03,0x17,0x31,0x4A,0x04,0x9F,0x13,0x22,0x3E,0x21,0x3D,0x20,0x3C,0x01,0x67,0x03,0x0C,0x00,0x10,0x00,0x80,0x2D,0xEE,0x2C,0x80,0xA0,0x70,0x38,0x1A,0x40,0x30,
                0x20,0x35,0x00,0x40,0x44,0x21,0x00,0x00,0x02,0x01,0x1D,0x00,0x72,0x51,0xD0,0x1E,0x20,0x6E,0x28,0x35,0x00,0x0F,0x28,0x21,0x00,0x00,0x1E,
            },
        };
        static UCHAR Whole[256];
        memcpy(Whole, Real, 256);
        Whole[255] = 0xCD;
        Plug(Whole, true, &m);
        Expect(m, "640x480@60 640x480@67 640x480@73 640x480@75 800x600@60 800x600@56 800x600@72 800x600@75 832x624@75 1024x768@60 1024x768@70 "
                  "1152x864@75 1280x720@60 1280x720@50 1280x960@60 1280x1024@60 1280x1024@75 1400x1050@60 1440x900@60 1600x900@60 "
                  "1680x1050@60 1920x1080@50* 1920x1080@30 1920x1080@25 1920x1080@24");
        NoFaults();
    }
    Case = "more descriptors";
    {
        EDID e(true);
        e.Add(Hd1080);
        e.Add(0xF7, { 0, 0x0A, 0x02, 0x82, 0xE0, 0x00, 0x02, 0x00 });
        // 1024x768@85, 1280x768 reduced, 1280x1024@60, 1360x768, 1440x900 both, 1920x1200 reduced
        e.Add(0xFA, { 0, 0x81, 0x99, 0x8B, 0xC0, 1, 1, 1, 1, 1, 1, 1, 1 }); // 1280x1024@85, 1360x765 means 768 lines
        e.b[e.Next - 18 + 17] = 0x0A;
        Plug(e.Done(), true, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60 1024x768@85 1280x720@60 1280x768@60 1280x1024@60 1280x1024@85 1360x768@60 1440x900@60 "
                  "1920x1080@60* 1920x1200@60");
        Check(IntelHwFindMode(&m, 1280, 768)->PixelClockKHz == 68250 && IntelHwFindMode(&m, 1440, 900)->PixelClockKHz == 88750, "reduced blanking");
        NoFaults();
    }
    Case = "timings of the VTB";
    {
        EDID e(false);
        e.Add(Hd1080);
        std::vector<UCHAR> x = { 0x10, 1, 1, 1, 2 };
        x.resize(23);
        const INTEL_DISPLAY_TIMING Own = { 119000, 1680, 1728, 1760, 1840, 1050, 1053, 1059, 1080, TRUE, FALSE };
        EDID::Timing(&x[5], Own);
        for (UCHAR v : { 9, 9, 9, 0x81, 0x8F, 0x61, 0x40 }) x.push_back(v); // A CVT code, 1280x1024 at 75, 1024x768 at 60
        e.Extend(x);
        Plug(e.Done(), false, &m);
        Expect(m, "640x480@60 800x600@60 1024x768@60 1280x720@60 1280x1024@75 1680x1050@60 1920x1080@60*");
        NoFaults();
    }

    Case = "formula for other sizes";
    {
        // Against the table, which was made with the same formula
        static const struct { UCHAR x, y; ULONG Clock, HTotal, VTotal, HSyncStart, VSyncEnd; } Known[] =
        {
            { 0x75, 0x0F, 96250, 1536, 836, 0, 0 },    // 1184x740 at 75, 16:10. Only the shape is checked.
            { 0xC1, 0x40, 0, 0, 0, 0, 0 },             // 1792x1344 is in the table.
            { 0xD1, 0x40, 233500, 2592, 1493, 0, 0 },  // 1920x1440, too fast for the chip
            { 0x89, 0xC0, 0, 0, 0, 0, 0 },             // 1344x756
        };
        for (const auto& k : Known)
        {
            EDID e(false);
            e.Add(Hd1080);
            e.Standard(0, k.x, k.y);
            Plug(e.Done(), false, &m);
            const ULONG w = (k.x + 31) * 8, Shape = k.y >> 6, h = Shape == 0 ? w * 10 / 16 : Shape == 1 ? w * 3 / 4 : Shape == 2 ? w * 4 / 5 : w * 9 / 16;
            const INTEL_DISPLAY_TIMING* t = IntelHwFindMode(&m, w, h & ~1u);
            if (w == 1920) { Check(!t, "too fast"); continue; }
            Check(t && IntelHwRefreshRate(t) == (k.y & 63) + 60u, "refresh rate", w, h);
            if (!t) continue;
            // At least 550 us of blanking after the picture, and about 20 percent of each line
            const double Line = (double)t->HTotal / t->PixelClockKHz;
            Check((t->VTotal - t->VSyncStart) * Line * 1000 >= 545, "vertical blanking", w, (t->VTotal - t->VSyncStart) * Line * 1000);
            Check(t->HTotal > t->HActive * 1.2 && t->HTotal < t->HActive * 1.45, "horizontal blanking", w, t->HTotal);
        }
        NoFaults();
    }

    Case = "clones";
    {
        EDID a(true), b(false);
        a.b[35] = 1; a.b[36] = 0x49; // 800x600 at 60 and 75, 1024x768 at 60, 1280x1024 at 75
        a.Add(Hd1080);
        a.Standard(0, 0x81, 0x80);
        b.b[35] = 1; b.b[36] = 0x08;
        const INTEL_DISPLAY_TIMING Own = { 135000, 1280, 1296, 1440, 1688, 1024, 1025, 1028, 1066, TRUE, TRUE };
        b.Add(Own);
        a.Done();
        b.Done();
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        Sim.Sdvo[0].There = true;
        Sim.Sdvo[0].Outputs = Sim.Sdvo[0].Attached = 1;
        Sim.Sdvo[0].Edid = a.b;
        Sim.Vga = b.b;
        SimStart(&Dev);
        IntelHwFindMonitors(&Dev, Now);
        IntelHwSetupModes(&Dev, 0, Now[0].Edid, &m);
        IntelHwSetupModes(&Dev, 1, Now[1].Edid, &Other);
        IntelHwSharedModes(&m, &Other, &Shared);
        Expect(Shared, "640x480@60 800x600@60 1024x768@60 1280x720@60 1280x1024@75*"); // Not 60 Hz, which the second does not name
        // Nothing in common for this size: 60 Hz is the safest.
        for (ULONG i = 0; i < Other.Count; ++i) if (Other.List[i].HActive == 1280 && Other.List[i].VActive == 1024) Other.List[i].PixelClockKHz = 157500;
        IntelHwSharedModes(&m, &Other, &Shared);
        Expect(Shared, "640x480@60 800x600@60 1024x768@60 1280x720@60 1280x1024@60*");
        NoFaults();
    }

    // Everything at once stays within the list, and every mode can be set.
    Case = "a long list";
    for (int Dvi = 0; Dvi < 2; ++Dvi)
    {
        EDID e(Dvi != 0, 3);
        e.b[35] = e.b[36] = e.b[37] = 0xFF;
        e.Add(Hd1080);
        e.Add(0xF7, { 0, 0x0A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF });
        e.Add(0xFD, { 0, 40, 200, 20, 200, 25 });
        for (int i = 0; i < 8; ++i) e.Standard(i, (UCHAR)(0x60 + 7 * i), (UCHAR)(i << 6 | i));
        std::vector<UCHAR> x = { 2, 3, 36, 0, 0x5F };
        for (UCHAR v = 1; v < 32; ++v) x.push_back(v);
        e.Extend(x);
        Plug(e.Done(), Dvi != 0, &m);
        Check(m.Count > 45 && m.Count <= INTEL_MAX_MODES - IGFX_CUSTOM_MODES, "modes", m.Count);
        for (ULONG i = 0; i < m.Count; ++i)
        {
            const INTEL_DISPLAY_TIMING& t = m.List[i];
            Check(Set(Dvi ? 0 : 1, Dvi ? INTEL_PORT_DVI : INTEL_PORT_VGA, t), "mode", t.HActive, t.PixelClockKHz);
            const bool b = Dev.Pipes[Dvi ? 0 : 1].PipeB != 0;
            const double Clock = PllKHz(Reg(b ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A), Reg(b ? 0x6048 : 0x6040), 96000);
            const double Factor = Dvi ? (t.PixelClockKHz >= 100000 ? 1 : t.PixelClockKHz >= 50000 ? 2 : 4) : 1;
            Check(Near(Clock, t.PixelClockKHz * Factor, 0.01), "clock", Clock, t.PixelClockKHz);
            if (Dvi) Check(t.PixelClockKHz <= 165000, "one link", t.PixelClockKHz);
        }
        NoFaults();
    }
}

// Commands to the processor of a monitor
static void MonitorCommands()
{
    // "Get brightness" and its answer: 50 of 100
    static const UCHAR Ask[] = { 0x51, 0x82, 0x01, 0x10, 0xAC }, Answer[] = { 0x6E, 0x88, 0x02, 0x00, 0x10, 0x00, 0x00, 0x64, 0x00, 0x32, 0xF2 };
    for (int Dvi = 0; Dvi < 2; ++Dvi)
    {
        Case = Dvi ? "DDC/CI over DVI" : "DDC/CI over VGA";
        static INTEL_MODES m;
        Plug(Dvi ? Digital : Analog, Dvi != 0, &m);
        SIM_DDC& d = Dvi ? Sim.Sdvo[0].Ddc : Sim.VgaDdc;
        const ULONG Bus = Now[Dvi ? 0 : 1].Bus;
        UCHAR Got[64];
        Check(IntelHwDdcWrite(&Dev, Bus, Ask, sizeof(Ask)) == STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST, "nobody there");
        Check(IntelHwDdcRead(&Dev, Bus, TRUE, Got, sizeof(Got)) == STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST, "nobody answers");
        Check(IntelHwDdcWrite(&Dev, 0, Ask, sizeof(Ask)) == STATUS_GRAPHICS_I2C_NOT_SUPPORTED, "no pins");
        d.There = true;
        memcpy(d.Answer, Answer, sizeof(Answer));
        for (ULONG Hold = 0; Hold <= 2000; Hold += 1000)
        {
            d.Hold = Hold;
            d.Got.clear();
            Check(NT_SUCCESS(IntelHwDdcWrite(&Dev, Bus, Ask, sizeof(Ask))), "command", Hold);
            Check(d.Got.size() == 6 && d.Got[0] == 0x6E && !memcmp(&d.Got[1], Ask, 5), "what the monitor hears", (double)d.Got.size());
            Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Bus, TRUE, Got, sizeof(Got))) && !memcmp(Got, Answer, sizeof(Answer)) && !Got[sizeof(Answer)], "answer", Hold);
            Check(d.Got.back() == 0x6F && d.Reads == sizeof(Answer), "no byte too many", d.Reads);
            Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Bus, FALSE, Got, 5)) && !memcmp(Got, Answer, 5) && d.Reads == 5, "with a fixed length", d.Reads);
            Check(IntelHwDdcRead(&Dev, Bus, TRUE, Got, 10) == STATUS_BUFFER_TOO_SMALL, "small buffer");
            Check(IntelHwDdcRead(&Dev, Bus, TRUE, Got, 2) == STATUS_BUFFER_TOO_SMALL, "tiny buffer");
            Check(NT_SUCCESS(IntelHwDdcRead(&Dev, Bus, TRUE, Got, 11)), "just enough");
        }
        d.Hold = 0;
        INTEL_MONITOR Again[INTEL_MAX_MONITORS];
        Check(IntelHwFindMonitors(&Dev, Again) && !memcmp(Again, Now, sizeof(Now)), "the EDID can still be read");
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(!NT_SUCCESS(IntelHwDdcWrite(&Dev, Bus, Ask, sizeof(Ask))), "not during sleep");
        NoFaults();
    }
}

// 1920x1080 with reduced blanking
static const IGFX_TIMING FullHd = { 138500, IGFX_TIMING_HSYNC_POSITIVE, 1920, 1968, 2000, 2080, 1080, 1083, 1088, 1111 };

static void CustomModes()
{
    Case = "check of a timing";
    const ULONG Max = 200000;
    Check(IntelHwCheckTiming(&FullHd, Max), "good");
    IGFX_TIMING t = FullHd;
    t.Flags = IGFX_TIMING_INTERLACED;
    Check(IntelHwCheckTiming(&t, Max), "two fields");
#define BAD(Change) t = FullHd; Change; Check(!IntelHwCheckTiming(&t, Max), #Change)
    BAD(t.ClockKHz = 24999); BAD(t.ClockKHz = Max + 1); BAD(t.HActive = 1921); BAD(t.HActive = 2050; t.HTotal = 3000);
    BAD(t.HSyncStart = 1918); BAD(t.HSyncEnd = 1968); BAD(t.HSyncEnd = 2081); BAD(t.HTotal = 1925; t.HSyncStart = 1921; t.HSyncEnd = 1923);
    BAD(t.VSyncStart = 1079); BAD(t.VSyncEnd = 1083); BAD(t.VSyncEnd = 1112); BAD(t.VTotal = 1081); BAD(t.VSyncEnd = 1147; t.VTotal = 1200);
    BAD(t.Left = 3); BAD(t.Left = 1000; t.Right = 400); BAD(t.Top = 400; t.Bottom = 201); BAD(t.Left = t.Right = 0xFFFE); BAD(t.Top = t.Bottom = 0xFFFF);
    BAD(t.Flags = IGFX_TIMING_INTERLACED; t.VTotal = 1112); BAD(t.Flags = IGFX_TIMING_INTERLACED; t.VActive = 1079);
    BAD(t.Flags = IGFX_TIMING_INTERLACED; t.Top = t.Bottom = 1); BAD(t.Flags = 8); BAD(t.HTotal = 65535); BAD(t.VTotal = 65535); BAD(t.VTotal = 4000);
    BAD(t.HTotal = t.VTotal = 0); BAD(memset(&t, 0, sizeof(t))); BAD(t.HSyncStart = 3000; t.HSyncEnd = 3010; t.HTotal = 3100);
#undef BAD

    for (int Dvi = 0; Dvi < 2; ++Dvi)
    {
        Case = Dvi ? "own modes, DVI" : "own modes, VGA";
        SimReset(PCI_DEVICE_ID_INTEL_Q35_D);
        SIM_SDVO& e = Sim.Sdvo[0];
        e.There = true;
        e.Outputs = e.Attached = 1;
        e.Edid = Digital;
        Sim.Vga = Analog;
        Check(NT_SUCCESS(SimStart(&Dev)), "start");
        IntelHwFindMonitors(&Dev, Now);
        const ULONG Child = Dvi ? 0 : 1, Port = Dev.MonitorPorts[Child];
        Check(Port == (Dvi ? INTEL_PORT_DVI : INTEL_PORT_VGA), "port", Port);
        INTEL_MODES Usual, Modes;
        IntelHwSetupModes(&Dev, Child, Now[Child].Edid, &Usual);

        // An overscan mode, another refresh rate for a size that is there, and one in place of the monitor's own
        IGFX_MONITOR_SETTINGS Own = { 4, { FullHd, FullHd, { 60000, 0, 1024, 1048, 1184, 1344, 768, 771, 777, 806 },
                                           { 108000, 3, 1280, 1320, 1432, 1688, 1024, 1026, 1029, 1066 } } };
        IGFX_TIMING& o = Own.Modes[0];
        o.Left = 40; o.Right = 60; o.Top = 21; o.Bottom = 32;
        Own.Modes[1].ClockKHz = 24000; // Not possible
        Modes = Usual;
        IntelHwAddCustomModes(&Dev, Child, &Own, &Modes);
        Check(Modes.Count == Usual.Count + 2, "two more", Modes.Count, Usual.Count);
        ULONG Preferred = 0;
        for (ULONG i = 0; i < Modes.Count; ++i) Preferred += Modes.List[i].Preferred;
        const INTEL_DISPLAY_TIMING* p = IntelHwPreferredMode(&Modes);
        Check(Preferred == 1 && p->Custom && p->HActive == 1280 && p->HSyncStart == 1320, "own mode is the preferred one now", Preferred);
        Check(!IntelHwFindMode(&Modes, 1024, 768)->Custom && IntelHwFindSignal(&Modes, 1024, 768, 1344, 806, 60000, FALSE)->Custom, "refresh rates of one size");
        Check(IntelHwFindSignal(&Modes, 1024, 768, 1, 1, 1, FALSE) == IntelHwFindMode(&Modes, 1024, 768), "unknown signal");

        const INTEL_DISPLAY_TIMING* m = IntelHwFindMode(&Modes, 1820, 1027);
        Check(m != NULL, "overscan mode");
        if (!m) continue;
        Check(Set(Child, Port, *m), "mode");
        const bool b = Dev.Pipes[Child].PipeB != 0;
        auto P = [&](ULONG r) { return Reg(b ? r + 0x1000 : r); };
        auto Whole = [&](const char* What)
        {
            // The first active pixel is behind the left border, so everything else counts from there.
            Check((P(0x60000) & 0xFFFF) + 1 == 1820 && (P(0x60000) >> 16) + 1 == 2080, What, P(0x60000));
            Check((P(0x6000C) & 0xFFFF) + 1 == 1027 && (P(0x6000C) >> 16) + 1 == 1111, What, P(0x6000C));
            const ULONG HBlank = (P(0x60004) >> 16) - (P(0x60004) & 0xFFFF), VBlank = (P(0x60010) >> 16) - (P(0x60010) & 0xFFFF);
            Check(HBlank == 2080 - 1920 && VBlank == 1111 - 1080, "blanking as without borders", HBlank, VBlank);
            Check((P(0x60008) >> 16) - (P(0x60008) & 0xFFFF) == 32 && (P(0x60014) >> 16) - (P(0x60014) & 0xFFFF) == 5, "sync");
            Check(P(0x6001C) == (1819u << 16 | 1026), "picture", P(0x6001C));
            Check(P(0x60020) == 0, "black border");
        };
        Whole("size with borders");
        Check((P(0x60004) & 0xFFFF) + 1 == 1820 + 60 && (P(0x60010) & 0xFFFF) + 1 == 1027 + 32, "right and bottom border");
        if (Dvi)
        {
            const ULONG w = e.Input[2] | (e.Input[4] & 0xF0) << 4, h = e.Input[5] | (e.Input[7] & 0xF0) << 4;
            Check(w == 1920 && h == 1080, "the encoder sees the borders as picture", w, h);
            const ULONG Front = e.Input[8] | (e.Input[11] & 0xC0) << 2;
            Check(Front == 48, "front porch for the encoder", Front);
        }

        // The user moves the picture, and Windows does not hear about it.
        INTEL_DISPLAY_TIMING Moved = *m;
        Moved.Left = 0; Moved.Right = 100; Moved.Top = 53; Moved.Bottom = 0;
        Moved.HSyncStart += 40; Moved.HSyncEnd += 40; Moved.VSyncStart -= 32; Moved.VSyncEnd -= 32;
        Check(IntelHwSameMode(&Moved, m), "same mode for Windows");
        Check(NT_SUCCESS(IntelHwRetime(&Dev, Child, &Moved)), "retime");
        Whole("size after the move");
        Check((P(0x60004) & 0xFFFF) + 1 == 1920 && (P(0x60010) & 0xFFFF) + 1 == 1027, "borders after the move");

        // For a monitor all of this is the same signal, so it stays on. A new mode would clear the mark.
        const ULONG Mark = b ? 0x61020 : 0x60020;
        auto Lights = [&](const INTEL_DISPLAY_TIMING& t, bool On, const char* What)
        {
            Sim.Regs[Mark / 4] = 0x123456;
            Sim.Trace.clear();
            Sim.Tracing = true;
            Check(NT_SUCCESS(IntelHwRetime(&Dev, Child, &t)), What);
            Sim.Tracing = false;
            // A running pipe only takes the new numbers with a write to its control register.
            if (On) Check(Sim.Trace.size() > 15 && !Sim.Trace.compare(Sim.Trace.size() - 15, 6, b ? "71008 " : "70008 "), "the pipe takes the new timing");
            Check((Reg(Mark) == 0x123456) == On, What, Reg(Mark));
            Sim.Regs[Mark / 4] = 0;
            Whole(What);
            Check((P(0x60008) & 0xFFFF) + 1 == t.HSyncStart && (P(0x60008) >> 16) + 1 == t.HSyncEnd, What, P(0x60008));
            Check((P(0x60014) & 0xFFFF) + 1 == t.VSyncStart && (P(0x60014) >> 16) + 1 == t.VSyncEnd, What, P(0x60014));
            Check((P(0x60004) & 0xFFFF) + 1 == 1820u + t.Right && (P(0x60010) & 0xFFFF) + 1 == 1027u + t.Bottom, What);
            Check(IntelHwSameMode(&Dev.Pipes[Child].Mode, &t) && Dev.Pipes[Child].Mode.HSyncStart == t.HSyncStart && Dev.Pipes[Child].Mode.Left == t.Left, What);
            Check(Dev.Pipes[Child].ScanLines == 1027u + t.Bottom, "vertical blank", Dev.Pipes[Child].ScanLines);
        };
        INTEL_DISPLAY_TIMING In = Moved; // From the edge into the middle. The sync counts from the picture.
        In.Left = 50; In.Right = 50; In.Top = 27; In.Bottom = 26;
        In.HSyncStart -= 50; In.HSyncEnd -= 50; In.VSyncStart += 26; In.VSyncEnd += 26;
        Lights(In, true, "moved in the borders");
        INTEL_DISPLAY_TIMING Shifted = In;
        Shifted.HSyncStart -= 6; Shifted.HSyncEnd -= 6; Shifted.VSyncStart += 1; Shifted.VSyncEnd += 1;
        Lights(Shifted, !Dvi, "moved with the sync");
        INTEL_DISPLAY_TIMING Faster = Shifted;
        Faster.PixelClockKHz += 500;
        Lights(Faster, false, "another clock");
        Lights(Moved, false, "and back");
        INTEL_DISPLAY_TIMING Wrong = Moved;
        Wrong.HActive -= 2;
        Check(!NT_SUCCESS(IntelHwRetime(&Dev, Child, &Wrong)), "another size needs Windows");
        Check(!NT_SUCCESS(IntelHwRetime(&Dev, 1 - Child, &Moved)), "nothing to retime");
        // An impossible clock leaves the picture as it was.
        Wrong = Moved;
        Wrong.PixelClockKHz = 2000000;
        const ULONG Clock = Reg(b ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A);
        Check(!NT_SUCCESS(IntelHwRetime(&Dev, Child, &Wrong)), "impossible clock");
        Whole("size after the failure");
        Check(Reg(b ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A) == Clock && P(0x70008) >> 31 == 1, "picture is back");

        // Clones: the second monitor only gets a signal of its own list.
        INTEL_MODES Other, Shared;
        IntelHwSetupModes(&Dev, 1 - Child, Now[1 - Child].Edid, &Other);
        IntelHwSharedModes(&Modes, &Other, &Shared);
        Check(!IntelHwFindSignal(&Shared, 1024, 768, 1344, 806, 60000, FALSE)->Custom && IntelHwFindMode(&Shared, 1024, 768), "not for the other monitor");
        IntelHwAddCustomModes(&Dev, 1 - Child, &Own, &Other);
        IntelHwSharedModes(&Modes, &Other, &Shared);
        Check(IntelHwFindSignal(&Shared, 1024, 768, 1344, 806, 60000, FALSE)->Custom && IntelHwFindMode(&Shared, 1820, 1027), "both have it");

        // No room for more than the user can make
        Own.Count = 1000;
        for (int i = 0; i < 8; ++i) { Own.Modes[i] = FullHd; Own.Modes[i].Right = (UINT16)(2 * i + 2); }
        Modes = Usual;
        IntelHwAddCustomModes(&Dev, Child, &Own, &Modes);
        Check(Modes.Count == Usual.Count + 8 && Modes.Count <= INTEL_MAX_MODES, "full list", Modes.Count);

        // Two fields. The registers hold the lines of both, and the chip adds a half line to each.
        IGFX_MONITOR_SETTINGS Fields = { 2, { { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125, 40, 24, 20, 30 },
                                              { 74250, 7, 1920, 2008, 2052, 2200, 1080, 1084, 1094, 1125 } } };
        INTEL_MODES Mixed = Usual;
        IntelHwAddCustomModes(&Dev, Child, &Fields, &Mixed);
        for (int i = 0; i < 2; ++i)
        {
            const IGFX_TIMING& f = Fields.Modes[i];
            const ULONG Width = f.HActive - f.Left - f.Right, Height = f.VActive - f.Top - f.Bottom;
            const INTEL_DISPLAY_TIMING* Two = IntelHwFindSignal(&Mixed, Width, Height, 2200, 1125, 74250, TRUE);
            Check(Two && Two->Interlaced && IntelHwRefreshRate(Two) == 60, "interlaced mode", Width);
            if (!Two || !Two->Interlaced) continue;
            Check(Set(Child, Port, *Two), "two fields");
            Check((P(0x70008) >> 21 & 7) == 6 && !(P(0x70008) >> 30 & 1), "two fields in the pipe", P(0x70008));
            Check(P(0x6000C) == (1123u << 16 | (Height - 1)) && P(0x6001C) == ((Width - 1) << 16 | (Height - 1)), "lines of both", P(0x6000C), P(0x6001C));
            Check(P(0x60010) == ((1123u - f.Top) << 16 | (Height + f.Bottom - 1)), "blanking of both", P(0x60010));
            Check(P(0x60014) == ((Two->VSyncEnd - 1) << 16 | (Two->VSyncStart - 1)), "sync of both", P(0x60014));
            Check(Dev.Pipes[Child].ScanLines == (Height + f.Bottom) / 2, "lines of a field", Dev.Pipes[Child].ScanLines);
            if (Dvi) Check(e.Input[12] == 0x9E && (e.Input[5] | (e.Input[7] & 0xF0) << 4) == 1080, "the encoder knows", e.Input[12]);
            INTEL_DISPLAY_TIMING One = *Two;
            One.Interlaced = FALSE;
            Check(!IntelHwSameMode(&One, Two) && Set(Child, Port, One) && !(P(0x70008) >> 21 & 7) && P(0x6000C) >> 16 == 1124, "a whole frame again", P(0x70008));
            if (Dvi) Check(e.Input[12] == 0x1E, "and the encoder", e.Input[12]);
        }

        Case += ", colors";
        auto Shows = [&](ULONG Pipe, const UINT8 (*Curve)[256], const char* What)
        {
            const ULONG Base = INTEL_REG_PALETTE_A + (Dev.Pipes[Pipe].PipeB ? 0x800 : 0);
            bool Right = true;
            for (ULONG i = 0; i < 256; ++i) Right = Right && Reg(Base + i * 4) == (Curve ? IntelCurveEntry(Dev.Pipes[Pipe].Gamma[i], Curve) : Dev.Pipes[Pipe].Gamma[i]);
            Check(Right, What, Reg(Base + 4), Reg(Base + 255 * 4));
        };
        IGFX_COLOR_SETTINGS Colors = { { { 10, -20, 150 }, { 0, 0, 100 }, { -5, 0, 80 } } }, None = {};
        for (int i = 0; i < 256; ++i)
        {
            Colors.Curve[0][i] = (UINT8)(20 + i * 3 / 4);
            Colors.Curve[1][i] = (UINT8)(30 + i / 2);
            Colors.Curve[2][i] = (UINT8)(40 + i / 4);
        }
        Shows(Child, NULL, "plain");
        Check(IntelHwSetColors(&Dev, Child, &Colors), "colors");
        Shows(Child, Colors.Curve, "curve");
        ULONG Ramp[256];
        for (ULONG i = 0; i < 256; ++i) Ramp[i] = (255 - i) << 16 | i / 2 << 8 | i;
        IntelHwSetGamma(&Dev, Child, Ramp);
        Shows(Child, Colors.Curve, "after the ramp of Windows");
        Check(Reg(INTEL_REG_PALETTE_A + (b ? 0x800 : 0)) == (211u << 16 | 30 << 8 | 40), "first entry", Reg(INTEL_REG_PALETTE_A + (b ? 0x800 : 0)));
        Check(Set(Child, Port, *m), "mode with colors");
        Shows(Child, Colors.Curve, "after another mode");
        const INTEL_DISPLAY_TIMING* Small = IntelHwFindMode(&Usual, 1024, 768);
        const ULONG OtherPort = Dev.MonitorPorts[1 - Child];
        Check(Set(1 - Child, OtherPort, *Small), "second monitor");
        Shows(1 - Child, NULL, "the other monitor stays plain");
        Shows(Child, Colors.Curve, "and this one keeps its own");
        for (int i = 0; i < 16; ++i)
        {
            IGFX_COLOR_SETTINGS Bad = Colors;
            IGFX_COLOR_SLIDERS& s = Bad.Sliders[i % 3];
            // A curve for only some of the colors is wrong as well.
            if (i < 3) s.Brightness = 101; else if (i < 6) s.Contrast = -101; else if (i < 9) s.Gamma = 29; else if (i < 12) s.Gamma = 301; else if (i < 15) s.Gamma = 0;
            Bad.Curve[i % 3][7] = 99;
            Check(!IntelHwSetColors(&Dev, i == 15 ? INTEL_MAX_MONITORS : Child, &Bad), "wrong colors", i);
        }
        Shows(Child, Colors.Curve, "wrong colors change nothing");
        // Two monitors with one picture, and then on their own again
        Check(Set(1 - Child, Port | OtherPort, *Small), "clones");
        Shows(1 - Child, Colors.Curve, "the curve comes along");
        Check(Set(Child, Port, *Small), "alone again");
        Shows(Child, Colors.Curve, "own curve");
        Shows(1 - Child, NULL, "plain again");
        IntelHwSetPower(&Dev, FALSE, FALSE);
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(Set(Child, Port, *Small), "after sleep");
        Shows(Child, Colors.Curve, "after sleep");
        Check(IntelHwSetColors(&Dev, Child, &None), "no colors");
        Shows(Child, NULL, "plain at the end");
        NoFaults();
    }

    Case = "own modes, one fixed signal";
    SimReset(PCI_DEVICE_ID_INTEL_945G);
    Sim.Vga = Analog;
    SimStart(&Dev);
    IntelHwFindMonitors(&Dev, Now);
    Dev.FixedTiming = *IntelHwFindStandardTiming(1280, 1024);
    Dev.Fixed = TRUE;
    INTEL_MODES Modes;
    IntelHwSetupModes(&Dev, 0, Now[0].Edid, &Modes);
    const ULONG Count = Modes.Count;
    IGFX_MONITOR_SETTINGS Own = { 2, { FullHd, FullHd }, IGFX_SCALE_CENTER };
    Own.Modes[1].Right = 820; Own.Modes[1].Bottom = 180; // 1100x900
    IntelHwAddCustomModes(&Dev, 0, &Own, &Modes);
    const INTEL_DISPLAY_TIMING* m = IntelHwFindMode(&Modes, 1100, 900);
    Check(Modes.Count == Count + 1 && m && m->HTotal == Dev.FixedTiming.HTotal && m->PixelClockKHz == Dev.FixedTiming.PixelClockKHz, "only the size counts", Modes.Count, Count);
    Check(m && m->Scaling == IGFX_SCALE_CENTER && !IntelHwFindMode(&Modes, 1280, 1024)->Scaling, "scaling only of smaller modes");
    NoFaults();
}

// ---- Power saving ----

static ULONG Light() // Of the panel, from the register
{
    const ULONG v = Reg(INTEL_REG_BLC_PWM_CTL);
    return v & 0xFFFF;
}

static ULONG Color(ULONG i) { return Reg(INTEL_REG_PALETTE_A + 0x800 + i * 4); } // On pipe B

static bool Plain()
{
    for (ULONG i = 0; i < 256; ++i) if (Color(i) != i * 0x010101u) return false;
    return true;
}

static void Fill(ULONG Dark, ULONG White)
{
    memset(Sim.Bright, 0, sizeof(Sim.Bright));
    Sim.Bright[0] = Dark; // From 192 to 199
    Sim.Bright[7] = White;
}

static void SelfRefresh()
{
    static const struct { USHORT Chip; ULONG Can; } Chips[] =
    {
        { PCI_DEVICE_ID_INTEL_945GM, 3 }, { PCI_DEVICE_ID_INTEL_945GME, 3 }, { PCI_DEVICE_ID_INTEL_PNV_M, 1 }, { PCI_DEVICE_ID_INTEL_PNV_D, 1 },
        { PCI_DEVICE_ID_INTEL_915GM, 0 }, { PCI_DEVICE_ID_INTEL_945G, 0 }, { PCI_DEVICE_ID_INTEL_Q35_D, 0 }, { PCI_DEVICE_ID_INTEL_915G, 0 },
    };
    for (const auto& c : Chips) for (int Panel = 0; Panel < 2; ++Panel)
    {
        const bool Pineview = c.Chip == PCI_DEVICE_ID_INTEL_PNV_M || c.Chip == PCI_DEVICE_ID_INTEL_PNV_D;
        const bool Lvds = Pineview || Sim.HasTv || (c.Can & 2) || c.Chip == PCI_DEVICE_ID_INTEL_915GM;
        if (Panel && !Lvds) continue;
        char Name[80];
        sprintf_s(Name, "self-refresh, chip %04X, %s", c.Chip, Panel ? "panel" : "VGA");
        Case = Name;
        SimReset(c.Chip);
        Sim.Vga = Analog;
        Sim.TvPins = Panel ? Pins[2] : 0;
        if (Panel) LightPanel(Pineview);
        if (Panel) Sim.Regs[INTEL_REG_BLC_PWM_CTL / 4] = 0x10000C00;
        Check(NT_SUCCESS(SimStart(&Dev)), "start");
        Check(!!Dev.Panel == !!Panel, "panel");
        if (!!Dev.Panel != !!Panel) continue;
        Check(IntelHwSavingCan(&Dev) == (Panel ? c.Can : c.Can & 1), "what the chip can do", IntelHwSavingCan(&Dev), c.Can);
        IntelHwFindMonitors(&Dev, Now);
        INTEL_DISPLAY_TIMING m = Panel ? Dev.PanelTiming : *IntelHwFindStandardTiming(1024, 768);
        m.Pitch = 4096;
        m.BitsPerPixel = 32;
        const ULONG Port = Dev.MonitorPorts[0];
        const ULONG Start = Dev.VidMmApertureOffset;
        Check(Set(0, Port, m), "mode");
        IntelHwSetPrimarySurface(&Dev, 0, Start, 4096, FALSE);
        Check(IntelHwSavePower(&Dev, TRUE) == 0 && !IntelHwSavingNow(&Dev) && !Sim.Sleeps, "off until somebody wants it");
        Dev.Saving.Features = 1;
        if (!(c.Can & 1))
        {
            Check(IntelHwSavePower(&Dev, TRUE) == 0 && !Sim.Sleeps, "this chip does not do it");
            NoFaults();
            continue;
        }
        if (Port == INTEL_PORT_TV)
        {
            // Without a panel the TV comes first, and VGA has plane B.
            Check(IntelHwSavePower(&Dev, FALSE) && !Sim.Sleeps, "not for the TV");
            IntelHwStopPipe(&Dev, 0);
            Check(Set(1, INTEL_PORT_VGA, m), "VGA");
            IntelHwSetPrimarySurface(&Dev, 1, Start, 4096, FALSE);
            Check(IntelHwSavePower(&Dev, FALSE) && !Sim.Sleeps, "not for plane B");
            NoFaults();
            continue;
        }
        Check(IntelHwSavePower(&Dev, FALSE) && Sim.Sleeps && IntelHwSavingNow(&Dev) == 1, "on");
        const double KHz = Dev.Pipes[0].WireKHz;
        if (Pineview)
        {
            const ULONG Left = 512 - (Reg(INTEL_REG_DSPFW1) >> 23), Pointer = 64 - (Reg(INTEL_REG_DSPFW3) >> 24 & 63);
            Check(Left * 64 / (KHz / 1000 * 4) > 7.1 && Pointer * 64 / (KHz / 1000 * 4) > 7.1, "time to wake up", Left, Pointer);
        }
        else
        {
            const ULONG Left = 127 - (Reg(INTEL_REG_FW_BLC_SELF) & 0xFF);
            Check(Left == 64, "a line of the picture is left", Left);
        }
        // Another mode, and one that cannot do it
        Check(Set(0, Port, m) && Sim.Sleeps, "the same mode again");
        INTEL_DISPLAY_TIMING Small = m;
        Small.HActive = 800; Small.VActive = 600; Small.Pitch = 3200;
        if (!Panel) { Small = *IntelHwFindStandardTiming(800, 600); Small.Pitch = 3200; Small.BitsPerPixel = 32; }
        Check(Set(0, Port, Small) && !Sim.Sleeps && !IntelHwSavingNow(&Dev), "off after a mode change");
        IntelHwSavePower(&Dev, FALSE);
        Check(!Sim.Sleeps, "not before there is a picture");
        IntelHwSetPrimarySurface(&Dev, 0, Start, 3200, FALSE);
        IntelHwSavePower(&Dev, FALSE);
        Check(Sim.Sleeps == !Pineview, "short lines");
        Check(Set(0, Port, m), "mode");
        IntelHwSetPrimarySurface(&Dev, 0, Start, 4096, FALSE);
        IntelHwSavePower(&Dev, FALSE);
        Check(Sim.Sleeps, "on again");

        // A film in the overlay
        INTEL_OVERLAY o = {};
        o.Info.Magic = IGFX_OVERLAY_MAGIC;
        o.Info.Width = 320; o.Info.Height = 240; o.Info.Pitch = 640;
        o.Src.right = o.Dst.right = 320; o.Src.bottom = o.Dst.bottom = 240;
        o.Offset = Start;
        IntelHwSetOverlay(&Dev, &o);
        Check(!Sim.Sleeps, "off for the overlay");
        Dev.OverlayOn = TRUE; // Nobody works through the ring here.
        IntelHwSavePower(&Dev, FALSE);
        Check(!Sim.Sleeps, "not with the overlay");
        Dev.OverlayOn = Dev.OverlayWanted = FALSE;
        IntelHwSavePower(&Dev, FALSE);
        Check(Sim.Sleeps, "on after the overlay");

        // Two pictures
        if (Dev.PipeCount > 1)
        {
            INTEL_MODES Modes;
            IntelHwSetupModes(&Dev, 1, NULL, &Modes);
            Check(Set(1, Dev.MonitorPorts[1], Modes.List[0]) && !Sim.Sleeps, "off with two pictures");
            IntelHwSetPrimarySurface(&Dev, 1, Start, Modes.List[0].Pitch, FALSE);
            IntelHwSavePower(&Dev, FALSE);
            Check(!Sim.Sleeps, "not with two pictures");
            IntelHwStopPipe(&Dev, 1);
            IntelHwSavePower(&Dev, FALSE);
            Check(Sim.Sleeps, "on with one picture");
            // The TV alone, from plane B
            Check(Set(1, Dev.MonitorPorts[1], Modes.List[0]), "both");
            IntelHwSetPrimarySurface(&Dev, 1, Start, Modes.List[0].Pitch, FALSE);
            IntelHwStopPipe(&Dev, 0);
            IntelHwSavePower(&Dev, FALSE);
            Check(!Sim.Sleeps, "not for the TV");
            IntelHwStopPipe(&Dev, 1);
            Check(Set(0, Port, m), "back");
            IntelHwSetPrimarySurface(&Dev, 0, Start, 4096, FALSE);
            IntelHwSavePower(&Dev, FALSE);
        }
        Check(Sim.Sleeps, "on before sleep");
        Dev.RingTail = 0;
        IntelHwSetPower(&Dev, FALSE, FALSE);
        Check(!Sim.Sleeps && !(Dev.SavedRegs[12] >> 30 & 1) && IntelHwSavePower(&Dev, FALSE) && !Sim.Sleeps, "off for sleep");
        IntelHwSetPower(&Dev, TRUE, FALSE);
        Check(!Sim.Sleeps && Set(0, Port, m), "mode after sleep");
        IntelHwSetPrimarySurface(&Dev, 0, Start, 4096, FALSE);
        IntelHwSavePower(&Dev, FALSE);
        Check(Sim.Sleeps, "on after sleep");
        Dev.Saving.Features = 0;
        Check(IntelHwSavePower(&Dev, FALSE) == 0 && !Sim.Sleeps, "off when nobody wants it");
        Dev.Saving.Features = 1;
        IntelHwSavePower(&Dev, FALSE);
        IntelHwCleanup(&Dev);
        Check(!Sim.Sleeps, "off at the end");
        NoFaults();
    }
}

static void Dimming()
{
    for (USHORT Chip : { PCI_DEVICE_ID_INTEL_945GM, PCI_DEVICE_ID_INTEL_945GME }) for (ULONG Strength = 0; Strength < 3; ++Strength)
        for (int Legacy = 0; Legacy < 2; ++Legacy)
    {
        char Name[80];
        sprintf_s(Name, "dimming %lu, chip %04X%s", Strength, Chip, Legacy ? ", old PWM" : "");
        Case = Name;
        SimReset(Chip);
        LightPanel(false);
        const ULONG Full = 0x0C00, Pixels = 1024 * 768, Last = g_Gen3DimLimits[Strength].Steps;
        Sim.Regs[INTEL_REG_BLC_PWM_CTL / 4] = 0x10000000 | Legacy << 16 | Full;
        SimStart(&Dev);
        IntelHwFindMonitors(&Dev, Now);
        INTEL_DISPLAY_TIMING m = Dev.PanelTiming;
        m.Pitch = 4096;
        m.BitsPerPixel = 32;
        Set(0, INTEL_PORT_PANEL, m);
        IntelHwSetPrimarySurface(&Dev, 0, Dev.VidMmApertureOffset, 4096, FALSE);
        Check(Light() == Full && Plain(), "start", Light());
        Dev.Saving.Features = 2;
        Dev.Saving.Dimming = Strength;
        auto Ticks = [&](int Count, BOOLEAN Battery) { for (int i = 0; i < Count; ++i) { IntelHwSavePower(&Dev, Battery); Sim.Time += 250000; } };
        auto Dimmed = [&](ULONG Step, ULONG From)
        {
            Check(Dev.DimStep == Step, "step", Dev.DimStep, Step);
            Check(fabs((double)Light() - From * pow((255.0 - Step) / 255, 2.2)) <= From * 0.002 + 2, "light", Light(), From);
            bool Same = true;
            for (ULONG i = 0; i < 256; ++i) Same = Same && Color(i) == Gen3DimEntry(Dev.Pipes[0].Gamma[i], Step);
            Check(Same, "colors");
        };
        Ticks(100, FALSE);
        Check(Light() == Full && Plain() && !IntelHwSavingNow(&Dev), "nothing on mains");
        Dev.BacklightUnsure = TRUE;
        Ticks(100, TRUE);
        Check(Light() == Full && Plain() && !IntelHwSavingNow(&Dev), "nothing while the light may not follow");
        Dev.BacklightUnsure = FALSE;
        Fill(0, Pixels);
        Ticks(100, TRUE);
        Check(Light() == Full && Plain() && IntelHwSavingNow(&Dev) == 2, "nothing for a white picture");
        Fill(0, 0);
        Ticks(1, TRUE);
        Dimmed(1, Full);
        Ticks(100, TRUE);
        Dimmed(Last, Full);
        // Some pixels between 192 and 199 fit under every limit of 55 steps.
        Fill(Pixels / 4, 0);
        Ticks(100, TRUE);
        Dimmed(min(Last, 56u), Full);
        Fill(0, 0);
        Ticks(100, TRUE);

        // Windows changes the brightness and the colors.
        IntelHwSetBrightness(&Dev, 50);
        const ULONG Half = Dev.BacklightLevel;
        Check(Half > 0x800 && Half < 0x900, "half", Half);
        Dimmed(Last, Half);
        ULONG Ramp[256];
        for (ULONG i = 0; i < 256; ++i) Ramp[i] = (i / 2) * 0x010101u;
        IntelHwSetGamma(&Dev, 0, Ramp);
        Dimmed(Last, Half);
        for (ULONG i = 0; i < 256; ++i) Ramp[i] = i * 0x010101u;
        IntelHwSetGamma(&Dev, 0, Ramp);
        // The firmware does it.
        Sim.Regs[INTEL_REG_BLC_PWM_CTL / 4] = (Reg(INTEL_REG_BLC_PWM_CTL) & 0xFFFF0000) | 0xE00;
        Ticks(1, TRUE);
        Dimmed(Last, 0xE00);
        UCHAR Percent = 0;
        Check(NT_SUCCESS(IntelHwGetBrightness(&Dev, &Percent)) && Dev.BacklightLevel == 0xE00, "the whole light is remembered");

        // A film, and mains
        Dev.OverlayOn = TRUE;
        Ticks(1, TRUE);
        Check(Light() == 0xE00 && Plain() && !(Reg(INTEL_REG_BRIGHT_CTL) >> 31), "whole light for the overlay");
        Dev.OverlayOn = FALSE;
        Ticks(100, TRUE);
        Dimmed(Last, 0xE00);
        Ticks(1, FALSE);
        Check(Light() == 0xE00 && Plain() && !IntelHwSavingNow(&Dev), "whole light on mains");
        Ticks(100, TRUE);
        Dimmed(Last, 0xE00);
        // A white picture comes back within two seconds, most of it at once.
        Fill(0, Pixels);
        Ticks(1, TRUE);
        Check(Dev.DimStep <= Last / 2 + 1, "quickly back", Dev.DimStep);
        Ticks(7, TRUE);
        Check(Light() == 0xE00 && Plain(), "whole light for white", Light());
        Fill(0, 0);
        Ticks(100, TRUE);

        // The panel goes off and on, a mode change, and sleep
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, FALSE);
        Check(Light() == 0 && Plain() && Dev.BacklightLevel == 0xE00, "panel off", Light());
        Ticks(3, TRUE);
        Check(Light() == 0, "stays dark");
        IntelHwSetOutput(&Dev, INTEL_PORT_PANEL, TRUE);
        Check(Light() == 0xE00, "panel on", Light());
        Ticks(100, TRUE);
        Dimmed(Last, 0xE00);
        INTEL_DISPLAY_TIMING Small = m;
        Small.HActive = 800; Small.VActive = 600; Small.Pitch = 3200;
        Check(Set(0, INTEL_PORT_PANEL, Small) && Light() == 0xE00 && Plain(), "whole light after a mode change", Light());
        IntelHwSetPrimarySurface(&Dev, 0, Dev.VidMmApertureOffset, 3200, FALSE);
        Ticks(100, TRUE);
        Dimmed(Last, 0xE00);
        IntelHwSetPower(&Dev, FALSE, TRUE); // Hibernation leaves the picture on.
        Check(Light() == 0xE00 && Plain(), "whole light for hibernation");
        IntelHwSetPower(&Dev, TRUE, TRUE);
        Set(0, INTEL_PORT_PANEL, m);
        IntelHwSetPrimarySurface(&Dev, 0, Dev.VidMmApertureOffset, 4096, FALSE);
        Check(Light() == 0xE00 && Plain(), "after sleep", Light());
        IntelHwSetBrightness(&Dev, 0);
        const ULONG Low = Light();
        Ticks(100, TRUE);
        Check(Light() == Low && Plain(), "nothing when it is dark already", Light(), Low);
        IntelHwSetBrightness(&Dev, 100);
        Ticks(100, TRUE);
        Dimmed(Last, 0x1000);
        IntelHwCleanup(&Dev);
        Check(Light() == 0x1000 && Plain() && !(Reg(INTEL_REG_BRIGHT_CTL) >> 31), "whole light at the end");
        NoFaults();
    }
}

int main(int Count, char**){
    Sim.Verbose = Count > 1;
    SimMakeEdid(Analog, false);
    SimMakeEdid(Digital, true);
    ChipSignals();
    Plugging();
    Boards();
    Laptop();
    Cards();
    ChipPicture();
    CardPicture();
    MonitorModes();
    MonitorCommands();
    CustomModes();
    SelfRefresh();
    Dimming();
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
