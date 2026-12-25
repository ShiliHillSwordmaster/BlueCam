// 虚拟摄像头 DirectShow 源过滤器 —— 实现（基于 DirectShow BaseClasses）。
//
// 编译依赖：strmbase.lib（见 build_strmbase.bat）+ Windows SDK (strmif.h/uuids.h)。
// 注册：regsvr32 webcam_filter.dll（管理员）后，摄像头枚举中会出现
//       "PhoneWebcam Camera"。

#include <initguid.h>
#include <mutex>
#include <new>
#include <cstdio>
#include <cstring>
#include <cstdarg>

#include "webcam_filter.h"

// 调试日志（格式协商诊断用），写入 %TEMP%\bluecam_filter.log
static void PwLog(const char* fmt, ...) {
  static FILE* f = nullptr;
  if (f == nullptr) {
    char path[MAX_PATH] = {0};
    if (GetTempPathA(MAX_PATH, path)) {
      strcat_s(path, "bluecam_filter.log");
      fopen_s(&f, path, "a");
    }
  }
  if (f == nullptr) return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fflush(f);
}

// 生成正确的黑色 NV12 帧（Y=16, U=V=128），避免全 0 帧被解码为绿色。
static std::vector<uint8_t> MakeBlackNv12(int width, int height) {
  size_t ySize = (size_t)width * height;
  std::vector<uint8_t> f(ySize * 3 / 2);
  memset(f.data(), 16, ySize);               // Y = 16（黑电平）
  memset(f.data() + ySize, 128, ySize / 2);  // UV = 128（中性色度）
  return f;
}

// NV12 -> YUY2 转换（YUY2：每像素 2 字节，Y0 U Y1 V，水平像素对共享 U/V）。
static void Nv12ToYuy2(const uint8_t* nv12, int w, int h, uint8_t* yuy2) {
  const uint8_t* Y = nv12;
  const uint8_t* UV = nv12 + (size_t)w * h;
  for (int y = 0; y < h; y++) {
    const uint8_t* yRow = Y + (size_t)y * w;
    const uint8_t* uvRow = UV + (size_t)(y / 2) * w;
    uint8_t* dst = yuy2 + (size_t)y * w * 2;
    for (int x = 0; x < w; x += 2) {
      uint8_t u = uvRow[x];
      uint8_t v = uvRow[x + 1];
      dst[x * 2] = yRow[x];
      dst[x * 2 + 1] = u;
      dst[x * 2 + 2] = yRow[x + 1];
      dst[x * 2 + 3] = v;
    }
  }
}

// ---- 输出 Pin ----

CWebcamStream::CWebcamStream(HRESULT* phr, CWebcamSource* parent)
    : CSourceStream(NAME("PhoneWebcam Pin"), phr, parent, L"Output"),
      frame_width_(1920),
      frame_height_(1080) {}

CWebcamStream::~CWebcamStream() {}

// 辅助：填充 NV12 或 YUY2 的 FORMAT_VideoInfo 媒体类型。
static HRESULT FillVideoType(CMediaType* mt, const GUID& subtype, int w,
                             int h) {
  VIDEOINFOHEADER* vih =
      (VIDEOINFOHEADER*)mt->AllocFormatBuffer(sizeof(VIDEOINFOHEADER));
  if (vih == nullptr) return E_OUTOFMEMORY;
  ZeroMemory(vih, sizeof(VIDEOINFOHEADER));
  vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  vih->bmiHeader.biWidth = w;
  vih->bmiHeader.biHeight = h;
  vih->bmiHeader.biPlanes = 1;
  if (subtype == MEDIASUBTYPE_NV12) {
    vih->bmiHeader.biBitCount = 12;  // NV12 = 12 bit/pixel
    vih->bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
    vih->bmiHeader.biSizeImage = w * h * 3 / 2;
  } else {  // YUY2
    vih->bmiHeader.biBitCount = 16;  // YUY2 = 16 bit/pixel
    vih->bmiHeader.biCompression = MAKEFOURCC('Y', 'U', 'Y', '2');
    vih->bmiHeader.biSizeImage = w * h * 2;
  }
  vih->AvgTimePerFrame = 333333;  // ~30fps 提示（实际帧率由推流决定）

  mt->SetType(&MEDIATYPE_Video);
  mt->SetSubtype(&subtype);
  mt->SetFormatType(&FORMAT_VideoInfo);
  mt->SetTemporalCompression(FALSE);
  mt->SetSampleSize(vih->bmiHeader.biSizeImage);
  return S_OK;
}

