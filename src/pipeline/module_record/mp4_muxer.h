#ifndef EVS_PIPELINE_MP4_MUXER_H
#define EVS_PIPELINE_MP4_MUXER_H

// ============================================================
// Mp4Muxer —— 极简 MP4（fMP4）封装，只做录像需要的那一小块
//
// 输入：Annex-B 码流（H.264 / H.265）+ 参数集（VPS/SPS/PPS）
// 输出：可播的 .mp4 分段
//
// 为什么用 fMP4（movflags=frag_keyframe+empty_moov）：
//   普通 MP4 的 moov 在文件尾，掉电即整段不可播；fMP4 每个关键帧一个分片，
//   掉电最多丢当前分片（与 docs/design/ROADMAP.md §7.3 的结论一致）。
//
// FFmpeg 类型全部关在 .cpp 的 Impl 里（pimpl）：对外头文件不暴露
// libav* 类型，符合 HANDOFF §2.3「对外头文件不暴露 FFmpeg 类型」。
// 关键帧切段 / 保留策略 / 原子 rename 的编排在 RecordNode，不在本类。
// ============================================================

#include "encoded_packet.h"

#include <cstdint>
#include <string>
#include <vector>

class Mp4Muxer
{
public:
  Mp4Muxer();
  ~Mp4Muxer();

  Mp4Muxer(const Mp4Muxer &) = delete;
  Mp4Muxer &operator=(const Mp4Muxer &) = delete;

  // 从一帧 Annex-B 码流里摘出参数集（只填还空着的那份，先到先得）。
  // 录制节点在打开封装器之前靠它攒 extradata。
  static void CollectParamSets(const EncodedPacket &pkt,
                               std::vector<uint8_t> &vps,
                               std::vector<uint8_t> &sps,
                               std::vector<uint8_t> &pps);

  // 打开一个 .tmp 文件并写 header（含 avcC / hvcC extradata）。
  // vps 为空表示 H.264（只要 sps / pps）。
  bool open(const std::string &tmp_path, CodingType codec, int width, int height,
            int fps, const std::vector<uint8_t> &vps,
            const std::vector<uint8_t> &sps,
            const std::vector<uint8_t> &pps);

  // 写一帧。失败返回 false（调用方负责收尾）。必须 open 成功后才调用。
  bool write(const EncodedPacket &pkt);

  // 写 trailer + fsync，然后把 .tmp 原子 rename 成 final_path。
  bool close_and_commit(const std::string &final_path);

  // 放弃当前文件：写 trailer（尽力）后删除 .tmp。
  void abort_and_remove();

  bool is_open() const;
  uint64_t bytes_written() const;

private:
  struct Impl;
  Impl *impl_;
};

#endif // EVS_PIPELINE_MP4_MUXER_H
