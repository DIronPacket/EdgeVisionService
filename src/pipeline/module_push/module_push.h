#ifndef MODULE_PUSH_H
#define MODULE_PUSH_H

#include "pipeline_node.h"
#include "encoded_packet.h"
// ★ 只 include 平台层的**抽象接口**，不再 include rk_mpp_encoder.h：
//   那个实现头会继续拉进 rockchip/rk_mpi.h，于是 pipeline 层（含 node_factory.cpp）
//   的编译就绑死在厂商 SDK 上 —— 换芯片时第一个编不过的是 pipeline。
//   ZLM 的 zlm_push_server.h 仍是实现头（推流侧走接口化属待办，见 WORKLOG）。
#include "encoder_interface.h"
#include "zlm_push_server.h"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <queue>
#include <string>
#include <thread>
#include <vector>

class PushNode : public PipelineNode {
public:
  // 构造函数：传入通道号、节点名、以及视频编码类型 (H264/H265)
  PushNode();

  ~PushNode() override;

  // 重写基类的核心生命周期接口
  void start() override;
  void stop() override;
  void create(int channel_id, const std::string &name) override;
  void set_data(const char *config) override;

  static void sendFrame(const uint8_t *pkt_data, size_t pkt_len,
                        CodingType type, uint64_t pts_us, void *user_arg);

private:
  // 内部工作线程函数
  void run();

  // 把本帧编码包挂到块上（本链没有录制节点时是空操作）
  void publish_encoded_packet(pool::MemBlock *block, FrameBuffer *fb);

  // 把回调里累积的**整帧**码流推给 RTSP。
  // 帧边界 = enc_->encode() 返回处（MPP 一帧可能吐多个 packet，不能按包推）。
  void push_frame_to_rtsp();

  // 初始化 ZLM 推流句柄
  void init_zlm_push();

  // 解析 codec 字段（h264/avc、h265/hevc），返回 false 表示取值非法
  bool apply_codec(const std::string &codec);

  // 解析 protocol/transport，返回 false 表示当前后端不支持该协议
  bool apply_protocol(const std::string &protocol, const std::string &transport);

private:
  std::atomic<bool> running_;
  std::thread thread_;

  std::mutex q_mtx_;
  std::condition_variable cv_;

  json cfg_;
  std::mutex cfg_mtx_;

  // ZLM 相关
  ZlmServerStreamHandle m_handle = nullptr;
  ZlmFrameCodec codec_type_ = ZLM_FRAME_VIDEO_H265; // 推流侧 codec
  CodingType codec_coding_ = VIDEO_CodingH265;      // 编码器侧 codec
  // 编码器由平台层工厂提供（CreateEncoder()：rk3588=MPP 硬编，其它平台=空后端）。
  // 持接口指针而不是具体类：换芯片 / 换软编 / 单测注入假编码器都不用改本文件。
  std::unique_ptr<EncoderInterface> enc_;

  // 推流配置（由 set_data 从 json 解析更新，见 config/push.json）
  bool config_loaded_ = false;
  bool enable_ = true;
  std::string protocol_ = "rtsp";  // rtsp | rtmp | rtp（rtmp/rtp 后端未实现）
  std::string transport_ = "tcp";  // tcp | udp，仅记录，RTSP 由播放端决定
  std::string app_ = "live";
  std::string stream_ = "ch0";
  int rtsp_port_ = 8550;
  int width_ = 1920;
  int height_ = 1080;
  int fps_ = 30;
  int bitrate_kbps_ = 4096;
  // 关键帧（IDR）间隔，单位帧，来自 config 的 push.gop；<=0 → 用 fps_ 兜底（1 秒一个 I 帧）。
  // 它不只是画质参数：RTSP 播放端只能从 IDR 起解码，服务端补的是「上一个 IDR 之后的缓存」，
  // 所以 gop 就是「客户端一连上先落后多少秒」的上界（2026-12-08 接通，BUG_CASES §2.52）。
  int gop_ = 30;

  // 编码哪一路画面：块上存放待编码帧的槽位名（2026-12-08 起可配）。
  //   默认 "nv12" = ViNode 写的原始帧（全幅）；
  //   配成 "vpss_out" = 编码 VpssNode 的输出（例如电子变倍后的画面）。
  // 取不到该槽位时会回退 "nv12" 并告警一次 —— 否则槽位名配错 =
  // 一帧都编不出来（黑屏），比"没变倍"难查得多。
  std::string src_slot_ = "nv12";

  // 推流时间轴：由 push_frame_to_rtsp() 用 fps_ 精确换算成毫秒（帧号 × 1000 / fps）。
  // 不再预存"帧间隔微秒"：ZLM 的 mk_media_input_h264/h265 收的是**毫秒**，
  // 把微秒步长直接传过去会被当成毫秒（实测时间轴只走 1 ms/帧）。
  uint64_t frame_index_ = 0;

  // 分辨率不一致只告警一次，避免逐帧刷日志
  bool warned_size_mismatch_ = false;

  // src_slot 取不到帧、回退 "nv12" 的告警（只打一次）
  bool warned_src_slot_fallback_ = false;

  // ---- 单帧码流累积（录制发布与 RTSP 推送共用）----
  // MPP 一帧可能吐多个 packet（切片 / SPS-PPS 分离），整帧码流在这里拼好，
  // 帧边界（enc_->encode() 返回）之后：先 push_frame_to_rtsp()，再由
  // publish_encoded_packet() 把所有权移交给录制下游，每帧开头 clear()。
  // ★ publish_encoded_ 现在**每帧重算**（录制开关可被通信指令在运行期打开，
  //   start() 的一次性快照会永远为 false，见 .cpp 里的注释）。
  bool publish_encoded_ = false;          // 本帧要不要把码流挂到 "encoded" 槽位
  std::vector<uint8_t> pending_encoded_;  // 本帧回调累积的 Annex-B 码流
  CodingType pending_codec_ = VIDEO_CodingH265;
  uint64_t pending_pts_us_ = 0;
};

#endif