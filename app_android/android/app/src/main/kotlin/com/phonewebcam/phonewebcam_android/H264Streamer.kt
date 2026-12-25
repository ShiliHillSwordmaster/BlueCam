package com.phonewebcam.phonewebcam_android

import android.content.Context
import android.graphics.ImageFormat
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.ImageReader
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.util.Size
import android.view.Surface
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * 手机端视频推流：Camera2 采集 -> MediaCodec H.264 硬件编码 -> UDP 发送。
 * 使用编码器 Surface 模式（Camera2 直接把帧喂给 MediaCodec input surface，无手动 YUV 转换）。
 */
class H264Streamer(private val context: Context) {
    companion object {
        private const val TAG = "H264Streamer"
        private const val UDP_MAX_PAYLOAD = 1400
    }

    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    private var encoder: MediaCodec? = null
    private var encoderSurface: Surface? = null
    private var imageReader: ImageReader? = null
    private var socket: DatagramSocket? = null
    private var targetHost: InetAddress? = null
    private var targetPort = 5000
    private var width = 1920
    private var height = 1080
    private var fps = 30
    private var nalId = 0
    private var cameraThread: HandlerThread? = null
    private var cameraHandler: Handler? = null
    private var encoderThread: HandlerThread? = null
    private var running = false

    @Volatile
    private var streaming = false

    fun isStreaming() = streaming

    /** 启动推流。host 为 Windows 端 IP。 */
    fun start(host: String, port: Int, w: Int, h: Int, f: Int): Boolean {
        if (streaming) return true
        width = w
        height = h
        fps = f
        targetPort = port
        try {
            targetHost = InetAddress.getByName(host)
            socket = DatagramSocket()
            socket?.broadcast = false
            running = true
            startCamera()
            streaming = true
            return true
        } catch (e: Exception) {
            Log.e(TAG, "start failed", e)
            stop()
            return false
        }
    }

    fun stop() {
        running = false
        streaming = false
        try { captureSession?.stopRepeating() } catch (_: Exception) {}
        try { captureSession?.close() } catch (_: Exception) {}
        captureSession = null
        try { cameraDevice?.close() } catch (_: Exception) {}
        cameraDevice = null
        try { encoder?.stop() } catch (_: Exception) {}
        try { encoder?.release() } catch (_: Exception) {}
        encoder = null
        encoderSurface?.release()
        encoderSurface = null
        try { imageReader?.close() } catch (_: Exception) {}
        imageReader = null
        try { socket?.close() } catch (_: Exception) {}
        socket = null
        cameraThread?.quitSafely()
        cameraThread = null
        cameraHandler = null
        encoderThread?.quitSafely()
        encoderThread = null
    }

    private fun startCamera() {
        cameraThread = HandlerThread("phonewebcam-camera").also { it.start() }
        cameraHandler = Handler(cameraThread!!.looper)
        val manager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
        // 选后置主摄
        var cameraId: String? = null
        for (id in manager.cameraIdList) {
            val ch = manager.getCameraCharacteristics(id)
            if (ch.get(CameraCharacteristics.LENS_FACING) ==
                CameraCharacteristics.LENS_FACING_BACK
            ) {
                cameraId = id
                break
            }
        }
        if (cameraId == null) cameraId = manager.cameraIdList.firstOrNull()
        if (cameraId == null) { Log.e(TAG, "no camera"); return }
        try {
            manager.openCamera(cameraId, object : CameraDevice.StateCallback() {
                override fun onOpened(cam: CameraDevice) {
                    cameraDevice = cam
                    setupEncoderAndSession()
                }
                override fun onDisconnected(cam: CameraDevice) { cam.close() }
                override fun onError(cam: CameraDevice, err: Int) { cam.close() }
            }, cameraHandler)
        } catch (e: Exception) {
            Log.e(TAG, "openCamera failed", e)
        }
    }

