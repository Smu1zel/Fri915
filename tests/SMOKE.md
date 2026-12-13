# Fri915 2.5 on the SX280

Use Windows 7 SP1 x86 with the GMA 900 (8086:2582) as the primary display. Save work before trying an experimental kernel driver. Keep the 2.3b rollback package accessible. Both tests passed on the SX280 at the local console. The triangle covered exactly 1,352 pixels and the fill matched all 4,096 pixels.

1. Install the test-signed Debug driver from the **igfxkmd** folder using the same procedure as 2.3b. Verify the desktop still works. Start DebugView with kernel capture enabled.
2. From a command prompt in the extracted folder run `smoke.exe fill`. Expect PASS, a blue square and matching center and corner values of `ff2864c8`. Close the preview to return to the prompt.
3. Only after the fill passes, run `smoke.exe triangle`. Expect a red top, green lower right and blue lower left blending across a triangle on a dark background. Expect roughly 1,352 changed pixels and a new completion token.
4. Save console output and the lines containing `Smoke`, `PRB0` or `Resetting`. Check desktop dragging and repaints again. On a hang, timeout or bad image, stop testing and preserve any available logs. The **rollback-9b1aadd** folder contains the prior driver.

The preview enlarges a 64×64 GPU readback to 384×384 with GDI. The blitter clears the target and Gen 3 draws the triangle. The tool does not render a substitute image. Exit codes are 0 for pass, 1 for setup or escape failure and 2 for a pixel mismatch.

## Development

Build the Win32 Debug KMD with WDK 19041, then run `build-smoke.cmd` from the VS 2019 x86 Native Tools prompt. The tool lands beside the driver package under `kmd/build/Win32/Debug`. Compile `gen3_smoke.cpp` separately with `cl /W4 /WX gen3_smoke.cpp` for host batch checks.

Only Debug builds accept the two fixed operations. PRB0 stays at 64 KiB. Two immutable batches at GTT 0x810000 and 0x810200 share the target at 0x811000, below VidMm at 0x900000. The escape waits on HWS DWORD 0x21 with a bounded poll. Normal VidSch fences retain DWORD 0x20. This tests fixed-address batch execution and pixel readback. Dynamic relocation, VidSch scheduling of 3D work and a real UMD remain separate tasks.
