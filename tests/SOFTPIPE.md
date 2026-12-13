# Mesa 25.1.9 softpipe for Windows x86

Extract the whole ZIP into its own directory. From a command prompt in that directory run `softpipe-check.exe`. No driver installation or MSYS2 installation is needed on the test machine. Keep the DLLs together and leave the Windows system directories untouched.

The program creates a hidden WGL window, draws an interpolated triangle and checks two pixels. A successful run prints the local OpenGL DLL path, renderer `softpipe`, the OpenGL version, RGB samples and PASS. The build host returned OpenGL 3.3 Compatibility Profile with center RGB (130, 65, 60) and corner (0, 0, 255).

This is a CPU renderer using the C Draw path, with LLVM disabled. It provides a baseline for testing WGL independently of the Fri915 GPU submission path. The SX280 running Windows 7 SP1 x86 (6.1.7601) passed with the same renderer, version and pixel values as the build host.

## Rebuild

From the Fri915 workspace containing sibling src and mesa directories run

    powershell.exe -NoProfile -File src\tests\build-softpipe.ps1

Use Windows Python with Mako, packaging and PyYAML. The script installs Meson 1.8.5 into .build-tools if absent. The build uses MSYS2 at C:\MSYS2 with MinGW32 GCC/G++, Ninja, pkg-config, zlib, regex dependencies, MSYS Flex and Bison. Pass -Msys to override its location. Use a fresh build-sp directory when changing compilers. The output is softpipe-x86.
