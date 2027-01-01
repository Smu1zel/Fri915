// MS-PL. Host checks for gen3_flip.hxx. A simulated screen, GPU and Windows run a program
// that presents without waiting. No picture may be drawn to while the screen reads it, the
// order must be right, the last picture must arrive, and the frame rate must have no limit.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <random>
#define TRUE 1
#define FALSE 0
typedef unsigned int ULONG;
typedef unsigned char BOOLEAN;
#include "../kmd/hw/gen3/gen3_flip.hxx"

struct Setup
{
    const char* name;
    int buffers;    // Back buffers
    int pieces;     // Submissions that draw a frame into the back buffer
    int gpu, cpu;   // Microseconds per frame, +-50 %
    bool shadows;   // Private surfaces available
    int synced;     // One in this many flips waits for the vertical blank. Zero: none
    int pause;      // One in this many frames is followed by a pause
    double least;   // Frames per refresh
    int copies;     // At most, per 100 refreshes
    bool hidden;    // Draws elsewhere and copies the frame into the back buffer at the end
    int other;      // One in this many frames is in a surface with another pitch
    bool twins;     // Hidden, with one hidden surface for each of the others, and the driver knows
    bool scaled;    // Into the private surfaces, always
};

struct Op { ULONG to; int frame; bool last, copy; ULONG number; int time; long id; ULONG from; bool skipped; };

