@echo off
rem MS-PL. Builds gen5-test with the kernel driver's own sources and runs it. Needs VS 2019 and WDK 2004.
setlocal
set root=%~dp0..
set out=%TEMP%\fri915-gen5-test
set kit=%ProgramFiles(x86)%\Windows Kits\10\Include\10.0.19041.0
if not exist "%out%" md "%out%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
set INCLUDE=%INCLUDE%;%kit%\km;%kit%\shared
set hw=%root%\kmd\hw
cl /nologo /MP4 /W3 /wd4005 /Od /EHsc /DAMD64 /D_AMD64_ /D_WIN64 /DNDEBUG /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 ^
 /DNTDDI_VERSION=0x06010000 /DDXGKDDI_INTERFACE_VERSION=DXGKDDI_INTERFACE_VERSION_WIN7 /FI"%root%\tests\sim.hxx" ^
 /I"%root%\tests" /I"%root%\kmd\core" /I"%hw%" /I"%hw%\gen3" /I"%hw%\gen4" /I"%hw%\gen5" /I"%root%\common" /Fo"%out%\\" /Fe"%out%\gen5-test.exe" ^
 "%root%\tests\gen5-test.cpp" "%root%\tests\sim.cpp" /Tp"%hw%\gen3\gen3_cursor.cxx" /Tp"%hw%\gen3\gen3_hw.cxx" /Tp"%hw%\gen3\gen3_overlay.cxx" ^
 /Tp"%hw%\gen3\gen3_panel.cxx" /Tp"%hw%\gen3\gen3_power.cxx" /Tp"%hw%\gen3\gen3_render.cxx" /Tp"%hw%\gen3\gen3_sdvo.cxx" /Tp"%hw%\gen3\gen3_tv.cxx" /Tp"%hw%\gen4\gen4_cursor.cxx" /Tp"%hw%\gen4\gen4_decoder.cxx" /Tp"%hw%\gen4\gen4_dp.cxx" /Tp"%hw%\gen4\gen4_dvi.cxx" /Tp"%hw%\gen4\gen4_hw.cxx" ^
 /Tp"%hw%\gen4\gen4_panel.cxx" /Tp"%hw%\gen4\gen4_picture.cxx" /Tp"%hw%\gen4\gen4_power.cxx" /Tp"%hw%\gen4\gen4_render.cxx" ^
  /Tp"%hw%\gen5\gen5_hw.cxx" /Tp"%hw%\gen5\gen5_link.cxx" /Tp"%hw%\gen5\gen5_panel.cxx" /Tp"%hw%\gen5\gen5_ports.cxx" /Tp"%hw%\gen5\gen5_power.cxx" /Tp"%hw%\gen5\gen5_render.cxx" /Tp"%hw%\intel_hw.cxx" /Tp"%hw%\intel_edid.cxx" || exit /b 1
"%out%\gen5-test.exe" %*
