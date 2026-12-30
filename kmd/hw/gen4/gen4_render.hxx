/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_render.hxx

Abstract:

    Command streams for Gen 4.

--*/

#ifndef _GEN4_RENDER_HXX_
#define _GEN4_RENDER_HXX_

#include "../intel_hw.hxx"

VOID Gen4LayoutStream(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video);
BOOLEAN Gen4FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream);

// Ends the commands of a stream that is good, and clears what lies between them and the tables.
VOID Gen4EndStream(_Inout_ INTEL_STREAM* Stream);

#endif // _GEN4_RENDER_HXX_
