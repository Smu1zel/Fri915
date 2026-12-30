/*++

Open-Source WDDM Display Driver for Intel Graphics (MS-PL)

Module Name:

    gen3_cursor.cxx

Abstract:

    Hardware mouse pointer of the pipe in use. Images are 64x64 with 32 bits per pixel,
    either blended or masked.

Environment:

    Kernel mode only

--*/

#include "bdd.hxx"
#include "gen3_hw.hxx"
#include "gen3_regs.hxx"
#include "gen3_cursor.hxx"
#include "gen3_timing.hxx"

#define CURSOR_SIDE  INTEL_POINTER_SIDE
#define CURSOR_BYTES (CURSOR_SIDE * CURSOR_SIDE * 4u)
// The display switches images at the next frame, so never write to a recent one.
#define CURSOR_SLOTS 4u

static_assert(CURSOR_BYTES * CURSOR_SLOTS == GEN3_CURSOR_PIPE_SIZE, "Cursor window in the GTT");

VOID Gen3CursorInit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    Boundary.QuadPart = 0;

    KeInitializeSpinLock(&Dev->CursorLock);
    ULONG* Images = (ULONG*)MmAllocateContiguousMemorySpecifyCache(
        GEN3_CURSOR_SIZE, Low, High, Boundary, MmWriteCombined);
    if (Images == NULL)
    {
        IGFX_LOG_WARN("No memory for the hardware pointer");
        return;
    }

    const ULONG Phys = MmGetPhysicalAddress(Images).LowPart;
    ULONG Address = Phys;
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        // G33-class hardware reads the image through the GTT, older chips directly.
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_CURSOR_OFFSET >> PAGE_SHIFT];
        for (ULONG i = 0; i < GEN3_CURSOR_SIZE >> PAGE_SHIFT; ++i)
        {
            WRITE_REGISTER_ULONG(&Pte[i], (Phys + (i << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID);
        }
        (VOID)READ_REGISTER_ULONG(Pte);
        Address = GEN3_GTT_CURSOR_OFFSET;
    }
    for (ULONG i = 0; i < INTEL_MAX_PIPES; ++i)
    {
        Dev->Pipes[i].CursorCpuBase = Images + i * (GEN3_CURSOR_PIPE_SIZE / sizeof(ULONG));
        Dev->Pipes[i].CursorHwAddress = Address + i * GEN3_CURSOR_PIPE_SIZE;
    }

    // The BIOS may have left one on either pipe.
    Gen3KillPointer(Dev);
    IGFX_LOG_INFO("Hardware pointer images at %08X", Address);
}

VOID Gen3CursorCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (Dev->Pipes[0].CursorCpuBase == NULL) return;

    for (ULONG i = 0; i < Dev->PipeCount; ++i) Gen3CursorAllow(Dev, &Dev->Pipes[i], FALSE);
    LARGE_INTEGER Interval;
    Interval.QuadPart = -10000LL * 50; // At least one frame
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);

    if (Dev->ChipInfo->NeedsGfxHws)
    {
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_CURSOR_OFFSET >> PAGE_SHIFT];
        for (ULONG i = 0; i < GEN3_CURSOR_SIZE >> PAGE_SHIFT; ++i)
        {
            WRITE_REGISTER_ULONG(&Pte[i], Dev->ScratchPagePte);
        }
        (VOID)READ_REGISTER_ULONG(Pte);
    }
    MmFreeContiguousMemorySpecifyCache(Dev->Pipes[0].CursorCpuBase, GEN3_CURSOR_SIZE, MmWriteCombined);
    for (ULONG i = 0; i < INTEL_MAX_PIPES; ++i) Dev->Pipes[i].CursorCpuBase = NULL;
}

