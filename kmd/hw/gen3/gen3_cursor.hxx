/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_cursor.hxx

Abstract:

    Hardware mouse pointer of pipe A.

--*/

#ifndef _GEN3_CURSOR_HXX_
#define _GEN3_CURSOR_HXX_

#include "../intel_hw.hxx"

// Without memory for the images Windows keeps drawing the pointer itself.
VOID Gen3CursorInit(_Inout_ INTEL_HW_DEVICE* Dev);

// Hides the pointer, waits until the display has let go of its image and frees it.
VOID Gen3CursorCleanup(_Inout_ INTEL_HW_DEVICE* Dev);

// Off while the pipe is reprogrammed or blanked. Windows' last request is kept.
VOID Gen3CursorAllow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Allowed);

NTSTATUS Gen3SetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape);
NTSTATUS Gen3SetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible);
VOID Gen3CursorTurn(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn);

// For the bug check path: any IRQL, no lock.
VOID Gen3KillPointer(_In_ INTEL_HW_DEVICE* Dev);

#endif // _GEN3_CURSOR_HXX_
