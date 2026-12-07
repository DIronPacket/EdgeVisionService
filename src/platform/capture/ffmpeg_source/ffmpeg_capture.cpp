#include "ffmpeg_capture.h"
#include <chrono>
#include <cstdio>
#include <cstring>

FfmpegCapture::FfmpegCapture() {}

FfmpegCapture::~FfmpegCapture() { close(); }

// ==========================================
// open() / open_demux() 共用：打开容器 + 找到视频流
//   ★ 从原 open() 原样搬出来（除建软解器以外的全部），行为不变：
//     软解路径 open() 之后接着 avcodec_open2；demux 路径 open_demux() 不做解码器。
// ==========================================
bool FfmpegCapture::OpenInput(const std::string &src)
{
  m_fmt_ctx = avformat_alloc_context();

  AVDictionary *options = nullptr;
  const AVInputFormat *ifmt = nullptr;

  // ==========================================
  // 1. 判断输入源类型
  // ==========================================
  if (src.find("/dev/video") == 0)
  {
    // 【场景 A】本地 USB 摄像头 (V4L2)
    ifmt = av_find_input_format("v4l2");
    if (!ifmt)
    {
      printf("Error: v4l2 input format not found!\n");
      return false;
    }

    // 强制指定参数（根据你 v4l2-ctl 看到的情况）
    av_dict_set(&options, "input_format", "yuyv422", 0); // 或 "mjpeg"
    av_dict_set(&options, "framerate", "30", 0);
    av_dict_set(&options, "video_size", "1920x1080", 0);

    printf("[FfmpegCapture] Opening Camera: %s\n", src.c_str());
  }
  else if (src.find("rtsp://") == 0 || src.find("rtmp://") == 0 || src.find("http://") == 0)
  {
    // 【场景 B】网络流 (RTSP/RTMP/HTTP)
    // 设置超时，防止断流时无限卡死
    av_dict_set(&options, "stimeout", "5000000", 0);    // 5秒超时 (微秒)
    av_dict_set(&options, "buffer_size", "1316000", 0); // 加大缓冲区
    // 如果是 UDP 容易丢包，可以加上强制 TCP 传输（如果服务器支持）
    // av_dict_set(&options, "rtsp_transport", "tcp", 0);

    printf("[FfmpegCapture] Opening Network Stream: %s\n", src.c_str());
  }
  else
  {
    // 【场景 C】本地文件
    printf("[FfmpegCapture] Opening Local File: %s\n", src.c_str());
  }

  int ret = avformat_open_input(&m_fmt_ctx, src.c_str(), nullptr, nullptr);
  if (ret < 0)
    return false;

  ret = avformat_find_stream_info(m_fmt_ctx, nullptr);
  if (ret < 0)
  {
    avformat_close_input(&m_fmt_ctx);
    m_fmt_ctx = nullptr;
    return false;
  }

  m_video_idx =
      av_find_best_stream(m_fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (m_video_idx < 0)
  {
    avformat_close_input(&m_fmt_ctx);
    m_fmt_ctx = nullptr;
    return false;
  }
  m_video_stream = m_fmt_ctx->streams[m_video_idx];
  return true;
}

bool FfmpegCapture::open(const std::string &src)
{
  release();
  if (!OpenInput(src))
    return false;

  // ---- 以下与原实现一致：建软解器（read_frame 用）----
  m_codec = avcodec_find_decoder(m_video_stream->codecpar->codec_id);
  if (!m_codec)
    return false;

  m_codec_ctx = avcodec_alloc_context3(m_codec);
  avcodec_parameters_to_context(m_codec_ctx, m_video_stream->codecpar);
  int ret = avcodec_open2(m_codec_ctx, m_codec, nullptr);
  if (ret < 0)
  {
    avcodec_free_context(&m_codec_ctx);
    avformat_close_input(&m_fmt_ctx);
    m_fmt_ctx = nullptr;
    return false;
  }

  m_pkt = av_packet_alloc();
  m_frame_raw = av_frame_alloc();
  m_frame_dst = av_frame_alloc();

  m_opened = true;
  return true;
}

// ==========================================
// 【核心修改】传入 FrameBuffer*
// ==========================================
bool FfmpegCapture::read_frame(FrameBuffer *out_frame)
{
  // ★ 守卫：open_demux() 只 demux、不建软解器（m_codec_ctx == nullptr），
  //   此时若误调 read_frame，旧写法会直接 avcodec_send_packet(nullptr, ...) 崩掉。
  if (!m_opened || !out_frame || !m_codec_ctx || !m_fmt_ctx)
    return false;

  while (av_read_frame(m_fmt_ctx, m_pkt) >= 0)
  {
    if (m_pkt->stream_index == m_video_idx)
    {
      avcodec_send_packet(m_codec_ctx, m_pkt);
      int ret = avcodec_receive_frame(m_codec_ctx, m_frame_raw);
      if (ret == 0)
      {
        // 传入指针给 transfer_frame 进行数据写入
        // printf("successfully receive frame , input frame:%p\n",
        // out_frame);
        bool ok = transfer_frame(m_frame_raw, out_frame);
        av_packet_unref(m_pkt);
        return ok;
      }
    }
    av_packet_unref(m_pkt);
  }
  return false;
}

// ==========================================
// 【核心修改】数据直接写入传入的 FrameBuffer*
// ==========================================
bool FfmpegCapture::transfer_frame(AVFrame *av_frame, FrameBuffer *out_frame)
{
  if (!av_frame || !out_frame)
    return false;
  // printf("pre trans frame\n");
  int w = av_frame->width;
  int h = av_frame->height;
  enum AVPixelFormat dst_fmt = AV_PIX_FMT_NV12;

  // FFmpeg 硬解常见对齐（1080 -> 1152 或 1088，取决于具体实现，这里按你的写法）
  int hw_stride = ((w + 127) / 128) * 128;
  size_t buf_size = (size_t)hw_stride * h * 3 / 2;

  // 【极度重要】校验外部传进来的缓冲区是否足够大
  if (out_frame->capacity < buf_size)
  {
    printf("FfmpegCapture Error: FrameBuffer capacity (%zu) is smaller than "
           "required (%zu). Check MediaPool config!\n",
           out_frame->capacity, buf_size);
    return false;
  }

  // 外部必须已经把 out_frame->data 指向了 MediaBlock 里的物理内存
  if (!out_frame->data)
  {
    printf("FfmpegCapture Error: out_frame->data is nullptr!\n");
    return false;
  }

  // printf("pre get scale,out-frame:%p\n",out_frame);
  m_sws_ctx = sws_getCachedContext(
      m_sws_ctx, w, h, (enum AVPixelFormat)av_frame->format, w, h, dst_fmt,
      SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!m_sws_ctx)
  {
    printf("failed get cached sws_ctx context\n");
    return false;
  }

  // 计算 Y 和 UV 的物理指针偏移（直接指向池子里的物理内存）
  // 【P0-14】写入前按本链路分辨率重绑视图：池块被多链路共享，FrameBuffer 的
  // width/height/stride 是块级状态，V4L2 等其它采集会把视图改成自己的分辨率后
  // 归还池子。视图过期时 data[1] 会指向错误的 UV 偏移、stride 也会错 —— 必须
  // 按本次输出的 (w, h) 重算（align=128 与下面 hw_stride 的算法一致）。
  if (!out_frame->BindMemory(out_frame->data[0], w, h, PixelFormat::FMT_NV12, 128))
  {
    printf("FfmpegCapture Error: BindMemory failed (%dx%d)\n", w, h);
    return false;
  }
  uint8_t *y_ptr = out_frame->data[0];
  uint8_t *uv_ptr = out_frame->data[1];

  uint8_t *dst_data[4] = {y_ptr, uv_ptr, nullptr, nullptr};
  int dst_stride[4] = {hw_stride, hw_stride, 0, 0}; // ✅ swscale按1152行跨度输出
  // printf("pre scale frame\n");
  int ret_h = sws_scale(m_sws_ctx, av_frame->data, av_frame->linesize, 0, h,
                        dst_data, dst_stride);

  if (ret_h != h)
  {
    printf("ret_h != h,ret_h:%d  h:%d y_ptr:%p uv_ptr:%p \n",
           ret_h, h, y_ptr, uv_ptr);
    return false;
  }

  // ==========================================
  // 更新 FrameBuffer 的元数据
  // ==========================================
  out_frame->width = w;
  out_frame->height = h;
  out_frame->stride[0] = out_frame->stride[1] = hw_stride;
  out_frame->fmt = PixelFormat::FMT_NV12;
  out_frame->data_size = buf_size; // 实际写入的大小

  auto ts = std::chrono::system_clock::now().time_since_epoch();
  out_frame->timestamp_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(ts).count();
  // printf("successfully  trans frame\n");
  return true;
}

// ==========================================
// 【新通路】只 demux、不解码：给 MPP 硬解 / 录制 / 推流直接供裸码流
//
// 与 read_frame() 的关系：read_frame = 拉流 + 软解 + sws_scale 写池块（旧路径，原样保留）；
// 这里只把**容器里的编码包**取出来，一个字节都不解 —— CPU 成本几乎为零，
// 解码交给 MppDecoder（VPU）。mp4 三路原来全压在 CPU 软解上，这条是它的替代路径。
// ==========================================
bool FfmpegCapture::open_demux(const std::string &src)
{
  release();
  if (!OpenInput(src))
    return false;

  m_pkt = av_packet_alloc();     // demux 出来的原始包（可能 AVCC 长度前缀）
  m_pkt_out = av_packet_alloc(); // BSF 输出包（Annex-B），read_packet 的视图指向它
  if (!m_pkt || !m_pkt_out)
  {
    release();
    return false;
  }
  m_opened = true;
  return true;
}

bool FfmpegCapture::EnsureAnnexBBsf()
{
  if (m_bsf_ctx)
    return true;
  if (m_bsf_failed || !m_video_stream)
    return false; // 失败只记一次：每包重试只会刷屏，行为也不会变好

  // 只有 H264/H265 的 mp4/mov 是 AVCC（长度前缀 + avcC/hvcC extradata），
  // 需要 BSF 转成 Annex-B；其它编码（MJPEG 等）本来就没有起始码概念。
  const AVCodecID cid = m_video_stream->codecpar->codec_id;
  const char *name = nullptr;
  if (cid == AV_CODEC_ID_H264)
    name = "h264_mp4toannexb";
  else if (cid == AV_CODEC_ID_HEVC)
    name = "hevc_mp4toannexb";

  const AVBitStreamFilter *f = name ? av_bsf_get_by_name(name) : nullptr;
  if (!f)
  {
    m_bsf_failed = true;
    return false;
  }
  if (av_bsf_alloc(f, &m_bsf_ctx) < 0)
  {
    m_bsf_failed = true;
    m_bsf_ctx = nullptr;
    return false;
  }

  // BSF 必须拿到流的**参数集**（avcC/hvcC extradata）才能补 SPS/PPS；
  // 这一步漏了会「能转起始码但首包没有参数集」→ 硬解报错/黑屏。
  if (avcodec_parameters_copy(m_bsf_ctx->par_in, m_video_stream->codecpar) < 0)
  {
    av_bsf_free(&m_bsf_ctx);
    m_bsf_failed = true;
    return false;
  }
  m_bsf_ctx->time_base_in = m_video_stream->time_base;

  if (av_bsf_init(m_bsf_ctx) < 0)
  {
    av_bsf_free(&m_bsf_ctx);
    m_bsf_failed = true;
    return false;
  }
  return true;
}

// 时间戳统一成毫秒。mp4 的第一包常见 pts=AV_NOPTS_VALUE，这里按
// 「上一包 + 1/帧率」兜底：宁可自己生成单调时间戳，也不要给调用方 int64 最小值。
int64_t FfmpegCapture::ToMs(int64_t ts, AVRational tb)
{
  if (ts != AV_NOPTS_VALUE && tb.num > 0 && tb.den > 0)
  {
    m_last_pts_ms = av_rescale_q(ts, tb, AVRational{1, 1000});
    return m_last_pts_ms;
  }

  // 兜底间隔：优先用流的平均帧率，取不到就按 25fps
  AVRational fr = av_guess_frame_rate(m_fmt_ctx, m_video_stream, nullptr);
  int64_t step_ms = 40;
  if (fr.num > 0 && fr.den > 0)
  {
    const double fps = av_q2d(fr);
    if (fps > 0.1 && fps < 1000.0)
      step_ms = static_cast<int64_t>(1000.0 / fps);
  }
  m_last_pts_ms = (m_last_pts_ms < 0) ? 0 : m_last_pts_ms + step_ms;
  return m_last_pts_ms;
}

// 从 Annex-B 码流里挑出参数集 NAL 段（带 4 字节起始码）存起来。
// 为什么需要：mp4 切段 / 半路接入的源，首包可能不是 IDR、也不带 SPS/PPS；
// 这时把它们单独交给 MppDecoder::set_extradata()，解析器才能立刻工作。
void FfmpegCapture::ExtractParamSets(const uint8_t *data, size_t len)
{
  if (!data || len < 4 || !m_video_stream)
    return;
  const bool hevc = (m_video_stream->codecpar->codec_id == AV_CODEC_ID_HEVC);
  static const uint8_t kStartCode[4] = {0, 0, 0, 1};

  size_t i = 0;
  while (i + 3 < len)
  {
    size_t sc = 0;
    if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
      sc = 3;
    else if (i + 4 < len && data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 &&
             data[i + 3] == 1)
      sc = 4;
    if (sc == 0)
    {
      ++i;
      continue;
    }

    const size_t nal = i + sc;
    if (nal >= len)
      break;

    bool want = false;
    if (hevc)
    {
      const int type = (data[nal] >> 1) & 0x3F;
      want = (type >= 32 && type <= 34); // VPS / SPS / PPS
    }
    else
    {
      const int type = data[nal] & 0x1F;
      want = (type == 7 || type == 8); // SPS / PPS
    }

    // 找下一个起始码确定本 NAL 的结尾
    size_t j = nal;
    while (j + 3 < len)
    {
      if (data[j] == 0 && data[j + 1] == 0 && data[j + 2] == 1)
        break;
      if (j + 4 < len && data[j] == 0 && data[j + 1] == 0 && data[j + 2] == 0 &&
          data[j + 3] == 1)
        break;
      ++j;
    }
    const size_t end = (j < len) ? j : len;

    if (want && end > nal)
    {
      m_param_sets.insert(m_param_sets.end(), kStartCode, kStartCode + 4);
      m_param_sets.insert(m_param_sets.end(), data + nal, data + end);
    }
    i = end;
  }
}

bool FfmpegCapture::read_packet(EncodedPacketView *out)
{
  if (!m_opened || !out || !m_fmt_ctx || !m_video_stream || !m_pkt)
    return false;

  // ---- 1) 取一个**视频**包（音频/字幕包丢掉）----
  while (true)
  {
    const int ret = av_read_frame(m_fmt_ctx, m_pkt);
    if (ret < 0)
      return false; // EOF / 断流
    if (m_pkt->stream_index == m_video_idx)
      break;
    av_packet_unref(m_pkt);
  }

  // ---- 2) 可选：AVCC → Annex-B（mp4/mov 必需，MPP 解析器只吃起始码）----
  AVPacket *pkt = m_pkt;
  AVRational tb = m_video_stream->time_base;
  if (m_annexb_output && EnsureAnnexBBsf())
  {
    // av_bsf_send_packet 会接管 m_pkt 的所有权（内部 move ref）→ 之后不能再 unref
    if (av_bsf_send_packet(m_bsf_ctx, m_pkt) < 0)
    {
      av_packet_unref(m_pkt);
      return false;
    }
    if (av_bsf_receive_packet(m_bsf_ctx, m_pkt_out) < 0)
      return false; // 1:1 过滤器正常不会 EAGAIN；真出现就丢这一包
    pkt = m_pkt_out;
    tb = m_bsf_ctx->time_base_out;
  }

  // ---- 3) 首个包顺手抽参数集（给硬解预热用，抽到就不再抽）----
  if (m_param_sets.empty())
    ExtractParamSets(pkt->data, static_cast<size_t>(pkt->size));

  // ---- 4) 填视图（data 指向内部缓冲，下次调用前有效）----
  out->data = pkt->data;
  out->size = static_cast<size_t>(pkt->size);
  out->pts_ms = ToMs(pkt->pts, tb);
  out->dts_ms = (pkt->dts != AV_NOPTS_VALUE)
                    ? av_rescale_q(pkt->dts, tb, AVRational{1, 1000})
                    : out->pts_ms;
  out->key = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
  ++m_pkt_count;
  return true;
}

const uint8_t *FfmpegCapture::extradata(size_t *len)
{
  if (len)
    *len = m_param_sets.size();
  if (!m_param_sets.empty())
    return m_param_sets.data();

  // 还没读过包：只有当流的 extradata 本身就是 Annex-B（RTSP/TS 源）时才能直接给；
  // mp4 的 avcC/hvcC 是「长度前缀的配置记录」，不是码流，不能当参数集喂给解码器。
  if (len)
    *len = 0;
  const AVCodecParameters *par = m_video_stream ? m_video_stream->codecpar : nullptr;
  if (par && par->extradata && par->extradata_size >= 4 && par->extradata[0] == 0 &&
      par->extradata[1] == 0 && par->extradata[2] == 0 && par->extradata[3] == 1)
  {
    if (len)
      *len = static_cast<size_t>(par->extradata_size);
    return par->extradata;
  }
  return nullptr;
}

void FfmpegCapture::close()
{
  release();
  m_opened = false;
}

bool FfmpegCapture::is_opened() const { return m_opened; }

void FfmpegCapture::release()
{
  if (m_sws_ctx)
  {
    sws_freeContext(m_sws_ctx);
    m_sws_ctx = nullptr;
  }
  if (m_frame_dst)
    av_frame_free(&m_frame_dst);
  if (m_frame_raw)
    av_frame_free(&m_frame_raw);
  if (m_pkt)
    av_packet_free(&m_pkt);
  // ---- demux-only 通路的资源：不放会在第二次 open_demux 时泄漏 BSF / 输出包 ----
  if (m_pkt_out)
    av_packet_free(&m_pkt_out);
  if (m_bsf_ctx)
    av_bsf_free(&m_bsf_ctx);
  if (m_codec_ctx)
    avcodec_free_context(&m_codec_ctx);
  if (m_fmt_ctx)
    avformat_close_input(&m_fmt_ctx);

  m_video_idx = -1;
  m_video_stream = nullptr;
  m_codec = nullptr;
  m_fmt_ctx = nullptr;
  m_codec_ctx = nullptr;
  // demux 通路的每流状态一并复位：下次 open_demux 从「没建过 BSF」重新开始
  m_bsf_failed = false;
  m_param_sets.clear();
  m_last_pts_ms = -1;
  m_pkt_count = 0;
}