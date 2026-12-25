// Checks kmd/hw/gen3_timing.hxx on the build PC: the clock of every mode on every chip and the
// FIFO levels.
// cl /nologo /W4 /O2 /EHsc timing-test.cpp
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include "../kmd/hw/gen3_timing.hxx"

static int checks, failures;
static void Check(bool ok, const char* what, ULONG a, ULONG b, ULONG c)
{
    ++checks;
    if (!ok && ++failures <= 20) printf("FAIL %s: %lu %lu %lu\n", what, a, b, c);
}

// The chip's own view: decode the registers again, with formulas written down separately.
static double Dot(bool pineview, ULONG dpll, ULONG fp)
{
    ULONG n = fp >> 16 & 0xff, m1 = fp >> 8 & 0x3f, m2 = fp & 0xff, p1 = 0;
    const ULONG bits = pineview ? dpll >> 15 & 0x1ff : dpll >> 16 & 0xff;
    for (ULONG i = 0; i < 9; ++i) if (bits & 1u << i) { p1 = i + 1; break; }
    const ULONG p2 = dpll >> 24 & 1 ? 5 : 10;
    if (!p1) return 0;
    if (pineview)
    {
        ULONG shift = 0;
        while (shift < 8 && !(n >> shift & 1)) ++shift;
        return 96000.0 * (m2 + 2) / shift / (p1 * p2);
    }
    return 96000.0 * (5 * (m1 + 2) + m2 + 2) / (n + 2) / (p1 * p2);
}

int main()
{
    for (int pineview = 0; pineview < 2; ++pineview)
        for (ULONG khz = 25000; khz <= 210000; khz += 250)
        {
            const GEN3_PLL_LIMITS l = Gen3PllLimits((BOOLEAN)pineview, khz);
            GEN3_PLL p;
            if (!Gen3FindPll(l, khz, &p)) { Check(false, "no clock", pineview, khz, 0); continue; }
            Check(p.VcoKHz >= l.VcoMin && p.VcoKHz <= l.VcoMax, "VCO", p.VcoKHz, pineview, khz);
            Check(p.P1 * p.P2 >= l.PMin && p.P1 * p.P2 <= l.PMax && p.P1 >= 1 && p.P1 <= 8, "P", p.P1, p.P2, khz);
            const ULONG fp = Gen3PllDivisors((BOOLEAN)pineview, p);
            const ULONG dpll = 1u << (p.P1 - 1) << (pineview ? 15 : 16) | (p.P2 == 5 ? 1u << 24 : 0);
            const double got = Dot(pineview != 0, dpll, fp);
            Check(fabs(got - khz) <= khz * 0.0125, "clock off", khz, (ULONG)got, pineview);
            if (pineview) Check((fp >> 16 & 0xff) >= 8 && !(fp >> 8 & 0xff), "Pineview divisors", fp, khz, 0);
        }
    GEN3_PLL none;
    Check(!Gen3FindPll(Gen3PllLimits(FALSE, 1000), 1000, &none), "too slow a clock", 0, 0, 0);

    for (ULONG split = 0; split <= 127; ++split)
        for (ULONG khz = 25000; khz <= 210000; khz += 5000)
            for (ULONG bytes = 2; bytes <= 4; bytes += 2)
            {
                const ULONG v = Gen3FifoLevels(127u << 7 | split, khz, bytes), a = v & 0x3f, b = v >> 16 & 0x3f;
                Check(a >= 1 && b >= 1 && (v & ~0x3f003fu) == 0x01000100, "FIFO register", v, split, khz);
                Check(a == 1 || (split - a) * 64.0 >= khz / 1000 * bytes * 5.0, "FIFO too late", split, khz, a);
            }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
