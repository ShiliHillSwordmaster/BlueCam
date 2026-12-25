import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'discovery.dart';
import 'signaling_server.dart';
import 'webcam_peer.dart';

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  SystemChrome.setPreferredOrientations([DeviceOrientation.portraitUp]);
  runApp(const PhoneWebcamApp());
}

class PhoneWebcamApp extends StatelessWidget {
  const PhoneWebcamApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'BlueCam',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(colorSchemeSeed: Colors.blue, useMaterial3: true),
      home: const CameraPage(),
    );
  }
}

class CameraPage extends StatefulWidget {
  const CameraPage({super.key});

  @override
  State<CameraPage> createState() => _CameraPageState();
}

class _CameraPageState extends State<CameraPage> {
  final SignalingServer _server = SignalingServer();
  final WebcamPeer _peer = WebcamPeer();
  final DiscoveryBroadcaster _discovery = DiscoveryBroadcaster();

  static const int _port = 8123;

  String _status = '正在启动...';
  List<String> _ips = const ['...'];
  bool _connected = false;

  @override
  void initState() {
    super.initState();
    _init();
  }

  Future<void> _init() async {
    try {
      // 不立即打开摄像头：等 Windows 端有软件调用画面时（camera 信令）再按需打开
      _server.onMessage = (msg) {
        final type = msg['type'];
        if (type == 'resolution') {
          final w = msg['width'];
          final h = msg['height'];
          if (w is int && h is int) {
            _peer.changeResolution(w, h);
          }
        } else if (type == 'camera') {
          final active = msg['active'] == true || msg['active'] == 1;
          if (active) {
            _peer.ensureStreaming();
          } else {
            _peer.stopStreaming();
          }
        }
        // 其余信令（answer/candidate 等）在新架构下不再需要，忽略
      };
      _server.onClientConnected = () {
        setState(() {
          _connected = true;
          _status = '已连接，等待 Windows 端打开画面...';
        });
        // 记录 Windows 端 IP 作为 UDP 推流目标，等 camera 信令触发后再开始推流
        final ip = _server.clientIp;
        if (ip != null && ip.isNotEmpty) {
          _peer.setTarget(ip, 5000);
        }
      };
      _server.onClientDisconnected = () {
        _peer.stopStreaming();
        setState(() {
          _connected = false;
          _status = '已断开，等待 Windows 连接...';
        });
      };

      await _server.start(_port);
      final ips = await _server.localIps();
      await _discovery.start(_server.localIps, port: _port);
      if (!mounted) return;
      setState(() {
        _ips = ips;
        _connected = false;
        _status = '等待 Windows 连接...';
      });
    } catch (e) {
      if (!mounted) return;
      setState(() => _status = '启动失败: $e');
    }
  }

  @override
  void dispose() {
    _peer.dispose();
    _discovery.stop();
    _server.stop();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(title: const Text('BlueCam · 手机端')),
      body: Column(
        children: [
          Expanded(
            child: Center(
              child: Column(
                mainAxisAlignment: MainAxisAlignment.center,
                children: [
                  Container(
                    width: 96,
                    height: 96,
                    decoration: BoxDecoration(
                      color: _connected
                          ? scheme.primaryContainer
                          : scheme.surfaceContainerHighest,
                      shape: BoxShape.circle,
                    ),
                    child: Icon(
                      _connected ? Icons.videocam : Icons.videocam_off,
                      size: 48,
                      color: _connected
                          ? scheme.onPrimaryContainer
                          : scheme.onSurfaceVariant,
                    ),
                  ),
                  const SizedBox(height: 24),
                  Text(
                    _status,
                    style: Theme.of(context).textTheme.titleLarge,
                    textAlign: TextAlign.center,
                  ),
                  const SizedBox(height: 8),
                  Text(
                    _connected ? '摄像头正在共享给 Windows' : '手机息屏后仍在后台运行',
                    style: Theme.of(context).textTheme.bodyMedium?.copyWith(
                          color: scheme.onSurfaceVariant,
                        ),
                  ),
                ],
              ),
            ),
          ),
          Padding(
            padding: const EdgeInsets.all(16),
            child: Column(
              children: [
                Text(
                  '本机地址（Windows 端可自动发现或手动输入）',
                  style: Theme.of(context).textTheme.bodySmall,
                ),
                const SizedBox(height: 8),
                for (final ip in _ips)
                  SelectableText(
                    '$ip  :  $_port',
                    style: Theme.of(context).textTheme.bodyMedium,
                  ),
              ],
            ),
          ),
        ],
      ),
    );
  }
}
