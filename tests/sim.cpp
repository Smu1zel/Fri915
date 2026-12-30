// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// A PC with a Gen 3 or Gen 4 chip for kmd/hw, see sim.hxx. It decodes the I2C signals of the driver bit by
// bit. The register model is written down separately from the driver.
#include "sim.h"

SIM Sim;
static UCHAR Fake[0x200000]; // Aperture and page table, which nobody looks at
static ULONG Flush[1024];    // A write to it empties the bridge

static void Fault(const char* What)
{
    Sim.Faults.push_back(What);
}

void SimWait(LONGLONG Microseconds) { Sim.Time += Microseconds; }

LARGE_INTEGER SimCounter(LARGE_INTEGER* Frequency)
{
    if (Frequency) Frequency->QuadPart = 1000000;
    LARGE_INTEGER Now;
    Now.QuadPart = Sim.Time;
    return Now;
}

void SimPrint(const char* Format, ...)
{
    if (!Sim.Verbose) return;
    va_list Args;
    va_start(Args, Format);
    vprintf(Format, Args);
    va_end(Args);
}

PVOID SimMap(PHYSICAL_ADDRESS Address, SIZE_T Size)
{
    if (Address.QuadPart == 0xC0000) return Sim.Rom;
    if (Address.QuadPart == 0xF0000000) return Sim.Regs;
    if (Address.QuadPart == 0xFED13000) return Flush;
    if (Sim.Config.size())
    {
        static ULONG Nobody[1024], Somebody[1024];
        memset(Nobody, 0xFF, sizeof(Nobody));
        Sim.Probed.push_back(Address.LowPart);
        return Address.LowPart == Sim.Answers ? Somebody : Nobody;
    }
    return Size <= sizeof(Fake) ? Fake : NULL;
}

PMDL SimPages(SIZE_T Size)
{
    const SIZE_T Pages = (Size + PAGE_SIZE - 1) / PAGE_SIZE;
    PMDL Mdl = (PMDL)calloc(1, sizeof(MDL) + Pages * sizeof(PFN_NUMBER));
    Mdl->ByteCount = (ULONG)Size;
    return Mdl;
}

PPHYSICAL_MEMORY_RANGE SimMemory()
{
    PPHYSICAL_MEMORY_RANGE Ranges = (PPHYSICAL_MEMORY_RANGE)calloc(3, sizeof(*Ranges));
    Ranges[0].BaseAddress.QuadPart = 0x1000;
    Ranges[0].NumberOfBytes.QuadPart = 0x7F7FF000;
    if (Sim.MemoryEnd)
    {
        Ranges[1].BaseAddress.QuadPart = 0x100000000;
        Ranges[1].NumberOfBytes.QuadPart = Sim.MemoryEnd - 0x100000000;
    }
    return Ranges;
}

// The configuration space of the board, for the flush page
ULONG SimBridge(ULONG Slot, ULONG* Value, ULONG Offset, ULONG Length)
{
    memset(Value, 0, Length);
    if (Sim.Config.size())
    {
        if (!Sim.Config.count(Slot << 8)) { memset(Value, 0xFF, Length); return 2; }
        for (ULONG i = 0; i < Length / 4; ++i)
            if (Sim.Config.count(Slot << 8 | (Offset + i * 4))) Value[i] = Sim.Config[Slot << 8 | (Offset + i * 4)];
        return Length;
    }
    if (Length >= 4) Value[0] = 0xFED13001;
    return Length;
}

// Gen 4 loses its display with a reset. The request is done when it is read again.
ULONG SimSetConfig(ULONG Slot, const void* Value, ULONG Offset, ULONG Length)
{
    if (Sim.Config.size() && Length == 4)
    {
        if (Slot || Offset != 0x70 && Offset != 0x74) Fault("write to the configuration of another device");
        Sim.Config[Slot << 8 | Offset] = *(const ULONG*)Value;
        return Length;
    }
    if (!Sim.Gen4 || Slot != 2 || Offset != 0xC0 || Length != 1) return Length;
    const UCHAR v = *(const UCHAR*)Value;
    if (Sim.Is4 && !v) Sim.Resets.push_back(0xFF); // Back to normal
    if (!(v & 1)) return Length;
    if (Sim.Is4 && v >> 2 == 3 && !(Reg(0x620C) >> 4 & 1)) Fault("media reset without the clock of the video unit");
    if (Reg(INTEL_REG_PRB0_CTL) & 1) Fault("reset while the ring runs");
    Sim.Resets.push_back((UCHAR)(v >> 2 & 3));
    memset(Sim.Regs + 0x2000 / 4, 0, 0x1000);
    memset(Sim.Regs + 0x6000 / 4, 0, 0x1000);
    memset(Sim.Regs + 0x60000 / 4, 0, 0x20000);
    Sim.PipeStop[0] = Sim.PipeStop[1] = 0;
    return Length;
}

