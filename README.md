# BlueCam

把 **Android 手机摄像头** 变成 **Windows 虚拟摄像头（webcam）**，供微信 / 腾讯会议 / Teams / Zoom / OBS / 浏览器等软件使用。

- **纯局域网 / USB**：同一 WiFi 或 USB 网络共享，不走公网、不需 Root
- **手机硬件编码**：Camera2 → MediaCodec(Surface) H.264 硬编 → UDP
- **Windows FFmpeg 解码**：低延迟，不依赖 WebRTC
- **按需开启**：只有会议软件真正打开摄像头时才启动手机摄像头，其余时间省电省流量
- **分辨率协商**：1280x720 / 1920x1080 可选，由电脑端决定，手机按需重采
- **竖屏自适应**：自动逆时针旋转 90° + 竖屏正立，可一键左右镜像（托盘菜单）
- 仅视频，暂不含麦克风

---

## 架构

```
┌────────────────────┐    WebSocket 信令 (:8123)    ┌──────────────────────────┐
│  Android 手机端     │ ◄──────────────────────────► │  Windows 电脑端           │
│  · Camera2 采集     │                              │  · receiver.exe          │
│  · MediaCodec 硬编  │   H.264 (Annex-B) over UDP   │    UDP 重组 + FFmpeg 解码 │
│  · H264Streamer     │ ═══════════════════════════► │    旋转/镜像/缩放         │
│  · 内嵌信令服务器    │        (:5000, PHW1 分片)     │    托盘（镜像/分辨率）     │
└────────────────────┘                              └──────────────────────────┘
                                                                 │ NV12 帧（共享内存）
                                                                 ▼
                                                        DirectShow 过滤器
                                                     （PhoneWebcam Camera）
                                                                 │
                                                                 ▼
                                                微信 / 腾讯会议 / Teams / OBS / 浏览器
```

工作流程：

1. 手机端 App 启动，内嵌 WebSocket 信令服务器（8123）并广播 UDP 发现包（9090）。
2. Windows `receiver.exe` 连接手机信令，双方交换状态；receiver 绑定 UDP 5000。
3. 会议软件打开「PhoneWebcam Camera」→ 过滤器输出 Pin 激活 → `consumer_active=1`。
4. receiver 通过信令发 `{"type":"camera","active":true}` → 手机启动 Camera2 + MediaCodec 推流。
5. 手机把 H.264 Annex-B 数据按 `PHW1` 协议分片（≤1400 字节）UDP 发到电脑 5000 端口。
6. receiver 重组后喂 FFmpeg 解码 → 旋转/镜像/等比缩放 → NV12 写入命名共享内存。
7. 过滤器 `FillBuffer` 从共享内存取帧，输出给会议软件。
8. 会议软件关闭摄像头 → 手机自动停止推流。

---

## 目录结构

```
BlueCam/
├── app_android/                        # Android 端（Flutter）
│   ├── lib/
│   │   ├── main.dart                   # UI：连接状态、camera/resolution 信令处理
│   │   ├── signaling_server.dart       # 内嵌 WebSocket 信令服务器（dart:io）
│   │   ├── discovery.dart              # UDP 广播发现（9090）
│   │   └── webcam_peer.dart            # MethodChannel 控制器（调用原生推流）
│   └── android/app/src/main/kotlin/.../
│       ├── H264Streamer.kt             # Camera2 + MediaCodec 硬编 + UDP 分片
│       ├── CameraService.kt            # 前台服务（息屏持续采集）
│       └── MainActivity.kt             # MethodChannel + 权限 + 省电优化
├── native/windows_core/
│   ├── filter/                         # DirectShow 虚拟摄像头过滤器
│   │   ├── webcam_filter.cpp/.h        #   CSource/CSourceStream + IAMStreamConfig
│   │   ├── shared_frame_memory.h       #   跨进程共享内存（含 consumer_active）
│   │   ├── build_strmbase.bat          #   编译 DirectShow BaseClasses
│   │   ├── build_filter.bat            #   编译 webcam_filter.dll
│   │   └── test_*.cpp                  #   枚举/打开/持续拉流自测工具
│   └── webrtc/                         # Windows 接收核心（历史目录名，现为 FFmpeg 管线）
│       ├── receiver.cpp                #   UDP 重组 + FFmpeg 解码 + 共享内存 + 托盘 + 信令
│       └── build_receiver.bat          #   编译 receiver.exe（自动拷贝 FFmpeg DLL）
├── scripts/
│   ├── setup_third_party.ps1           # 下载 FFmpeg + DirectShow BaseClasses
│   ├── build_windows.ps1               # 一键编译 Windows 端全部原生组件
│   ├── register_filter.ps1             # 注册/反注册虚拟摄像头（管理员）
│   └── vcvars.bat                      # 自动定位 VS2022 编译环境
├── docs/                               # 设计文档
└── README.md
```

