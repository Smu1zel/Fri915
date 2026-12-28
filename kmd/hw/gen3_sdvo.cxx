/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_sdvo.cxx

Abstract:

    Output selection, bit-banged I2C, and the SDVO encoder protocol. Desktop
    Gen 3 chipsets have no native DVI port. DVI comes from an external encoder
    on the SDVO link, which is configured over its own I2C bus.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_sdvo.hxx"
#include "gen3_regs.hxx"
#include "gen3_panel.hxx"
#include "gen3_power.hxx"

#pragma code_seg("PAGE")

// Encoder mailbox registers. Argument N lives at ARG0 - N, reply N at REPLY0 + N.
#define SDVO_ARG0                   0x07
#define SDVO_OPCODE                 0x08
#define SDVO_STATUS                 0x09
#define SDVO_REPLY0                 0x0A

#define SDVO_STATUS_SUCCESS         1
#define SDVO_STATUS_PENDING         4

#define SDVO_GET_DEVICE_CAPS        0x02
#define SDVO_GET_TRAINED_INPUTS     0x03
#define SDVO_SET_ACTIVE_OUTPUTS     0x05
#define SDVO_SET_IN_OUT_MAP         0x07
#define SDVO_GET_ATTACHED_DISPLAYS  0x0B
#define SDVO_GET_HOT_PLUG_SUPPORT   0x0C
#define SDVO_SET_ACTIVE_HOT_PLUG    0x0D
#define SDVO_SET_TARGET_INPUT       0x10
#define SDVO_SET_TARGET_OUTPUT      0x11
#define SDVO_SET_INPUT_TIMINGS      0x14    // Second half is the next opcode
#define SDVO_SET_OUTPUT_TIMINGS     0x16    // Second half is the next opcode
#define SDVO_SET_CLOCK_RATE_MULT    0x21
#define SDVO_SET_CONTROL_BUS_SWITCH 0x7A
#define SDVO_SET_ENCODE             0x9F

#define SDVO_OUTPUT_TMDS0           0x0001
#define SDVO_OUTPUT_TMDS1           0x0100
#define SDVO_OUTPUT_RGB_MASK        0x0202

//
// I2C. Both lines are open drain: a line is either driven low or released and
// pulled high externally.
//
static VOID I2cSet(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _In_ BOOLEAN Clock, _In_ BOOLEAN Data)
{
    ULONG v = IntelRead32(Dev, Gpio) & GEN3_GPIO_PULLUP_DISABLE;
    v |= GEN3_GPIO_CLOCK_DIR_MASK | GEN3_GPIO_CLOCK_VAL_MASK | (Clock ? 0 : GEN3_GPIO_CLOCK_DIR_OUT);
    v |= GEN3_GPIO_DATA_DIR_MASK | GEN3_GPIO_DATA_VAL_MASK | (Data ? 0 : GEN3_GPIO_DATA_DIR_OUT);
    IntelWrite32(Dev, Gpio, v);
    IntelPostingRead32(Dev, Gpio);
    KeStallExecutionProcessor(8);
    // Honor clock stretching for a bounded time.
    for (ULONG i = 0; Clock && i < 50 && !(IntelRead32(Dev, Gpio) & GEN3_GPIO_CLOCK_VAL_IN); ++i)
    {
        KeStallExecutionProcessor(10);
    }
}

static BOOLEAN I2cSample(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio)
{
    return (IntelRead32(Dev, Gpio) & GEN3_GPIO_DATA_VAL_IN) != 0;
}

static VOID I2cStart(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio)
{
    I2cSet(Dev, Gpio, TRUE, TRUE);
    I2cSet(Dev, Gpio, TRUE, FALSE);
    I2cSet(Dev, Gpio, FALSE, FALSE);
}

static VOID I2cStop(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio)
{
    I2cSet(Dev, Gpio, FALSE, FALSE);
    I2cSet(Dev, Gpio, TRUE, FALSE);
    I2cSet(Dev, Gpio, TRUE, TRUE);
}

static BOOLEAN I2cWrite(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _In_ UCHAR Value)
{
    for (LONG bit = 7; bit >= 0; --bit)
    {
        const BOOLEAN one = (Value >> bit) & 1;
        I2cSet(Dev, Gpio, FALSE, one);
        I2cSet(Dev, Gpio, TRUE, one);
        I2cSet(Dev, Gpio, FALSE, one);
    }
    I2cSet(Dev, Gpio, FALSE, TRUE);
    I2cSet(Dev, Gpio, TRUE, TRUE);
    const BOOLEAN Ack = !I2cSample(Dev, Gpio);
    I2cSet(Dev, Gpio, FALSE, TRUE);
    return Ack;
}

