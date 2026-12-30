/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_tv.cxx

Abstract:

    TV encoder of the 915GM and 945GM(E). Its three converters A, B and C share the pins of the
    socket: composite video is on A, S-Video on B and C, component video on all three.

Environment:

    Kernel mode only

Notes:

    TV DAC load-detection, color/filter programming, and VBT child-device
    parsing follow intel_tv.c and intel_bios.c of Linux 2.6.39, which have
    this license:

    Copyright (c) 2006-2008 Intel Corporation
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
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_sdvo.hxx"
#include "gen3_tv.hxx"
#include "gen3_tv_tables.hxx"

#pragma code_seg("PAGE")

static VOID TvSleepMs(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static VOID TvWrite(_In_ const INTEL_HW_DEVICE* Dev, _In_ ULONG Reg, _In_ ULONG Value)
{
    IntelWrite32(Dev, Reg, Value);
    IntelPostingRead32(Dev, Reg);
}

static __inline ULONG Word(_In_reads_bytes_(2) const UCHAR* p)
{
    return p[0] | p[1] << 8;
}

BOOLEAN Gen3BiosHasTv(_In_reads_bytes_(Size) const UCHAR* Rom, _In_ ULONG Size)
{
    PAGED_CODE();

    ULONG Table = 0;
    while (Table + 32 <= Size && RtlCompareMemory(Rom + Table, "$VBT", 4) != 4) ++Table;
    if (Table + 32 > Size) return TRUE;
    const ULONG Offset = Word(Rom + Table + 28) | Word(Rom + Table + 30) << 16;
    if (Offset > Size || Table + Offset + 22 > Size) return TRUE;
    const UCHAR* Blocks = Rom + Table + Offset;
    const ULONG End = min(Word(Blocks + 20), Size - Table - Offset);
    for (ULONG i = Word(Blocks + 18); i + 3 <= End; i += 3 + Word(Blocks + i + 1))
    {
        if (Blocks[i] != 2) continue; // General definitions, with a list of what is on the board
        const UCHAR* Block = Blocks + i + 3;
        const ULONG Length = min(Word(Blocks + i + 1), End - i - 3), Entry = 33;
        if (Length < 5 + Entry || Block[4] != Entry) return TRUE;
        BOOLEAN Any = FALSE;
        for (ULONG d = 5; d + Entry <= Length; d += Entry)
        {
            const ULONG Type = Word(Block + d + 2);
            if (!Type) continue;
            Any = TRUE;
            // Boards without the socket keep the entry, but there is nothing behind it.
            if ((Type == 0x1009 || Type == 0x0009) && Word(Block + d + 14)) return TRUE;
        }
        return !Any;
    }
    return TRUE;
}

static BOOLEAN BoardHasTv(VOID)
{
    PAGED_CODE();

    const ULONG Size = 0x10000;
    PHYSICAL_ADDRESS Address;
    Address.QuadPart = 0xC0000; // The video BIOS, in memory since the start of the PC
    BOOLEAN Has = TRUE;
    const PVOID Rom = MmMapIoSpace(Address, Size, MmNonCached);
    if (Rom == NULL) return TRUE;
    PUCHAR Copy = (PUCHAR)ExAllocatePoolWithTag(PagedPool, Size, 'vtGI');
    if (Copy != NULL)
    {
        READ_REGISTER_BUFFER_ULONG((PULONG)Rom, (PULONG)Copy, Size / sizeof(ULONG));
        Has = Gen3BiosHasTv(Copy, Size);
        ExFreePoolWithTag(Copy, 'vtGI');
    }
    MmUnmapIoSpace(Rom, Size);
    return Has;
}

BOOLEAN Gen3TvFind(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!IntelHasTvEncoder(Dev)) return FALSE;
    const ULONG Control = IntelRead32(Dev, INTEL_REG_TV_CTL), Dac = IntelRead32(Dev, INTEL_REG_TV_DAC);
    if ((Control & GEN3_TV_FUSE_MASK) == GEN3_TV_FUSE_OFF)
    {
        IGFX_LOG_INFO("The TV encoder is turned off in this chip, TV_CTL=%08X", Control);
        return FALSE;
    }
    // This bit can be written if the encoder is there.
    TvWrite(Dev, INTEL_REG_TV_DAC, Dac & ~GEN3_TV_DAC_CHANGE_ENABLE);
    const ULONG Off = IntelRead32(Dev, INTEL_REG_TV_DAC);
    TvWrite(Dev, INTEL_REG_TV_DAC, Dac | GEN3_TV_DAC_CHANGE_ENABLE);
    const ULONG On = IntelRead32(Dev, INTEL_REG_TV_DAC);
    TvWrite(Dev, INTEL_REG_TV_DAC, Dac & ~GEN3_TV_DAC_CHANGE_ENABLE);
    const BOOLEAN Works = !(Off & GEN3_TV_DAC_CHANGE_ENABLE) && (On & GEN3_TV_DAC_CHANGE_ENABLE);
    const BOOLEAN Socket = Works && BoardHasTv();
    IGFX_LOG_INFO("TV encoder: TV_CTL=%08X TV_DAC=%08X, %s", Control, Dac,
                  Socket ? "in use" : Works ? "no socket on this board" : "does not answer");
    // The BIOS trims the converters for this chip, and sleep loses that.
    Dev->TvControl = Control & GEN3_TV_CTL_KEEP;
    Dev->TvDac = Dac & GEN3_TV_DAC_KEEP;
    return Socket;
}

