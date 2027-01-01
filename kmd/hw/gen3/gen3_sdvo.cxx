/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_sdvo.cxx

Abstract:

    Output selection, bit-banged I2C, and the SDVO encoder protocol. Desktop
    Gen 3 chipsets have no native DVI port. DVI comes from an external encoder
    on the SDVO link, which is configured over its own I2C bus. Some of these cards
    have composite video, S-Video or component video instead.

Environment:

    Kernel mode only

Notes:

    SDVO protocol constants, format indices, and port quirks follow
    intel_sdvo.c and intel_sdvo_regs.h of Linux 2.6.39, which have this
    license:

    Copyright 2006 Dave Airlie <airlied@linux.ie>
    Copyright (c) 2006-2007 Intel Corporation
      Jesse Barnes <jesse.barnes@intel.com>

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

--*/

#include "bdd.hxx"
#include "gen3_sdvo.hxx"
#include "gen3_regs.hxx"
#include "gen3_panel.hxx"
#include "gen3_power.hxx"
#include "gen3_tv.hxx"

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
#define SDVO_CREATE_INPUT_TIMINGS   0x1A    // For the output timing, by the encoder
#define SDVO_GET_NEW_INPUT_TIMINGS  0x1B    // Second half is the next opcode
#define SDVO_SET_CLOCK_RATE_MULT    0x21
#define SDVO_GET_TV_FORMATS         0x27
#define SDVO_SET_TV_FORMAT          0x29
#define SDVO_SET_CONTROL_BUS_SWITCH 0x7A
#define SDVO_GET_PICTURE_CONTROLS   0x84    // Limits and values of these depend on the signal
#define SDVO_SET_ENCODE             0x9F

#define SDVO_OUTPUT_TMDS0           0x0001
#define SDVO_OUTPUT_TMDS1           0x0100
#define SDVO_OUTPUT_RGB_MASK        0x0202
#define SDVO_OUTPUT_COMPOSITE_MASK  0x0404
#define SDVO_OUTPUT_SVIDEO_MASK     0x0808
#define SDVO_OUTPUT_COMPONENT_MASK  0x1010
#define SDVO_OUTPUT_TV_MASK         (SDVO_OUTPUT_COMPOSITE_MASK | SDVO_OUTPUT_SVIDEO_MASK | SDVO_OUTPUT_COMPONENT_MASK)

#define SDVO_INPUT_NEEDS_STALL      0x80    // In byte 5 of the second half of a timing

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
    // Honor clock stretching for a bounded time. The processor of a monitor needs more of it than its EDID.
    const ULONG Patience = Dev->DdcSlow ? 250 : 50;
    for (ULONG i = 0; Clock && i < Patience && !(IntelRead32(Dev, Gpio) & GEN3_GPIO_CLOCK_VAL_IN); ++i)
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