// ---- SDVO encoder ----

static ULONG Word(const UCHAR* p) { return p[0] | p[1] << 8; }

static void Command(SIM_SDVO& e, UCHAR Opcode)
{
    UCHAR* const Reply = e.Regs + 0x0A;
    auto Arg = [&](int i) { return e.Regs[7 - i]; };
    auto Take = [&](UCHAR* To, int Count) { for (int i = 0; i < Count; ++i) To[i] = Arg(i); };
    e.Commands.push_back(Opcode);
    memset(Reply, 0, 8);
    e.Regs[9] = 1; // Success
    switch (Opcode)
    {
        case 0x02: { const UCHAR Caps[8] = { 4, 0xAA, 3, 1, 1, 1, (UCHAR)e.Outputs, (UCHAR)(e.Outputs >> 8) }; memcpy(Reply, Caps, 8); break; }
        case 0x03: Reply[0] = 1; break;
        case 0x05: e.ActiveOutputs = (USHORT)(Arg(0) | Arg(1) << 8); break;
        case 0x07: e.Map = (USHORT)(Arg(0) | Arg(1) << 8); break;
        case 0x0B: e.Asked = Sim.Time; break; // The reply comes when it is read
        case 0x0C: Reply[0] = (UCHAR)e.Outputs; Reply[1] = (UCHAR)(e.Outputs >> 8); break;
        case 0x0D: break;
        case 0x10: if (Arg(0)) e.Regs[9] = 3; break;
        case 0x11: e.TargetOutput = (USHORT)(Arg(0) | Arg(1) << 8); if (e.TargetOutput & ~e.Outputs) e.Regs[9] = 3; break;
        case 0x14: Take(e.Input, 8); break;
        case 0x15: Take(e.Input + 8, 8); e.HasInput = true; break;
        case 0x16: Take(e.Output, 8); break;
        case 0x17: Take(e.Output + 8, 8); e.HasOutput = true; break;
        case 0x1A:
        {
            if (!(e.Outputs & 0x1C1C)) { e.Regs[9] = 2; break; }
            if (!e.HasOutput || !(e.TargetOutput & 0x1C1C)) Fault("input timing asked for before the output was set up");
            UCHAR Args[7];
            Take(Args, 7);
            const ULONG w = Word(Args + 2) - (e.OddSize ? 8 : 0), h = Word(Args + 4);
            // Blanking of its own, 200 pixels and 45 lines
            const ULONG Clock = (w + 200) * (h + 45) * 60 / 10000;
            const UCHAR t[16] = { (UCHAR)Clock, (UCHAR)(Clock >> 8), (UCHAR)w, 200, (UCHAR)(w >> 8 << 4), (UCHAR)h, 45, (UCHAR)(h >> 8 << 4),
                                  40, 96, 0xA2, 0, 0x1E, (UCHAR)(e.Stall ? 0x80 : 0), 0, 0 };
            memcpy(e.Preferred, t, 16);
            break;
        }
        case 0x1B: memcpy(Reply, e.Preferred, 8); break;
        case 0x1C: memcpy(Reply, e.Preferred + 8, 8); break;
        case 0x21: e.Rate = Arg(0); break;
        case 0x27:
            if (!(e.TargetOutput & 0x1C1C)) { e.Regs[9] = 2; break; }
            memcpy(Reply, &e.Formats, 4);
            Reply[4] = e.Formats2;
            Reply[5] = e.Formats3;
            break;
        case 0x29:
        {
            UCHAR f[6];
            Take(f, 6);
            const UCHAR Known[6] = { (UCHAR)e.Formats, (UCHAR)(e.Formats >> 8), (UCHAR)(e.Formats >> 16), (UCHAR)(e.Formats >> 24), e.Formats2, e.Formats3 };
            int Bits = 0;
            for (int i = 0; i < 48; ++i)
                if (f[i / 8] >> i % 8 & 1) { ++Bits; if (!(Known[i / 8] >> i % 8 & 1)) e.Regs[9] = 3; }
            if (Bits != 1) Fault("not exactly one TV format");
            memcpy(e.Format, f, 6);
            break;
        }
        case 0x7A: e.Forward = true; break;
        case 0x84:
            if (!(e.TargetOutput & 0x1C1C)) { e.Regs[9] = 2; break; }
            Reply[0] = (UCHAR)e.Controls;
            Reply[1] = (UCHAR)(e.Controls >> 8);
            break;
        case 0x9F: e.Regs[9] = 2; break; // Simple encoders do not know it
        default:
        {
            // Of the picture: question for the limits, for the value, and the command that sets it
            static const struct { UCHAR Limits, Set, Bit; } Controls[] =
            {
                { 0x4D, 0x4F, 0 }, { 0x7B, 0x51, 1 }, { 0x52, 0x54, 2 }, { 0x55, 0x57, 3 }, { 0x58, 0x5A, 4 }, { 0x5B, 0x5D, 5 }, { 0x5E, 0x60, 6 },
                { 0x61, 0x63, 7 }, { 0x64, 0x66, 8 }, { 0x67, 0x69, 9 }, { 0x6A, 0x6C, 10 }, { 0x6D, 0x6F, 11 }, { 0x70, 0x72, 12 },
            };
            for (const auto& c : Controls)
            {
                if (Opcode != c.Limits && Opcode != c.Set) continue;
                if (!(e.Controls >> c.Bit & 1)) { e.Regs[9] = 2; Fault("picture control that the encoder does not have"); return; }
                if (Opcode == c.Limits) { Reply[0] = 200; Reply[2] = 60; return; }
                e.Values[c.Bit] = Arg(0) | Arg(1) << 8;
                if (e.Values[c.Bit] > 200) { e.Regs[9] = 3; Fault("picture control out of range"); }
                return;
            }
            e.Regs[9] = 2;
            Fault("unknown SDVO command");
        }
    }
}

