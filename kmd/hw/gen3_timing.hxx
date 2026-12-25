// MS-PL. Display clocks and FIFO levels of Gen 3. No hardware access and no floating point, so
// tests/timing-test.cpp can check every chip on the build PC.
// The limits and formulas are those of Linux 2.6.39.
#pragma once

#define GEN3_REFCLK_KHZ 96000u

struct GEN3_PLL
{
    ULONG N, M1, M2, P1, P2;
    ULONG VcoKHz, DotKHz;
};

struct GEN3_PLL_LIMITS
{
    BOOLEAN Pineview;
    ULONG VcoMin, VcoMax, NMin, NMax, MMin, MMax, M1Min, M1Max, M2Min, M2Max, PMin, PMax, P2;
};

// Pineview has another PLL: one feedback divider and N as a power of two.
inline ULONG Gen3PllVco(BOOLEAN Pineview, ULONG RefKHz, ULONG N, ULONG M1, ULONG M2)
{
    const ULONG M = Pineview ? M2 + 2 : 5 * (M1 + 2) + (M2 + 2);
    const ULONG Divisor = Pineview ? N : N + 2;
    return Divisor ? RefKHz * M / Divisor : 0; // At most 100 MHz * 257
}

inline GEN3_PLL_LIMITS Gen3PllLimits(BOOLEAN Pineview, ULONG TargetKHz)
{
    GEN3_PLL_LIMITS l = {};
    l.Pineview = Pineview;
    if (Pineview)
    {
        l.VcoMin = 1700000; l.VcoMax = 3500000;
        l.NMin = 3;   l.NMax = 6;
        l.MMin = 2;   l.MMax = 256;
        l.M2Min = 0;  l.M2Max = 254; // M1 is always zero
    }
    else
    {
        l.VcoMin = 1400000; l.VcoMax = 2800000;
        l.NMin = 1;   l.NMax = 6;
        l.MMin = 70;  l.MMax = 120;
        l.M1Min = 10; l.M1Max = 22;
        l.M2Min = 5;  l.M2Max = 9;
    }
    l.PMin = 5;
    l.PMax = 80;
    l.P2 = TargetKHz < 200000 ? 10 : 5;
    return l;
}

inline BOOLEAN Gen3FindPll(const GEN3_PLL_LIMITS& l, ULONG TargetKHz, GEN3_PLL* Best)
{
    *Best = {};
    if (TargetKHz < 20000 || TargetKHz > 400000) return FALSE;
    ULONG BestError = 0xFFFFFFFFu;
    for (ULONG N = l.NMin; N <= l.NMax; ++N)
        for (ULONG M1 = l.M1Min; M1 <= l.M1Max; ++M1)
            for (ULONG M2 = l.M2Min; M2 <= l.M2Max; ++M2)
            {
                if (!l.Pineview && M2 >= M1) continue;
                const ULONG M = l.Pineview ? M2 + 2 : 5 * (M1 + 2) + (M2 + 2);
                const ULONG Vco = Gen3PllVco(l.Pineview, GEN3_REFCLK_KHZ, N, M1, M2);
                if (M < l.MMin || M > l.MMax || Vco < l.VcoMin || Vco > l.VcoMax) continue;
                for (ULONG P1 = 1; P1 <= 8; ++P1)
                {
                    const ULONG P = P1 * l.P2, Dot = Vco / P;
                    if (P < l.PMin || P > l.PMax || Dot < 20000 || Dot > 400000) continue;
                    const ULONG Error = Dot > TargetKHz ? Dot - TargetKHz : TargetKHz - Dot;
                    if (Error >= BestError) continue;
                    BestError = Error;
                    *Best = { N, M1, M2, P1, l.P2, Vco, Dot };
                }
            }
    return BestError != 0xFFFFFFFFu;
}

inline ULONG Gen3PllDivisors(BOOLEAN Pineview, const GEN3_PLL& p)
{
    return (Pineview ? 1u << p.N : p.N) << 16 | p.M1 << 8 | p.M2;
}

// Entries of 64 bytes left in a display FIFO when it asks for more. Memory may take 5 us.
inline ULONG Gen3FifoLevel(ULONG Entries, ULONG ClockKHz, ULONG BytesPerPixel)
{
    const ULONG Needed = (ClockKHz / 1000 * BytesPerPixel * 5 + 63) / 64 + 2;
    if (Entries <= Needed) return 1;
    return Entries - Needed > 0x3F ? 0x3F : Entries - Needed;
}

// Low half: plane A, high half: plane B, both with bursts of 8. This driver uses plane A only.
inline ULONG Gen3FifoLevels(ULONG Dsparb, ULONG ClockKHz, ULONG BytesPerPixel)
{
    const ULONG A = Dsparb & 0x7F, C = Dsparb >> 7 & 0x7F;
    const ULONG B = C > A + 2 ? C - A - 2 : 1;
    return 1u << 24 | 1u << 8 | (B > 0x3F ? 0x3Fu : B) << 16 | Gen3FifoLevel(A, ClockKHz, BytesPerPixel);
}
