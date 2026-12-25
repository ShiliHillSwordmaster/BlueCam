package com.phonewebcam.phonewebcam_android

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import android.view.WindowManager
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

// 相机权限由 flutter_webrtc 的 getUserMedia 内部请求（GetUserMediaImpl.requestPermissions），
// 此处不再重复请求，避免双重权限请求冲突导致摄像头打开失败。
class MainActivity : FlutterActivity() {
    private var streamer: H264Streamer? = null
    private val channelName = "phonewebcam/streamer"

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // 保持屏幕常亮（防止自动息屏导致采集中断）
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        // 启动前台服务，确保息屏后进程与摄像头采集继续运行
        val intent = Intent(this, CameraService::class.java)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(intent)
        } else {
            startService(intent)
        }
        // 请求加入电池优化白名单，避免息屏后 Doze 限速导致画面卡顿
        requestIgnoreBatteryOptimization()
    }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        streamer = H264Streamer(this)
        MethodChannel(flutterEngine.dartExecutor.binaryMessenger, channelName)
            .setMethodCallHandler { call, result ->
                when (call.method) {
                    "start" -> {
                        val host = call.argument<String>("host") ?: ""
                        val port = call.argument<Int>("port") ?: 5000
                        val w = call.argument<Int>("width") ?: 1920
                        val h = call.argument<Int>("height") ?: 1080
                        val f = call.argument<Int>("fps") ?: 30
                        val ok = streamer?.start(host, port, w, h, f) ?: false
                        result.success(ok)
                    }
                    "stop" -> {
                        streamer?.stop()
                        result.success(true)
                    }
                    else -> result.notImplemented()
                }
            }
    }

    override fun onDestroy() {
        streamer?.stop()
        super.onDestroy()
    }

    private fun requestIgnoreBatteryOptimization() {
        val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
        if (!pm.isIgnoringBatteryOptimizations(packageName)) {
            val intent = Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS)
            intent.data = Uri.parse("package:$packageName")
            runCatching { startActivity(intent) }
        }
    }
}
