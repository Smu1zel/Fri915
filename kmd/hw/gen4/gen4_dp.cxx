/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_dp.cxx

Abstract:

    DisplayPort monitors on the 4 series. The picture goes over one, two, or four lanes, which always
    run at one of two speeds. Before that, the port sends patterns until the monitor can read every
    lane. The monitor says how well it can, over a slow channel of its own (AUX). The same channel
    carries the EDID and DDC/CI.

    These chips cannot send sound over DisplayPort. The ports do not keep the bit that turns it on (bit
    6, measured on a Q45, whose HDMI ports do keep it), and Linux does not offer sound there either.

Environment:

    Kernel mode only

Notes:

    The registers, the clocks, and the start of the link follow intel_dp.c and intel_display.c of
    Linux 3.2, and the speeds of the bus follow intel_cdclk.c of Linux 6.1. They have this license:

    Copyright 2006-2008 Intel Corporation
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
       Keith Packard <keithp@keithp.com>

--*/

#include "bdd.hxx"
#include "gen4_hw.hxx"
#include "gen4_regs.hxx"
#include "gen4_dp.hxx"

#pragma code_seg("PAGE")

// ---- The AUX channel ----

// Requests. The answer has the outcome in the same place: the upper two bits for I2C, the lower two for the rest.
#define AUX_I2C_WRITE       0x0u
#define AUX_I2C_READ        0x1u
#define AUX_I2C_MORE        0x4u    // The transaction goes on after this request
#define AUX_WRITE           0x8u
#define AUX_READ            0x9u
#define AUX_REFUSED         0x5u
#define AUX_LATER           0xAu

#define AUX_MESSAGE         20u     // The most that fits, with the header
#define AUX_DATA            16u

// Registers of the monitor
#define DPCD_CAPS           0x000u
#define DPCD_LINK_RATE      0x100u  // Followed by the number of lanes
#define DPCD_PATTERN        0x102u  // Followed by the strength of each lane
#define DPCD_SPREAD         0x107u  // Followed by the coding
#define DPCD_SINK_COUNT     0x200u
#define DPCD_EVENTS         0x201u
#define DPCD_LANE_STATUS    0x202u
#define DPCD_POWER          0x600u

#define DPCD_REVISION_1_1   0x11u
#define DPCD_ENHANCED       0x80u   // In the number of lanes
#define DPCD_BRANCH         0x01u   // In caps byte 5: a converter for another kind of monitor
#define DPCD_BRANCH_WATCHES 0x08u   // In caps byte 0x80: it knows whether that monitor is there
#define DPCD_NO_SCRAMBLING  0x20u   // With a pattern
#define DPCD_CODING_8B10B   0x01u
#define DPCD_POWER_ON       0x01u
#define DPCD_POWER_SAVE     0x02u

#define DPCD_CLOCK_DONE     0x1u    // For each lane
#define DPCD_LANE_DONE      0x7u
#define DPCD_LANES_ALIGNED  0x1u

#define DDC_EDID            0x50u

// The channel runs at 1 MHz, and the chip makes that from the bus clock, which is a quarter of the FSB.
static ULONG AuxDivider(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const USHORT Desktop[8] = { 266, 133, 200, 166, 333, 100, 400, 133 };
    static const USHORT Mobile[8] = { 100, 133, 200, 166, 133, 133, 266, 333 };
    const ULONG Fsb = IntelRead32(Dev, GEN4_REG_CLKCFG) & GEN4_CLKCFG_FSB_MASK;
    return (Dev->ChipInfo->IsMobile ? Mobile : Desktop)[Fsb] / 2u;
}

static ULONG AuxWait(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Control = Dev->Dp.Port + GEN4_DP_AUX_CONTROL;
    ULONG Status = IntelRead32(Dev, Control);
    for (ULONG Waited = 0; Waited < 5000 && (Status & GEN4_AUX_BUSY); Waited += 50)
    {
        KeStallExecutionProcessor(50);
        Status = IntelRead32(Dev, Control);
    }
    return Status;
}

