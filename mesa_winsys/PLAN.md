# Milestone 3.2 Ã‚Â· Windows backend for Mesa i915g

Target the SX280 (8086:2582) on Windows 7 SP1 x86. Keep the tested softpipe ZIP as a control. Use a separate Mesa build directory and application-local DLLs. Defer LLVM, Vista compatibility, ICD registration and shared resources.

## What already works

The softpipe test covers WGL context creation and OpenGL readback. It never swaps a visible window. The 2.5 escape proves fixed-address Gen 3 rendering with a private completion token. The missing link is scheduled work using resources that Windows can move.

Mesa paths below are relative to the 25.1.9 checkout. Start with `src/gallium/drivers/i915/i915_winsys.h`. The Gallium driver already recognizes 915G. Its DRM backend is a reference for buffer lifetime, relocation and submission semantics.

## Repository boundary

Fri915 owns the KMD, the versioned command definition in `common/igfx_shared.h` and [standalone test](../tests/WINSYS.md). The separate mesa-fri915 repository owns the Mesa build changes, WGL integration and future Gallium winsys. Use the committed Mesa changes directly.

## Bring-up order

1. **Windows static build passed.** Wire the driver into `targets/wgl/meson.build` with the real winsys in step 6.
2. **3.2a passed on the SX280.** Device, context, distinct pattern readback across unlock/relock and cleanup passed.
3. **3.2b passed on the SX280.** Both fills used Patch. The triangles reused resident addresses and returned 1,352 pixels with center FF7D433F. Guards, peer allocation and the 2.5 regression passed.
4. **Implement the Gallium callbacks.** Begin with linear buffers, returning actual stride and I915_TILE_NONE from buffer_create_tiled. Handle map, write, unmap, busy queries and destruction. Record batch offsets, access and allocation references at relocation time. Keep references alive until completion. Start with one outstanding submission and a bounded wait. In this checkout i915_screen.c expects 1 for successful fence_signalled and fence_finish. Exercise poll, wait, timeout and destruction under load.
5. **Enable a constrained Mesa draw.** Capture the commands for one untextured triangle. Validate allowed packet types, lengths, state, vertex ranges and every address-bearing field against allocation bounds in the KMD. Execute a driver-owned validated copy. Reject unsupported state before enqueue. Never forward arbitrary user batch addresses or reuse the escape as a general submission interface. Check clipping, stale handles and malformed relocation lists with host tests.
6. **Connect WGL and prove 3.3.** Add explicit GALLIUM_DRIVER=i915 selection in `targets/wgl/wgl.c` via i915_screen_create. Fail visibly on an unavailable adapter. Add a distinct presentation branch before the softpipe resource cast. First use glReadPixels and compare with the softpipe baseline, requiring an Intel renderer and a matching KMD submission trace. Then test SwapBuffers with a visible window using synchronized linear readback and a GDI blit. Check row pitch, orientation, channel order, resize and repeated swaps. Evaluate direct presentation separately.

## Current handoff

The [3.2c-d probe](../tests/BATCH.md) uses the Mesa i915 Gallium context and synchronous callbacks. The KMD validator accepted both captured packets and rejected invalid state, vertex coordinates and relocation words. Hardware execution is pending. This first path supports one linear 64x64 target per submission without texture sampling, sharing, an asynchronous queue or WGL selection.