static UCHAR I2cRead(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _In_ BOOLEAN Ack)
{
    UCHAR Value = 0;
    for (ULONG bit = 0; bit < 8; ++bit)
    {
        I2cSet(Dev, Gpio, TRUE, TRUE);
        Value = (UCHAR)((Value << 1) | (I2cSample(Dev, Gpio) ? 1 : 0));
        I2cSet(Dev, Gpio, FALSE, TRUE);
    }
    I2cSet(Dev, Gpio, FALSE, !Ack);
    I2cSet(Dev, Gpio, TRUE, !Ack);
    I2cSet(Dev, Gpio, FALSE, !Ack);
    // Release data while the clock is low. Letting both rise together looks like a stop.
    I2cSet(Dev, Gpio, FALSE, TRUE);
    return Value;
}

// Read Count bytes starting at register Reg, in one transaction.
static BOOLEAN I2cReadBlock(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _In_ UCHAR Slave, _In_ UCHAR Reg,
                            _Out_writes_(Count) UCHAR* Data, _In_ ULONG Count)
{
    I2cStart(Dev, Gpio);
    BOOLEAN Ok = I2cWrite(Dev, Gpio, Slave) && I2cWrite(Dev, Gpio, Reg);
    if (Ok)
    {
        I2cStart(Dev, Gpio);
        Ok = I2cWrite(Dev, Gpio, (UCHAR)(Slave | 1));
    }
    for (ULONG i = 0; Ok && i < Count; ++i)
    {
        Data[i] = I2cRead(Dev, Gpio, i != Count - 1);
    }
    I2cStop(Dev, Gpio);
    return Ok;
}

//
// SDVO encoder commands
//
static BOOLEAN SdvoWriteReg(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Reg, _In_ UCHAR Value)
{
    I2cStart(Dev, INTEL_REG_GPIOE);
    const BOOLEAN Ok = I2cWrite(Dev, INTEL_REG_GPIOE, Dev->SdvoSlave) &&
                       I2cWrite(Dev, INTEL_REG_GPIOE, Reg) &&
                       I2cWrite(Dev, INTEL_REG_GPIOE, Value);
    I2cStop(Dev, INTEL_REG_GPIOE);
    return Ok;
}

static BOOLEAN SdvoReadReg(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Reg, _Out_ UCHAR* Value)
{
    return I2cReadBlock(Dev, INTEL_REG_GPIOE, Dev->SdvoSlave, Reg, Value, 1);
}

static BOOLEAN SdvoSend(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Opcode, _In_reads_(ArgCount) const UCHAR* Args, _In_ ULONG ArgCount)
{
    for (ULONG i = 0; i < ArgCount; ++i)
    {
        if (!SdvoWriteReg(Dev, (UCHAR)(SDVO_ARG0 - i), Args[i])) return FALSE;
    }
    return SdvoWriteReg(Dev, SDVO_OPCODE, Opcode);
}

static BOOLEAN SdvoCommand(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Opcode,
                           _In_reads_(ArgCount) const UCHAR* Args, _In_ ULONG ArgCount,
                           _Out_writes_(ReplyCount) UCHAR* Reply, _In_ ULONG ReplyCount)
{
    UCHAR Status = 0;
    if (!SdvoSend(Dev, Opcode, Args, ArgCount)) return FALSE;
    for (ULONG i = 0; i < 20; ++i)
    {
        if (!SdvoReadReg(Dev, SDVO_STATUS, &Status)) return FALSE;
        if (Status != SDVO_STATUS_PENDING) break;
        KeStallExecutionProcessor(15);
    }
    if (Status != SDVO_STATUS_SUCCESS)
    {
        IGFX_LOG_WARN("SDVO command %02X returned status %u", Opcode, Status);
        return FALSE;
    }
    for (ULONG i = 0; i < ReplyCount; ++i)
    {
        if (!SdvoReadReg(Dev, (UCHAR)(SDVO_REPLY0 + i), &Reply[i])) return FALSE;
    }
    return TRUE;
}

