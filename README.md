# Fri915

<p align="center">
  <img src="repo_assets/gma900.png" alt="GMA 900" width="640">
</p>

Fri915 (fry-i915 or free-915; take your pick) is a fully open-source, 3D-accelerated, WDDM 1.1 (1.0 on Vista) graphics driver for the Intel i915 graphics hardware series (GMA 900, 950, 3100, 3150). The next generation (GMA 3000, X3000, X3100, X3500, X4500, 4500MHD) works on one PC so far, and the HD Graphics of the first Core i3 and i5 processors (Westmere) has not run on a real one yet, see below.

## Why?
Intel's proprietary drivers for this series of hardware are notorious for being pretty poor. The final ones removed whatever OpenGL support they had (GL 1.4), their vertex shader emulation is slow, Windows 10 and 11 have DWM consume half the CPU and crash when opening the Microsoft Store, the GMA 900 is stranded on an even worse XPDM driver, I could go on.

The community has tried time and time again to "fix" them (Chell/Mobius, Sherry, PHDGD), but they're ultimately patching up a poor base with what's usually INF mods and some registry presets. The aging driver code remains.

I also maintain WinPOPBit, a project with the main focus of putting modern Windows on older hardware. Since these graphics chips were extremely common and the drivers were, equally, extremely outdated, something had to be done.

With the advent of new artificial intelligence technologies, could a small team of 3 beat paid engineers? That's what Fri915 asks.

## Features
* The GMA 900 has a WDDM driver! No more XPDM, and Windows 8-11 work as well.
* Full OpenGL 2.1 support, thanks to Mesa's i915g. Proprietary is stuck on 1.4.
* A complete, custom DirectX 9 UMD, through a fork of the Gallium Nine state tracker that's been ported to Mesa 26.3.
* A control panel, with resolution, color (also for red, green, and blue separately), TV, and overscan settings on all supported outputs, not just analog television ones. Two sliders change the brightness and contrast of the monitor itself, so you do not need its buttons. They work with DisplayPort monitors, and other monitors may not support them. The control panel can also adjust the colors of videos, remove noise from them and sharpen them (Gen 4 only), and set vertical sync and anisotropic filtering for all 3D programs or for a single one. On laptop screens, and on DisplayPort monitors with the 4 series, you can choose whether smaller resolutions keep their aspect ratio, fill the screen, or stay at their original size. A DisplayPort monitor can also do the scaling itself. Profiles keep all of these settings under a name, so that you can return to them at any time. Red lines and arrows mark the edges of the picture while its size is adjusted. It fits the small screens of netbooks and appears in the modern right-click menu of the desktop on Windows 11 (22H2 and later).
* GDI acceleration on Windows 7 and later, thanks to WDDM 1.1. Proprietary lacks this completely.
* Hardware cursor.
* The resolutions and refresh rates that a monitor lists in its EDID, including the 75/85 Hz modes of CRTs and the interlaced modes of TVs, such as 1080i. You can also add your own in the control panel.
* DDC/CI over VGA, DVI, and DisplayPort, so software can adjust a monitor's brightness, contrast, or input. Brightness and contrast work on a real DisplayPort monitor. VGA and DVI have not been tried with a real monitor yet.
* MPEG-2 Motion Compensation. The 4 series decodes MPEG-2, H.264, and VC-1 videos completely on the graphics chip.
* Improved performance and lower CPU usage across the board in video games and applications, such as *Half-Life 2* and the Windows desktop.
* SSE2-SSE4.1-optimized vertex shader JIT (`draw_vs_sse.c`). Older CPUs gracefully fallback to older SIMDs.
* Fully open-source. Not a single proprietary blob is needed.

## Current Limitations & Roadmap

