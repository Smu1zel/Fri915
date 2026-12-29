@echo off
rem Builds everything: Direct3D and OpenGL drivers, kernel driver and the signed package.
rem   build.cmd [Release^|Debug] [Win32^|x64] [Mesa folder]
rem The package lands in kmd\build\<platform>\<configuration>\igfxkmd. Mesa comes from the folder
rem mesa-fri915 next to this one if no other is given. It should be on branch 26.3.
setlocal
set "root=%~dp0"
set "config=Release"
set "platform=Win32"
set "mesa="
set "hasargs="
if not "%~1"=="" set "hasargs=1"
:parse
if "%~1"=="" goto parsed
if /i "%~1"=="Release" (set "config=Release"& shift& goto parse)
if /i "%~1"=="Debug" (set "config=Debug"& shift& goto parse)
if /i "%~1"=="Win32" (set "platform=Win32"& shift& goto parse)
if /i "%~1"=="x86" (set "platform=Win32"& shift& goto parse)
if /i "%~1"=="x64" (set "platform=x64"& shift& goto parse)
set "mesa=%~f1"
shift
goto parse
:parsed
rem Quotes and the brackets of "Program Files (x86)" do not go together in a for command
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer" 2>nul || (echo Visual Studio 2019 is missing.& goto fail)
set "vs="
for /f "usebackq delims=" %%P in (`.\vswhere.exe -products * -latest -version "[16,17)" -property installationPath`) do set "vs=%%P"
popd
if not defined vs echo Visual Studio 2019 is missing.& goto fail
"%vs%\MSBuild\Current\Bin\MSBuild.exe" "%root%kmd\igfxkmd.sln" /nologo /v:minimal /p:Configuration=%config% /p:Platform=%platform% "/p:MesaSource=%mesa%"
if errorlevel 1 goto fail
echo.
echo Done: %root%kmd\build\%platform%\%config%\igfxkmd
if not defined hasargs pause
exit /b 0
:fail
echo.
echo The build failed.
if not defined hasargs pause
exit /b 1
