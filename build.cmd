@echo off
rem Builds everything: Direct3D and OpenGL drivers, kernel driver and the signed package.
rem   build.cmd [Release^|Debug] [Mesa folder]
rem The package lands in kmd\build\Win32\<configuration>\igfxkmd. Mesa comes from the folder
rem mesa-fri915 next to this one if no other is given. It should be on branch 26.3.
setlocal
set "config=%~1"
if not defined config set "config=Release"
set "mesa="
if not "%~2"=="" set "mesa=%~f2"
rem Quotes and the brackets of "Program Files (x86)" do not go together in a for command
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer" 2>nul || (echo Visual Studio 2019 is missing.& goto fail)
set "vs="
for /f "usebackq delims=" %%P in (`.\vswhere.exe -version "[16,17)" -property installationPath`) do set "vs=%%P"
popd
if not defined vs echo Visual Studio 2019 is missing.& goto fail
"%vs%\MSBuild\Current\Bin\MSBuild.exe" "%~dp0kmd\igfxkmd.sln" /nologo /v:minimal /p:Configuration=%config% /p:Platform=Win32 "/p:MesaSource=%mesa%"
if errorlevel 1 goto fail
echo.
echo Done: %~dp0kmd\build\Win32\%config%\igfxkmd
if "%~1"=="" pause
exit /b 0
:fail
echo.
echo The build failed.
if "%~1"=="" pause
exit /b 1
