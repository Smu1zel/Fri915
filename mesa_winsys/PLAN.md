# Milestone 3.2 Ã‚Â· Windows backend for Mesa i915g

> `build-icd.ps1` builds the current OpenGL and Direct3D drivers, and `build.cmd` in the main folder runs it. `setup.ps1` gets the compiler and LLVM by itself. The steps below describe the earlier bring-up.

Target the SX280 (8086:2582) on Windows 7 SP1 x86. Keep the tested softpipe ZIP as a control. Use a separate Mesa build directory and application-local DLLs. Defer LLVM, Vista compatibility, ICD registration and shared resources.

## What already works

The softpipe test covers WGL context creation and OpenGL readback. It never swaps a visible window. The 2.5 escape proves fixed-address Gen 3 rendering with a private completion token. The 3.2 tests confirm scheduled work using Windows-managed allocations.

Mesa paths below are relative to the 25.1.9 checkout. Start with `src/gallium/drivers/i915/i915_winsys.h`. The Gallium driver already recognizes 915G. Its DRM backend is a reference for buffer lifetime, relocation and submission semantics.

## Repository boundary

Fri915 owns the KMD, the versioned command definition in `common/igfx_shared.h` and [standalone test](../tests/WINSYS.md). The separate mesa-fri915 repository owns the Mesa build changes, WGL integration and the Gallium winsys. Use the committed Mesa changes directly.

## Bring-up order

1. **Windows static build passed.** The x86 build now also links i915 into WGL.
2. **3.2a passed on the SX280.** Device, context, distinct pattern readback across unlock/relock and cleanup passed.
3. **3.2b passed on the SX280.** Both fills used Patch. The triangles reused resident addresses and returned 1,352 pixels with center FF7D433F. Guards, peer allocation and the 2.5 regression passed.
4. **3.2c passed on the SX280.** Linear mapping, writes, relocation rollback, fence references and cleanup passed with synchronous submissions. Stress and timeout testing remain open.
5. **3.2d passed on the SX280.** The [Gallium probe](../tests/BATCH.md) submitted validated Mesa batches through D3DKMTRender. The 6-word fill and 65-word triangle passed hardware readback with guard checks. The triangle covered 1,352 pixels with center FF7D433F.
6. **3.2e and 3.3 passed on the SX280.** Mesa i915 WGL returned 1,352 pixels with matching readback and presented RGB (125, 67, 63) across repeated runs. The original Windows winsys adjusted the unused line width before submission.
7. **3.3a passed on the SX280.** The old diagnostic, Gallium and WGL returned the original pixels with both native line widths.
8. **3.3b and 3.3c passed on the SX280.** All [staged tests](../tests/FRAMES.md) passed, including padded 321x241, the two-triangle quad and repeated 640x480 swaps. Spin averaged 15.28 FPS and the 60.11-second stress run averaged 15.62 FPS.

## Current handoff

Next is 3.3d, depth buffers and multiple relocations. The 3.3bc timings include synchronous submission and GDI presentation. Their individual costs remain unmeasured. See `src/gallium/winsys/i915/wddm/WGL.md` in mesa-fri915 for the test procedure.
