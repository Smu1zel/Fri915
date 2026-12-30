/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_render.hxx

Abstract:

    Command streams of programs and of GDI for Gen 3. See the end of INTEL_HW_OPS.

--*/

#ifndef _GEN3_RENDER_HXX_
#define _GEN3_RENDER_HXX_

#include "../intel_hw.hxx"

BOOLEAN Gen3IsOverlayValid(_In_ const IGFX_OVERLAY* Overlay, _In_ ULONG Size);
VOID Gen3LayoutStream(_Inout_ INTEL_STREAM* Stream, _In_ BOOLEAN Video);
BOOLEAN Gen3FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream);
NTSTATUS Gen3RenderGdi(_In_ const INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_RENDER* Args, _Out_ INTEL_GDI_STREAM* Stream);

#endif // _GEN3_RENDER_HXX_
