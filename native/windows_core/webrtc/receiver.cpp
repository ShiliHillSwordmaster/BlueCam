// PhoneWebcam libwebrtc 接收核心：
//   1) UDP 广播自动发现手机（9090）
//   2) WinHTTP WebSocket 连接手机信令服务器 (8123)
//   3) libwebrtc PeerConnection 作为 answer 方接收视频流
//   4) OnFrame 回调把 I420 转 NV12，写入共享内存供 DirectShow 过滤器读取
//   5) 托盘常驻 + 断线自动重连
//
// 用法：phonewebcam_receiver.exe [手机IP] [port]
//       不指定 IP 时启用 UDP 自动发现
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
}

#include "../filter/shared_frame_memory.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "avcodec.lib")
#pragma comment(lib, "avutil.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

// 前向声明（定义在文件下方「全局状态」区）
extern std::atomic<bool> g_running;
extern std::atomic<bool> g_mirror;
extern std::atomic<int> g_target_w;
extern std::atomic<int> g_target_h;

// ---- 简易 JSON 取值（避免引入第三方 JSON 库）----
static bool ExtractJsonString(const std::string& json, const std::string& key,
                              std::string& out) {
  std::string pat = "\"" + key + "\":\"";
  size_t start = json.find(pat);
  if (start == std::string::npos) return false;
  start += pat.size();
  out.clear();
  for (size_t i = start; i < json.size(); i++) {
    char c = json[i];
    if (c == '\\' && i + 1 < json.size()) {
      char n = json[i + 1];
      switch (n) {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        default: out += n; break;
      }
      i++;
    } else if (c == '"') {
      break;
    } else {
      out += c;
    }
  }
  return true;
}

static bool ExtractJsonInt(const std::string& json, const std::string& key,
                           int& out) {
  std::string pat = "\"" + key + "\":";
  size_t start = json.find(pat);
  if (start == std::string::npos) return false;
  start += pat.size();
  out = atoi(json.c_str() + start);
  return true;
}

static bool ExtractJsonType(const std::string& json, std::string& out) {
  return ExtractJsonString(json, "type", out);
}

// JSON 字符串转义（SDP/candidate 含 CR LF 等控制字符，必须转义后才能拼 JSON）
static std::string JsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

// ---- 帧接收器：I420 -> 旋转/镜像 -> 缩放 -> NV12 -> 共享内存 + DirectShow 过滤器 ----
// 目标分辨率（托盘可切换，默认 1080p），定义见文件下方「全局状态」区。

// 逆时针旋转 90° + 垂直镜像（I420）。输入 w x h，输出 h x w。
static void Rotate90CCW_Mirror(const uint8_t* sy, const uint8_t* su,
                               const uint8_t* sv, int w, int h, int ssy,
                               int ssu, int ssv, std::vector<uint8_t>& dy,
                               std::vector<uint8_t>& du,
                               std::vector<uint8_t>& dv) {
  int ow = h, oh = w;
  dy.assign((size_t)ow * oh, 0);
  du.assign((size_t)(ow / 2) * (oh / 2), 0);
  dv.assign((size_t)(ow / 2) * (oh / 2), 0);

  // Y：先逆时针 90°（tmp），再垂直镜像（dy）
  std::vector<uint8_t> tmp((size_t)ow * oh);
  for (int sy2 = 0; sy2 < h; sy2++) {
    for (int sx = 0; sx < w; sx++) {
      int dx = sy2;
      int dy2 = w - 1 - sx;
      tmp[(size_t)dy2 * ow + dx] = sy[(size_t)sy2 * ssy + sx];
    }
  }
  for (int y = 0; y < oh; y++) {
    for (int x = 0; x < ow; x++) {
      dy[(size_t)y * ow + x] = tmp[(size_t)(oh - 1 - y) * ow + x];
    }
  }

  // U/V：尺寸 w/2 x h/2
  int uw = w / 2, uh = h / 2;
  int uow = h / 2, uoh = w / 2;
  std::vector<uint8_t> utmp((size_t)uow * uoh);
  std::vector<uint8_t> vtmp((size_t)uow * uoh);
  for (int sy2 = 0; sy2 < uh; sy2++) {
    for (int sx = 0; sx < uw; sx++) {
      int dx = sy2;
      int dy2 = uw - 1 - sx;
      utmp[(size_t)dy2 * uow + dx] = su[(size_t)sy2 * ssu + sx];
      vtmp[(size_t)dy2 * uow + dx] = sv[(size_t)sy2 * ssv + sx];
    }
  }
  for (int y = 0; y < uoh; y++) {
    for (int x = 0; x < uow; x++) {
      du[(size_t)y * uow + x] = utmp[(size_t)(uoh - 1 - y) * uow + x];
      dv[(size_t)y * uow + x] = vtmp[(size_t)(uoh - 1 - y) * uow + x];
    }
  }
}