// The size of the answer, or 0 without one
static ULONG AuxExchange(_In_ const INTEL_HW_DEVICE* Dev, _In_reads_(Size) const UCHAR* Request, _In_ ULONG Size,
                         _Out_writes_(AUX_MESSAGE) UCHAR* Answer)
{
    PAGED_CODE();

    const ULONG Control = Dev->Dp.Port + GEN4_DP_AUX_CONTROL, Data = Control + sizeof(ULONG);
    RtlZeroMemory(Answer, AUX_MESSAGE);
    if (AuxWait(Dev) & GEN4_AUX_BUSY) return 0;
    for (ULONG Try = 0; Try < 5; ++Try)
    {
        for (ULONG i = 0; i < Size; i += 4)
        {
            ULONG Word = 0;
            for (ULONG k = 0; k < 4 && i + k < Size; ++k) Word |= (ULONG)Request[i + k] << (24 - 8 * k);
            IntelWrite32(Dev, Data + i, Word);
        }
        IntelWrite32(Dev, Control, GEN4_AUX_BUSY | GEN4_AUX_CLEAR | (Size << GEN4_AUX_SIZE_SHIFT) | GEN4_AUX_PRECHARGE | AuxDivider(Dev));
        const ULONG Status = AuxWait(Dev);
        if (Status & GEN4_AUX_BUSY) return 0;
        IntelWrite32(Dev, Control, Status | GEN4_AUX_CLEAR);
        if ((Status & GEN4_AUX_DONE) && !(Status & GEN4_AUX_ERRORS))
        {
            const ULONG Got = min((Status >> GEN4_AUX_SIZE_SHIFT) & GEN4_AUX_SIZE_MASK, AUX_MESSAGE);
            for (ULONG i = 0; i < Got; ++i) Answer[i] = (UCHAR)(IntelRead32(Dev, Data + (i & ~3u)) >> (24 - 8 * (i & 3)));
            return Got;
        }
        KeStallExecutionProcessor(400); // A monitor may take that long to get ready.
    }
    return 0;
}

// One request, which the monitor may put off. Size is up to AUX_DATA, and may be less after a read. With a
// size of zero, only the address goes out, which ends an I2C transaction.
static BOOLEAN AuxRequest(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Command, _In_ ULONG Address, _Inout_updates_(*Size) UCHAR* Data,
                          _Inout_ ULONG* Size)
{
    PAGED_CODE();

    const BOOLEAN Read = (Command & 1) != 0;
    UCHAR Request[AUX_MESSAGE] = { (UCHAR)(Command << 4), (UCHAR)(Address >> 8), (UCHAR)Address, (UCHAR)(*Size - 1) };
    UCHAR Answer[AUX_MESSAGE];
    if (!Read) RtlCopyMemory(Request + 4, Data, *Size);
    const ULONG Length = !*Size ? 3 : Read ? 4 : 4 + *Size;
    for (ULONG Try = 0; Try < 32; ++Try)
    {
        const ULONG Got = AuxExchange(Dev, Request, Length, Answer);
        if (Got == 0) return FALSE;
        const ULONG Outcome = Answer[0] >> 4;
        if (Outcome & AUX_REFUSED) return FALSE;
        if (Outcome & AUX_LATER)
        {
            KeStallExecutionProcessor(500);
            continue;
        }
        if (Read)
        {
            *Size = min(*Size, Got - 1);
            RtlCopyMemory(Data, Answer + 1, *Size);
            return TRUE;
        }
        return Got == 1 || Answer[1] >= *Size; // After a part of a write, it says how much it took.
    }
    return FALSE;
}

// A monitor in standby needs a moment to wake up.
static BOOLEAN DpcdAccess(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Command, _In_ ULONG Address, _Inout_updates_(Size) UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    for (ULONG Try = 0; Try < 3; ++Try)
    {
        ULONG Done = Size;
        if (Try) Gen4SleepMs(1);
        if (AuxRequest(Dev, Command, Address, Data, &Done) && Done == Size) return TRUE;
    }
    return FALSE;
}

