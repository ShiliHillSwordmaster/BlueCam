// 模拟真实 DirectShow 应用打开摄像头的完整流程：
// 枚举 -> BindToObject(CoCreateInstance) -> 查询关键接口 -> RenderStream -> Run。
// 用于诊断为何部分应用（微信/腾讯会议）看不到或打不开本过滤器。
#include <windows.h>
#include <dshow.h>
#include <cstdio>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")

static const CLSID CLSID_Null = {0xC1F400A4, 0x3F08, 0x11D3,
                                 {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};

static void checkInterface(IUnknown* unk, const char* name, REFIID riid) {
  void* p = nullptr;
  HRESULT hr = unk->QueryInterface(riid, &p);
  printf("  %-28s : %s (0x%08x)\n", name, SUCCEEDED(hr) ? "YES" : "NO", (unsigned)hr);
  if (p) ((IUnknown*)p)->Release();
}

int wmain() {
  CoInitialize(nullptr);

  ICreateDevEnum* pDevEnum = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr,
                                CLSCTX_INPROC_SERVER, IID_ICreateDevEnum,
                                (void**)&pDevEnum);
  printf("ICreateDevEnum: 0x%08x\n", (unsigned)hr);

  IEnumMoniker* pEnum = nullptr;
  hr = pDevEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &pEnum, 0);
  printf("CreateClassEnumerator: 0x%08x\n", (unsigned)hr);

  IMoniker* pMoniker = nullptr;
  ULONG fetched = 0;
  bool found = false;
  while (pEnum && pEnum->Next(1, &pMoniker, &fetched) == S_OK) {
    IPropertyBag* pBag = nullptr;
    if (SUCCEEDED(pMoniker->BindToStorage(0, 0, IID_IPropertyBag, (void**)&pBag))) {
      VARIANT var; VariantInit(&var);
      if (SUCCEEDED(pBag->Read(L"FriendlyName", &var, 0))) {
        wprintf(L"  device: %s\n", var.bstrVal);
        if (var.bstrVal && wcscmp(var.bstrVal, L"PhoneWebcam Camera") == 0) found = true;
        VariantClear(&var);
      }
      pBag->Release();
    }
    if (found) break;
    pMoniker->Release();
    pMoniker = nullptr;
  }
  printf(found ? ">>> FOUND PhoneWebcam Camera\n" : ">>> NOT FOUND\n");
  if (!found) return 3;

  IBaseFilter* pFilter = nullptr;
  hr = pMoniker->BindToObject(0, 0, IID_IBaseFilter, (void**)&pFilter);
  printf("BindToObject(CoCreateInstance): 0x%08x\n", (unsigned)hr);
  if (FAILED(hr)) return 4;

  printf("--- key interfaces on filter ---\n");
  checkInterface(pFilter, "IAMStreamConfig", IID_IAMStreamConfig);
  checkInterface(pFilter, "IKsPropertySet", IID_IKsPropertySet);
  checkInterface(pFilter, "IAMVideoProcAmp", IID_IAMVideoProcAmp);
  checkInterface(pFilter, "IAMCameraControl", IID_IAMCameraControl);
  checkInterface(pFilter, "ISpecifyPropertyPages", IID_ISpecifyPropertyPages);
  checkInterface(pFilter, "IAMDroppedFrames", IID_IAMDroppedFrames);

  // 枚举 pin，看输出 pin 及其接口
  IEnumPins* pEnumPins = nullptr;
  pFilter->EnumPins(&pEnumPins);
  IPin* pPin = nullptr;
  while (pEnumPins->Next(1, &pPin, &fetched) == S_OK) {
    PIN_INFO pi{};
    pPin->QueryPinInfo(&pi);
    wprintf(L"  pin: %s  dir=%d\n", pi.achName, (int)pi.dir);
    if (pi.pFilter) pi.pFilter->Release();
    checkInterface(pPin, "  IAMStreamConfig(pin)", IID_IAMStreamConfig);
    checkInterface(pPin, "  IKsPropertySet(pin)", IID_IKsPropertySet);
    // 枚举该 pin 提供的媒体类型
    IEnumMediaTypes* pEnumMT = nullptr;
    pPin->EnumMediaTypes(&pEnumMT);
    AM_MEDIA_TYPE* pmt = nullptr;
    int mtCount = 0;
    while (pEnumMT && pEnumMT->Next(1, &pmt, &fetched) == S_OK) {
      printf("    mediatype[%d]: major=%s minor=%s\n", mtCount,
             pmt->majortype == MEDIATYPE_Video ? "Video" : "?",
             pmt->subtype == MEDIASUBTYPE_NV12 ? "NV12" :
             pmt->subtype == MEDIASUBTYPE_YUY2 ? "YUY2" :
             pmt->subtype == MEDIASUBTYPE_RGB24 ? "RGB24" : "other");
      if (pmt->pbFormat) CoTaskMemFree(pmt->pbFormat);
      CoTaskMemFree(pmt);
      mtCount++;
    }
    if (pEnumMT) pEnumMT->Release();
    pPin->Release();
  }
  pEnumPins->Release();

  // 尝试标准 graph 连接（RenderStream -> NullRenderer）
  IGraphBuilder* pGraph = nullptr;
  CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                   IID_IGraphBuilder, (void**)&pGraph);
  pGraph->AddFilter(pFilter, L"PhoneWebcam");
  ICaptureGraphBuilder2* pBuilder = nullptr;
  CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                   IID_ICaptureGraphBuilder2, (void**)&pBuilder);
  pBuilder->SetFiltergraph(pGraph);
  IBaseFilter* pNull = nullptr;
  CoCreateInstance(CLSID_Null, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                   (void**)&pNull);
  pGraph->AddFilter(pNull, L"Null");
  hr = pBuilder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, pFilter,
                              nullptr, pNull);
  printf("RenderStream: 0x%08x\n", (unsigned)hr);

  if (SUCCEEDED(hr)) {
    IMediaControl* pMC = nullptr;
    pGraph->QueryInterface(IID_IMediaControl, (void**)&pMC);
    hr = pMC->Run();
    printf("Run: 0x%08x\n", (unsigned)hr);
    Sleep(1500);
    pMC->Stop();
    pMC->Release();
  }

  pBuilder->Release();
  pGraph->Release();
  pFilter->Release();
  pMoniker->Release();
  pEnum->Release();
  pDevEnum->Release();
  CoUninitialize();
  printf("DONE\n");
  return 0;
}