---

## 环境要求

| 用途 | 需要 |
|---|---|
| 只使用（不编译） | Windows 10/11 x64、Android 7.0+ 手机、同一局域网/USB 线 |
| 编译 Android | Flutter 3.24+、Android SDK、JDK 17+ |
| 编译 Windows 原生 | Visual Studio 2022（勾选「使用 C++ 的桌面开发」）、FFmpeg（脚本自动下载） |

---

## 快速开始

### 方式 A：下载 Release（推荐）

到 [Releases](../../releases) 下载：

- `BlueCam-android.apk` — 安装到手机
- `BlueCam-win64.zip` — 解压到任意目录，内含 `receiver.exe`、FFmpeg DLL、`webcam_filter.dll`

```
1. 手机安装 BlueCam-android.apk 并打开
2. 手机与电脑连同一 WiFi（或手机开启「USB 网络共享」）
3. 电脑：管理员运行 register_filter.ps1（或 regsvr32 webcam_filter.dll），只需一次
4. 电脑：receiver.exe <手机IP>       # 也可直接双击，会自动发现手机
5. 会议软件里选择摄像头「PhoneWebcam Camera」
```

### 方式 B：从源码构建

```powershell
# 1) 下载第三方依赖（首次，约 60MB）
powershell -ExecutionPolicy Bypass -File scripts\setup_third_party.ps1
#    需要代理时： -Proxy http://127.0.0.1:12380

# 2) 编译 Windows 原生组件（filter + receiver）
powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1

# 3) 注册虚拟摄像头（管理员 PowerShell）
powershell -ExecutionPolicy Bypass -File scripts\register_filter.ps1

# 4) 编译 Android APK
cd app_android
flutter pub get
flutter build apk --release --target-platform android-arm64
#    产物：build\app\outputs\flutter-apk\app-release.apk

# 5) 运行
native\windows_core\webrtc\receiver.exe <手机IP>
```

---

## 运行与使用

1. **手机端**：打开 BlueCam，界面只显示连接状态（不预览画面，省电）。授权相机权限后即可放在一边，息屏也会继续推流（前台服务）。
2. **电脑端**：运行 `receiver.exe`，托盘出现图标。
   - 右击托盘：**镜像画面**（左右翻转）、**分辨率**（1280x720 / 1920x1080）、**退出**
   - 首次连接失败时，`receiver.exe <手机IP>` 手动指定手机地址
3. **会议软件**：摄像头选择 **PhoneWebcam Camera**。

> 手机 IP 怎么看？Android「设置 → WLAN → 当前网络」；USB 共享时通常是 `192.168.42.129`。

---

## 命令行参数

```
receiver.exe [手机IP] [端口]
  ─ 不带参数：自动发现（UDP 9090 广播）并重连
  ─ 手机IP：直接连接 ws://<IP>:8123
```

托盘菜单：

| 项 | 说明 |
|---|---|
| 镜像画面 | 左右镜像开关（竖屏正立 + 可选左右翻转） |
| 分辨率 → 1280x720 / 1920x1080 | 通过信令通知手机重新采集，带宽不浪费 |
| 退出 | 停止接收并退出 |

---

## 协议

### 信令（WebSocket `ws://<手机IP>:8123`，JSON）

| 消息 | 方向 | 说明 |
|---|---|---|
| `{"type":"camera","active":true/false}` | 电脑 → 手机 | 是否有软件在用摄像头（按需启动） |
| `{"type":"resolution","width":1920,"height":1080}` | 电脑 → 手机 | 分辨率协商 |

### UDP 发现（9090）

手机端定时广播 `PhoneWebcam|<IP>:<port>`，Windows 端据此自动发现手机。

### 视频流（UDP 5000，PHW1 分片）

每个 H.264 Annex-B 帧（含 SPS/PPS）按 ≤1400 字节分片，16 字节大端头：

```
magic(4)=0x50485731  id(4)  total(4)  offset(4)  payload(<=1384)
```