static BOOLEAN DpcdRead(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Address, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();
    RtlZeroMemory(Data, Size);
    return DpcdAccess(Dev, AUX_READ, Address, Data, Size);
}

static BOOLEAN DpcdWrite(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Address, _In_ UCHAR Value)
{
    PAGED_CODE();
    return DpcdAccess(Dev, AUX_WRITE, Address, &Value, 1);
}

// ---- I2C over it ----

static VOID I2cEnd(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Address)
{
    PAGED_CODE();
    ULONG Nothing = 0;
    UCHAR Unused = 0;
    AuxRequest(Dev, AUX_I2C_READ, Address, &Unused, &Nothing);
}

// Step is the most to ask for at once. The caller ends the transaction if this fails or if More is set.
static BOOLEAN I2cRead(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Address, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size, _In_ ULONG Step,
                       _In_ BOOLEAN More)
{
    PAGED_CODE();

    for (ULONG At = 0; At < Size;)
    {
        ULONG Part = min(Step, Size - At);
        const BOOLEAN Last = !More && At + Part == Size;
        if (!AuxRequest(Dev, Last ? AUX_I2C_READ : AUX_I2C_READ | AUX_I2C_MORE, Address, Data + At, &Part) || Part == 0) return FALSE;
        At += Part;
        // A monitor may send less than it was asked for. After the last request that cannot be made up for,
        // because the transaction is over.
        if (Last && At < Size) return FALSE;
    }
    return TRUE;
}

static BOOLEAN ReadEdidBlock(_In_ const INTEL_HW_DEVICE* Dev, _In_ UCHAR Offset, _Out_writes_(128) UCHAR* Block)
{
    PAGED_CODE();

    // Some monitors cannot answer much at once.
    static const ULONG Steps[] = { AUX_DATA, AUX_DATA, 1 };
    for (ULONG Try = 0; Try < RTL_NUMBER_OF(Steps); ++Try)
    {
        ULONG One = 1;
        UCHAR Where = Offset, Sum = 0;
        if (!AuxRequest(Dev, AUX_I2C_WRITE | AUX_I2C_MORE, DDC_EDID, &Where, &One) || !I2cRead(Dev, DDC_EDID, Block, 128, Steps[Try], FALSE))
        {
            I2cEnd(Dev, DDC_EDID);
            continue;
        }
        for (ULONG i = 0; i < 128; ++i) Sum = (UCHAR)(Sum + Block[i]);
        if (Sum == 0) return TRUE;
    }
    RtlZeroMemory(Block, 128);
    return FALSE;
}

NTSTATUS Gen4DpDdcWrite(_Inout_ INTEL_HW_DEVICE* Dev, _In_reads_(Size) const UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    UCHAR Part[AUX_DATA];
    for (ULONG At = 0; At < Size;)
    {
        ULONG Count = min(AUX_DATA, Size - At);
        RtlCopyMemory(Part, Data + At, Count);
        const BOOLEAN Last = At + Count == Size;
        if (!AuxRequest(Dev, Last ? AUX_I2C_WRITE : AUX_I2C_WRITE | AUX_I2C_MORE, INTEL_DDC_CI >> 1, Part, &Count))
        {
            I2cEnd(Dev, INTEL_DDC_CI >> 1);
            return At ? STATUS_GRAPHICS_I2C_ERROR_TRANSMITTING_DATA : STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
        }
        At += Count;
    }
    return STATUS_SUCCESS;
}

NTSTATUS Gen4DpDdcRead(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Counted, _Out_writes_(Size) UCHAR* Data, _In_ ULONG Size)
{
    PAGED_CODE();

    if (Counted && Size < 3) return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Data, Size);
    const ULONG Address = INTEL_DDC_CI >> 1, Head = Counted ? 2 : 0;
    ULONG Count = Size;
    if (Counted)
    {
        if (!I2cRead(Dev, Address, Data, Head, AUX_DATA, TRUE))
        {
            I2cEnd(Dev, Address);
            return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
        }
        Count = 3 + (Data[1] & 127u);
        if (Count > Size)
        {
            I2cEnd(Dev, Address);
            return STATUS_BUFFER_TOO_SMALL;
        }
    }
    if (I2cRead(Dev, Address, Data + Head, Count - Head, AUX_DATA, FALSE)) return STATUS_SUCCESS;
    I2cEnd(Dev, Address);
    return STATUS_GRAPHICS_I2C_DEVICE_DOES_NOT_EXIST;
}

