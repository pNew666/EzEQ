@echo off
rem ---------------------------------------------------------------------------
rem  EzEQ - uninstall
rem
rem  Removes the include block EzEQ added to Equalizer APO's config.txt and, by
rem  default, deletes the file EzEQ owns. The round trip is byte-identical: the
rem  config.txt that comes back is the exact file that was there before install.
rem
rem  Your curves live in EzEQ.txt. Pass /keepdata to leave that file alone.
rem ---------------------------------------------------------------------------
setlocal
cd /d "%~dp0"

echo ============================================================
echo   EzEQ - uninstall
echo ============================================================
echo.

set "SETUP=%~dp0tools\ezeq_setup.ps1"
if not exist "%SETUP%" (
    echo [ERROR] tools\ezeq_setup.ps1 is missing next to this script.
    echo.
    pause
    exit /b 1
)

set "KEEP="
if /i "%~1"=="/keepdata" set "KEEP=-KeepData"

if defined KEEP (
    echo   Keeping EzEQ.txt, which holds your saved curves.
) else (
    echo   This will also delete EzEQ.txt, which holds your saved curves.
    echo   Run "uninstall.cmd /keepdata" instead if you want to keep them.
)
echo.
choice /C YN /N /M "Continue?  [Y=uninstall  N=abort] "
if errorlevel 2 goto aborted
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File "%SETUP%" -Action uninstall %KEEP%
if errorlevel 1 (
    echo.
    echo   [ERROR] Uninstall failed. See the messages above.
    echo.
    pause
    exit /b 1
)

echo.
echo   ------------------------------------------------------------
echo   Removed. config.txt is back to exactly what it was before
echo   EzEQ was installed.
echo   ------------------------------------------------------------
echo.
pause
exit /b 0

:aborted
echo.
echo   Aborted. Nothing was changed.
echo.
pause
exit /b 0
