@echo off
rem MS-PL. For a screen that shows only one mode well: the output always gets that mode, and
rem the driver scales smaller ones to it. Run it as administrator and restart Windows.
setlocal
set width=%~1
set height=%~2
if /i "%width%"=="off" set width=0& set height=0
if "%height%"=="" (
    echo fixed-mode WIDTH HEIGHT, for example: fixed-mode 1360 768
    echo fixed-mode off
    exit /b 1
)
set found=
for /f "tokens=*" %%k in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}" 2^>nul ^| findstr /r "\\0[0-9][0-9][0-9]$"') do (
    reg query "%%k" /v UserModeDriverName 2>nul | findstr /i igfxumd32 >nul && call :set "%%k"
)
if not defined found echo The driver is not installed, or this is not an administrator prompt.& exit /b 1
echo Restart Windows now.
exit /b 0

:set
reg add %1 /v FixedWidth /t REG_DWORD /d %width% /f >nul && reg add %1 /v FixedHeight /t REG_DWORD /d %height% /f >nul && set found=1
exit /b
