@echo off
rem Build DirectShow BaseClasses -> strmbase.lib
setlocal
call "%~dp0..\..\..\scripts\vcvars.bat" || exit /b 1

if not defined STRMBASE_DIR set "STRMBASE_DIR=%~dp0..\..\..\native\third_party\win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses"
if not exist "%STRMBASE_DIR%\streams.h" (
  echo [x] DirectShow BaseClasses not found: %STRMBASE_DIR%
  echo     Run scripts\setup_third_party.ps1 first.
  exit /b 1
)

cd /d "%STRMBASE_DIR%"
del /q *.obj 2>nul
del /q strmbase.lib 2>nul

cl /c /nologo /W3 /O2 /EHsc /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 /D_CRT_SECURE_NO_DEPRECATE /DINC_OLE2 /I. *.cpp
if errorlevel 1 ( echo === CL FAILED === & exit /b 1 )

lib /nologo /OUT:strmbase.lib *.obj
if errorlevel 1 ( echo === LIB FAILED === & exit /b 1 )

echo === STRMBASE OK ===
dir strmbase.lib
endlocal
