#include "encoder_interface.h"

#include <cstdio>

// ============================================================
// 空后端：没有硬件编码器的平台（当前只有 x86_64 会走到这里）。
//
// 为什么不是"不编 encoder 库、上层 #ifdef 掉推流"：
//   那样 module_push / node_factory 又要写一遍平台宏，节点代码再次绑死后端。
//   现在只有 **本文件** 知道"没有硬件编码器"，上层照旧只认 EncoderInterface：
//   open() 返回 false → PushNode 走它本来就有的"编码器打不开"降级分支
//   （打印 failed open enc、发空包、块照常归还）。
//
// ★ 为什么不直接用 ffmpeg_encoder.cpp：那份实现的 open() 签名还是旧版
//   `open(int,int,PixelFormat,...)`，且仍引用 FrameBuffer 已删除的字段，
//   与当前 EncoderInterface / FrameBuffer 都对不上（本就处于 CMake 注释状态）。
//   复活软编是独立任务，不在"外层只调用"这一轮里做。
// ============================================================

namespace
{

class NullEncoder final : public EncoderInterface
{
public:
  bool open(int w, int h, CodingType type, int fps, int bitrate_kbps, int gop) override
  {
    std::fprintf(stderr,
                 "[encoder] 空后端：本平台没有硬件编码器（%dx%d coding=%d fps=%d %dkbps gop=%d），"
                 "上层按\"编码器打开失败\"处理\n",
                 w, h, static_cast<int>(type), fps, bitrate_kbps, gop);
    return false;
  }

  bool encode(FrameBuffer *frame) override
  {
    (void)frame;
    return false;
  }

  void set_encode_callback(EncodeCallback cb, void *user_arg) override
  {
    (void)cb;
    (void)user_arg; // 永远不会有码流
  }

  void close() override {}

  bool is_opened() const override { return false; }
};

} // namespace

// 工厂符号由 CMake 选中的那份 TU 提供（本文件 = 空后端）
std::unique_ptr<EncoderInterface> CreateEncoder()
{
  return std::unique_ptr<EncoderInterface>(new NullEncoder());
}
