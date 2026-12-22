# Open-Source WDDM 1.1 Driver for Intel Gen 3 (GMA 900 / GMA 3150)

## Project Overview & Goals
Build an open-source **WDDM 1.1** (falling back to WDDM 1.0 if required) graphics driver for Intel Gen 3 hardware, bringing modern WDDM modesetting and hardware-accelerated OpenGL + Direct3D 9 (and D3D11 Feature Level 9_1 / DWM) to hardware that never received an official WDDM driver.

### Target Environment
- **Primary Test Hardware**: Dell OptiPlex SX280 â€” **Intel GMA 900** (915G / 915GV, Gen 3.0)
- **Secondary Test Hardware**: **Intel GMA 3150** (Pineview, Gen 3.5)
- **Target OS**: **Windows 7 SP1 x86** (DWM-optional for clean Full WDDM 1.1 / `PRB0` / OpenGL bring-up) + **Windows 8.1 x86 Checked/Debug Build** (strict `dxgkrnl` assertions & DWM/FL 9_1 verification)
- **Primary Display Setup**: **DVI-I in analog VGA (CRT) mode** connected to a TV with **no EDID** (must cleanly handle missing EDID and expose fallback VESA/standard modes)
- **Build Toolchain**: Visual Studio 2019 + Windows 10 2004 WDK (19041), targeting Windows 7 (`Windows7` / `NTDDI_WIN7`, x86 â€” runs on both Windows 7 and Windows 8.1)
- **License**: **MS-PL** (matching the Microsoft `KMDOD` sample; compatible with Mesa's MIT license)

### Workspace Layout & Reference Rules
| Directory | Purpose | Licensing / Usage Notes |
| :--- | :--- | :--- |
| `src/` | Our driver source tree (KMD, UMDs, test tools) | MS-PL (+ MIT where linking/incorporating Mesa) |
| `Windows-driver-samples/video/KMDOD/` | Milestone 1 starting scaffold | MS-PL |
| `2.6.39/` | Linux 2.6.39 `i915/` + `intel-gtt.c` | **Reference only** (most of `i915` is MIT, but `intel-gtt.c` is `GPL and additional rights` â€” do not copy-paste GPL code into MS-PL files) |
| `mesa/` | Mesa 25.1 (`i915g`, `wgl`, `nine`) | MIT; pinned at 25.1 to retain `nine_shader.c` / `nine_ff.c` alongside `i915g` |
| `proprietary_drv/` | 32-bit Pineview WDDM 1.0 reference | Last-resort behavioral/register verification only |

---

## Architecture Summary (Path A â†’ Path B)
1. **Kernel-Mode Driver (KMD)**: Starts as a `KMDOD` display-only driver for modesetting, then upgrades to a **Full WDDM 1.1 KMD** (`DxgkInitialize`) managing the 915G GTT aperture (PCI BAR 3), VidMm paging buffers, Gen 3 Render Ringbuffer (`PRB0`), and fence IRQs.
2. **OpenGL (Path A â€” First 3D Bring-up)**: Custom WDDM `i915_winsys` (`D3DKMT*`) wired into Mesa 25.1 `i915g` + WGL (`libgl-gdi` / OpenGL ICD). Fastest path to a real hardware-rendered triangle and OpenGL 2.1 apps without fighting DWM.
3. **Direct3D 9 WDDM UMD (Path B â€” Full Windows Acceleration)**: Custom WDDM D3D9 UMD (`D3DDDI`) stacked directly on Gallium3D (`i915g`), reusing the WDDM winsys and adapting Mesa 25.1's `nine_shader.c` / `nine_ff.c` for SM 1.xâ€“2.0 bytecode translation and fixed-function shaders. On Windows 8.1, this automatically unlocks **D3D9 apps, DWM hardware composition, Direct2D, and D3D11 Feature Level 9_1** (`d3d10level9`).

---

## Implementation Milestones & Checklist

### Milestone 1: KMDOD Baseline & GMA 900 Modesetting (Analog VGA, No EDID)
- [x] **1.1 Project Scaffold**: Copy `Windows-driver-samples/video/KMDOD` into `src/kmd/` (`core/` + agnostic `hw/` + `gen3_*`), configure VS2019 + WDK 2004 targeting Windows 8.1 x86 (`WindowsV6.3`), and verify clean signed build (`igfxkmd.sys` + `igfxkmd.cat`).
- [x] **1.2 INF & Install Verification**: Verified on SX280 Windows 8.1 x86 Checked build â€” installs cleanly with zero error codes ("working properly") and WDDM 1.2 `DXGK_DRIVERCAPS` (`536` bytes) match.
- [x] **1.3 PCI BAR Mapping & Hardware Probe**: Verified on SX280 (`addresses.txt`): BAR 0 MMIO `0xDFF00000` (512 KB), BAR 2 GMADR `0xC0000000` (256 MB), BAR 3 GTT `0xDFEC0000` (256 KB), Pipe A + ADPA active.
- [x] **1.4 Analog VGA (CRT) Output & EDID-less Fallback**:
  - Reports CRT (`D3DKMDT_VOT_HD15`) in `QueryChildRelations` and handles missing EDID cleanly.
  - Exposes VESA/CEA 60 Hz fallback modes (`640Ã—480`, `800Ã—600`, `1024Ã—768`, `1280Ã—720`, `1360Ã—768` Preferred) in `bdd_dmm.cxx` + `intel_hw.cxx` with KMDOD-compliant `D3DKMDT_FREQUENCY_NOTSPECIFIED`.
- [x] **1.5 Native Modesetting (Pipe A, DPLL, ADPA, Plane A, GTT FB)**:
  - Allocates an 8 MB write-combined framebuffer mapped into 915G BAR 3 GTT at `Aperture+0x00800000` (above BIOS stolen memory).
  - Implemented 915G DPLL solver (`Gen3FindBestPll`), Pipe A timings, `ADPA` polarities, and Plane A programming in `hw/gen3_hw.cxx`, wired into `CommitVidPn`.
  - **Verified on SX280 + EDID-less Sansui TV**: Windows 8.1 renders cleanly at native **`1360Ã—768 @ 60 Hz`**!

### Milestone 2: Upgrade to Full WDDM 1.1 KMD & Raw Hardware Smoke Test
- [x] **2.1 Full WDDM Entry Point**: Converted from `DxgkInitializeDisplayOnlyDriver` to `DxgkInitialize` (`DRIVER_INITIALIZATION_DATA`, WDDM 1.1 / `DXGKDDI_INTERFACE_VERSION_WIN7`), preserving the proven VidPN/modesetting stack.
- [x] **2.2 GTT & VidMm Aperture Segment**:
  - Exposed BAR 3 GTT (`Aperture+8 MB` .. `256 MB` = 248 MB, with 4 KB zeroed scratch page for unmapped PTEs) as Segment 1 (`Aperture` + `CpuVisible`) in `QueryAdapterInfo(QUERYSEGMENT)`.
  - Implemented `GetStandardAllocationDriverData`, `CreateAllocation`, `DestroyAllocation`, `DescribeAllocation`, `OpenAllocation`, `CloseAllocation`, `BuildPagingBuffer` (`MAP_APERTURE_SEGMENT` / `UNMAP_APERTURE_SEGMENT`), `SetVidPnSourceAddress`, `GetScanLine`, and DIRQL-synchronized fence completion in `core/wddm_render.cxx`.
- [x] **2.3 Render Ringbuffer (`PRB0`) & Fence Interrupts**:
  - [x] **2.3a Ringbuffer & GPU IRQs**: **Verified on SX280 first try!** `PRB0` (`GTT=0x00800000`, `CTL=0x0000F001`), `HWS_PGA`, and `MI_USER_INTERRUPT` (`IER=0x00000002`) live on every desktop frame (`HEAD == TAIL` stepping `0x18`..`0x78`, `CompletedFence = 1..5`).
  - [x] **2.3b Hardware 2D Blitter** â€” SX280 Windows 7 SP1 verified hardware Present copies at 1360Ã—768. VidMm exposes 247 MiB starting at +9 MiB. Eight PRB0 copies logged, with matching HEAD and TAIL at all five logged fence completions. Window corruption resolved. Slight tearing remains without DWM.
    - [ ] Follow-up coverage in the [blitter plan](BLITTER.md) includes DMA and surfaces above 32 MiB, timeout recovery and Windows 8.1 checked testing.
- [x] **2.4 Minimal Stub D3D9 UMD**: Built `src/umd/igfxumd32/` (`igfxumd32.dll`, packaged & signed with `igfxkmd.inf` at `FeatureScore=F6`). **Verified on SX280 Windows 7 SP1**: Full WDDM 1.1 live desktop running cleanly with BAR 3 GTT VidMm paging, VidSch DMA/Patch/SubmitCommand, and native Gen 3 display scanout!
- [x] **2.5 Hardware Smoke Test (Pre-Mesa)** â€” both passed on the first run at the SX280 console, Windows 7 SP1 x86, GMA 900 (8086:2582), commit `6a079f3`.
  - [x] Build the Debug-only escape and [Win32 smoke tool](src/tests/SMOKE.md) with two fixed batches and private HWS completion.
  - [x] XY_COLOR_BLT filled all 4,096 pixels with `0xFF2864C8` (token 2).
  - [x] Inline RGB triangle with pass-through pixel shader covered exactly 1,352 pixels (token 1). Fixed GTT targets and a private HWS slot leave VidMm relocations and scheduled 3D fences for later testing.

### Milestone 3: OpenGL 2.1 via Mesa 25.1 `i915g` (Path A)
- [x] **3.1 Build Mesa 25.1 for Windows x86** â€” build `i915g` with `libgl-gdi` (WGL).
  - [x] [Software baseline](src/tests/SOFTPIPE.md) built with MSYS2 MinGW32 GCC 15.2, Mesa 25.1.9 softpipe and LLVM disabled. Host WGL test passed with OpenGL 3.3 compatibility and correct pixel readback.
  - [x] Windows 7 SP1 x86 on the SX280 loaded the local DLL. Mesa 25.1.9 softpipe reported OpenGL 3.3 compatibility, center RGB (130, 65, 60), corner (0, 0, 255) and GL error 0.
  - [x] Build i915g for MinGW32 with softpipe configured. The 32-bit mock winsys test linked and initialized a 915G screen. LLVM remains disabled.
  - [x] Linked i915g into the x86 WGL build. Host capture reports i915 (chipset 915G), OpenGL 2.1 Mesa 25.1.9. Hardware verification passed in 3.2e.
- [x] **3.2 WDDM `i915_winsys` Backend** â€” Mesa integration lives in mesa-fri915. Fri915 owns the KMD, submission ABI and standalone diagnostics.
  - [x] **3.2a** SX280 Windows 7 SP1 x86 verified adapter 8086:2582, 247 MiB aperture, device, context, two 24 KiB allocations, pattern readback and cleanup.
  - [x] **3.2b** Scheduled fills resolved both nonresident targets in Patch (fences 4310, 4314). Triangles reused resident addresses without Patch (4322, 4329). Both covered 1,352 pixels with center `FF7D433F`. Guards, peer allocation and old escape passed without hangs. Migration of a resident allocation remains untested.
  - [x] **3.2c** SX280 passed linear BO mapping, writes, relocation rollback, fence references and the two-target regression with guard and peer checks.
  - [x] **3.2d** SX280 verified Mesa-generated v2 batches on PRB0. The 6-word fill returned `FF2864C8` (fence 3317). The clear and 65-word triangle (3382, 3384) covered 1,352 triangle pixels with center `FF7D433F`.
  - [x] **3.2e** SX280 verified explicit i915 WGL selection, synchronized readback and visible GDI presentation.
- [x] **3.3 First OpenGL Triangle** passed on Windows 7 x86 with Mesa 25.1.9 i915 (915G). Repeated launches returned 1,352 pixels, center and presented RGB (125, 67, 63), GL error zero.
  - [x] **3.3a** SX280 passed winsys-test all, Gallium triangle and WGL triangle with native line widths. Both triangles covered 1,352 pixels and GL readback matched presentation at RGB (125, 67, 63).
  - [x] **3.3b** SX280 passed all three regressions and [size checks](src/tests/FRAMES.md). Coverage matched the host reference at 320x240 (25,220), padded 321x241 (25,415) and 640x480 (101,400).
  - [x] **3.3c** SX280 passed the 78-word quad (43,200 pixels), rotating triangle and stress run. At 640x480, spin reached 154 frames in 10.08 s (15.28 FPS) and stress reached 939 in 60.11 s (15.62 FPS). These are end-to-end rates with synchronous submissions, guard checks, sampled readback and GDI presentation.
  - [ ] **3.3d** Depth buffers and multiple relocations.
  - [ ] **3.3e** Textures, sampler state and additional shader programs.
  - [ ] **3.3f** Exercise gears and a textured cube.
- [ ] **3.4 OpenGL ICD Registration**: Register as a system OpenGL ICD (`OpenGLDriverName` in INF) and verify standard OpenGL 2.1 apps work.

### Milestone 4: Direct3D 9 WDDM UMD on Mesa `i915g` (Path B)
- [ ] **4.1 D3D9 UMD Skeleton (`D3DDDI`)**: Implement `OpenAdapter`, `GetCaps` (reporting GMA 900 D3D9 / SM 2.0 / FL 9_1 capabilities accurately), and `CreateDevice`.
- [ ] **4.2 Resources, Surfaces, Locking & Present**: Map `CreateResource`, `Lock`, `Unlock`, `Blt`, `ColorFill`, and `Present` to Gallium `pipe_resource` / `pipe_transfer` + WDDM `pfnAllocateCb` / `pfnRenderCb` / `pfnPresentCb`.
- [ ] **4.3 Shader & Fixed-Function Translation**: Adapt Mesa 25.1's `nine_shader.c` (SM 1.x/2.0 bytecode â†’ TGSI/NIR) and `nine_ff.c` (fixed-function pipeline) to feed `i915g` (with `draw` handling CPU vertex shading).
- [ ] **4.4 Pipeline State & Drawing**: Implement `SetRenderState`, `SetSamplerState`, `SetTexture`, `SetStreamSource`, `SetVertexDecl`, `SetPixelShader`/`SetVertexShader`, constants, and `DrawPrimitive` / `DrawIndexedPrimitive`.
- [ ] **4.5 D3D9 & DWM / FL 9_1 Bring-up**:
  - Test standalone D3D9 triangle / SDK samples.
  - Enable hardware-accelerated Windows 8.1 DWM (`d3d10level9` FL 9_1) and Direct2D/DirectWrite.

### Milestone 5: Broadening Hardware & Polish
- [ ] **5.1 GMA 3150 (Pineview) Support**: Add Pineview PCI IDs, GTT layout differences, and LVDS/VGA display bring-up.
- [ ] **5.2 Additional Outputs & Real EDID**: Implement I2C/GMBUS EDID reading and SDVO/DVI digital output support.
- [ ] **5.3 Stability & Power Management**: Handle display hotplug, sleep/resume (`DxgkDdiSetPowerState`), TDR recovery, and zero checked-build asserts.

---

## Current Status
- **Milestone 2 complete** on the SX280 Windows 7 desktop, including hardware 2D and raw 3D execution.
- **Next action** is to run `bench.cmd` from the 3.3c performance package on the SX280 before 3.3d. The original probe shared the FPS and readback clocks. The new probe uses separate deadlines. Compare full, render-only, render without CPU guard scans and presentation-only timings at both sizes with the existing 3.3bc KMD.
