/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_picture.hxx

Abstract:

    Private surfaces that fast fullscreen programs are shown from, and the copies into them, so that a program
    without VSync does not have to wait for the screen. gen3/gen3_flip.hxx explains when that happens.

Environment:

    Kernel mode only

--*/

#pragma once
#include "../intel_hw.hxx"
#include "../intel_blt.hxx"
#include "gen4_regs.hxx"

#define GEN4_PICTURE_WORDS 8u

// Copies a whole picture into a linear surface. Layout is the pitch of the original, and GEN3_TWIN_TILED if it has
// X tiles. The blitter can read those on Gen 4, unlike on Gen 3, and wants their pitch in DWORDs.
inline void Gen4EncodePicture(ULONG To, ULONG ToPitch, ULONG From, ULONG Layout, ULONG Width, ULONG Height, bool Rgb565, ULONG* Packet)
{
    const bool Tiled = (Layout & GEN3_TWIN_TILED) != 0;
    const ULONG Pitch = Layout & ~GEN3_TWIN_TILED;
    Packet[0] = (Rgb565 ? GEN3_XY_SRC_COPY_BLT32 & ~GEN3_XY_WRITE_ARGB : GEN3_XY_SRC_COPY_BLT32) | (Tiled ? GEN4_XY_SOURCE_TILED : 0);
    Packet[1] = (Rgb565 ? GEN3_BR13_COPY32 ^ GEN3_BR13_DEPTH32 ^ GEN3_BR13_DEPTH16 : GEN3_BR13_COPY32) | ToPitch;
    Packet[2] = 0;
    Packet[3] = (Height << 16) | Width;
    Packet[4] = To;
    Packet[5] = 0;
    Packet[6] = Tiled ? Pitch / 4 : Pitch;
    Packet[7] = From;
}

// ---- At PASSIVE_LEVEL ----

// A program flips faster than the screen. Get it two private surfaces of the screen's size.
VOID Gen4ReserveShadow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe);
VOID Gen4ReleaseShadow(_Inout_ INTEL_HW_DEVICE* Dev);

// ---- At any level ----

// Copies the front picture of every pipe that wants it. From the DPC.
VOID Gen4CopyPicture(_Inout_ INTEL_HW_DEVICE* Dev);
// The same, with RingLock held
VOID Gen4EmitCopies(_Inout_ INTEL_HW_DEVICE* Dev);
// Windows takes these addresses away from a surface. Bytes of it may hold a picture that only the driver knows is
// still needed. Restore: save that one first.
VOID Gen4ForgetPictures(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Offset, _In_ ULONG Bytes, _In_ BOOLEAN Restore);
// With FlipLock held: the ring is off, and a copy in it is lost. The next interrupt asks for another one.
VOID Gen4DropCopies(_Inout_ INTEL_HW_DEVICE* Dev);
// From the interrupt handler, with FlipLock held: shows the copies that are finished
VOID Gen4ShowCopies(_Inout_ INTEL_HW_DEVICE* Dev);
