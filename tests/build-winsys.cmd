@echo off
rem Run in VS2019 x86 Native Tools with the 19041 SDK.
setlocal
pushd "%~dp0" || exit /b 1
set "out=..\kmd\build\Win32\Debug"
if not exist "%out%" mkdir "%out%"
cl /nologo /W4 /WX /MT /O2 /Fo"%out%\winsys-test.obj" /Fe"%out%\winsys-test.exe" winsys-test.c gdi32.lib user32.lib /link /SUBSYSTEM:CONSOLE,6.01
if errorlevel 1 exit /b 1
for %%T in (gen3_blt gen3_smoke render-test) do (
    cl /nologo /W4 /WX /MT /O2 /Fo"%out%\%%T.obj" /Fe"%out%\%%T.exe" %%T.cpp || exit /b 1
    "%out%\%%T.exe" || exit /b 1
)
popd
