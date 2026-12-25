// 用 Media Foundation 枚举视频捕获设备（相机 App 的枚举路径）
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>

#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "ole32.lib")

int wmain() {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  MFStartup(MF_VERSION);
  IMFAttributes* attrs = nullptr;
  MFCreateAttributes(&attrs, 1);
  attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                 MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  IMFActivate** devices = nullptr;
  UINT32 count = 0;
  hr = MFEnumDeviceSources(attrs, &devices, &count);
  wprintf(L"MF video capture devices: %u (hr=0x%08x)\n", count, (unsigned)hr);
  bool found = false;
  for (UINT32 i = 0; i < count; i++) {
    WCHAR* name = nullptr;
    devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name,
                                   nullptr);
    wprintf(L"[%u] %s\n", i, name ? name : L"(no name)");
    if (name && wcsstr(name, L"PhoneWebcam")) found = true;
    CoTaskMemFree(name);
  }
  wprintf(found ? L">>> PhoneWebcam FOUND in MF\n"
                : L">>> PhoneWebcam NOT in Media Foundation (camera app will not see it)\n");
  for (UINT32 i = 0; i < count; i++) devices[i]->Release();
  if (devices) CoTaskMemFree(devices);
  attrs->Release();
  MFShutdown();
  CoUninitialize();
  return 0;
}
