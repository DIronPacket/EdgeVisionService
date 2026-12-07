// T14：mp4 采集直通（只 demux + 转起始码）→ MPP 硬解回环（探针，由 run_t14_demux_mpp.sh 触发）
//
// 为什么要这个探针（2026-12-07）：
//   mp4 三路原来只有一条路 FfmpegCapture::read_frame()：拉流 + **软解** + sws_scale
//   转 NV12。1080p30 × 3 全靠 CPU，而板上 VPU 是闲的，MPP 解码出口本来就（而且是）
//   NV12 —— 连色转都不需要。本轮在 FfmpegCapture 里加了「只 demux、不解码」的
//   read_packet()（保留旧路径不动），这里验证新路径从头到尾能跑通：
//     容器 → 编码包（AVCC 已转 Annex-B）→ MppDecoder → NV12 帧
//
// 覆盖：
//   ① CreatePacketSource() 有实现；未 open 前 read_packet() 必须返回 false
//   ② 旧路径没被改坏：FfmpegCapture::open() + read_frame() 仍能软解出 NV12
//      （旧行为保证就是本探针存在的第一目的）
//   ③ 新路径 open_demux() + set_annexb_output(true)：包以 00 00 00 01 开头
//      （mp4 的 AVCC 长度前缀已被换成起始码，MPP 才认）
//   ④ extradata() 能给出参数集（SPS/PPS，带起始码），给硬解预热用
//   ⑤ 逐包喂 MppDecoder：出帧、尺寸 = 流分辨率、Y 抽样不是一色
//   ⑥ 第二个解码器：先 set_extradata()，再从第 2 个包开始喂（故意丢掉首包）
//      → 仍能出帧，证明参数集预热真的生效（这条是 ④ 的因果验证）
//
// 返回码：0 = 全过；1 = 本平台没有硬件解码（空后端，脚本记 SKIP）；
//         2 = 输入文件不存在（脚本记 SKIP）；3 = 断言失败
#include "capture_factory.h"
#include "decoder_interface.h"
#include "encoded_packet_source.h"
#include "frame_buffer.h"

#include <cstdio>
#include <cstring>
#include <memory>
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

// 解码回调：记帧数、几何、Y 亮度范围（判「解出来的是不是真画面」）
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

bool StartsWithStartCode(const uint8_t *d, size_t n)
{
  if (!d || n < 4)
    return false;
  if (d[0] == 0 && d[1] == 0 && d[2] == 1)
    return true;
  return d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 1;
}

// 扫 Annex-B，判断参数集里有没有 SPS/PPS（H264: 7/8，H265: 32~34）
bool HasParamSetNal(const uint8_t *d, size_t n, bool hevc)
{
  if (!d || n < 4)
    return false;
  for (size_t i = 0; i + 3 < n; ++i)
  {
    if (d[i] != 0 || d[i + 1] != 0 || d[i + 2] != 1)
      continue;
    const size_t nal = i + 3;
    if (nal >= n)
      break;
    if (hevc)
    {
      const int type = (d[nal] >> 1) & 0x3F;
      if (type >= 32 && type <= 34)
        return true;
    }
    else if ((d[nal] & 0x1F) == 7 || (d[nal] & 0x1F) == 8)
    {
      return true;
    }
  }
  return false;
}

// 从"首包"里剥掉开头内联的参数集 NAL，只留 IDR 起点：
// 用来验证「显式 set_extradata() 预热」这条路真的在起作用（⑥）。
const uint8_t *SkipLeadingParamSets(const uint8_t *d, size_t n, size_t *out_len)
{
  if (!d || n < 5)
    return nullptr;
  for (size_t i = 0; i + 3 < n; ++i)
  {
    if (d[i] != 0 || d[i + 1] != 0 || d[i + 2] != 1)
      continue;
    const size_t nal = i + 3;
    if (nal >= n)
      break;
    if ((d[nal] & 0x1F) == 5) // H.264 IDR
    {
      *out_len = n - i;
      return d + i;
    }
  }
  return nullptr;
}

} // namespace