### Gen 4 (GMA 3000, X3000, X3100, X3500, X4500, 4500MHD)
The 965 family (946GZ, Q963/Q965, G965, G35, GM965, GME965) and the 4 series (G41, G43, G45, Q43, Q45, B43, GM45) have a backend of their own in `kmd/hw/gen4`, and Mesa's `crocus` driver for 3D. **It runs on one real PC so far:** a Dell OptiPlex 780 (Q45) with Windows 7 x64, first with an HDMI monitor at its DisplayPort socket through a passive adapter, and now also with a DisplayPort monitor (up to 1920x1080 at 144 Hz), alone or together with a second screen on VGA. There, all modes, the hardware cursor, gamma, own timings, sleep, GDI acceleration (WDDM 1.1), OpenGL, Direct3D 9, Aero, rotated and 16-bit desktops, and the recovery from a hanging GPU work. VGA has only been tried with a video capture device so far, and not with a real monitor. The other chips, and on the Q45 also unplugging a monitor while the PC is running, have only run against a simulated chip (`tests/gen4-test.cmd`). Try those only on a test system that you can recover without a picture.
* **Written:** Setting modes on VGA, DVI (SDVO cards, and the DVI and HDMI sockets of 4 series boards), DisplayPort 1.1a (4 series), and laptop panels, two monitors, the hardware cursor, panel brightness, monitor hotplug, sleep, GPU reset, 2D copies and fills, GDI acceleration, rotation of the desktop, 16-bit color, OpenGL, and Direct3D 9 with Shader Model 3 for 32-bit and 64-bit programs. Videos are scaled and deinterlaced by the graphics chip. It recognizes films in interlaced videos and shows their original pictures (up to 768x576), and it can reduce noise and sharpen the picture. The 4 series also decodes MPEG-2 videos, such as DVDs and TV recordings, H.264 videos, such as many MP4 files, and VC-1 videos, such as many Blu-ray discs and WMV files (also older ones, of the kind WMV3), in players that use DXVA 2. Windows Media Player on Windows 7 is one of them. Direct3D 9 programs can also measure how long the 4 series takes to draw. On these chips, the control panel can also let memory sleep between the lines of the picture (off by default). This is meant to save power, but how much it saves has not been measured yet.
* **Missing:** Color keys of textures (some games for DirectX 7 and older), hardware decoding of other videos than MPEG-2, H.264, and VC-1, and of all videos on the 965 family (Windows uses the processor instead), the video overlay, TV output, frame buffer compression (only the laptop chips GM965, GME965, and GM45 have it), and an external monitor on a laptop.
* **GDI shaders:** The kernel driver draws stretches, blends, color keys, and text of GDI, and the rotated desktop, with a few small programs in `kmd/hw/gen4/gen4_gdi_shaders.hxx`. `tools/gen4-gdi-shaders.ps1` makes them with Mesa's compiler.
* **965 family:** No 3D, no GDI acceleration, and no rotation if the PC has memory above the 4 GB boundary.
* **Shaders:** The kernel driver checks the commands of programs, but not what their shaders do. A shader that never ends makes Windows reset the GPU.
* **4 series:** DisplayPort has no sound, because the graphics chip cannot send any there. Please use the sound socket of the PC instead. HDMI has no sound yet either. Of two digital sockets (DVI, HDMI, or DisplayPort), only the one with a monitor at startup is used, and a third one stays black. A DisplayPort monitor and a VGA monitor can extend the desktop, but they cannot duplicate it. The fastest picture for DisplayPort is 1920x1080 at 144 Hz, because the graphics chip cannot send more.

### Gen 5 (HD Graphics of Westmere)
The graphics in the first Core i3, i5, i7, Pentium, and Celeron processors with two cores (Clarkdale in desktops, Arrandale in laptops; `8086:0042` and `8086:0046`) have a backend in `kmd/hw/gen5`. It uses much of the Gen 4 one, and `crocus` for 3D. **It has never run on a real chip**, only against a simulated one (`tests/gen5-test.cmd`). The commands that Mesa makes for it pass the check of the kernel driver, but nobody has seen what they draw. Try it only on a test system that you can recover without a picture.
* **Written:** The same as for Gen 4, with VGA, the DVI and HDMI sockets of the board, and LVDS panels of laptops.
* **Missing:** The same as for Gen 4, power saving, GDI acceleration (Windows therefore calls the driver WDDM 1.0), rotation, Direct3D windows with 32-bit colors on a 16-bit desktop, and SDVO cards.
* **DisplayPort:** Real DisplayPort monitors stay black. On laptops whose panel is connected through DisplayPort (eDP), the driver does not start, and Windows keeps its basic one.
* **Sockets:** Of several DVI or HDMI sockets, only the one with a monitor at startup is used. HDMI has no sound.

