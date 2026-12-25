// 虚拟摄像头 DirectShow 源过滤器 —— 声明（基于 DirectShow BaseClasses）。
#pragma once

#include <streams.h>
#include <vector>
#include <cstdint>

#include "shared_frame_queue.h"
#include "shared_frame_memory.h"

// {A1B2C3D4-0000-0000-0000-000000000001}  占位 CLSID，正式发布前请重新生成。
DEFINE_GUID(CLSID_PhoneWebcam, 0xA1B2C3D4, 0x0000, 0x0000, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x01);

class CWebcamSource;

// 输出 Pin：拉模式，从 SharedFrameQueue 取帧；实现 IKsPropertySet 声明为采集 Pin，
// 并实现 IAMStreamConfig 提供标准摄像头格式协商（腾讯会议/微信等应用依赖）。
class CWebcamStream : public CSourceStream, public IKsPropertySet,
                     public IAMStreamConfig {
 public:
  CWebcamStream(HRESULT* phr, CWebcamSource* parent);
  ~CWebcamStream() override;

  // CSourceStream 覆写
  HRESULT GetMediaType(int iPosition, CMediaType* mt) override;
  HRESULT CheckMediaType(const CMediaType* mt) override;
  HRESULT DecideBufferSize(IMemAllocator* alloc,
                           ALLOCATOR_PROPERTIES* props) override;
  HRESULT FillBuffer(IMediaSample* sample) override;
  HRESULT SetMediaType(const CMediaType* mt) override;
  HRESULT Active() override;
  HRESULT Inactive() override;

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == IID_IKsPropertySet) {
      return GetInterface(static_cast<IKsPropertySet*>(this), ppv);
    }
    if (riid == IID_IAMStreamConfig) {
      return GetInterface(static_cast<IAMStreamConfig*>(this), ppv);
    }
    return CSourceStream::QueryInterface(riid, ppv);
  }
  STDMETHODIMP_(ULONG) AddRef() override { return CSourceStream::AddRef(); }
  STDMETHODIMP_(ULONG) Release() override { return CSourceStream::Release(); }

  // IKsPropertySet
  STDMETHODIMP Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                   DWORD cbInstanceData, LPVOID pPropData,
                   DWORD cbPropData) override;
  STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                   DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                   DWORD* pcbReturned) override;
  STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                              DWORD* pTypeSupport) override;

  // IAMStreamConfig
  STDMETHODIMP SetFormat(AM_MEDIA_TYPE* pmt) override;
  STDMETHODIMP GetFormat(AM_MEDIA_TYPE** ppmt) override;
  STDMETHODIMP GetNumberOfCapabilities(int* piCount, int* piSize) override;
  STDMETHODIMP GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt,
                             BYTE* pSCC) override;

  void SetFormat(int width, int height);
  SharedFrameQueue* queue() { return &queue_; }

 private:
  SharedFrameQueue queue_;
  FrameReader shared_reader_;
  uint64_t last_seq_ = 0;
  std::vector<uint8_t> last_frame_;  // 最近一帧缓存，避免拉帧频率高于推流时黑屏
  int frame_width_;
  int frame_height_;
};

// 过滤器本体。
class CWebcamSource : public CSource {
 public:
  CWebcamSource(IUnknown* outer, HRESULT* phr);
  ~CWebcamSource();

  STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv) override;

  void PushFrame(std::vector<uint8_t> frame);
  void SetFormat(int width, int height);
  CWebcamStream* stream() const { return stream_; }

 private:
  CWebcamStream* stream_;
};
