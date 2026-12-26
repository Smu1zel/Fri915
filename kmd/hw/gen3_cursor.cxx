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

static_assert(CURSOR_BYTES * CURSOR_SLOTS == GEN3_CURSOR_SIZE, "Cursor window in the GTT");

VOID Gen3CursorInit(_Inout_ INTEL_HW_DEVICE* Dev)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFULL;
    Boundary.QuadPart = 0;

    KeInitializeSpinLock(&Dev->CursorLock);
    Dev->CursorCpuBase = (ULONG*)MmAllocateContiguousMemorySpecifyCache(
        GEN3_CURSOR_SIZE, Low, High, Boundary, MmWriteCombined);
    if (Dev->CursorCpuBase == NULL)
    {
        IGFX_LOG_WARN("No memory for the hardware pointer");
        return;
    }

    const ULONG Phys = MmGetPhysicalAddress(Dev->CursorCpuBase).LowPart;
    Dev->CursorHwAddress = Phys;
    if (Dev->ChipInfo->NeedsGfxHws)
    {
        // G33-class hardware reads the image through the GTT, older chips directly.
        volatile ULONG* Pte = &Dev->GttBase[GEN3_GTT_CURSOR_OFFSET >> PAGE_SHIFT];
        for (ULONG i = 0; i < GEN3_CURSOR_SIZE >> PAGE_SHIFT; ++i)
        {
            WRITE_REGISTER_ULONG(&Pte[i], (Phys + (i << PAGE_SHIFT)) | GEN3_GTT_PTE_VALID);
        }
        (VOID)READ_REGISTER_ULONG(Pte);
        Dev->CursorHwAddress = GEN3_GTT_CURSOR_OFFSET;
    }

    // The BIOS may have left one on either pipe.
    Gen3KillPointer(Dev);
    IGFX_LOG_INFO("Hardware pointer images at %08X", Dev->CursorHwAddress);
}

VOID Gen3CursorCleanup(_Inout_ INTEL_HW_DEVICE* Dev)
{
    if (Dev->CursorCpuBase == NULL) return;

    Gen3CursorAllow(Dev, FALSE);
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
    MmFreeContiguousMemorySpecifyCache(Dev->CursorCpuBase, GEN3_CURSOR_SIZE, MmWriteCombined);
    Dev->CursorCpuBase = NULL;
}

// Caller holds CursorLock. The base address goes last: it makes the other two
// registers take effect, all together at the next frame.
static VOID Gen3CursorApply(_Inout_ INTEL_HW_DEVICE* Dev)
{
    // Windows counts in what the user sees. Turned images begin at the top left of their slot, too.
    const LONG Wide = (LONG)Dev->CursorWidth, High = (LONG)Dev->CursorHeight;
    const LONG Width = (Dev->CursorTurn & 1) ? High : Wide, Height = (Dev->CursorTurn & 1) ? Wide : High;
    LONG X = Dev->CursorX;
    LONG Y = Dev->CursorY;
    LONG HotX = Dev->CursorHotX;
    LONG HotY = Dev->CursorHotY;
    if (Dev->CursorTurn == 1)
    {
        X = Dev->CursorY;
        Y = (LONG)Dev->VActive - Dev->CursorX - Wide;
        HotX = Dev->CursorHotY;
        HotY = Wide - 1 - Dev->CursorHotX;
    }
    else if (Dev->CursorTurn == 2)
    {
        X = (LONG)Dev->HActive - Dev->CursorX - Wide;
        Y = (LONG)Dev->VActive - Dev->CursorY - High;
        HotX = Wide - 1 - Dev->CursorHotX;
        HotY = High - 1 - Dev->CursorHotY;
    }
    else if (Dev->CursorTurn == 3)
    {
        X = (LONG)Dev->HActive - Dev->CursorY - High;
        Y = Dev->CursorX;
        HotX = High - 1 - Dev->CursorHotY;
        HotY = Dev->CursorHotX;
    }
    if (Dev->Scaled)
    {
        // The picture gets larger, the pointer does not. It has to point at the same thing.
        X = Gen3PlacePoint(X + HotX, Dev->HActive, Dev->PlaceWidth, Dev->PlaceX) - HotX;
        Y = Gen3PlacePoint(Y + HotY, Dev->VActive, Dev->PlaceHeight, Dev->PlaceY) - HotY;
    }
    // The hardware may hang when no part of the image is on the screen.
    const BOOLEAN Show = Dev->CursorAllowed && Dev->CursorWanted && Dev->CursorMode &&
                         X < (LONG)Dev->ScreenWidth && Y < (LONG)Dev->ScreenHeight &&
                         X + Width > 0 && Y + Height > 0;
    if (!Show && !Dev->CursorShown) return;

    IntelWrite32(Dev, Gen3PipeReg(Dev, INTEL_REG_CURACNTR), Show ? Dev->CursorMode | GEN3_CURSOR_GAMMA_ENABLE |
                                                               (Dev->PipeB ? GEN3_CURSOR_PIPE_B : 0) : 0);
    if (Show)
    {
        // Sign and magnitude, not two's complement
        const ULONG PosX = X < 0 ? GEN3_CURSOR_POS_SIGN | (ULONG)-X : (ULONG)X;
        const ULONG PosY = Y < 0 ? GEN3_CURSOR_POS_SIGN | (ULONG)-Y : (ULONG)Y;
        IntelWrite32(Dev, Gen3PipeReg(Dev, INTEL_REG_CURAPOS), PosY << 16 | PosX);
    }
    IntelWrite32(Dev, Gen3PipeReg(Dev, INTEL_REG_CURABASE), Show ? Dev->CursorHwAddress + Dev->CursorSlot * CURSOR_BYTES : 0);
    IntelPostingRead32(Dev, Gen3PipeReg(Dev, INTEL_REG_CURABASE));
    Dev->CursorShown = Show;
}