static VOID SdvoDelay(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static BOOLEAN SdvoCommand(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Opcode,
                           _In_reads_(ArgCount) const UCHAR* Args, _In_ ULONG ArgCount,
                           _Out_writes_(ReplyCount) UCHAR* Reply, _In_ ULONG ReplyCount)
{
    UCHAR Status = 0;
    if (!SdvoSend(Dev, Opcode, Args, ArgCount)) return FALSE;
    // The load of a TV takes longer to measure.
    if (Opcode == SDVO_GET_ATTACHED_DISPLAYS && Dev->SdvoTvOutputs) SdvoDelay(30);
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
VOID Gen3SdvoWritePort(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port, _In_ ULONG Value)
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

static ULONG CountBits(_In_ ULONG Value)
{
    ULONG n = 0;
    for (; Value; Value &= Value - 1) ++n;
    return n;
}

VOID Gen3ForgetSdvo(_Inout_ INTEL_HW_DEVICE* Dev)
{
    Dev->SdvoPort = Dev->SdvoDdcBus = 0;
    Dev->DviPins = 0;
    RtlZeroMemory(&Dev->Dp, sizeof(Dev->Dp));
    Dev->SdvoTvOutputs = 0;
    Dev->Tv = INTEL_TV_NOWHERE;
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

    USHORT Output = 0;
    if (Outputs & SDVO_OUTPUT_TMDS0) Output = SDVO_OUTPUT_TMDS0;
    else if (Outputs & SDVO_OUTPUT_TMDS1) Output = SDVO_OUTPUT_TMDS1;
    // No Pineview board has an encoder for a TV, and its PLL would need other divisors.
    Dev->SdvoTvOutputs = Dev->ChipInfo->IsPineview ? 0 : Outputs & SDVO_OUTPUT_TV_MASK;
    if (!Output && !Dev->SdvoTvOutputs) return FALSE;

    UCHAR Reply[2] = { 0, 0 };
    USHORT Displays = 0;
    if (SdvoCommand(Dev, SDVO_GET_ATTACHED_DISPLAYS, NULL, 0, Reply, sizeof(Reply))) Displays = (USHORT)(Reply[0] | Reply[1] << 8);
    Dev->SdvoPort = Port;

    // One of both, DVI if there is nothing yet
    if (!Output || (!(Displays & Output) && (Displays & Dev->SdvoTvOutputs)))
    {
        *Attached = (Displays & Dev->SdvoTvOutputs) != 0;
        Dev->SdvoOutput = Dev->SdvoTvOutputs & (0 - Dev->SdvoTvOutputs); // Any, until a cable is found
        Dev->SdvoDdcBus = 0;
        Dev->Tv = INTEL_TV_SDVO;
        IGFX_LOG_INFO("SDVO TV outputs %04X attached=%u", Dev->SdvoTvOutputs, *Attached);
        return TRUE;
    }
    *Attached = (Displays & Output) != 0;
    Dev->Tv = INTEL_TV_NOWHERE;
    Dev->SdvoTvOutputs = 0;
    Dev->SdvoOutput = Output;
    // Encoder DDC buses are numbered from 1: RGB outputs first, then TMDS.
    ULONG Earlier = Outputs & (SDVO_OUTPUT_RGB_MASK | SDVO_OUTPUT_TMDS0);
    if (Output == SDVO_OUTPUT_TMDS1) Earlier |= SDVO_OUTPUT_TMDS1;
    Dev->SdvoDdcBus = (UCHAR)(1u << min(CountBits(Earlier), 3u));
    IGFX_LOG_INFO("SDVO DVI output %04X attached=%u ddc=%02X", Output, *Attached, Dev->SdvoDdcBus);
    return TRUE;
}

BOOLEAN Gen3HasEncoder(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Port)
{
    PAGED_CODE();

    UCHAR Caps[8];
    const UCHAR Before = Dev->SdvoSlave;
    Dev->SdvoSlave = Port == INTEL_REG_SDVOB ? 0x70 : 0x72;
    const BOOLEAN Found = SdvoCommand(Dev, SDVO_GET_DEVICE_CAPS, NULL, 0, Caps, sizeof(Caps));
    Dev->SdvoSlave = Before;
    return Found;
}

// The pins of the monitor at the DVI port
static __inline ULONG DviPins(_In_ const INTEL_HW_DEVICE* Dev)
{
    return Dev->DviPins ? Dev->DviPins : INTEL_REG_GPIOE;
}

// The encoder uses GPIOE for the monitor behind it. It forwards only the next transaction, so this
// must come right before that, with no status read between.
static BOOLEAN SwitchToMonitor(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio)
{
    return Gpio != INTEL_REG_GPIOE || Dev->DviPins || SdvoSend(Dev, SDVO_SET_CONTROL_BUS_SWITCH, &Dev->SdvoDdcBus, 1);
}

static BOOLEAN IsBlockGood(_In_reads_(128) const UCHAR* Block)
{
    UCHAR Sum = 0;
    for (ULONG i = 0; i < 128; ++i) Sum = (UCHAR)(Sum + Block[i]);
    return Sum == 0;
}

// An EDID over one of the pin pairs
static BOOLEAN ReadEdidOver(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _Out_writes_(128) UCHAR* Edid)
{
    static const UCHAR Header[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    const ULONG Saved = IntelRead32(Dev, Gpio) & GEN3_GPIO_PULLUP_DISABLE;
    BOOLEAN Ok = FALSE;
    for (ULONG Retry = 0; Retry < 4 && !Ok; ++Retry)
        Ok = SwitchToMonitor(Dev, Gpio) && I2cReadBlock(Dev, Gpio, 0xA0, 0, Edid, 128) &&
             RtlCompareMemory(Edid, Header, sizeof(Header)) == sizeof(Header);
    IntelWrite32(Dev, Gpio, Saved);
    IntelPostingRead32(Dev, Gpio);
    return Ok;
}

// The monitor whose EDID came from these pins. Its extension follows, if it has one.
static VOID AdoptEdid(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Gpio, _In_reads_(128) const UCHAR* Edid, _Inout_ INTEL_MONITOR* Monitor)
{
    PAGED_CODE();

    Monitor->HasEdid = TRUE;
    Monitor->Bus = Gpio;
    RtlCopyMemory(Monitor->Edid, Edid, 128);
    if (Edid[126] == 0) return;
    UCHAR* const Extension = Monitor->Edid + 128;
    const ULONG Saved = IntelRead32(Dev, Gpio) & GEN3_GPIO_PULLUP_DISABLE;
    BOOLEAN Ok = FALSE;
    for (ULONG Retry = 0; Retry < 4 && !Ok; ++Retry)
        Ok = SwitchToMonitor(Dev, Gpio) && I2cReadBlock(Dev, Gpio, 0xA0, 128, Extension, 128) && IsBlockGood(Extension);
    IntelWrite32(Dev, Gpio, Saved);
    IntelPostingRead32(Dev, Gpio);
    if (!Ok) RtlZeroMemory(Extension, 128);
}

// The processor of a monitor (DDC/CI). It keeps the pace, and a new command needs a pause that the
// caller makes.
NTSTATUS Gen3DdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    const ULONG Saved = IntelRead32(Dev, Bus) & GEN3_GPIO_PULLUP_DISABLE;
    NTSTATUS Status = STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    Dev->DdcSlow = TRUE;
    if (SwitchToMonitor(Dev, Bus))
    {
        I2cStart(Dev, Bus);
        if (I2cWrite(Dev, Bus, INTEL_DDC_CI)) Status = STATUS_SUCCESS;
        for (ULONG i = 0; i < Size && NT_SUCCESS(Status); ++i)
            if (!I2cWrite(Dev, Bus, Data[i])) Status = STATUS_GRAPHICS_I2C_ERROR_TRANSMITTING_DATA;
        I2cStop(Dev, Bus);
    }
    Dev->DdcSlow = FALSE;
    IntelWrite32(Dev, Bus, Saved);
    IntelPostingRead32(Dev, Bus);
    return Status;
}

// With Counted the second byte tells how many follow it, less one. Size is the room in Data then.
NTSTATUS Gen3DdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Bus, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    if (Counted && Size < 3) return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Data, Size);
    const ULONG Saved = IntelRead32(Dev, Bus) & GEN3_GPIO_PULLUP_DISABLE;
    NTSTATUS Status = STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
    Dev->DdcSlow = TRUE;
    if (SwitchToMonitor(Dev, Bus))
    {
        I2cStart(Dev, Bus);
        if (I2cWrite(Dev, Bus, INTEL_DDC_CI | 1))
        {
            Status = STATUS_SUCCESS;
            ULONG Count = Size;
            for (ULONG i = 0; i < Count; ++i)
            {
                Data[i] = I2cRead(Dev, Bus, i != Count - 1);
                if (!Counted || i != 1) continue;
                Count = 3 + (Data[1] & 127u);
                if (Count <= Size) continue;
                Status = STATUS_BUFFER_TOO_SMALL;
                I2cRead(Dev, Bus, FALSE); // Ends it
                break;
            }
        }
        I2cStop(Dev, Bus);
    }
    Dev->DdcSlow = FALSE;
    IntelWrite32(Dev, Bus, Saved);
    IntelPostingRead32(Dev, Bus);
    return Status;
}