    private fun setupEncoderAndSession() {
        val cam = cameraDevice ?: return
        try {
            // 1) MediaCodec 编码器（H.264）
            val fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height)
            fmt.setInteger(MediaFormat.KEY_COLOR_FORMAT,
                MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            fmt.setInteger(MediaFormat.KEY_BIT_RATE, width * height * 4)  // 约 8Mbps@1080p
            fmt.setInteger(MediaFormat.KEY_FRAME_RATE, fps)
            fmt.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)  // 每秒一个关键帧
            encoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            encoder!!.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            encoderSurface = encoder!!.createInputSurface()
            encoder!!.start()

            // 编码输出线程
            encoderThread = HandlerThread("phonewebcam-encoder").also { it.start() }
            Thread { encodeLoop() }.start()

            // 2) Camera2 会话（输出到编码器 surface）
            val surfaces = mutableListOf<Surface>(encoderSurface!!)
            val sessionCallback = object : CameraCaptureSession.StateCallback() {
                override fun onConfigured(s: CameraCaptureSession) {
                    captureSession = s
                    val req = cam.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW)
                    req.addTarget(encoderSurface!!)
                    // 自动对焦等
                    try {
                        req.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
                        s.setRepeatingRequest(req.build(), null, cameraHandler)
                    } catch (e: Exception) {
                        Log.e(TAG, "setRepeatingRequest failed", e)
                    }
                }
                override fun onConfigureFailed(s: CameraCaptureSession) {
                    Log.e(TAG, "configure session failed")
                }
            }
            cam.createCaptureSession(surfaces, sessionCallback, cameraHandler)
        } catch (e: Exception) {
            Log.e(TAG, "setupEncoderAndSession failed", e)
        }
    }

    private fun encodeLoop() {
        val enc = encoder ?: return
        val info = MediaCodec.BufferInfo()
        while (running) {
            try {
                val outIdx = enc.dequeueOutputBuffer(info, 10_000)
                if (outIdx >= 0) {
                    val buf = enc.getOutputBuffer(outIdx)
                    if (buf != null && info.size > 0) {
                        sendNal(buf, info.offset, info.size)
                    }
                    enc.releaseOutputBuffer(outIdx, false)
                    if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) break
                } else if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    // 关键：SPS/PPS（csd）必须发送，否则解码端报 "non-existing PPS"
                    sendCsd(enc.outputFormat)
                }
            } catch (e: Exception) {
                if (running) Log.e(TAG, "encodeLoop", e)
                break
            }
        }
    }

    /** 把一个编码帧（可能含多个 length-prefixed NAL）转为 Annex-B 并分片发送。 */
    private fun sendNal(buf: ByteBuffer, offset: Int, size: Int) {
        val sock = socket ?: return
        val host = targetHost ?: return
        // 复制数据
        val data = ByteArray(size)
        val dup = buf.duplicate()
        dup.position(offset)
        dup.get(data, 0, size)

        val annexB = toAnnexB(data)
        if (annexB.isEmpty()) return
        sendAnnexB(annexB, annexB.size, sock, host)
    }

    /** MediaCodec 输出（length-prefixed 或 Annex-B 或裸 NAL）统一转为 Annex-B。 */
    private fun toAnnexB(data: ByteArray): ByteArray {
        // 已是 Annex-B（00 00 01 起始码）
        if (data.size >= 4 && data[0] == 0x00.toByte() && data[1] == 0x00.toByte() &&
            (data[2] == 0x01.toByte() || (data[2] == 0x00.toByte() && data[3] == 0x01.toByte()))
        ) {
            return data
        }
        // length-prefixed NAL：转 Annex-B
        val out = ByteArray(data.size + 64)
        var outLen = 0
        var i = 0
        var parsed = false
        while (i + 4 <= data.size) {
            val nalLen = ((data[i].toInt() and 0xFF) shl 24) or
                ((data[i + 1].toInt() and 0xFF) shl 16) or
                ((data[i + 2].toInt() and 0xFF) shl 8) or
                (data[i + 3].toInt() and 0xFF)
            i += 4
            if (nalLen <= 0 || i + nalLen > data.size) break
            if (outLen + 4 + nalLen > out.size) break
            out[outLen++] = 0; out[outLen++] = 0; out[outLen++] = 0; out[outLen++] = 1
            System.arraycopy(data, i, out, outLen, nalLen)
            outLen += nalLen
            i += nalLen
            parsed = true
        }
        if (parsed && outLen > 0) return out.copyOf(outLen)
        // 裸 NAL（无长度前缀、无起始码）：直接加起始码
        val bare = ByteArray(data.size + 4)
        bare[0] = 0; bare[1] = 0; bare[2] = 0; bare[3] = 1
        System.arraycopy(data, 0, bare, 4, data.size)
        return bare
    }

    /** 发送编码器输出格式中的 SPS/PPS（csd），确保解码端能解码首帧。 */
    private fun sendCsd(format: MediaFormat) {
        val sock = socket ?: return
        val host = targetHost ?: return
        for (key in listOf("csd-0", "csd-1")) {
            try {
                val bb = format.getByteBuffer(key) ?: continue
                val data = ByteArray(bb.remaining())
                bb.duplicate().get(data)
                val annexB = toAnnexB(data)
                if (annexB.isNotEmpty()) {
                    sendAnnexB(annexB, annexB.size, sock, host)
                }
            } catch (_: Exception) {
            }
        }
    }

    private fun sendAnnexB(data: ByteArray, len: Int, sock: DatagramSocket, host: InetAddress) {
        val id = nalId++
        // 分片发送
        var offset = 0
        val total = len
        while (offset < total) {
            val chunk = minOf(UDP_MAX_PAYLOAD - 16, total - offset)
            val pkt = ByteBuffer.allocate(16 + chunk).order(ByteOrder.BIG_ENDIAN)
            pkt.putInt(0x50485731)  // "PHW1"
            pkt.putInt(id)
            pkt.putInt(total)
            pkt.putInt(offset)
            pkt.put(data, offset, chunk)
            val dp = DatagramPacket(pkt.array(), pkt.array().size, host, targetPort)
            try { sock.send(dp) } catch (e: Exception) { if (running) Log.e(TAG, "udp send", e) }
            offset += chunk
        }
    }
}
