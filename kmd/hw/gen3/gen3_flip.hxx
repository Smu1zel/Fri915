// MS-PL. What the screen shows, and what it should show next. No hardware access here,
// so tests/flip-test.cpp can run it against a simulated screen and GPU.
//
// Gen 3 takes a new address only when vertical blank starts. Until then a write to the pitch
// register makes it forget that address, even if the pitch stays the same. Doing that at every
// flip left the screen on one old surface while a program was fast. See Gen3FlipPitch.
//
// After an immediate flip Windows goes on at once, so a program may draw into the picture that
// is still visible.
// Such work must wait, which costs one refresh per back buffer. To avoid that, a fast
// program gets its pictures copied into two private surfaces, and only those are shown.
// One picture per refresh is enough. The others are never copied, except the last one.
// A copy takes milliseconds, so programs that would not have to wait do not get any.
//
// igfxumd32.dll can draw each picture elsewhere and then copy it into the surface of Windows
// (hide_buffer). On Gen 3 it does so with one back buffer, and on Gen 4 always. While the
// private surfaces are shown, nobody looks at that one, so the copy is left out, and the private
// surface is filled from the original. See GEN3_TWIN. An original stays whole until the frame
// after the next one is drawn.
//
// With a fixed mode only the private surfaces are ever shown. They have the size of the screen,
// and every new front picture is scaled into one of them. Drawing into the front counts as new.
#pragma once

#define GEN3_FLIP_WATCH 120u // Refreshes to follow the screen after an immediate flip
#define GEN3_FLIP_FAST 120u  // Refreshes to copy in, once started
#define GEN3_FLIP_MORE 3u    // Added for each one in which copying saved a wait
#define GEN3_FLIP_WAIT 4u    // What a wait counts against the refreshes without one
#define GEN3_FLIP_WAITS 16u  // Copying starts when the waits add up to this
#define GEN3_FLIP_SCALED 8u  // Refreshes to follow the screen after a new picture to scale
#define GEN3_FLIP_IDLE 8u    // Refreshes without a flip until the program's surface is shown itself
#define GEN3_FLIP_TWINS 4u   // Direct3D 9 allows three back buffers.

struct GEN3_PICTURE
{
    ULONG Offset;  // What the hardware reads
    ULONG Surface; // Of Windows, with the same picture
    ULONG Number;  // Counts the flips
    ULONG Pitch;
};

// The surface of Windows has an old picture. The current one is in the original.
struct GEN3_TWIN
{
    ULONG Surface; // Of Windows, zero if this entry is free
    ULONG Source;  // The original, zero if it is gone
    ULONG Layout;  // Its pitch, and GEN3_TWIN_TILED
    BOOLEAN Ready; // Windows has flipped to it since
};
#define GEN3_TWIN_TILED 0x80000000u

struct GEN3_FLIP
{
    GEN3_PICTURE Front;   // Windows flipped to it last
    GEN3_PICTURE Primary; // In the register
    GEN3_PICTURE Shown;   // On the screen as of the last interrupt
    // The interrupt comes a few lines after vertical blank starts. An address written in
    // between is late: the one before it is on the screen for another refresh.
    BOOLEAN Late;
    GEN3_PICTURE LateShown;
    ULONG Direct;         // Without copies this one would be on the screen
    BOOLEAN WouldWait;    // Work that draws into it was submitted in this refresh
    ULONG Watch;          // Refreshes left to keep the interrupt on for
    ULONG Waits;          // How often it waited lately
    ULONG Fast;           // Refreshes left to copy in
    ULONG Flips;          // Immediate ones since the last interrupt
    ULONG Idle;           // Refreshes since the last flip
    ULONG Shadow[2];      // The private surfaces, zero if there are none
    ULONG Scaled;         // Their pitch if the picture is scaled into them, else zero
    BOOLEAN ShadowWanted; // They would have helped
    BOOLEAN CopyWanted;   // The front should be copied before the program draws again
    GEN3_PICTURE Copy;    // Being copied. Offset is zero if nothing is.
    GEN3_TWIN CopyFrom;   // Where the last copy comes from
    ULONG CopyTo;
    GEN3_TWIN Twins[GEN3_FLIP_TWINS];
    // Work that waits, and the surface that must leave the screen first
    BOOLEAN Held;
    ULONG HeldFor;
};

