// 用 DirectShow System Device Enumerator 枚举视频输入设备，
// 验证 webcam_filter.dll 注册后是否出现在摄像头列表中。
#include <windows.h>
#include <dshow.h>
#include <cstdio>

int wmain() {
  HRESULT hr = CoInitialize(nullptr);
  if (FAILED(hr)) {
    printf("CoInitialize FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }

  ICreateDevEnum* pDevEnum = nullptr;
  hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                        IID_ICreateDevEnum, (void**)&pDevEnum);
  if (FAILED(hr)) {
    printf("ICreateDevEnum FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }

  IEnumMoniker* pEnum = nullptr;
  hr = pDevEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &pEnum, 0);
  if (hr == S_FALSE || pEnum == nullptr) {
    printf("no video input devices\n");
    pDevEnum->Release();
    CoUninitialize();
    return 2;
  }

  IMoniker* pMoniker = nullptr;
  ULONG fetched = 0;
  int count = 0;
  bool found = false;
  while (pEnum->Next(1, &pMoniker, &fetched) == S_OK) {
    IPropertyBag* pBag = nullptr;
    if (SUCCEEDED(pMoniker->BindToStorage(0, 0, IID_IPropertyBag,
                                         (void**)&pBag))) {
      VARIANT var;
      VariantInit(&var);
      if (SUCCEEDED(pBag->Read(L"FriendlyName", &var, 0))) {
        wprintf(L"[%d] %s\n", count, var.bstrVal);
        if (var.bstrVal && wcscmp(var.bstrVal, L"PhoneWebcam Camera") == 0) {
          found = true;
        }
        VariantClear(&var);
      }
      pBag->Release();
    }
    pMoniker->Release();
    count++;
  }

  printf("total video input devices: %d\n", count);
  printf(found ? ">>> PhoneWebcam Camera FOUND\n" : ">>> PhoneWebcam Camera NOT FOUND\n");
  pEnum->Release();
  pDevEnum->Release();
  CoUninitialize();
  return found ? 0 : 3;
}