receiver 按 `id` 重组（支持乱序、去重），完整后送入 FFmpeg 解码器。

---

## 常见问题

**Q：Windows「相机」App 看不到虚拟摄像头？**
Windows 相机走 Media Foundation，只枚举 PnP 摄像头设备，任何 DirectShow 虚拟摄像头（包括 OBS Virtual Camera）都不会出现。请使用 DirectShow 系应用：微信、腾讯会议、Teams、Zoom、OBS、浏览器（Chrome/Edge）等。彻底支持「相机」需自研 AVStream 内核 UVC 驱动（需 WDK + 驱动签名）。

**Q：会议软件选择后是绿屏 / 花屏？**
过滤器只声明并输出 NV12，无帧时输出标准黑帧（Y=16, U=V=128）。若出现绿屏，确认软件选的是 NV12 而不是 RGB24；同时确认 `receiver.exe` 正在运行且解码成功（日志应有 `[frame] #n 1920x1080 -> shared memory`）。

**Q：打不开摄像头 / 一直黑屏？**
1) 确认已注册：`regsvr32 webcam_filter.dll`（管理员）；2) 确认 `receiver.exe` 已连接手机（日志 `[conn] signaling connected`）；3) 确认手机端 BlueCam 已授权相机权限并显示已连接；4) 手机端省电策略可能杀后台，请在系统设置里允许 BlueCam 自启动 / 关闭电池优化。

**Q：延迟高？**
- 用 USB 网络共享比 WiFi 稳定，带宽更足
- 分辨率调到 1280x720 可显著降低延迟
- USB 共享在部分 HyperOS 机型上会断，receiver 会自动重连

**Q：手机息屏就断？**
App 使用前台服务（`foregroundServiceType=camera`）+ `FLAG_KEEP_SCREEN_ON`，首次启动会请求忽略电池优化。若仍被杀，请在系统「电池 → 应用启动管理」中把 BlueCam 设为允许后台运行。

---

## 开发与自测

```powershell
# 虚拟摄像头枚举/打开/持续拉流自测（无需会议软件）
cd native\windows_core\filter
build_and_run_stream.bat 10

# 查看解码端日志
# receiver.exe 的 stdout 会打印 [conn] [cam] [udp] [frame] 等关键事件
```

- 共享内存：`Local\PhoneWebcamFrame`（NV12，最大 1920x1080x1.5）
- 过滤器调试日志：`%TEMP%\bluecam_filter.log`

---

## 关于 AI 参与

本项目的设计、编码、调试与文档**由人类与 AI 协作完成**：

- **AI 开发助手**：GitHub Copilot 中的 AI 编码助手（通过 **Copilot SDK in VS Code** 调用）
- **使用的模型**：**DeepSeek** 系列 —— `deepseek-v4-pro`（架构设计、C++ / Kotlin / Dart 实现、真机联调排错）与 `deepseek-flash`（文档整理、发布打包、收尾修改）

AI 参与的具体工作：

- 双端架构设计与实现：Android 端 Camera2 + MediaCodec 硬编 + UDP `PHW1` 分片协议、Windows 端 FFmpeg 解码 + 共享内存 + 托盘
- C++ DirectShow 虚拟摄像头过滤器（`IAMStreamConfig`、NV12 输出、按需启动）
- 定位并修复一系列真机问题：SPS/PPS 丢失导致无法解码、UDP 分片乱序丢帧、绿屏/花屏、帧方向与镜像、分辨率协商抖动、`swresample` 依赖缺失等
- 构建脚本可移植化、README / 架构文档撰写、GitHub Release 打包发布

人类负责：需求定义、真机测试与反馈、方向决策（如为何弃用 WebRTC 改 FFmpeg、为何改名为 BlueCam）。

> 代码以 MIT 许可开源，AI 生成部分同样遵循该许可；欢迎 review、提 issue 与 PR。

---

## License

[MIT](LICENSE) © BlueCam contributors

第三方组件：

- **FFmpeg**（gyan.dev 9.1 full_build_shared，GPL v3）— 运行时依赖，不随仓库分发；由 `scripts/setup_third_party.ps1` 下载
- **DirectShow BaseClasses**（Microsoft Windows-classic-samples，MIT）— 仅构建时需要
- **Flutter / Dart**（BSD-3-Clause）

> 若分发的二进制包含 GPL 版 FFmpeg，请遵守 GPL v3（提供对应源码与许可）。
