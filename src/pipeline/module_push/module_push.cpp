#include "module_push.h"
#include "MemPool.h"
#include "block_profiler.h"
#include <cctype>
#include <iostream>

namespace {
// 配置字符串统一转小写，容忍 h264/H264/AVC 等写法
std::string lower(const std::string &s) {
  std::string r(s);
  for (size_t i = 0; i < r.size(); ++i) {
    r[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[i])));
  }
  return r;
}
} // namespace

// running_ 是 std::atomic<bool>，默认构造不写值（C++14），必须显式初始化，
// 否则内存里的脏值会让 start() 里 running_.exchange(true) 直接返回 true，线程起不来
PushNode::PushNode() : running_(false) {}

PushNode::~PushNode() { stop(); }

void PushNode::start()
{
  if (running_.exchange(true))
    return;

  // 下游有录制节点时才把码流另存一份（无录制节点时零额外开销）
  publish_encoded_ = false;
  for (std::list<PipelineNode *>::const_iterator it = next_nodes_.begin();
       it != next_nodes_.end(); ++it)
  {
    if (*it && (*it)->wants_encoded_packet())
    {
      publish_encoded_ = true;
      break;
    }
  }

  // 编码器实例由平台层工厂提供（rk3588=MPP 硬编；其它平台=空后端，open() 必失败，
  // 走下面 run() 里本来就有的"编码器打不开"降级分支）。节点代码不知道后端是谁。
  if (!enc_)
    enc_ = CreateEncoder();

  // 回调与 ZLM 无关：只录像不推流（enable=false）时也必须拿到码流
  enc_->set_encode_callback(sendFrame, this);

  // 1. 初始化 ZLM
  init_zlm_push();

  // 2. 启动线程
  thread_ = std::thread(&PushNode::run, this);
  std::cout << "[" << get_full_name() << "] Push Node Started." << std::endl;
}

void PushNode::stop()
{
  if (!running_.exchange(false))
    return;

  // 唤醒阻塞的队列
  cv_.notify_all();

  // 等待线程退出
  if (thread_.joinable())
  {
    thread_.join();
  }

  // 释放 ZLM 资源
  if (m_handle)
  {
    zlm_rtsp_stop(m_handle);
    m_handle = nullptr;
  }
  std::cout << "[" << get_full_name() << "] Push Node Stopped." << std::endl;
}
void PushNode::create(int channel_id, const std::string &name)
{
  channel_id_ = channel_id;
  m_name = name + std::to_string(channel_id);
  // 启动时自己去 QueueManager 拿或建专属队列
  m_queue.InitQueue(m_name);
}

bool PushNode::apply_codec(const std::string &codec) {
  const std::string c = lower(codec);
  if (c == "h264" || c == "avc") {
    codec_type_ = ZLM_FRAME_VIDEO_H264; // 推流侧按 H264 声明
    codec_coding_ = VIDEO_CodingH264;   // MPP 编码器按 H264 打开
    return true;
  }
  if (c == "h265" || c == "hevc") {
    codec_type_ = ZLM_FRAME_VIDEO_H265;
    codec_coding_ = VIDEO_CodingH265;
    return true;
  }
  std::cerr << "[PushNode] codec 取值非法: \"" << codec
            << "\"，可选 h264 / h265，保持原值" << std::endl;
  return false;
}

bool PushNode::apply_protocol(const std::string &protocol,
                              const std::string &transport) {
  std::string proto = lower(protocol);
  std::string trans = lower(transport);

  // 允许把承载方式直接写进 protocol（rtsp / tcp / udp / rtmp）
  if (proto == "tcp" || proto == "udp") {
    trans = proto;
    proto = "rtsp";
  }
  if (trans != "tcp" && trans != "udp") {
    std::cerr << "[PushNode] transport 取值非法: \"" << transport
              << "\"，可选 tcp / udp，按 tcp 处理" << std::endl;
    trans = "tcp";
  }

  protocol_ = proto;
  transport_ = trans;

  if (proto != "rtsp") {
    // 后端 platform/rtsp 只封装了 ZLMediaKit 的 RTSP 服务端；
    // RTMP / 裸 RTP 需要重新封装 mk_media 的推流能力，这里明确报错而不是静默忽略
    std::cerr << "[PushNode] 推流协议 \"" << proto
              << "\" 当前后端未实现（platform/rtsp 仅封装 RTSP 服务端），"
                 "该路推流将被跳过" << std::endl;
    return false;
  }
  return true;
}

