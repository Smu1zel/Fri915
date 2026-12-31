/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen4_cursor.hxx

Abstract:

    Hardware mouse pointer of Gen 4, one for each pipe.

--*/

#ifndef _GEN4_CURSOR_HXX_
#define _GEN4_CURSOR_HXX_

#include "../intel_hw.hxx"

// Without memory for the images Windows keeps drawing the pointer itself.
VOID Gen4CursorInit(_Inout_ INTEL_HW_DEVICE* Dev);

// Hides the pointer, waits until the display has let go of its image and frees it.
VOID Gen4CursorCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

// Off while the pipe is reprogrammed or blanked. Windows' last request is kept.
VOID Gen4CursorAllow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Allowed);

VOID Gen4CursorTurn(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn);

NTSTATUS Gen4SetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
NTSTATUS Gen4SetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);

// For the bug check path: any IRQL, no lock.
VOID Gen4KillPointer(_In_ INTEL_HW_DEVICE* Dev);

#endif // _GEN4_CURSOR_HXX_
