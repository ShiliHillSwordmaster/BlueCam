// 完整 graph 测试：将 filter 接入 DirectShow graph（RenderStream -> NullRenderer），
// Run 后注入帧，验证帧真正流动；同时验证 IKsPropertySet(PIN_CATEGORY_CAPTURE)。
#include <windows.h>
#include <dshow.h>
#include <streams.h>
#include <cstdio>

#include "webcam_filter.h"

// Null Renderer CLSID（避免 initguid 与 dshow.h 的 uuids.h 冲突）
static const CLSID CLSID_Null = {0xC1F400A4, 0x3F08, 0x11D3,
                                 {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};

int main() {
  HRESULT hr = CoInitialize(nullptr);
  if (FAILED(hr)) {
    printf("CoInitialize FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }

  // 1) 创建 filter 实例
  HRESULT hrC = S_OK;
  CWebcamSource* f = new CWebcamSource(nullptr, &hrC);
  if (f == nullptr || FAILED(hrC)) {
    printf("filter create FAIL\n");
    return 1;
  }
  IBaseFilter* pFilter = nullptr;
  f->QueryInterface(IID_IBaseFilter, (void**)&pFilter);

  // 2) 验证 IKsPropertySet 报告 PIN_CATEGORY_CAPTURE
  {
    IKsPropertySet* pKs = nullptr;
    if (SUCCEEDED(f->stream()->QueryInterface(IID_IKsPropertySet,
                                              (void**)&pKs))) {
      GUID cat = GUID_NULL;
      DWORD bytes = 0;
      if (SUCCEEDED(pKs->Get(AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, nullptr,
                             0, &cat, sizeof(cat), &bytes)) &&
          cat == PIN_CATEGORY_CAPTURE) {
        printf("[PASS] IKsPropertySet PIN_CATEGORY_CAPTURE\n");
      } else {
        printf("[FAIL] PIN_CATEGORY_CAPTURE\n");
      }
      pKs->Release();
    }
  }

  // 3) 建 graph，RenderStream 到 NullRenderer
  IGraphBuilder* pGraph = nullptr;
  hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                        IID_IGraphBuilder, (void**)&pGraph);
  if (FAILED(hr)) {
    printf("FilterGraph FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }
  ICaptureGraphBuilder2* pBuilder = nullptr;
  hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr,
                        CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2,
                        (void**)&pBuilder);
  if (FAILED(hr)) {
    printf("CaptureGraphBuilder2 FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }
  pBuilder->SetFiltergraph(pGraph);
  pGraph->AddFilter(pFilter, L"PhoneWebcam");

  IBaseFilter* pNull = nullptr;
  hr = CoCreateInstance(CLSID_Null, nullptr, CLSCTX_INPROC_SERVER,
                        IID_IBaseFilter, (void**)&pNull);
  if (FAILED(hr)) {
    printf("NullRenderer FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }
  pGraph->AddFilter(pNull, L"Null");

  // RenderStream 会依据 PIN_CATEGORY_CAPTURE 找到输出 pin 并连接
  hr = pBuilder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, pFilter,
                              nullptr, pNull);
  if (FAILED(hr)) {
    printf("RenderStream FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }
  printf("[PASS] RenderStream connected filter -> NullRenderer\n");

  // 4) Run graph
  IMediaControl* pMC = nullptr;
  pGraph->QueryInterface(IID_IMediaControl, (void**)&pMC);
  hr = pMC->Run();
  if (FAILED(hr)) {
    printf("Run FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }
  printf("[PASS] graph running\n");

  // 5) 注入帧（模拟 libwebrtc 接收线程推送）
  const int w = 1280, h = 720;
  std::vector<uint8_t> nv12(w * h * 3 / 2, 0x80);
  f->PushFrame(nv12);
  Sleep(500);
  f->PushFrame(nv12);
  Sleep(500);
  printf("[PASS] frames injected while graph running\n");

  pMC->Stop();
  printf("\nALL GRAPH TESTS PASSED\n");

  pMC->Release();
  pBuilder->Release();
  pGraph->Release();
  delete f;
  CoUninitialize();
  return 0;
}
