# 一键发布到 GitHub：创建仓库 -> 推送 main -> 打包 -> 创建 v1.0.0 Release 并上传产物
#
# 前置：安装并登录 GitHub CLI（只需一次）
#   winget install --id GitHub.cli
#   gh auth login            # 选 GitHub.com -> HTTPS -> 浏览器登录
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File scripts\publish_github.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\publish_github.ps1 -Visibility private -SkipRelease
param(
  [string]$Repo = 'BlueCam',
  [string]$Owner = '',
  [ValidateSet('public', 'private')][string]$Visibility = 'public',
  [string]$Tag = 'v1.0.0',
  [string]$Proxy = $env:HTTPS_PROXY,
  [switch]$SkipRelease
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

# gh / API 走 HTTPS：若 git 配了 github.com 的代理，沿用它（需 HTTPS_PROXY 环境变量）
if (-not $Proxy) {
  $gitProxy = (git config --get http.https://github.com.proxy) 2>$null
  if ($gitProxy) { $Proxy = $gitProxy.Trim() }
}
if ($Proxy) {
  $env:HTTPS_PROXY = $Proxy
  Write-Host "[i] 使用代理 $Proxy"
}

# ---------- 0) 检查 / 安装 / 登录 gh ----------
$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source
if (-not $gh) {
  $candidate = Join-Path $env:ProgramFiles 'GitHub CLI\gh.exe'
  if (Test-Path $candidate) {
    $gh = $candidate
  } else {
    Write-Host '[1/3] 未找到 GitHub CLI，尝试用 winget 安装 ...'
    winget install --id GitHub.cli --accept-package-agreements --accept-source-agreements
    if (Test-Path $candidate) { $gh = $candidate }
  }
}
if (-not $gh) {
  throw '未找到 GitHub CLI。请手动安装：winget install --id GitHub.cli，然后重新运行本脚本。'
}

& $gh auth status *> $null
if ($LASTEXITCODE -ne 0) {
  Write-Host '[1/3] 需要登录 GitHub（浏览器会打开，按提示输入一次性码）...'
  & $gh auth login --hostname github.com --git-protocol https --web
  & $gh auth status *> $null
  if ($LASTEXITCODE -ne 0) { throw 'GitHub 登录未完成，请重试。' }
}
if (-not $Owner) {
  $Owner = (& $gh api user --jq .login).Trim()
  if (-not $Owner) { throw '无法获取 GitHub 用户名，请用 -Owner 指定' }
}
Write-Host "[=] 目标仓库：$Owner/$Repo ($Visibility)"

Push-Location $root
try {
  # ---------- 1) 创建仓库并推送 ----------
  $ErrorActionPreference = 'Continue'   # gh 探测不存在仓库时会往 stderr 写 GraphQL 错误
  & $gh repo view "$Owner/$Repo" *> $null
  $exists = ($LASTEXITCODE -eq 0)
  $ErrorActionPreference = 'Stop'
  if ($exists) {
    Write-Host '[=] 仓库已存在，直接推送'
    git remote remove origin 2>$null
    git remote add origin "https://github.com/$Owner/$Repo.git"
    git push -u origin main
  } else {
    $ErrorActionPreference = 'Continue'
    & $gh repo create "$Owner/$Repo" "--$Visibility" --source . --remote origin --push `
      --description 'Turn an Android phone into a Windows virtual webcam (Camera2 + MediaCodec H.264 over UDP, FFmpeg decode, DirectShow virtual camera)'
    $rc = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($rc -ne 0) { throw '创建仓库失败' }
  }
  Write-Host "[=] 已推送：https://github.com/$Owner/$Repo"

  if ($SkipRelease) { return }

  # ---------- 2) 打包产物 ----------
  & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'package_release.ps1')

  # ---------- 3) 创建 Release 并上传 ----------
  $notes = @"
## BlueCam $Tag

把 Android 手机变成 Windows 虚拟摄像头。

### 下载
- ``BlueCam-win64.zip`` — 解压，管理员运行 ``register_filter.ps1``，再运行 ``receiver.exe <手机IP>``
- ``BlueCam-android.apk`` — 安装到手机并打开
- 会议软件里选择摄像头 **PhoneWebcam Camera**

### 说明
- 手机与电脑需在同一 WiFi 或 USB 网络共享
- 仅 DirectShow 系应用可见（微信 / 腾讯会议 / Teams / Zoom / OBS / 浏览器）；Windows「相机」App 不可见
- Release 内的 FFmpeg DLL 为 GPL v3 构建，来源 gyan.dev
"@
  $ErrorActionPreference = 'Continue'   # gh 上传进度会写 stderr
  & $gh release create $Tag `
    (Join-Path $root 'dist\BlueCam-win64.zip') `
    (Join-Path $root 'dist\BlueCam-android.apk') `
    --repo "$Owner/$Repo" --title "BlueCam $Tag" --notes $notes
  $rc = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($rc -ne 0) { throw '创建 Release 失败' }
  Write-Host "[=] Release 已发布：https://github.com/$Owner/$Repo/releases/tag/$Tag"
} finally {
  Pop-Location
}