static int run(const Setup& s, unsigned seed)
{
    const int REFRESH = 16667, FRAMES = 1500, STEP = 20;
    std::mt19937 random(seed);
    auto pick = [&](int a, int b) { return a + (int)(random() % (unsigned)(b - a + 1)); };
    auto spread = [&](int t) { return pick(t / 2, t + t / 2); };

    GEN3_FLIP f = {};
    std::map<ULONG, int> content; // Frame in a surface, -1 while it is drawn
    for (int i = 0; i <= s.buffers; ++i) content[0x1000u * (i + 1)] = content[0x9000u + 0x1000u * i] = 0;
    const ULONG PITCH = 2112, OTHER = 4160;
    std::map<ULONG, ULONG> pitchOf; // Of the program's surfaces. The others have the first one.
    auto pitch = [&](ULONG surface) { return pitchOf.count(surface) ? pitchOf[surface] : PITCH; };
    const ULONG SCALED = 5440;
    if (s.scaled)
    {
        f.Scaled = pitchOf[0x100000] = pitchOf[0x200000] = SCALED;
        f.Shadow[0] = 0x100000;
        f.Shadow[1] = 0x200000;
        content[0x100000] = content[0x200000] = 0;
    }
    Gen3FlipReset(f, 0x1000, PITCH);
    ULONG reg = f.Primary.Offset, scan = reg, pitchReg = f.Primary.Pitch;
    bool armed = true;        // The next vertical blank takes the address

    std::deque<Op> ring;      // The GPU runs the first "ready" ones of them
    size_t ready = 0;
    int busy = 0;             // Left of the first one
    long now = 0, next = REFRESH, irq = -1, dpc = -1, flipAt = -1, drawAt = 0, copied = -1;
    ULONG copiedNumber = 0, copyNumber = 0;
    int frame = 1, piece = 0, submitted = 0, shown = 0, holds = 0, copies = 0, refreshes = 0, skips = 0;
    bool waiting = false;     // For a synchronized flip
    long stop = 0, submissions = 0, popped = 0, wouldWait = 0;

    auto fail = [&](const char* what) {
        printf("FAIL %s, seed %u: %s at %ld us, frame %d\n", s.name, seed, what, now, frame);
        return 1;
    };
    auto release = [&] { if (Gen3FlipCanRelease(f)) { f.Held = FALSE; ready = ring.size(); } };
    auto write = [&](const GEN3_PICTURE& p) {
        if (const ULONG n = Gen3FlipPitch(f, p)) pitchReg = n, armed = false;
        reg = p.Offset;
        armed = true;
        Gen3FlipWritten(f, p, irq >= 0);
        release();
    };
    auto copy = [&] {
        if (!Gen3FlipCopy(f)) return;
        copyNumber++;
        copies++;
        ring.push_back({f.CopyTo, 0, false, true, copyNumber, pick(2000, 3000), submissions++, f.CopyFrom.Source, false});
        if (!f.Held) ready = ring.size();
    };

    for (;; now += STEP)
    {
        if (now > 400L * REFRESH + (long)FRAMES * (2L * REFRESH + s.gpu + s.cpu)) return fail("stuck");
        // The screen
        if (now >= next)
        {
            next += REFRESH;
            refreshes++;
            if (armed) scan = reg;
            if (pitchReg != pitch(scan)) return fail("shown with the wrong pitch");
            if (irq < 0) irq = now + pick(1, 12) * STEP;
            const int c = content[scan];
            if (c < 0) return fail("half a picture is shown");
            if (c < shown) return fail("an older picture is shown");
            shown = c;
        }
        // The GPU
        if (ready && !busy)
        {
            busy = ring.front().time;
            const Op& o = ring.front();
            if (o.from && content[o.from] < 0) return fail("copy of half a picture");
            if ((o.to != f.Front.Offset || o.copy) && !o.skipped) content[o.to] = -1;
        }
        if (busy)
        {
            if (ring.front().to == scan && !ring.front().skipped) return fail("drawn while it is visible");
            busy -= STEP;
            if (busy <= 0)
            {
                busy = 0;
                const Op o = ring.front();
                ring.pop_front();
                popped++;
                ready--;
                if (o.copy)
                {
                    content[o.to] = content[o.from];
                    copied = now + pick(1, 5) * STEP;
                    copiedNumber = o.number;
                }
                else if (s.twins && !o.from) content[o.to] = o.last ? o.frame : -1;
                else if (o.last)
                {
                    if (!o.skipped) content[o.to] = s.twins ? content[o.from] : o.frame;
                    flipAt = now + pick(1, 10) * STEP;
                }
            }
        }
        // Interrupts
        if (irq >= 0 && now >= irq)
        {
            irq = -1;
            const GEN3_FLIP_ACTION action = Gen3FlipVBlank(f, f.Held ? !ready && !busy : f.WouldWait && (popped > wouldWait || (popped == wouldWait && busy)));
            release();
            if (action == GEN3_FLIP_SHOW) write(f.Front);
            if (action == GEN3_FLIP_COPY) dpc = now + pick(1, 20) * STEP;
            if (waiting && f.Shown.Surface == f.Front.Offset) waiting = false;
        }
        if (copied >= 0 && now >= copied)
        {
            copied = -1;
            if (f.Copy.Offset && copiedNumber == copyNumber)
            {
                const GEN3_PICTURE p = f.Copy;
                f.Copy.Offset = 0;
                write(p);
            }
        }
        if (dpc >= 0 && now >= dpc)
        {
            dpc = -1;
            copy();
        }
        // Windows: a flip once its frame is finished, and nothing after it before that
        if (flipAt >= 0 && now >= flipAt)
        {
            flipAt = -1;
            const bool synced = s.synced && pick(1, s.synced) == 1;
            const ULONG to = 0x1000u * (frame % (s.buffers + 1) + 1);
            if (f.ShadowWanted && s.shadows && !f.Shadow[0]) f.Shadow[0] = 0x100000, f.Shadow[1] = 0x200000;
            pitchOf[to] = s.other && pick(1, s.other) == 1 ? OTHER : PITCH;
            if (Gen3FlipTo(f, to, pitchOf[to], !synced, pitchOf[to] == PITCH)) write(f.Front);
            release();
            if (s.scaled) dpc = now + pick(1, 20) * STEP;
            waiting = synced;
            piece = 0;
            frame++;
            drawAt = now + spread(s.cpu);
            if (s.pause && pick(1, s.pause) == 1) drawAt += pick(1, 20) * REFRESH;
            if (frame > FRAMES) stop = now;
        }
        if (!stop && !waiting && piece < s.pieces && now >= drawAt && piece == submitted)
        {
            const bool last = piece == s.pieces - 1;
            const ULONG surface = (ULONG)(frame % (s.buffers + 1)), twin = 0x9000u + (s.twins ? 0x1000u * surface : 0);
            const ULONG to = s.hidden && !last ? twin : 0x1000u * (surface + 1);
            copy();
            bool skipped = false;
            if (s.twins && !last) Gen3FlipSpoil(f, to);
            if (s.twins && last) skipped = Gen3FlipSkip(f, to, twin, PITCH, true);
            skips += skipped;
            if (to == f.Direct && Gen3FlipWouldWait(f)) wouldWait = submissions;
            const bool hold = !skipped && Gen3FlipMustHold(f, to);
            holds += hold;
            const int time = !s.hidden ? s.gpu / s.pieces : last ? 1000 : s.gpu / (s.pieces - 1);
            ring.push_back({to, frame, s.twins ? piece >= s.pieces - 2 : last, false, 0, skipped ? STEP : spread(time) + STEP,
                            submissions++, s.twins && last ? twin : 0, skipped});
            if (!f.Held) ready = ring.size();
            piece++;
            submitted = piece % s.pieces;
            if (piece == s.pieces) submitted = 0;
        }
        if (stop && now > stop + 20L * REFRESH)
        {
            if (shown != FRAMES) return fail("the last picture is missing");
            if (s.scaled ? reg == f.Front.Offset || f.Watch : reg != f.Front.Offset) return fail("the wrong surface is shown for good");
            if (f.Held || !ring.empty()) return fail("work is left");
            break;
        }
    }
    const double rate = (double)FRAMES / refreshes;
    if (rate < s.least) return printf("%.2f ", rate), fail("too slow");
    if (copies > (long long)refreshes * s.copies / 100 + 40) return printf("%d ", copies), fail("too many copies");
    if (!seed) printf("ok   %-34s %5.2f frames per refresh, %4d copies, %4d waits, %4d left out\n", s.name, rate, copies, holds, skips);
    return 0;
}