static __inline BOOLEAN EdidIsDigital(_In_reads_(128) const UCHAR* Edid)
{
    return (Edid[20] & 0x80) != 0;
}

BOOLEAN Gen3HasDigitalMonitor(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins)
{
    PAGED_CODE();

    UCHAR Edid[128];
    return ReadEdidOver(Dev, Pins, Edid) && EdidIsDigital(Edid);
}

NTSTATUS Gen3ReadEdid(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins, _Out_writes_(128) UCHAR* Edid)
{
    PAGED_CODE();

    if (ReadEdidOver(Dev, Pins, Edid) && IsBlockGood(Edid)) return STATUS_SUCCESS;
    RtlZeroMemory(Edid, 128);
    return STATUS_NO_SUCH_DEVICE;
}

NTSTATUS Gen3ReadPanelEdid(_In_ INTEL_HW_DEVICE* Dev, _Out_writes_(128) UCHAR* Edid)
{
    PAGED_CODE();
    return Gen3ReadEdid(Dev, INTEL_REG_GPIOC, Edid);
}

VOID Gen3LogEdid(_In_ PCSTR Name, _In_ const INTEL_MONITOR* Monitor)
{
    PAGED_CODE();

    IGFX_LOG_INFO("%s: %s", Name, Monitor->HasEdid ? "monitor with an EDID" : Monitor->Connected ? "monitor without an EDID" : "nothing");
    for (ULONG i = 0; Monitor->HasEdid && i < (IntelHwHasExtension(Monitor->Edid) ? 256u : 128u); i += 16)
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
    // A Q45 never finishes this while it sends an interlaced picture to VGA. The status still holds the last result
    // then. Waiting for another one would lock the display for two seconds, and a monitor without an EDID would seem
    // to be gone. That it is unplugged shows with the next mode that is not interlaced.
    const ULONG Adpa = IntelRead32(Dev, INTEL_REG_ADPA);
    const ULONG Conf = IntelRead32(Dev, Adpa & GEN3_ADPA_PIPE_SELECT_B ? INTEL_REG_PIPEBCONF : INTEL_REG_PIPEACONF);
    if (IntelIs4Series(Dev) && (Adpa & GEN3_ADPA_DAC_ENABLE) && (Conf & GEN3_PIPECONF_INTERLACE_MASK) &&
        (IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT) & GEN3_HOTPLUG_VGA_SEEN)) return TRUE;
    // It also reports a change, which is none.
    const ULONG Mask = IntelRead32(Dev, INTEL_REG_IMR);
    IntelWrite32(Dev, INTEL_REG_IMR, Mask | GEN3_IRQ_HOTPLUG);
    const ULONG Before = IntelRead32(Dev, INTEL_REG_HOTPLUG_EN) & ~GEN3_HOTPLUG_VGA_SENSE;
    BOOLEAN Done = FALSE;
    // The desktop chips of the 4 series only get it right the second time.
    for (ULONG Times = IntelIs4Series(Dev) && !Dev->ChipInfo->IsMobile ? 2 : 1; Times; --Times)
    {
        IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Before | GEN3_HOTPLUG_VGA_SETTINGS | GEN3_HOTPLUG_VGA_SENSE);
        Done = FALSE;
        for (ULONG Waited = 0; Waited < 1000 && !Done; Waited += 5)
        {
            SdvoDelay(5);
            Done = !(IntelRead32(Dev, INTEL_REG_HOTPLUG_EN) & GEN3_HOTPLUG_VGA_SENSE);
        }
    }
    const ULONG Found = IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Before);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_STAT, Found);
    IntelPostingRead32(Dev, INTEL_REG_HOTPLUG_STAT);
    IntelWrite32(Dev, INTEL_REG_IIR, GEN3_IRQ_HOTPLUG);
    IntelWrite32(Dev, INTEL_REG_IMR, Mask);
    IntelPostingRead32(Dev, INTEL_REG_IMR);
    IGFX_LOG_INFO("Sensing VGA: %08X%s", Found, Done ? "" : ", no answer");
    // Without an answer the last result is better than none. Linux (intel_crt_detect_hotplug in intel_crt.c) goes by
    // the status as well.
    return (Found & GEN3_HOTPLUG_VGA_SEEN) != 0;
}

static BOOLEAN SdvoAttached(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->DviPins) return (IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT) & GEN3_HOTPLUG_DVI_LIVE) != 0;
    UCHAR Reply[2] = { 0, 0 };
    return SdvoCommand(Dev, SDVO_GET_ATTACHED_DISPLAYS, NULL, 0, Reply, sizeof(Reply)) &&
           ((Reply[0] | (Reply[1] << 8)) & Dev->SdvoOutput) != 0;
}

