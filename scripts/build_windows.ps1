# 一键编译 Windows 端全部原生组件：
#   1) DirectShow BaseClasses -> strmbase.lib
#   2) 虚拟摄像头过滤器      -> native\windows_core\filter\webcam_filter.dll
#   3) 接收核心              -> native\windows_core\webrtc\receiver.exe (+ FFmpeg DLL)
#
# 用法： powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Invoke-Bat([string]$path, [string[]]$cmdArgs = @()) {
  Write-Host "==> $path $cmdArgs"
  & $env:ComSpec /c "`"$path`" $($cmdArgs -join ' ')"
  if ($LASTEXITCODE -ne 0) { throw "构建失败：$path (exit $LASTEXITCODE)" }
}

$ffmpeg = Join-Path $root 'native\third_party\ffmpeg\ffmpeg-9.1-full_build-shared'
$strmbase = Join-Path $root 'native\third_party\win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses'
if (-not (Test-Path (Join-Path $ffmpeg 'include\libavcodec\avcodec.h')) -or
    -not (Test-Path (Join-Path $strmbase 'streams.h'))) {
  Write-Host '==> 缺少第三方依赖，先运行 setup_third_party.ps1'
  & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'setup_third_party.ps1')
}

Invoke-Bat (Join-Path $root 'native\windows_core\filter\build_strmbase.bat')
Invoke-Bat (Join-Path $root 'native\windows_core\filter\build_filter.bat')
Invoke-Bat (Join-Path $root 'native\windows_core\webrtc\build_receiver.bat')

Write-Host ''
Write-Host '全部构建完成：'
Write-Host "  $root\native\windows_core\filter\webcam_filter.dll"
Write-Host "  $root\native\windows_core\webrtc\receiver.exe"
Write-Host '下一步：以管理员身份运行 scripts\register_filter.ps1 注册虚拟摄像头'
