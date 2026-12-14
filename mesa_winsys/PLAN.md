# Milestone 3.2 · Windows backend for Mesa i915g

Target the SX280 (8086:2582) on Windows 7 SP1 x86. Keep the tested softpipe ZIP as a control. Use a separate Mesa build directory and application-local DLLs. Defer LLVM, Vista compatibility, ICD registration and shared resources.

## What already works

The softpipe test covers WGL context creation and OpenGL readback. It never swaps a visible window. The 2.5 escape proves fixed-address Gen 3 rendering with a private completion token. The missing link is scheduled work using resources that Windows can move.

Mesa paths below are relative to the 25.1.9 checkout. Start with `src/gallium/drivers/i915/i915_winsys.h`. The Gallium driver already recognizes 915G. Its DRM backend is a reference for buffer lifetime, relocation and submission semantics.

## Reproduce the Windows build

Mesa 25.1.9 at commit 6a4892c340a built with MSYS2 MinGW32 GCC 15.2, Windows 7 minimum and LLVM disabled. From the parent of sibling checkouts `mesa` and `src`, apply the patch **only on a clean, unpatched Mesa checkout**.

```powershell
git -C mesa apply --check ../src/mesa_winsys/mesa-25.1.9-i915-win32.patch
git -C mesa apply ../src/mesa_winsys/mesa-25.1.9-i915-win32.patch
powershell.exe -NoProfile -File src/mesa_winsys/build-i915.ps1
```

Use the [softpipe prerequisites](../tests/SOFTPIPE.md). The patch keeps the DRM backend on non-Windows hosts. The optional test links the actual i915 driver and Gallium dependencies, supplies PCI ID 0x2582 and a 247 MiB aperture, then checks screen identity and destruction. It passed on the build host. It does not open a physical adapter or submit graphics work.

The script creates a normal archive at `build-i915/libi915.a` from Meson's thin archive. This library still needs Mesa's dependencies and a winsys at link time. Keep the patch and script in Fri915 Git. The working Mesa checkout already has the patch applied.

## Bring-up order

1. **Windows static build passed.** Wire the driver into `targets/wgl/meson.build` with the real winsys in step 6.
2. **Probe the adapter outside Mesa.** Reuse the HDC and adapter query from `tests/smoke.c`. Create a D3DKMT device and context, then one CPU-visible allocation. Write a pattern, unlock, relock and verify. Exercise cleanup after each failure. Check the KMD allocation metadata for byte buffers as well as surfaces. Use the reported aperture size.
3. **Prove scheduled relocation before accepting Mesa draws.** Define a versioned private command format in `common/igfx_shared.h`. Start with a fixed fill into a referenced allocation, then the known triangle. Submit via D3DKMTRender. Implement the currently empty KMD Render callback and distinguish Render, Present and paging in Patch and SubmitCommand. Resolve allocation indices and checked byte offsets at the current placement. Handle prepatched and moved resources. Use the existing PRB0 submission fence and IRQ. Test two targets, verify the untouched target, wait and read back. Keep the debug escape as a control.
4. **Implement the Gallium callbacks.** Begin with linear buffers, returning actual stride and I915_TILE_NONE from buffer_create_tiled. Handle map, write, unmap, busy queries and destruction. Record batch offsets, access and allocation references at relocation time. Keep references alive until completion. Start with one outstanding submission and a bounded wait. In this checkout i915_screen.c expects 1 for successful fence_signalled and fence_finish. Exercise poll, wait, timeout and destruction under load.
5. **Enable a constrained Mesa draw.** Capture the commands for one untextured triangle. Validate allowed packet types, lengths, state, vertex ranges and every address-bearing field against allocation bounds in the KMD. Execute a driver-owned validated copy. Reject unsupported state before enqueue. Never forward arbitrary user batch addresses or reuse the escape as a general submission interface. Check clipping, stale handles and malformed relocation lists with host tests.
6. **Connect WGL and prove 3.3.** Add explicit GALLIUM_DRIVER=i915 selection in `targets/wgl/wgl.c` via i915_screen_create. Fail visibly on an unavailable adapter. Add a distinct presentation branch before the softpipe resource cast. First use glReadPixels and compare with the softpipe baseline, requiring an Intel renderer and a matching KMD submission trace. Then test SwapBuffers with a visible window using synchronized linear readback and a GDI blit. Check row pitch, orientation, channel order, resize and repeated swaps. Evaluate direct presentation separately.

## First handoff

The first hardware checkpoint is a standalone relocated fill with a scheduler fence. It isolates KMD and memory-management bugs before adding shader compilation or WGL presentation. Keep the existing desktop BLT, smoke tests and softpipe check passing throughout.