// DVI needs a monitor with a digital EDID, which the DVI standard demands. Everything else is
// VGA. On a DVI-I socket both halves may share either set of pins, and the encoder also senses
// a monitor on the analog ones, so what it says is not enough (seen on an SX280).
VOID Gen3LookAtPins(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG AnalogPins, _In_opt_ GEN3_SENSE DviAttached, _In_ GEN3_SENSE VgaSensed,
                    _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi)
{
    PAGED_CODE();

    RtlZeroMemory(Vga, sizeof(*Vga));
    RtlZeroMemory(Dvi, sizeof(*Dvi));
    UCHAR Analog[128], Link[128];
    BOOLEAN OnAnalog = ReadEdidOver(Dev, AnalogPins, Analog);
    BOOLEAN OnLink = FALSE, Attached = FALSE;
    const BOOLEAN HasDvi = DviAttached != NULL && IntelHasDvi(Dev);
    if (HasDvi)
    {
        Attached = DviAttached(Dev);
        // A failed read costs a DVI monitor its picture, so give one that is sensed more time.
        for (ULONG Try = 0; Try < (Attached && !OnAnalog ? 3u : 1u) && !OnLink; ++Try)
        {
            if (Try) SdvoDelay(50);
            OnLink = ReadEdidOver(Dev, DviPins(Dev), Link);
        }
    }
    const BOOLEAN Sensed = VgaSensed(Dev);

    if (OnLink)
    {
        INTEL_MONITOR* Owner = EdidIsDigital(Link) ? Dvi : Vga;
        AdoptEdid(Dev, DviPins(Dev), Link, Owner);
        // The other half of the same socket, or the same pins twice
        if (OnAnalog && RtlCompareMemory(Link, Analog, 128) == 128) OnAnalog = FALSE;
    }
    if (OnAnalog)
    {
        // A digital EDID on the analog pins is a DVI monitor, or a converter behind VGA.
        const BOOLEAN IsDvi = EdidIsDigital(Analog) && HasDvi && !Dvi->HasEdid && (Attached || !Sensed);
        INTEL_MONITOR* Owner = IsDvi ? Dvi : Vga;
        AdoptEdid(Dev, AnalogPins, Analog, Owner);
    }
    Dvi->Connected = Dvi->HasEdid;
    Vga->Connected = Vga->HasEdid || Sensed;
    Gen3LogEdid("VGA", Vga);
    if (HasDvi) Gen3LogEdid("DVI", Dvi);
}

VOID Gen3LookAtPorts(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga, _Out_ INTEL_MONITOR* Dvi)
{
    PAGED_CODE();
    Gen3LookAtPins(Dev, INTEL_REG_GPIOA, SdvoAttached, SenseVga, Vga, Dvi);
}

VOID Gen3LookAtVga(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Vga)
{
    PAGED_CODE();
    INTEL_MONITOR Nothing;
    Gen3LookAtPins(Dev, INTEL_REG_GPIOA, NULL, SenseVga, Vga, &Nothing);
}

static const struct { ULONG Port; UCHAR Slave; } g_Encoders[] =
{
    { INTEL_REG_SDVOB, 0x70 },
    { INTEL_REG_SDVOC, 0x72 },
};

BOOLEAN Gen3FindDviMonitor(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Encoder)
{
    PAGED_CODE();

    // Of two encoders the one with a monitor, or else the one with a TV
    ULONG First = RTL_NUMBER_OF(g_Encoders);
    BOOLEAN Attached, TvFound = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Encoders); ++i)
    {
        if (!SdvoProbe(Dev, g_Encoders[i].Port, g_Encoders[i].Slave, &Attached)) continue;
        if (First == RTL_NUMBER_OF(g_Encoders)) First = i;
        if (Dev->Tv == INTEL_TV_SDVO)
        {
            if (Attached && !TvFound) First = i;
            TvFound = TvFound || Attached;
            continue;
        }
        for (ULONG Try = 0; Try < (Attached ? 3u : 1u); ++Try)
        {
            UCHAR Edid[128];
            if (Try) SdvoDelay(50);
            if ((!ReadEdidOver(Dev, INTEL_REG_GPIOE, Edid) || !EdidIsDigital(Edid)) &&
                (!ReadEdidOver(Dev, INTEL_REG_GPIOA, Edid) || !EdidIsDigital(Edid))) continue;
            IGFX_LOG_INFO("DVI monitor on SDVO%c", g_Encoders[i].Port == INTEL_REG_SDVOB ? 'B' : 'C');
            *Encoder = i;
            return TRUE;
        }
    }
    *Encoder = First;
    return FALSE;
}

VOID Gen3UseEncoder(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Encoder)
{
    PAGED_CODE();

    BOOLEAN Attached;
    if (Encoder < RTL_NUMBER_OF(g_Encoders) && SdvoProbe(Dev, g_Encoders[Encoder].Port, g_Encoders[Encoder].Slave, &Attached))
        IGFX_LOG_INFO("%s on SDVO%c", Dev->Tv == INTEL_TV_SDVO ? "TV" : "No monitor yet, DVI", g_Encoders[Encoder].Port == INTEL_REG_SDVOB ? 'B' : 'C');
    else Gen3ForgetSdvo(Dev); // Only VGA
}