// ---- The monitor ----

// What the clock of the chip gives for the two speeds that DisplayPort knows. The faster one comes out a bit
// slower than 270 MHz, by less than the standard allows. The picture has the right speed even so, because
// everything is counted from the true one.
#define DP_SLOW_KHZ 162000u
#define DP_FAST_KHZ 268800u

BOOLEAN Gen4DpLook(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    INTEL_DISPLAY_PORT* Dp = &Dev->Dp;
    UCHAR Caps[16];
    if (!Dp->Port || !DpcdRead(Dev, DPCD_CAPS, Caps, sizeof(Caps)) || Caps[0] == 0) return FALSE;
    const ULONG Lanes = Caps[2] & 0x1F;
    if (!Dp->There)
        IGFX_LOG_INFO("DisplayPort %c: revision %02X, speed %02X, lanes %02X", Dp->Port == GEN4_REG_DP_B ? 'B' : 'C', Caps[0], Caps[1], Caps[2]);
    Dp->There = TRUE;
    Dp->Revision = Caps[0];
    Dp->Enhanced = Caps[0] >= DPCD_REVISION_1_1 && (Caps[2] & DPCD_ENHANCED);
    Dp->Branch = Caps[0] >= DPCD_REVISION_1_1 && (Caps[5] & DPCD_BRANCH);
    Dp->WaitMs = (Caps[14] & 0x7F) * 4;
    Dp->MaxLanes = Lanes == 1 || Lanes == 2 ? Lanes : 4;
    Dp->MaxRateKHz = Caps[1] >= GEN4_DP_CODE_FAST ? DP_FAST_KHZ : DP_SLOW_KHZ;
    // A byte in each lane for every symbol, and three bytes for a pixel
    Dp->MaxClockKHz = Dp->MaxRateKHz * Dp->MaxLanes / 3;
    return TRUE;
}

