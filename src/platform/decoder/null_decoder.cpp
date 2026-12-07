#include "decoder_interface.h"

#include <cstdio>

// ============================================================
// 空后端：没有硬件解码器的平台（当前只有 x86_64 会走到这里）。
//
// 与 encoder/null_encoder.cpp 同一个理由：上层只认 DecoderInterface，
// "本平台没有解码器"这件事只留在本文件里，调用方不写 #ifdef。
//
// ★ 为什么不用 ffmpeg_decoder.cpp：那份实现还在用 FrameBuffer 已经删掉的
//   字段（fb.linesize[] / fb.pixel_fmt），与当前接口对不上，x86 分支一直是
//   "编不过但没人编"的状态。改造成真正可用的软解属独立任务。
// ============================================================

namespace
{

class NullDecoder final : public DecoderInterface
{
public:
  bool open(bool is_h265) override
  {
    std::fprintf(stderr, "[decoder] 空后端：本平台没有硬件解码器（is_h265=%d）\n",
                 is_h265 ? 1 : 0);
    return false;
  }

  bool decode(const uint8_t *pkt_data, size_t pkt_len) override
  {
    (void)pkt_data;
    (void)pkt_len;
    return false;
  }

  void set_decode_callback(DecodeFrameCallback cb, void *user_arg) override
  {
    (void)cb;
    (void)user_arg; // 永远不会有帧
  }

  void close() override {}

  bool is_opened() const override { return false; }
};

} // namespace

// 工厂符号由 CMake 选中的那份 TU 提供（本文件 = 空后端）
std::unique_ptr<DecoderInterface> create_decoder()
{
  return std::unique_ptr<DecoderInterface>(new NullDecoder());
}