static BOOLEAN SdvoSet16(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Opcode, _In_ USHORT Value)
{
    const UCHAR Args[2] = { (UCHAR)Value, (UCHAR)(Value >> 8) };
    return SdvoCommand(Dev, Opcode, Args, sizeof(Args), NULL, 0);
}

// The BIOS writes both ports twice because a single write does not always stick.
static VOID SdvoWritePort(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port, _In_ ULONG Value)
{
    const ULONG B = (Port == INTEL_REG_SDVOB) ? Value : IntelRead32(Dev, INTEL_REG_SDVOB);
    const ULONG C = (Port == INTEL_REG_SDVOC) ? Value : IntelRead32(Dev, INTEL_REG_SDVOC);
    for (ULONG i = 0; i < 2; ++i)
    {
        IntelWrite32(Dev, INTEL_REG_SDVOB, B);
        IntelPostingRead32(Dev, INTEL_REG_SDVOB);
        IntelWrite32(Dev, INTEL_REG_SDVOC, C);
        IntelPostingRead32(Dev, INTEL_REG_SDVOC);
    }
}

static VOID SdvoDelay(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static ULONG CountBits(_In_ ULONG Value)
{
    ULONG n = 0;
    for (; Value; Value &= Value - 1) ++n;
    return n;
}

static BOOLEAN SdvoProbe(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port, _In_ UCHAR Slave, _Out_ BOOLEAN* Attached)
{
    UCHAR Caps[8];
    *Attached = FALSE;
    const UCHAR Before = Dev->SdvoSlave;
    Dev->SdvoSlave = Slave;
    if (!SdvoCommand(Dev, SDVO_GET_DEVICE_CAPS, NULL, 0, Caps, sizeof(Caps)))
    {
        Dev->SdvoSlave = Before;
        return FALSE;
    }

    const USHORT Outputs = (USHORT)(Caps[6] | (Caps[7] << 8));
    IGFX_LOG_INFO("SDVO%c encoder %02X:%02X rev %02X outputs %04X",
                  Port == INTEL_REG_SDVOB ? 'B' : 'C', Caps[0], Caps[1], Caps[2], Outputs);

    USHORT Output;
    if (Outputs & SDVO_OUTPUT_TMDS0) Output = SDVO_OUTPUT_TMDS0;
    else if (Outputs & SDVO_OUTPUT_TMDS1) Output = SDVO_OUTPUT_TMDS1;
    else return FALSE;

    UCHAR Reply[2] = { 0, 0 };
    if (SdvoCommand(Dev, SDVO_GET_ATTACHED_DISPLAYS, NULL, 0, Reply, sizeof(Reply)))
    {
        *Attached = ((Reply[0] | (Reply[1] << 8)) & Output) != 0;
    }

    Dev->SdvoPort = Port;
    Dev->SdvoOutput = Output;
    // Encoder DDC buses are numbered from 1: RGB outputs first, then TMDS.
    ULONG Earlier = Outputs & (SDVO_OUTPUT_RGB_MASK | SDVO_OUTPUT_TMDS0);
    if (Output == SDVO_OUTPUT_TMDS1) Earlier |= SDVO_OUTPUT_TMDS1;
    Dev->SdvoDdcBus = (UCHAR)(1u << min(CountBits(Earlier), 3u));
    IGFX_LOG_INFO("SDVO DVI output %04X attached=%u ddc=%02X", Output, *Attached, Dev->SdvoDdcBus);
    return TRUE;
}

// An EDID over one of the pin pairs. The encoder uses GPIOE for the monitor behind it.
static BOOLEAN ReadEdidOver(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _Out_writes_(128) UCHAR* Edid)
{
    static const UCHAR Header[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    const BOOLEAN Sdvo = Gpio == INTEL_REG_GPIOE;
    const ULONG Saved = IntelRead32(Dev, Gpio) & GEN3_GPIO_PULLUP_DISABLE;
    BOOLEAN Ok = FALSE;
    for (ULONG Retry = 0; Retry < 4 && !Ok; ++Retry)
    {
        // The encoder forwards only the next transaction to the monitor, so the
        // switch command must come right before it with no status read between.
        if (Sdvo && !SdvoSend(Dev, SDVO_SET_CONTROL_BUS_SWITCH, &Dev->SdvoDdcBus, 1)) continue;
        Ok = I2cReadBlock(Dev, Gpio, 0xA0, 0, Edid, 128) &&
             RtlCompareMemory(Edid, Header, sizeof(Header)) == sizeof(Header);
    }
    IntelWrite32(Dev, Gpio, Saved);
    IntelPostingRead32(Dev, Gpio);
    return Ok;
}

static __inline BOOLEAN EdidIsDigital(_In_reads_(128) const UCHAR* Edid)
{
    return (Edid[20] & 0x80) != 0;
}

NTSTATUS Gen3ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid)
{
    PAGED_CODE();

    UCHAR Sum = 0;
    const BOOLEAN Read = ReadEdidOver(Dev, INTEL_REG_GPIOC, Edid);
    for (ULONG i = 0; Read && i < 128; ++i) Sum = (UCHAR)(Sum + Edid[i]);
    if (Read && !Sum) return STATUS_SUCCESS;
    RtlZeroMemory(Edid, 128);
    return STATUS_NO_SUCH_DEVICE;
}

static VOID LogEdid(_In_ PCSTR Name, _In_ const INTEL_MONITOR* Monitor)
{
    PAGED_CODE();

    IGFX_LOG_INFO("%s: %s", Name, Monitor->HasEdid ? "monitor with an EDID" : Monitor->Connected ? "monitor without an EDID" : "nothing");
    for (ULONG i = 0; Monitor->HasEdid && i < 128; i += 16)
    {
        const UCHAR* e = Monitor->Edid + i;
        IGFX_LOG_INFO("  %02X: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X", i,
                      e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7], e[8], e[9], e[10], e[11], e[12], e[13], e[14], e[15]);
    }
}

