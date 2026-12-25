# BlueCam 实现说明

## 1. 数据通路总览

```
Camera2 (手机) ──Surface──► MediaCodec H.264 硬编 ──NAL──► UDP 分片(PHW1)
                                                              │ :5000
                                                              ▼
                        FFmpeg H.264 解码 ◄──重组(乱序/去重)── receiver.exe
                                │
                                ▼
                    I420 ─► 旋转90°CCW + 垂直镜像 ─► [可选]左右镜像 ─► 等比缩放+黑边
                                │
                                ▼
                        NV12 帧 ─► 命名共享内存 Local\PhoneWebcamFrame
                                │
                                ▼
                    DirectShow 过滤器 FillBuffer ─► 会议软件
```

信令（WebSocket 8123）只传控制消息：`camera`（按需开关）、`resolution`（分辨率协商）。
发现（UDP 9090）用于 Windows 端自动找到手机。

## 2. 手机端（`app_android`）

| 文件 | 作用 |
|---|---|
| `lib/main.dart` | UI 只显示连接状态；处理 `camera` / `resolution` 信令 |
| `lib/signaling_server.dart` | 内嵌 `HttpServer` + WebSocket，记录对端 IP（`clientIp`）供 UDP 目标使用 |
| `lib/discovery.dart` | 定时 UDP 广播 `PhoneWebcam\|<ip>:<port>` 到 9090 |
| `lib/webcam_peer.dart` | MethodChannel 控制器：`setTarget` / `ensureStreaming` / `stopStreaming` / `changeResolution` |
| `H264Streamer.kt` | Camera2 采集 → MediaCodec(Surface 模式) 编码 → Annex-B → UDP 分片 |
| `CameraService.kt` | 前台服务（`foregroundServiceType=camera`），息屏继续采集 |
| `MainActivity.kt` | MethodChannel 实现 + 权限申请 + 忽略电池优化 |

### 编码器关键点

- `COLOR_FormatSurface` + `createInputSurface()`：Camera2 直接把帧写入编码器输入 Surface，无 CPU 拷贝。
- **SPS/PPS 必须发送**：`INFO_OUTPUT_FORMAT_CHANGED` 时把 `csd-0`/`csd-1` 转成 Annex-B 发出，否则对端 FFmpeg 报
  `non-existing PPS 0 referenced` 无法解码。`BUFFER_FLAG_CODEC_CONFIG` 的 buffer 也照常发送。
- 输出 NAL 可能是 length-prefixed、Annex-B 或裸 NAL，`toAnnexB()` 三种情况都处理。
- 分片：每片 ≤1400 字节，16 字节大端头 `PHW1 | id | total | offset`。

## 3. Windows 接收核心（`receiver.cpp`）

单进程多线程：

| 线程 | 职责 |
|---|---|
| `UdpDecoderThread` | 绑定 UDP 5000，按 `id` 重组分片（支持乱序、去重），喂 `H264Decoder`（FFmpeg） |
| `WorkerThread` | WinHTTP WebSocket 信令（连手机 8123），收发 `camera` / `resolution` |
| `DiscoveryThread` | 监听 UDP 9090 广播，自动发现手机 |
| `ConsumerMonitorThread` | 轮询共享内存 `consumer_active`，300ms 粒度同步给手机 |
| 主线程 | 消息循环 + 托盘图标（镜像画面 / 分辨率 / 退出） |

解码后处理（`ProcessFrame`）：

1. `Rotate90CCW_Mirror`：逆时针 90° + 垂直镜像，得到竖屏正立画面。
2. `ScaleLetterboxI420`：等比缩放并居中，补黑边到目标分辨率（不拉伸变形）。
3. `MirrorI420Horiz`：托盘「镜像画面」开关触发的手动左右翻转。
4. I420 → NV12，写入共享内存。

## 4. DirectShow 过滤器（`webcam_filter.cpp`）

- `CWebcamSource : CSource` + `CWebcamStream : CSourceStream, IKsPropertySet, IAMStreamConfig`。
- **必须实现 `IAMStreamConfig`**（输出 Pin 上）：微信、腾讯会议等应用会查询该接口，缺失则拒绝设备。
- **`CheckMediaType` 只接受真正输出的格式**（NV12，兼容 YUY2）；曾因声明 RGB24 但实际输出 NV12 导致绿屏。
- **无帧输出标准黑帧**（Y=16, U=V=128）：全 0 帧会被解码成绿色。
- **`last_frame_` 缓存**：`FillBuffer` 允许 30ms 内复用上一帧，避免黑屏闪烁。
- `Active()`/`Inactive()` 写共享内存 `consumer_active`，实现「有软件用摄像头才开手机摄像头」。
- `SetMediaType` 时同步把分辨率写入共享内存，`FillBuffer` 按当前帧尺寸输出。

## 5. 共享内存布局（`shared_frame_memory.h`）

```
Local\PhoneWebcamFrame
  offset 0   uint32 width
  offset 4   uint32 height
  offset 8   uint32 size        (NV12 字节数)
  offset 12  uint64 sequence
  offset 24  uint32 capacity    (1920*1080*1.5)
  offset 28  uint32 consumer_active
  offset 32  data...
```

## 6. 已知限制

- Windows「相机」App（Media Foundation）看不到任何 DirectShow 虚拟摄像头，需选择 DirectShow 系应用。
- USB 网络共享在部分 HyperOS 机型上会掉线（receiver 自动重连恢复）。
- 仅视频，无麦克风；分辨率限 1280x720 / 1920x1080。
