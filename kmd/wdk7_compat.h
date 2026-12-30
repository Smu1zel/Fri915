// MS-PL. Force-included when building with the Windows 7 WDK (7600.16385.1).
// Supplies newer SAL spellings and the one Windows 8 structure the core reuses.
#pragma once

#include <sal.h>

#ifndef _In_
#define _In_
#endif
#ifndef _In_opt_
#define _In_opt_
#endif
#ifndef _Out_
#define _Out_
#endif
#ifndef _Inout_
#define _Inout_
#endif
#ifndef _Outptr_
#define _Outptr_
#endif
#ifndef _In_reads_
#define _In_reads_(n)
#endif
#ifndef _In_reads_bytes_
#define _In_reads_bytes_(n)
#endif
#ifndef _Out_writes_
#define _Out_writes_(n)
#endif
#ifndef _Out_writes_bytes_
#define _Out_writes_bytes_(n)
#endif

// Private bookkeeping type here. Windows 7 never passes it across the DDI.
#define IGFX_NEEDS_DISPLAY_INFORMATION 1