// Is something on the analog pins that takes a signal? 945 and later measure that by themselves.
static BOOLEAN SenseVga(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasDpllMultiplier) return FALSE;
    // It also reports a change, which is none.
    const ULONG Mask = IntelRead32(Dev, INTEL_REG_IMR);
    IntelWrite32(Dev, INTEL_REG_IMR, Mask | GEN3_IRQ_HOTPLUG);
    const ULONG Before = IntelRead32(Dev, INTEL_REG_HOTPLUG_EN) & ~GEN3_HOTPLUG_VGA_SENSE;
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Before | GEN3_HOTPLUG_VGA_SETTINGS | GEN3_HOTPLUG_VGA_SENSE);
    BOOLEAN Done = FALSE;
    for (ULONG Waited = 0; Waited < 1000 && !Done; Waited += 5)
    {
        SdvoDelay(5);
        Done = !(IntelRead32(Dev, INTEL_REG_HOTPLUG_EN) & GEN3_HOTPLUG_VGA_SENSE);
    }
    const ULONG Found = IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Before);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_STAT, Found);
    IntelPostingRead32(Dev, INTEL_REG_HOTPLUG_STAT);
    IntelWrite32(Dev, INTEL_REG_IIR, GEN3_IRQ_HOTPLUG);
    IntelWrite32(Dev, INTEL_REG_IMR, Mask);
    IntelPostingRead32(Dev, INTEL_REG_IMR);
    IGFX_LOG_INFO("Sensing VGA: %08X%s", Found, Done ? "" : ", no answer");
    return Done && (Found & GEN3_HOTPLUG_VGA_SEEN);
}

static BOOLEAN SdvoAttached(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    UCHAR Reply[2] = { 0, 0 };
    return SdvoCommand(Dev, SDVO_GET_ATTACHED_DISPLAYS, NULL, 0, Reply, sizeof(Reply)) &&
           ((Reply[0] | (Reply[1] << 8)) & Dev->SdvoOutput) != 0;
}