// ---- I2C ----

struct BUS
{
    bool Clock, Data, Pull; // Lines, and whether the device pulls data low
    enum { IDLE, ADDRESS, WRITE, READ, IGNORE } State;
    int Bit;
    UCHAR Shift, Slave;
    bool First, NeedAck, Acked;
    ULONG Offset;
    SIM_SDVO* Encoder;
    SIM_DDC* Ddc;
    const UCHAR* Rom;
    LONGLONG Held; // The device pulls the clock low until then
};
static BUS Buses[4]; // GPIOA for VGA, GPIOC for the panel, GPIOE for the encoders or a DVI monitor, GPIOD for another one
static UCHAR RomOffset;

static UCHAR DeviceRead(BUS& b)
{
    if (b.Rom) { const UCHAR At = RomOffset++; return b.Rom[b.Rom[126] ? At : At & 127]; }
    if (b.Ddc) return b.Ddc->Reads < sizeof(b.Ddc->Answer) ? b.Ddc->Answer[b.Ddc->Reads++] : 0xFF;
    SIM_SDVO& e = *b.Encoder;
    const ULONG r = b.Offset++ & 255;
    if ((r == 0x0A || r == 0x0B) && !e.Commands.empty() && e.Commands.back() == 0x0B)
    {
        // TVs are measured over a frame. Until then nothing is there.
        const USHORT Now = Sim.Time - e.Asked >= 20000 ? e.Attached : (USHORT)(e.Attached & ~0x1C1C);
        return (UCHAR)(r == 0x0A ? Now : Now >> 8);
    }
    return e.Regs[r];
}

static void DeviceWrite(BUS& b, UCHAR Value)
{
    if (b.Rom) RomOffset = Value;
    else if (b.Ddc) b.Ddc->Got.push_back(Value);
    else if (b.First) b.Offset = Value;
    else
    {
        const ULONG r = b.Offset++ & 255;
        b.Encoder->Regs[r] = Value;
        if (r == 8) Command(*b.Encoder, Value);
    }
    b.First = false;
}

static bool Select(BUS& b, int Index, UCHAR Address)
{
    b.Slave = Address;
    b.Encoder = NULL;
    b.Rom = NULL;
    b.Ddc = NULL;
    if (Index == 0 && (Address & 0xFE) == 0x6E && Sim.VgaDdc.There) b.Ddc = &Sim.VgaDdc;
    if (Index == 0 && (Address & 0xFE) == 0xA0) b.Rom = Sim.Vga;
    if (Index == 1 && (Address & 0xFE) == 0xA0) b.Rom = Sim.PanelEdid;
    if (Index >= 2 && Sim.Is4)
    {
        SIM_DVI& d = Sim.Dvi[Index - 2];
        if (d.There && (Address & 0xFE) == 0xA0) b.Rom = d.Edid;
        if (d.There && (Address & 0xFE) == 0x6E && d.Ddc.There) b.Ddc = &d.Ddc;
        if (Index == 2 && (Address & 0xFC) == 0x70 && !(SimRead(Sim.Regs + 0x61140 / 4) & 4)) Fault("look for an encoder at a port that the board does not have");
    }
    if (Index == 2)
        for (int i = 0; i < 2; ++i)
        {
            SIM_SDVO& e = Sim.Sdvo[i];
            if (!e.There) continue;
            if (e.Forward && (Address & 0xFE) == 0xA0) b.Rom = e.Edid;
            if (e.Forward && (Address & 0xFE) == 0x6E && e.Ddc.There) b.Ddc = &e.Ddc;
            if ((Address & 0xFE) == 0x70 + 2 * i) b.Encoder = &e;
        }
    if (b.Ddc) { b.Ddc->Got.push_back(Address); b.Ddc->Reads = 0; }
    return b.Rom || b.Encoder || b.Ddc;
}

