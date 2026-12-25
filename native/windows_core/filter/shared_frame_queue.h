// 线程安全帧队列：单生产者（libwebrtc 接收线程）/ 单消费者（DirectShow FillBuffer）。
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <vector>

// 最新帧优先：队列只保留最近 N 帧，Push 新帧时丢弃旧帧以控制延迟。
class SharedFrameQueue {
 public:
  explicit SharedFrameQueue(size_t max_frames = 2) : max_frames_(max_frames) {}

  // 接收线程调用：写入一帧（如果队列已满，丢弃最旧帧）。
  void Push(std::vector<uint8_t> frame) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      frames_.push_back(std::move(frame));
      while (frames_.size() > max_frames_) {
        frames_.pop_front();
      }
      has_frame_ = true;
    }
    cv_.notify_one();
  }

  // FillBuffer 调用：取最新一帧。无帧时等待（阻塞拉模式，保证低延迟）。
  bool Pop(std::vector<uint8_t>& out, DWORD timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                      [this] { return has_frame_; })) {
      return false;
    }
    out = std::move(frames_.back());
    frames_.clear();
    has_frame_ = false;
    return true;
  }

  void Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    frames_.clear();
    has_frame_ = false;
  }

 private:
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::vector<uint8_t>> frames_;
  bool has_frame_ = false;
  size_t max_frames_;
};
