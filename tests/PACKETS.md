# Fri915 3.3a on the SX280

Extract the full archive into a fresh directory. Save work and keep the known-good 3.2cd package in rollback-3.2cd accessible. Keep the previous 3.3 OpenGL ZIP for use with that rollback driver.

1. Install the test-signed Win32 driver from igfxkmd using the same method as 3.2cd. The new Mesa build requires this driver. Verify the desktop and window moves.
2. Run `winsys-test.exe all` locally on Windows 7. Expect all v1 tests including cleanup to pass.
3. Run `i915-wddm-check.exe triangle`. This submits a clear and a Gallium triangle (line width 0.5). Expect 1,352 pixels and center ff7d433f.
4. Run `triangle.exe` from this archive. The original OpenGL line width is 1.0. Expect the same coverage, center and presented RGB (125, 67, 63), no GL errors and PASS. Keep the small window unobstructed.
5. Stop on failure. Save console output and any DebugView Render v2, Patch, PRB0 or error lines. If needed, reinstall the rollback driver and use the original 3.3 ZIP.

## Scope and host verification

The ordered v2 validator accepts one full 64x64 linear fill or one complete inline triangle with a single relocated color target. State remains restricted to the known packet order, pass-through shader, disabled depth and bounded XY coordinates with zero Z. Only the two tested line widths are accepted. Width has no effect on filled triangles.

Build src/tests/build-winsys.cmd under VS2019 x86 with SDK 19041. Run render-test.exe with either capture.txt or wgl.txt to exercise packet boundaries, state, relocation indices and mutations. The Mesa WDDM build-wgl.ps1 script generates both offline captures, invokes the validator and checks that only triangle word 18 differs. The offline trace contains marker pixels for presentation checks and does not measure hardware coverage.