enum GEN3_FLIP_ACTION
{
    GEN3_FLIP_NOTHING,
    GEN3_FLIP_SHOW,  // Write Front to the register
    GEN3_FLIP_COPY,  // CopyWanted is set, copy soon
};

inline bool Gen3OnDisplay(const GEN3_FLIP& f, ULONG offset)
{
    return offset == f.Primary.Offset || offset == f.Shown.Offset || (f.Late && offset == f.LateShown.Offset);
}

inline ULONG Gen3FreeShadow(const GEN3_FLIP& f)
{
    for (ULONG i = 0; i < 2; ++i)
        if (f.Shadow[i] && !Gen3OnDisplay(f, f.Shadow[i])) return f.Shadow[i];
    return 0;
}

inline GEN3_TWIN* Gen3FlipTwin(GEN3_FLIP& f, ULONG surface)
{
    for (ULONG i = 0; i < GEN3_FLIP_TWINS; ++i)
        if (f.Twins[i].Surface == surface) return &f.Twins[i];
    return 0;
}

// The front has neither its picture nor an original of it.
inline bool Gen3FlipLost(GEN3_FLIP& f)
{
    const GEN3_TWIN* t = Gen3FlipTwin(f, f.Front.Surface);
    return t && !(t->Ready && t->Source);
}

// A program is about to copy a finished picture into this surface, for the next flip to it.
// Returns true if that is not needed.
inline bool Gen3FlipSkip(GEN3_FLIP& f, ULONG surface, ULONG source, ULONG layout, bool copyable)
{
    GEN3_TWIN* t = Gen3FlipTwin(f, surface);
    if (!copyable || !f.Fast || !f.Shadow[0])
    {
        if (t) t->Surface = 0;
        return false;
    }
    if (!t) t = Gen3FlipTwin(f, 0);
    if (!t) return false;
    t->Surface = surface;
    t->Source = source;
    t->Layout = layout;
    t->Ready = FALSE;
    return true;
}

// Something draws into this original, or its memory goes away.
inline void Gen3FlipSpoil(GEN3_FLIP& f, ULONG source)
{
    for (ULONG i = 0; i < GEN3_FLIP_TWINS; ++i)
        if (f.Twins[i].Surface && f.Twins[i].Source == source) f.Twins[i].Source = 0;
}

// Something writes into this surface of Windows, and it is no copy that could be left out. So it has its picture back,
// or will have it before anyone looks. DirectDraw programs do that while they change the visible surface.
inline void Gen3FlipWrite(GEN3_FLIP& f, ULONG surface)
{
    GEN3_TWIN* t = Gen3FlipTwin(f, surface);
    if (surface && t) t->Surface = 0;
}

// The pipe was off. This is what it starts with.
inline void Gen3FlipReset(GEN3_FLIP& f, ULONG offset, ULONG pitch)
{
    const GEN3_PICTURE p = { offset, offset, f.Front.Number + 1, pitch };
    f.Front = f.Primary = f.Shown = p;
    if (f.Scaled)
    {
        f.Primary.Offset = f.Shown.Offset = f.Shadow[0];
        f.Primary.Pitch = f.Shown.Pitch = f.Scaled;
    }
    f.Late = f.CopyWanted = f.WouldWait = FALSE;
    f.Direct = offset;
    f.Fast = f.Waits = f.Flips = f.Idle = 0;
    f.Copy.Offset = 0;
    for (ULONG i = 0; i < GEN3_FLIP_TWINS; ++i) f.Twins[i].Surface = 0;
}

