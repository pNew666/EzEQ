@echo off
rem ---------------------------------------------------------------------------
rem  EzEQ - install
rem
rem  Wires EzEQ into Equalizer APO by adding one include line to Equalizer APO's
rem  own config.txt. It is idempotent (safe to run repeatedly) and it never
rem  rewrites, reorders or reformats anything else in that file.
rem
rem  ASCII only on purpose: this must run under any console codepage.
rem ---------------------------------------------------------------------------
setlocal
cd /d "%~dp0"

echo ============================================================
echo   EzEQ - install
echo ============================================================
echo.
echo   EzEQ is a graphical front end for Equalizer APO. It does not
echo   replace it and it does not install a driver. It adds ONE line
echo   to Equalizer APO's config.txt pointing at a file EzEQ owns.
echo.

set "SETUP=%~dp0tools\ezeq_setup.ps1"
if not exist "%SETUP%" (
    echo [ERROR] tools\ezeq_setup.ps1 is missing next to this script.
    echo         Unpack the whole archive, then run install.cmd again.
    echo.
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%SETUP%" -Action install
if errorlevel 1 goto failed

echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%SETUP%" -Action verify
if errorlevel 1 goto failed

echo.
echo   ------------------------------------------------------------
echo   Installed.
echo   ------------------------------------------------------------
if exist "%~dp0EzEQ.exe" (
    echo   Run EzEQ.exe and drag the curve. Changes are audible within
    echo   about 6 milliseconds.
    echo.
    start "" "%~dp0EzEQ.exe"
) else (
    echo   EzEQ.exe is not in this folder yet, so there is nothing to
    echo   launch. The integration is in place and will be picked up
    echo   as soon as EzEQ.exe is present.
)
echo.
pause
exit /b 0

:failed
echo.
echo   [ERROR] Something went wrong. See the messages above.
echo.
echo   The usual cause is a permissions problem writing to Equalizer
echo   APO's config folder. If the message above mentions access being
echo   denied, close this window, right-click install.cmd and choose
echo   "Run as administrator", then try again.
echo.
pause
exit /b 1