// 等比缩放 I420 到目标尺寸（居中 + 黑边），逐像素最近邻，避免越界/色度错位。
static void ScaleLetterboxI420(const uint8_t* sy, const uint8_t* su,
                               const uint8_t* sv, int sw, int sh, uint8_t* dy,
                               uint8_t* du, uint8_t* dv, int tw, int th) {
  // 填充黑（Y=16, U=V=128）
  memset(dy, 16, tw * th);
  memset(du, 128, tw * th / 4);
  memset(dv, 128, tw * th / 4);

  int dw, dh;
  if (sw * th >= sh * tw) {
    dw = tw;
    dh = sh * tw / sw;
  } else {
    dh = th;
    dw = sw * th / sh;
  }
  dw &= ~1;  // 偶数对齐（色度采样）
  dh &= ~1;
  if (dw <= 0 || dh <= 0) return;
  int ox = ((tw - dw) / 2) & ~1;
  int oy = ((th - dh) / 2) & ~1;

  // Y：逐像素最近邻
  for (int y = 0; y < dh; y++) {
    int src_y = y * sh / dh;
    const uint8_t* src_row = sy + (size_t)src_y * sw;
    uint8_t* dst_row = dy + (size_t)(oy + y) * tw + ox;
    for (int x = 0; x < dw; x++) {
      dst_row[x] = src_row[x * sw / dw];
    }
  }
  // U/V：逐像素最近邻
  int sw2 = sw / 2, sh2 = sh / 2;
  int dw2 = dw / 2, dh2 = dh / 2;
  for (int y = 0; y < dh2; y++) {
    int src_y = y * sh2 / dh2;
    const uint8_t* su_row = su + (size_t)src_y * sw2;
    const uint8_t* sv_row = sv + (size_t)src_y * sw2;
    uint8_t* du_row = du + (size_t)(oy / 2 + y) * (tw / 2) + ox / 2;
    uint8_t* dv_row = dv + (size_t)(oy / 2 + y) * (tw / 2) + ox / 2;
    for (int x = 0; x < dw2; x++) {
      int src_x = x * sw2 / dw2;
      du_row[x] = su_row[src_x];
      dv_row[x] = sv_row[src_x];
    }
  }
}

// 水平镜像 I420（就地）。
static void MirrorI420Horiz(uint8_t* y, uint8_t* u, uint8_t* v, int tw,
                            int th) {
  // Y 平面每行左右翻转
  for (int row = 0; row < th; row++) {
    uint8_t* p = y + (size_t)row * tw;
    for (int x = 0; x < tw / 2; x++) {
      std::swap(p[x], p[tw - 1 - x]);
    }
  }
  // U/V 平面每行左右翻转
  for (int row = 0; row < th / 2; row++) {
    uint8_t* pu = u + (size_t)row * (tw / 2);
    uint8_t* pv = v + (size_t)row * (tw / 2);
    for (int x = 0; x < tw / 4; x++) {
      std::swap(pu[x], pu[tw / 2 - 1 - x]);
      std::swap(pv[x], pv[tw / 2 - 1 - x]);
    }
  }
}

// ---- FFmpeg H.264 解码器 ----
class H264Decoder {
 public:
  bool Init() {
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
      printf("[ff] H.264 decoder not found\n");
      return false;
    }
    ctx_ = avcodec_alloc_context3(codec);
    if (!ctx_) return false;
    ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx_->thread_count = 2;
    if (avcodec_open2(ctx_, codec, nullptr) < 0) {
      printf("[ff] decoder open failed\n");
      return false;
    }
    pkt_ = av_packet_alloc();
    frame_ = av_frame_alloc();
    return true;
  }

  // 输入 Annex-B H.264 数据，解码出一帧则返回 true 并设置 out。
  bool Decode(const uint8_t* data, int size, AVFrame** out) {
    pkt_->data = const_cast<uint8_t*>(data);
    pkt_->size = size;
    if (avcodec_send_packet(ctx_, pkt_) < 0) return false;
    if (avcodec_receive_frame(ctx_, frame_) == 0) {
      *out = frame_;
      return true;
    }
    return false;
  }

  void Close() {
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
    if (ctx_) avcodec_free_context(&ctx_);
  }

 private:
  AVCodecContext* ctx_ = nullptr;
  AVPacket* pkt_ = nullptr;
  AVFrame* frame_ = nullptr;
};

