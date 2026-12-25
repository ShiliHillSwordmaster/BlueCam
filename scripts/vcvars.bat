@echo off
rem 定位 Visual Studio 并初始化 x64 编译环境。
rem 用法： call "%~dp0vcvars.bat"  —— 失败返回 1
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo [x] 未找到 vswhere.exe，请安装 Visual Studio 2022 并勾选"使用 C++ 的桌面开发"
  exit /b 1
)
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
  echo [x] 未找到 MSVC x64 工具集（请安装 VS2022 的 C++ 桌面开发负载）
  exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
exit /b 0