// Caller holds CursorLock. The base address goes last: it makes the other two
// registers take effect, all together at the next frame. Each pipe has a pointer and images of its own.
static VOID Gen3CursorApply(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P)
{
    // Windows counts in what the user sees. Turned images begin at the top left of their slot, too.
    const LONG Wide = (LONG)P->CursorWidth, High = (LONG)P->CursorHeight;
    const LONG Width = (P->CursorTurn & 1) ? High : Wide, Height = (P->CursorTurn & 1) ? Wide : High;
    LONG X = P->CursorX;
    LONG Y = P->CursorY;
    LONG HotX = P->CursorHotX;
    LONG HotY = P->CursorHotY;
    if (P->CursorTurn == 1)
    {
        X = P->CursorY;
        Y = (LONG)P->VActive - P->CursorX - Wide;
        HotX = P->CursorHotY;
        HotY = Wide - 1 - P->CursorHotX;
    }
    else if (P->CursorTurn == 2)
    {
        X = (LONG)P->HActive - P->CursorX - Wide;
        Y = (LONG)P->VActive - P->CursorY - High;
        HotX = Wide - 1 - P->CursorHotX;
        HotY = High - 1 - P->CursorHotY;
    }
    else if (P->CursorTurn == 3)
    {
        X = (LONG)P->HActive - P->CursorY - High;
        Y = P->CursorX;
        HotX = High - 1 - P->CursorHotY;
        HotY = P->CursorHotX;
    }
    if (P->Scaled)
    {
        // The picture gets larger, the pointer does not. It has to point at the same thing.
        X = Gen3PlacePoint(X + HotX, P->HActive, P->PlaceWidth, P->PlaceX) - HotX;
        Y = Gen3PlacePoint(Y + HotY, P->VActive, P->PlaceHeight, P->PlaceY) - HotY;
    }
    // The hardware may hang when no part of the image is on the screen.
    const BOOLEAN Show = P->CursorAllowed && P->CursorWanted && P->CursorMode &&
                         X < (LONG)P->ScreenWidth && Y < (LONG)P->ScreenHeight &&
                         X + Width > 0 && Y + Height > 0;
    if (!Show && !P->CursorShown) return;

    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_CURACNTR), Show ? P->CursorMode | GEN3_CURSOR_GAMMA_ENABLE |
                                                               (P->PipeB ? GEN3_CURSOR_PIPE_B : 0) : 0);
    if (Show)
    {
        // Sign and magnitude, not two's complement
        const ULONG PosX = X < 0 ? GEN3_CURSOR_POS_SIGN | (ULONG)-X : (ULONG)X;
        const ULONG PosY = Y < 0 ? GEN3_CURSOR_POS_SIGN | (ULONG)-Y : (ULONG)Y;
        IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_CURAPOS), PosY << 16 | PosX);
    }
    IntelWrite32(Dev, Gen3PipeReg(P, INTEL_REG_CURABASE), Show ? P->CursorHwAddress + P->CursorSlot * CURSOR_BYTES : 0);
    IntelPostingRead32(Dev, Gen3PipeReg(P, INTEL_REG_CURABASE));
    P->CursorShown = Show;
}

VOID Gen3CursorAllow(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ BOOLEAN Allowed)
{
    if (P->CursorCpuBase == NULL) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    P->CursorAllowed = Allowed;
    Gen3CursorApply(Dev, P);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
}

NTSTATUS Gen3SetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible)
{
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (P->CursorCpuBase == NULL) return Visible ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    P->CursorWanted = Visible;
    if (Visible) // The position is not valid otherwise
    {
        P->CursorX = X;
        P->CursorY = Y;
    }
    Gen3CursorApply(Dev, P);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
    return STATUS_SUCCESS;
}

// Puts the image into the next slot the way the desktop is turned.
static VOID Gen3CursorDraw(_Inout_ INTEL_HW_DEVICE* Dev, _Inout_ INTEL_PIPE* P, _In_ ULONG Width, _In_ ULONG Height, _In_ ULONG Mode, _In_ ULONG Turn)
{
    const ULONG Slot = (P->CursorSlot + 1) % CURSOR_SLOTS;
    ULONG* Image = P->CursorCpuBase + Slot * (CURSOR_BYTES / sizeof(ULONG));
    const ULONG Across = (Turn & 1) ? Height : Width, Down = (Turn & 1) ? Width : Height;
    for (ULONG y = 0; y < CURSOR_SIDE; ++y)
    {
        for (ULONG x = 0; x < CURSOR_SIDE; ++x)
        {
            ULONG Value = 0; // Transparent in both modes
            if (x < Across && y < Down)
            {
                const ULONG FromX = Turn == 0 ? x : Turn == 1 ? Width - 1 - y : Turn == 2 ? Width - 1 - x : y;
                const ULONG FromY = Turn == 0 ? y : Turn == 1 ? x : Turn == 2 ? Height - 1 - y : Height - 1 - x;
                Value = P->CursorImage[FromY * CURSOR_SIDE + FromX];
            }
            Image[y * CURSOR_SIDE + x] = Value;
        }
    }
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);

    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    P->CursorSlot = Slot;
    P->CursorWidth = Width;
    P->CursorHeight = Height;
    P->CursorMode = Mode;
    P->CursorTurn = Turn;
    Gen3CursorApply(Dev, P);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
}