HRESULT CWebcamStream::GetMediaType(int iPosition, CMediaType* mt) {
  CheckPointer(mt, E_POINTER);
  CAutoLock lock(m_pFilter->pStateLock());
  // 同步共享内存中的当前分辨率（receiver 端可切换）
  int w = 0, h = 0;
  if (shared_reader_.GetCurrentSize(w, h)) {
    frame_width_ = w;
    frame_height_ = h;
  }
  if (iPosition == 0)
    return FillVideoType(mt, MEDIASUBTYPE_NV12, frame_width_, frame_height_);
  if (iPosition == 1)
    return FillVideoType(mt, MEDIASUBTYPE_YUY2, frame_width_, frame_height_);
  return VFW_S_NO_MORE_ITEMS;
}

HRESULT CWebcamStream::CheckMediaType(const CMediaType* mt) {
  CheckPointer(mt, E_POINTER);
  char subtype[16] = "?";
  if (mt->subtype == MEDIASUBTYPE_NV12) strcpy_s(subtype, "NV12");
  else if (mt->subtype == MEDIASUBTYPE_YUY2) strcpy_s(subtype, "YUY2");
  else if (mt->subtype == MEDIASUBTYPE_RGB24) strcpy_s(subtype, "RGB24");
  else if (mt->subtype == MEDIASUBTYPE_RGB32) strcpy_s(subtype, "RGB32");
  else if (mt->subtype == MEDIASUBTYPE_MJPG) strcpy_s(subtype, "MJPG");
  // 接受 NV12（原生）和 YUY2（转换输出），避免误选其他格式导致花屏。
  bool ok = (mt->majortype == MEDIATYPE_Video &&
             (mt->subtype == MEDIASUBTYPE_NV12 || mt->subtype == MEDIASUBTYPE_YUY2));
  PwLog("CheckMediaType subtype=%s -> %s\n", subtype, ok ? "S_OK" : "E_INVALIDARG");
  return ok ? S_OK : E_INVALIDARG;
}

HRESULT CWebcamStream::SetMediaType(const CMediaType* mt) {
  if (mt != nullptr) {
    char subtype[16] = "?";
    if (mt->subtype == MEDIASUBTYPE_NV12) strcpy_s(subtype, "NV12");
    else if (mt->subtype == MEDIASUBTYPE_YUY2) strcpy_s(subtype, "YUY2");
    else if (mt->subtype == MEDIASUBTYPE_RGB24) strcpy_s(subtype, "RGB24");
    else if (mt->subtype == MEDIASUBTYPE_RGB32) strcpy_s(subtype, "RGB32");
    else if (mt->subtype == MEDIASUBTYPE_MJPG) strcpy_s(subtype, "MJPG");
    int w = 0, h = 0;
    if (mt->formattype == FORMAT_VideoInfo && mt->pbFormat &&
        mt->cbFormat >= sizeof(VIDEOINFOHEADER)) {
      VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)mt->pbFormat;
      w = vih->bmiHeader.biWidth;
      h = vih->bmiHeader.biHeight;
    }
    if (w > 0 && h > 0) {
      frame_width_ = w;
      frame_height_ = h;
    }
    PwLog("SetMediaType subtype=%s %dx%d\n", subtype, w, h);
  }
  return CSourceStream::SetMediaType(mt);
}

HRESULT CWebcamStream::Active() {
  HRESULT hr = CSourceStream::Active();
  if (SUCCEEDED(hr)) {
    shared_reader_.SetConsumerActive(1);
    PwLog("pin active -> consumer on\n");
  }
  return hr;
}

HRESULT CWebcamStream::Inactive() {
  shared_reader_.SetConsumerActive(0);
  PwLog("pin inactive -> consumer off\n");
  return CSourceStream::Inactive();
}

