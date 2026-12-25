import 'dart:async';
import 'dart:io';

/// 局域网 UDP 广播自动发现：周期广播本机 IP，供 Windows 端 receiver 自动发现。
class DiscoveryBroadcaster {
  RawDatagramSocket? _socket;
  Timer? _timer;

  static const int discoveryPort = 9090;

  /// 启动广播，[ipProvider] 返回本机候选 IP 列表。
  Future<void> start(Future<List<String>> Function() ipProvider,
      {required int port}) async {
    _socket = await RawDatagramSocket.bind(InternetAddress.anyIPv4, 0);
    _socket!.broadcastEnabled = true;
    _timer = Timer.periodic(const Duration(seconds: 2), (_) async {
      final ips = await ipProvider();
      for (final ip in ips) {
        if (ip.startsWith('127.') || ip.startsWith('169.254.')) continue;
        final msg = 'PhoneWebcam|$ip:$port';
        // 目标：子网定向广播（走对应接口）+ 受限广播兜底
        final parts = ip.split('.');
        final targets = <String>{'255.255.255.255'};
        if (parts.length == 4) {
          targets.add('${parts[0]}.${parts[1]}.${parts[2]}.255');
        }
        for (final target in targets) {
          try {
            _socket?.send(
              msg.codeUnits,
              InternetAddress(target),
              discoveryPort,
            );
          } catch (_) {
            // 忽略发送失败。
          }
        }
      }
    });
  }

  Future<void> stop() async {
    _timer?.cancel();
    _timer = null;
    _socket?.close();
    _socket = null;
  }
}