void PushNode::set_data(const char *config_str) {
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  // 1. 判空保护
  if (!config_str) {
    std::cerr << "Config string is null!" << std::endl;
    return;
  }

  try {
    // 2. 解析 JSON
    json j = json::parse(config_str);

    // 兼容 {"push":{...}}、{"push":[{...}]} 与直接 {...} 三种写法
    if (j.contains("push")) {
      if (j["push"].is_object()) {
        j = j["push"];
      } else if (j["push"].is_array() && !j["push"].empty()) {
        j = j["push"][0];
      }
    }

    cfg_ = j;

    // 3. 基础参数：缺字段时沿用当前值，允许只写关心的几项
    enable_ = j.value("enable", enable_);
    width_ = j.value("width", width_);
    height_ = j.value("height", height_);
    fps_ = j.value("fps", fps_);
    bitrate_kbps_ = j.value("bitrate_kbps", bitrate_kbps_);
    gop_ = j.value("gop", gop_);
    rtsp_port_ = j.value("port", rtsp_port_);
    app_ = j.value("app", app_);
    stream_ = j.value("stream", stream_);

    // 3.1 编码哪一路画面（默认 nv12 = 原始全幅帧）。
    //     配 "vpss_out" 就是编码 VpssNode 的输出（电子变倍后的画面）。
    const std::string slot = j.value("src_slot", src_slot_);
    if (slot.empty())
    {
      std::cerr << "[PushNode] src_slot 不能为空，回退 nv12（= ViNode 写的原始帧）"
                << std::endl;
      src_slot_ = "nv12";
    }
    else
    {
      src_slot_ = slot;
    }

    // 4. 编码类型与推流协议
    apply_codec(j.value("codec", std::string("h265")));
    apply_protocol(j.value("protocol", std::string("rtsp")),
                   j.value("transport", std::string("tcp")));

    // 5. 数值兜底，避免把 0 宽高 / 0 帧率传给编码器
    if (width_ <= 0 || height_ <= 0 || fps_ <= 0 || bitrate_kbps_ <= 0 ||
        rtsp_port_ <= 0) {
      std::cerr << "[PushNode] 配置存在非法数值(width/height/fps/bitrate_kbps/"
                   "port)，请检查 config/push.json"
                << std::endl;
    }

    // 6. 推流时间轴不再预先算"帧间隔微秒"（原 frame_interval_us_）：
    //    ZLM 的 mk_media_input_h264/h265 要的是**毫秒**，预存微秒步长再传过去
    //    会被当成毫秒（实测流里时间轴只走 1 ms/帧）。时间轴改由
    //    push_frame_to_rtsp() 用 fps_ 现算：pts_ms = 帧号 × 1000 / fps。
    config_loaded_ = true;

    std::cout << "[PushNode] 推流配置已加载: " << width_ << "x" << height_
              << " codec=" << (codec_type_ == ZLM_FRAME_VIDEO_H264 ? "h264" : "h265")
              << " fps=" << fps_ << " bitrate=" << bitrate_kbps_ << "kbps"
              << " gop=" << gop_ << "(帧,I帧间隔;<=0 用 fps 兜底)"
              << " src_slot=" << src_slot_
              << " protocol=" << protocol_ << " transport=" << transport_
              << " url=rtsp://<板端IP>:" << rtsp_port_ << "/" << app_ << "/"
              << stream_ << std::endl;
  } catch (const json::parse_error &e) {
    // 4. 捕获解析异常，防止崩溃
    std::cerr << "JSON Parse Error: " << e.what() << std::endl;
  } catch (const json::type_error &e) {
    std::cerr << "JSON Type Error: " << e.what() << std::endl;
  }
}
void PushNode::sendFrame(const uint8_t *pkt_data, size_t pkt_len,
                         CodingType type, uint64_t pts_us, void *user_arg) {
  // user_arg 传的是 PushNode 实例：句柄与时间戳步长都要按实例取，不能放全局
  PushNode *self = static_cast<PushNode *>(user_arg);
  if (!self || pkt_len == 0)
    return;

  // 【只累积，不在这里推流】MPP 一帧可能吐多个 packet（切片 / SPS-PPS 分离）。
  // 按包推给 RTSP 的后果：同一个画面被拆成两个"帧"分别带时间戳送出去，
  // 播放端会先把上半幅、再把下半幅当成两帧渲染 —— 表现就是「底部横条纹闪烁」
  // （镜头/画面运动时上下两半来自不同时刻，静止时看不出来）。
  // 帧边界在 enc_->encode() 返回处，见 run() 里对 push_frame_to_rtsp() 的调用。
  self->pending_encoded_.insert(self->pending_encoded_.end(), pkt_data,
                                pkt_data + pkt_len);
  self->pending_codec_ = type;
  self->pending_pts_us_ = pts_us;
}