HRESULT CWebcamStream::DecideBufferSize(IMemAllocator* alloc,
                                        ALLOCATOR_PROPERTIES* props) {
  CheckPointer(alloc, E_POINTER);
  CheckPointer(props, E_POINTER);
  CAutoLock lock(m_pFilter->pStateLock());

  props->cBuffers = 2;
  // YUY2 帧比 NV12 大（w*h*2 vs w*h*3/2），按较大者分配以兼容两种格式。
  props->cbBuffer = frame_width_ * frame_height_ * 2;
  props->cbAlign = 1;
  props->cbPrefix = 0;

  ALLOCATOR_PROPERTIES actual;
  HRESULT hr = alloc->SetProperties(props, &actual);
  if (FAILED(hr)) return hr;
  if (actual.cbBuffer < props->cbBuffer) return E_FAIL;
  return S_OK;
}

HRESULT CWebcamStream::FillBuffer(IMediaSample* sample) {
  CheckPointer(sample, E_POINTER);

  const int w = frame_width_;
  const int h = frame_height_;
  const size_t frameSize = (size_t)w * h * 3 / 2;

  // 尝试从共享内存读新帧（更新缓存）。首帧前阻塞等待更久，避免软件在摄像头预热期看到黑帧判定"无视频流"。
  if (shared_reader_.valid()) {
    int sw = 0, sh = 0;
    std::vector<uint8_t> newFrame;
    DWORD timeout = last_frame_.empty() ? 5000 : 33;
    if (shared_reader_.Read(newFrame, sw, sh, last_seq_, timeout)) {
      if (newFrame.size() == frameSize) {
        last_frame_ = std::move(newFrame);
      } else {
        // 共享内存帧尺寸与协商格式不一致（分辨率切换后应用未重连）：暂清空缓存
        last_frame_.clear();
      }
    }
  }

  // 进程内队列兜底（测试注入用）。
  if (last_frame_.size() != frameSize) {
    std::vector<uint8_t> q;
    if (queue_.Pop(q, 5) && q.size() == frameSize) {
      last_frame_ = std::move(q);
    }
  }

  BYTE* data = nullptr;
  HRESULT hr = sample->GetPointer(&data);
  if (FAILED(hr)) return hr;
  long size = sample->GetSize();

  const bool wantYuy2 = (m_mt.subtype == MEDIASUBTYPE_YUY2);
  const size_t outSize = wantYuy2 ? ((size_t)w * h * 2) : frameSize;
  if (size < (long)outSize) return E_FAIL;

  if (last_frame_.size() == frameSize) {
    if (wantYuy2) {
      Nv12ToYuy2(last_frame_.data(), w, h, data);
    } else {
      CopyMemory(data, last_frame_.data(), frameSize);
    }
  } else {
    // 首帧尚无数据：输出标准黑帧
    if (wantYuy2) {
      std::vector<uint8_t> black = MakeBlackNv12(w, h);
      Nv12ToYuy2(black.data(), w, h, data);
    } else {
      std::vector<uint8_t> black = MakeBlackNv12(w, h);
      CopyMemory(data, black.data(), frameSize);
    }
  }
  sample->SetActualDataLength((long)outSize);
  sample->SetSyncPoint(TRUE);
  return S_OK;
}

// IKsPropertySet：声明为采集 Pin（PIN_CATEGORY_CAPTURE）。
HRESULT CWebcamStream::Set(REFGUID guidPropSet, DWORD dwPropID,
                           LPVOID pInstanceData, DWORD cbInstanceData,
                           LPVOID pPropData, DWORD cbPropData) {
  return E_PROP_SET_UNSUPPORTED;
}

HRESULT CWebcamStream::Get(REFGUID guidPropSet, DWORD dwPropID,
                           LPVOID pInstanceData, DWORD cbInstanceData,
                           LPVOID pPropData, DWORD cbPropData,
                           DWORD* pcbReturned) {
  if (guidPropSet == AMPROPSETID_Pin && dwPropID == AMPROPERTY_PIN_CATEGORY &&
      pPropData) {
    *(GUID*)pPropData = PIN_CATEGORY_CAPTURE;
    if (pcbReturned) *pcbReturned = sizeof(GUID);
    return S_OK;
  }
  return E_PROP_SET_UNSUPPORTED;
}

HRESULT CWebcamStream::QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                                      DWORD* pTypeSupport) {
  if (guidPropSet == AMPROPSETID_Pin && dwPropID == AMPROPERTY_PIN_CATEGORY &&
      pTypeSupport) {
    *pTypeSupport = KSPROPERTY_SUPPORT_GET;
    return S_OK;
  }
  return E_PROP_SET_UNSUPPORTED;
}

