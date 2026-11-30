#ifndef EVS_PIPELINE_ENCODED_PACKET_H
#define EVS_PIPELINE_ENCODED_PACKET_H

// ============================================================
// EncodedPacket —— 编码器一帧的完整输出（Annex-B，可能含 VPS/SPS/PPS/IDR 多个 NAL）
//
// 为什么放在 pipeline 层而不是 common：
//   它只服务于「编码节点 → 录制节点」这一跳；common 不该依赖 platform 的
//   CodingType（common 是最底层，不能反向依赖 platform）。
//
// 生命周期：
//   PushNode 在 run() 里 new 一个挂到 MemBlock 的 "encoded" 槽位，
//   MemMeta 槽位即所有权（同名覆盖时旧包自动释放），录制节点只读不删。
// ============================================================

#include "encoder_interface.h" // CodingType（VIDEO_CodingH264 / VIDEO_CodingH265）

#include <cstddef>
#include <cstdint>
#include <vector>

struct EncodedPacket
{
  std::vector<uint8_t> data;                       // Annex-B 码流（一帧）
  CodingType codec = VIDEO_CodingH265;             // 编码类型
  uint64_t pts_us = 0;                             // 采集时间戳（微秒）
  int width = 0;                                   // 编码帧宽（来自上游 FrameBuffer）
  int height = 0;                                  // 编码帧高
  int fps = 0;                                      // 编码帧率（时间戳基准）
  bool keyframe = false;                            // 本帧是否含 IDR（切段依据）
};

// 扫 Annex-B 起始码，判断本帧是否含随机接入点（切段必须切在关键帧上）。
// 只看 NAL 头，不解析码流内容：
//   H.264: nal_unit_type == 5（IDR）
//   H.265: nal_unit_type 16~21（BLA / IDR_W_RADL / IDR_N_LP / CRA，均为 IRAP）
inline bool AnnexBHasIdr(const uint8_t *data, size_t len, CodingType codec)
{
  if (!data)
    return false;
  size_t i = 0;
  while (i + 3 < len)
  {
    // 起始码 00 00 01（4 字节写法 00 00 00 01 会在 i+1 处命中）
    if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
    {
      const size_t nal = i + 3;
      if (nal < len)
      {
        if (codec == VIDEO_CodingH264)
        {
          if ((data[nal] & 0x1F) == 5)
            return true;
        }
        else
        {
          const int type = (data[nal] >> 1) & 0x3F;
          if (type >= 16 && type <= 21)
            return true;
        }
      }
      i = nal;
      continue;
    }
    ++i;
  }
  return false;
}

#endif // EVS_PIPELINE_ENCODED_PACKET_H
