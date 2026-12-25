import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

/// Android 端视频推流控制器：通过 MethodChannel 控制原生 H264Streamer
/// （Camera2 + MediaCodec 硬件编码 + UDP 推流），替代原先的 WebRTC 推流。
class WebcamPeer {
  static const MethodChannel _channel = MethodChannel('phonewebcam/streamer');

  int _width = 1920;
  int _height = 1080;
  final int _fps = 30;
  bool _streaming = false;
  String? _host;
  int _port = 5000;

  /// 设置 UDP 推流目标（Windows 端 IP 与端口）。
  void setTarget(String host, int port) {
    _host = host;
    _port = port;
  }

  /// 开始推流（若未在推流）。
  Future<void> ensureStreaming() async {
    if (_streaming || _host == null) return;
    final ok = await _channel.invokeMethod<bool>('start', {
      'host': _host,
      'port': _port,
      'width': _width,
      'height': _height,
      'fps': _fps,
    });
    _streaming = ok ?? false;
    debugPrint('PhoneWebcam streamer start=$_streaming -> $_host:$_port');
  }

  /// 停止推流。
  Future<void> stopStreaming() async {
    if (!_streaming) return;
    await _channel.invokeMethod('stop');
    _streaming = false;
    debugPrint('PhoneWebcam streamer stopped');
  }

  /// 切换分辨率：记录目标，若正在推流则重启推流应用新分辨率。
  Future<void> changeResolution(int width, int height) async {
    if (width == _width && height == _height) return;
    _width = width;
    _height = height;
    debugPrint('PhoneWebcam changeResolution -> ${width}x$height');
    if (_streaming) {
      await stopStreaming();
      await ensureStreaming();
    }
  }

  Future<void> dispose() async {
    await stopStreaming();
  }
}
