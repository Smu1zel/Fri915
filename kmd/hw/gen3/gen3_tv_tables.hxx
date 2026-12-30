// Settings of the TV encoder in the 915GM and 945GM: the signals, their colors and the filters
// that scale the picture. The numbers come from intel_tv.c of Linux 2.6.39, which has this
// license:
//
// Copyright (c) 2006-2008 Intel Corporation
//   Jesse Barnes <jesse.barnes@intel.com>
//
// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice (including the next
// paragraph) shall be included in all copies or substantial portions of the
// Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
// DEALINGS IN THE SOFTWARE.
//
// Authors:
//    Eric Anholt <eric@anholt.net>
#pragma once

struct GEN3_TV_STANDARD
{
    // Samples of a line
    ULONG HSyncEnd, HBlankEnd, HBlankStart, HTotal; // The last one counts from zero
    // Lines of the two fields. Both are the same without interlace.
    ULONG VSyncStart1, VSyncStart2, VSyncLength;
    ULONG EqualStart1, EqualStart2, EqualLength; // A length of zero is none
    ULONG PictureStart1, PictureStart2, PictureLines; // Also from zero
    // Color burst in samples, and in the lines of four fields. The rest is only for signals that
    // carry color on brightness or next to it.
    ULONG BurstStart, BurstLength;
    USHORT BurstLines[4][2];
    ULONG Step1, Step2, Size2, Step3, Size3; // Color carrier
    ULONG CarrierReset; // Every 4 or 8 fields
    BOOLEAN PalBurst;
    BOOLEAN Progressive;
    BOOLEAN Wide;       // 16:9, with the colors and sync signals of HDTV
    ULONG ClockKHz;     // Of the PLL: 8, 4 or 2 times the sample rate
    ULONG MilliHz;      // Pictures per second that are read from memory, one for each field
};

#define GEN3_TV_480I 0
#define GEN3_TV_576I 1
#define GEN3_TV_480P 2 // 576p and the other ones with 50 Hz come after those with 60 Hz

static const GEN3_TV_STANDARD g_Gen3TvStandards[] =
{
    { 64, 124, 836, 857,  6, 7, 6,  0, 1, 18,  20, 21, 240,  72, 34, { { 9, 240 }, { 10, 240 }, { 9, 240 }, { 10, 240 } },
      135, 20800, 27456, 0, 0, 4, FALSE, FALSE, FALSE, 108000, 59940 }, // 480i
    { 64, 142, 844, 863,  5, 6, 5,  0, 1, 15,  24, 25, 286,  73, 32, { { 8, 285 }, { 8, 286 }, { 9, 286 }, { 9, 285 } },
      168, 4122, 27648, 67, 625, 8, TRUE, FALSE, FALSE, 108000, 50000 }, // 576i
    { 64, 122, 842, 857,  12, 12, 12,  0, 0, 0,  44, 44, 479,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, TRUE, FALSE, 108000, 59940 }, // 480p
    { 64, 139, 859, 863,  10, 10, 10,  0, 0, 0,  48, 48, 575,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, TRUE, FALSE, 108000, 50000 }, // 576p
    { 80, 300, 1580, 1649,  10, 10, 10,  0, 0, 0,  29, 29, 719,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, TRUE, TRUE, 148500, 60000 }, // 720p
    { 80, 300, 1580, 1979,  10, 10, 10,  0, 0, 0,  29, 29, 719,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, TRUE, TRUE, 148500, 50000 },
    { 88, 235, 2155, 2199,  4, 5, 10,  4, 4, 10,  21, 22, 539,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, FALSE, TRUE, 148500, 60000 }, // 1080i
    { 88, 235, 2155, 2639,  4, 5, 10,  4, 4, 10,  21, 22, 539,  0, 0, {}, 0, 0, 0, 0, 0, 0, FALSE, FALSE, TRUE, 148500, 50000 },
};

// Signal levels, and the way from red, green and blue to brightness and the two color signals
struct GEN3_TV_COLORS
{
    ULONG Blank, Black, Burst;
    USHORT Y[4], U[4], V[4]; // Red, green, blue, strength
};