static void Lines(int Index, bool Clock, bool Data)
{
    BUS& b = Buses[Index];
    const bool Was = b.Clock, WasData = b.Data;
    b.Clock = Clock;
    b.Data = Data;
    if (Was && Clock && WasData != Data)
    {
        b.Pull = false;
        b.Bit = 0;
        b.Shift = 0;
        b.State = Data ? BUS::IDLE : BUS::ADDRESS;
        if (Data) for (SIM_SDVO& e : Sim.Sdvo) if (b.Rom || b.Ddc) e.Forward = false;
        return;
    }
    if (Was && !Clock && Sim.Time < b.Held) Fault("the clock went on while the monitor held it");
    if (Was == Clock || b.State == BUS::IDLE || b.State == BUS::IGNORE) return;
    if (Clock) // The bit is valid now
    {
        if (b.Bit < 8 && b.State != BUS::READ) b.Shift = (UCHAR)(b.Shift << 1 | (Data ? 1 : 0));
        if (b.Bit == 8 && b.State == BUS::READ) b.Acked = !Data;
        ++b.Bit;
        return;
    }
    // Clock fell: get the next bit ready.
    b.Pull = false;
    if (b.Bit == 8 && b.State == BUS::ADDRESS)
    {
        if (Select(b, Index, b.Shift)) b.Pull = true;
        else b.State = BUS::IGNORE;
    }
    else if (b.Bit == 8 && b.State == BUS::WRITE)
    {
        DeviceWrite(b, b.Shift);
        b.Pull = true;
    }
    else if (b.Bit == 9)
    {
        b.Bit = 0;
        if (b.Ddc) b.Held = Sim.Time + b.Ddc->Hold;
        if (b.State == BUS::ADDRESS)
        {
            b.State = b.Slave & 1 ? BUS::READ : BUS::WRITE;
            b.First = true;
            b.Acked = true;
        }
        if (b.State == BUS::READ)
        {
            if (!b.Acked) { b.State = BUS::IGNORE; return; }
            b.Shift = DeviceRead(b);
        }
        else b.Shift = 0;
    }
    if (b.State == BUS::READ && b.Bit < 8) b.Pull = !(b.Shift >> (7 - b.Bit) & 1);
}

// ---- Registers ----

static int Gpio(ULONG r) { return r == INTEL_REG_GPIOA ? 0 : r == INTEL_REG_GPIOC ? 1 : r == INTEL_REG_GPIOE ? 2 : r == 0x501C ? 3 : -1; }
static bool InChip(volatile ULONG* a) { return a >= Sim.Regs && a < Sim.Regs + RTL_NUMBER_OF(Sim.Regs); }
static bool PipeOn(int b) { return Reg(b ? INTEL_REG_PIPEBCONF : INTEL_REG_PIPEACONF) >> 31 != 0; }
// Gen 4: also until its last frame is over
static bool PipeRuns(int b) { return PipeOn(b) || (Sim.Gen4 && Sim.Time < Sim.PipeStop[b]); }
static LONGLONG TvStart;
static ULONG TvLoads;

static ULONG ReadDac()
{
    ULONG v = Reg(0x68004);
    const bool Asked = (v & 1u << 27) != 0, Lit = Reg(0x68000) >> 31 != 0;
    const bool Runs = PipeOn(Reg(0x68000) >> 30 & 1);
    if (!Asked || !Runs || Sim.Time - TvStart < 17000 || (!Lit && ((Reg(0x68000) & 7) != 7 || !(v & 0x80)))) return v;
    v |= 1u << 31;
    // The bits put a voltage on a pin. While the encoder is on, the signal does that on the others.
    for (int i = 0; i < 3; ++i)
        if (((v >> (26 - i) & 1) || Lit) && !(TvLoads >> i & 1)) v |= 1u << (30 - i);
    return v;
}