void CWebcamStream::SetFormat(int width, int height) {
  CAutoLock lock(m_pFilter->pStateLock());
  frame_width_ = width;
  frame_height_ = height;
}

// ---- IAMStreamConfig 实现（标准摄像头格式协商）----

namespace {
// 分配一个 NV12 FORMAT_VideoInfo 媒体类型（调用者用 DeleteMediaType 释放）。
AM_MEDIA_TYPE* AllocNv12MediaType(int width, int height) {
  AM_MEDIA_TYPE* pmt =
      (AM_MEDIA_TYPE*)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
  if (pmt == nullptr) return nullptr;
  ZeroMemory(pmt, sizeof(AM_MEDIA_TYPE));
  pmt->majortype = MEDIATYPE_Video;
  pmt->subtype = MEDIASUBTYPE_NV12;
  pmt->bFixedSizeSamples = TRUE;
  pmt->bTemporalCompression = FALSE;
  pmt->lSampleSize = (ULONG)width * height * 3 / 2;
  pmt->formattype = FORMAT_VideoInfo;
  pmt->pUnk = nullptr;
  pmt->cbFormat = sizeof(VIDEOINFOHEADER);
  pmt->pbFormat = (BYTE*)CoTaskMemAlloc(sizeof(VIDEOINFOHEADER));
  if (pmt->pbFormat == nullptr) {
    CoTaskMemFree(pmt);
    return nullptr;
  }
  ZeroMemory(pmt->pbFormat, sizeof(VIDEOINFOHEADER));
  VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)pmt->pbFormat;
  vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  vih->bmiHeader.biWidth = width;
  vih->bmiHeader.biHeight = height;
  vih->bmiHeader.biPlanes = 1;
  vih->bmiHeader.biBitCount = 12;  // NV12 = 12 bit/pixel
  vih->bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
  vih->bmiHeader.biSizeImage = (DWORD)width * height * 3 / 2;
  vih->AvgTimePerFrame = 333333;  // ~30fps
  vih->dwBitRate = (DWORD)width * height * 12 * 30;
  vih->dwBitErrorRate = 0;
  return pmt;
}
}  // namespace

STDMETHODIMP CWebcamStream::SetFormat(AM_MEDIA_TYPE* pmt) {
  if (pmt == nullptr) return E_POINTER;
  if (pmt->formattype != FORMAT_VideoInfo ||
      pmt->cbFormat < sizeof(VIDEOINFOHEADER) || pmt->pbFormat == nullptr) {
    return E_INVALIDARG;
  }
  if (pmt->subtype != MEDIASUBTYPE_NV12 && pmt->subtype != MEDIASUBTYPE_YUY2) {
    return E_INVALIDARG;
  }
  VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)pmt->pbFormat;
  int w = vih->bmiHeader.biWidth;
  int h = vih->bmiHeader.biHeight;
  // 只支持 1280x720 与 1920x1080 两档分辨率
  bool supported = (w == 1280 && h == 720) || (w == 1920 && h == 1080);
  if (!supported) {
    PwLog("SetFormat rejected %dx%d\n", w, h);
    return VFW_E_INVALIDMEDIATYPE;
  }
  CAutoLock lock(m_pFilter->pStateLock());
  frame_width_ = w;
  frame_height_ = h;
  PwLog("SetFormat accepted %dx%d\n", w, h);
  return S_OK;
}

STDMETHODIMP CWebcamStream::GetFormat(AM_MEDIA_TYPE** ppmt) {
  if (ppmt == nullptr) return E_POINTER;
  *ppmt = nullptr;
  CAutoLock lock(m_pFilter->pStateLock());
  // 同步共享内存中的当前分辨率
  int sw = 0, sh = 0;
  if (shared_reader_.GetCurrentSize(sw, sh)) {
    frame_width_ = sw;
    frame_height_ = sh;
  }
  AM_MEDIA_TYPE* pmt = AllocNv12MediaType(frame_width_, frame_height_);
  if (pmt == nullptr) return E_OUTOFMEMORY;
  *ppmt = pmt;
  return S_OK;
}

