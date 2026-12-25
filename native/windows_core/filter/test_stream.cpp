// 持续运行 DirectShow 图（模拟软件持续使用摄像头），统计 FillBuffer 帧数/帧率。
#include <windows.h>
#include <dshow.h>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")

static const CLSID CLSID_Null = {0xC1F400A4, 0x3F08, 0x11D3,
                                 {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};

int wmain(int argc, wchar_t** argv) {
  int seconds = 10;
  if (argc > 1) seconds = _wtoi(argv[1]);
  if (seconds <= 0) seconds = 10;

  CoInitialize(nullptr);
  ICreateDevEnum* pDevEnum = nullptr;
  CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                   IID_ICreateDevEnum, (void**)&pDevEnum);
  IEnumMoniker* pEnum = nullptr;
  pDevEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &pEnum, 0);

  IMoniker* pMoniker = nullptr;
  ULONG fetched = 0;
  bool found = false;
  while (pEnum && pEnum->Next(1, &pMoniker, &fetched) == S_OK) {
    IPropertyBag* pBag = nullptr;
    if (SUCCEEDED(pMoniker->BindToStorage(0, 0, IID_IPropertyBag, (void**)&pBag))) {
      VARIANT var; VariantInit(&var);
      if (SUCCEEDED(pBag->Read(L"FriendlyName", &var, 0))) {
        if (var.bstrVal && wcscmp(var.bstrVal, L"PhoneWebcam Camera") == 0) found = true;
        VariantClear(&var);
      }
      pBag->Release();
    }
    if (found) break;
    pMoniker->Release();
    pMoniker = nullptr;
  }
  if (!found) { printf("NOT FOUND\n"); return 3; }

  IBaseFilter* pFilter = nullptr;
  pMoniker->BindToObject(0, 0, IID_IBaseFilter, (void**)&pFilter);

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
  HRESULT hr = pBuilder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
                                      pFilter, nullptr, pNull);
  printf("RenderStream: 0x%08x\n", (unsigned)hr);
  if (FAILED(hr)) return 4;

  IMediaControl* pMC = nullptr;
  pGraph->QueryInterface(IID_IMediaControl, (void**)&pMC);
  pMC->Run();
  printf("streaming for %d seconds...\n", seconds);
  Sleep(seconds * 1000);
  pMC->Stop();
  pMC->Release();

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