ULONG SimRead(volatile ULONG* Address)
{
    if (!InChip(Address)) return *Address;
    const ULONG r = (ULONG)(Address - Sim.Regs) * 4;
    ULONG v = Reg(r);
    const int g = Gpio(r);
    if (g >= 0)
    {
        v &= ~(GEN3_GPIO_CLOCK_VAL_IN | GEN3_GPIO_DATA_VAL_IN);
        if (Buses[g].Clock && Sim.Time >= Buses[g].Held) v |= GEN3_GPIO_CLOCK_VAL_IN;
        if (Buses[g].Data && !Buses[g].Pull) v |= GEN3_GPIO_DATA_VAL_IN;
        return v;
    }
    if (r >= 0x68000 && r < 0x69000)
    {
        if (!Sim.HasTv) { Fault("read from the TV encoder of a chip without one"); return 0; }
        if (r == 0x68000) return (v & ~0x30u) | (Sim.TvFused ? 0x20 : 0);
        if (r == 0x68004) return Sim.TvFused ? 0 : ReadDac();
    }
    switch (r)
    {
        case INTEL_REG_HOTPLUG_EN: return v & ~GEN3_HOTPLUG_VGA_SENSE;
        case INTEL_REG_HOTPLUG_STAT:
            v = Sim.Vga || Sim.VgaLoad ? GEN3_HOTPLUG_VGA_SEEN : 0;
            if (!Sim.Is4) return v;
            if (Sim.Device != 0x2A42 && Sim.Senses < 2) v = 0; // Needs two of them
            for (int i = 0; i < 2; ++i) if (Sim.Dvi[i].There && Sim.Dvi[i].Edid) v |= 1u << (29 - i);
            return v;
        case 0x61140: if (Sim.Is4) return (v & ~4u) | (Sim.Sdvo[0].There || Sim.Sdvo[1].There || Sim.Dvi[0].There ? 4 : 0); break;
        case 0x61160: if (Sim.Is4) return (v & ~4u) | (Sim.Dvi[1].There ? 4 : 0); break;
        case INTEL_REG_BRIGHT_COUNT: case INTEL_REG_BRIGHT_COUNT + 4: case INTEL_REG_BRIGHT_COUNT + 8: case INTEL_REG_BRIGHT_COUNT + 12:
        {
            if (!(Reg(INTEL_REG_BRIGHT_CTL) >> 31)) Fault("read counts that nobody makes");
            const ULONG i = (r - INTEL_REG_BRIGHT_COUNT) / 2;
            return min(Sim.Bright[i] / 16, 0xFFFFu) | min(Sim.Bright[i + 1] / 16, 0xFFFFu) << 16;
        }
        case INTEL_REG_PIPEACONF: case INTEL_REG_PIPEBCONF:
            if (Sim.Gen4) return (v & ~(1u << 30)) | (PipeRuns(r == INTEL_REG_PIPEBCONF) ? 1u << 30 : 0);
            break;
        case INTEL_REG_PP_STATUS: return Reg(INTEL_REG_PP_CONTROL) & 1 ? 1u << 31 : 0;
    }
    return v;
}