STDMETHODIMP CWebcamStream::GetNumberOfCapabilities(int* piCount, int* piSize) {
  if (piCount == nullptr || piSize == nullptr) return E_POINTER;
  *piCount = 2;  // NV12 + YUY2
  *piSize = sizeof(VIDEO_STREAM_CONFIG_CAPS);
  return S_OK;
}

STDMETHODIMP CWebcamStream::GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt,
                                          BYTE* pSCC) {
  if (iIndex != 0 && iIndex != 1) return E_INVALIDARG;
  if (ppmt == nullptr || pSCC == nullptr) return E_POINTER;
  *ppmt = nullptr;
  CAutoLock lock(m_pFilter->pStateLock());
  // 同步共享内存中的当前分辨率
  int sw = 0, sh = 0;
  if (shared_reader_.GetCurrentSize(sw, sh)) {
    frame_width_ = sw;
    frame_height_ = sh;
  }
  AM_MEDIA_TYPE* pmt = AllocNv12MediaType(frame_width_, frame_height_);
  if (iIndex == 1 && pmt != nullptr) {
    // 第二个能力：YUY2
    pmt->subtype = MEDIASUBTYPE_YUY2;
    pmt->lSampleSize = (ULONG)frame_width_ * frame_height_ * 2;
    if (pmt->pbFormat) {
      VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)pmt->pbFormat;
      vih->bmiHeader.biBitCount = 16;
      vih->bmiHeader.biCompression = MAKEFOURCC('Y', 'U', 'Y', '2');
      vih->bmiHeader.biSizeImage = (DWORD)frame_width_ * frame_height_ * 2;
    }
  }
  if (pmt == nullptr) return E_OUTOFMEMORY;
  *ppmt = pmt;

  VIDEO_STREAM_CONFIG_CAPS caps;
  ZeroMemory(&caps, sizeof(caps));
  caps.guid = FORMAT_VideoInfo;
  caps.VideoStandard = 0;
  caps.InputSize.cx = frame_width_;
  caps.InputSize.cy = frame_height_;
  caps.MinCroppingSize = caps.InputSize;
  caps.MaxCroppingSize = caps.InputSize;
  caps.CropGranularityX = 1;
  caps.CropGranularityY = 1;
  caps.CropAlignX = 1;
  caps.CropAlignY = 1;
  caps.MinOutputSize = caps.InputSize;
  caps.MaxOutputSize = caps.InputSize;
  caps.OutputGranularityX = 1;
  caps.OutputGranularityY = 1;
  caps.StretchTapsX = 0;
  caps.StretchTapsY = 0;
  caps.ShrinkTapsX = 0;
  caps.ShrinkTapsY = 0;
  caps.MinFrameInterval = 333333;  // ~30fps（100ns 单位）
  caps.MaxFrameInterval = 333333;
  caps.MinBitsPerSecond = (LONG)frame_width_ * frame_height_ * 12 * 30;
  caps.MaxBitsPerSecond = caps.MinBitsPerSecond;
  memcpy(pSCC, &caps, sizeof(caps));
  return S_OK;
}

// ---- 过滤器 ----

CWebcamSource::CWebcamSource(IUnknown* outer, HRESULT* phr)
    : CSource(NAME("PhoneWebcam Source"), outer, CLSID_PhoneWebcam) {
  stream_ = new CWebcamStream(phr, this);
  if (phr != nullptr) {
    *phr = (stream_ != nullptr) ? S_OK : E_OUTOFMEMORY;
  }
}

CWebcamSource::~CWebcamSource() {
  delete stream_;
  stream_ = nullptr;
}

STDMETHODIMP CWebcamSource::NonDelegatingQueryInterface(REFIID riid,
                                                        void** ppv) {
  if (riid == IID_IKsPropertySet) {
    return stream_ ? stream_->NonDelegatingQueryInterface(riid, ppv)
                   : E_NOINTERFACE;
  }
  return CSource::NonDelegatingQueryInterface(riid, ppv);
}

void CWebcamSource::PushFrame(std::vector<uint8_t> frame) {
  if (stream_) stream_->queue()->Push(std::move(frame));
}

void CWebcamSource::SetFormat(int width, int height) {
  if (stream_) stream_->SetFormat(width, height);
}

// ---- COM 工厂与注册 ----

static const WCHAR g_wszName[] = L"PhoneWebcam Camera";