// Needs the clock of a pipe
static ULONG Measure(_In_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB)
{
    PAGED_CODE();

    const ULONG Quiet = Dev->TvControl | (PipeB ? GEN3_TV_CTL_PIPE_B : 0);
    const ULONG Test = Dev->TvDac | GEN3_TV_DAC_OVERRIDE | GEN3_TV_DAC_700_MV;
    TvWrite(Dev, INTEL_REG_TV_DAC, Test);
    TvWrite(Dev, INTEL_REG_TV_CTL, Quiet | GEN3_TV_CTL_MEASURE);
    TvWrite(Dev, INTEL_REG_TV_DAC, Test | GEN3_TV_DAC_CHANGE_ENABLE | GEN3_TV_DAC_MEASURE_A | GEN3_TV_DAC_MEASURE_B |
                                   GEN3_TV_DAC_MEASURE_C);
    ULONG Dac = 0;
    for (ULONG Waited = 0; Waited < 60; Waited += 20)
    {
        TvSleepMs(20); // At least a frame
        Dac = IntelRead32(Dev, INTEL_REG_TV_DAC);
        if (Dac & GEN3_TV_DAC_CHANGED) break;
    }
    TvWrite(Dev, INTEL_REG_TV_DAC, Dev->TvDac);
    TvWrite(Dev, INTEL_REG_TV_CTL, Quiet);
    // A pin with a load reads as zero.
    if (!(Dac & GEN3_TV_DAC_CHANGED)) return INTEL_TV_NONE;
    if ((Dac & (GEN3_TV_DAC_OPEN_A | GEN3_TV_DAC_OPEN_B)) == GEN3_TV_DAC_OPEN_A) return INTEL_TV_SVIDEO;
    switch (Dac & (GEN3_TV_DAC_OPEN_A | GEN3_TV_DAC_OPEN_B | GEN3_TV_DAC_OPEN_C))
    {
        case GEN3_TV_DAC_OPEN_B | GEN3_TV_DAC_OPEN_C: return INTEL_TV_COMPOSITE;
        case 0: return INTEL_TV_COMPONENT;
    }
    return INTEL_TV_NONE;
}