VOID Gen3CursorAllow(_Inout_ INTEL_HW_DEVICE* Dev, _In_ BOOLEAN Allowed)
{
    if (Dev->CursorCpuBase == NULL) return;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    Dev->CursorAllowed = Allowed;
    Gen3CursorApply(Dev);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
}

NTSTATUS Gen3SetPointerPosition(_Inout_ INTEL_HW_DEVICE* Dev, _In_ LONG X, _In_ LONG Y, _In_ BOOLEAN Visible)
{
    if (Dev->CursorCpuBase == NULL) return Visible ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    Dev->CursorWanted = Visible;
    if (Visible) // The position is not valid otherwise
    {
        Dev->CursorX = X;
        Dev->CursorY = Y;
    }
    Gen3CursorApply(Dev);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
    return STATUS_SUCCESS;
}

// Puts the image into the next slot the way the desktop is turned.
static VOID Gen3CursorDraw(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Width, _In_ ULONG Height, _In_ ULONG Mode, _In_ ULONG Turn)
{
    const ULONG Slot = (Dev->CursorSlot + 1) % CURSOR_SLOTS;
    ULONG* Image = Dev->CursorCpuBase + Slot * (CURSOR_BYTES / sizeof(ULONG));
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
                Value = Dev->CursorImage[FromY * CURSOR_SIDE + FromX];
            }
            Image[y * CURSOR_SIDE + x] = Value;
        }
    }
    KeMemoryBarrier();
    if (Dev->ChipsetFlushPage != NULL) WRITE_REGISTER_ULONG(Dev->ChipsetFlushPage, 1);

    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->CursorLock, &OldIrql);
    Dev->CursorSlot = Slot;
    Dev->CursorWidth = Width;
    Dev->CursorHeight = Height;
    Dev->CursorMode = Mode;
    Dev->CursorTurn = Turn;
    Gen3CursorApply(Dev);
    KeReleaseSpinLock(&Dev->CursorLock, OldIrql);
}

// The desktop has been turned. Windows does not send the image again.
VOID Gen3CursorTurn(_Inout_ INTEL_HW_DEVICE* Dev, _In_ ULONG Turn)
{
    if (Dev->CursorCpuBase == NULL || Dev->CursorTurn == Turn) return;
    Gen3CursorDraw(Dev, Dev->CursorWidth, Dev->CursorHeight, Dev->CursorMode, Turn);
}

// Windows never runs this together with Gen3SetPointerPosition or itself.
NTSTATUS Gen3SetPointerShape(_Inout_ INTEL_HW_DEVICE* Dev, _In_ const DXGKARG_SETPOINTERSHAPE* Shape)
{
    if (Dev->CursorCpuBase == NULL) return STATUS_NOT_SUPPORTED;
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
            Dev->CursorImage[y * CURSOR_SIDE + x] = Value;
        }
    }
    Dev->CursorHotX = (LONG)Shape->XHot;
    Dev->CursorHotY = (LONG)Shape->YHot;
    Gen3CursorDraw(Dev, Width, Height, Blended ? GEN3_CURSOR_MODE_ARGB : GEN3_CURSOR_MODE_MASKED, Dev->CursorTurn);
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
