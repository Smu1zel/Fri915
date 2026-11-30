/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_hw.hxx

Abstract:

    Intel Gen 3 hardware backend interface declaration.

Environment:

    Kernel mode only

--*/

#ifndef _GEN3_HW_HXX_
#define _GEN3_HW_HXX_

#include "intel_hw.hxx"

const INTEL_HW_OPS* Gen3GetHwOps(VOID);

#endif // _GEN3_HW_HXX_
