#ifndef MODULE_RECORD_H
#define MODULE_RECORD_H

// ============================================================
// RecordNode —— 录像节点（三种落盘格式，config 里用 "format" 选）
//
//   format=fmp4（默认）：编码流 → fMP4 分段（.mp4）
//       可播 / 可 seek，moov 在头 + 每关键帧一个分片 → 掉电最多丢当前分片。
//   format=es        ：编码流原样落 Annex-B 裸流（.h265 / .h264）
//       零封装开销（纯 append），段首必为 IDR 且自带 VPS/SPS/PPS；
//       但没有时间戳 / 索引，播放器只能顺解、不能拖进度，适合抓码流或
//       低开销缓存（后续由云端 remux 成 MP4）。
//   format=nv12      ：原始帧落 .nv12（Y 平面 + 交错 UV，已剥掉 stride 填充）
//       配同名 .json 元数据（宽高 / 帧数 / 估算 fps / ffplay 与 ffmpeg 命令）；
//       **不经过编码器**，1080p30 ≈ 93 MB/s、720p30 ≈ 41 MB/s，只适合
//       短时留存 / 算法回灌；该模式下不向 push 索取编码包（push 零额外拷贝）。
//
// 位置：fmp4 / es 接在 push 之后（读 MemBlock 的 "encoded" 槽位，不重新编码）；
//       nv12 只要上游有 "nv12" 槽位（vi 之后即可，不依赖 push）。
//
// 与普通处理节点的区别：
//   块只读不消费，照常 push_input_pipe + release，
//   因此既能做中间节点（后面接 print），也能做终点节点。
//
// 落盘策略（三种格式共用）：
//   .tmp 先写 → fsync（文件 + 目录）→ 原子 rename · 按天数 / 文件数 /
//   磁盘水位清理旧文件 · 内存不足时先收口再暂停。
//   分段边界：fmp4 / es = 下一个 IDR；nv12 = 到 segment_seconds 直接切。
//
// 编码类型：**不单独配置**，fmp4 / es 一律跟随上游 push 的编码器
//   （EncodedPacket.codec 与参数集），保证录像与推流是同一路码流。
// ============================================================

#include "pipeline_node.h"
#include "mp4_muxer.h"

#include <atomic>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class RecordNode : public PipelineNode
{
public:
  // 落盘格式（config "format"）：fmp4（默认）/ es（编码裸流）/ nv12（原始帧）
  enum class Format
  {
    FMP4 = 0,
    ES = 1,
    NV12 = 2
  };

  RecordNode();
  ~RecordNode() override;

  void start() override;
  void stop() override;
  void create(int channel_id, const std::string &name) override;
  void set_data(const char *config) override;

  // 告诉 PushNode：本链要消费编码包（enable=false 或 format=nv12 时不发布，
  // 零额外开销）。nv12 落的是上游 "nv12" 槽位里的原始帧，不需要编码包。
  bool wants_encoded_packet() const override
  {
    return enable_ && format_ != Format::NV12;
  }

private:
  void run();

  // fmp4 / es：处理一帧编码包（攒参数集 → 等首个 IDR → 按段时长轮转 → 落盘）
  void handle_packet(const EncodedPacket &pkt);
  // nv12：处理一帧原始画面（到时长直接切段，粒度是帧）
  void handle_frame(const FrameBuffer &fb);

  // 内存水位检查：不达标先把当前段收口再暂停；返回 false 表示本帧跳过
  bool watermark_ok();

  bool segment_open() const { return muxer_.is_open() || fd_ >= 0; }
  bool open_segment(const EncodedPacket &pkt);   // fmp4 / es
  bool open_nv12_segment(const FrameBuffer &fb); // nv12
  // 公共前置：建目录 → 磁盘水位 → 生成路径 / .tmp → 计时与计数清零
  bool prepare_segment(const std::string &ext);
  bool write_es(const EncodedPacket &pkt);
  bool write_nv12(const FrameBuffer &fb);
  void close_segment(bool commit);
  // nv12 的旁挂元数据（.json），先写 .json.tmp 再 rename
  bool write_sidecar(const std::string &final_path);

  // 清理旧文件：文件数上限 / 保留天数（磁盘水位在开新段前单独检查）
  void apply_retention();
  bool disk_has_room();

  // 内存水位：可用内存不足就暂停录制（先把当前段收口），恢复后从下一个关键帧续录。
  // /proc/meminfo 每 1 秒最多读一次，不逐帧读。
  bool mem_has_room();
  // 内存水位要求的可用内存下限（MB）：percent 与绝对量取大者（0 = 不限制）
  uint64_t mem_need_mb() const;

  std::string make_final_path(const std::string &ext) const;

private:
  std::atomic<bool> running_;
  std::thread thread_;

  json cfg_;
  std::mutex cfg_mtx_;

  // 配置（来自 {"record": {...}}，缺省也能工作）
  bool enable_ = true;
  Format format_ = Format::FMP4;     // fmp4 / es / nv12
  std::string dir_ = "recordings";
  std::string stream_ = "rec";       // 文件名前缀
  int segment_seconds_ = 300;        // 单段时长（fmp4/es 按关键帧对齐）
  int max_files_ = 0;                // 0 = 不按文件数限制
  int retention_days_ = 0;           // 0 = 不按天数限制
  int min_free_mb_ = 256;            // 目录所在分区的最低剩余空间（磁盘）
  int min_free_mem_percent_ = 20;    // 可用内存 < 总内存的该百分比 → 暂停录制（0 = 关闭）
  int min_free_mem_mb_ = 0;          // 可用内存的绝对下限（MB，0 = 不按绝对量检查）

  // 内存水位缓存（只在 run() 线程访问）
  uint64_t mem_total_mb_ = 0;
  uint64_t mem_available_mb_ = 0;
  int64_t last_mem_check_ms_ = 0;
  // 目录/磁盘检查失败后的退避截止时间（单调毫秒，0 = 不限制）
  int64_t io_retry_after_ms_ = 0;

  // 参数集（同一次编码会话内不变，切段时复用）
  std::vector<uint8_t> vps_;
  std::vector<uint8_t> sps_;
  std::vector<uint8_t> pps_;
  CodingType codec_ = VIDEO_CodingH265;

  Mp4Muxer muxer_;                     // fmp4
  int fd_ = -1;                        // es / nv12 的裸文件描述符（-1 = 未打开）
  std::vector<uint8_t> nv12_buf_;      // stride != width 时重排用的临时缓冲
  std::string tmp_path_;
  std::string cur_path_;
  int64_t seg_start_ms_ = 0;
  time_t seg_start_wall_ = 0;          // sidecar 用的墙钟起点
  bool seg_first_pkt_ = false;         // es：段首要不要补参数集
  uint64_t frames_ = 0;
  uint64_t seg_bytes_ = 0;             // 本段已写字节数（日志 + sidecar）
  int seg_width_ = 0;
  int seg_height_ = 0;
  uint64_t segments_ = 0;

  bool warned_missing_pkt_ = false; // 缺编码包只告警一次
  bool warned_missing_frame_ = false; // nv12 缺帧只告警一次
  bool warned_bad_frame_ = false;   // nv12 帧格式不对只告警一次
  bool warned_no_idr_ = false;      // 迟迟等不到 IDR 只告警一次
  bool warned_no_param_sets_ = false; // es：IDR 到了但参数集还没攒齐，只告警一次
  bool warned_mem_pause_ = false;   // 因内存不足暂停：进入/恢复各打一行
};

#endif // MODULE_RECORD_H