// Rare orders that the simulated programs never produce
static int corners()
{
    int bad = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) printf("FAIL %s\n", what), bad++; };

    GEN3_FLIP f = {};
    Gen3FlipReset(f, 0x1000, 2112);
    f.Shadow[0] = 0x100000;
    f.Shadow[1] = 0x200000;
    if (Gen3FlipTo(f, 0x2000, 2112, true, true)) Gen3FlipWritten(f, f.Front, false);
    check(Gen3FlipMustHold(f, 0x1000), "work for the visible surface waits");
    check(!Gen3FlipCanRelease(f), "and goes on waiting");
    f.Fast = 5;
    check(!Gen3FlipTo(f, 0x3000, 2112, true, true) && f.CopyWanted, "the next picture wants a copy");
    check(!Gen3FlipCopy(f), "no copy behind held work");
    Gen3FlipTo(f, 0x1000, 2112, true, true);
    check(Gen3FlipCanRelease(f), "work for the front surface does not wait");
    f.Held = FALSE;
    check(Gen3FlipCopy(f) && f.Copy.Surface == 0x1000 && f.Copy.Offset == 0x100000, "then it is copied");
    check(Gen3FlipTo(f, 0x2000, 2112, false, true) && !f.Copy.Offset && !f.Fast, "a synchronized flip ends the copying");
    f.Fast = 5;
    check(!Gen3FlipPitch(f, f.Front), "the same pitch is not written again");
    check(Gen3FlipTo(f, 0x1000, 4160, true, false), "another layout is never copied");
    check(Gen3FlipPitch(f, f.Front) == 4160, "and its pitch is written");

    // Pictures whose copy into the surface of Windows was left out
    const ULONG LAYOUT = 4096 | GEN3_TWIN_TILED;
    auto fast = [&] {
        Gen3FlipReset(f, 0x1000, 2112);
        f.Held = FALSE;
        f.Fast = 5;
    };
    fast();
    check(!Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, false), "another layout is not left out");
    check(Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, true), "a copy that nobody sees is left out");
    check(!Gen3FlipTo(f, 0x2000, 2112, false, true) && f.CopyWanted, "a synchronized flip to it needs a copy");
    check(Gen3FlipCopy(f) && f.CopyFrom.Source == 0x9000 && f.CopyFrom.Layout == LAYOUT && f.CopyTo == 0x100000,
          "which comes from the original");
    Gen3FlipWritten(f, f.Copy, false);
    f.Copy.Offset = 0;
    check(Gen3FlipRestore(f) && f.CopyTo == 0x2000 && !Gen3FlipTwin(f, 0x2000), "the surface gets its picture back");
    fast();
    Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, true);
    Gen3FlipTo(f, 0x2000, 2112, true, true);
    Gen3FlipSpoil(f, 0x9000);
    check(!Gen3FlipCopy(f) && !Gen3FlipRestore(f), "an original that was drawn over is not copied");
    for (int i = 0; i < 20; ++i) check(Gen3FlipVBlank(f, false) == GEN3_FLIP_NOTHING, "and the old picture is not shown");
    check(!Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, true) || !Gen3FlipTwin(f, 0x2000)->Ready, "a new picture waits for its flip");
    f.Fast = 0;
    check(!Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, true) && !Gen3FlipTwin(f, 0x2000), "a real copy ends it");
    check(Gen3FlipTo(f, 0x2000, 2112, true, true), "and the surface is shown itself");
    fast();
    Gen3FlipSkip(f, 0x1000, 0x9000, LAYOUT, true);
    Gen3FlipTo(f, 0x1000, 2112, true, true);
    f.Held = TRUE;
    f.HeldFor = 0x1000;
    f.Primary.Offset = 0x1000;
    check(Gen3FlipVBlank(f, true) == GEN3_FLIP_NOTHING && Gen3FlipCanRelease(f), "held work does not wait for it");

    // A DirectDraw program changes the visible picture. It does that in the original and then copies all of it.
    fast();
    Gen3FlipSkip(f, 0x2000, 0x9000, LAYOUT, true);
    Gen3FlipTo(f, 0x2000, 2112, true, true);
    check(Gen3FlipCopy(f) && f.CopyTo == 0x100000, "the finished frame is shown from a private surface");
    Gen3FlipWritten(f, f.Copy, false);
    f.Copy.Offset = 0;
    Gen3FlipSpoil(f, 0x9000);
    check(Gen3FlipLost(f), "a change of the original alone is no picture to show");
    Gen3FlipWrite(f, 0x2000);
    check(!Gen3FlipLost(f) && !Gen3FlipTwin(f, 0x2000), "the surface has the whole picture after that copy");
    int until = 0;
    while (until < 20 && Gen3FlipVBlank(f, false) != GEN3_FLIP_SHOW) ++until;
    check(until <= (int)GEN3_FLIP_IDLE, "and it is soon shown itself");
    Gen3FlipWrite(f, 0);
    Gen3FlipWrite(f, 0x3000);

    // A fixed mode
    f.Scaled = 5440;
    fast();
    check(f.Primary.Offset == 0x100000 && f.Primary.Pitch == 5440 && f.Front.Offset == 0x1000, "it begins with a private surface");
    check(!Gen3FlipTo(f, 0x2000, 2112, false, true) && Gen3FlipCopy(f) && f.CopyTo == 0x200000 && f.CopyFrom.Source == 0x2000 &&
          f.CopyFrom.Layout == 2112, "a flip scales the picture");
    check(Gen3FlipDrawn(f) && !Gen3FlipCopy(f), "drawing waits for the copy before");
    Gen3FlipWritten(f, f.Copy, false);
    f.Copy.Offset = 0;
    check(!Gen3FlipCopy(f), "and for a private surface that is not visible");
    check(Gen3FlipVBlank(f, false) == GEN3_FLIP_COPY && f.Shown.Surface == 0x2000 && Gen3FlipCopy(f) && f.CopyTo == 0x100000,
          "then the picture is scaled again");
    Gen3FlipWritten(f, f.Copy, false);
    f.Copy.Offset = 0;
    check(!Gen3FlipMustHold(f, 0x1000) && !Gen3FlipRestore(f), "nothing waits, nothing is brought back");
    for (int i = 0; i < 8; ++i) Gen3FlipVBlank(f, false);
    check(!f.Watch && !f.CopyWanted, "and the interrupt can stop");
    return bad;
}

