@echo off
rem Builds the VST2 hosting probe used to prove Equalizer APO can run our DSP.
rem Needs any MSVC (vcvars64) on PATH or call vcvars64.bat first.
cd /d "%~dp0"
cl /nologo /O2 /LD /EHsc /utf-8 EzProbeVST.cpp /link /OUT:EzProbeVST.dll
