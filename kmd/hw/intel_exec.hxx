// MS-PL. A command stream (IGFX_EXEC_COMMAND) on its way through the backend of the chip.
// Independent of WDK types so the tests can use it on the host.
#pragma once
#include "../../common/igfx_shared.h"

struct INTEL_EXEC_BUFFER
{
    UINT32 Size;     // Zero for an unused allocation list entry
    UINT32 Writable;
};

struct INTEL_STREAM
{
    UINT32 Commands;   // Words that came from the program
    UINT32 StateWords; // Tables that came with them, see IGFX_EXEC_STATE_VERSION
    UINT32 RelocCount; // Those of the program, then all that the stream has
    UINT32 Bitstream;  // Not zero for a stream of IGFX_EXEC_BITSTREAM_VERSION

    // Filled in by LayoutStream, in words
    UINT32 FirstWord;  // Where the commands go
    UINT32 WordCount;  // Of the whole stream
    UINT32 StateWord;  // Where the tables or the state for motion compensation begin, or zero

    // For FinishStream
    UINT32*                  Words;
    IGFX_EXEC_RELOC*         Relocs;
    const INTEL_EXEC_BUFFER* Buffers;
    UINT32                   BufferCount;
    const IGFX_EXEC_VIDEO*   Video;   // NULL for other streams
    UINT32                   BadWord; // The command that was refused, counted from the first one
};
