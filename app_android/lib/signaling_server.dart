import 'dart:async';
import 'dart:convert';
import 'dart:io';

/// 内嵌 WebSocket 信令服务器（Android 端）。
/// PhoneWebcam 是一对一连接，因此只服务单个客户端。
class SignalingServer {
  HttpServer? _server;
  WebSocket? _socket;
  int _connId = 0;
  String? _clientIp;  // 当前连接的 Windows 端 IP（UDP 推流目标）

  /// 收到信令消息时回调。
  void Function(Map<String, dynamic> message) onMessage = (_) {};

  /// 客户端连上时回调（Android 端作为 offer 发起方，在此时发起 offer）。
  void Function()? onClientConnected;

  /// 客户端断开时回调。
  void Function()? onClientDisconnected;

  /// 获取当前连接的 Windows 端 IP（无连接时返回 null）。
  String? get clientIp => _clientIp;

  /// 获取本机所有候选 IPv4 地址（非回环、非链路本地），
  /// 同时覆盖 WiFi 与 USB 网络共享（rndis）网段。
  Future<List<String>> localIps() async {
    final result = <String>[];
    try {
      final interfaces =
          await NetworkInterface.list(type: InternetAddressType.IPv4);
      for (final iface in interfaces) {
        for (final addr in iface.addresses) {
          final a = addr.address;
          if (!a.startsWith('127.') && !a.startsWith('169.254.')) {
            result.add(a);
          }
        }
      }
    } catch (_) {
      // 回退到回环地址。
    }
    if (result.isEmpty) result.add('127.0.0.1');
    return result;
  }

  /// 启动服务器，返回本机主局域网 IP。
  Future<String> start(int port) async {
    _server = await HttpServer.bind(InternetAddress.anyIPv4, port);
    unawaited(_acceptLoop());
    final ips = await localIps();
    return ips.first;
  }

  Future<void> _acceptLoop() async {
    await for (final request in _server!) {
      if (WebSocketTransformer.isUpgradeRequest(request)) {
        final ws = await WebSocketTransformer.upgrade(request);
        final id = ++_connId;
        _socket = ws;
        _clientIp = request.connectionInfo?.remoteAddress.address;
        onClientConnected?.call();
        ws.listen(
          (data) {
            try {
              final decoded = jsonDecode(data as String);
              if (decoded is Map) {
                onMessage(Map<String, dynamic>.from(decoded));
              }
            } catch (_) {
              // 忽略无法解析的消息。
            }
          },
          onDone: () {
            // 仅当仍是当前连接时才清理，避免旧连接 onDone 覆盖新连接
            if (id == _connId) {
              _socket = null;
              onClientDisconnected?.call();
            }
          },
        );
      } else {
        request.response.statusCode = HttpStatus.notFound;
        await request.response.close();
      }
    }
  }

  void send(Map<String, dynamic> message) {
    _socket?.add(jsonEncode(message));
  }

  Future<void> stop() async {
    await _socket?.close();
    _socket = null;
    await _server?.close(force: true);
    _server = null;
  }
}
