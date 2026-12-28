// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Composite video, S-Video and component video against the simulated PC of sim.cpp: finding the
// cable, the modes, and what the encoders are told. The expected numbers come from the TV standards.
// Build it with tv-test.cmd. -v shows the messages of the driver.
#include "sim.h"
#include "gen3_tv.hxx"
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

static void Laptop()
{
    for (USHORT Chip : TvChips)
    {
        Case = "laptop";
        SimReset(Chip);
        Sim.PanelEdid = Digital;
        Sim.TvPins = Pins[2];
        // The BIOS shows its picture on the panel, from pipe B.
        Sim.Regs[INTEL_REG_LVDS / 4] = 1u << 31 | 1u << 30 | 3u << 8;
        Sim.Regs[INTEL_REG_PP_CONTROL / 4] = 1;
        Sim.Regs[INTEL_REG_PIPEBCONF / 4] = 1u << 31;
        Sim.Regs[INTEL_REG_DPLL_B / 4] = 1u << 31 | 2u << 26 | 1u << 17;
        Sim.Regs[INTEL_REG_FPB0 / 4] = 0x21207;
        const INTEL_DISPLAY_TIMING* p = IntelHwFindStandardTiming(1024, 768);
        Sim.Regs[INTEL_REG_HTOTAL_B / 4] = (p->HTotal - 1) << 16 | (p->HActive - 1);
        Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 1] = Sim.Regs[INTEL_REG_HTOTAL_B / 4];
        Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 2] = (p->HSyncEnd - 1) << 16 | (p->HSyncStart - 1);
        Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 3] = (p->VTotal - 1) << 16 | (p->VActive - 1);
        Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 4] = Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 3];
        Sim.Regs[INTEL_REG_HTOTAL_B / 4 + 5] = (p->VSyncEnd - 1) << 16 | (p->VSyncStart - 1);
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

int main(int Count, char**)
{
    Sim.Verbose = Count > 1;
    SimMakeEdid(Analog, false);
    SimMakeEdid(Digital, true);
    ChipSignals();
    Plugging();
    Boards();
    Laptop();
    Cards();
    printf("%d checks, %d failures\n", Checks, Failures);
    return Failures != 0;
}