// ==========================================
// 每帧推一次（run() 在 enc_->encode() 之后、publish_encoded_packet() 之前调）
//
// 时间戳：ZLM 的 mk_media_input_h264/h265 的 dts/pts 单位是**毫秒**。
// 这里用帧号精确换算 pts_ms = frame_index * 1000 / fps（整数运算，30fps →
// 0,33,66,100,133...，严格单调且长期不累积误差）；不用系统时钟，避免
// CLOCK_REALTIME 跳变导致时间轴回退。
//
// 原实现的两个问题（2026-12-08 修，见 BUG_CASES §2.51）：
//   ① 传的是**微秒**（frame_index * 1000000/fps），被 ZLM 当毫秒用 ——
//      录下来的流实测相邻帧只差 90 tick(1ms)，且出现重复 dts；
//   ② frame_index_ 在 sendFrame 里**按 packet** 自增，一旦一帧多包，
//      后半幅会被当成新的一帧，时间轴也一跳两格。
// ==========================================
void PushNode::push_frame_to_rtsp() {
  // 没有 RTSP 服务（enable=false / 端口被占）时不上推
  if (!m_handle || pending_encoded_.empty())
    return;

  const ZlmFrameCodec codingType = (pending_codec_ == VIDEO_CodingH264)
                                       ? ZLM_FRAME_VIDEO_H264
                                       : ZLM_FRAME_VIDEO_H265;
  const uint64_t fps = (fps_ > 0) ? static_cast<uint64_t>(fps_) : 30ull;
  const uint64_t pts_ms = (frame_index_ * 1000ull) / fps;
  ++frame_index_;

  const int ret = zlm_rtsp_input_encodeData(
      m_handle, codingType, pending_encoded_.data(),
      static_cast<int>(pending_encoded_.size()), pts_ms, pts_ms);
  if (ret != ZLM_ERR_OK) {
    std::cerr << "send rtsp frame err:" << ret << "\n";
  }
  fflush(stdout);
}
void PushNode::init_zlm_push() {
  if (!enable_) {
    std::cout << "[PushNode] enable=false，跳过推流初始化（只跑采集与流水线）"
              << std::endl;
    return;
  }
  if (protocol_ != "rtsp") {
    std::cerr << "[PushNode] 协议 " << protocol_
              << " 未实现，跳过 RTSP 服务初始化" << std::endl;
    return;
  }

  int outCode = 0;
  m_handle = zlm_rtsp_onekey_start(static_cast<uint16_t>(rtsp_port_), codec_type_,
                                   app_.c_str(), stream_.c_str(), width_, height_,
                                   fps_, nullptr, nullptr, &outCode);
  if (!m_handle) {
    std::cerr << "rtsp server create fail, code:" << outCode << std::endl;
    return;
  }
  std::cout << "[PushNode] RTSP 服务已启动: rtsp://<板端IP>:" << rtsp_port_ << "/"
            << app_ << "/" << stream_ << "（transport=" << transport_
            << "，实际由播放端 SETUP 决定）" << std::endl;
  // 回调上下文传 this：句柄与时间戳步长都从实例读
  enc_->set_encode_callback(sendFrame, this);
}

