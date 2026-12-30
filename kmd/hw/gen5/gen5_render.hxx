// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
//
// Command streams for Gen 5. Their layout in memory is that of Gen 4.
#ifndef _GEN5_RENDER_HXX_
#define _GEN5_RENDER_HXX_

#include "../gen4/gen4_render.hxx"

BOOLEAN Gen5FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream);

#endif // _GEN5_RENDER_HXX_
