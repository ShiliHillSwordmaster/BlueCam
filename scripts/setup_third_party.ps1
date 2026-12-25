# 下载构建 BlueCam 所需的第三方依赖（首次构建前执行一次）
#   1) FFmpeg 9.1 shared 构建（gyan.dev）
#        -> native\third_party\ffmpeg\ffmpeg-9.1-full_build-shared
#   2) DirectShow BaseClasses（Microsoft Windows-classic-samples）
#        -> native\third_party\win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses
#
# 用法： powershell -ExecutionPolicy Bypass -File scripts\setup_third_party.ps1
#        powershell -ExecutionPolicy Bypass -File scripts\setup_third_party.ps1 -Proxy http://127.0.0.1:12380
param(
  [string]$Proxy = $env:HTTPS_PROXY,
  [string]$FfmpegUrl = 'https://www.gyan.dev/ffmpeg/builds/packages/ffmpeg-9.1-full_build-shared.7z'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$third = Join-Path $root 'native\third_party'
$ffmpegDir = Join-Path $third 'ffmpeg\ffmpeg-9.1-full_build-shared'
$baseClasses = Join-Path $third 'win-classic-samples\Samples\Win7Samples\multimedia\directshow\baseclasses'
New-Item -ItemType Directory -Force -Path $third | Out-Null

if ($Proxy) { Write-Host "[i] 使用代理 $Proxy" }
if ($Proxy) { $env:HTTPS_PROXY = $Proxy }

# ---------- 1) FFmpeg ----------
if (Test-Path (Join-Path $ffmpegDir 'include\libavcodec\avcodec.h')) {
  Write-Host "[=] FFmpeg 已存在：$ffmpegDir"
} else {
  $archive = Join-Path $third 'ffmpeg-release-full-shared.7z'
  if (-not (Test-Path $archive)) {
    Write-Host "[1/2] 下载 FFmpeg (约 60MB) ..."
    $curlArgs = @('-L', '--fail', '--retry', '3', '-o', $archive, $FfmpegUrl)
    if ($Proxy) { $curlArgs = @('-x', $Proxy) + $curlArgs }
    & curl.exe @curlArgs
    if ($LASTEXITCODE -ne 0) { throw 'FFmpeg 下载失败（可用 -Proxy 指定代理）' }
  }

  Write-Host "[1/2] 解压 FFmpeg ..."
  $ffmpegRoot = Join-Path $third 'ffmpeg'
  New-Item -ItemType Directory -Force -Path $ffmpegRoot | Out-Null
  $sevenZip = @('C:\Program Files\7-Zip\7z.exe', 'C:\Program Files (x86)\7-Zip\7z.exe') |
    Where-Object { Test-Path $_ } | Select-Object -First 1
  if ($sevenZip) {
    & $sevenZip x $archive "-o$ffmpegRoot" -y | Out-Null
  } else {
    & tar.exe -xf $archive -C $ffmpegRoot
  }
  if (-not (Test-Path (Join-Path $ffmpegDir 'include\libavcodec\avcodec.h'))) {
    throw "FFmpeg 解压后未找到预期目录：$ffmpegDir"
  }
  Write-Host "[=] FFmpeg 就绪：$ffmpegDir"
}

# ---------- 2) DirectShow BaseClasses ----------
if (Test-Path (Join-Path $baseClasses 'streams.h')) {
  Write-Host "[=] DirectShow BaseClasses 已存在：$baseClasses"
} else {
  Write-Host '[2/2] 拉取 DirectShow BaseClasses（sparse checkout，只取需要的目录）...'
  $samples = Join-Path $third 'win-classic-samples'
  if (-not (Test-Path (Join-Path $samples '.git'))) {
    git clone --filter=blob:none --no-checkout --depth 1 https://github.com/microsoft/Windows-classic-samples.git $samples
  }
  git -C $samples sparse-checkout init --cone
  git -C $samples sparse-checkout set Samples/Win7Samples/multimedia/directshow/baseclasses
  git -C $samples checkout
  if (-not (Test-Path (Join-Path $baseClasses 'streams.h'))) {
    throw "BaseClasses 拉取失败：$baseClasses"
  }
  Write-Host "[=] BaseClasses 就绪：$baseClasses"
}

Write-Host ''
Write-Host '第三方依赖已全部就绪。下一步：'
Write-Host '  powershell -File scripts\build_windows.ps1    # 编译 filter + receiver'