VOID Gen4DpReadMonitor(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ INTEL_MONITOR* Monitor)
{
    PAGED_CODE();

    static const UCHAR Header[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    RtlZeroMemory(Monitor, sizeof(*Monitor));
    UCHAR Branch = 0, Count = 0;
    // Such a converter answers even with nothing behind it.
    if (Dev->Dp.Branch && DpcdRead(Dev, 0x80, &Branch, 1) && (Branch & DPCD_BRANCH_WATCHES) &&
        DpcdRead(Dev, DPCD_SINK_COUNT, &Count, 1) && !(Count & 0xBF)) return;
    if (ReadEdidBlock(Dev, 0, Monitor->Edid) && RtlCompareMemory(Monitor->Edid, Header, sizeof(Header)) == sizeof(Header))
    {
        Monitor->HasEdid = TRUE;
        Monitor->Bus = Dev->Dp.Port + GEN4_DP_AUX_CONTROL;
        if (Monitor->Edid[126]) ReadEdidBlock(Dev, 128, Monitor->Edid + 128);
    }
    Monitor->Connected = Monitor->HasEdid || !Dev->Dp.Branch;
}

// ---- The link ----

BOOLEAN Gen4DpFindLink(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG PixelClockKHz, _Out_ INTEL_DP_LINK* Link)
{
    PAGED_CODE();

    RtlZeroMemory(Link, sizeof(*Link));
    if (!Dev->Dp.There) return TRUE;
    static const ULONG Rates[] = { DP_SLOW_KHZ, DP_FAST_KHZ };
    for (ULONG Lanes = 1; Lanes <= Dev->Dp.MaxLanes; Lanes *= 2)
        for (ULONG i = 0; i < RTL_NUMBER_OF(Rates) && Rates[i] <= Dev->Dp.MaxRateKHz; ++i)
        {
            if (PixelClockKHz * 3 > Rates[i] * Lanes) continue;
            Link->RateKHz = Rates[i];
            Link->Lanes = Lanes;
            Link->Enhanced = Dev->Dp.Enhanced;
            return TRUE;
        }
    return FALSE;
}

GEN3_PLL Gen4DpPll(_In_ const INTEL_DP_LINK* Link)
{
    PAGED_CODE();

    GEN3_PLL Pll = {};
    const BOOLEAN Fast = Link->RateKHz == DP_FAST_KHZ;
    Pll.N = Fast ? 1 : 2;
    Pll.M1 = Fast ? 14 : 23;
    Pll.M2 = Fast ? 2 : 8;
    Pll.P1 = Fast ? 1 : 2;
    Pll.P2 = 10;
    Pll.DotKHz = Link->RateKHz;
    return Pll;
}

static VOID WritePort(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Port, _In_ ULONG Value)
{
    PAGED_CODE();
    IntelWrite32(Dev, Port, Value);
    IntelPostingRead32(Dev, Port);
}

VOID Gen4DpProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing, _In_ const INTEL_DP_LINK* Link)
{
    PAGED_CODE();

    Dev->Dp.Link = *Link;
    Dev->Dp.Control = ((Link->Lanes - 1) << GEN4_DP_LANES_SHIFT) | (Link->Enhanced ? GEN4_DP_ENHANCED : 0) | (PipeB ? GEN4_DP_PIPE_B : 0) |
                      (Timing->HSyncPositive ? GEN4_SDVO_HSYNC_ACTIVE_HIGH : 0) |
                      (Timing->VSyncPositive ? GEN4_SDVO_VSYNC_ACTIVE_HIGH : 0);
    // How much of the link the picture fills, for the port, and how its clocks relate, for the monitor
    const ULONG Pipe = PipeB ? GEN3_PLANE_B : 0;
    IntelWrite32(Dev, Pipe + GEN4_REG_DP_DATA_M_A, GEN4_DP_UNIT_64 | (Timing->PixelClockKHz * 3));
    IntelWrite32(Dev, Pipe + GEN4_REG_DP_DATA_N_A, Link->RateKHz * Link->Lanes);
    IntelWrite32(Dev, Pipe + GEN4_REG_DP_LINK_M_A, Timing->PixelClockKHz);
    IntelWrite32(Dev, Pipe + GEN4_REG_DP_LINK_N_A, Link->RateKHz);
    IntelPostingRead32(Dev, Pipe + GEN4_REG_DP_LINK_N_A);
}

// The strength of the signal, in the format of the monitor's registers. Bits 0 and 1 are the voltage, and bits
// 3 and 4 are the pre-emphasis, which raises the voltage briefly after every change to make up for losses in the
// cable. Bits 2 and 5 tell the monitor that the port cannot go any higher.
#define DRIVE_VOLTAGE(Drive)    ((Drive) & 3u)
#define DRIVE_EMPHASIS(Drive)   (((Drive) >> 3) & 3u)
#define DRIVE_MOST_VOLTAGE      2u  // The port has one more, but not at the speeds of DisplayPort.

static UCHAR MakeDrive(_In_ ULONG Voltage, _In_ ULONG Emphasis)
{
    PAGED_CODE();

    Voltage = min(Voltage, DRIVE_MOST_VOLTAGE);
    const ULONG Most = Voltage == DRIVE_MOST_VOLTAGE ? 1 : 2;
    Emphasis = min(Emphasis, Most);
    return (UCHAR)(Voltage | (Voltage == DRIVE_MOST_VOLTAGE ? 4 : 0) | (Emphasis << 3) | (Emphasis == Most ? 0x20 : 0));
}