// ---- 解码帧 -> 旋转/镜像/letterbox -> NV12 -> 共享内存 ----
void ProcessFrame(AVFrame* frame, FrameWriter& writer, int64_t* frameCount) {
  int w = frame->width;
  int h = frame->height;
  if (w <= 0 || h <= 0) return;
  const uint8_t* y = frame->data[0];
  const uint8_t* u = frame->data[1];
  const uint8_t* v = frame->data[2];
  int sy = frame->linesize[0];
  int su = frame->linesize[1];
  int sv = frame->linesize[2];
  if (!y || !u || !v) return;

  static int64_t frameNo = 0;
  if (frameNo % 300 == 0) {
    printf("[frame] decoded %dx%d\n", w, h);
  }
  frameNo++;

  // 逆时针旋转 90° + 垂直镜像（竖屏正立）
  std::vector<uint8_t> ry, ru, rv;
  Rotate90CCW_Mirror(y, u, v, w, h, sy, su, sv, ry, ru, rv);
  int rw = h, rh = w;  // 旋转后尺寸

  int tw = g_target_w.load();
  int th = g_target_h.load();

  // 等比缩放 + 黑边到目标分辨率（I420 平面）
  std::vector<uint8_t> ly(tw * th);
  std::vector<uint8_t> lu(tw * th / 4);
  std::vector<uint8_t> lv(tw * th / 4);
  ScaleLetterboxI420(ry.data(), ru.data(), rv.data(), rw, rh, ly.data(),
                     lu.data(), lv.data(), tw, th);

  // 托盘「镜像画面」开关：手动左右镜像
  if (g_mirror) {
    MirrorI420Horiz(ly.data(), lu.data(), lv.data(), tw, th);
  }

  // I420 -> NV12
  std::vector<uint8_t> nv12(tw * th * 3 / 2);
  memcpy(nv12.data(), ly.data(), tw * th);
  uint8_t* uv = nv12.data() + tw * th;
  for (int row = 0; row < th / 2; row++) {
    for (int col = 0; col < tw / 2; col++) {
      *uv++ = lu[row * (tw / 2) + col];
      *uv++ = lv[row * (tw / 2) + col];
    }
  }

  // 写入共享内存（供 DirectShow 过滤器在独立进程读取）
  writer.Write(tw, th, nv12.data(), (uint32_t)nv12.size());

  int64_t n = (*frameCount)++;
  if (n % 30 == 0) {
    printf("[frame] #%lld %dx%d -> shared memory\n", (long long)n, tw, th);
  }
}

// UDP 分片重组缓冲
struct Reassembly {
  int total = 0;
  int received = 0;
  std::vector<uint8_t> data;
  std::vector<uint8_t> got;  // 每 128 字节一标记，粗略去重，支持乱序
};

