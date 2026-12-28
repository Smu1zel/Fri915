// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Dimming by content: a dark picture needs less light behind the panel if its colors get brighter.
// How far that can go depends on how many bright pixels there are, which the chip counts. Only
// numbers here and no floating point, so tests/timing-test.cpp can run it too.
#ifndef _GEN3_DIMMING_HXX_
#define _GEN3_DIMMING_HXX_

// Of 255, a step takes away one: at step 55 the color 200 is shown as 255, with less light.
#define GEN3_DIM_STEPS   63u
#define GEN3_DIM_BUCKETS 8u  // The chip counts pixels from 192 to 199, from 200 to 207 and so on

// By the user's choice: pixels of a thousand that may lose some brightness, and the last step
static const struct { ULONG Lost, Steps; } g_Gen3DimLimits[] = { { 10, 24 }, { 30, 40 }, { 80, GEN3_DIM_STEPS } };

// The light that is left, of a thousand. Panels show brightness v as light v^2.2.
inline ULONG Gen3DimLight(ULONG Step)
{
    static const ULONG Light[] = { 1000, 932, 867, 805, 745, 687, 632, 580, 530 }; // (1 - i * 8 / 255)^2.2
    const ULONG i = Step / 8, Rest = Step % 8;
    return Light[i] - (Rest ? (Light[i] - Light[i + 1]) * Rest / 8 : 0);
}

// One color, after the gamma ramp of Windows. What would be too bright gets closer together
// instead of ending as the same white.
inline ULONG Gen3DimColor(ULONG Value, ULONG Step)
{
    const ULONG White = 255 - Step, Bend = White - Step / 2;
    if (Value <= Bend) return (Value * 255 + White / 2) / White;
    const ULONG Start = (Bend * 255 + White / 2) / White;
    return Start + (Value - Bend) * (255 - Start) / (255 - Bend);
}

inline ULONG Gen3DimEntry(ULONG Entry, ULONG Step)
{
    return Gen3DimColor(Entry >> 16 & 0xFF, Step) << 16 | Gen3DimColor(Entry >> 8 & 0xFF, Step) << 8 | Gen3DimColor(Entry & 0xFF, Step);
}

// Where this picture allows to go. It takes more bright pixels to go back than to come here, so
// that a picture at the limit does not flicker.
inline ULONG Gen3DimGoal(const ULONG* Bright, ULONG Pixels, ULONG Strength, ULONG Step)
{
    const ULONG Allowed = Pixels / 1000 * g_Gen3DimLimits[Strength].Lost, Last = g_Gen3DimLimits[Strength].Steps;
    ULONG Sum = 0, Goal = 0, Stay = 0;
    for (ULONG i = 1; i <= GEN3_DIM_BUCKETS; ++i)
    {
        Sum += Bright[GEN3_DIM_BUCKETS - i];
        if (Sum <= Allowed) Goal = i * 8;
        if (Sum <= Allowed + Allowed / 2) Stay = i * 8;
    }
    if (Goal > Last) Goal = Last;
    if (Stay > Last) Stay = Last;
    return Goal >= Step ? Goal : Stay < Step ? Stay : Step;
}

// Darker slowly, brighter quickly
inline ULONG Gen3DimNext(ULONG Step, ULONG Goal)
{
    if (Goal > Step) return Step + 1;
    const ULONG Back = (Step - Goal + 1) / 2;
    return Step - Goal <= 2 ? Goal : Step - Back;
}

#endif