# DirectShow 虚拟摄像头过滤器

注册后在摄像头列表中显示为 **PhoneWebcam Camera**，从共享内存读取 NV12 帧输出给会议软件。

## 构建

```powershell
# 首次需要先下载依赖（FFmpeg + DirectShow BaseClasses）
powershell -ExecutionPolicy Bypass -File ..\..\..\scripts\setup_third_party.ps1

build_strmbase.bat   # 编译 DirectShow BaseClasses -> strmbase.lib
build_filter.bat     # 编译 webcam_filter.dll
```

## 注册 / 反注册（管理员）

```powershell
powershell -ExecutionPolicy Bypass -File ..\..\..\scripts\register_filter.ps1
powershell -ExecutionPolicy Bypass -File ..\..\..\scripts\register_filter.ps1 -Unregister
```

## 自测

```powershell
build_and_run_stream.bat 10   # 枚举 -> 打开 -> 持续拉流 10 秒
```

## 文件

| 文件 | 说明 |
|---|---|
| `webcam_filter.h/.cpp` | `CWebcamSource` / `CWebcamStream`（含 `IAMStreamConfig`、`IKsPropertySet`） |
| `shared_frame_memory.h` | 跨进程共享内存（`FrameWriter` / `FrameReader` + `consumer_active`） |
| `shared_frame_queue.h` | 进程内线程安全帧队列（早期设计，现由共享内存取代） |
| `webcam_filter.def` | 导出表（`DllGetClassObject` / `DllRegisterServer` 等） |
| `test_enum.cpp` | 设备枚举 |
| `test_open.cpp` | 模拟应用打开摄像头（`BindToObject` + `RenderStream` + `Run`） |
| `test_stream.cpp` | 持续拉流（统计帧率） |
| `test_streamconfig.cpp` | `IAMStreamConfig` 格式协商 |
| `test_mf_enum.cpp` | 验证 Media Foundation 看不到 DirectShow 设备（说明用） |
| `test_inject.cpp` / `test_graph.cpp` | 早期队列/管线自测 |

调试日志（格式协商、Pin 激活）输出到 `%TEMP%\bluecam_filter.log`。