// Checks whether every lane in use has reached the wanted state. Status has the six bytes from DPCD_LANE_STATUS
// on: four bits for the state of each lane, one byte for the alignment between them, one that is not needed here,
// and four bits for the strength that each lane asks for.
static BOOLEAN LanesHave(_In_ const INTEL_HW_DEVICE* Dev, _In_reads_(6) const UCHAR* Status, _In_ UCHAR Wanted)
{
    PAGED_CODE();

    for (ULONG i = 0; i < Dev->Dp.Link.Lanes; ++i)
        if (((Status[i / 2] >> (i % 2 * 4)) & Wanted) != Wanted) return FALSE;
    return Wanted != DPCD_LANE_DONE || (Status[2] & DPCD_LANES_ALIGNED);
}

static UCHAR WantedDrive(_In_ const INTEL_HW_DEVICE* Dev, _In_reads_(6) const UCHAR* Status)
{
    PAGED_CODE();

    ULONG Voltage = 0, Emphasis = 0;
    for (ULONG i = 0; i < Dev->Dp.Link.Lanes; ++i)
    {
        const ULONG Wish = Status[4 + i / 2] >> (i % 2 * 4);
        Voltage = max(Voltage, Wish & 3);
        Emphasis = max(Emphasis, (Wish >> 2) & 3);
    }
    return MakeDrive(Voltage, Emphasis);
}

static BOOLEAN SendPattern(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Pattern, _In_ UCHAR Drive)
{
    PAGED_CODE();

    WritePort(Dev, Dev->Dp.Port, Dev->Dp.Control | GEN4_DP_ENABLE | ((Pattern - 1) << GEN4_DP_PATTERN_SHIFT) |
                                     (DRIVE_VOLTAGE(Drive) << GEN4_DP_VOLTAGE_SHIFT) | (DRIVE_EMPHASIS(Drive) << GEN4_DP_EMPHASIS_SHIFT));
    UCHAR Data[5] = { (UCHAR)(Pattern | DPCD_NO_SCRAMBLING), Drive, Drive, Drive, Drive };
    return DpcdAccess(Dev, AUX_WRITE, DPCD_PATTERN, Data, 1 + Dev->Dp.Link.Lanes);
}

// Lets the monitor adjust itself to the link. It first finds the clock with pattern 1, then the borders of the
// symbols with pattern 2. While it cannot, it asks for a stronger signal. Returns the strength that worked in
// Drive, or FALSE if the monitor did not succeed.
static BOOLEAN TrainLink(_In_ const INTEL_HW_DEVICE* Dev, _Out_ UCHAR* Drive)
{
    PAGED_CODE();

    UCHAR Status[6];
    ULONG Same = 0;
    *Drive = MakeDrive(0, 0);
    for (;;)
    {
        if (!SendPattern(Dev, 1, *Drive)) return FALSE;
        KeStallExecutionProcessor(100);
        if (!DpcdRead(Dev, DPCD_LANE_STATUS, Status, sizeof(Status))) return FALSE;
        if (LanesHave(Dev, Status, DPCD_CLOCK_DONE)) break;
        const UCHAR Next = WantedDrive(Dev, Status);
        // It can only go up, so this ends.
        Same = DRIVE_VOLTAGE(Next) > DRIVE_VOLTAGE(*Drive) ? 0 : Same + 1;
        if (Same == 5) return FALSE;
        *Drive = MakeDrive(max(DRIVE_VOLTAGE(Next), DRIVE_VOLTAGE(*Drive)), DRIVE_EMPHASIS(Next));
    }
    for (ULONG Try = 0; Try < 6; ++Try)
    {
        if (!SendPattern(Dev, 2, *Drive)) return FALSE;
        if (Dev->Dp.WaitMs) Gen4SleepMs(Dev->Dp.WaitMs);
        else KeStallExecutionProcessor(400);
        if (!DpcdRead(Dev, DPCD_LANE_STATUS, Status, sizeof(Status)) || !LanesHave(Dev, Status, DPCD_CLOCK_DONE)) return FALSE;
        if (LanesHave(Dev, Status, DPCD_LANE_DONE)) return TRUE;
        *Drive = WantedDrive(Dev, Status);
    }
    return FALSE;
}