int main(int argc, char **argv)
{
  const char *input = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "config/2.mp4";
  std::printf("== T14 mp4 采集直通（demux-only + 起始码）→ MPP 硬解 ==\n");
  std::printf("   input=%s\n", input);

  // ---- ① 工厂 + 未 open 守卫：空 backend 不能假装有数据 ----
  std::unique_ptr<EncodedPacketSource> probe = CreatePacketSource();
  Check(probe != nullptr, "1. CreatePacketSource() 有实现");
  if (!probe)
    return 3;
  {
    EncodedPacketView v;
    Check(!probe->read_packet(&v), "2. 未 open 前 read_packet()==false（不假装有数据）");
  }
  probe.reset();

  {
    FILE *f = std::fopen(input, "rb");
    if (!f)
    {
      std::printf("[SKIP] 输入文件不存在：%s\n", input);
      return 2;
    }
    std::fclose(f);
  }

  // ---- ② 旧路径不能坏：open() + read_frame() 仍软解出 NV12 ----
  {
    std::unique_ptr<CaptureInterface> cap = CreateCapture(CaptureType::CAPTURE_FFMPEG);
    const bool opened = cap && cap->open(input);
    Check(opened, "3. 旧路径 open()+read_frame() 仍可用（软解通路没被改坏）");
    if (opened)
    {
      FrameBuffer fb;
      const bool got = fb.Allocate(1920, 1080, PixelFormat::FMT_NV12) &&
                       cap->read_frame(&fb);
      Check(got && fb.width == 1920 && fb.height == 1080,
            "4. read_frame() 软解出 1920x1080 NV12（原实现行为不变）");
      cap->close();
    }
  }

  // ---- ③④ 新路径：只 demux，AVCC → Annex-B ----
  std::unique_ptr<EncodedPacketSource> src = CreatePacketSource();
  if (!src || !src->open_demux(input))
  {
    std::printf("[SKIP] open_demux() 失败：%s\n", input);
    return 2;
  }
  src->set_annexb_output(true);

  EncodedPacketView pkt;
  const bool got_pkt = src->read_packet(&pkt);
  Check(got_pkt, "5. read_packet() 取到编码包（只 demux，不解码）");
  if (!got_pkt)
  {
    src->close();
    return 3;
  }
  Check(StartsWithStartCode(pkt.data, pkt.size),
        "6. 包以 Annex-B 起始码开头（mp4 长度前缀已换成 00 00 00 01）");

  size_t ex_len = 0;
  const uint8_t *ex = src->extradata(&ex_len);
  Check(ex != nullptr && HasParamSetNal(ex, ex_len, false),
        "7. extradata() 给出 SPS/PPS（带起始码，可给硬解预热）");

  // ---- ⑤ 逐包喂 MppDecoder ----
  std::unique_ptr<DecoderInterface> dec = create_decoder();
  if (!dec || !dec->open(false))
  {
    std::printf("[SKIP] 解码器 open 失败（非 rk3588 / 没有 VPU）\n");
    src->close();
    return 1;
  }
  Check(dec->needs_annexb(), "8. MppDecoder 声明 needs_annexb()==true（解析器只吃起始码）");

  DecSink ds;
  dec->set_decode_callback(OnDecoded, &ds);
  {
    int fed = 0;
    while (fed < 40 && ds.frames < 5)
    {
      // 视图只在下一次 read_packet 前有效 → 拷一份再喂（硬解不持有它很久，
      // 但这里保持和上层相同的用法，别依赖实现细节）
      std::vector<uint8_t> buf(pkt.data, pkt.data + pkt.size);
      dec->decode(buf.data(), buf.size());
      ++fed;
      if (!src->read_packet(&pkt))
        break;
    }
  }
  dec->close();
  src->close();

  Check(ds.frames > 0, "9. MPP 硬解出帧（mp4 → 编码包 → 硬解回环跑通）");
  Check(ds.w == 1920 && ds.h == 1080, "10. 解码尺寸 = 流分辨率 1920x1080");
  Check(ds.y_max - ds.y_min > 16, "11. 解码画面有内容（Y 抽样不是一色）");

  // ---- ⑥ 参数集预热：剥掉内联 SPS/PPS，只靠 set_extradata() 喂 ----
  if (ex && ex_len > 0)
  {
    std::unique_ptr<EncodedPacketSource> src2 = CreatePacketSource();
    std::unique_ptr<DecoderInterface> dec2 = create_decoder();
    if (src2 && dec2 && src2->open_demux(input) && dec2->open(false))
    {
      src2->set_annexb_output(true);
      EncodedPacketView p;
      if (src2->read_packet(&p))
      {
        size_t body_len = 0;
        const uint8_t *body = SkipLeadingParamSets(p.data, p.size, &body_len);
        DecSink ds2;
        dec2->set_decode_callback(OnDecoded, &ds2);
        const bool primed = dec2->set_extradata(ex, ex_len);
        // 首包故意只留 IDR（SPS/PPS 已被剥掉），参数集只能来自 set_extradata
        if (body && body_len > 0)
          dec2->decode(body, body_len);
        for (int i = 0; i < 20 && body && ds2.frames == 0; ++i)
        {
          if (!src2->read_packet(&p))
            break;
          std::vector<uint8_t> buf(p.data, p.data + p.size);
          dec2->decode(buf.data(), buf.size());
        }
        Check(primed && ds2.frames > 0,
              "12. set_extradata() 预热生效（剥掉内联 SPS/PPS 仍能解出帧）");
      }
      else
      {
        Check(false, "12. 预测试：第二个源读包失败");
      }
    }
    else
    {
      Check(false, "12. 预测试：第二个源/解码器打开失败");
    }
    dec2.reset();
    src2.reset();
  }

  std::printf("----------------------------------------\n");
  if (g_fail == 0)
    std::printf("T14: ALL PASS\n");
  else
    std::printf("T14: FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 3;
}
