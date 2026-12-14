# Fri915 3.2a–b · SX280 test

Use the Windows 7 SP1 x86 local console with the 915G display active. Save work before installing the experimental driver. Keep the rollback folder accessible in case of a hang or boot failure. The hardware path needs confirmation on the SX280.

1. Extract the ZIP. Install the **igfxkmd** driver using the same test-signing procedure as 2.5. The updated KMD is required for scheduled draws. The original 2.5 package is in **rollback-6a079f3**.
2. Confirm desktop repaints and window movement still work. Start DebugView kernel capture.
3. From the extracted directory run `winsys-test.exe all`. This console test does not open a preview. It stops at the first failure. Save the output and DebugView log.
4. Look for `PASS adapter`, `PASS allocation`, `PASS fill`, two triangle coverage readings of 1352, `PASS triangle` and `PASS including cleanup`. Exit codes are 0 for success, 1 for test failure and 2 for invalid usage.
5. Recheck the desktop. The included `smoke.exe fill` and `smoke.exe triangle` are the previous independent escape tests. Their preview windows are useful controls.

## Isolate a failure

| Command | Last checkpoint |
| --- | --- |
| `winsys-test.exe adapter` | Open the display adapter and verify Fri915 reports 8086:2582, Gen 3 |
| `winsys-test.exe allocation` | Create device and context, write and relock two 24 KiB allocations, compare every word |
| `winsys-test.exe fill` | Submit a 64×64 blue fill to each target through D3DKMTRender |
| `winsys-test.exe triangle` | Submit the RGB triangle to each target, checking coverage and color samples |
| `winsys-test.exe all` | Run all stages in one context with four successive submissions |

Every draw checks the 4 KiB guard on each side of the image and the other allocation. A synchronized read lock waits for the submitted write. Busy retries stop after five seconds. The tests do not require Mesa, MSYS2 or a new UMD.

Capture `Render op`, `Patch Render`, `PRB0 Render` and any timeout or reset messages. The initial segment offset can be FFFFFFFF until placement. An already resident allocation may skip Patch. A pass checks the scheduled output but does not guarantee VidMm moved an allocation. Compare the placement logs before claiming a hardware relocation.

## Rebuild

Build the KMD in Debug Win32 with VS2019 and WDK 19041. Run `src\tests\build-winsys.cmd` from the VS2019 x86 Native Tools prompt. It builds the diagnostic and runs the host BLT, smoke batch and scheduled draw tests. Output goes under `src\kmd\build\Win32\Debug`.
