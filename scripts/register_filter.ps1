# 注册 / 反注册 BlueCam 虚拟摄像头（DirectShow 过滤器），需要管理员权限。
#
# 用法（管理员 PowerShell）：
#   powershell -ExecutionPolicy Bypass -File scripts\register_filter.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\register_filter.ps1 -Unregister
param([switch]$Unregister)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dll = Join-Path $root 'native\windows_core\filter\webcam_filter.dll'

if (-not (Test-Path $dll)) {
  throw "未找到 $dll，请先运行 scripts\build_windows.ps1"
}

$principal = New-Object Security.Principal.WindowsPrincipal(
  [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw '需要管理员权限：请以“管理员身份运行” PowerShell 后再执行本脚本。'
}

if ($Unregister) {
  & regsvr32.exe /s /u $dll
  Write-Host '[=] 已反注册 PhoneWebcam Camera'
} else {
  & regsvr32.exe /s $dll
  Write-Host '[=] 已注册：摄像头列表中出现 "PhoneWebcam Camera"'
}