// DVI needs a monitor with a digital EDID, which the DVI standard demands. Everything else is
// VGA. On a DVI-I socket both halves may share either set of pins, and the encoder also senses
// a monitor on the analog ones, so what it says is not enough (seen on an SX280).
VOID Gen3LookAtPorts(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi)
{
    PAGED_CODE();

    RtlZeroMemory(Vga, sizeof(*Vga));
    RtlZeroMemory(Dvi, sizeof(*Dvi));
    UCHAR Analog[128], Link[128];
    BOOLEAN OnAnalog = ReadEdidOver(Dev, INTEL_REG_GPIOA, Analog);
    BOOLEAN OnLink = FALSE, Attached = FALSE;
    if (Dev->SdvoPort)
    {
        Attached = SdvoAttached(Dev);
        // A failed read costs a DVI monitor its picture, so give one that is sensed more time.
        for (ULONG Try = 0; Try < (Attached && !OnAnalog ? 3u : 1u) && !OnLink; ++Try)
        {
            if (Try) SdvoDelay(50);
            OnLink = ReadEdidOver(Dev, INTEL_REG_GPIOE, Link);
        }
    }
    const BOOLEAN Sensed = SenseVga(Dev);

    if (OnLink)
    {
        INTEL_MONITOR* Owner = EdidIsDigital(Link) ? Dvi : Vga;
        Owner->HasEdid = TRUE;
        RtlCopyMemory(Owner->Edid, Link, 128);
        // The other half of the same socket, or the same pins twice
        if (OnAnalog && RtlCompareMemory(Link, Analog, 128) == 128) OnAnalog = FALSE;
    }
    if (OnAnalog)
    {
        // A digital EDID on the analog pins is a DVI monitor, or a converter behind VGA.
        const BOOLEAN IsDvi = EdidIsDigital(Analog) && Dev->SdvoPort && !Dvi->HasEdid && (Attached || !Sensed);
        INTEL_MONITOR* Owner = IsDvi ? Dvi : Vga;
        Owner->HasEdid = TRUE;
        RtlCopyMemory(Owner->Edid, Analog, 128);
    }
    Dvi->Connected = Dvi->HasEdid;
    Vga->Connected = Vga->HasEdid || Sensed;
    LogEdid("VGA", Vga);
    if (Dev->SdvoPort) LogEdid("DVI", Dvi);
}

// Is there a panel, and which encoder drives DVI? The port registers may hold what this driver
// wrote before a restart, so they say nothing.
VOID Gen3DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const struct { ULONG Port; UCHAR Slave; } Candidates[] =
    {
        { INTEL_REG_SDVOB, 0x70 },
        { INTEL_REG_SDVOC, 0x72 },
    };

    IGFX_LOG_INFO("Display before: SDVOB=%08X SDVOC=%08X ADPA=%08X PIPEA=%08X PIPEB=%08X DPLLA=%08X DPLLB=%08X",
                  IntelRead32(Dev, INTEL_REG_SDVOB), IntelRead32(Dev, INTEL_REG_SDVOC), IntelRead32(Dev, INTEL_REG_ADPA),
                  IntelRead32(Dev, INTEL_REG_PIPEACONF), IntelRead32(Dev, INTEL_REG_PIPEBCONF),
                  IntelRead32(Dev, INTEL_REG_DPLL_A), IntelRead32(Dev, INTEL_REG_DPLL_B));

    // Release the pins from the hardware I2C engine before bit-banging them.
    IntelWrite32(Dev, INTEL_REG_GMBUS0, 0);

    if (Dev->ChipInfo->HasPanelPort && Gen3PanelLit(Dev)) return;
    const BOOLEAN DacOn = (IntelRead32(Dev, INTEL_REG_ADPA) & GEN3_ADPA_DAC_ENABLE) != 0;

    // Of two encoders the one with a monitor
    ULONG First = RTL_NUMBER_OF(Candidates);
    BOOLEAN Attached;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Candidates); ++i)
    {
        if (!SdvoProbe(Dev, Candidates[i].Port, Candidates[i].Slave, &Attached)) continue;
        if (First == RTL_NUMBER_OF(Candidates)) First = i;
        for (ULONG Try = 0; Try < (Attached ? 3u : 1u); ++Try)
        {
            UCHAR Edid[128];
            if (Try) SdvoDelay(50);
            if ((!ReadEdidOver(Dev, INTEL_REG_GPIOE, Edid) || !EdidIsDigital(Edid)) &&
                (!ReadEdidOver(Dev, INTEL_REG_GPIOA, Edid) || !EdidIsDigital(Edid))) continue;
            IGFX_LOG_INFO("DVI monitor on SDVO%c", Candidates[i].Port == INTEL_REG_SDVOB ? 'B' : 'C');
            return;
        }
    }

    // Nothing is lit, for example after the monitor was off or another driver was replaced.
    if (Dev->ChipInfo->HasPanelPort && !DacOn)
    {
        UCHAR Edid[128];
        if ((NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid)) && Gen3PanelFromEdid(Dev, Edid)) ||
            (Gen3PanelWakeEdid(Dev, Edid) && Gen3PanelFromEdid(Dev, Edid)))
        {
            Dev->SdvoPort = Dev->SdvoDdcBus = 0;
            return;
        }
    }
    if (First < RTL_NUMBER_OF(Candidates) && SdvoProbe(Dev, Candidates[First].Port, Candidates[First].Slave, &Attached))
        IGFX_LOG_INFO("DVI on SDVO%c, no monitor there yet", Candidates[First].Port == INTEL_REG_SDVOB ? 'B' : 'C');
    else
        Dev->SdvoPort = Dev->SdvoDdcBus = 0; // Only VGA
}