// ---- UDP 接收 + FFmpeg 解码线程 ----
void UdpDecoderThread() {
  H264Decoder decoder;
  if (!decoder.Init()) return;

  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(5000);
  addr.sin_addr.s_addr = INADDR_ANY;
  if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0) {
    printf("[udp] bind 5000 failed\n");
    closesocket(s);
    return;
  }
  printf("[udp] listening on 5000\n");

  FrameWriter writer;
  int64_t frameCount = 0;
  std::map<int, Reassembly> pending;
  char buf[65536];

  while (g_running) {
    int n = recvfrom(s, buf, sizeof(buf), 0, nullptr, nullptr);
    if (n < 16) continue;
    // 头：magic(4) id(4) total(4) offset(4)，大端
    uint32_t magic = ntohl(*(uint32_t*)(buf));
    if (magic != 0x50485731) continue;  // "PHW1"
    int id = (int)ntohl(*(uint32_t*)(buf + 4));
    int total = (int)ntohl(*(uint32_t*)(buf + 8));
    int offset = (int)ntohl(*(uint32_t*)(buf + 12));
    int payload = n - 16;

    Reassembly& r = pending[id];
    if (r.data.empty()) {
      r.total = total;
      r.data.resize(total);
      r.got.assign((total + 127) / 128, 0);
    }
    if (offset + payload <= total && total > 0) {
      int chunk = offset / 128;
      if (!r.got[chunk]) {
        memcpy(r.data.data() + offset, buf + 16, payload);
        r.got[chunk] = 1;
        r.received += payload;
      }
    }
    if (total > 0 && r.received >= r.total) {
      // 诊断：打印前 12 个包的 NAL 类型（7=SPS, 8=PPS, 5=IDR, 1=非IDR）
      static int diag = 0;
      if (diag < 12) {
        printf("[udp] id=%d total=%d:", id, total);
        int pos = 0;
        while (pos + 3 <= total) {
          if (r.data[pos] == 0 && r.data[pos + 1] == 0 && r.data[pos + 2] == 1) {
            printf(" NAL%d", r.data[pos + 3] & 0x1F);
            pos += 4;
          } else if (pos + 4 <= total && r.data[pos] == 0 && r.data[pos + 1] == 0 &&
                     r.data[pos + 2] == 0 && r.data[pos + 3] == 1) {
            printf(" NAL%d", r.data[pos + 4] & 0x1F);
            pos += 5;
          } else {
            pos++;
          }
        }
        printf("\n");
        diag++;
      }
      AVFrame* frame = nullptr;
      if (decoder.Decode(r.data.data(), r.total, &frame)) {
        ProcessFrame(frame, writer, &frameCount);
      }
      pending.erase(id);
    }
    if (pending.size() > 64) pending.clear();  // 防泄漏
  }
  closesocket(s);
  decoder.Close();
}

// ---- WinHTTP WebSocket 客户端 ----
class WsClient {
 public:
  ~WsClient() { Close(); }