// What is different on Gen 4. Returns false if the write does nothing.
static bool Write4(ULONG r, ULONG Value, ULONG Before)
{
    const bool Mobile = (Sim.Device & 0xFF00) == 0x2A00;
    if (r < 0x80000 && !Sim.Is4 && (r == 0x20C4 || r == 0x620C || (r >= 0x64100 && r < 0x64400) || r == 0x14D68))
        Fault("write to a register that only the 4 series has");
    const bool Lit = Mobile && (Reg(INTEL_REG_PP_CONTROL) & 1), Locked = Lit && Reg(INTEL_REG_PP_CONTROL) >> 16 != 0xABCD;
    switch (r)
    {
        case INTEL_REG_PRB0_HEAD: if (Sim.Is4 && Sim.HeadStuck) return false; break;
        case INTEL_REG_PRB0_START: Sim.HeadStuck = false; break;
        case INTEL_REG_PRB0_CTL:
            if (!(Value & 1)) Sim.HeadStuck = true;
            else if (Reg(INTEL_REG_PRB0_HEAD) & 0x1FFFFC) Fault("ring starts in the middle");
            break;
        case INTEL_REG_HOTPLUG_EN: if (Value >> 3 & 1) ++Sim.Senses; break;
        case INTEL_REG_HOTPLUG_STAT: Sim.Senses = 0; break;
        case 0x64100: case 0x64200: case 0x64300:
            if ((Before >> 31) && !(Value >> 31) && (Before >> 28 & 3) != 2) Fault("DisplayPort off while its link is busy");
            break;
        case 0x61140: case 0x61160:
        {
            if (!Sim.Is4) break;
            const bool Own = Sim.Dvi[r == 0x61160].There;
            if (!(Value >> 31)) break;
            if (!PipeOn(Value >> 30 & 1)) Fault("DVI port on without a pipe");
            if ((Value >> 10 & 3) != (Own ? 2u : 0u)) Fault("wrong signal at the DVI port");
            break;
        }
        case INTEL_REG_PRB0_TAIL:
            if (Reg(INTEL_REG_PRB0_CTL) & 1) Sim.Regs[INTEL_REG_PRB0_HEAD / 4] = Value; // It is that fast
            break;
        case INTEL_REG_HWS_PGA: if (Value & 0xF0F) Fault("status page address"); break;
        case INTEL_REG_DPLL_A: case INTEL_REG_DPLL_B:
            if (Value & 0xF0) Fault("multiplier of Gen 3 in the clock");
            if (Locked) { Fault("clock of a lit panel without the key"); return false; }
            break;
        case 0x601C: case 0x6020:
            if (!(Reg(r == 0x601C ? INTEL_REG_DPLL_A : INTEL_REG_DPLL_B) >> 31)) { Fault("multiplier without a clock"); return false; }
            break;
        case INTEL_REG_PIPEACONF: case INTEL_REG_PIPEBCONF:
        {
            const int b = r == INTEL_REG_PIPEBCONF;
            if ((Value >> 30 & 3) == 3) Fault("pipe with two pixels per clock");
            if ((Before >> 31) && !(Value >> 31))
            {
                Sim.PipeStop[b] = Sim.Time + 17000;
                for (ULONG Dp = 0x64100; Dp <= 0x64300; Dp += 0x100)
                    if ((Reg(Dp) >> 31) && (int)(Reg(Dp) >> 30 & 1) == b) Fault("pipe off before its DisplayPort");
                for (ULONG Plane = 0; Plane <= 0x1000; Plane += 0x1000)
                    if ((Reg(INTEL_REG_DSPACNTR + Plane) >> 31) && (int)(Reg(INTEL_REG_DSPACNTR + Plane) >> 24 & 3) == b) Fault("pipe off before its plane");
            }
            break;
        }
        case INTEL_REG_DSPACNTR: case INTEL_REG_DSPBCNTR:
            if ((Value >> 31) && !(Before >> 31) && !PipeOn(Value >> 24 & 3)) Fault("plane on without a pipe");
            break;
        case 0x7019C: case 0x7119C: if (Value & 0x1FFFF) Fault("surface address between two steps"); break;
        case INTEL_REG_PFIT_CONTROL: if (Lit && Value != Before) Fault("fitter changed while the panel has power"); break;
        case INTEL_REG_LVDS:
            if (Locked) { Fault("port of a lit panel without the key"); return false; }
            if ((Value >> 31) && !(Before >> 31) && PipeRuns(Value >> 30 & 1)) Fault("panel port on while its pipe runs");
            break;
        case INTEL_REG_FW_BLC_SELF:
            if (!Mobile && !Sim.Is4) Fault("write to a register that this chip does not have");
            if (Value >> 15 & 1) Fault("memory may sleep");
            break;
        case INTEL_REG_PP_CONTROL: case INTEL_REG_BLC_PWM_CTL: case 0x61250:
            if (!Mobile) Fault("panel register of a chip without a panel");
            break;
    }
    if (r >= INTEL_REG_CURACNTR && r <= INTEL_REG_CURBBASE && (r == INTEL_REG_CURABASE || r == INTEL_REG_CURBBASE) && (Value & 0xFFF)) Fault("pointer image address");
    return true;
}