BOOLEAN Gen3WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasDpllMultiplier || Dev->Panel || !Dev->Powered) return FALSE;
    ULONG Enable = GEN3_HOTPLUG_VGA | GEN3_HOTPLUG_VGA_SETTINGS;
    if (Dev->SdvoDdcBus)
    {
        UCHAR Can[2] = { 0, 0 };
        const USHORT Output = Dev->SdvoOutput;
        if (!SdvoCommand(Dev, SDVO_GET_HOT_PLUG_SUPPORT, NULL, 0, Can, sizeof(Can)) || !((Can[0] | Can[1] << 8) & Output) ||
            !SdvoSet16(Dev, SDVO_SET_ACTIVE_HOT_PLUG, Output)) return FALSE;
        Enable |= Dev->SdvoSlave == 0x70 ? GEN3_HOTPLUG_SDVOB : GEN3_HOTPLUG_SDVOC;
    }
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Enable);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_STAT, IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT));
    Dev->MonitorIrq = TRUE;
    IntelWrite32(Dev, INTEL_REG_IMR, IntelRead32(Dev, INTEL_REG_IMR) & ~GEN3_IRQ_HOTPLUG);
    IntelWrite32(Dev, INTEL_REG_IER, IntelRead32(Dev, INTEL_REG_IER) | GEN3_IRQ_HOTPLUG);
    IntelPostingRead32(Dev, INTEL_REG_IER);
    IGFX_LOG_INFO("Waiting for monitors, %08X", Enable);
    return TRUE;
}

// Only whether something answers on the pins, which takes a millisecond
ULONG Gen3SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const ULONG Pins[] = { INTEL_REG_GPIOA, INTEL_REG_GPIOE };
    ULONG Seen = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Pins); ++i)
    {
        if (i == 1 && Dev->SdvoDdcBus == 0) break;
        const ULONG Saved = IntelRead32(Dev, Pins[i]) & GEN3_GPIO_PULLUP_DISABLE;
        if (i == 0 || SdvoSend(Dev, SDVO_SET_CONTROL_BUS_SWITCH, &Dev->SdvoDdcBus, 1))
        {
            I2cStart(Dev, Pins[i]);
            if (I2cWrite(Dev, Pins[i], 0xA0)) Seen |= 1u << i;
            I2cStop(Dev, Pins[i]);
        }
        IntelWrite32(Dev, Pins[i], Saved);
        IntelPostingRead32(Dev, Pins[i]);
    }
    return Seen;
}

ULONG Gen3SdvoMultiplier(_In_ ULONG PixelClockKHz)
{
    PAGED_CODE();
    return (PixelClockKHz >= 100000) ? 1 : (PixelClockKHz >= 50000) ? 2 : 4;
}

VOID Gen3SdvoDisable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->SdvoPort) SdvoSet16(Dev, SDVO_SET_ACTIVE_OUTPUTS, 0);
    static const ULONG Ports[] = { INTEL_REG_SDVOB, INTEL_REG_SDVOC };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Ports); ++i)
    {
        const ULONG v = IntelRead32(Dev, Ports[i]);
        if (v & GEN3_SDVO_ENABLE) SdvoWritePort(Dev, Ports[i], v & ~GEN3_SDVO_ENABLE);
    }
}