// Is the TV that gets the signal still there? This does not disturb its picture.
static BOOLEAN StillThere(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const BOOLEAN Composite = Dev->TvLit == INTEL_TV_COMPOSITE;
    const ULONG Pins = GEN3_TV_DAC_MEASURE_A | GEN3_TV_DAC_MEASURE_B | GEN3_TV_DAC_MEASURE_C;
    const ULONG Before = IntelRead32(Dev, INTEL_REG_TV_DAC) & ~(GEN3_TV_DAC_CHANGE_ENABLE | Pins);
    TvWrite(Dev, INTEL_REG_TV_DAC, Before | GEN3_TV_DAC_CHANGE_ENABLE | GEN3_TV_DAC_MEASURE_C |
                                   (Composite ? GEN3_TV_DAC_MEASURE_B : GEN3_TV_DAC_MEASURE_A));
    TvSleepMs(20);
    const ULONG Open = IntelRead32(Dev, INTEL_REG_TV_DAC) & (GEN3_TV_DAC_OPEN_A | GEN3_TV_DAC_OPEN_B);
    TvWrite(Dev, INTEL_REG_TV_DAC, Before);
    return Open == (Composite ? GEN3_TV_DAC_OPEN_B : Dev->TvLit == INTEL_TV_SVIDEO ? GEN3_TV_DAC_OPEN_A : 0);
}

static ULONG ChipCable(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (IntelRead32(Dev, INTEL_REG_TV_CTL) & GEN3_TV_CTL_ENABLE)
    {
        // Until the first mode it is still as the BIOS left it, and nothing is known about it.
        if (Dev->TvLit != INTEL_TV_NONE) return StillThere(Dev) ? Dev->TvLit : INTEL_TV_NONE;
        Gen3TvDisable(Dev);
    }
    const BOOLEAN A = (IntelRead32(Dev, INTEL_REG_PIPEACONF) & GEN3_PIPECONF_ENABLE) != 0;
    const BOOLEAN B = (IntelRead32(Dev, INTEL_REG_PIPEBCONF) & GEN3_PIPECONF_ENABLE) != 0;
    if (!A && !B) return Dev->TvSeen;
    // A plug on its way in touches its contacts one by one.
    ULONG Cable = Measure(Dev, !A);
    for (ULONG Try = 0; Try < 3 && Cable != Dev->TvSeen; ++Try)
    {
        const ULONG Again = Measure(Dev, !A);
        if (Again == Cable) break;
        Cable = Again;
    }
    return Cable;
}

ULONG Gen3TvLook(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    static const PCSTR Names[] = { "no TV", "composite video", "S-Video", "component video" };
    if (Dev->Tv == INTEL_TV_NOWHERE || !Dev->Powered) return INTEL_TV_NONE;
    const ULONG Cable = Dev->Tv == INTEL_TV_SDVO ? Gen3SdvoTvCable(Dev) : ChipCable(Dev);
    if (Cable != Dev->TvSeen) IGFX_LOG_INFO("TV socket: %s", Names[Cable]);
    Dev->TvSeen = Cable;
    if (Cable != INTEL_TV_NONE) Dev->TvCable = Cable;
    return Cable;
}

ULONG Gen3TvStandard(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    const ULONG Hz50 = Dev->TvFormat >= INTEL_TV_PAL ? 1 : 0;
    if (Dev->TvCable != INTEL_TV_COMPONENT || Dev->TvComponent == 0) return GEN3_TV_480I + Hz50;
    return min(GEN3_TV_480P + 2 * (Dev->TvComponent - 1) + Hz50, RTL_NUMBER_OF(g_Gen3TvStandards) - 1);
}

BOOLEAN Gen3TvSetPicture(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const IGFX_TV_SETTINGS* Settings)
{
    PAGED_CODE();

    const INT32 Values[] = { Settings->X, Settings->Y, Settings->Brightness, Settings->Contrast, Settings->Saturation, Settings->Hue,
                             Settings->Sharpness, Settings->Flicker };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Values); ++i)
        if (Values[i] < -100 || Values[i] > 100) return FALSE;
    if (Settings->Format > INTEL_TV_SECAM || Settings->Component > 3 ||
        (Settings->Width && (Settings->Width < 50 || Settings->Width > 100)) ||
        (Settings->Height && (Settings->Height < 50 || Settings->Height > 100))) return FALSE;
    const ULONG Format = Dev->TvFormat, Component = Dev->TvComponent;
    Dev->TvFormat = Settings->Format;
    Dev->TvComponent = Settings->Component;
    if (Dev->Powered && Dev->Tv == INTEL_TV_SDVO && Dev->TvCable == INTEL_TV_COMPONENT && Dev->TvComponent && !Gen3SdvoKnowsTv(Dev))
    {
        Dev->TvFormat = Format;
        Dev->TvComponent = Component;
        return FALSE;
    }
    Dev->TvPicture = *Settings;
    return TRUE;
}