void SimWrite(volatile ULONG* Address, ULONG Value)
{
    if (!InChip(Address)) { *Address = Value; return; }
    const ULONG r = (ULONG)(Address - Sim.Regs) * 4;
    const ULONG Before = Reg(r);
    const int g = Gpio(r);
    if (Sim.Tracing && g < 0)
    {
        char Line[32];
        sprintf_s(Line, "%05X %08X\n", r, Value);
        Sim.Trace += Line;
    }
    if (r >= 0x68000 && r < 0x69000)
    {
        if (!Sim.HasTv) { Fault("write to the TV encoder of a chip without one"); return; }
        if (r != 0x68000 && r != 0x68004 && (Reg(0x68000) >> 31)) Fault("TV encoder set up while it is on");
        if (r == 0x68004 && (Value >> 27 & 1) && !(Before >> 27 & 1))
        {
            TvStart = Sim.Time;
            TvLoads = Sim.TvBounce < 8 ? Sim.TvBounce : Sim.TvPins;
            Sim.TvBounce = 8;
        }
        if (r == 0x68000 && (Value >> 31) && !PipeOn(Value >> 30 & 1)) Fault("TV encoder on without a pipe");
    }
    if (g >= 0)
    {
        const bool Clock = !(Value & GEN3_GPIO_CLOCK_DIR_OUT), Data = !(Value & GEN3_GPIO_DATA_DIR_OUT);
        // The lines never change in the same moment.
        if (!Clock) { Lines(g, false, Buses[g].Data); Lines(g, false, Data); }
        else { Lines(g, Buses[g].Clock, Data); Lines(g, true, Data); }
    }
    if (Sim.Gen4)
    {
        if (!Write4(r, Value, Before)) return;
        if (r == INTEL_REG_FW_BLC_SELF) { Sim.Regs[r / 4] = Value; return; }
    }
    const bool Mobile945 = Sim.Device == PCI_DEVICE_ID_INTEL_945GM || Sim.Device == PCI_DEVICE_ID_INTEL_945GME;
    if (r >= INTEL_REG_BRIGHT_CTL && r <= INTEL_REG_BRIGHT_MARGIN && !Mobile945) Fault("write to counters that this chip does not have");
    if (r == INTEL_REG_FW_BLC_SELF)
    {
        if (!Mobile945 && Sim.Device != PCI_DEVICE_ID_INTEL_945G) Fault("write to a register that this chip does not have");
        if ((Value >> 16 & 1) && Sim.Sleeps) Fault("level changed while memory may sleep");
        if (Value >> 31) Sim.Sleeps = (Value >> 15 & 1) != 0;
        Sim.Regs[r / 4] = Value >> 16 & 1 ? (Before & ~0xFFu) | (Value & 0xFF) : Value >> 31 ? (Before & ~0x8000u) | (Value & 0x8000) : Before;
        if (Sim.Sleeps && PipeOn(0) && PipeOn(1)) Fault("memory sleeps with two pictures");
        return;
    }
    if (r == INTEL_REG_DSPFW3)
    {
        Sim.Sleeps = (Value >> 30 & 1) != 0;
        if (Value >> 31) Fault("the clock of memory stops too");
        if (Sim.Sleeps && PipeOn(0) && PipeOn(1)) Fault("memory sleeps with two pictures");
    }
    if ((r == INTEL_REG_PIPEACONF || r == INTEL_REG_PIPEBCONF) && (Value >> 31) && !(Before >> 31))
    {
        if (Sim.Sleeps) Fault("pipe on while memory may sleep");
        const bool b = r == INTEL_REG_PIPEBCONF;
        Sim.PllAtPipe = Reg(b ? INTEL_REG_DPLL_B : INTEL_REG_DPLL_A);
        Sim.TvAtPipe = Sim.HasTv ? Reg(0x68000) : 0;
        if (!(Sim.PllAtPipe >> 31)) Fault("pipe on without a clock");
    }
    if ((r == INTEL_REG_DPLL_A || r == INTEL_REG_DPLL_B) && !(Value >> 31) && (Before >> 31) && PipeRuns(r == INTEL_REG_DPLL_B))
        Fault("clock off while the pipe runs");
    Sim.Regs[r / 4] = Value;
}

void SimReadBuffer(PULONG Address, PULONG Data, ULONG Count) { memcpy(Data, Address, Count * 4); }

// ---- The PC ----

void SimMakeEdid(UCHAR* e, bool Digital)
{
    // 1280x1024 at 60 Hz, with room for the name
    static const UCHAR Start[] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x4D, 0x10, 1, 0, 0, 0, 0, 0, 1, 20, 1, 3 };
    static const UCHAR Timing[18] = { 0x30, 0x2A, 0x00, 0x98, 0x51, 0x00, 0x2A, 0x40, 0x30, 0x70, 0x13, 0, 0, 0, 0, 0, 0, 0x1E };
    memset(e, 0, 128);
    memcpy(e, Start, sizeof(Start));
    e[20] = Digital ? 0x80 : 0x0E;
    memcpy(e + 54, Timing, sizeof(Timing));
    UCHAR Sum = 0;
    for (int i = 0; i < 127; ++i) Sum = (UCHAR)(Sum + e[i]);
    e[127] = (UCHAR)(0 - Sum);
}

