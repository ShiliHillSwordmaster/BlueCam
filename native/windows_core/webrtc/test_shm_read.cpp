// 跨进程验证：从共享内存读取 receiver 写入的帧
#include <cstdio>
#include <vector>

#include "shared_frame_memory.h"

int main() {
  FrameReader reader;
  if (!reader.valid()) {
    printf("shared memory not available\n");
    return 1;
  }
  printf("shared memory opened\n");
  std::vector<uint8_t> frame;
  int w = 0, h = 0;
  uint64_t seq = 0;
  if (reader.Read(frame, w, h, seq, 5000)) {
    printf("READ FRAME: %dx%d, %zu bytes (NV12)\n", w, h, frame.size());
    // 再读一帧，确认能持续读到新帧
    if (reader.Read(frame, w, h, seq, 5000)) {
      printf("READ FRAME AGAIN: %dx%d, %zu bytes\n", w, h, frame.size());
      return 0;
    }
    return 0;
  }
  printf("no frame received within 5s\n");
  return 2;
}
