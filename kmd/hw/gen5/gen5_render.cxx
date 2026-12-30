/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen5_render.cxx

Abstract:

    Command streams of programs for Gen 5 are checked here.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen5_hw.hxx"
#include "gen5_exec.hxx"
#include "gen5_render.hxx"

#pragma code_seg("PAGE")

BOOLEAN Gen5FinishStream(_In_ const INTEL_HW_DEVICE* Dev, _Inout_ INTEL_STREAM* Stream)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(Dev);

    if (Stream->Video != NULL) return FALSE;
    GEN5_EXEC_VALIDATOR Validator;
    if (!Validator.Run(Stream->Words, Stream->Commands, Stream->StateWord, Stream->StateWords, Stream->Relocs, Stream->RelocCount,
                       Stream->Buffers, Stream->BufferCount, &Stream->BadWord))
        return FALSE;
    Gen4EndStream(Stream);
    return TRUE;
}