ULONG Gen3TvControls(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (Dev->Tv == INTEL_TV_SDVO) return Gen3SdvoTvControls(Dev);
    return Dev->Tv == INTEL_TV_CHIP ? IGFX_TV_SIZE | IGFX_TV_POSITION | IGFX_TV_BRIGHTNESS | IGFX_TV_CONTRAST | IGFX_TV_SATURATION : 0;
}

// A factor for the colors, 0 to 200 %. Two bits of exponent, then six behind the point.
static ULONG Factor(_In_ ULONG Percent)
{
    if (Percent < 100) return Percent * 64 / 100;
    return Percent < 200 ? 1u << 6 | Percent * 32 / 100 : 2u << 6 | Percent * 16 / 100;
}

// Contrast stops at half and at one and a half, where there is nothing left to see.
static ULONG Colors(_In_ const IGFX_TV_SETTINGS& p)
{
    return (ULONG)(UCHAR)(CHAR)max(p.Brightness * 127 / 100, -78) << 24 | Factor(100 + p.Contrast / 2) << 16 | Factor(100 + p.Saturation) << 8;
}

ULONG Gen3TvClock(_In_ const INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();
    return g_Gen3TvStandards[Gen3TvStandard(Dev)].ClockKHz;
}

VOID Gen3TvModes(_In_ const INTEL_HW_DEVICE* Dev, _Out_ INTEL_MODES* Modes)
{
    PAGED_CODE();

    static const struct { ULONG Width, Height; } Sizes[] = { { 640, 480 }, { 800, 600 }, { 1024, 600 }, { 1024, 768 }, { 1280, 720 } };
    const GEN3_TV_STANDARD& t = g_Gen3TvStandards[Gen3TvStandard(Dev)];
    const BOOLEAN Is720p = t.Wide && t.Progressive;
    Modes->Count = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Sizes); ++i)
    {
        const ULONG w = Sizes[i].Width, h = Sizes[i].Height;
        // No line of the signal is left for more than its own number of lines. More than 1024
        // pixels in a line cannot be scaled in height.
        if ((h == 768 && Is720p) || (w > 1024 && !Is720p) || (w * 3 != h * 4 && !t.Wide)) continue;
        INTEL_DISPLAY_TIMING* m = &Modes->List[Modes->Count++];
        RtlZeroMemory(m, sizeof(*m));
        m->HActive = w;
        m->HSyncStart = w + 1;
        m->HSyncEnd = w + 64;
        m->HTotal = w + 96;
        m->VActive = h;
        m->VSyncStart = h + 1;
        m->VSyncEnd = h + 32;
        m->VTotal = h + 33;
        // The pipe sends in bursts. This is what it comes to.
        m->PixelClockKHz = (ULONG)(((ULONGLONG)m->HTotal * m->VTotal * t.MilliHz + 500000) / 1000000);
        m->HSyncPositive = m->VSyncPositive = TRUE;
        m->Pitch = IgfxPitch(w * 4);
        m->BitsPerPixel = 32;
        m->Preferred = Is720p ? w == 1280 : t.Wide ? w == 1024 && h == 600 : w == 800;
    }
    IGFX_LOG_INFO("%lu display modes for a TV, cable %lu, standard %lu", Modes->Count, Dev->TvCable, Gen3TvStandard(Dev));
}

VOID Gen3TvDisable(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    if (!IntelHasTvEncoder(Dev)) return;
    const ULONG Control = IntelRead32(Dev, INTEL_REG_TV_CTL);
    if (Control & GEN3_TV_CTL_ENABLE) TvWrite(Dev, INTEL_REG_TV_CTL, Control & ~GEN3_TV_CTL_ENABLE);
}