VOID Gen4DpEnable(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const INTEL_DP_LINK& Link = Dev->Dp.Link;
    if (Dev->Dp.Revision >= DPCD_REVISION_1_1) DpcdWrite(Dev, DPCD_POWER, DPCD_POWER_ON);
    // The port looks for its pipe at the end of a frame, and must know it before it is on.
    WritePort(Dev, Dev->Dp.Port, Dev->Dp.Control);
    Gen4SleepMs(20);

    BOOLEAN Good = FALSE;
    UCHAR Drive = 0;
    for (ULONG Try = 0; Try < 3 && !Good; ++Try)
    {
        UCHAR Setup[2] = { (UCHAR)(Link.RateKHz == DP_FAST_KHZ ? GEN4_DP_CODE_FAST : GEN4_DP_CODE_SLOW),
                           (UCHAR)(Link.Lanes | (Link.Enhanced ? DPCD_ENHANCED : 0)) };
        UCHAR Coding[2] = { 0, DPCD_CODING_8B10B };
        Good = DpcdAccess(Dev, AUX_WRITE, DPCD_LINK_RATE, Setup, sizeof(Setup)) &&
               DpcdAccess(Dev, AUX_WRITE, DPCD_SPREAD, Coding, sizeof(Coding)) && TrainLink(Dev, &Drive);
    }
    // Some monitors show the picture even when they are not content.
    WritePort(Dev, Dev->Dp.Port, Dev->Dp.Control | GEN4_DP_ENABLE | GEN4_DP_PATTERN_NONE |
                                     (DRIVE_VOLTAGE(Drive) << GEN4_DP_VOLTAGE_SHIFT) | (DRIVE_EMPHASIS(Drive) << GEN4_DP_EMPHASIS_SHIFT));
    DpcdWrite(Dev, DPCD_PATTERN, 0);
    if (Good) IGFX_LOG_INFO("DisplayPort link: %lu lanes at %lu kHz, strength %02X", Link.Lanes, Link.RateKHz, Drive);
    else IGFX_LOG_WARN("The DisplayPort link with %lu lanes at %lu kHz did not start", Link.Lanes, Link.RateKHz);
}

VOID Gen4DpKeepLink(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!Dev->Dp.Link.Lanes || !(Dev->PortsOn & INTEL_PORT_DVI)) return;
    UCHAR Events = 0, Status[6];
    // The monitor repeats an event until the driver confirms it by writing the same bits back.
    if (Dev->Dp.Revision >= DPCD_REVISION_1_1 && DpcdRead(Dev, DPCD_EVENTS, &Events, 1) && Events) DpcdWrite(Dev, DPCD_EVENTS, Events);
    if (!DpcdRead(Dev, DPCD_LANE_STATUS, Status, sizeof(Status)) || LanesHave(Dev, Status, DPCD_LANE_DONE)) return;
    IGFX_LOG_INFO("The DisplayPort monitor lost the link (%02X %02X %02X)", Status[0], Status[1], Status[2]);
    Gen4DpOff(Dev);
    Gen4DpEnable(Dev);
}

VOID Gen4DpSleep(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    if (Dev->Dp.Link.Lanes && Dev->Dp.Revision >= DPCD_REVISION_1_1) DpcdWrite(Dev, DPCD_POWER, DPCD_POWER_SAVE);
}

VOID Gen4DpOff(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const ULONG Ports[] = { GEN4_REG_DP_B, GEN4_REG_DP_C, GEN4_REG_DP_D };
    if (!IntelIs4Series(Dev)) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Ports); ++i)
    {
        ULONG Value = IntelRead32(Dev, Ports[i]);
        if (!(Value & GEN4_DP_ENABLE)) continue;
        // The link has to be idle for a frame first.
        Value = (Value & ~GEN4_DP_PATTERN_MASK) | GEN4_DP_PATTERN_IDLE;
        WritePort(Dev, Ports[i], Value);
        Gen4SleepMs(17);
        WritePort(Dev, Ports[i], Value & ~GEN4_DP_ENABLE);
        IGFX_LOG_INFO("DisplayPort %c is off", 'B' + (CHAR)i);
    }
}