// Is there a panel, and which encoder drives DVI or a TV? The port registers may hold what this driver
// wrote before a restart, so they say nothing.
VOID Gen3DetectOutput(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    IGFX_LOG_INFO("Display before: SDVOB=%08X SDVOC=%08X ADPA=%08X PIPEA=%08X PIPEB=%08X DPLLA=%08X DPLLB=%08X",
                  IntelRead32(Dev, INTEL_REG_SDVOB), IntelRead32(Dev, INTEL_REG_SDVOC), IntelRead32(Dev, INTEL_REG_ADPA),
                  IntelRead32(Dev, INTEL_REG_PIPEACONF), IntelRead32(Dev, INTEL_REG_PIPEBCONF),
                  IntelRead32(Dev, INTEL_REG_DPLL_A), IntelRead32(Dev, INTEL_REG_DPLL_B));

    // Release the pins from the hardware I2C engine before bit-banging them.
    IntelWrite32(Dev, INTEL_REG_GMBUS0, 0);

    if (Dev->ChipInfo->HasPanelPort && Gen3PanelLit(Dev)) return;
    const BOOLEAN DacOn = (IntelRead32(Dev, INTEL_REG_ADPA) & GEN3_ADPA_DAC_ENABLE) != 0;
    ULONG Encoder;
    if (Gen3FindDviMonitor(Dev, &Encoder)) return;

    // Nothing is lit, for example after the monitor was off or another driver was replaced.
    if (Dev->ChipInfo->HasPanelPort && !DacOn)
    {
        UCHAR Edid[128];
        if ((NT_SUCCESS(Gen3ReadPanelEdid(Dev, Edid)) && Gen3PanelFromEdid(Dev, Edid)) ||
            (Gen3PanelWakeEdid(Dev, Edid) && Gen3PanelFromEdid(Dev, Edid)))
        {
            Gen3ForgetSdvo(Dev);
            return;
        }
    }
    Gen3UseEncoder(Dev, Encoder);
}

BOOLEAN Gen3WatchMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->ChipInfo->HasDpllMultiplier || Dev->Panel || Dev->Tv != INTEL_TV_NOWHERE || !Dev->Powered) return FALSE;
    ULONG Enable = GEN3_HOTPLUG_VGA | GEN3_HOTPLUG_VGA_SETTINGS;
    if (Dev->SdvoDdcBus)
    {
        UCHAR Can[2] = { 0, 0 };
        const USHORT Output = Dev->SdvoOutput;
        if (!SdvoCommand(Dev, SDVO_GET_HOT_PLUG_SUPPORT, NULL, 0, Can, sizeof(Can)) || !((Can[0] | Can[1] << 8) & Output) ||
            !SdvoSet16(Dev, SDVO_SET_ACTIVE_HOT_PLUG, Output)) return FALSE;
        Enable |= Dev->SdvoSlave == 0x70 ? GEN3_HOTPLUG_SDVOB : GEN3_HOTPLUG_SDVOC;
    }
    if (Dev->DviPins) Enable |= Dev->SdvoPort == INTEL_REG_SDVOB ? GEN3_HOTPLUG_DVIB : GEN3_HOTPLUG_DVIC;
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_EN, Enable);
    IntelWrite32(Dev, INTEL_REG_HOTPLUG_STAT, IntelRead32(Dev, INTEL_REG_HOTPLUG_STAT));
    Dev->MonitorIrq = TRUE;
    IntelWrite32(Dev, INTEL_REG_IMR, IntelRead32(Dev, INTEL_REG_IMR) & ~GEN3_IRQ_HOTPLUG);
    IntelWrite32(Dev, INTEL_REG_IER, IntelRead32(Dev, INTEL_REG_IER) | GEN3_IRQ_HOTPLUG);
    IntelPostingRead32(Dev, INTEL_REG_IER);
    IGFX_LOG_INFO("Waiting for monitors, %08X", Enable);
    return TRUE;
}

BOOLEAN Gen3Answers(_In_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pins, _In_ UCHAR Address)
{
    PAGED_CODE();

    const ULONG Saved = IntelRead32(Dev, Pins) & GEN3_GPIO_PULLUP_DISABLE;
    BOOLEAN Answer = FALSE;
    if (SwitchToMonitor(Dev, Pins))
    {
        I2cStart(Dev, Pins);
        Answer = I2cWrite(Dev, Pins, Address);
        I2cStop(Dev, Pins);
    }
    IntelWrite32(Dev, Pins, Saved);
    IntelPostingRead32(Dev, Pins);
    return Answer;
}

// Only whether something answers on the pins, which takes a millisecond. A TV takes a few frames.
ULONG Gen3SeenMonitors(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Pins[] = { INTEL_REG_GPIOA, DviPins(Dev) };
    ULONG Seen = 0;
    const ULONG Cable = Gen3TvLook(Dev);
    if (Cable != INTEL_TV_NONE) Seen |= 2u << Cable;
    if (Dev->Panel) return Seen;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Pins); ++i)
    {
        if (i == 1 && Dev->SdvoDdcBus == 0 && !Dev->DviPins) break;
        if (Gen3Answers(Dev, Pins[i], 0xA0)) Seen |= 1u << i;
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

    if (Dev->SdvoPort && !Dev->DviPins) SdvoSet16(Dev, SDVO_SET_ACTIVE_OUTPUTS, 0);
    static const ULONG Ports[] = { INTEL_REG_SDVOB, INTEL_REG_SDVOC };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Ports); ++i)
    {
        const ULONG v = IntelRead32(Dev, Ports[i]);
        if (v & GEN3_SDVO_ENABLE) Gen3SdvoWritePort(Dev, Ports[i], v & ~GEN3_SDVO_ENABLE);
    }
}

