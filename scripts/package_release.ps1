# 打包发布产物到 dist\：
#   dist\BlueCam-win64\            (receiver.exe + FFmpeg DLL + webcam_filter.dll + 脚本)
#   dist\BlueCam-win64.zip
#   dist\BlueCam-android.apk       (若已构建 app_android)
#
# 用法： powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
$winDir = Join-Path $dist 'BlueCam-win64'

$receiver = Join-Path $root 'native\windows_core\webrtc\receiver.exe'
$filter = Join-Path $root 'native\windows_core\filter\webcam_filter.dll'
$ffmpegBin = Join-Path $root 'native\third_party\ffmpeg\ffmpeg-9.1-full_build-shared\bin'
$apk = Join-Path $root 'app_android\build\app\outputs\flutter-apk\app-release.apk'

foreach ($f in @($receiver, $filter, (Join-Path $ffmpegBin 'avcodec-63.dll'))) {
  if (-not (Test-Path $f)) { throw "缺少构建产物：$f（请先运行 scripts\build_windows.ps1 / flutter build apk）" }
}

Remove-Item $winDir -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $winDir | Out-Null

Copy-Item $receiver $winDir
Copy-Item $filter $winDir
Copy-Item (Join-Path $ffmpegBin 'avcodec-*.dll') $winDir
Copy-Item (Join-Path $ffmpegBin 'avutil-*.dll') $winDir
Copy-Item (Join-Path $ffmpegBin 'swresample-*.dll') $winDir
Copy-Item (Join-Path $root 'scripts\register_filter.ps1') $winDir
Copy-Item (Join-Path $root 'README.md') $winDir
Copy-Item (Join-Path $root 'LICENSE') $winDir

$zip = Join-Path $dist 'BlueCam-win64.zip'
Remove-Item $zip -Force -ErrorAction SilentlyContinue
Compress-Archive -Path $winDir -DestinationPath $zip
Write-Host "[=] $zip"

if (Test-Path $apk) {
  Copy-Item $apk (Join-Path $dist 'BlueCam-android.apk') -Force
  Write-Host "[=] $(Join-Path $dist 'BlueCam-android.apk')"
} else {
  Write-Host '[!] 未找到 APK，跳过 Android 产物'
}

Write-Host ''
Get-ChildItem $dist | Select-Object Name, @{n='MB';e={[math]::Round($_.Length/1MB,1)}}