### Gen 3: Planned / Open Items
* **Laptop external displays:** Internal LVDS panels and external VGA/DVI outputs cannot be used at the same time yet.
* **Laptop ACPI & firmware integration:** Display switch hotkeys, lid/dock events, and Intel OpRegion/ASLE firmware brightness requests are not yet handled.
* **Duplicated (cloned) displays:** Both monitors must share a single timing rather than running independent timings per output.
* **No HDMI audio:** HDMI add-in cards are driven as DVI (video works, audio does not).
* **Uncommon outputs & TV standards:** Secondary SDVO VGA/LVDS cards, dual add-in cards, and PAL-M / PAL-N / NTSC 4.43 TV formats are not supported yet.
* **Control panel:** Vertical sync cannot be turned off for Direct3D programs, because Windows does not allow the driver to do that.
* **Frame Buffer Compression:** Not out-of-scope, but would require extensive refactoring to work.
* **Hybrid graphics (Optimus / switchable GPUs) & ambient light sensors:** Unable to test, and requires reverse-engineering undocumented Intel-Nvidia interfaces.

### Gen 3: Out of Scope
* **Content protection (HDCP / OPM):** 99.9% of apps don't require it, and very few Gen 3 systems even had HDMI.
* **DirectX 10/OpenGL 3.x**: This hardware can't even draw shaders larger than 64 ALU instructions, nor can it handle textures larger than 2048x2048. It's simply not happening.
* **GDI acceleration on very large displays**: Due to the aformentioned 2048x2048 limitation, we unfortunately have to kick back down to software GDI on these setups. Most users should not encounter this.
* **Windows 11 desktops wider than 2048 pixels**: The compositor (`dwm.exe`) sometimes wants the whole desktop, or a window wider than about 1920 pixels, in a single texture. Direct3D refuses that on this hardware and the compositor crashes. Windows restarts it within a few seconds. With two monitors side by side this can happen when one is plugged in or gets a custom resolution.
* **Hardware acceleration for WinUI 3 programs**: On Windows 11, File Explorer, Notepad, Paint, and other WinUI 3 programs had no text or icons. WinUI 3 needs Direct3D feature level 9_3 and this hardware only reaches 9_1. From build 22000 on, the driver lets Windows draw these programs with the CPU, so they look right. Everything else stays accelerated.
* **Transparency and effects in Windows 11**: We use a hack to use WARP on WinUI 3 to resolve most graphical issues, but 11 simply lacks a codepath for modern transparency on DirectX 9, and ForceEffectMode set to 1 (simpler transparency on 10) just disables it on 11.

## Building
GitHub builds the packages for 32-bit and 64-bit Windows after every change. They are under *Artifacts* on the page of each run in [Actions](https://github.com/Smu1zel/Fri915/actions) (needs a GitHub login). The packages are only test-signed: Windows needs test signing on, and the enclosed certificate `igfxkmd.cer` in *Trusted Root Certification Authorities* and *Trusted Publishers* of the computer.

To build it yourself, install Visual Studio 2019, the SDK and WDK for Windows 10 2004 (19041), Python, and MSYS2. Clone [mesa-fri915](https://github.com/Smu1zel/mesa-fri915) next to this repository and run `build.cmd Release x64` or `build.cmd Release Win32`.

## Credits
* [Smu1zel](https://github.com/Smu1zel), for initial KMD bringup, project direction, and code review. Google's Gemini was used for general assistance when needed.

* [Bob Pony](https://github.com/TheBobPony) & [EAZY BLACK](https://github.com/EAZYBLACK), for contributions assisted with Anthropic's Claude.
* LightBulbFun, for discovering the bug in GPU-Z's render test (fixed in 8.14.1.58).

## Works Cited & Licenses
* Linux 2.6.39's i915: MIT.
* The Mesa Project, for the i915g Gallium driver and interfaces: MIT. Forked code can be found [here](https://github.com/Smu1zel/mesa-fri915).
* Windows Driver Samples/KMDOD: Microsoft Public License.

## License
This project is licensed under the Microsoft Public License (MS-PL)—consult the [LICENSE](LICENSE) file for details.