// Both halves of a timing, with the same layout as in an EDID. An encoder wants the lines of the whole
// frame for an interlaced one.
static VOID SdvoPack(_In_ const INTEL_DISPLAY_TIMING* Timing, _Out_writes_(16) UCHAR* Raw)
{
    PAGED_CODE();

    const ULONG Clock = Timing->PixelClockKHz / 10;
    const ULONG HBlank = Timing->HTotal - Timing->HActive;
    const ULONG VBlank = Timing->VTotal - Timing->VActive;
    const ULONG HOff = Timing->HSyncStart - Timing->HActive;
    const ULONG VOff = Timing->VSyncStart - Timing->VActive;
    const ULONG HSync = Timing->HSyncEnd - Timing->HSyncStart;
    const ULONG VSync = Timing->VSyncEnd - Timing->VSyncStart;
    const UCHAR Packed[16] =
    {
        (UCHAR)Clock, (UCHAR)(Clock >> 8),
        (UCHAR)Timing->HActive, (UCHAR)HBlank,
        (UCHAR)(((Timing->HActive >> 8) << 4) | ((HBlank >> 8) & 0xF)),
        (UCHAR)Timing->VActive, (UCHAR)VBlank,
        (UCHAR)(((Timing->VActive >> 8) << 4) | ((VBlank >> 8) & 0xF)),

        (UCHAR)HOff, (UCHAR)HSync,
        (UCHAR)(((VOff & 0xF) << 4) | (VSync & 0xF)),
        (UCHAR)(((HOff & 0x300) >> 2) | ((HSync & 0x300) >> 4) | ((VOff & 0x30) >> 2) | ((VSync & 0x30) >> 4)),
        (UCHAR)(0x18 | (Timing->HSyncPositive ? 2 : 0) | (Timing->VSyncPositive ? 4 : 0) | (Timing->Interlaced ? 0x80 : 0)),
        0,
        (UCHAR)(VOff & 0xC0),
        0,
    };
    RtlCopyMemory(Raw, Packed, sizeof(Packed));
}

static VOID SdvoUnpack(_In_reads_(16) const UCHAR* r, _Out_ INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    RtlZeroMemory(Timing, sizeof(*Timing));
    Timing->PixelClockKHz = (r[0] | r[1] << 8) * 10u;
    Timing->HActive = r[2] | (r[4] & 0xF0u) << 4;
    Timing->HTotal = Timing->HActive + (r[3] | (r[4] & 0x0Fu) << 8);
    Timing->VActive = r[5] | (r[7] & 0xF0u) << 4;
    Timing->VTotal = Timing->VActive + (r[6] | (r[7] & 0x0Fu) << 8);
    Timing->HSyncStart = Timing->HActive + (r[8] | (r[11] & 0xC0u) << 2);
    Timing->HSyncEnd = Timing->HSyncStart + (r[9] | (r[11] & 0x30u) << 4);
    Timing->VSyncStart = Timing->VActive + (r[10] >> 4 | (r[11] & 0x0Cu) << 2 | (r[14] & 0xC0u));
    Timing->VSyncEnd = Timing->VSyncStart + ((r[10] & 0x0Fu) | (r[11] & 0x03u) << 4);
    Timing->HSyncPositive = (r[12] & 2) != 0;
    Timing->VSyncPositive = (r[12] & 4) != 0;
}

static BOOLEAN SdvoTiming(_In_ INTEL_HW_DEVICE* Dev, _In_ UCHAR Opcode, _In_reads_(16) const UCHAR* Raw)
{
    PAGED_CODE();
    return SdvoCommand(Dev, Opcode, Raw, 8, NULL, 0) && SdvoCommand(Dev, (UCHAR)(Opcode + 1), Raw + 8, 8, NULL, 0);
}

// The number of the signal in the encoder's list, for Dev->TvCable. Component video has more than
// one name for each, and older encoders know only the ones of the color system.
static ULONG SdvoTvFormat(_In_ INTEL_HW_DEVICE* Dev, _Out_ BOOLEAN* Known)
{
    PAGED_CODE();

    static const UCHAR Colors[] = { 0, 1, 3, 3 };
    static const UCHAR Component[] = { 40, 41, 39, 42, 37, 38, 25, 23 }; // Like g_Gen3TvStandards
    const ULONG Color = Colors[min(Dev->TvFormat, RTL_NUMBER_OF(Colors) - 1)];
    UCHAR Formats[6] = {};
    SdvoSet16(Dev, SDVO_SET_TARGET_OUTPUT, Dev->SdvoOutput);
    const BOOLEAN Answer = SdvoCommand(Dev, SDVO_GET_TV_FORMATS, NULL, 0, Formats, sizeof(Formats));
    ULONG Wanted = Dev->TvCable == INTEL_TV_COMPONENT ? Component[Gen3TvStandard(Dev)] : Color;
    if (Dev->TvFormat == INTEL_TV_SECAM && Dev->TvCable != INTEL_TV_COMPONENT)
    {
        // B, D, G, K, K1 and L differ only on the air.
        for (ULONG Secam = 12; Secam <= 17 && Wanted == Color; ++Secam)
            if (Formats[Secam / 8] >> (Secam % 8) & 1) Wanted = Secam;
        if (Wanted == Color) IGFX_LOG_WARN("The TV encoder does not know SECAM, so this is PAL");
    }
    *Known = Answer && (Formats[Wanted / 8] >> (Wanted % 8) & 1);
    return *Known ? Wanted : Color;
}

static BOOLEAN SdvoSetTvFormat(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    BOOLEAN Known;
    const ULONG Format = SdvoTvFormat(Dev, &Known);
    UCHAR Bits[6] = {};
    Bits[Format / 8] = (UCHAR)(1u << (Format % 8));
    IGFX_LOG_INFO("SDVO TV format %lu%s", Format, Known ? "" : ", not in the list of the encoder");
    return SdvoCommand(Dev, SDVO_SET_TV_FORMAT, Bits, sizeof(Bits), NULL, 0);
}

BOOLEAN Gen3SdvoKnowsTv(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    BOOLEAN Known;
    SdvoTvFormat(Dev, &Known);
    return Known;
}