void PushNode::run()
{
  bool encoder_ready = false;
  while (running_.load())
  {
    pool::MemBlock *block = m_queue.getBlock(100);
    // printf("############# pushnode getBlock 1:%p \n", block);
    if (!block)
      continue;
    pending_encoded_.clear();
    // MemMeta::frame() 同时认"所有权型"（ViNode 的 nv12）与"借用型"（VpssNode
    // 自持的变倍输出环）两种挂法；用 data<FrameBuffer*>() 取借用型会每帧刷一行
    // "类型不是"的 stderr，把真正的告警淹掉。
    FrameBuffer *fb = block->_memMeta->frame(src_slot_);
    // 配了非默认槽位却取不到 → 回退 nv12 并告警一次。
    // 为什么不直接丢帧：最常见的两个原因（VpssNode 没起来 / 槽位名拼错）都会让
    // 整条流变成黑屏，现场很难判断；退回全幅画面至少能看出"链路是活的，只是没变倍"。
    if (!fb && src_slot_ != "nv12")
    {
      fb = block->_memMeta->frame("nv12");
      if (fb && !warned_src_slot_fallback_)
      {
        warned_src_slot_fallback_ = true;
        std::cerr << "[PushNode] 块上没有 \"" << src_slot_
                  << "\" 槽位，已回退编码 \"nv12\"（全幅原始帧）。"
                     "检查上游 VpssNode 是否 enable=true 且已就绪"
                  << std::endl;
      }
    }
    if (fb)
    {
      // 本节点耗时统计：开始时间戳（拿到 block 之后、编码之前）
      profile::NodeProfiler *profiler = profile::get_profiler(block);
      if (profiler)
        profiler->begin(m_name);
      // printf("############# push :%p,push-data:%p\n", (void *)fb, (void *)fb->data);
      if (!encoder_ready)
      {
        // 输入帧尺寸必须与配置一致：ViNode+V4L2 会按配置缩放，
        // 其他上游（ffmpeg 采集 / 自定义节点）不读该配置，需自行保证一致
        if (!warned_size_mismatch_ &&
            (fb->width != width_ || fb->height != height_))
        {
          warned_size_mismatch_ = true;
          std::cerr << "[PushNode] 警告: 配置分辨率 " << width_ << "x" << height_
                    << " 与输入帧 " << fb->width << "x" << fb->height
                    << " 不一致（上游未按该分辨率缩放，如 ffmpeg 采集不走缩放）。"
                    << "编码器只能按帧尺寸编码，播放端可能花屏；"
                    << "请把 config/push.json 的 width/height 改成实际输入分辨率"
                    << std::endl;
        }
        // 编码器按帧真实尺寸打开，否则 MPP 会直接报错。
        // gop 传配置值（帧）；配置 <=0 时用 fps 兜底 = 1 秒一个 IDR。
        // 为什么在意 gop：RTSP 播放端只能从 IDR 起解码，服务端补给它的是「上一个 IDR
        // 之后的缓存」，所以 IDR 间隔就是「新客户端一连上先落后多少秒」的上界，
        // 且之后媒体时间轴 1:1 前进、这个落后量不会自行缩小（BUG_CASES §2.52）。
        const int gop = (gop_ > 0) ? gop_ : fps_;
        if (enc_->open(fb->width, fb->height, codec_coding_, fps_, bitrate_kbps_,
                       gop))
        {
          encoder_ready = true;
          std::cout << "[" << get_full_name() << "] encoder opened: " << fb->width
                    << "x" << fb->height << " "
                    << (codec_coding_ == VIDEO_CodingH264 ? "h264" : "h265")
                    << " fps=" << fps_ << " gop=" << gop
                    << "(" << (gop * 1000 / (fps_ > 0 ? fps_ : 1)) << "ms)"
                    << " bitrate=" << bitrate_kbps_ << "kbps"
                    << std::endl;
        }
        else
        {
          printf("failed open enc\n");
          encoder_ready = false;
          // 先写结束时间戳，避免本帧在本节点一直显示 running
          if (profiler)
            profiler->end(m_name);
          // 本帧没有码流也要发空包，避免下游读到上一帧残留在块上的包
          publish_encoded_packet(block, fb);
          // 取块必有归还，失败分支同样要 release
          m_queue.release(block);
          continue;
        }
      }
      else
      {
        enc_->encode(fb);
        // printf("successfully encode  frame\n");
      }
      // 本节点耗时统计：结束时间戳（推给下游/归还池子之前）
      if (profiler)
        profiler->end(m_name);
      // printf("push :%p\n", (void *)fb);
      // 假设上游节点把编码后的裸流数据放在了 "encoded_data" 槽位里
      // 你可以根据实际业务修改这里的 Ke

      // std::this_thread::sleep_for(std::chrono::milliseconds(800));
    }
    // 先上推（用 pending_encoded_ 里的**整帧**码流），再把所有权交给录制下游：
    // 顺序不能反 —— publish_encoded_packet() 会 swap 走 pending_encoded_。
    push_frame_to_rtsp();
    // 把本帧编码包挂到块上（无录制下游时该函数直接返回）
    publish_encoded_packet(block, fb);
    push_input_pipe(block);
    // 终点节点，用完还回池子
    m_queue.release(block);
    fflush(stdout);
  }
}

