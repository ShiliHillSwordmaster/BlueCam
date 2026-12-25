// 跨进程共享内存：receiver 写入最新 NV12 帧，DirectShow filter（视频会议进程内）读取。
#pragma once

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#define PW_SHM_NAME L"Local\\PhoneWebcamFrame"
#define PW_SHM_MAX_FRAME (1920 * 1080 * 3 / 2)  // 1080p NV12

struct SharedFrameHeader {
  volatile uint32_t width;      // 当前帧宽
  volatile uint32_t height;     // 当前帧高
  volatile uint32_t size;       // 当前帧数据大小（字节）
  volatile uint64_t sequence;   // 帧序号（递增，供读端判断是否有新帧）
  uint32_t capacity;            // 数据区容量
  volatile uint32_t consumer_active;  // 0=无软件调用，1=有软件正在打开摄像头
};

// 写入端（receiver）
class FrameWriter {
 public:
  FrameWriter() {
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                  0, sizeof(SharedFrameHeader) + PW_SHM_MAX_FRAME,
                                  PW_SHM_NAME);
    if (mapping_) {
      base_ = (uint8_t*)MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0,
                                      sizeof(SharedFrameHeader) + PW_SHM_MAX_FRAME);
      if (base_) {
        SharedFrameHeader* h = (SharedFrameHeader*)base_;
        h->width = 0; h->height = 0; h->size = 0;
        h->sequence = 0; h->capacity = PW_SHM_MAX_FRAME;
        h->consumer_active = 0;
      }
    }
  }

  ~FrameWriter() {
    if (base_) UnmapViewOfFile(base_);
    if (mapping_) CloseHandle(mapping_);
  }

  bool valid() const { return base_ != nullptr; }

  // 读取当前是否有软件正在使用摄像头（filter 设置）
  uint32_t GetConsumerActive() const {
    if (!base_) return 0;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    return h->consumer_active;
  }

  void Write(int width, int height, const uint8_t* data, uint32_t size) {
    if (!base_) return;
    if (size > PW_SHM_MAX_FRAME) return;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    uint8_t* dst = base_ + sizeof(SharedFrameHeader);
    memcpy(dst, data, size);
    h->width = width;
    h->height = height;
    h->size = size;
    InterlockedIncrement64((volatile LONG64*)&h->sequence);
  }

 private:
  HANDLE mapping_ = nullptr;
  uint8_t* base_ = nullptr;
};

// 读取端（filter）
class FrameReader {
 public:
  FrameReader() {
    mapping_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE,
                                PW_SHM_NAME);
    if (mapping_) {
      base_ = (uint8_t*)MapViewOfFile(mapping_, FILE_MAP_READ | FILE_MAP_WRITE,
                                      0, 0, 0);
    }
  }

  ~FrameReader() {
    if (base_) UnmapViewOfFile(base_);
    if (mapping_) CloseHandle(mapping_);
  }

  bool valid() const { return base_ != nullptr; }

  // 设置"是否有软件正在使用摄像头"标志（receiver 读取后通知手机开关摄像头）
  void SetConsumerActive(uint32_t active) {
    if (!base_) return;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    h->consumer_active = active;
  }

  // 读取是否有软件正在使用摄像头（filter 设置）
  uint32_t GetConsumerActive() const {
    if (!base_) return 0;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    return h->consumer_active;
  }

  // 读取当前共享内存中的帧尺寸（不等待新帧）。
  bool GetCurrentSize(int& width, int& height) const {
    if (!base_) return false;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    if (h->width > 0 && h->height > 0) {
      width = h->width;
      height = h->height;
      return true;
    }
    return false;
  }

  // 读取最新帧；返回 false 表示无新帧或共享内存不可用。
  bool Read(std::vector<uint8_t>& out, int& width, int& height,
            uint64_t& last_sequence, DWORD timeout_ms) {
    if (!base_) return false;
    SharedFrameHeader* h = (SharedFrameHeader*)base_;
    DWORD start = GetTickCount();
    while (GetTickCount() - start < timeout_ms) {
      uint64_t seq = h->sequence;
      if (seq != last_sequence && h->size > 0 &&
          h->size <= h->capacity && h->width > 0 && h->height > 0) {
        const uint8_t* src = base_ + sizeof(SharedFrameHeader);
        out.assign(src, src + h->size);
        width = h->width;
        height = h->height;
        last_sequence = seq;
        return true;
      }
      Sleep(2);
    }
    return false;
  }

 private:
  HANDLE mapping_ = nullptr;
  uint8_t* base_ = nullptr;
};