  bool Connect(const std::wstring& host, int port) {
    session_ = WinHttpOpen(L"PhoneWebcam/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_) return false;
    conn_ = WinHttpConnect(session_, host.c_str(), port, 0);
    if (!conn_) return false;
    req_ = WinHttpOpenRequest(conn_, L"GET", L"/", NULL, NULL, NULL, 0);
    if (!req_) return false;
    if (!WinHttpSetOption(req_, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0))
      return false;
    if (!WinHttpSendRequest(req_, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
      return false;
    if (!WinHttpReceiveResponse(req_, NULL)) return false;
    ws_ = WinHttpWebSocketCompleteUpgrade(req_, NULL);
    return ws_ != NULL;
  }

  bool Send(const std::string& text) {
    if (!ws_) return false;
    DWORD err = WinHttpWebSocketSend(ws_, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                     (void*)text.data(), (DWORD)text.size());
    return err == ERROR_SUCCESS;
  }

  // 阻塞接收一条消息，返回 false 表示连接关闭或超时。
  bool Receive(std::string& out) {
    if (!ws_) return false;
    char buf[65536];
    DWORD bytes = 0;
    WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
    DWORD err = WinHttpWebSocketReceive(ws_, buf, sizeof(buf), &bytes, &type);
    if (err != ERROR_SUCCESS) {
      last_error_ = err;
      if (err != ERROR_WINHTTP_TIMEOUT) {
        printf("[ws] receive failed: %lu (0x%lx)\n", err, err);
      }
      return false;
    }
    if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
      printf("[ws] close frame received\n");
      return false;
    }
    out.assign(buf, bytes);
    return true;
  }

  DWORD LastError() const { return last_error_; }

  void Close() {
    if (ws_) {
      WinHttpWebSocketClose(ws_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
      ws_ = NULL;
    }
    if (req_) { WinHttpCloseHandle(req_); req_ = NULL; }
    if (conn_) { WinHttpCloseHandle(conn_); conn_ = NULL; }
    if (session_) { WinHttpCloseHandle(session_); session_ = NULL; }
  }

 private:
  HINTERNET session_ = NULL;
  HINTERNET conn_ = NULL;
  HINTERNET req_ = NULL;
  HINTERNET ws_ = NULL;
  DWORD last_error_ = 0;
};

// ---- 全局状态 ----
std::atomic<bool> g_running{true};
std::atomic<bool> g_mirror{false};  // 托盘「镜像画面」开关：手动左右镜像
std::atomic<int> g_target_w{1920};  // 目标分辨率（托盘可切换）
std::atomic<int> g_target_h{1080};
std::atomic<bool> g_resolution_dirty{false};  // 分辨率变更待通知手机
std::wstring g_fixed_host;   // 命令行指定 IP（空 = 自动发现）
std::wstring g_discovered;   // UDP 发现的 IP
std::mutex g_discovered_mutex;
int g_port = 8123;

// 当前活跃的 WebSocket 连接（WorkerThread 设置/清除，窗口线程用于即时发送分辨率请求）
std::mutex g_ws_mutex;
WsClient* g_active_ws = nullptr;
std::atomic<uint32_t> g_consumer_state{0};  // 缓存的 consumer_active 状态

#define IDM_EXIT 1001
#define IDM_MIRROR 1002
#define IDM_RES_720P 1003
#define IDM_RES_1080P 1004
#define WM_TRAYICON (WM_USER + 1)
HWND g_hwnd = nullptr;
NOTIFYICONDATAW g_nid{};

// 若分辨率有变更，通过当前连接即时通知手机端重新采集
void SendResolutionIfDirty() {
  if (!g_resolution_dirty.exchange(false)) return;
  std::lock_guard<std::mutex> lock(g_ws_mutex);
  if (g_active_ws) {
    std::string resMsg =
        "{\"type\":\"resolution\",\"width\":" + std::to_string(g_target_w.load()) +
        ",\"height\":" + std::to_string(g_target_h.load()) + "}";
    g_active_ws->Send(resMsg);
    printf("[sig] sent resolution request %s\n", resMsg.c_str());
  } else {
    g_resolution_dirty = true;  // 尚未连接，待 RunSession 连接后发送
  }
}

// 通知手机端当前摄像头开关状态（consumer_active）
void SendCameraState(uint32_t active) {
  std::lock_guard<std::mutex> lock(g_ws_mutex);
  if (g_active_ws) {
    std::string msg =
        "{\"type\":\"camera\",\"active\":" +
        std::string(active ? "true" : "false") + "}";
    g_active_ws->Send(msg);
    printf("[cam] consumer %s -> phone\n", active ? "on" : "off");
  }
}

void ShowTrayMenu() {
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING | (g_mirror ? MF_CHECKED : MF_UNCHECKED),
              IDM_MIRROR, L"镜像画面");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  // 分辨率子菜单
  HMENU resMenu = CreatePopupMenu();
  AppendMenuW(resMenu,
              MF_STRING | (g_target_w == 1280 ? MF_CHECKED : MF_UNCHECKED),
              IDM_RES_720P, L"1280x720");
  AppendMenuW(resMenu,
              MF_STRING | (g_target_w == 1920 ? MF_CHECKED : MF_UNCHECKED),
              IDM_RES_1080P, L"1920x1080");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)resMenu, L"分辨率");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");
  POINT pt;
  GetCursorPos(&pt);
  SetForegroundWindow(g_hwnd);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_hwnd,
                 nullptr);
  DestroyMenu(menu);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TRAYICON:
      if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP) {
        ShowTrayMenu();
      }
      return 0;
    case WM_COMMAND:
      if (LOWORD(wp) == IDM_MIRROR) {
        g_mirror = !g_mirror;
        printf("[tray] mirror %s\n", g_mirror ? "ON" : "OFF");
        return 0;
      }
      if (LOWORD(wp) == IDM_RES_720P) {
        g_target_w = 1280;
        g_target_h = 720;
        g_resolution_dirty = true;
        printf("[tray] resolution -> 1280x720\n");
        SendResolutionIfDirty();
        return 0;
      }
      if (LOWORD(wp) == IDM_RES_1080P) {
        g_target_w = 1920;
        g_target_h = 1080;
        g_resolution_dirty = true;
        printf("[tray] resolution -> 1920x1080\n");
        SendResolutionIfDirty();
        return 0;
      }
      if (LOWORD(wp) == IDM_EXIT) {
        g_running = false;
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
      }
      return 0;
    case WM_DESTROY:
      Shell_NotifyIconW(NIM_DELETE, &g_nid);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// UDP 发现线程：监听 9090，接收 "PhoneWebcam|IP:port" 广播