// 把 pending_encoded_ 里攒好的本帧码流挂到块的 "encoded" 槽位。
// 无码流时也挂一个空包：块是循环复用的，不覆盖会让下游读到上一帧残留在槽位里的包。
void PushNode::publish_encoded_packet(pool::MemBlock *block, FrameBuffer *fb)
{
  // ★ 每帧重算「下游要不要编码包」，而不是只用 start() 时的那一次快照（2026-12-09）：
  //   通信指令 record.enable 能在**运行期**打开录制。start() 那次扫描看到的是配置里
  //   `enable=false` → publish_encoded_ 恒 false → 命令打开了录制却一段都录不到，
  //   RecordNode 那边只会打一行"块上没有编码包"，看起来像录像节点的 bug。
  //   代价：每帧遍历 next_nodes_ + 每个下游一次虚函数调用（30 fps、1~2 个下游，
  //   纳秒量级），相对一次编码（毫秒级）可忽略。
  publish_encoded_ = false;
  for (std::list<PipelineNode *>::const_iterator it = next_nodes_.begin();
       it != next_nodes_.end(); ++it)
  {
    if (*it && (*it)->wants_encoded_packet())
    {
      publish_encoded_ = true;
      break;
    }
  }

  if (!publish_encoded_ || !block || !block->_memMeta)
    return;

  EncodedPacket *pkt = new EncodedPacket();
  pkt->data.swap(pending_encoded_); // 转移所有权，不再多拷一次
  pending_encoded_.clear();
  pkt->codec = pending_codec_;
  pkt->pts_us = pending_pts_us_;
  pkt->width = fb ? fb->width : width_;
  pkt->height = fb ? fb->height : height_;
  pkt->fps = fps_;
  pkt->keyframe = AnnexBHasIdr(pkt->data.data(), pkt->data.size(), pkt->codec);

  // 槽位即所有权：同名覆盖时旧包由 MemMeta 释放；下游只读不删
  block->_memMeta->set_ptr<EncodedPacket *>("encoded", pkt);
}