// In the order of INTEL_TV_NTSC_M, INTEL_TV_NTSC_J and INTEL_TV_PAL
static const GEN3_TV_COLORS g_Gen3TvComposite[] =
{
    { 225, 267, 113, { 0x332, 0x12D, 0x7D3, 0x104 }, { 0x733, 0x52D, 0x5C7, 0x200 }, { 0x340, 0x30C, 0x6D0, 0x200 } },
    { 225, 225, 113, { 0x332, 0x12D, 0x7D3, 0x119 }, { 0x74C, 0x546, 0x5EC, 0x200 }, { 0x35A, 0x322, 0x6E1, 0x200 } },
    { 237, 237, 118, { 0x332, 0x12D, 0x7D3, 0x113 }, { 0x745, 0x53F, 0x5E1, 0x200 }, { 0x353, 0x31C, 0x6DC, 0x200 } },
};

static const GEN3_TV_COLORS g_Gen3TvSVideo[] =
{
    { 266, 316, 133, { 0x332, 0x12D, 0x7D3, 0x133 }, { 0x76A, 0x564, 0x30D, 0x200 }, { 0x37A, 0x33D, 0x6F6, 0x200 } },
    { 266, 266, 133, { 0x332, 0x12D, 0x7D3, 0x14C }, { 0x788, 0x581, 0x322, 0x200 }, { 0x399, 0x356, 0x70A, 0x200 } },
    { 280, 280, 139, { 0x332, 0x12D, 0x7D3, 0x145 }, { 0x780, 0x579, 0x31C, 0x200 }, { 0x390, 0x34F, 0x705, 0x200 } },
};

// SDTV and HDTV
static const GEN3_TV_COLORS g_Gen3TvComponent[] =
{
    { 279, 279, 0, { 0x332, 0x12D, 0x7D3, 0x145 }, { 0x559, 0x353, 0x100, 0x200 }, { 0x100, 0x3AD, 0x74D, 0x200 } },
    { 279, 279, 0, { 0x5B3, 0x16E, 0x728, 0x145 }, { 0x7D5, 0x38B, 0x100, 0x200 }, { 0x100, 0x3D1, 0x6BC, 0x200 } },
};
// Used for brightness and color alike
static const ULONG g_Gen3TvFilterH[60] =
{
    0xB1403000, 0x2E203500, 0x35002E20, 0x3000B140, 0x35A0B160, 0x2DC02E80, 0xB1403480, 0xB1603000,
    0x2EA03640, 0x34002D80, 0x3000B120, 0x36E0B160, 0x2D202EF0, 0xB1203380, 0xB1603000, 0x2F303780,
    0x33002CC0, 0x3000B100, 0x3820B160, 0x2C802F50, 0xB10032A0, 0xB1603000, 0x2F9038C0, 0x32202C20,
    0x3000B0E0, 0x3980B160, 0x2BC02FC0, 0xB0E031C0, 0xB1603000, 0x2FF03A20, 0x31602B60, 0xB020B0C0,
    0x3AE0B160, 0x2B001810, 0xB0C03120, 0xB140B020, 0x18283BA0, 0x30C02A80, 0xB020B0A0, 0x3C60B140,
    0x2A201838, 0xB0A03080, 0xB120B020, 0x18383D20, 0x304029C0, 0xB040B080, 0x3DE0B100, 0x29601848,
    0xB0803000, 0xB100B040, 0x18483EC0, 0xB0402900, 0xB040B060, 0x3F80B0C0, 0x28801858, 0xB060B080,
    0xB0A0B060, 0x18602820, 0xB0A02820, 0x0000B060,
};

static const ULONG g_Gen3TvFilterV[43] =
{
    0x36403000, 0x2D002CC0, 0x30003640, 0x2D0036C0, 0x35C02CC0, 0x37403000, 0x2C802D40, 0x30003540,
    0x2D8037C0, 0x34C02C40, 0x38403000, 0x2BC02E00, 0x30003440, 0x2E2038C0, 0x34002B80, 0x39803000,
    0x2B402E40, 0x30003380, 0x2E603A00, 0x33402B00, 0x3A803040, 0x2A802EA0, 0x30403300, 0x2EC03B40,
    0x32802A40, 0x3C003040, 0x2A002EC0, 0x30803240, 0x2EC03C80, 0x320029C0, 0x3D403080, 0x29402F00,
    0x308031C0, 0x2F203DC0, 0x31802900, 0x3E8030C0, 0x28802F40, 0x30C03140, 0x2F203F40, 0x31402840,
    0x28003100, 0x28002F00, 0x00003100,
};