// The desktop has been turned. Windows does not send the image again.
VOID Gen3CursorTurn(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ ULONG Turn)
{
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (P->CursorCpuBase == NULL || P->CursorTurn == Turn) return;
    Gen3CursorDraw(Dev, P, P->CursorWidth, P->CursorHeight, P->CursorMode, Turn);
}

// Windows never runs this together with Gen3SetPointerPosition or itself.
NTSTATUS Gen3SetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Pipe, _In_ const DXGKARG_SETPOINTERSHAPE* Shape)
{
    INTEL_PIPE* P = &Dev->Pipes[Pipe];
    if (P->CursorCpuBase == NULL) return STATUS_NOT_SUPPORTED;
    const ULONG Width = Shape->Width;
    const ULONG Height = Shape->Height;
    const UCHAR* Pixels = (const UCHAR*)Shape->pPixels;
    if (Pixels == NULL || Width == 0 || Width > CURSOR_SIDE || Height == 0 || Height > CURSOR_SIDE)
    {
        return STATUS_INVALID_PARAMETER;
    }

    const BOOLEAN Blended = Shape->Flags.Color != 0;
    for (ULONG y = 0; y < Height; ++y)
    {
        const UCHAR* Line = Pixels + y * Shape->Pitch;
        for (ULONG x = 0; x < Width; ++x)
        {
            ULONG Value = 0; // Transparent in both modes
            if (Shape->Flags.Monochrome)
            {
                // All rows of the AND mask, then all rows of the XOR mask
                const UCHAR Bit = (UCHAR)(0x80 >> (x & 7));
                const BOOLEAN Xor = (Line[Height * Shape->Pitch + x / 8] & Bit) != 0;
                if (!(Line[x / 8] & Bit)) Value = GEN3_CURSOR_OPAQUE | (Xor ? 0x00FFFFFFu : 0);
                else if (Xor) Value = GEN3_CURSOR_INVERT;
            }
            else
            {
                Value = ((const ULONG*)Line)[x];
                if (!Blended)
                {
                    // A color to show, or one to XOR the screen with. The hardware only knows
                    // XOR with black and white, so bright colors count as white. Refusing the
                    // shape would be worse: Windows then draws it in black and white.
                    const ULONG Color = Value & 0x00FFFFFFu;
                    if (!(Value >> 24)) Value = GEN3_CURSOR_OPAQUE | Color;
                    else Value = (Color & 0x00808080u) ? GEN3_CURSOR_INVERT : 0;
                }
            }
            P->CursorImage[y * CURSOR_SIDE + x] = Value;
        }
    }
    P->CursorHotX = (LONG)Shape->XHot;
    P->CursorHotY = (LONG)Shape->YHot;
    Gen3CursorDraw(Dev, P, Width, Height, Blended ? GEN3_CURSOR_MODE_ARGB : GEN3_CURSOR_MODE_MASKED, P->CursorTurn);
    return STATUS_SUCCESS;
}

VOID Gen3KillPointer(_In_ INTEL_HW_DEVICE* Dev)
{
    if (Dev->MmioBase == NULL) return;
    IntelWrite32(Dev, INTEL_REG_CURACNTR, 0);
    IntelWrite32(Dev, INTEL_REG_CURABASE, 0);
    IntelWrite32(Dev, INTEL_REG_CURBCNTR, 0);
    IntelWrite32(Dev, INTEL_REG_CURBBASE, 0);
    IntelPostingRead32(Dev, INTEL_REG_CURBBASE);
}