void DiscoveryThread() {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s == INVALID_SOCKET) return;
  BOOL reuse = TRUE;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(9090);
  addr.sin_addr.s_addr = INADDR_ANY;
  if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0) {
    closesocket(s);
    return;
  }
  char buf[256];
  while (g_running) {
    sockaddr_in from{};
    int flen = sizeof(from);
    int n = recvfrom(s, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &flen);
    if (n <= 0) continue;
    buf[n] = 0;
    std::string msg(buf);
    if (msg.rfind("PhoneWebcam|", 0) != 0) continue;
    std::string rest = msg.substr(12);  // strlen("PhoneWebcam|")
    size_t colon = rest.rfind(':');
    if (colon == std::string::npos) continue;
    std::string ip = rest.substr(0, colon);
    int port = atoi(rest.c_str() + colon + 1);
    std::lock_guard<std::mutex> lock(g_discovered_mutex);
    std::wstring wip(ip.begin(), ip.end());
    if (wip != g_discovered) {
      g_discovered = wip;
      if (port > 0) g_port = port;
      printf("[discover] phone found: %s:%d\n", ip.c_str(), g_port);
    }
  }
  closesocket(s);
}

// 一次会话：连接信令 + 接收视频。返回后由外层决定是否重连。
// 一次信令会话：连接手机 WebSocket，维持连接（下行发送分辨率/摄像头状态）。
bool RunSession(const std::wstring& host, int port) {
  WsClient ws;
  if (!ws.Connect(host, port)) return false;
  printf("[conn] signaling connected to %ls:%d\n", host.c_str(), port);

  // 注册当前活跃连接，供托盘切换分辨率时即时通知手机
  {
    std::lock_guard<std::mutex> lock(g_ws_mutex);
    g_active_ws = &ws;
  }
  SendResolutionIfDirty();
  // 主动同步当前摄像头开关状态（防止连接建立前软件已打开摄像头导致消息丢失）
  SendCameraState(g_consumer_state.load());

  std::string msg;
  while (ws.Receive(msg)) {
    // 新架构下视频走 UDP，信令仅用于下行控制（receiver -> 手机），忽略上行消息
  }
  printf("[conn] signaling closed\n");
  {
    std::lock_guard<std::mutex> lock(g_ws_mutex);
    if (g_active_ws == &ws) g_active_ws = nullptr;
  }
  return true;
}

// 工作线程：信令断线自动重连循环
void WorkerThread() {
  while (g_running) {
    std::wstring host;
    if (!g_fixed_host.empty()) {
      host = g_fixed_host;
    } else {
      std::lock_guard<std::mutex> lock(g_discovered_mutex);
      host = g_discovered;
    }
    if (host.empty()) {
      printf("[conn] waiting for phone discovery...\n");
      Sleep(2000);
      continue;
    }
    RunSession(host, g_port);
    if (!g_running) break;
    printf("[conn] reconnect in 3s...\n");
    Sleep(3000);
  }
}

// 监控共享内存的 consumer_active 标志（filter 设置），变化时通知手机开关摄像头。
void ConsumerMonitorThread() {
  uint32_t last = 0;
  while (g_running) {
    FrameReader reader;  // 每次重建以等待共享内存出现
    uint32_t cur = 0;
    if (reader.valid()) {
      cur = reader.GetConsumerActive();
    }
    g_consumer_state = cur;
    if (cur != last) {
      last = cur;
      SendCameraState(cur);
    }
    Sleep(300);
  }
}

int wmain(int argc, wchar_t* argv[]) {
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc > 1) g_fixed_host = argv[1];
  if (argc > 2) g_port = _wtoi(argv[2]);
  printf("PhoneWebcam receiver started (port %d)\n", g_port);

  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);

  // 隐藏窗口 + 托盘图标
  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"PhoneWebcamReceiver";
  RegisterClassW(&wc);
  g_hwnd = CreateWindowW(L"PhoneWebcamReceiver", L"PhoneWebcam", 0, 0, 0, 0, 0,
                         nullptr, nullptr, wc.hInstance, nullptr);

  g_nid.cbSize = sizeof(g_nid);
  g_nid.hWnd = g_hwnd;
  g_nid.uID = 1;
  g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  g_nid.uCallbackMessage = WM_TRAYICON;
  g_nid.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION
  wcscpy_s(g_nid.szTip, L"PhoneWebcam 手机摄像头");
  Shell_NotifyIconW(NIM_ADD, &g_nid);
  printf("[tray] icon added (right-click to exit)\n");

  std::thread discovery(DiscoveryThread);
  std::thread worker(WorkerThread);
  std::thread udpDec(UdpDecoderThread);
  std::thread consumerMon(ConsumerMonitorThread);

  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0)) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }

  g_running = false;
  // 后台线程阻塞在 recvfrom / WinHTTP receive，退出时随进程终止
  discovery.detach();
  worker.detach();
  udpDec.detach();
  consumerMon.detach();
  WSACleanup();
  printf("receiver exited\n");
  return 0;
}
