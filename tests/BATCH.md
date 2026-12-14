# Fri915 3.2c–d · Mesa i915 batch test

Use the SX280 local Windows 7 SP1 x86 console. Save work before installing this experimental KMD. Keep **rollback-c671e07** accessible. It contains the driver from the successful 3.2a–b test.

Extract the whole ZIP. From a command prompt in the extracted folder run these steps in order. Stop at the first failure.

1. Run `i915-wddm-check.exe capture` before installation. It uses Mesa and memory-backed callbacks only. Expect PASS capture only, with 6 words at relocation index 4 and 65 words at index 37.
2. Install the new test-signed **igfxkmd** driver using the same process as 3.2a–b. Confirm the desktop works. Start DebugView kernel capture and run `winsys-test.exe all` to check the old path.
3. Run `i915-wddm-check.exe fill`. Expect PASS hardware readback, changed=0 and center=ff2864c8.
4. Run `i915-wddm-check.exe triangle`. Expect a background fill and then a triangle, changed=1352 and center=ff7d433f. Check that window moves and repaints still work.

These are console checks. There is no OpenGL window yet. The included `smoke.exe triangle` remains the old independent visual test. Save console output and DebugView lines containing `Render v2`, `Patch Render`, `PRB0 Render` and any errors or timeouts. Patch may be skipped for resident targets.

## What is being tested

The Mesa checkout owns the Gallium winsys, draw test and D3DKMT bridge. The Fri915 checkout owns the versioned interface and driver. V1 remains available for the original diagnostic. V2 accepts only the captured fill or inline triangle layout, with a zero placeholder for the target. The KMD validates its own snapshot, resolves the guarded allocation and writes the relocated stream to PRB0. The Mesa bridge waits using a synchronized lock and checks both guards.

From a VS2019 x86 Native Tools prompt with SDK 19041, rebuild the Debug Win32 driver and run `src\tests\build-winsys.cmd`. With the MinGW32 build-i915 tree configured, run the Mesa-side `mesa\src\gallium\winsys\i915\wddm\build.ps1` in a separate Windows PowerShell process. It captures both packets, then passes the capture to Fri915's render-test.exe. Keep the two repository revisions paired.
