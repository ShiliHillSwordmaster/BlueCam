@echo off
rem Build and run the virtual-camera test tools (enum / open / stream).
rem Usage: build_and_run_stream.bat [seconds]
setlocal
call "%~dp0..\..\..\scripts\vcvars.bat" || exit /b 1

if not defined STRMBASE_DIR set "STRMBASE_DIR=%~dp0..\..\..\native\third_party\win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses"

cd /d "%~dp0"
for %%f in (test_enum test_open test_stream test_streamconfig) do (
  if exist %%f.cpp (
    cl /nologo /W3 /O2 /EHsc /utf-8 /I"%STRMBASE_DIR%" %%f.cpp /Fe:%%f.exe /link strmiids.lib ole32.lib oleaut32.lib
    if errorlevel 1 exit /b 1
  )
)

echo === RUN test_enum ===
test_enum.exe
echo === RUN test_open ===
test_open.exe
if "%~1"=="" ( set "SECS=10" ) else ( set "SECS=%~1" )
echo === RUN test_stream %SECS%s ===
test_stream.exe %SECS%
endlocal
