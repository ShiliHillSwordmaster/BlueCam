@echo off
rem Build the BlueCam virtual camera DirectShow filter -> webcam_filter.dll
setlocal
call "%~dp0..\..\..\scripts\vcvars.bat" || exit /b 1

if not defined STRMBASE_DIR set "STRMBASE_DIR=%~dp0..\..\..\native\third_party\win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses"
if not exist "%STRMBASE_DIR%\strmbase.lib" (
  echo [x] strmbase.lib not found: %STRMBASE_DIR%
  echo     Run build_strmbase.bat first.
  exit /b 1
)

cd /d "%~dp0"
del /q webcam_filter.obj webcam_filter.dll webcam_filter.exp webcam_filter.lib 2>nul

cl /c /nologo /W3 /O2 /EHsc /utf-8 /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 /D_CRT_SECURE_NO_DEPRECATE /DINC_OLE2 /I"%STRMBASE_DIR%" webcam_filter.cpp
if errorlevel 1 ( echo === CL FAILED === & exit /b 1 )

link /nologo /DLL /OUT:webcam_filter.dll webcam_filter.obj "%STRMBASE_DIR%\strmbase.lib" strmiids.lib winmm.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib user32.lib gdi32.lib /DEF:webcam_filter.def
if errorlevel 1 ( echo === LINK FAILED === & exit /b 1 )

echo === FILTER DLL OK ===
dir webcam_filter.dll
endlocal