VOID Gen3TvEnable(_In_ INTEL_HW_DEVICE* Dev)
{
    PAGED_CODE();

    TvWrite(Dev, INTEL_REG_TV_CTL, IntelRead32(Dev, INTEL_REG_TV_CTL) | GEN3_TV_CTL_ENABLE);
}

VOID Gen3TvProgram(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN PipeB, _In_ const INTEL_DISPLAY_TIMING* Timing)
{
    PAGED_CODE();

    const GEN3_TV_STANDARD& t = g_Gen3TvStandards[Gen3TvStandard(Dev)];
    const ULONG Format = min(Dev->TvFormat, RTL_NUMBER_OF(g_Gen3TvSVideo) - 1); // PAL for SECAM
    const BOOLEAN Component = Dev->TvCable == INTEL_TV_COMPONENT;
    const GEN3_TV_COLORS& c = Component ? g_Gen3TvComponent[t.Wide ? 1 : 0]
                            : Dev->TvCable == INTEL_TV_COMPOSITE ? g_Gen3TvComposite[Format] : g_Gen3TvSVideo[Format];

    // TVs hide the edge of the picture behind their frame, so it covers 87 % in both directions
    // unless the user wants something else.
    const IGFX_TV_SETTINGS& p = Dev->TvPicture;
    const ULONG PartX = p.Width ? p.Width : 87, PartY = p.Height ? p.Height : 87;
    const ULONG Fields = t.Progressive ? 1 : 2;
    const ULONG FullWidth = t.HBlankStart - t.HBlankEnd, FullHeight = Fields * (t.PictureLines + 1);
    ULONG Width = min(((FullWidth * PartX + 50) / 100 + 1) & ~1u, FullWidth), Height = min(((FullHeight * PartY + 50) / 100 + 1) & ~1u, FullHeight);
    ULONG Filter = GEN3_TV_FILTER_AUTO;
    if (Timing->HActive > 1024)
    {
        // These lines are too long for the scaler, so they go out as they are.
        Width = min(Timing->HActive, FullWidth);
        Height = min(Timing->VActive, IntelIs915Mobile(Dev) ? Fields * t.PictureLines : FullHeight);
        Filter |= GEN3_TV_FILTER_NO_VERTICAL;
    }
    else if (t.Wide) Width = min(Width, Height * Timing->HActive / Timing->VActive & ~1u); // Keep the shape
    // Between the edges of the signal. All the way over is 100.
    const ULONG Left = (FullWidth - Width) * (100 + p.X) / 200, Top = (FullHeight - Height) * (100 + p.Y) / 200;

    ULONG Control = Dev->TvControl;
    ULONG Burst[4] = {}, BurstTime = 0, Carrier[3] = {};
    if (Component) Control |= GEN3_TV_CTL_COMPONENT;
    else
    {
        Control |= (Dev->TvCable == INTEL_TV_COMPOSITE ? GEN3_TV_CTL_COMPOSITE : GEN3_TV_CTL_SVIDEO) |
                   (t.PalBurst ? GEN3_TV_CTL_PAL_BURST : 0);
        BurstTime = GEN3_TV_BURST_ENABLE | t.BurstStart << 16 | t.BurstLength;
        for (ULONG i = 0; i < 4; ++i) Burst[i] = (ULONG)t.BurstLines[i][0] << 16 | t.BurstLines[i][1];
        Carrier[0] = GEN3_TV_STEP1_ENABLE | GEN3_TV_STEP2_ENABLE | (t.Step3 ? GEN3_TV_STEP3_ENABLE : 0) |
                     (t.CarrierReset / 4) << GEN3_TV_CARRIER_RESET_SHIFT | c.Burst << 16 | t.Step1;
        Carrier[1] = t.Size2 << 16 | t.Step2;
        Carrier[2] = t.Size3 << 16 | t.Step3;
    }
    Control |= t.Wide ? GEN3_TV_CTL_2_SAMPLES | GEN3_TV_CTL_3_LEVEL_SYNC : t.Progressive ? GEN3_TV_CTL_4_SAMPLES : GEN3_TV_CTL_8_SAMPLES;
    if (t.Progressive) Control |= GEN3_TV_CTL_PROGRESSIVE;
    if (PipeB) Control |= GEN3_TV_CTL_PIPE_B;
    if (IntelIs915Mobile(Dev)) Control |= GEN3_TV_CTL_FIXES_915; // The first of these chips needs two repairs turned on.

    const struct { ULONG Reg, Value; } Values[] =
    {
        { INTEL_REG_TV_H_CTL_1, t.HSyncEnd << 16 | t.HTotal },
        { INTEL_REG_TV_H_CTL_2, BurstTime },
        { INTEL_REG_TV_H_CTL_3, t.HBlankEnd << 16 | t.HBlankStart },
        { INTEL_REG_TV_V_CTL_1, t.PictureLines << 16 | t.PictureStart1 << 8 | t.PictureStart2 },
        { INTEL_REG_TV_V_CTL_2, t.VSyncLength << 16 | t.VSyncStart1 << 8 | t.VSyncStart2 },
        { INTEL_REG_TV_V_CTL_3, t.EqualLength ? GEN3_TV_EQUAL_ENABLE | t.EqualLength << 16 | t.EqualStart1 << 8 | t.EqualStart2 : 0 },
        { INTEL_REG_TV_V_CTL_4, Burst[0] },
        { INTEL_REG_TV_V_CTL_5, Burst[1] },
        { INTEL_REG_TV_V_CTL_6, Burst[2] },
        { INTEL_REG_TV_V_CTL_7, Burst[3] },
        { INTEL_REG_TV_SC_CTL_1, Carrier[0] },
        { INTEL_REG_TV_SC_CTL_2, Carrier[1] },
        { INTEL_REG_TV_SC_CTL_3, Carrier[2] },
        { INTEL_REG_TV_CSC_Y,  (ULONG)c.Y[0] << 16 | c.Y[1] },
        { INTEL_REG_TV_CSC_Y2, (ULONG)c.Y[2] << 16 | c.Y[3] },
        { INTEL_REG_TV_CSC_U,  (ULONG)c.U[0] << 16 | c.U[1] },
        { INTEL_REG_TV_CSC_U2, (ULONG)c.U[2] << 16 | c.U[3] },
        { INTEL_REG_TV_CSC_V,  (ULONG)c.V[0] << 16 | c.V[1] },
        { INTEL_REG_TV_CSC_V2, (ULONG)c.V[2] << 16 | c.V[3] },
        { INTEL_REG_TV_CLR_KNOBS, Colors(p) },
        { INTEL_REG_TV_CLR_LEVEL, c.Black << 16 | c.Blank },
        { INTEL_REG_TV_FILTER_CTL_1, Filter }, // Has to come before the size
        { INTEL_REG_TV_WIN_POS, Left << 16 | Top },
        { INTEL_REG_TV_WIN_SIZE, Width << 16 | Height },
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(Values); ++i) IntelWrite32(Dev, Values[i].Reg, Values[i].Value);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Gen3TvFilterH); ++i)
    {
        IntelWrite32(Dev, INTEL_REG_TV_H_LUMA + 4 * i, g_Gen3TvFilterH[i]);
        IntelWrite32(Dev, INTEL_REG_TV_H_CHROMA + 4 * i, g_Gen3TvFilterH[i]);
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_Gen3TvFilterV); ++i)
    {
        IntelWrite32(Dev, INTEL_REG_TV_V_LUMA + 4 * i, g_Gen3TvFilterV[i]);
        IntelWrite32(Dev, INTEL_REG_TV_V_CHROMA + 4 * i, g_Gen3TvFilterV[i]);
    }
    TvWrite(Dev, INTEL_REG_TV_DAC, Dev->TvDac);
    TvWrite(Dev, INTEL_REG_TV_CTL, Control);
    Dev->TvLit = Dev->TvCable;
    IGFX_LOG_INFO("TV: cable %lu, standard %lu, picture %lux%lu at %lu,%lu of %lux%lu, TV_CTL=%08X", Dev->TvCable, Gen3TvStandard(Dev),
                  Width, Height, Left, Top, FullWidth, FullHeight, Control);
}
