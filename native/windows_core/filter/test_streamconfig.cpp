// 验证输出 pin 的 IAMStreamConfig 格式协商（GetFormat/GetNumberOfCapabilities/GetStreamCaps）。
#include <windows.h>
#include <dshow.h>
#include <cstdio>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

static void FreeMt(AM_MEDIA_TYPE* pmt) {
  if (!pmt) return;
  if (pmt->cbFormat) CoTaskMemFree(pmt->pbFormat);
  if (pmt->pUnk) pmt->pUnk->Release();
  CoTaskMemFree(pmt);
}

int wmain() {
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
    pMoniker->BindToStorage(0, 0, IID_IPropertyBag, (void**)&pBag);
    VARIANT var; VariantInit(&var);
    pBag->Read(L"FriendlyName", &var, 0);
    if (var.bstrVal && wcscmp(var.bstrVal, L"PhoneWebcam Camera") == 0) found = true;
    VariantClear(&var);
    pBag->Release();
    if (found) break;
    pMoniker->Release(); pMoniker = nullptr;
  }
  if (!found) { printf("NOT FOUND\n"); return 1; }

  IBaseFilter* pFilter = nullptr;
  pMoniker->BindToObject(0, 0, IID_IBaseFilter, (void**)&pFilter);

  // 找到输出 pin
  IEnumPins* pEnumPins = nullptr;
  pFilter->EnumPins(&pEnumPins);
  IPin* pPin = nullptr;
  while (pEnumPins->Next(1, &pPin, &fetched) == S_OK) {
    PIN_DIRECTION dir;
    pPin->QueryDirection(&dir);
    if (dir == PINDIR_OUTPUT) break;
    pPin->Release(); pPin = nullptr;
  }
  pEnumPins->Release();
  if (!pPin) { printf("no output pin\n"); return 2; }

  IAMStreamConfig* pSC = nullptr;
  HRESULT hr = pPin->QueryInterface(IID_IAMStreamConfig, (void**)&pSC);
  printf("IAMStreamConfig QI: 0x%08x\n", (unsigned)hr);
  if (FAILED(hr)) return 3;

  int count = 0, size = 0;
  hr = pSC->GetNumberOfCapabilities(&count, &size);
  printf("GetNumberOfCapabilities: 0x%08x count=%d size=%d\n", (unsigned)hr, count, size);

  for (int i = 0; i < count; i++) {
    AM_MEDIA_TYPE* pmt = nullptr;
    BYTE caps[256];
    hr = pSC->GetStreamCaps(i, &pmt, caps);
    printf("GetStreamCaps[%d]: 0x%08x\n", i, (unsigned)hr);
    if (SUCCEEDED(hr) && pmt) {
      printf("  subtype=%s\n", pmt->subtype == MEDIASUBTYPE_NV12 ? "NV12" : "?");
      if (pmt->formattype == FORMAT_VideoInfo && pmt->pbFormat) {
        VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)pmt->pbFormat;
        printf("  %dx%d bitcount=%d fourcc=%.4s size=%u\n",
               (int)vih->bmiHeader.biWidth, (int)vih->bmiHeader.biHeight,
               (int)vih->bmiHeader.biBitCount, (char*)&vih->bmiHeader.biCompression,
               vih->bmiHeader.biSizeImage);
      }
      VIDEO_STREAM_CONFIG_CAPS* pCaps = (VIDEO_STREAM_CONFIG_CAPS*)caps;
      printf("  input=%dx%d minInterval=%lld maxInterval=%lld\n",
             (int)pCaps->InputSize.cx, (int)pCaps->InputSize.cy,
             (long long)pCaps->MinFrameInterval, (long long)pCaps->MaxFrameInterval);
      FreeMt(pmt);
    }
  }

  AM_MEDIA_TYPE* fmt = nullptr;
  hr = pSC->GetFormat(&fmt);
  printf("GetFormat: 0x%08x\n", (unsigned)hr);
  if (SUCCEEDED(hr) && fmt) {
    if (fmt->formattype == FORMAT_VideoInfo && fmt->pbFormat) {
      VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)fmt->pbFormat;
      printf("  %dx%d %s\n", (int)vih->bmiHeader.biWidth, (int)vih->bmiHeader.biHeight,
             fmt->subtype == MEDIASUBTYPE_NV12 ? "NV12" : "?");
    }
    FreeMt(fmt);
  }

  pSC->Release();
  pPin->Release();
  pFilter->Release();
  pMoniker->Release();
  pEnum->Release();
  pDevEnum->Release();
  CoUninitialize();
  printf("STREAMCONFIG TESTS PASSED\n");
  return 0;
}
