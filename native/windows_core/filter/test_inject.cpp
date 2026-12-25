// 过滤器核心逻辑测试（无需注册）：
//   1) SharedFrameQueue push/pop
//   2) 实例化 CWebcamSource
//   3) GetMediaType 返回 NV12
//   4) 帧注入
#include <cstdio>
#include <initguid.h>
#include <streams.h>

#include "webcam_filter.h"
#include "shared_frame_queue.h"

int main() {
  HRESULT hr = CoInitialize(nullptr);
  if (FAILED(hr)) {
    printf("CoInitialize FAIL 0x%08x\n", (unsigned)hr);
    return 1;
  }

  // 1) 帧队列
  {
    SharedFrameQueue q(2);
    std::vector<uint8_t> f1(100, 0x11);
    q.Push(f1);
    std::vector<uint8_t> f2(100, 0x22);
    q.Push(f2);
    std::vector<uint8_t> out;
    if (!q.Pop(out, 1000)) {
      printf("queue Pop FAIL\n");
      return 1;
    }
    if (out.size() != 100 || out[0] != 0x22) {
      printf("queue content FAIL (size=%zu)\n", out.size());
      return 1;
    }
    printf("[PASS] SharedFrameQueue push/pop (latest frame wins)\n");
  }

  // 2) filter 实例化
  HRESULT hr2 = S_OK;
  CWebcamSource* f = new CWebcamSource(nullptr, &hr2);
  if (f == nullptr || FAILED(hr2)) {
    printf("filter create FAIL hr=0x%08x\n", (unsigned)hr2);
    return 1;
  }
  printf("[PASS] CWebcamSource instantiated\n");

  // 3) GetMediaType
  {
    CMediaType mt;
    hr2 = f->stream()->GetMediaType(&mt);
    if (FAILED(hr2)) {
      printf("GetMediaType FAIL hr=0x%08x\n", (unsigned)hr2);
      return 1;
    }
    if (mt.majortype != MEDIATYPE_Video || mt.subtype != MEDIASUBTYPE_NV12) {
      printf("media type wrong (major=%d)\n", 0);
      return 1;
    }
    printf("[PASS] GetMediaType -> NV12 video\n");
  }

  // 4) 帧注入
  {
    const int w = 1280, h = 720;
    std::vector<uint8_t> nv12(w * h * 3 / 2, 0x80);
    f->PushFrame(nv12);
    printf("[PASS] PushFrame (NV12 %dx%d)\n", w, h);
  }

  delete f;
  CoUninitialize();
  printf("\nALL TESTS PASSED\n");
  return 0;
}
