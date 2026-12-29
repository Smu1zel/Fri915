# Fri915 3.3b and 3.3c hardware checks

Save work before installing this experimental driver on the SX280. Extract the ZIP into a new folder. The rollback-3.3a folder contains the verified earlier driver. Use the original 3.3a archive with it if rollback is necessary.

Install the test-signed driver from igfxkmd. Check desktop redraw and window moves. Run locally at the Windows 7 console. Stop at the first failure and keep console output. DebugView kernel logs are helpful on failure. The KMD limits successful render logging to avoid flooding it during animation.

## Stage 1

Run `winsys-test all`, `i915-wddm-check triangle` and `triangle`. Expect the existing 1,352-pixel result. To test old v2 compatibility directly, use the old 3.3a triangle from its own directory with this new driver.

Run `frames small`, `frames odd` and `frames large`. Look for PASS on each and check for skew or color corruption. Keep the window visible.

## Stage 2

Run `frames quad` and expect a 78-word draw. Then run `frames spin` and `frames stress`. See WGL.md for sampling and timing. Check the desktop again afterward. Record FPS and any corruption, pauses, hangs or timeouts.

## Driver scope

V3 preserves the v2 header fields and expands the batch to 117 words. The v2 wire format remains 284 bytes. V3 uses one guarded allocation described as page rows. Render derives dimensions from the fill or draw rectangle and checks a 64-byte-aligned pitch, available capacity, relocation and every inline vertex. The validator accepts at most five independent inline triangles, one pass-through program, one color target and no depth. The current limits are 1024 pixels per axis and 4 MiB usable storage. The hardware test matrix goes up to 640x480.

Build the Win32 Debug KMD and src/tests/build-winsys.cmd first, then run the Mesa-side build-wgl.ps1. render-test.exe accepts multiple capture paths. It checks malformed lengths, typed fields, guarded placement, relocation, variable extents and complete primitive boundaries.
