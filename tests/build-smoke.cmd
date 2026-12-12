@echo off
rem Run from the VS 2019 x86 Native Tools command prompt.
setlocal
pushd "%~dp0" || exit /b 1
set "out=..\kmd\build\Win32\Debug"
if not exist "%out%" mkdir "%out%"
cl /nologo /W4 /WX /MT /O2 /Fo"%out%\smoke.obj" /Fe"%out%\smoke.exe" smoke.c gdi32.lib user32.lib /link /SUBSYSTEM:CONSOLE,6.01
set "rc=%errorlevel%"
popd
exit /b %rc%
