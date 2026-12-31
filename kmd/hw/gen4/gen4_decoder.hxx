/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_decoder.hxx

Abstract:

    The bitstream engine of the 4 series, which reads the slices of H.264 and VC-1 pictures and has a ring of
    its own.

    Windows knows only one queue. A stream for this engine starts as soon as Windows submits it, while the 3D
    engine may still be busy with earlier work. In the main ring it is only a fence, and the tail of that ring
    stays in front of the fence until this engine is done. Fences therefore arrive in order, everything that is
    submitted later can use what the engine has written, and the next picture is read while the last one is drawn.
    A program that reuses a buffer has to wait for the fence of the work that needed its old contents.

    Damaged slices can stop this engine for good, and the manual leaves it to the driver to notice that. A timer looks
    whether the engine still moves. If it does not, the driver resets only this engine, and lets it make up an H.264
    picture without its slices. The 3D engine then finds a command for every macroblock, which it needs in order not to
    stop as well, and Windows only sees a stream that took a little longer. For VC-1, the program writes such commands
    before the engine starts, and the engine replaces them with its own.

Environment:

    Kernel mode only

--*/

#ifndef _GEN4_DECODER_HXX_
#define _GEN4_DECODER_HXX_

#include "../intel_hw.hxx"

// The memory of the ring. Without it, or on chips without the engine, streams for it are not offered.
VOID Gen4DecoderInit(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4DecoderCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

// Starts the engine with an empty ring, and stops it. Nothing may be submitted meanwhile.
VOID Gen4DecoderOn(_Inout_ INTEL_HW_DEVICE* Dev);
VOID Gen4DecoderOff(_Inout_ INTEL_HW_DEVICE* Dev);

// Whether another stream fits. With RingLock held.
BOOLEAN Gen4DecoderHasRoom(_In_ const INTEL_HW_DEVICE* Dev);

// Starts a stream. The main ring must not go past Place before it is done. With RingLock and FlipLock held.
VOID Gen4DecoderStart(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Address, _In_ ULONG Place);

// Looks after the engine until it has nothing left to do. After Gen4DecoderStart, with RingLock but without FlipLock.
VOID Gen4DecoderWatch(_Inout_ INTEL_HW_DEVICE* Dev);

// Whether the main ring has to stop for this engine, and where. With FlipLock held.
BOOLEAN Gen4DecoderHolds(_Inout_ INTEL_HW_DEVICE* Dev, _Out_ ULONG* Place);

#endif // _GEN4_DECODER_HXX_