int main()
{
    static const Setup setups[] = {
        {"one back buffer",                  1, 1,  1000,   500, true,  0,  0, 4.5, 100, false},
        {"two back buffers",                 2, 1,  1000,   500, true,  0,  0, 4.5, 100, false},
        {"three back buffers",               3, 2,  1000,   500, true,  0,  0, 4.5, 100, false},
        {"in four pieces",                   1, 4,  4000,   500, true,  0,  0, 2.0, 100, false},
        {"about 90 per second",              1, 3,  8000,  3000, true,  0,  0, 1.0, 100, false},
        {"the same, two back buffers",       2, 3,  8000,  3000, true,  0,  0, 1.2,  80, false},
        {"about 60 per second",              1, 1, 12000,  4000, true,  0,  0, 0.7, 100, false},
        {"about 40 per second",              2, 3, 20000,  5000, true,  0,  0, 0.5,   5, false},
        {"about 20 per second",              1, 1, 40000, 10000, true,  0,  0, 0.25, 20, false},
        {"hidden, fast",                     1, 3,  2000,   500, true,  0,  0, 3.0, 100, true},
        {"hidden, about 90 per second",      1, 5,  8000,  1000, true,  0,  0, 1.1, 100, true},
        {"hidden, about 50 per second",      1, 5, 18000,  1000, true,  0,  0, 0.75,  5, true},
        {"hidden, about 25 per second",      1, 9, 38000,  1000, true,  0,  0, 0.38,  5, true},
        {"with pauses",                      1, 1,  1000,   500, true,  0, 40, 1.0, 100, false},
        {"slow, with pauses",                1, 2, 12000,  4000, true,  0, 15, 0.3, 100, false},
        {"some flips wait",                  1, 2,  1500,   500, true,  5,  0, 1.0, 100, false},
        {"some flips wait, two buffers",     2, 2,  1500,   500, true, 30,  0, 1.5, 100, false},
        {"all flips wait",                   1, 1,  1500,   500, true,  1,  0, 0.4,   0, false},
        {"no private surfaces",              1, 1,  1000,   500, false, 0,  0, 0.4,   0, false},
        {"no private surfaces, two buffers", 2, 1,  1000,   500, false, 0,  0, 0.8,   0, false},
        {"some with another pitch",          2, 1,  1000,   500, true,  0,  0, 0.8, 130, false, 20},
        {"twins, fast",                      1, 3,  2000,   500, true,  0,  0, 4.0, 100, true, 0, true},
        {"twins, about 180 per second",      1, 5,  4000,  1000, true,  0,  0, 2.2, 100, true, 0, true},
        {"twins, about 90 per second",       1, 5,  8000,  1000, true,  0,  0, 1.2, 100, true, 0, true},
        {"twins, about 50 per second",       1, 5, 18000,  1000, true,  0,  0, 0.75,  5, true, 0, true},
        {"twins, with pauses",               1, 3,  3000,   500, true,  0, 40, 0.9, 110, true, 0, true},
        {"twins, some flips wait",           1, 3,  3000,   500, true, 30,  0, 1.0, 110, true, 0, true},
        {"twins, both",                      1, 3,  3000,   500, true, 30, 40, 0.8, 110, true, 0, true},
        {"twins, two back buffers",          2, 3,  2000,   500, true,  0,  0, 4.0, 100, true, 0, true},
        {"twins, three back buffers",        3, 5,  8000,  1000, true, 30, 40, 0.8, 110, true, 0, true},
        {"twins, no private surfaces",       1, 3,  3000,   500, false, 0, 40, 0.6,   0, true, 0, true},
        {"scaled, fast",                     1, 1,  1000,   500, true,  0,  0, 3.5, 110, false, 0, false, true},
        {"scaled, two back buffers",         2, 3,  8000,  3000, true,  0,  0, 0.9, 110, false, 0, false, true},
        {"scaled, about 40 per second",      1, 3, 20000,  5000, true,  0,  0, 0.5, 100, false, 0, false, true},
        {"scaled, all flips wait",           1, 1,  1500,   500, true,  1,  0, 0.95, 105, false, 0, false, true},
        {"scaled, some flips wait",          2, 2,  1500,   500, true, 30, 40, 0.9, 110, false, 0, false, true},
        {"scaled, another pitch",            2, 1,  1000,   500, true,  0, 40, 0.9, 110, false, 20, false, true},
    };
    int failures = corners();
    for (const Setup& s : setups)
        for (unsigned seed = 0; seed < 60 && !failures; ++seed) failures += run(s, seed);
    printf(failures ? "flip-test FAILED\n" : "PASS flip logic, all runs\n");
    return failures != 0;
}
