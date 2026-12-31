/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_render.hxx

Abstract:

    Command streams of programs and of GDI for Gen 4. See the end of INTEL_HW_OPS.

--*/

#ifndef _GEN4_RENDER_HXX_
#define _GEN4_RENDER_HXX_

#include "../intel_hw.hxx"

VOID Gen4LayoutStream(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video);
BOOLEAN Gen4FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream);

// Ends the commands of a stream that is good, and clears what lies between them and the tables.
VOID Gen4EndStream(_Inout_ INTEL_STREAM* Stream);

NTSTATUS Gen4RenderGdi(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* Args, _Out_ INTEL_GDI_STREAM* Stream);

NTSTATUS Gen4RenderPresent(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* Args, _In_ const INTEL_GDI_PRESENT* Present,
                           _Out_ INTEL_GDI_STREAM* Stream);

#endif // _GEN4_RENDER_HXX_
