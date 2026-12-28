# Open-Source WDDM 1.1 Driver for Intel Gen 3 (GMA 900 / GMA 3150)

## Project Overview & Goals
Build an open-source **WDDM 1.1** (falling back to WDDM 1.0 if required) graphics driver for Intel Gen 3 hardware, bringing modern WDDM modesetting and hardware-accelerated OpenGL + Direct3D 9 (and D3D11 Feature Level 9_1 / DWM) to hardware that never received an official WDDM driver.

### Target Environment
- **Primary Test Hardware**: Dell OptiPlex SX280 — **Intel GMA 900** (915G / 915GV, Gen 3.0)
- **Secondary Test Hardware**: **Intel GMA 3150** (Pineview, Gen 3.5)
- **Target OS**: **Windows 7 SP1 x86** (DWM-optional for clean Full WDDM 1.1 / `PRB0` / OpenGL bring-up) + **Windows 8.1 x86 Checked/Debug Build** (strict `dxgkrnl` assertions & DWM/FL 9_1 verification)
- **Primary Display Setup**: **DVI-I in analog VGA (CRT) mode** connected to a TV with **no EDID** (must cleanly handle missing EDID and expose fallback VESA/standard modes)
- **Build Toolchain**: Visual Studio 2019 + Windows 10 2004 WDK (19041), targeting Windows 7 (`Windows7` / `NTDDI_WIN7`, x86 — runs on both Windows 7 and Windows 8.1)
- **Building**: run `build.cmd` or build `kmd/igfxkmd.sln`, with branch `26.3` of `mesa-fri915` next to this repository. The first run downloads the 32-bit compiler and the Python modules and checks them. Still needed: Visual Studio 2019, the SDK and WDK 19041, MSYS2 with bison, flex and curl, Python 3.9 or later and ninja. The package lands in `kmd/build/Win32/Release/igfxkmd`. `build.cmd Release x64` makes the one for 64-bit Windows in `kmd/build/x64/Release/igfxkmd`. That also needs the 64-bit GCC of MSYS2 (`mingw-w64-x86_64-gcc`).
- **License**: **MS-PL** (matching the Microsoft `KMDOD` sample; compatible with Mesa's MIT license)

### Workspace Layout & Reference Rules
| Directory | Purpose | Licensing / Usage Notes |
| :--- | :--- | :--- |
| `src/` | Our driver source tree (KMD, UMDs, test tools) | MS-PL (+ MIT where linking/incorporating Mesa) |
| `Windows-driver-samples/video/KMDOD/` | Milestone 1 starting scaffold | MS-PL |
| `2.6.39/` | Linux 2.6.39 `i915/` + `intel-gtt.c` | **Reference only** (most of `i915` is MIT, but `intel-gtt.c` is `GPL and additional rights` — do not copy-paste GPL code into MS-PL files) |
| `mesa/` | Mesa 26.3 (`i915g`, `wgl`, `nine`) | MIT; branch `26.3` of mesa-fri915, which carries `nine_shader.c` / `nine_ff.c` alongside `i915g` |
| `proprietary_drv/` | 32-bit Pineview WDDM 1.0 reference | Last-resort behavioral/register verification only |

---

## Architecture Summary (Path A → Path B)
1. **Kernel-Mode Driver (KMD)**: Starts as a `KMDOD` display-only driver for modesetting, then upgrades to a **Full WDDM 1.1 KMD** (`DxgkInitialize`) managing the 915G GTT aperture (PCI BAR 3), VidMm paging buffers, Gen 3 Render Ringbuffer (`PRB0`), and fence IRQs.
2. **OpenGL (Path A — First 3D Bring-up)**: Custom WDDM `i915_winsys` (`D3DKMT*`) wired into Mesa 25.1 `i915g` + WGL (`libgl-gdi` / OpenGL ICD). Fastest path to a real hardware-rendered triangle and OpenGL 2.1 apps without fighting DWM.
3. **Direct3D 9 WDDM UMD (Path B — Full Windows Acceleration)**: Custom WDDM D3D9 UMD (`D3DDDI`) stacked directly on Gallium3D (`i915g`), reusing the WDDM winsys and adapting Mesa 25.1's `nine_shader.c` / `nine_ff.c` for SM 1.x–2.0 bytecode translation and fixed-function shaders. On Windows 8.1, this automatically unlocks **D3D9 apps, DWM hardware composition, Direct2D, and D3D11 Feature Level 9_1** (`d3d10level9`).

---

## Implementation Milestones & Checklist

### Milestone 1: KMDOD Baseline & GMA 900 Modesetting (Analog VGA, No EDID)
- [x] **1.1 Project Scaffold**: Copy `Windows-driver-samples/video/KMDOD` into `src/kmd/` (`core/` + agnostic `hw/` + `gen3_*`), configure VS2019 + WDK 2004 targeting Windows 8.1 x86 (`WindowsV6.3`), and verify clean signed build (`igfxkmd.sys` + `igfxkmd.cat`).
- [x] **1.2 INF & Install Verification**: Verified on SX280 Windows 8.1 x86 Checked build — installs cleanly with zero error codes ("working properly") and WDDM 1.2 `DXGK_DRIVERCAPS` (`536` bytes) match.
- [x] **1.3 PCI BAR Mapping & Hardware Probe**: Verified on SX280 (`addresses.txt`): BAR 0 MMIO `0xDFF00000` (512 KB), BAR 2 GMADR `0xC0000000` (256 MB), BAR 3 GTT `0xDFEC0000` (256 KB), Pipe A + ADPA active.
- [x] **1.4 Analog VGA (CRT) Output & EDID-less Fallback**:
  - Reports CRT (`D3DKMDT_VOT_HD15`) in `QueryChildRelations` and handles missing EDID cleanly.
  - Without an EDID, offers 16 VESA/CEA modes at 60 Hz from `640×480` to `1920×1200`, with `1024×768` Preferred (`g_StandardModes` in `intel_hw.cxx`, added through `bdd_dmm.cxx` with KMDOD-compliant `D3DKMDT_FREQUENCY_NOTSPECIFIED`). With an EDID only the first four accompany the mode of the monitor.
- [x] **1.5 Native Modesetting (Pipe A, DPLL, ADPA, Plane A, GTT FB)**:
  - Allocates an 8 MB write-combined framebuffer mapped into 915G BAR 3 GTT at `Aperture+0x00800000` (above BIOS stolen memory).
  - Implemented 915G DPLL solver (`Gen3FindBestPll`), Pipe A timings, `ADPA` polarities, and Plane A programming in `hw/gen3_hw.cxx`, wired into `CommitVidPn`.
  - **Verified on SX280 + EDID-less Sansui TV**: Windows 8.1 renders cleanly at native **`1360×768 @ 60 Hz`**!

### Milestone 2: Upgrade to Full WDDM 1.1 KMD & Raw Hardware Smoke Test
- [x] **2.1 Full WDDM Entry Point**: Converted from `DxgkInitializeDisplayOnlyDriver` to `DxgkInitialize` (`DRIVER_INITIALIZATION_DATA`, `DXGKDDI_INTERFACE_VERSION_WIN7`; Windows still counted this as WDDM 1.0 until 2.6), preserving the proven VidPN/modesetting stack.
- [x] **2.2 GTT & VidMm Aperture Segment**:
  - Exposed BAR 3 GTT (`Aperture+8 MB` .. `256 MB` = 248 MB, with 4 KB zeroed scratch page for unmapped PTEs) as Segment 1 (`Aperture` + `CpuVisible`) in `QueryAdapterInfo(QUERYSEGMENT)`.
  - Implemented `GetStandardAllocationDriverData`, `CreateAllocation`, `DestroyAllocation`, `DescribeAllocation`, `OpenAllocation`, `CloseAllocation`, `BuildPagingBuffer` (`MAP_APERTURE_SEGMENT` / `UNMAP_APERTURE_SEGMENT`), `SetVidPnSourceAddress`, `GetScanLine`, and DIRQL-synchronized fence completion in `core/wddm_render.cxx`.
- [x] **2.3 Render Ringbuffer (`PRB0`) & Fence Interrupts**:
  - [x] **2.3a Ringbuffer & GPU IRQs**: **Verified on SX280 first try!** `PRB0` (`GTT=0x00800000`, `CTL=0x0000F001`), `HWS_PGA`, and `MI_USER_INTERRUPT` (`IER=0x00000002`) live on every desktop frame (`HEAD == TAIL` stepping `0x18`..`0x78`, `CompletedFence = 1..5`).
  - [x] **2.3b Hardware 2D Blitter** — SX280 Windows 7 SP1 verified hardware Present copies at 1360×768. VidMm exposes 247 MiB starting at +9 MiB. Eight PRB0 copies logged, with matching HEAD and TAIL at all five logged fence completions. Window corruption resolved. Slight tearing remains without DWM.
    - [ ] Follow-up coverage in the [blitter plan](BLITTER.md) includes DMA and surfaces above 32 MiB, timeout recovery and Windows 8.1 checked testing.
- [x] **2.4 Minimal Stub D3D9 UMD**: Built `src/umd/igfxumd32/` (`igfxumd32.dll`, packaged & signed with `igfxkmd.inf` at `FeatureScore=F6`). **Verified on SX280 Windows 7 SP1**: Full WDDM 1.1 live desktop running cleanly with BAR 3 GTT VidMm paging, VidSch DMA/Patch/SubmitCommand, and native Gen 3 display scanout!
- [x] **2.5 Hardware Smoke Test (Pre-Mesa)** — both passed on the first run at the SX280 console, Windows 7 SP1 x86, GMA 900 (8086:2582), commit `6a079f3`.
  - [x] Build the Debug-only escape and [Win32 smoke tool](src/tests/SMOKE.md) with two fixed batches and private HWS completion.
  - [x] XY_COLOR_BLT filled all 4,096 pixels with `0xFF2864C8` (token 2).
  - [x] Inline RGB triangle with pass-through pixel shader covered exactly 1,352 pixels (token 1). Fixed GTT targets and a private HWS slot leave VidMm relocations and scheduled 3D fences for later testing.
- [x] **2.6 GDI acceleration, which is what makes it WDDM 1.1**: Windows and dxdiag called the driver WDDM 1.0 until 2026-12-24, although it was built for the 1.1 interface. The model is 1.1 only with `SupportKernelModeCommandBuffer`, `DxgkDdiRenderKm` and a cache-coherent aperture segment. Verified on the Q35: dxdiag shows WDDM 1.1 and `wddm-check` reads 1105. Not yet run on the SX280 or Windows 8.1.
  - [x] `hw/gen3_gdi.hxx` turns GDI commands into blitter and 3D streams: fills, copies with any ROP3, stretch, alpha blend, color key and ClearType. They go through the existing Patch and SubmitCommand path.
  - [x] GDI surfaces that the CPU also reads are cached and mapped with snooped GTT entries. Windows packs them linearly: the pitch comes with each command, and a rectangle may start beyond the end of a row.
  - [x] `gdi-check [off]` compares 112 results on the screen with software GDI, with Aero on and off. `gdi-test` checks the streams on the build PC.
  - [x] Hovering over Explorer's Back button no longer shows a black box while the glow fades (8.14.1.11). A blend without per-pixel alpha treated its source as opaque, so clear glass turned into solid black. The constant now fades alpha like the colors. `gdi-check` had only compared colors. It now compares alpha as well, except for color keys, where we copy the source's alpha as the WDK says and software GDI clears it.
  - [x] A page flip written between the start of vertical blank and its interrupt takes effect one frame later. The driver now reports the page that is really shown. Before that, Windows could draw into the visible page. This probably caused a half-drawn window seen once on 2026-12-24. It did not return in 18 screenshots of opening and closing windows.
  - [x] Microseconds per call, Aero on (GPU) and Aero off (software): fill 640x480 200 and 104, copy 256x256 175 and 55, scroll 600x440 508 and 280, blend 256x256 264 and 400, text line 24 and 16. Only blending gets faster; the CPU no longer has to do the rest.
  - The version is fixed (8.14.1.43) in `common/igfx_version.h` and `igfxkmd.vcxproj` (Windows 7 numbering for WDDM 1.1). Raise both for a release.
  - In the debug boot entry each log line takes about 7 ms on the serial port. Measure speed in the normal entry.
- [x] **2.7 Hardware mouse pointer** (`hw/gen3_cursor.cxx`): the cursor plane of pipe A shows all pointers up to 64x64. Windows still draws larger ones itself. Verified on the Q35 on 2026-12-24.
  - [x] All three pointer types: blended, monochrome with inversion, and masked color. In the masked mode a top byte of 0 is transparent, 0xFF shows the color and anything else inverts the screen. This was found by experiment.
  - The hardware can XOR the screen with black or white only. Masked pointers with another XOR color get a plain inversion for bright colors. If the driver refuses the shape or does not offer the type, Windows shows the pointer in black and white, which is worse.
  - [x] Clipped ClearType text is no longer drawn twice under the pointer with Aero off. `gdi-check` keeps the pointer over its text to test this.
  - [x] `pointer-check show N S` puts a pointer next to the same image drawn by GDI, for a photo or PiKVM: screen captures leave the pointer out. `pointer-check stress` moves it, changes shapes and switches modes (3 us per move, 38 us per shape).
  - [ ] 915 and 945 read the image through its physical address instead of the GTT. The code is there but has not run on such a chip (SX280).
  - Direct3D turns the pointer's shadow and hot tracking off while a program is in full screen, and on again when it leaves. A game that crashes or is closed by force leaves both off until the next logon. The driver shows the shadow correctly.
  - [ ] The pointer is switched off before a bug check. Not tested.
- [x] **2.8 Sleep, resume and monitor power** (`hw/gen3_power.cxx`), verified on the Q35 on 2026-12-24.
  - [x] Before S3 the driver lets the ring run empty, turns the display off and keeps the page table, its control register, the BIOS set-up registers and the chipset flush page. Afterwards it restores what has changed and restarts the ring. Windows sets the mode again itself.
  - [x] On the Q35 the page table survives S3 and FW_BLC, FW_BLC2 and the display registers do not. It is still compared with a copy, because no other board has been tried.
  - [x] While the chip sleeps the interrupt handler claims nothing: its registers read as all ones and the line may be shared.
  - [x] The monitor gets no signal when Windows turns it off, over DVI and VGA (VGA not tested). Windows asks for it with an empty topology, and the monitor's power state comes after that.
  - [x] `sleep-check [seconds] [rounds] [minutes]` sleeps, wakes by timer and checks that a GDI bitmap, a Direct3D surface and an OpenGL texture from before still have their contents. `sleep-check monitor` only switches the monitor. 12 sleeps passed, with and without the debugger, by timer, by keyboard and by Windows' own idle timer. After three sleeps the unlocked desktop was compared too, and `gdi-check`, `aero-check`, `gl-window-check`, `d3d9ex-check` and `pointer-check` passed in the same session.
  - [x] Tested again with 8.14.1.7: two sleeps, one of them while Half-Life 2 was drawing in fullscreen without VSync. After unlocking, the game went on by itself with the right picture and the same frame rate (32.9 at the canals dam). The other tests passed after waking, too.
  - The first `aero-check` after logging on or unlocking twice moved windows at 30 frames per second instead of 60. Ten later runs reached 60, also right after the monitor was off. After a restart with 8.14.1.9 the first two runs, four minutes apart, had 30 and the next three 60. Cause not found.
  - [x] Tested again with 8.14.1.16: three sleeps, the first while `flip-check` ran at about 700 frames per second and its copies were on the screen. The GDI, Direct3D and OpenGL pictures were intact. After unlocking, all tests on the Q35 passed without a restart.
  - A fullscreen program that quits while the lock screen or Ctrl+Alt+Del is in front leaves its display mode behind, 640x480 for example. A program that only calls `ChangeDisplaySettings`, without Direct3D, does the same without any sleep, so this looks like Windows and not the driver. No other driver was compared. The stored mode stays right, and programs that recover from the lost device end normally.
  - [x] Windows commits the same mode again for the UAC prompt, for example. The monitor lost its signal each time, because the driver set the mode anew. It now leaves the pipe alone if nothing has changed (8.14.1.23).
  - [x] After a mode change the picture stays black until Windows says where it lies in memory (8.14.1.23). A G31 showed a purple, shifted picture for half a second after waking up. That is gone, but it is not proven which of the two changes did it.
  - `sleep-check` needs a mode of at least 768x504. In a smaller one its window hangs over the edge and it reports wrong tiles.
  - After a timer wakes the PC, Windows leaves the monitor off until somebody uses it, and sleeps again after two minutes. That is normal.
  - A program that starts OpenGL while Windows is going to sleep (a few seconds) gets no context. It works again after waking, and programs already running are not affected. The failing call was not identified; the display being off by then is the likely reason.
  - [ ] Hibernation is written (the display stays on for Windows' progress screen) but not tested. It is turned off on the Q35.
  - [ ] SX280 not tested.
- [x] **2.9 Gamma ramps** (`hw/gen3_gamma.hxx`, 8.14.1.18), verified on the Q35 on 2026-12-24.
  - [x] Windows 7 fades from the welcome screen to the desktop with gamma ramps only: about 0.5 s down to black and 0.5 s up, seen in the driver's log of a logon. The driver used to refuse every ramp, so there was no fade, with or without Aero. Brightness settings of games had no effect either.
  - [x] The palette of pipe A has 256 entries with 8 bits per color. The picture and the pointer go through it in all modes. Every mode change writes it again. The default is exactly linear, so colors stay the same.
  - [x] Ramps from `SetDeviceGammaRamp`, from Direct3D 9 in full screen and from the logon fade reach the chip, and the old ramp is back afterwards. The palette is also right after the monitor was off, after 16-bit modes and after one sleep. This was read back from the chip with a test build.
  - [x] `gamma-check` sets ramps, `gamma-test` checks the conversion on the build PC. Windows remembers a ramp even if the driver refuses it, so `gamma-check` alone proves nothing: look at the screen (`gamma-check show 60 5`).
  - [x] Watched through PiKVM: the welcome screen fades to black and the desktop fades in. Color bars in a 16-bit mode look like those with 32 bits, and white stays full white. Light grays look slightly green, because green has one bit more and rounds up there.
  - [ ] SX280 not tested.

### Milestone 3: OpenGL 2.1 via Mesa 25.1 `i915g` (Path A)
- [x] **3.1 Build Mesa 25.1 for Windows x86** — build `i915g` with `libgl-gdi` (WGL).
  - [x] [Software baseline](src/tests/SOFTPIPE.md) built with MSYS2 MinGW32 GCC 15.2, Mesa 25.1.9 softpipe and LLVM disabled. Host WGL test passed with OpenGL 3.3 compatibility and correct pixel readback.
  - [x] Windows 7 SP1 x86 on the SX280 loaded the local DLL. Mesa 25.1.9 softpipe reported OpenGL 3.3 compatibility, center RGB (130, 65, 60), corner (0, 0, 255) and GL error 0.
  - [x] Build i915g for MinGW32 with softpipe configured. The 32-bit mock winsys test linked and initialized a 915G screen. LLVM remains disabled.
  - [x] Linked i915g into the x86 WGL build. Host capture reports i915 (chipset 915G), OpenGL 2.1 Mesa 25.1.9. Hardware verification passed in 3.2e.
- [x] **3.2 WDDM `i915_winsys` Backend** — Mesa integration lives in mesa-fri915. Fri915 owns the KMD, submission ABI and standalone diagnostics.
  - [x] **3.2a** SX280 Windows 7 SP1 x86 verified adapter 8086:2582, 247 MiB aperture, device, context, two 24 KiB allocations, pattern readback and cleanup.
  - [x] **3.2b** Scheduled fills resolved both nonresident targets in Patch (fences 4310, 4314). Triangles reused resident addresses without Patch (4322, 4329). Both covered 1,352 pixels with center `FF7D433F`. Guards, peer allocation and old escape passed without hangs. Migration of a resident allocation remains untested.
  - [x] **3.2c** SX280 passed linear BO mapping, writes, relocation rollback, fence references and the two-target regression with guard and peer checks.
  - [x] **3.2d** SX280 verified Mesa-generated v2 batches on PRB0. The 6-word fill returned `FF2864C8` (fence 3317). The clear and 65-word triangle (3382, 3384) covered 1,352 triangle pixels with center `FF7D433F`.
  - [x] **3.2e** SX280 verified explicit i915 WGL selection, synchronized readback and visible GDI presentation.
- [x] **3.3 First OpenGL Triangle** passed on Windows 7 x86 with Mesa 25.1.9 i915 (915G). Repeated launches returned 1,352 pixels, center and presented RGB (125, 67, 63), GL error zero.
  - [x] **3.3a** SX280 passed winsys-test all, Gallium triangle and WGL triangle with native line widths. Both triangles covered 1,352 pixels and GL readback matched presentation at RGB (125, 67, 63).
  - [x] **3.3b** SX280 passed all three regressions and [size checks](src/tests/FRAMES.md). Coverage matched the host reference at 320x240 (25,220), padded 321x241 (25,415) and 640x480 (101,400).
  - [x] **3.3c** SX280 passed the 78-word quad (43,200 pixels), rotating triangle and stress run. At 640x480, spin reached 154 frames in 10.08 s (15.28 FPS) and stress reached 939 in 60.11 s (15.62 FPS). These are end-to-end rates with synchronous submissions, guard checks, sampled readback and GDI presentation.
  - [x] **3.3d** Depth buffers and multiple relocations.
    - [x] Kernel side verified on a Q35 (8086:29B2), Windows 7 SP1 x86. ABI v4 (`IGFX_EXEC_COMMAND`) takes general streams of up to 8,192 words and 512 relocations, checked by `kmd/hw/gen3_exec.hxx`. `tests/exec-hw.c` drew two depth-tested, textured, indexed quads. 15,000 frames ran in 1.84 s with no wrong pixels, and five unsafe streams were refused.
    - [x] Preemption requests are now reported to VidSch. Before that, each one ended in a 2 s timeout and a ring reset.
    - [x] `D3DKMTPresent` copies a render target to a window on the GPU. It needs one source sub-rectangle, and its rectangles are relative to the window.
    - [x] The Mesa winsys uses v4: many buffers per batch, asynchronous submission and GPU presents. `mesa_winsys/build-icd.ps1` builds it. `check.c`, `capture.h`, `capture.c`, `frames.c`, `triangle.c` and the older build scripts have not been rebuilt for v4.
  - [x] **3.3e** Textures, sampler state and additional shader programs. `tests/gl-check.c` compares pixels for 20 cases on the Q35: depth, stencil, blending, 2D/3D/cube/shadow textures, mipmaps, GLSL, render to texture and an 80,000 triangle mesh. All pass, in the debug and the normal boot entry. Mesa softpipe passes the same checks, and the torus differs by 2 of 40,544 pixels.
    - [x] i915g kept 4 of the 5 bits of a register number, so constants 16 to 31 could be mistaken for 0 to 15.
    - [x] i915g cut shaders off after 64 instructions in total. The hardware takes 64 arithmetic, 32 texture and 27 declarations.
    - [x] Constants copied to U registers and shared products are now reused. The GPU Caps soft shadow shader went from 83 arithmetic instructions to within the limit of 64.
  - [x] **3.3f** Textured, lit, depth-tested torus with 10,000 triangles: 64 FPS at 320x240.
- [x] **3.4 OpenGL ICD Registration**: `igfxicd32.dll` and `fri915-kmt.dll` are in the INF and the signed package. Windows reads `OpenGLDriverName` when the adapter starts, so registering needs a restart. Installing through the INF works on the Q35 (`devcon update`, 2026-12-23): it copies all four files and writes the registry values. First add `igfxkmd.cer` to the trusted roots and trusted publishers of the PC (`certutil -f -addstore`), or Windows asks about the unknown publisher.
  - [x] GPU Caps Viewer 1.64.5 on the Q35 at 600x600: Simple Mesh 21 FPS, Cel-Shading 57, Point Sprite Particles 17 to 71, Soft Shadows 6, Furry Cube 2 to 4.
  - Not possible on Gen 3: HDR (needs two render targets), Geometry Instancing (needs `GL_EXT_gpu_shader4`), and the GL 3.x and 4.x demos.
- [x] **3.5 Compiled vertex shaders**: since 8.14.1.24 Draw compiles them to SSE2 code itself (`draw_vs_sse.c` in Mesa), without LLVM. The package shrinks from 151 to 33 MB. `DRAW_USE_SSE=0` selects the interpreter.
  - [x] G31 with a Core 2 Duo E8400, nanoseconds per vertex with 8, 20 and 32 instructions: 28, 36 and 40. LLVM: 28, 36 and 39. Interpreter: 585, 1039 and 1481. The first draw with a new shader takes 0.2 to 1.2 ms, with LLVM 3.6 to 4.8.
  - [x] 15,000 random shaders with conditions, loops and indirect constants gave the same bits as the interpreter, with and without the clip test. Left out: MIN, MAX and saturation of NaN, and constants that NaN selects, which now are zero. sin, cos, pow, exp2 and log2 differ by 1e-6 at most.
  - [x] Half-Life 2 ended with "abnormal program termination" after a few seconds of driving at the canals (8.14.1.24 on the Q35, every time). Shaders run on groups of four vertices, and those behind the last one have any content, also as the number of a bone. The check of that number used a wrong size: i915g took the whole upload buffer of 1 MB for the constants of the shader and multiplied it by 16. It now passes the real size (8.14.1.25). `umd-check` draws with wrong bone numbers and crashed in the old driver, also with the interpreter.
  - [x] Half-Life 2, circles in the open water at the dam on the Q35, two runs each: 53.4 and 54.4 frames per second, with LLVM in 8.14.1.21 53.2 and 53.9. The draw calls take 6.1 ms of a frame instead of 5.2. The GPU is the limit there, so it does not show.
  - [x] Scenes with many vertices were slower than with LLVM in 8.14.1.25. 3DMark 2001 SE on the Q35, frames per second with 8.14.1.21 (LLVM), 8.14.1.25 and 8.14.1.26: Car Chase 69.2 / 36.4, 59.2 / 31.8 and 93.5 / 52.8, Dragothic 94.6 / 58.1, 96.4 / 51.0 and 98.5 / 56.6.
    - The fixed function of Direct3D has a loop over the lights and a condition for each kind of light. All of that depends on constants only. The compiler now follows such conditions and loops when it makes the code, and calculates what depends on constants once per draw. The code checks the constants. If they lead another way, it is made again, up to 16 times per shader. After that a version with real branches is used.
    - Vertices are fetched and shaded in blocks of 12 KB, so that they stay in the first cache. The most used shader of Car Chase took 108 cycles per vertex in the game and 51 with everything in the cache.
    - Cycles per vertex before and after on the Q35, shaders of 2001 SE: three lights with 107 instructions 987 and 402, three lights with 80 instructions 557 and 162, skinned 146 and 111, transformed only 51 and 38. Making the code takes 0.1 to 0.2 ms for simple shaders and 0.7 to 1.8 ms for lit ones.
  - [x] The compiler also makes 64-bit code (8.14.1.39), which ran in the interpreter before. It uses all 16 SSE registers and keeps the ten that belong to the caller. The 32-bit code is the same as before, byte for byte, apart from the fix below. Tested on the build PC:
    - 240,000 random shaders gave the same bits on 64 and 32 bits, with SSE2 to SSE4.1. In two of them the bits of a NaN depend on the order of the operands. The registers and the stack of the caller were checked after each run.
    - 63 shaders recorded in 3DMark 2001 SE and Half-Life 2 also match the interpreter (6e-8 at most). Cycles per vertex on a Zen 5: 19 to 42, on 32 bits 20 to 44, in the interpreter 500 to 3,100.
    - `umd-check` now also tests `igfxumd64.dll`. The generated code for vertex fetches gives the same bytes on both.
    - [x] It runs on the Q35 with 64-bit Windows 7 (2026-12-26).
  - [x] LOG with only `w` as destination could read an indirect source that had not been fetched, and crash (found by the random shaders, 32 bits too).
  - [x] The package for 64-bit Windows also installs the 32-bit drivers: `igfxumd32.dll`, `igfxicd32.dll` and `fri915-kmt.dll` go to SysWOW64, and the registry values that end in `Wow` name them. The structures shared with the kernel driver have the same layout on both. 64-bit Windows only loads the kernel driver with test signing turned on (`bcdedit /set testsigning on`, then a restart), because the certificate is our own. The driver and the catalogue are signed with SHA-1, since Windows 7 SP1 x64 without updates does not accept SHA-256 (it would need KB3033929). Installed that way on a fresh Windows 7 SP1 x64 without that update.
  - [x] Memory above 4 GB (8.14.1.40). 64-bit Windows also hands out pages there: on a PC with 4 GB the chipset moves some of it above the devices. The page table entry lost the upper address bits, so the chip read and wrote other memory, which could be anybody's. Full screen pictures read back black and GDI bitmaps were garbage. The G33 family and Pineview take 36 bits (address bits 35:32 in bits 7:4 of the entry). The 915 and 945 end at 4 GB; a page above that is now replaced by the empty one. `HighestAcceptableAddress` alone does not keep Windows 7 from using such pages.
  - [x] All tests in `tests/` pass on the Q35 with 64-bit Windows 7 and 8.14.1.40, as 64-bit and as 32-bit programs (Direct3D 7 and 8 exist for 32 bits only), and so does recovery from a hung chip. Two tests had to learn something: software GDI of 64-bit Windows skips pixels with alpha 0 even if they have a color (`gdi-check`), and not every mode has 60 Hz (`mode-check`).
  - [x] More on 64-bit Windows 7: `sleep-check` passes, also after unlocking the screen. dxdiag shows WDDM 1.1. Chess Titans (64 bits) and GPU Caps Viewer (32 bits) work. Half-Life 2 (32 bits) shows 72 frames per second at the canals dam, 1024x768, on a frame counter read once.
  - [x] 8.14.1.41 on 64-bit Windows 7: the suite passes as 64-bit and 32-bit programs. Half-Life 2 at the canals dam still shows 71 to 72 frames per second.
    - Half-Life 2 build 2187 does not start by itself on this PC: it takes 4,214,861,824 bytes of memory for a negative number ("Available memory less than 128MB"). That is a bug of the game. The test let `GlobalMemoryStatus` report 2 GB to it.
    - An address register that was read by its own instruction got the new value too early (`ARL ADDR[0].xy, CONST[ADDR[0].x+1]`).
    - Lobby in high detail waits for the graphics chip and gains nothing: 54.6 to 59.1 frames per second in seven runs, 58.3 to 59.7 in three with 8.14.1.25. Half-Life 2 stays level (54.4 and 54.7, before 53.4 and 54.4).
  - [x] SSE3, SSSE3 and SSE4.1 where the processor has them (8.14.1.27). SSE2 stays the minimum. `GALLIUM_OVERRIDE_CPU_CAPS=sse2`, `sse3` or `ssse3` switches the later ones off for a test.
    - SSE4.1: `roundps` for FLR, FRC, CEIL, ROUND, TRUNC, ARL, EXP and LOG, `pmulld` and the integer minimum and maximum, `pmovzx` and `pmovsx` when vertices are fetched. SSSE3: `pshufb` for colors, whose bytes are in another order. SSE3: `lddqu` for loads of 16 bytes from any address.
    - Cycles per vertex on the Q35, before and after, small test shaders: FRC and FLR 92 and 75, integers 117 and 69, skinned with two bones 122 and 119. Fetching a color takes 8.7 instead of 9.3, UBYTE4 7.5 instead of 8.4, SHORT4N 7.5 instead of 8.6. The recorded shaders of 2001 SE take 2 to 3 % less in all.
    - `lddqu` makes no difference on the Q35. It is meant for the later Pentium 4, where it has not been measured.
    - Left out because they were no faster on the Q35: `haddps` (a matrix times four vertices takes 15.8 cycles per vertex with and without), `blendvps` and `insertps`.
    - All 2^32 floats round the same with `roundps` and with the SSE2 code, but for signalling NaN, which `roundps` makes quiet. Two of 36,000 random shaders differ because of that. 36,000 without SSE4.1 give the same bits as 8.14.1.26. Fetching gives the same bits on all four levels for 661 combinations of input and output format.
    - Whole programs gain nothing that stands out from the spread between runs, because most scenes wait for the graphics chip. Half-Life 2: 53.3 and 53.8 frames per second, with 8.14.1.26 in between 53.8 and 54.8.
    - 144,000 random shaders with conditions, loops and indirect constants gave the same bits as the compiler of 8.14.1.25. The one that differed uses the sign of NaN.
    - `light-check` draws 400 random scenes with up to eight lights and compares the pixels with the software of the Direct3D 9 runtime. The largest difference is 3 of 255, the same as with 8.14.1.25.
  - Shaders with subroutines or indirect temporaries still go to the interpreter, and on branch 25.1 those with textures too.
  - The rest of 3.5 and the notes on LLVM in 4.5 describe the versions before that. Draw compiled vertex shaders with a statically linked LLVM 20.1.8. MSYS2 dropped 32-bit LLVM from its database, but repo.msys2.org still has the old packages. The driver grew from 20 to 79 MB.
  - [x] Q35, 10,000 triangle torus at 320x240, VSync off: 97 FPS with the interpreter, 537 with LLVM. `DRAW_USE_LLVM=false` selects the interpreter. All of `tests/gl-check.c` passes.
  - [x] GPU Caps Viewer at 600x600: Simple Mesh 21 to 85 FPS, Cel-Shading 57 to 95. Soft Shadows (6), Furry Cube (2 to 3) and Point Sprite Particles (15 to 53) did not get faster; pixel work limits them.
  - Tests: never leave a copy of `igfxicd32.dll` next to a test program. Windows loads it instead of the installed driver. `gl-check` prints the file it uses.
  - A display that is turned off makes presents fail with `STATUS_GRAPHICS_PRESENT_OCCLUDED` (c01e0006). This is harmless.
  - [x] Vertex textures for OpenGL, on Mesa's branch 26.3 only (see 3.7). The GPU Caps Vertex Displacement demo needs one and runs at 10 FPS (8.14.1.41).
  - [x] A new OpenGL context that made textures and then cleared the window before drawing anything could crash the program (fixed in 8.14.1.41). The driver copies textures with the 3D engine and still listed the last one when it was gone. GPU Caps Vertex Displacement stopped that way after another demo. `gl-check` has a test that crashes 8.14.1.40.
  - [x] Shaders with exactly 64 calculations drew nothing, or stopped the GPU, on RGBA textures (fixed in 8.14.1.41). Red and blue are exchanged there with one more instruction, for which there was no room. The instructions that write the color do it themselves now.
- [x] **3.6 Frame rate of OpenGL games** (8.14.1.28). Minecraft 1.2.5 on the Q35, looking straight up: 51 frames per second before, 80 now right after the world is loaded and 62 to 75 later. Intel's driver: 70 to 79, later 40 to 63.
  - [x] Two things made the processor wait for the GPU at each frame. Mesa's WGL code waited for the frame that it had just sent. It now waits for the one before.
  - [x] Windows' `opengl32.dll` also calls `glFinish` before each `SwapBuffers`, unless bit 1 (value 2) of `OpenGLFlags` is set in the registry. Intel's INF has 3 there, ours had 1. Now it is 3. Windows reads it only when the display driver starts.
  - [x] A clear before the first draw of a context crashed. `gl-check` covers it.
- [x] **3.7 Mesa 26.3 and vertex textures** (branch `26.3` of mesa-fri915, from Mesa 26.3.3). It is the default since 8.14.1.29, by decision of 2026-12-25. GitHub still offers 25.1 first, so clone with `git clone -b 26.3` or run `git checkout 26.3`; the build warns if the folder is on 25.1. Branch 25.1 stays as it was in 8.14.1.28. To build it, put it in a folder of its own (`git worktree add ..\mesa-fri915-25 25.1`) and run `build.cmd Release ..\mesa-fri915-25`.
  - [x] Speed on the Q35, Mesa 26.3 and 25.1 in turns: Half-Life 2 at the sky 225 to 227 and 227 to 228 frames per second, driving at the canals 62.0 / 62.7 and 62.3 / 62.9, 3DMark 2001 SE 7179 and 7222, Minecraft 1.2.5 at the sky about 78 and 80. Drawing takes up to 10 % more processor time at the sky.
  - [x] All tests in `tests/` pass on the Q35 with both packages, and so does `umd-check` on the build PC.
  - The branch does not carry Mesa's `AGENTS.md` and what refers to it, also `GEMINI.md` (removed 2026-12-25). When merging a newer Mesa, leave them out again. The first code on this branch has no comments, so the design is explained here.
  - Mesa removed Nine in 25.2. The branch carries our copy, adapted to the new interfaces. It also brings back the TGSI opcodes LIT, EXP, LOG and DST, which Nine needs.
  - [x] Mesa 26.3.3 has a bug in `nir_opt_group_loads.c`: it returns the texture number as a pointer, so texture 0 looks like no texture and its reads are never grouped. Shaders with 8 to 12 reads did not fit into the 4 phases of the hardware, which broke Aero's glass. Fixed on the branch.
  - [x] **A picture without red proves nothing for OpenGL.** Mesa does not draw red there if a pixel shader does not fit. It rejects the shader when the program is linked and leaves the rest to the game, on both branches. The objects are then missing or wrong. Direct3D still draws red, because Nine does not ask for the error.
    - `MESA_LOG_FILE=file` lists all of them with the reason: `rejected` for OpenGL, `drawing red` for Direct3D. Mesa ignored that variable on Windows, and shaders with loops left no line. Both are fixed on both branches. Look into that file before calling a program fine. With Mesa 26.3 it stayed empty for 3DMark 2001 SE, 3DMark03, Half-Life 2 (one place) and Minecraft 1.2.5.
    - `ps-check file` with a shader that cannot fit shows that the log works for Direct3D, and Minecraft 1.17 does so for OpenGL.
  - [x] **Vertex textures** (`i915_vs_texture.c`). Vertex shaders run on the processor, so it needs the texels. Each texture that a vertex shader reads gets a copy in memory with the same layout. It is filled before the draw and written along when the processor changes the texture. Drawing, clearing or copying into the texture makes it invalid. Shared textures are read again each time.
    - The compiled shaders call a function for each read. `prepare_fast` picks a short SSE2 path for the common case: 2D, 32 bits, linear, no levels to choose from.
    - There are 16 units with all formats, filters and wrap modes that i915g offers. Shaders have no whole numbers, so `texelFetch` gets its coordinates as floats, and integer vertex attributes are converted.
    - Direct3D does not offer them. They belong to shader model 3.0, and this hardware has 2.0.
    - [x] `gl-check` has 8 cases for them, `gl-check gl3` adds `texelFetch` and `glVertexAttribIPointer`. It needs `MESA_GL_VERSION_OVERRIDE=3.0` and `MESA_GLSL_VERSION_OVERRIDE=130`. Both pass, compiled and with the interpreter.
  - [x] **Minecraft 1.17** has its text again. It reads the light of each vertex from a texture. 22 of its programs did not link without vertex textures, those for text among them. Now 3 do not link: end portal and end gateway (22 temporaries of 16) and the blur (a loop whose length is not constant), which draws the outline of glowing creatures.
    - It asks for OpenGL 3.2, which Gen 3 does not have. The instance sets `MESA_GL_VERSION_OVERRIDE=3.2` and `MESA_GLSL_VERSION_OVERRIDE=150`. The driver itself still reports 2.1.
    - A forest at the default settings runs at 6 to 8 frames per second at 854x480 on the Q35 (2 to 5 before the short path). The processor is the limit: it transforms every vertex, and the game keeps the other cores busy.

### Milestone 4: Direct3D 9 WDDM UMD on Mesa `i915g` (Path B)
> Decision (2026-12-23): `igfxumd32.dll` uses all of Gallium Nine from Mesa 25.1, not only `nine_shader.c` and `nine_ff.c`. A thin layer translates `D3DDDI` calls to Nine objects. It shares the i915 winsys, the kernel command ABI and compiled vertex shaders with OpenGL. Mesa removed Nine in 25.2, so this copy is ours to maintain.
> Everything below was tested on the Q35 (8086:29B2) with Windows 7 SP1 x86. The driver lives in `mesa-fri915/src/gallium/targets/d3d9umd`, and `mesa_winsys/build-icd.ps1` builds it. `umd/igfxumd32` is the old stub and is no longer packaged.
- [x] **4.1 D3D9 UMD Skeleton (`D3DDDI`)**: Implement `OpenAdapter`, `GetCaps` (reporting GMA 900 D3D9 / SM 2.0 / FL 9_1 capabilities accurately), and `CreateDevice`.
  - [x] The runtime needs `DDCAPS_BLT` in `D3DCAPS9.Caps`. Without it, it creates no primary surface and fullscreen programs crash.
  - [x] Feature level 9_1 needs sRGB reading and writing for the 32-bit formats. Level 9_2 needs more than this hardware has.
- [x] **4.2 Resources, Surfaces, Locking & Present**: Map `CreateResource`, `Lock`, `Unlock`, `Blt`, `ColorFill`, and `Present` to Gallium `pipe_resource` / `pipe_transfer` + WDDM `pfnAllocateCb` / `pfnRenderCb` / `pfnPresentCb`.
  - [x] Windows lets only the creator of a shared surface lock it. Other devices lock a GPU copy instead.
  - [x] **16-bit display modes** (R5G6B5, 8.14.1.15), which old games want. Every size on offer comes with 32 and with 16 bits. The blitter fills and copies 16-bit surfaces, and the 3D engine draws anything that needs a conversion, such as a 32-bit window on a 16-bit desktop.
    - [x] `mode16-check` (24 checks) compares the pixels of GDI, Direct3D 9 windows, OpenGL, fullscreen Direct3D 9 and DirectDraw flips in 16 bits. `mode-check` now sets every mode with both depths and measures its refresh rate. PiKVM showed the right colors at 1024x768 and 1280x720.
    - [x] 3DMark 99 and 2000 no longer warn, and use their default of 16 bits (see 4.5).
    - Windows switches Aero off for a 16-bit mode. Sometimes its compositor sees the new mode first. `dwmcore.dll` takes less than 32 bits for a display that is not ready and tries again for up to 8 seconds, in which the screen stays black or white. This was seen when a program with an ordinary window set a 16-bit mode a few seconds after another fullscreen program had ended, not at 14 starts of fullscreen Direct3D and DirectDraw programs. The code for it is in Windows and not in the driver. A plain GDI window needs 5.7 seconds after a 16-bit mode until it is on the screen and 0.5 seconds after a 32-bit one, so `gl-check` finds a white window right after `mode-check`.
- [x] **4.3 Shader & Fixed-Function Translation**: Adapt Mesa 25.1's `nine_shader.c` (SM 1.x/2.0 bytecode → TGSI/NIR) and `nine_ff.c` (fixed-function pipeline) to feed `i915g` (with `draw` handling CPU vertex shading).
- [x] **4.4 Pipeline State & Drawing**: Implement `SetRenderState`, `SetSamplerState`, `SetTexture`, `SetStreamSource`, `SetVertexDecl`, `SetPixelShader`/`SetVertexShader`, constants, and `DrawPrimitive` / `DrawIndexedPrimitive`.
- [ ] **4.5 D3D9 & DWM / FL 9_1 Bring-up**:
  - [x] Pixel tests in `tests/` pass: `d3d9-check` (about 4,000 checks; rarely one pixel is off while its window still fades in), `d3d9ex-check` (2,420, with shared surfaces and fullscreen flips), `d3d8-check` (26), `d3d7-check` (35) and `d3d11-check` (392, feature level 9_1, with a fullscreen swap chain). `umd-check` tests the driver without Windows' runtime on the build PC.
  - [x] Synchronized fullscreen flips run at 60 per second at 640x480, 1024x768 and 1280x720.
  - [x] **Aero runs on Windows 7** (Q35, 1280x720): glass, taskbar thumbnails and Flip 3D at 60 frames per second. `aero-check` (51 checks) moves, resizes and stacks windows and looks at the blur.
    - [x] The mode list and the primary surface must report the same refresh fraction (74250000/1237500). `SetDisplayMode` compares it exactly, and the compositor gives up if it differs.
    - [x] The glass shaders need their texture reads grouped into the 4 phases of the hardware. i915g now retries with grouped reads before it draws red.
    - [x] i915g lost a texture coordinate when it removed a partial MOV before a texture read, and blended in memory after the last mipmap of a texture with one level. `ps-check` compares pixel shaders with an interpreter.
    - [x] OpenGL windows under Aero are copied on the GPU into the surface that Windows shares with the compositor (`DrvPresentBuffers`). Windows finds that surface by the adapter LUID, so the ICD must report the real one. `D3DKMTPresent` to a window is refused there (c01e0342). `gl-window-check [off]` tests both ways. A 900x500 window reaches about 530 frames per second.
    - [x] An OpenGL window keeps drawing while composition is switched off and on, while the screen is off, and when it is maximized or minimized. Aero also starts by itself in the normal boot entry.
    - [x] GPU Caps Viewer under Aero at 600x600: Cel-Shading 183 FPS, Soft Shadows 7.
  - Tests under Aero: new windows fade in for a moment, so wait before reading the screen. With Aero off, Windows shows layered windows such as balloons through a presented window that is in front of them.
  - [x] Games on the Q35 (8.14.1.5, 1280x720 with Aero, 2026-12-24): Chess Titans 48 frames per second (14 before), Angry Birds menu 60 (16), Bad Piggies and Tinker 60. Purble Place, Mahjong, Solitaire, Minesweeper and Hold 'Em draw correctly.
    - [x] **Row pitch.** If the pitch is a multiple of 2048 bytes, all rows of a surface share a few lines of the render cache. At 1024 pixels, fills went from 89 to 523 Mpixels/s, blending from 12 to 343 and depth from 16 to 262 once the pitch got 64 bytes more (`IgfxPitch` in `common/igfx_shared.h`). The kernel driver, `igfxumd32.dll` and the winsys must all use the same rule.
    - [x] **Never use that rule for GDI staging buffers.** `cdd.dll` wants their pitch to be exactly the row size. It refuses any other, but has freed the old buffer by then and goes on using it: bug check 0x50 in `cdd!CopyBitsNonTemporal32_32` at the next mode change. `gdi-check` now draws bitmaps up to 2560 pixels wide to test this.
    - [x] The display uses the pitch of the surface that it is given (`hAllocation` in `SetVidPnSourceAddress`), not the pitch of the mode.
    - [x] i915g copies vertices into buffers instead of into the command stream, and Draw works on larger pieces. `I915_DEBUG=inline` selects the old way.
    - [x] Vertex offsets that are not a whole number of vertices are accepted. Tinker lost over 40,000 draws in one level, so objects vanished at random.
    - [x] i915g reuses temporary registers whose value is no longer needed. A Halo 2 shader ran out of them ("i915_get_temp: out of temporaries").
    - [x] OpenGL programs with VSync wait for the real vertical blank.
  - Chess Titans sends about 290,000 triangles per frame, and the processor transforms all of them. That is what limits it now.
  - Halo 2 cannot run: it needs a floating-point render target (`R32F`), which Gen 3 does not have.
  - "Non-zero reference count" is a message of apitrace's `d3dretrace.exe`, not of the driver.
  - `FRI915_UMD_LOG=file` logs refused calls. `FRI915_UMD_STATS=1` adds frame times, and `FRI915_ICD_STATS=file` does so for OpenGL.
  - The screen is black for about a quarter of a second when Aero is switched on again.
  - [x] **Flashes in fullscreen games without VSync** (Half-Life 2, 8.14.1.6). Gen 3 changes the picture only at the next vertical blank, but the driver tells Windows that it can do so at once. The game then drew its next frame into the picture that was still visible. Such work, with all that follows it, now stays in the ring until the vertical blank interrupt starts it (`Gen3MustHold` in `kmd/hw/gen3_hw.cxx`).
    - [x] `flip-check` starts each frame red and presents it green. PiKVM showed red in 10 of 10 pictures before the fix and in none of 12 after it.
    - [x] The driver starts held work itself when the pipe stops or the ring is full, so that nothing can wait forever.
    - [x] With one back buffer that made the frame rate move in steps of the refresh rate (60, 30, 20). Since 8.14.1.7 `igfxumd32.dll` gives both surfaces a hidden twin to draw into and copies the finished frame (`hide_buffer`). The copy goes out by itself, so the kernel driver never holds back the drawing. Only for Direct3D 8 and 9, one back buffer and no VSync.
    - [x] `flip-check 0 1 3 1024 768 N` at 8, 12, 16 and 20 layers: 31, 30, 21 and 21 frames per second before, 51, 35, 27 and 22 after. Half-Life 2 at the canals dam: 29.9 before, 32.6 after; the GPU needs about 31 ms for that frame. PiKVM showed no red in 12 pictures.
    - [x] `flip-check contents` checks that a program still finds the right frame in the back and front buffers, also after a mode change. The old and the new driver pass.
  - [x] **Fullscreen games without VSync run faster than the screen** (8.14.1.16). The waiting above cost one refresh per back buffer, so nothing got past 60 frames per second with one and 120 with two. When a program keeps waiting for the screen, the kernel driver now copies its finished frames into two private surfaces and shows only those. The program's own surfaces are then free at once. One copy per refresh is enough. The frames between them are never shown.
    - The rules are in `kmd/hw/gen3_flip.hxx`, without any hardware access. `tests/flip-test.cpp` runs them against a simulated screen, GPU and Windows: 1740 runs of 1500 frames in which nothing may draw into the visible picture, no older frame may follow a newer one, and the last frame must arrive.
    - A copy of 1024x768 takes about 2.5 ms, so copying starts only when waits come close together and the GPU has nothing else to do. Programs below the refresh rate get no copies. In a narrow band, such as 90 frames per second with two back buffers, the simulation is 6 % slower than without copies.
    - When a program stops flipping, its own surface is shown again after eight refreshes, so drawing into the front buffer still shows. VSync flips never use the copies.
    - The last 20 MB of the aperture belong to the private surfaces, which leaves Windows 227 MB of 247. Memory for them is allocated for the first program that needs it and freed with its surfaces. An aperture below 256 MB has none, and there everything stays as before.
    - [x] `flip-check` (one, two back buffers) with one layer: 685 and 820 frames per second at 640x480 instead of 61 and 121, 255 and 287 at 1024x768 instead of 61 and 120. With 6, 8, 10 and 12 layers and one back buffer: 103, 84, 70 and 61. With 14 or more there are no copies and the speed is the old one. With VSync it stays at 60. Without the layers argument the test sleeps 4 ms per frame, so it shows Windows' timer (about 64) and not the speed. It prints the copies and waits per second, which `IGFX_ADAPTER_STATS` reports.
    - [x] PiKVM showed no red in 22 pictures of `flip-check` with one, two and three back buffers. A DirectDraw program that flips 750 times per second and then fills the front surface shows that color. Programs that were killed while their copies were on the screen left nothing behind. These pictures were not enough, see the next point.
    - [x] **The screen stuck on one old surface** (8.14.1.20). 3DMark 2000 showed half-drawn pictures in its bump mapping tests at 300 frames per second. The driver also wrote the pitch (DSPASTRIDE) at every flip. If that happens before the vertical blank, Gen 3 forgets the new address in DSPABASE, even if the pitch stays the same. With several flips per refresh it never took another one, and the screen stayed on whatever it had last: a private surface, or one that the program was drawing into. The register still reads back the new address. The pitch is now written only if it changes, right before the address (Gen3FlipPitch).
      - [x] Shown with a test build that marks the private surfaces and turns the pitch writes on and off while a program runs. Without them the screen changes surfaces again. The contents of the private surfaces were always right.
      - [x] `flip-check ddraw` flips about 290 times per second and gives each buffer its own color. PiKVM showed red or a stuck surface in all runs before, and 13 whole pictures out of 13 after, in 16 and 32 bits. flip-test simulates the register and fails with the old behavior.
    - [x] 3DMark 2000 rose by 8 % and 3DMark 2001 SE by 18 % (table below). Half-Life 2 at the canals dam: 62.3 frames per second instead of 59.8. There the GPU is the limit now.
    - [x] Sleep while such a program runs (see 2.8). `flip-check` now goes on after it lost the screen. It did so at 713 frames per second after Ctrl+Alt+Del. During the sleep test it still quit at that point.
    - [ ] Not tested: the 915 and 945.
    - [ ] In one of two runs of 3DMark 2001 SE, PiKVM had no signal from the start or soon after until the mode changed again. The benchmark went on normally. Sixteen mode changes in a row did not repeat it, so it is not known whether the capture or the output was the cause.
  - [x] **Frames in pairs** (Half-Life 2, 8.14.1.8): some views drew one frame in twice the normal time and the next in almost none. Programs ask whether the last frame is finished. `igfxumd32.dll` answered with one of only four marker buffers (`FENCES`), and a frame that needs several submissions had already given that marker to the next frame. There are 32 now, and a marker that was reused is never asked.
    - [x] `flip-check pace` sends a frame in 1 to 12 packets and waits for the frame before. With 3, 7 and 11 packets, frames took 0 to 53 ms at an average of 27. Now they take 26.6 to 26.9 ms in all cases.
    - The slow view itself (about 20 frames per second, looking at the seat of the boat) is as slow without a sleep before it. The driver uses about 5 ms of the 48 ms.
  - [x] **Single long frames** (Half-Life 2, 8.14.1.9). Since 8.14.1.24 there is no LLVM, and shaders are neither stored nor compiled on other threads. Before: the first draw with a vertex shader compiled it. LLVM needs 49 ms for one on average and up to 95, and code generation is 80 % of that. A shader is compiled again if a clip plane is on, as for water. The compiled code is now kept in `%LOCALAPPDATA%\Fri915`, one file per program and driver (`src/gallium/winsys/i915/wddm/shaders.c` in Mesa). OpenGL and Direct3D both use it.
    - [x] Half-Life 2, canals dam: 23 shaders at loading and 6 new ones on the first 7 seconds of the drive. With an empty store they took up to 85 ms each and the worst frame while driving was 206 ms. With a filled store all take 1.3 ms or less, and the worst frame was 51 ms. The two drives were not exactly the same.
    - [x] A file ends at the first damaged shader and grows again from there. Its driver file and processor must match. The files hold machine code, so programs with administrator rights, services and sandboxed programs neither read nor write them. A file has at most 8 MB and the folder 64 MB. `FRI915_SHADER_CACHE=0` turns the store off. `shader-check` tests this, except for services, sandboxed programs, another processor and the 8 MB limit.
    - [x] **First use of a shader** (8.14.1.17): one or two threads compile it while Draw's interpreter runs it (`draw_llvm_async.c` in Mesa). They end when nothing is left to compile. Stored code is still loaded at once, which takes at most 2.8 ms. Shaders with textures, geometry shaders and vertex numbers wait as before.
      - [x] Half-Life 2, canals dam, all shaders new: the frame that loads the level went from 1874 to 864 ms and the longest draw from 85 to 14. Longest frame while driving: 36 ms, on a drive similar to the one above.
      - [x] The interpreter must give the same bits, or passes that draw a surface twice flicker. `DRAW_LLVM_COMPARE=file` runs both and reports differences: no position and no clip decision differed on 26 million vertices of Half-Life 2 and in `gl-check` and the Direct3D 7 to 9 checks. Other values such as colors differ by 2.5e-7 at most. LRP had to be changed for that.
      - [x] `umd-check threads` deletes shaders and devices during a compilation, ends the program and unloads the driver. 432 runs passed. `DRAW_LLVM_THREAD=0` turns the threads off, and `shader-check` needs that because it deletes each shader after one draw.
      - A large mesh takes up to 14 ms with the interpreter, about 1.6 us per vertex. Lower LLVM levels are no way out: level 0 still needs 32 ms.
    - [x] **Texture stalls** (8.14.1.19): in some long frames a texture lock waited 23 to 65 ms. Every texture update sent off the drawing so far and then waited until the GPU was done with the texture, a full frame or more. New contents now go into a separate buffer, and the blitter copies them in the order of the commands (`needs_upload` in `i915_resource_texture.c`). The CPU waits only if the program locks a part of a texture without discarding, or reads.
      - [x] `texture-check time`: 256x256 updates took 31 ms before and 0.05 to 0.12 after, 1024x1024 35 ms and 0.8 to 1.8, 48 small ones in a large texture 36 ms and 0.5. The copies cost GPU time: 4 MB in each frame take about 7 ms.
      - [x] Half-Life 2, all settings high: in the second after the level loads, the longest wait was 17.6 and 18.8 ms before and 0.0 after, and the longest frame 72 ms and 55. No difference while driving, where the GPU is the limit and no texture waits.
      - [x] **Locked compressed textures had wrong rows.** Direct3D ignores the pitch of the driver for them and uses the packed one. Dynamic DXT textures now lock a packed copy (`needs_copy` in `umd.c`).
      - [x] `texture-check pixels` changes textures between draws at random (2D, cube, volume; five formats; five ways). Each draw must show the texture of its moment.
      - [ ] Replace whole textures by a new buffer instead of a copy.
  - [x] **Sky of Half-Life 2** (8.14.1.28). Looking up at the sky from the user's autosave, 1024x768, on the Q35: about 105 frames per second with 8.14.1.27, 225 now, Intel's driver 186 to 189.
    - [x] **Locks no longer wait for the thread that draws.** Windows' runtime can draw on a second thread, but had to stop it for each lock of a vertex or index buffer. The driver now offers `pfnLockAsync`, `pfnUnlockAsync` and `pfnRename`: a buffer whose contents the program throws away continues in other memory. `umd-check threads` covers it.
    - [x] **Copies that nobody sees are left out.** With one back buffer `igfxumd32.dll` draws elsewhere and copies the finished picture into the surface of Windows (see above). While the kernel driver shows its private surfaces, nobody looks at that one. `igfxumd32.dll` marks such a copy (`IGFX_EXEC_PICTURE`), and the kernel driver leaves it out and fills the private surface from the original (`GEN3_TWIN` in `kmd/hw/gen3_flip.hxx`). The surface of Windows gets its picture as soon as something needs it.
    - [x] Driving at the canals: 62.3 and 62.9 frames per second, with 8.14.1.27 53.3 and 53.8.
    - [x] A depth buffer that still holds nothing but the last clear is not cleared again.
    - [x] **Shorter pixel shaders** (`i915_fpc_optimize.c`): copies are read at their origin, 0 and 1 need no register, results nothing reads are left out, and four powers share one multiplication.
    - [x] **Shaders without fog.** If the fog of all vertices of a draw is 1, a shorter version of the pixel shader runs.
    - [x] 0 times infinity is 0 in pixel shaders, as Direct3D 9 wants it. The hardware does that by itself.
  - [x] **Low frame rate** (8.14.1.10): the GPU limited Half-Life 2, because all render targets and depth buffers were linear and Gen 3 is made for tiled ones. Both are X-tiled now on chips that need no fence for it (G33, Q33, Q35, Pineview). The 915 and 945 stay linear.
    - [x] Half-Life 2 at the canals dam, 1024x768: 32.9 frames per second before, 59.8 after, which is the limit of the screen. With only the depth buffer tiled it was 35.4. A picture taken on the PC shows the same scene as before.
    - [x] `flip-check 0 1 3 1024 768 N` at 8, 12 and 16 layers: 60, 59 and 52 frames per second, instead of 51, 35 and 27.
    - [x] Filling 1280x720 pixels takes 0.68 ms instead of 1.77, blending them 1.29 instead of 2.48. The tiled depth buffer also turns on the early depth test. It is off while clearing, which it slowed from 0.9 to 1.6 ms.
    - [x] **The pitch of a tiled surface must be a power of two.** Any other pitch hangs the 3D engine, and Windows stops with bug check 0x116. The kernel driver refuses such commands (`Tiled` in `kmd/hw/gen3_exec.hxx`), and `exec-test` covers it.
    - The CPU and the blitter cannot use tiled surfaces without a fence, so copies go through the 3D engine. Surfaces that Windows presents or shares stay linear. The kernel driver reports the feature in `IGFX_ADAPTER_INFO.Features`.
    - [x] `d3d9-check` compares uploads, copies, partial clears, depth, stencil and alpha test on tiled surfaces with an array. It found an old bug in Nine: partial depth and stencil clears always began at the corner of the viewport.
    - [ ] Tiled textures, and tiled back buffers of programs in a window. Not measured.
  - [x] **Wrong colors on fogged surfaces** (Half-Life 2, 8.14.1.6): neon green and yellow panels on the dam. Gen 3 has eight texture coordinates. Nine sent fog as a ninth, and i915g then read the first one instead. Fog now uses the separate fog register (`TGSI_SEMANTIC_FOG`), which also makes fogged vertices 12 bytes smaller.
    - [x] `ps-check` draws eight coordinates together with fog. Before the fix 3,456 of 4,096 pixels were wrong, now none.
    - [ ] Table fog (`FOGTABLEMODE`) with all eight coordinates still needs a ninth for the position and gets the first one ("Exceeded max generics").
  - [x] **Fog much too bright** (Half-Life 2, 8.14.1.19): a white block behind a bridge of the canals was a distant hill in full fog. The game sets the fog color 959ea6 with and without `SRGBWRITEENABLE`, but with it the hill was c9ced3. Direct3D 9 hardware adds the fog after the sRGB conversion, and games of the time count on it. Direct3D 10 hardware (tried on a GeForce RTX 3090) converts both together, as Nine did. Shaders now mix in sRGB space (`nine_ureg_fog`), with a square root for the curve. That is exact without fog and in full fog, and off by up to 10 of 255 between.
    - [x] `fog-check` compares both cases in the fixed function pipeline and with shaders. Half-Life 2 with all settings high: 20.1 and 20.6 frames per second with the fix, 20.2 and 20.6 without. Long shaders (over 44 instructions) get only the fog color right, not the mix, so that they still fit.
    - [x] **Stages without a texture were transparent** instead of opaque black, and really showed what was left in memory. Found by the same test.
  - [x] **Missing propellers and hull parts in 3DMark03's plane scene** (8.14.1.21): with point sprites enabled, a draw could be culled with the mode of the draw before it. `i915_bind_rasterizer_state` stored the new state before it told Draw. That flushes, and the stage for wide points then binds the state it knew before. The new state is now stored last, as in softpipe. This was always wrong in i915g.
    - [x] The scene was recorded with apitrace on the Q35 and replayed there and on a GeForce RTX 3090. Of 55 frames, one in every 45, 19 were wrong in more than 1,000 of 786,432 pixels (39,161 at most). Now at most 320 pixels differ by more than 24 of 255, single ones at edges.
    - [x] **Points at the edge of the screen vanished** as soon as their center was outside, so smoke popped in and out. That is right for OpenGL. Direct3D 9 draws the part that is inside. The clipper now lets these points pass, drops those that end before the viewport, and the scissor rectangle cuts the rest.
    - [x] `draw-check` tests both: 31 failures with 8.14.1.20, none now and none on the GeForce.
    - One frame that looks odd is meant that way: at 39.03 seconds smoke cuts off the hull of a bomber behind the cockpit. It looks the same on the GeForce.
  - [x] **All 16 samplers.** Direct3D 9 programs may use 16 textures. i915g had room for 8 and crashed with more, and the kernel driver refused the commands. The hardware has 16. `ps-check` and `exec-test` cover this.
  - [x] **3DMark** (Q35 with a Core 2 Quad Q9650, 8.14.1.14, Windows 7 SP1 x86, 2026-12-24). All six run to the end and draw correctly with their default settings. The 16-bit row of 99 is from 8.14.1.15, which added those modes. The 16-bit row of 2000 and the one of 2001 SE are from 8.14.1.16. They were 5755 and 5082 before. The last column is the repetition on the same day with 8.14.1.19 (99), 8.14.1.20 (2000 and 2001 SE) and 8.14.1.21 (03, 05 and 06). 8.14.1.25 ran on 2026-12-25, without LLVM:

    | Benchmark | Mode | Score | Game tests, frames per second | Repeated | 8.14.1.25 |
    |---|---|---|---|---|---|
    | 3DMark 99 Max | 800x600x16 | 6212 | CPU 74969 | 6215 | 6226: CPU 81574 |
    | 3DMark 99 Max | 800x600x32 | 6157 | CPU 81394 | | |
    | 3DMark 2000 | 1024x768x16 | 6239 | Helicopter 111 / 81 / 38, Adventure 106 / 100 / 85, CPU 656 | 6064, games only 6199 | 6294. 8.14.1.26: 6411 |
    | 3DMark 2000 | 1024x768x32 | 5211 | Helicopter 89 / 69 / 30, Adventure 86 / 82 / 77 | | |
    | 3DMark 2001 SE | 1024x768x32 | 5988 | Car Chase 70.1 / 36.9, Dragothic 91.5 / 58.9, Lobby 90.7 / 55.4, Nature 22.0 | 5975 | 5821: 59.9 / 31.9, 96.5 / 51.1, 94.6 / 59.7, 22.9. 8.14.1.26: 6590: 93.5 / 52.8, 98.5 / 56.6, 88.2 / 57.6, 22.4. 8.14.1.27: 6713: 90.1 / 52.5, 100.7 / 58.1, 95.8 / 59.0, 22.7. 8.14.1.28: 7222. With Mesa 26.3: 7179: 106.3 / 53.1, 107.0 / 58.3, 111.3 / 62.6, 22.8 |
    | 3DMark03 | 1024x768 | 1608 | 48.1, 10.3, 8.9, 11.8 | 1716: 59.0, 10.2, 9.4, 12.0 | 1696: 59.0, 10.1, 9.3, 11.7. 8.14.1.26: 1745: 62.8, 10.1, 9.5, 12.1. 8.14.1.27: 1763: 63.0, 10.3, 9.5, 12.3. 8.14.1.28 with Mesa 26.3: 1808 |
    | 3DMark05 | 1024x768 | 824 | 4.0, 2.4, 3.8 | 825: 4.0, 2.4, 3.8 | 823: 3.9, 2.4, 3.8. 8.14.1.26: 831: 4.0, 2.4, 3.8 |
    | 3DMark06 | 1280x720 | 239 | 0.95, 0.86 | 242: 0.97, 0.86 | 241: 0.96, 0.86. 8.14.1.26: 240 |

    - The scores of 99 and 2000 in 32 bits and 03 are from a build with the first fix below only. 99 and 03 were repeated with the final package and finished again (6075 and 1580).
    - The first run of 3DMark03 after an update is slower (1580, second game 9.5 frames per second) because it compiles and stores its vertex shaders. The next run of the first two games had the old speed again.
    - [x] The CPU tests of 3DMark05 look plain because they are: 640x480 and simpler shaders without glow. 24 recorded frames of the first game test and both CPU tests were compared with a GeForce RTX 3090. All show the same picture, 192 to 2,127 pixels differ by more than 24 of 255.
    - Very faint layers come out darker on Gen 3: its blending mostly cuts off fractions where newer cards round. In one canyon frame about 90 layers of water spray cover the whole screen and make it about 8 of 255 darker than on the GeForce.
    - [x] 3DMark 99 crashed after its second game. It cleared a depth buffer at a moment when no pixel shader was set, and i915g looked into the missing one. Clears no longer need the shader of the program.
    - [x] 3DMark05 was red all over. Its glow reads 31 texels: one group of reads needs 31 registers of 16, and single reads need 31 texture phases of 4. i915g now tries smaller groups too. The water needed 68 arithmetic instructions of 64. A comparison now takes one instruction instead of three, and the clamps that Nine adds for 1/0 are left out if a shader does not fit otherwise. All pixel shaders collected so far fit: 326 from games and Windows, 82 from 3DMark05 and 86 from 3DMark06. `ps-check` has a shader for each of these cases.
    - [x] Nine compiled every pixel shader twice, first for an alpha test that never passes and that no draw used.
    - [x] 64-bit Windows 7 with 8.14.1.41 (2026-12-27, a monitor with 1920x1080 at 50 Hz). The driver refused no stream in any of them, and the pictures look right:

      | Benchmark | Result |
      |---|---|
      | 3DMark 99 Max | 6255, CPU 80142 |
      | 3DMark 2000 | 6154: 108 / 79 / 37, 104 / 97 / 88, CPU 728. Repeated: 6357 |
      | 3DMark 2001 SE | 6986: 100.1 / 53.0, 103.1 / 57.7, 105.0 / 61.9, 22.6 |
      | 3DMark03 | 1812: 70.6, 10.1, 9.2, 12.7, CPU 926 |
      | 3DMark05 | No score, see below. Its frame counter gives 4.4, 2.4 and 3.7 for parts of the games |
      | 3DMark06 | No score. Its frame counter gives 1.2 and 0.9 for parts of the games |

      They were not installed on that Windows but started from the folders of the 32-bit one, on a PC without a sound device. None of the following is the fault of the driver:
      - 99 compares the version of `ddraw.dll` with the numbers of DirectX 6 and refuses Windows 7, and it finds its files only if it is started with its full path. 2000 takes 4 GB of memory for a negative number, like Half-Life 2.
      - 03 crashes in `fmod.dll` without a sound device. 03 to 06 want the SystemInfo service of Futuremark, or `-nosysteminfo`, which 03 does not honor.
      - The free editions of 05 and 06 show the score only online. 06 needs `d3dx9_28.dll` and `OpenAL32.dll`.
    - Not possible on Gen 3: the HDR/SM3.0 tests of 3DMark06, which it leaves out by itself.
    - Up to 8.14.1.15, many tests of 3DMark 2000 and 2001 SE stopped at 120 or 60 frames per second (see "Fullscreen games without VSync"). In 2000 the texture tests went from 120 to between 222 and 254.
    - The picture around the 3DMark splash screens is black. Their window covers the whole screen and only draws the logo, and at the same time Windows switches Aero off for them. A small program that does the same looks the same.
    - `FRI915_UMD_TRACE=shaders` with `FRI915_UMD_LOG` writes only the shaders of a program.
  - [x] All tests in `tests/` pass on the Q35 with 8.14.1.28, and so do the host tests of Mesa. `sleep-check` was last run with 8.14.1.16. `shader-check` only checks pixels in versions without a shader store. Half-Life 2 (one place on the canals map) and the first screens of Chess Titans, Angry Birds and Tinker draw correctly.
  - PiKVM can get stuck on vertical stripes, 128 pixels wide, that stay even on the BIOS screen. On 2026-12-24 it also scrambled whole pictures after changes of the mode. Two pictures of the same still desktop differed. That is the capture and not the driver: reset its stream. Once everything was pure white, also the BIOS screens, until the signal had been off for 20 seconds. A screen capture on the PC itself shows the real picture.
  - [x] Errors found by reading the code (8.14.1.22). Each was reproduced on the build PC with the old `igfxumd32.dll` and is gone with the new one.
    - Lost drawing: cube faces and mip levels with a depth buffer (the kernel refused the stream), everything after one failed vertex buffer, clears that start left of or above the target.
    - Wrong pixels: an empty scissor rectangle let everything through, a write mask kept the channel order of the previous target, points outside the screen showed up at its corner while a shader was compiled, a narrow texture was copied from the wrong level, a 16-bit texture was presented as 32 bits on the 915 and 945.
    - State blocks did not set the viewport, and the vertices of an earlier `DrawPrimitiveUP` stayed bound. A query never finished on a lost device. Shared surfaces left entries behind that made later ones slower.
    - The constant state went out with every flush. Ten changes of the render target now take 108 words instead of 216.
    - The blitter now waits for drawing on the same surface. This is a precaution.
    - [ ] On the 915 the levels of 2 and 1 pixels of compressed cube maps still share memory between the faces.
  - [ ] White textures that flash in other games: check them again with this fix.
  - [x] `igfxumd32.dll` has a version resource (since 8.14.1.32). Before, programs saw driver version 0 (`GetAdapterIdentifier`).
  - [ ] More games and programs.
  - [ ] Enable hardware-accelerated Windows 8.1 DWM (`d3d10level9` FL 9_1) and Direct2D/DirectWrite.

- [x] **4.6 MPEG-2 decoding and video processors** (8.14.1.30, DXVA 2). Verified on the Q35 on 2026-12-25.
  - What Intel's driver 8.15.10.1867 offers on the Q35, asked with `video-check list`: one decoder, `ModeMPEG2_MoComp`, which writes IMC3 surfaces. It also lists `{a74ccae2-f466-45ae-86f5-ab8be8af8483}`, a private channel of that driver and not a decoder. Decoders for IDCT, bitstreams, WMV9, VC-1 and H.264 are only there for other chips. So motion compensation is all that was missing.
  - The program reads the bitstream and transforms the coefficients, the chip does the prediction and adds the residuals. This is the MPEG-2 unit of the 3D engine (`3DMPEG` commands). Its state is derived from the MIT XvMC code for these chips (`kmd/hw/gen3_video.hxx`).
  - ABI v6: `igfxumd32.dll` sends only macroblock commands and an `IGFX_EXEC_VIDEO` record that names the surfaces. The kernel driver checks each command against the size of the picture and the residuals, and adds all other state itself. `IGFX_FEATURE_VIDEO` says that it can. The 915 does not get it, because its unit differs and nobody could test it.
  - [x] Exact: 25 kinds of pictures (I, P and B, frames and fields, all vector types, dual prime, skipped macroblocks) in four sizes up to 1920x1088 match a decoder on the CPU in every sample, with `video-check decode` through DXVA 2 and with `mpeg-hw` below Direct3D.
  - [x] A bidirectional picture of 1920x1088 takes 5.8 ms, one of 720x576 1.6 ms.
  - [x] Windows' own MPEG-2 decoder uses it. Its 1080i test clip needs 24% of one core of the Q9650 at 60 pictures per second, against 36% if the decoder is hidden, and the 480p clip 5.6% against 8.1%.
  - [x] Windows Media Player could not play MPEG-2 files at all before (8.14.1.29), because the driver had no YUV surfaces and the renderer found no common format.
  - Surfaces: NV12, YV12, IMC3, YUY2, UYVY, AYUV and AI44, each a linear buffer with all planes (`video.c`). `StretchRect` converts them to RGB. Textures exist in YUY2 and UYVY, whose colors the chip converts while it samples.
  - Video processors: progressive and bob, with scaling, color conversion (BT.601, BT.709, SMPTE 240M), brightness, contrast, hue, saturation, and up to one subtitle surface in AYUV, AI44 or A8R8G8B8. `video-check process` finds all colors within 1 of 255 (YUY2 and UYVY textures within 2). They are pixel shaders in a context of their own, so the state of the program stays as it is.
  - Direct3D keeps the buffers for macroblocks and residuals in its own memory and only announces locks. The driver copies the residuals into a buffer for the chip when it decodes.
  - [ ] Intel's driver also has processors that write YUY2. Ours has none. For its adaptive deinterlacer see 4.7.
  - [x] Sleep during a film (Q35, 38 seconds in S3, two players decoding at the same time): `video-check play` went on at 30 pictures per second, also behind the lock screen. Windows Media Player stops for the sleep and goes on from there when one presses play. All pictures were still exact afterwards. One sleep only.
  - [ ] Not tested on a 945, G33 or Pineview.
- [x] **4.7 Adaptive deinterlacing** like Intel's driver (8.14.1.32, `video.c`). Verified on the Q35 on 2026-12-25. The bob processor shows each field by itself, so parts of the picture that stand still lose half of their rows and may flicker.
  - What Intel's driver 8.15.10.1867 reports on the Q35: a private processor `{aedc1d5d-8546-440e-aab2-b69fa725af82}` for NV12, YV12, YUY2 and X8R8G8B8, with the technology "field adaptive" (0x20) and one earlier picture as reference. No code of it was copied.
  - Ours is `{bb120ffa-d36b-4a3c-8fe7-7bc5b7634420}`, first in the list before bob and progressive, for all YUV surfaces up to 768x576. It asks for one earlier picture and decides for each pixel ("pixel adaptive", 0x40).
  - A shader calculates the missing rows into a frame in AYUV at the size of the film. Where the luma and chroma of both fields equal those of the picture before, a row comes from the other field, where they differ by 20 of 255 or more it is the mean of the rows above and below, and in between it is a mix. A second pass copies the rows that are there. After that the frame is scaled and converted like any other.
  - Without the picture before, or if its size or format differs, it does the same as bob.
  - Larger pictures only get bob. A field of 1080i would take longer than it is shown. Intel's driver has a switch of its own for more than 768x576 as well.
  - [x] `video-check deinterlace` compares moving and still parts with the true picture at the time of the field, for both fields, scaled and with noise, in NV12, YV12, IMC3, YUY2, UYVY and AYUV. Of the still detail bob gets 72,972 pixels wrong, the adaptive processor none.
  - [x] Milliseconds for each field, shown at 1280x720: 720x480 takes 4.2 (YUY2) to 8.4 (YV12), 720x576 4.7 to 7.4, against 2.3 to 2.6 with bob. The planes of a surface now lie apart in the texture cache, which halved the time for IMC3.
  - [x] The renderer of Windows 7 picks it by itself for MPEG-2 films, interlaced or not, and passes two pictures for each one it shows. 576i plays at 50 pictures per second and 1080i with bob at 60, both without drops.
  - [x] So does the one of Windows 10, seen with an interlaced H.264 film decoded on the CPU: 720x576 at 50 pictures per second without drops. Windows 10 comes without a decoder for MPEG-2 films, that is an extension from the Microsoft Store and not tested yet. `mpeg-hw` tests our decoder there without it.
  - [ ] Not compared with the picture of Intel's driver.

- [x] **4.8 Comparison with Intel's driver** 8.15.10.1867 (2026-12-25), from its symbols and tables, for the Q35. Only what it does for this family counts. It contains much more for the GMA 4500 and newer.
  - Direct3D 9, level with it: shader model 2.0 with vertex shaders on the CPU, one render target, no multisampling, no floating-point or depth textures and no occlusion or timestamp queries. Intel's driver only offers those from the X3000 on.
  - [x] It had the bump map formats X8L8V8U8 and A2W10V10U10, now ours has them too. `d3d9-check` tests both, and bump mapping with luminance.
  - [x] It reports its version to programs. `igfxumd32.dll` now does so too. `common/igfx_version.h` holds the number.
  - [x] The rest of Direct3D 9, all rare (8.14.1.34): the formats L6V5U5 and A4L4, the 4x4 texture filters (pyramidal and Gaussian, `d3d9-check` compares them with calculated values), and color keys for textures of Direct3D 7 and older (`COLORKEYENABLE` and `COLORKEYBLENDENABLE`, checked by `d3d7-check` in five formats). A4L4 uses the palette of the chip and the filters its two tables of coefficients. The stream validator lets these three packets through. The hardware has four color keys for all textures, a fifth one at the same time is ignored.
  - Video, level with it: MPEG-2 motion compensation, bob and adaptive deinterlacing, color controls. The noise and detail filters, inverse telecine, DXVA-HD and the decoders for VC-1 and H.264 are there for other chips. The feature table of the Q35 (`InitBlkGBQ35SkuTable`) leaves them out.
  - [x] The video processors also write YUY2 (8.14.1.34), from every format they read, scaled and deinterlaced as well. The 3D pipeline draws luma and chroma into a surface of full size and packs two pixels into one. `video-check process` tests all formats, including the conversion between BT.601 and BT.709.
  - [x] The hardware overlay (8.14.1.34, `hw/gen3_overlay.cxx`): the display scales a film and converts its colors by itself. YUY2, UYVY, YV12, IMC3 and RGB, with a color key, single fields, brightness, contrast, saturation and hue.
    - Direct3D 9Ex has it through overlay swap chains on Windows 7 and newer. DirectDraw has it only while Aero is off, so Windows 7 only. Both limits are those of Windows, it does not ask the driver.
    - `overlay-check` shows a test picture. A copy of the screen has the color key instead of it, so look at the monitor. Colors and edges were compared in the video signal, at 0.75, 1, 1.25 and 1.5 times the size: they are in the right place to the pixel.
    - `overlay-test` calculates 400,000 windows on the build PC and checks that the display never reads outside of the surface.
    - Works while the window moves and leaves the screen, in 16-bit modes, after changes of the mode, when the program is killed and after a reset of the GPU.
    - After a change of the mode Windows itself refuses a new overlay for about four seconds, until Aero is back.
    - The chip only has the colors of BT.601 and cannot stretch RGB from 16 to 235, so Direct3D gets no RGB overlay. The hue turns by 90 degrees at most, as with Intel's driver.
    - [ ] The 915 and 945 read the settings from a physical address. Not tested.
  - Left out: content protection (OPM and HDCP). Only protected films need it, and HDCP takes keys under license.
  - OpenGL, ahead of it: 2.1 with 182 extensions.
  - [x] The six old names of the 74 in `ig4icd32.dll` that ours lacked (8.14.1.34), checked by `gl-check`:
    - `GL_EXT_paletted_texture`: the chip has only one palette for all textures, so the indices stay in system memory and the texture gets the colors that belong to them. A new palette fills it again. Indices have 1 to 16 bits.
    - `GL_EXT_cull_vertex`: the vertex program writes a cull distance, and primitives go when all their vertices face away. Like all vertex work this runs on the CPU.
    - `WGL_ARB_buffer_region` saves and restores parts of the color, depth and stencil buffers. The depth buffer belongs to the context, so without a current context only the colors are copied. Regions of the front buffer are not tested.
    - `GL_3DL_array_objects` gives GLSL 1.10 the arrays of 1.20. `GL_EXT_clip_volume_hint` and `GL_WIN_swap_hint` are only hints, and nothing follows from them.
  - [x] It resets a hung GPU through the register at 0xC0 in PCI configuration space, brings the display and the ring back, and Windows goes on. Since 8.14.1.33 ours does so too (see 5.3).
  - [x] Rotation by 90, 180 and 270 degrees (8.14.1.35). The display itself cannot turn anything, so whoever draws into the primary turns the picture: Present in the kernel driver, the compositor, or `igfxumd32.dll` for fullscreen programs, which draw into an upright copy.
    - Windows gives the pointer in upright coordinates. The driver turns its place and its image.
    - Windows also copies the turned screen back into an upright surface with the same `Rotate` flag. Then the source has to be turned. Our OpenGL driver starts its own copies and has to set that flag itself.
    - `rotate-check` turns the screen and shows a picture with GDI, Direct3D 9, DirectDraw or in a window. Verified by looking at all three angles. `gl-window-check`, `aero-check`, `flip-check`, `mode16-check` and `d3d9ex-check` pass at 180 degrees, with `d3d9ex-check` and `gl-window-check` also with Aero off.
    - Games only see upright modes when Windows has stored the orientation, as the control panel does.
  - [x] Scaling to a fixed timing (8.14.1.36), for screens that show only one mode well, such as a TV without an EDID. `tools/fixed-mode.cmd 1360 768` as administrator and a restart turn it on, `fixed-mode off` turns it off. It writes the DWORDs `FixedWidth` and `FixedHeight` into the software key of the driver.
    - The size must be one from the list of standard modes or the best one of the EDID, and the chip needs 256 MB of graphics aperture. Windows offers every mode that fits into it.
    - Desktop chips have no panel fitter for VGA and SDVO outputs, so the 3D pipeline scales each finished picture with a linear filter into one of two private surfaces, and the display flips between them. The shape stays, with black bars. The mouse pointer is not scaled, only its place, and the overlay scales by itself.
    - Verified on the Q35 with 1280x720 and 1360x768: rotation at the same time, the overlay, a GPU reset and sleep (Windows 10), 16-bit modes and DirectDraw programs that write to the front buffer (Windows 7). VSync keeps the full frame rate. Drawing without VSync loses speed, up to about half in the fastest cases.
    - `rotate-check` shows its picture in any mode, for example `rotate-check 0 d3d9 10 800x600`.
  - [x] Hotplug (8.14.1.37, `core/monitor.cxx`): a monitor that is plugged in or exchanged while Windows runs gets its own modes, and the picture moves between VGA and DVI if only the other output has a monitor with an EDID.
    - The 945 and later report it by interrupt, if the DVI encoder can do so as well. The 915 has no such interrupt. There, and with other encoders, a thread asks every 10 seconds whether an EDID answers, which takes 2 ms.
    - Windows always sees a connected monitor, because a screen without an EDID cannot be told from none. Only a different EDID counts as a new monitor. Laptops with a panel stay with what they started with.
    - Tested on the Q35 (Windows 7) with a test build that pretended a changed EDID, once with other modes, with the interrupt set up and with the polling. The driver also looks after sleep.
    - [x] The DVI cable of the Q35 was pulled and plugged in again (Windows 10, 2026-12-26). The picture came back at 1280x720 and Windows was not told of a new monitor, as intended for the same EDID. The PC had slept that night, so the cable may have moved during the sleep. No kernel log was running.
    - [x] Pulled and plugged in again twice more with the kernel log (Windows 7, 2026-12-26): the interrupt comes for both, and the EDID is read again. The first time the encoder already reported the monitor while its EDID could not be read, and the driver gave up. Since 8.14.1.38 it asks again every 2 seconds, up to 10 times. A test build whose first three reads failed then found the monitor and reported it as new.
    - [ ] Not tested: a different monitor on a real cable, and the change between VGA and DVI.
  - [ ] EDID extension blocks. Only the first 128 bytes are read. An Elgato 4K X capture card lists nothing above 1280x720 there, so the Q35 gets 1024x768 and 1280x720 but not 1920x1080, which the card takes.
  - [x] The refresh interrupt stops on a still screen (8.14.1.37, `VSyncPowerSaveAware`). An idle desktop on the Q35 has 60 interrupts per second less.
  - [x] Two monitors, extended or with the same picture (8.14.1.43): VGA and the DVI output of an SDVO encoder. Every pipe has its own mode, flip queue, pointer, palette and rotation. Laptops with a panel and the single output modes for difficult TVs stay with one picture.
    - Verified on the Q35 with 64-bit Windows 7 on 2026-12-27, DVI at 1920x1080 and 50 Hz, VGA at 60 Hz on a capture card without an EDID, whose load the chip senses. Both pictures were looked at. `multi-check` changes the arrangement and every mode of either monitor and measures all refresh rates. The other monitor always kept its rate.
    - Also checked with both on: a cold start, sleep, monitors switched off, a GPU hang, either one as the main one, and the 64-bit suite and most of the 32-bit one. With VGA as the main one the overlay, pointer, gamma, rotation and flip tests ran on the second pipe.
    - Clones share one pipe and so one timing. Windows only offers a size whose timing is in the mode list of both monitors, so the driver reports the shared ones for both.
    - 1920x1200 on VGA stays black on that capture card, with the reduced blanking of the driver and with normal blanking, while 1600x1200 and 1920x1080 are fine. The refresh rate is right. Not tried on a monitor.
    - A DC of the whole screen no longer opens the GPU when there are two monitors, which broke OpenGL. The bridge now takes the main monitor and follows the window to the other one for VSync.
    - With Aero on, a fullscreen Direct3D 9 program that changes the mode loses its device once, a few frames after the start, and goes on after Reset. Windows takes its surfaces away (C01E0106) when the compositor starts again for the other monitor. Without Aero it does not happen, also not with two fullscreen programs. `flip-check contents` and `d3d9ex-check` do not reset and so fail with two monitors.
    - Windows 7 lets only one thread of a program wait for a vertical blank, so a program that draws on both monitors follows the slower one. Two programs do not disturb each other.
    - There is one pair of private surfaces and one overlay, for either monitor. Two programs that both flip faster than their screens then hold each other up, about 100 frames per second each.
    - [ ] Not tested: pulling and plugging in one of two cables, a PC with an encoder but nothing on VGA, 32-bit Windows, Windows 10, and a 945G or 915G. The 915 cannot sense VGA, so there a second monitor needs an EDID.
  - [ ] TV output of the 915GM and 945GM. No such PC for testing.
  - [ ] Memory self-refresh while the display is on. Only the 945, the 915GM and Pineview have it, the Q35 does not. The levels must fit the mode or the picture flickers, so it stays off until such a PC can be tested.
  - [ ] Laptops: frame buffer compression, lower refresh rates, dimming by content (DPST) and the lid. For the brightness see 5.1.
  - [ ] No control panel, tray icon or hot keys. Windows' own settings cover the modes and the orientation.
### Milestone 5: Broadening Hardware & Polish
- [ ] **5.1 All Gen 3 chips and laptop panels** (8.14.1.22): written after Linux 2.6.39 and checked on the build PC. Only the G31 has run it so far.
  - [x] G31 (29C2) with a Core 2 Duo, 1680x1050: the desktop, Aero, games and waking up work. `d3d9-check`, `d3d9ex-check ex`, `d3d7-check`, `draw-check`, `fog-check`, `ps-check`, `texture-check pixels`, `gdi-check`, `aero-check`, `mode16-check`, `gl-check` and `gl-window-check` passed on 2026-12-25 with the Mesa of 8.14.1.24.
  - [x] The INF installs on the 945G, 945GM and 945GME, and i915g accepts the E7221.
  - [x] Pineview gets the right pixel clock. It has another PLL, and none of the usual modes was right before. `timing-test` checks the clocks of all chips.
  - [x] Laptop panels on pipe B (`hw/gen3_panel.cxx`): settings of the BIOS if it has lit the panel, else its EDID. Smaller modes are scaled up. `timing-test` checks this for six panels.
  - [x] Display FIFO for each mode, pixels in pairs above 90 % of the core clock, and fences that arrive in deep processor sleep.
  - [ ] Test on a 915GM, 945G, 945GM and Pineview.
  - [ ] The lid, a second monitor while the panel is on, and boards that claim a panel but have none.
  - [ ] Brightness control and brightness keys (8.14.1.42). With `_BCL` and `_BCM` in the firmware the driver uses those, else the PWM register of the chip. **Not run on a laptop yet since the fix below**, only checked against the ACPI tables of a Toshiba NB255 (BIOS 1.90) and the code of `dxgkrnl.sys`, `acpi.sys` and `monitor.sys` of Windows 11.
    - The NB255 sets the brightness in its embedded controller (`BRTS`, 0 to 7). The first version of this used the PWM register there, without success, because `_BCL` was not found (status C0000034). Three things were wrong:
    - `AcpiUid` must be exactly the `_ADR` of the panel. `_DOD` says 0x10400 and `_ADR` 0x400, as `_DOD` has attributes above bit 15. With the wrong one Windows does not connect the monitor to its ACPI device: no methods, and the keys (`Notify` 0x86 and 0x87) get lost as well.
    - Methods of a child only get their argument with the signature `DXGK_ACPI_PASS_ARGS_TO_CHILDREN`, else dxgkrnl passes on something else.
    - `_BCM` and `_DOS` return nothing. With an output buffer dxgkrnl then reports C014000F although the method ran, so there must be none.
    - The levels end at 70 there and Windows expects 100, so they are scaled (`core/acpi_brightness.hxx`, checked by `brightness-test` on the build PC).
    - `_DOS` tells the firmware to leave the outputs and the brightness alone. The NB255 otherwise switches the output by itself on the display key.
    - In the debug output of an NB255 look for `ACPI panel: _DOD=0x00010400, _ADR=0x00000400`, `ACPI _BCL: 8 levels, 0 to 70`, `QueryInterface(BRIGHTNESS) OK (ACPI` and `ACPI _BCM(... ) -> 0x00000000`.
- [ ] **5.2 Additional Outputs & Real EDID**: Implement I2C/GMBUS EDID reading and SDVO/DVI digital output support.
  - [x] Q35 DVI through its SDVO encoder, with the mode taken from the monitor EDID (1280x720 at 60 Hz).
  - [x] VGA through a DVI-I socket (8.14.1.12). Since DVI support the SX280 showed a black screen on its VGA TV. Its log explains it: the SDVO encoder reported a monitor (`attached=1`), nothing answered with an EDID, and the driver chose DVI and turned the DAC off. The encoder also senses a monitor on the analog pins of a DVI-I socket, so its word is no proof of DVI. The port registers are none either, they may hold what this driver wrote earlier. Now only a monitor with a digital EDID gets DVI, everything else gets VGA.
    - [x] Disabling the adapter did not bring the picture back, because the video BIOS that Windows then uses does not touch ADPA (seen on the Q35). With VGA chosen the DAC stays on while the adapter is disabled.
    - [x] Q35 with DVI: 1280x720 from the EDID as before, also after disabling and enabling the adapter. Q35 with a test build that finds no EDID, the state in the SX280 log: DAC on at 1024x768 with a steady 60 Hz. No VGA monitor was connected.
    - [x] Confirmed on the SX280 with its VGA TV. For other displays that stay dark, the lines `Display before`, `attached=`, `EDID for` and `Using` in the debug output tell why.
    - A DVI monitor whose EDID cannot be read now gets no picture.
  - [x] Full mode list without an EDID (8.14.1.13). The TV of the SX280 shifts the picture left at 1024x768 and is only right at 1360x768, which had been dropped together with the old default. `mode-check` sets every mode on offer and measures its refresh rate.
    - [x] Q35 with a test build that finds no EDID: all 16 modes run at 59.8 to 60.3 Hz without display FIFO underruns on an idle desktop. A stored 1360x768 is still set after a restart. No VGA monitor was connected.
    - [x] 1360x768 works on the SX280 with this version (2026-12-24).
    - Fullscreen programs at another size still arrive shifted on that TV. That would take scaling to one fixed mode in the driver. Linux uses the panel fitter only for laptop panels, so the 3D engine would probably have to do it.
  - [x] The SDVO pixel multiplier only latches while the DPLL runs, so the DPLL is written twice. Before that, the BIOS value of 4x stayed and modes that need 2x ran at 30 Hz.
  - [x] The second PCI function of the graphics (8086:29B3 on the Q35) no longer appears as another display adapter. `kmd/igfxfn1.inf` tells Windows that it needs no driver and puts it under System devices. Before, Windows put its own WDDM 1.0 driver on it. Install both INF files of the package. Tested on the Q35 without a restart, the other chips are not tested.
- [ ] **5.3 Stability & Power Management**: Zero checked-build asserts. Sleep and resume are done, see 2.8, and hotplug, see 4.8.
  - [x] The stream validator refuses the bits that double the distance between rows (8.14.1.22). With them a program could draw beyond its surface. `exec-test` covers it.
  - [x] **The validator refuses streams that stop the 3D engine** (8.14.1.41, `GEN3_EXEC_VALIDATOR` in `hw/gen3_exec.hxx`). Any program can send its own streams, past Direct3D and OpenGL. Measured on the Q35, these stopped it:
    - A vertex size (S1) that is not exactly the size of the format in S2 and S4, too short or too long. An unknown kind of texture coordinate, or no position.
    - Incomplete shapes, such as a triangle list with four vertices, whether the vertices come from an index list, in sequence or inside the stream.
    - More than 64 calculations or 32 texture reads in a pixel shader, unknown instructions and reserved bits. A bad shader can stop the engine even if nothing is drawn with it.
    - Texture surface types that do not exist.
    - A sampler whose texture the stream has not set is refused as well. It would read what another program has left there.
    - A refused stream is lost as a whole, so the drivers above must never make one. All streams of the host tests and all test programs pass.
    - `hang-check probe` tries 73 cases one by one. `hang-check bits` changes every single bit of a good stream and then several words at random: 1.96 million streams in four runs of a minute, 0 hangs. That is a search, not a proof, and the 915 and 945 have not been tried.
    - Correct work that takes longer than two seconds still makes Windows reset the GPU, as with every driver.  - [x] When the GPU stops, the driver records its registers, the ring and the last batch (`CollectDbgInfo`). In a crash dump: `dd igfxkmd!g_GpuState`.
  - [x] **A hung GPU is reset, and Windows goes on** (8.14.1.33, `Gen3Reset` in `hw/gen3_power.cxx`). Before, every hang ended in bug check 0x116. Verified on the Q35 with Windows 7 and Windows 10 on 2026-12-25.
    - Windows waits two seconds. The reset then takes about 0.2 seconds and works like a short sleep: the driver stops the ring, turns the display off, saves what the BIOS had set up, resets the chip (bit 0 at 0xC0 of the PCI configuration space, which the G33 class clears by itself when done) and restores everything. The mode is set again in `Gen3Restart`. The picture and the pointer return by themselves.
    - `tests/hang-check.c`: `slow` sends work that takes minutes, and `gl` does so from OpenGL. Up to 8.14.1.40 there were also streams that really stopped the 3D engine; the kernel driver refuses them now. Raw streams, Direct3D 9 and OpenGL must draw again. Several hangs in a row, the monitor switched off and a sleep afterwards work as well. Leave 12 seconds between two hangs: Windows stops the PC at the sixth one within a minute.
    - Direct3D programs get a lost device, as with every driver. Chess Titans went on by itself.
    - OpenGL has no such message, so the bridge (`kmt.c`) opens a new device and gives every buffer new memory. One frame is lost. Textures and render targets are empty until the program fills them again. The program whose work hung the GPU loses that work, and gets a new device only once in 20 seconds.
    - Windows shows "Display driver Fri915 (OpenIntelWDDM) stopped responding and has recovered". The name is the product name in `igfxkmd.rc`.
    - [ ] The 915 and 945 want bit 0 set and cleared by the driver, with bit 1 as the answer. This is written but has not run on such a chip.
- [x] **5.4 Windows 10** (22H2 x86, 19045.7940, on the Q35), tested on 2026-12-25.
  - [x] Settings > System > About said "No GPU installed". It skips every adapter without dedicated memory in DXGI, and the driver only described the aperture, which counts as shared. Since 8.14.1.31 a second segment describes the memory that the BIOS keeps for graphics (`Gen3StolenBytes`, 8 MB on the Q35), much as Intel's driver does. The page now shows the name and "8 MB". No allocation goes there. `wddm-check` fails without dedicated memory.
  - [x] All tests of the suite pass, before and after a restart, and so do `video-check` and `mpeg-hw`. The Start menu, Settings and Edge draw correctly. Edge 159 does everything in software, because the chip only reaches feature level 9_1.
  - [x] The driver can be replaced, disabled and enabled without a restart.
  - [x] Second PCI function (8086:29B3): Microsoft's WDDM 1.0 driver was installed on it, and it was listed as another display adapter. `igfxfn1.inf` replaces that driver, but Windows 10 only asks for it in a session on the desktop and shows its warning about the publisher once for each INF file. `devcon` over SSH fails.
  - [x] 8.14.1.33: the whole suite, all `video-check` modes, `mpeg-hw` and `hang-check` pass.
  - Windows 10 does not install a package again if its INF file has not changed, version number included. It keeps the files that it already has and reports success. For a new build with the same number, remove the old package first (`pnputil /delete-driver oemN.inf /force`).
  - [x] Sleep: the bitmap and the Direct3D and OpenGL contents survive, and the decoder is still exact. The unlocked desktop was not compared.
  - [x] Windows 7 with 8.14.1.33: the suite, the video tests and one sleep pass.
  - [x] 8.14.1.37 on both, installed from the package: the whole suite, all `video-check` modes, `mpeg-hw`, `hang-check` and one sleep each pass. After the sleep the lock screen covered the test window, so its picture on the unlocked desktop was not compared. The hang also came back with the overlay on the screen (Windows 10). Rotation works on Windows 10 too.
  - [x] 8.14.1.38 on both, installed from the package: the whole suite passes. On Windows 7 the full run was with the same code before the last build, which then got the window, mode and OpenGL tests.
  - Five tests expected Windows 7: glass is no longer blurred, the compositor cannot be turned off, 16-bit modes only exist for programs, the lock screen is a window on the same desktop, and the pointer may report its old position for a moment after a mode switch.

---

## Current Status
- **Milestone 2 complete** on the SX280 Windows 7 desktop, including hardware 2D and raw 3D execution.
- **OpenGL, Direct3D 7, 8, 9 and 11 (level 9_1) and Aero work** on the Q35 with Windows 7 SP1 x86 and x64, and Windows reports the driver as **WDDM 1.1** (since 2026-12-24, see 2.6). They also work on a G31 with 8.14.1.24 (5.1). On the SX280 only the display of 8.14.1.13 has been confirmed, 3D has not been tested there since Milestone 3.3c.
- **Next action** is the brightness of the NB255 with 8.14.1.42 or later and other chips (5.1), the cables of two monitors and a different monitor (4.8), then more games and programs (4.5).
- Still open on the SX280: `bench.cmd` from the 3.3c performance package. It compares full, render-only, render without CPU guard scans and presentation-only timings.