// Returns true if the register must get the new front now. Else the front is copied when
// there is room for another picture, and the interrupt takes care of the last one.
inline bool Gen3FlipTo(GEN3_FLIP& f, ULONG offset, ULONG pitch, bool immediate, bool copyable)
{
    f.Front.Pitch = pitch;
    f.Front.Offset = f.Front.Surface = offset;
    f.Front.Number++;
    f.Idle = 0;
    GEN3_TWIN* t = Gen3FlipTwin(f, offset);
    if (t) t->Ready = TRUE;
    if (f.Scaled)
    {
        f.Watch = GEN3_FLIP_SCALED;
        f.CopyWanted = TRUE;
        return false;
    }
    if (immediate)
    {
        f.Watch = GEN3_FLIP_WATCH;
        f.Flips++;
    }
    if (immediate && copyable && f.Fast && f.Shadow[0])
    {
        f.CopyWanted = !f.Copy.Offset && Gen3FreeShadow(f);
        return false;
    }
    if (!immediate) f.Fast = 0;
    f.Copy.Offset = 0; // An older picture must not replace this one
    f.CopyWanted = t && t->Source && f.Shadow[0];
    if (f.CopyWanted) f.Watch = GEN3_FLIP_WATCH;
    return !f.CopyWanted;
}

// A submission draws into the front surface. True if the picture has to be scaled again after that.
inline bool Gen3FlipDrawn(GEN3_FLIP& f)
{
    if (!f.Scaled) return false;
    f.Watch = GEN3_FLIP_SCALED;
    f.CopyWanted = TRUE;
    return true;
}

// The pitch to write right before the address of p, zero to leave that register alone.
inline ULONG Gen3FlipPitch(const GEN3_FLIP& f, const GEN3_PICTURE& p)
{
    return p.Pitch == f.Primary.Pitch ? 0 : p.Pitch;
}

// The register has a new address. Late: the switch of this refresh had happened already,
// but its interrupt has not come yet.
inline void Gen3FlipWritten(GEN3_FLIP& f, const GEN3_PICTURE& p, bool late)
{
    if (late)
    {
        if (!f.Late) f.LateShown = f.Primary;
        f.Late = TRUE;
    }
    f.Primary = p;
    if (f.Scaled) f.Watch = GEN3_FLIP_SCALED; // Until it is on the screen
}

inline void Gen3FlipStartCopy(GEN3_FLIP& f, ULONG to)
{
    GEN3_TWIN* t = Gen3FlipTwin(f, f.Front.Surface);
    f.CopyWanted = FALSE;
    f.Copy = f.Front;
    f.Copy.Offset = f.CopyTo = to;
    f.CopyFrom.Surface = f.CopyFrom.Source = f.Front.Surface;
    f.CopyFrom.Layout = f.Front.Pitch;
    if (!t) return;
    f.CopyFrom = *t;
    if (to == t->Surface) t->Surface = 0; // It has its picture back
}

// Returns true if f.CopyFrom is to be copied to f.CopyTo now. Never behind held work,
// which may be waiting for that very copy.
inline bool Gen3FlipCopy(GEN3_FLIP& f)
{
    if (!f.CopyWanted || f.Copy.Offset || f.Held) return false;
    if (Gen3FlipLost(f))
    {
        f.CopyWanted = FALSE;
        return false;
    }
    ULONG to = Gen3FreeShadow(f);
    if (f.Scaled)
    {
        if (!to) return false;
        Gen3FlipStartCopy(f, to);
        f.Copy.Pitch = f.Scaled;
        return true;
    }
    // The picture is on the screen already. Now the surface of Windows gets it.
    if (f.Primary.Number == f.Front.Number) to = Gen3OnDisplay(f, f.Front.Surface) ? 0 : f.Front.Surface;
    if (!to) return false;
    Gen3FlipStartCopy(f, to);
    return true;
}