void SimReset(USHORT Device)
{
    const bool Verbose = Sim.Verbose;
    static const SIM Blank = {}; // Too big for the stack
    Sim = Blank;
    Sim.Verbose = Verbose;
    Sim.Device = Device;
    Sim.TvBounce = 8;
    Sim.HasTv = Device == PCI_DEVICE_ID_INTEL_915GM || Device == PCI_DEVICE_ID_INTEL_945GM || Device == PCI_DEVICE_ID_INTEL_945GME;
    Sim.Gen4 = IntelHwLookupChip(Device) && IntelHwLookupChip(Device)->Generation == INTEL_GEN_4;
    Sim.Factor = 0xFF;
    Sim.Is4 = Device == 0x2A42 || (Device & 0xFF00) == 0x2E00;
    if (Sim.Gen4) Sim.Regs[INTEL_REG_PGTBL_CTL / 4] = 0x7F800001;
    if (Sim.Is4)
    {
        Sim.Regs[INTEL_REG_PRB0_HEAD / 4] = 0x1230;
        Sim.Regs[0x20C4 / 4] = 1;
        Sim.Regs[0x14D68 / 4] = 0xABCDEF02;
        Sim.HeadStuck = true;
    }
    for (BUS& b : Buses)
    {
        b = BUS();
        b.Clock = b.Data = true;
    }
}

static NTSTATUS ReadConfig(HANDLE, ULONG, PVOID Buffer, ULONG Offset, ULONG Length, PULONG BytesRead)
{
    static UCHAR Config[256];
    memset(Config, 0, sizeof(Config));
    *(USHORT*)Config = 0x8086;
    *(USHORT*)(Config + 2) = Sim.Device;
    Config[0xF0] = 0x40; // 915GM: 333 MHz
    Config[0xF4] = Sim.Factor;
    if (Sim.Gen4)
    {
        Config[0x52] = 0x30; // 8 MB
        if (Sim.Is4) Config[0x53] = 1; // 1 MB for the page table
        *(ULONG*)(Config + 0x5C) = 0x7F800001;
    }
    memcpy(Buffer, Config + Offset, Length);
    *BytesRead = Length;
    return STATUS_SUCCESS;
}

static NTSTATUS WriteConfig(HANDLE, ULONG, PVOID Buffer, ULONG Offset, ULONG Length, PULONG BytesWritten)
{
    if (Offset != 0xF4 || Length != 1) Fault("write to the configuration space");
    else Sim.Factor = *(UCHAR*)Buffer;
    *BytesWritten = Length;
    return STATUS_SUCCESS;
}

NTSTATUS SimStart(INTEL_HW_DEVICE* Dev)
{
    static UCHAR List[sizeof(CM_RESOURCE_LIST) + 4 * sizeof(CM_PARTIAL_RESOURCE_DESCRIPTOR)];
    memset(List, 0, sizeof(List));
    CM_RESOURCE_LIST* Resources = (CM_RESOURCE_LIST*)List;
    Resources->Count = 1;
    CM_PARTIAL_RESOURCE_LIST& p = Resources->List[0].PartialResourceList;
    static const struct { ULONG Start, Length; } Bars3[] = { { 0xF0000000, 0x80000 }, { 0xD0000000, 0x8000000 }, { 0xF0100000, 0x20000 } };
    static const struct { ULONG Start, Length; } Bars4[] = { { 0xF0000000, 0x100000 }, { 0xD0000000, 0x10000000 }, { 0, 0 } };
    static const struct { ULONG Start, Length; } Bars4S[] = { { 0xF0000000, 0x400000 }, { 0xD0000000, 0x10000000 }, { 0, 0 } };
    const auto& Bars = Sim.Is4 ? *(decltype(Bars3)*)&Bars4S : Sim.Gen4 ? *(decltype(Bars3)*)&Bars4 : Bars3;
    p.Count = Sim.Gen4 ? 2 : 3;
    for (ULONG i = 0; i < p.Count; ++i)
    {
        p.PartialDescriptors[i].Type = CmResourceTypeMemory;
        p.PartialDescriptors[i].u.Memory.Start.QuadPart = Bars[i].Start;
        p.PartialDescriptors[i].u.Memory.Length = Bars[i].Length;
    }
    DXGK_DEVICE_INFO Info = {};
    Info.TranslatedResourceList = Resources;
    DXGKRNL_INTERFACE Dxgk = {};
    Dxgk.DxgkCbReadDeviceSpace = (DXGKCB_READ_DEVICE_SPACE)ReadConfig;
    Dxgk.DxgkCbWriteDeviceSpace = (DXGKCB_WRITE_DEVICE_SPACE)WriteConfig;
    return IntelHwInitialize(Dev, &Dxgk, &Info);
}