// Bit: in the answer to SDVO_GET_PICTURE_CONTROLS. Limits: command for the largest value and the
// usual one, two bytes each.
static const struct { UCHAR Bit, Limits, Set; ULONG Control; INT32 IGFX_TV_SETTINGS::*Value; } g_SdvoControls[] =
{
    { 7,  0x61, 0x63, IGFX_TV_SIZE,       &IGFX_TV_SETTINGS::Width },
    { 8,  0x64, 0x66, IGFX_TV_SIZE,       &IGFX_TV_SETTINGS::Height },
    { 9,  0x67, 0x69, IGFX_TV_POSITION,   &IGFX_TV_SETTINGS::X },
    { 10, 0x6A, 0x6C, IGFX_TV_POSITION,   &IGFX_TV_SETTINGS::Y },
    { 5,  0x5B, 0x5D, IGFX_TV_BRIGHTNESS, &IGFX_TV_SETTINGS::Brightness },
    { 6,  0x5E, 0x60, IGFX_TV_CONTRAST,   &IGFX_TV_SETTINGS::Contrast },
    { 3,  0x55, 0x57, IGFX_TV_SATURATION, &IGFX_TV_SETTINGS::Saturation },
    { 4,  0x58, 0x5A, IGFX_TV_HUE,        &IGFX_TV_SETTINGS::Hue },
    { 11, 0x6D, 0x6F, IGFX_TV_SHARPNESS,  &IGFX_TV_SETTINGS::Sharpness },
    { 0,  0x4D, 0x4F, IGFX_TV_FLICKER,    &IGFX_TV_SETTINGS::Flicker },
    { 2,  0x52, 0x54, IGFX_TV_FLICKER,    &IGFX_TV_SETTINGS::Flicker }, // Some have only this one
};

static ULONG SdvoControlBits(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    UCHAR Reply[2] = {};
    if (!SdvoSet16(Dev, SDVO_SET_TARGET_OUTPUT, Dev->SdvoOutput) ||
        !SdvoCommand(Dev, SDVO_GET_PICTURE_CONTROLS, NULL, 0, Reply, sizeof(Reply))) return 0;
    const ULONG Bits = Reply[0] | Reply[1] << 8;
    return Bits & 1 ? Bits & ~4u : Bits; // One flicker filter is enough
}

ULONG Gen3SdvoTvControls(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->Powered) return 0;
    const ULONG Bits = SdvoControlBits(Dev);
    ULONG Controls = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_SdvoControls); ++i)
        if (Bits >> g_SdvoControls[i].Bit & 1) Controls |= g_SdvoControls[i].Control;
    return Controls;
}

// What the user changed, after the signal is chosen. An encoder that nobody touched keeps its own values.
static VOID SdvoSetPicture(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    ULONG Bits = 0;
    BOOLEAN Any = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_SdvoControls); ++i) Any = Any || Dev->TvPicture.*g_SdvoControls[i].Value;
    if (Any || Dev->TvPictureSet) Bits = SdvoControlBits(Dev);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_SdvoControls); ++i)
    {
        const auto& c = g_SdvoControls[i];
        UCHAR Reply[4];
        if (!(Bits >> c.Bit & 1) || !SdvoCommand(Dev, c.Limits, NULL, 0, Reply, sizeof(Reply))) continue;
        const LONG Max = Reply[0] | Reply[1] << 8, Usual = min((LONG)(Reply[2] | Reply[3] << 8), Max);
        LONG Part = Dev->TvPicture.*c.Value;
        // Size: 50 to 100 %, and 87 stands for the usual one.
        if (c.Control == IGFX_TV_SIZE && Part) Part = Part > 87 ? (Part - 87) * 100 / 13 : (Part - 87) * 100 / 87;
        const LONG Value = Usual + (Part > 0 ? Max - Usual : Usual) * Part / 100;
        if (!SdvoSet16(Dev, c.Set, (USHORT)Value)) IGFX_LOG_WARN("The TV encoder did not take %ld for control %u", Value, c.Bit);
    }
    Dev->TvPictureSet = Any;
}

ULONG Gen3SdvoTvCable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const struct { USHORT Outputs; ULONG Cable; } Kinds[] =
    {
        { SDVO_OUTPUT_COMPONENT_MASK, INTEL_TV_COMPONENT },
        { SDVO_OUTPUT_SVIDEO_MASK,    INTEL_TV_SVIDEO },
        { SDVO_OUTPUT_COMPOSITE_MASK, INTEL_TV_COMPOSITE },
    };
    UCHAR Reply[2] = { 0, 0 };
    if (!SdvoCommand(Dev, SDVO_GET_ATTACHED_DISPLAYS, NULL, 0, Reply, sizeof(Reply))) return Dev->TvSeen;
    const USHORT Found = (USHORT)(Reply[0] | Reply[1] << 8) & Dev->SdvoTvOutputs;
    if (Dev->PortsOn & INTEL_PORT_TV) return Found & Dev->SdvoOutput ? Dev->TvLit : INTEL_TV_NONE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Kinds); ++i)
    {
        const USHORT Output = Found & Kinds[i].Outputs;
        if (!Output) continue;
        Dev->SdvoOutput = Output & (0 - Output);
        Dev->TvCable = Kinds[i].Cable;
        BOOLEAN Known = TRUE;
        if (Dev->TvCable == INTEL_TV_COMPONENT && Dev->TvComponent) SdvoTvFormat(Dev, &Known);
        if (!Known)
        {
            IGFX_LOG_WARN("The TV encoder does not know component format %lu", Dev->TvComponent);
            Dev->TvComponent = Dev->TvPicture.Component = 0;
        }
        return Dev->TvCable;
    }
    return INTEL_TV_NONE;
}

