@echo off
rem Build the BlueCam Windows receiver -> receiver.exe (+ copy required FFmpeg DLLs)
setlocal
call "%~dp0..\..\..\scripts\vcvars.bat" || exit /b 1

if not defined FFMPEG_DIR set "FFMPEG_DIR=%~dp0..\..\..\native\third_party\ffmpeg\ffmpeg-9.1-full_build-shared"
if not exist "%FFMPEG_DIR%\include\libavcodec\avcodec.h" (
  echo [x] FFmpeg not found: %FFMPEG_DIR%
  echo     Run scripts\setup_third_party.ps1 first.
  exit /b 1
)

cd /d "%~dp0"
del /q receiver.obj receiver.exe 2>nul

cl /nologo /W3 /O2 /EHsc /std:c++17 /utf-8 /I"%FFMPEG_DIR%\include" receiver.cpp /Fe:receiver.exe /link "%FFMPEG_DIR%\lib\avcodec.lib" "%FFMPEG_DIR%\lib\avutil.lib" winhttp.lib ws2_32.lib shell32.lib user32.lib
if errorlevel 1 ( echo === BUILD FAILED === & exit /b 1 )

if not exist "%FFMPEG_DIR%\bin\*.dll" (
  echo [x] FFmpeg bin DLLs not found in %FFMPEG_DIR%\bin
  exit /b 1
)
rem avcodec-63.dll depends on avutil + swresample, so all three must sit next to receiver.exe
copy /y "%FFMPEG_DIR%\bin\avcodec-*.dll" . >nul
copy /y "%FFMPEG_DIR%\bin\avutil-*.dll" . >nul
copy /y "%FFMPEG_DIR%\bin\swresample-*.dll" . >nul

echo === RECEIVER OK ===
dir receiver.exe
endlocal