NTSTATUS Gen3SdvoProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ ULONG Multiplier)
{
    PAGED_CODE();

    const ULONG Clock = Timing->PixelClockKHz / 10;
    const ULONG HBlank = Timing->HTotal - Timing->HActive;
    const ULONG VBlank = Timing->VTotal - Timing->VActive;
    const ULONG HOff = Timing->HSyncStart - Timing->HActive;
    const ULONG VOff = Timing->VSyncStart - Timing->VActive;
    const ULONG HSync = Timing->HSyncEnd - Timing->HSyncStart;
    const ULONG VSync = Timing->VSyncEnd - Timing->VSyncStart;

    // Same layout as an EDID detailed timing, split across two commands.
    const UCHAR Part1[8] =
    {
        (UCHAR)Clock, (UCHAR)(Clock >> 8),
        (UCHAR)Timing->HActive, (UCHAR)HBlank,
        (UCHAR)(((Timing->HActive >> 8) << 4) | ((HBlank >> 8) & 0xF)),
        (UCHAR)Timing->VActive, (UCHAR)VBlank,
        (UCHAR)(((Timing->VActive >> 8) << 4) | ((VBlank >> 8) & 0xF)),
    };
    const UCHAR Part2[8] =
    {
        (UCHAR)HOff, (UCHAR)HSync,
        (UCHAR)(((VOff & 0xF) << 4) | (VSync & 0xF)),
        (UCHAR)(((HOff & 0x300) >> 2) | ((HSync & 0x300) >> 4) | ((VOff & 0x30) >> 2) | ((VSync & 0x30) >> 4)),
        (UCHAR)(0x18 | (Timing->HSyncPositive ? 2 : 0) | (Timing->VSyncPositive ? 4 : 0)),
        0,
        (UCHAR)(VOff & 0xC0),
        0,
    };
    const UCHAR Map[4] = { (UCHAR)Dev->SdvoOutput, (UCHAR)(Dev->SdvoOutput >> 8), 0, 0 };
    const UCHAR Input = 0;
    const UCHAR Dvi = 0;
    const UCHAR Rate = (UCHAR)((Multiplier == 4) ? 8 : Multiplier);

    // Simple DVI encoders have fixed routing, no scaler and no encoding selector.
    // They answer "not supported" to the routing, output timing and encoding
    // commands, which is fine. The input side is what they must accept.
    SdvoCommand(Dev, SDVO_SET_IN_OUT_MAP, Map, sizeof(Map), NULL, 0);
    SdvoSet16(Dev, SDVO_SET_TARGET_OUTPUT, Dev->SdvoOutput);
    if (SdvoCommand(Dev, SDVO_SET_OUTPUT_TIMINGS, Part1, sizeof(Part1), NULL, 0))
    {
        SdvoCommand(Dev, SDVO_SET_OUTPUT_TIMINGS + 1, Part2, sizeof(Part2), NULL, 0);
    }
    const BOOLEAN Target = SdvoCommand(Dev, SDVO_SET_TARGET_INPUT, &Input, 1, NULL, 0);
    SdvoCommand(Dev, SDVO_SET_ENCODE, &Dvi, 1, NULL, 0);
    const BOOLEAN Ok = Target &&
                       SdvoCommand(Dev, SDVO_SET_INPUT_TIMINGS, Part1, sizeof(Part1), NULL, 0) &&
                       SdvoCommand(Dev, SDVO_SET_INPUT_TIMINGS + 1, Part2, sizeof(Part2), NULL, 0) &&
                       SdvoCommand(Dev, SDVO_SET_CLOCK_RATE_MULT, &Rate, 1, NULL, 0);
    if (!Ok) IGFX_LOG_ERR("SDVO encoder rejected %lux%lu", Timing->HActive, Timing->VActive);

    ULONG Port = IntelRead32(Dev, Dev->SdvoPort);
    Port &= (Dev->SdvoPort == INTEL_REG_SDVOB) ? GEN3_SDVOB_PRESERVE : GEN3_SDVOC_PRESERVE;
    Port |= GEN3_SDVO_PHASE_SELECT | GEN3_SDVO_BORDER_ENABLE | (PipeB ? GEN3_SDVO_PIPE_B : 0);
    if (!Dev->ChipInfo->HasDpllMultiplier) Port |= (Multiplier - 1) << GEN3_SDVO_PORT_MULTIPLY_SHIFT;
    SdvoWritePort(Dev, Dev->SdvoPort, Port);
    return Ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID Gen3SdvoEnable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    SdvoWritePort(Dev, Dev->SdvoPort, IntelRead32(Dev, Dev->SdvoPort) | GEN3_SDVO_ENABLE);

    // Give the encoder at least two frames to lock to the link.
    SdvoDelay(50);

    UCHAR Trained = 0;
    const BOOLEAN Replied = SdvoCommand(Dev, SDVO_GET_TRAINED_INPUTS, NULL, 0, &Trained, 1);
    const BOOLEAN Active = SdvoSet16(Dev, SDVO_SET_ACTIVE_OUTPUTS, Dev->SdvoOutput);
    IGFX_LOG_INFO("SDVO on: port=%08X trained=%02X (reply=%u) active=%u",
                  IntelRead32(Dev, Dev->SdvoPort), Trained, Replied, Active);
}