BOOLEAN Gen3SdvoTvTiming(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const INTEL_DISPLAY_TIMING* Timing, _Out_ INTEL_DISPLAY_TIMING* Link)
{
    PAGED_CODE();

    UCHAR Raw[16];
    const ULONG Clock = Timing->PixelClockKHz / 10;
    const UCHAR Wanted[7] = { (UCHAR)Clock, (UCHAR)(Clock >> 8), (UCHAR)Timing->HActive, (UCHAR)(Timing->HActive >> 8),
                              (UCHAR)Timing->VActive, (UCHAR)(Timing->VActive >> 8), 0 };
    const UCHAR Input = 0;
    SdvoPack(Timing, Raw);
    SdvoSetTvFormat(Dev);
    SdvoSet16(Dev, SDVO_SET_TARGET_OUTPUT, Dev->SdvoOutput);
    SdvoTiming(Dev, SDVO_SET_OUTPUT_TIMINGS, Raw);
    const BOOLEAN Ok = SdvoCommand(Dev, SDVO_SET_TARGET_INPUT, &Input, 1, NULL, 0) &&
                       SdvoCommand(Dev, SDVO_CREATE_INPUT_TIMINGS, Wanted, sizeof(Wanted), NULL, 0) &&
                       SdvoCommand(Dev, SDVO_GET_NEW_INPUT_TIMINGS, NULL, 0, Dev->SdvoInput, 8) &&
                       SdvoCommand(Dev, SDVO_GET_NEW_INPUT_TIMINGS + 1, NULL, 0, Dev->SdvoInput + 8, 8);
    if (Ok) SdvoUnpack(Dev->SdvoInput, Link);
    else RtlZeroMemory(Link, sizeof(*Link));
    const INTEL_DISPLAY_TIMING& t = *Link;
    IGFX_LOG_INFO("TV encoder wants %lux%lu of %lux%lu at %lu kHz, flags %02X", t.HActive, t.VActive, t.HTotal, t.VTotal,
                  t.PixelClockKHz, Dev->SdvoInput[13]);
    return Ok && t.HActive == Timing->HActive && t.VActive == Timing->VActive && t.PixelClockKHz >= 20000 && t.PixelClockKHz <= 200000 &&
           t.HSyncStart < t.HSyncEnd && t.HSyncEnd <= t.HTotal && t.VSyncStart < t.VSyncEnd && t.VSyncEnd <= t.VTotal;
}

VOID Gen3SdvoTvOff(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    SdvoSet16(Dev, SDVO_SET_ACTIVE_OUTPUTS, 0);
}

NTSTATUS Gen3SdvoProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ ULONG Multiplier)
{
    PAGED_CODE();

    const BOOLEAN Tv = Dev->Tv == INTEL_TV_SDVO;
    UCHAR Output[16];
    SdvoPack(Timing, Output);
    const UCHAR* InputTiming = Tv ? Dev->SdvoInput : Output;
    const UCHAR Map[4] = { (UCHAR)Dev->SdvoOutput, (UCHAR)(Dev->SdvoOutput >> 8), 0, 0 };
    const UCHAR Input = 0;
    const UCHAR Dvi = 0;
    const UCHAR Rate = (UCHAR)((Multiplier == 4) ? 8 : Multiplier);

    // Simple DVI encoders have fixed routing, no scaler and no encoding selector.
    // They answer "not supported" to the routing, output timing and encoding
    // commands, which is fine. The input side is what they must accept.
    SdvoCommand(Dev, SDVO_SET_IN_OUT_MAP, Map, sizeof(Map), NULL, 0);
    SdvoSet16(Dev, SDVO_SET_TARGET_OUTPUT, Dev->SdvoOutput);
    SdvoTiming(Dev, SDVO_SET_OUTPUT_TIMINGS, Output);
    const BOOLEAN Target = SdvoCommand(Dev, SDVO_SET_TARGET_INPUT, &Input, 1, NULL, 0);
    SdvoCommand(Dev, SDVO_SET_ENCODE, &Dvi, 1, NULL, 0);
    const BOOLEAN Ok = (!Tv || SdvoSetTvFormat(Dev)) && Target &&
                       SdvoTiming(Dev, SDVO_SET_INPUT_TIMINGS, InputTiming) &&
                       SdvoCommand(Dev, SDVO_SET_CLOCK_RATE_MULT, &Rate, 1, NULL, 0);
    if (!Ok) IGFX_LOG_ERR("SDVO encoder rejected %lux%lu", Timing->HActive, Timing->VActive);

    ULONG Port = IntelRead32(Dev, Dev->SdvoPort);
    Port &= (Dev->SdvoPort == INTEL_REG_SDVOB) ? GEN3_SDVOB_PRESERVE : GEN3_SDVOC_PRESERVE;
    Port |= GEN3_SDVO_PHASE_SELECT | GEN3_SDVO_BORDER_ENABLE | (PipeB ? GEN3_SDVO_PIPE_B : 0);
    if (Tv)
    {
        if (Dev->SdvoInput[13] & SDVO_INPUT_NEEDS_STALL) Port |= GEN3_SDVO_STALL;
        Dev->TvLit = Dev->TvCable;
        SdvoSetPicture(Dev);
    }
    if (!Dev->ChipInfo->HasDpllMultiplier) Port |= (Multiplier - 1) << GEN3_SDVO_PORT_MULTIPLY_SHIFT;
    Gen3SdvoWritePort(Dev, Dev->SdvoPort, Port);
    return Ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID Gen3SdvoEnable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    Gen3SdvoWritePort(Dev, Dev->SdvoPort, IntelRead32(Dev, Dev->SdvoPort) | GEN3_SDVO_ENABLE);

    // Give the encoder at least two frames to lock to the link.
    SdvoDelay(50);

    UCHAR Trained = 0;
    const BOOLEAN Replied = SdvoCommand(Dev, SDVO_GET_TRAINED_INPUTS, NULL, 0, &Trained, 1);
    const BOOLEAN Active = SdvoSet16(Dev, SDVO_SET_ACTIVE_OUTPUTS, Dev->SdvoOutput);
    IGFX_LOG_INFO("SDVO on: port=%08X trained=%02X (reply=%u) active=%u",
                  IntelRead32(Dev, Dev->SdvoPort), Trained, Replied, Active);
}
