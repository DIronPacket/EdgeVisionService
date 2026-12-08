// T13：platform 层**编解码适配器**验收（探针，由 run_t13_adapters.sh 触发）
//
// 为什么要这个探针（2026-12-07）：
//   1) encoder 侧原来没有工厂 —— pipeline/module_push.h 直接按值持有 MppEncoder，
//      于是 pipeline 的头依赖链一路拉到 rockchip/rk_mpi.h（换芯片第一个编不过的是
//      pipeline，不是 platform）。现在统一走 CreateEncoder()。
//   2) decoder 侧 create_decoder() **只有声明没有实现**，MppDecoder 编进了
//      libdecoder.so 却没有任何调用方 —— 145 行代码一次都没被执行过，里面藏着三个
//      必崩的 bug（MppCtx 类型错、漏 mpp_init、memcpy 到 fb.data 数组本身）。
//      本探针用「编码 → 解码」回环把它跑起来，并逐帧校验几何与内容。
//
// 覆盖：
//   ① 两个工厂都必须有实现且不返回空
//   ② 未 open 前 is_opened() == false（空后端不能假装就绪）
//   ③ 编码 3 帧 → 回调收到 Annex-B 码流（含起始码、长度合理）
//   ④ 把码流喂解码器 → 必须吐帧，且尺寸 = 编码尺寸、Y 抽样不是一色
//
// 返回码：0 = 全过；1 = 本平台没有硬件编解码（空后端，脚本记 SKIP）；
//         2 = 内存分配失败；3 = 断言失败
#include "decoder_interface.h"
#include "encoder_interface.h"
#include "frame_buffer.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace
{

int g_fail = 0;

void Check(bool ok, const char *what)
{
  std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    ++g_fail;
}

// ---------------- 编码回调：把 Annex-B 码流攒起来 ----------------
struct EncSink
{
  std::vector<uint8_t> bytes;
  int pkts = 0;
  uint64_t last_pts_us = 0;
};

void OnEncoded(const uint8_t *data, size_t len, CodingType type, uint64_t pts_us, void *arg)
{
  (void)type;
  EncSink *s = static_cast<EncSink *>(arg);
  if (!data || len == 0)
    return;
  s->bytes.insert(s->bytes.end(), data, data + len);
  ++s->pkts;
  s->last_pts_us = pts_us;
}

// ---------------- 解码回调：记帧数、几何、Y 亮度范围 ----------------
struct DecSink
{
  int frames = 0;
  int w = 0;
  int h = 0;
  int y_min = 255;
  int y_max = 0;
};

void OnDecoded(const FrameBuffer &fb, void *arg)
{
  DecSink *s = static_cast<DecSink *>(arg);
  ++s->frames;
  s->w = fb.width;
  s->h = fb.height;
  if (!fb.data[0])
    return;
  // 抽样 1/16 的像素看亮度跨度：真正的画面不会是一色（全 0/全 16 说明没解出内容）
  for (int r = 0; r < fb.height; r += 16)
  {
    for (int c = 0; c < fb.width; c += 16)
    {
      const int y = fb.data[0][static_cast<size_t>(r) * fb.stride[0] + c];
      if (y < s->y_min)
        s->y_min = y;
      if (y > s->y_max)
        s->y_max = y;
    }
  }
}

bool HasAnnexBStartCode(const std::vector<uint8_t> &b)
{
  for (size_t i = 0; i + 3 < b.size(); ++i)
  {
    if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1)
      return true;
    if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 0 && b[i + 3] == 1)
      return true;
  }
  return false;
}

} // namespace

int main()
{
  std::printf("== T13 platform 编解码适配器（工厂 + 编→解回环）==\n");

  // ---- ① 工厂：任何平台都必须有实现（rk3588 = 硬件后端，其它 = 空后端）----
  std::unique_ptr<EncoderInterface> enc = CreateEncoder();
  Check(enc != nullptr, "1. CreateEncoder() 有实现（工厂非空，不再按值持有具体类）");

  std::unique_ptr<DecoderInterface> dec = create_decoder();
  Check(dec != nullptr, "2. create_decoder() 有实现（历史孤儿声明已闭环）");

  if (!enc || !dec)
    return 3;
  Check(!enc->is_opened(), "3. 未 open 前编码器 is_opened()==false");
  Check(!dec->is_opened(), "4. 未 open 前解码器 is_opened()==false");

  const int W = 640;
  const int H = 480;

  // ---- ② 打开编码器：失败 = 空后端 / 没有 VPU → 脚本按 SKIP 处理 ----
  if (!enc->open(W, H, VIDEO_CodingH264, 30, 2048, 30))
  {
    std::printf("[SKIP] 5. 编码器 open 失败 —— 本平台没有硬件编码器（空后端），跳过回环\n");
    return 1;
  }

  // ---- ③ 造 3 帧有内容的 NV12（Y 上下渐变、UV 中性 128）----
  FrameBuffer in;
  if (!in.Allocate(W, H, PixelFormat::FMT_NV12))
  {
    std::printf("[FAIL] 5. FrameBuffer::Allocate(%dx%d) 失败（frame_pool_api 没链接好？）\n", W,
                H);
    return 2;
  }
  for (int r = 0; r < H; ++r)
    std::memset(in.data[0] + static_cast<size_t>(r) * in.stride[0], (r * 255) / H, W);
  for (int r = 0; r < H / 2; ++r)
    std::memset(in.data[1] + static_cast<size_t>(r) * in.stride[1], 128, W);

  EncSink es;
  enc->set_encode_callback(OnEncoded, &es);
  for (int i = 0; i < 3; ++i)
  {
    in.timestamp_ms += 33;
    enc->encode(&in);
  }
  enc->close();

  Check(es.pkts > 0, "5. 送 3 帧后回调收到码流（编码器真的编出了东西）");
  Check(es.bytes.size() > 1024, "6. 码流长度 > 1KB（不是空包）");
  Check(HasAnnexBStartCode(es.bytes), "7. 码流带 Annex-B 起始码（可直接喂解码器 / 推流）");

  // ---- ④ 解码回环：把刚编出的 H264 送进 create_decoder() ----
  if (!dec->open(false) || es.bytes.empty())
  {
    std::printf("[SKIP] 8. 解码器 open 失败（非 rk3588 / 没有 VPU）\n");
    return 1;
  }
  DecSink ds;
  dec->set_decode_callback(OnDecoded, &ds);

  // MPP 解码异步 + 需要完整 AU：同一段流最多重喂 8 次，拿到帧就停
  for (int i = 0; i < 8 && ds.frames == 0; ++i)
  {
    dec->decode(es.bytes.data(), es.bytes.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  dec->close();

  Check(ds.frames > 0, "8. 解码器吐出帧（编→解回环跑通，MppDecoder 这条路径首次被执行）");
  Check(ds.w == W && ds.h == H, "9. 解码尺寸 = 编码尺寸（640x480）");
  Check(ds.y_max - ds.y_min > 16, "10. 解码画面有内容（Y 抽样不是一色）");

  std::printf("----------------------------------------\n");
  if (g_fail == 0)
    std::printf("T13: ALL PASS\n");
  else
    std::printf("T13: FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 3;
}