static const AMOVIESETUP_FILTER g_FilterInfo = {
    &CLSID_PhoneWebcam, g_wszName, MERIT_DO_NOT_USE, 0, nullptr};

static CUnknown* WINAPI CreateInstance(LPUNKNOWN pUnk, HRESULT* phr) {
  CWebcamSource* pNewFilter = new CWebcamSource(pUnk, phr);
  if (pNewFilter == nullptr && phr != nullptr) {
    *phr = E_OUTOFMEMORY;
  }
  return pNewFilter;
}

CFactoryTemplate g_Templates[] = {
    {g_wszName, &CLSID_PhoneWebcam, CreateInstance, nullptr, &g_FilterInfo}};
int g_cTemplates = sizeof(g_Templates) / sizeof(g_Templates[0]);

// DllGetClassObject / DllCanUnloadNow 由 strmbase.lib (dllentry.cpp) 提供。
// 但 DllMain 需自行定义并转发给 baseclasses 的 DllEntryPoint，以初始化 g_hInst。
extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE, ULONG, LPVOID);

BOOL WINAPI DllMain(HANDLE hDllHandle, DWORD dwReason, LPVOID lpReserved) {
  return DllEntryPoint((HINSTANCE)hDllHandle, dwReason, lpReserved);
}

STDAPI DllRegisterServer(void) {
  HRESULT hr = AMovieDllRegisterServer2(TRUE);
  if (FAILED(hr)) return hr;

  // 额外注册到「视频输入设备」类别，使设备出现在摄像头枚举中。
  IFilterMapper2* pMapper = nullptr;
  hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                        IID_IFilterMapper2, (void**)&pMapper);
  if (SUCCEEDED(hr)) {
    REGFILTER2 rf2;
    REGFILTERPINS2 pins2;
    REGPINTYPES types;
    ZeroMemory(&rf2, sizeof(rf2));
    ZeroMemory(&pins2, sizeof(pins2));
    ZeroMemory(&types, sizeof(types));
    rf2.dwVersion = 2;
    rf2.dwMerit = MERIT_DO_NOT_USE;
    rf2.cPins2 = 1;
    pins2.dwFlags = REG_PINFLAG_B_OUTPUT;
    pins2.cInstances = 1;
    pins2.nMediaTypes = 1;
    types.clsMajorType = &MEDIATYPE_Video;
    types.clsMinorType = &MEDIASUBTYPE_NV12;
    pins2.lpMediaType = &types;
    rf2.rgPins2 = &pins2;
    hr = pMapper->RegisterFilter(CLSID_PhoneWebcam, g_wszName, nullptr,
                                 &CLSID_VideoInputDeviceCategory, g_wszName,
                                 &rf2);
    pMapper->Release();
  }
  return hr;
}

STDAPI DllUnregisterServer(void) {
  IFilterMapper2* pMapper = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFilterMapper2, (void**)&pMapper);
  if (SUCCEEDED(hr)) {
    pMapper->UnregisterFilter(&CLSID_VideoInputDeviceCategory, 0,
                              CLSID_PhoneWebcam);
    pMapper->Release();
  }
  return AMovieDllRegisterServer2(FALSE);
}

// ---- 帧注入接口（供测试程序 / FFI 桥调用）----

namespace {
std::mutex g_filter_mutex;
CWebcamSource* g_filter = nullptr;
}

static CWebcamSource* EnsureFilter() {
  std::lock_guard<std::mutex> lock(g_filter_mutex);
  if (g_filter == nullptr) {
    HRESULT hr = S_OK;
    g_filter = new CWebcamSource(nullptr, &hr);
  }
  return g_filter;
}

extern "C" __declspec(dllexport) int pw_filter_ready() {
  return EnsureFilter() != nullptr ? 1 : 0;
}

extern "C" __declspec(dllexport) void pw_filter_set_format(int width,
                                                           int height) {
  CWebcamSource* f = EnsureFilter();
  if (f) f->SetFormat(width, height);
}

extern "C" __declspec(dllexport) void pw_filter_push_frame(const uint8_t* data,
                                                           int size) {
  if (data == nullptr || size <= 0) return;
  CWebcamSource* f = EnsureFilter();
  if (f) {
    std::vector<uint8_t> frame(data, data + size);
    f->PushFrame(std::move(frame));
  }
}
