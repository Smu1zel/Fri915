@echo off
rem MS-PL. What the TV at the TV output understands. Without this it is NTSC, and component video is
rem 480i. Run it as administrator and restart Windows.
setlocal
set format=
set component=
if /i "%~1"=="ntsc" set format=0
if /i "%~1"=="ntsc-j" set format=1
if /i "%~1"=="pal" set format=2
if /i "%~1"=="secam" set format=3
if "%~2"=="" set component=0
if /i "%~2"=="480p" set component=1
if /i "%~2"=="576p" set component=1
if /i "%~2"=="720p" set component=2
if /i "%~2"=="1080i" set component=3
if not defined format goto help
if not defined component goto help
set found=
for /f "tokens=*" %%k in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}" 2^>nul ^| findstr /r "\\0[0-9][0-9][0-9]$"') do (
    reg query "%%k" /v UserModeDriverName 2>nul | findstr /i igfxumd32 >nul && call :set "%%k"
)
if not defined found echo The driver is not installed, or this is not an administrator prompt.& exit /b 1
echo Restart Windows now.
exit /b 0

:help
echo tv-format ntsc^|ntsc-j^|pal^|secam [480p^|576p^|720p^|1080i]
echo The second word is only for component video. NTSC gives 60 Hz, PAL and SECAM 50 Hz.
echo SECAM needs an SDVO card that knows it. Everything else sends PAL then.
echo For example: tv-format pal
echo              tv-format ntsc 720p
exit /b 1

:set
reg add %1 /v TvFormat /t REG_DWORD /d %format% /f >nul && reg add %1 /v TvComponent /t REG_DWORD /d %component% /f >nul && set found=1
exit /b