// The original or the private surfaces go away. The same as above, but at once.
inline bool Gen3FlipRestore(GEN3_FLIP& f)
{
    if (f.Held || !Gen3FlipTwin(f, f.Front.Surface) || Gen3FlipLost(f)) return false;
    Gen3FlipStartCopy(f, f.Front.Surface);
    return true;
}

// Must this submission wait? Call it for every surface that is on display and gets drawn to.
// Programs may draw into the front surface, and then they want to see that at once.
inline bool Gen3FlipMustHold(GEN3_FLIP& f, ULONG surface)
{
    if (!f.Watch || f.Held || surface == f.Front.Offset || !Gen3OnDisplay(f, surface)) return false;
    f.Held = TRUE;
    f.HeldFor = surface;
    return true;
}

// Call it for the submissions that draw into f.Direct. True for the first one that would
// have to wait without the copies. Whether that costs time shows at the next interrupt.
inline bool Gen3FlipWouldWait(GEN3_FLIP& f)
{
    if (!f.Fast || f.WouldWait || f.Direct == f.Front.Offset) return false;
    f.WouldWait = TRUE;
    return true;
}

// Nothing waits for the front surface. If Windows returns to it, it may never leave the screen.
inline bool Gen3FlipCanRelease(const GEN3_FLIP& f)
{
    return f.Held && (f.HeldFor == f.Front.Offset || !Gen3OnDisplay(f, f.HeldFor));
}

// Vertical blank has started. Reached: the GPU has nothing left to do but the held work, or
// it has got to the work that would have waited. So copies save time.
inline GEN3_FLIP_ACTION Gen3FlipVBlank(GEN3_FLIP& f, bool reached)
{
    f.Shown = f.Late ? f.LateShown : f.Primary;
    f.Late = FALSE;
    f.Idle = f.Flips ? 0 : f.Idle + 1;
    f.Flips = 0;
    if (f.Watch) f.Watch--;
    if (f.Scaled)
    {
        f.Direct = f.Front.Offset;
        if (f.CopyWanted || f.Copy.Offset) f.Watch = GEN3_FLIP_SCALED;
        return f.CopyWanted && !f.Copy.Offset ? GEN3_FLIP_COPY : GEN3_FLIP_NOTHING;
    }
    if (reached) f.Waits += GEN3_FLIP_WAIT;
    else if (f.Waits) f.Waits--;
    if (f.Fast)
    {
        f.Waits = 0;
        f.Fast--;
        if (reached && f.Fast + GEN3_FLIP_MORE < GEN3_FLIP_FAST) f.Fast += GEN3_FLIP_MORE;
    }
    else if (f.Waits >= GEN3_FLIP_WAITS)
    {
        f.Waits = 0;
        f.Fast = GEN3_FLIP_FAST;
        f.ShadowWanted = !f.Shadow[0];
    }
    f.Direct = f.Front.Offset;
    f.WouldWait = FALSE;
    const bool twin = Gen3FlipTwin(f, f.Front.Surface) != 0;
    if ((!twin && f.Primary.Offset == f.Front.Offset) || f.Copy.Offset) return GEN3_FLIP_NOTHING;
    // A copy would queue up behind the held work, which waits for this surface to go.
    if (f.Held && f.Primary.Offset == f.HeldFor)
    {
        if (!twin) return GEN3_FLIP_SHOW;
        f.HeldFor = f.Front.Offset; // Better a flash than an old picture
        return GEN3_FLIP_NOTHING;
    }
    if (Gen3FlipLost(f)) return GEN3_FLIP_NOTHING;
    if (f.Idle >= GEN3_FLIP_IDLE)
    {
        if (!twin) return GEN3_FLIP_SHOW;
        f.CopyWanted = TRUE;
    }
    if (f.Idle && f.Primary.Number != f.Front.Number) f.CopyWanted = TRUE;
    return f.CopyWanted ? GEN3_FLIP_COPY : GEN3_FLIP_NOTHING;
}
