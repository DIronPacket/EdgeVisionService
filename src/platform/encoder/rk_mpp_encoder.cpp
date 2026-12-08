#include "rk_mpp_encoder.h"
#include <cstdio>
#include <cstring>
#include <unistd.h>

MppEncoder::MppEncoder() = default;
MppEncoder::~MppEncoder() { close(); }
CodingType MppEncoder::switchCodingType(MppCodingType type)
{
  switch (type)
  {
  case MPP_VIDEO_CodingAVC:
    return VIDEO_CodingH264;
  case MPP_VIDEO_CodingHEVC:
    return VIDEO_CodingH265;
  default:
    break;
  }
  return VIDEO_CodingH264;
}
MppCodingType MppEncoder::switchCodingType(CodingType type)
{
  switch (type)
  {
  case VIDEO_CodingH264:
    return MPP_VIDEO_CodingAVC;
  case VIDEO_CodingH265:
    return MPP_VIDEO_CodingHEVC;
  default:
    break;
  }
  return MPP_VIDEO_CodingAVC;
}
bool MppEncoder::open(int w, int h, CodingType type, int fps, int bitrate_kbps,
                      int gop)
{
  if (m_opened)
    return false;
  MPP_RET ret = MPP_OK;
  m_width = w;
  m_height = h;
  m_fps = fps;
  m_bitrate = (uint64_t)bitrate_kbps * 1000;
  // IDR 间隔：配置 <=0 时兜底成 fps（1 秒一个 I 帧）。
  // 这个值不是"画质参数"而是**延迟参数**：RTSP 播放端只能从 IDR 起解码，服务端
  // 给新客户端补的是上一个 IDR 之后的缓存，间隔 5 s 就意味着一连上先落后 0~5 s，
  // 而且之后媒体时间轴 1:1 前进、永远追不回来（BUG_CASES §2.52）。
  m_gop = (gop > 0) ? gop : ((fps > 0) ? fps : 30);

  ret = mpp_create(&m_mpp_ctx, &m_mpp_api);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP Encoder Error: mpp_create fail ret:%d\n", ret);
    return false;
  }

  m_encoding_type = switchCodingType(type);
  ret = mpp_init(m_mpp_ctx, MPP_CTX_ENC, m_encoding_type);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP Encoder Error: mpp_init fail ret:%d\n", ret);
    mpp_destroy(m_mpp_ctx);
    m_mpp_ctx = nullptr;
    m_mpp_api = nullptr;
    return false;
  }

  // 输入缓冲的缓冲组：显式 DRM（与池块 frame_mem.cpp 同类型，非 cacheable）。
  // 见 rk_mpp_encoder.h 里 m_frm_grp 的说明；失败不致命，退回 MPP 默认组（旧行为）。
  {
    MPP_RET gret = mpp_buffer_group_get_internal(&m_frm_grp, MPP_BUFFER_TYPE_DRM);
    if (gret != MPP_OK || !m_frm_grp)
    {
      m_frm_grp = nullptr;
      fprintf(stderr,
              "MPP Encoder Warn: DRM 缓冲组创建失败 ret:%d，回退 MPP 默认组"
              "（运动画面可能出现横条，见 BUG_CASES §2.53）\n",
              gret);
    }
    else
    {
      // 0/0 = 单块与总量都不限（同 frame_mem.cpp：别照搬 80MB 默认上限）
      mpp_buffer_group_limit_config(m_frm_grp, 0, 0);
    }
  }

  MppEncCfg cfg = nullptr;
  mpp_enc_cfg_init(&cfg);
  ret = m_mpp_api->control(m_mpp_ctx, MPP_ENC_GET_CFG, cfg);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP_ENC_GET_CFG fail ret:%d\n", ret);
    mpp_destroy(m_mpp_ctx);
    m_mpp_ctx = nullptr;
    m_mpp_api = nullptr;
    mpp_enc_cfg_deinit(cfg);
    if (m_frm_grp) // 失败分支同样要放组（§2.4：取到的东西所有失败分支都要还）
    {
      mpp_buffer_group_put(m_frm_grp);
      m_frm_grp = nullptr;
    }
    return false;
  }

  // prep配置
  // hor_stride 128 对齐、ver_stride **16 对齐**：H.264 的宏块行 / H.265 的 CTU 行
  // 都按 16 行对齐去读，1080 不是 16 的倍数（1088 才是）。原来直接把 h 传给
  // ver_stride，编码器最后一行 CTU 会读到缓冲区末尾之外：Y 多读 8 行、
  // UV 再多读 4 行（1080p 共 23040 字节越界）。对齐值同时决定 encode() 里
  // mpp_buffer_get 的尺寸与逐行拷贝的落点，两处必须用同一对 m_*_stride。
  m_hor_stride = ((w + 127) / 128) * 128;
  m_ver_stride = ((h + 15) / 16) * 16;
  mpp_enc_cfg_set_s32(cfg, "prep:width", w);
  mpp_enc_cfg_set_s32(cfg, "prep:height", h);
  mpp_enc_cfg_set_s32(cfg, "prep:hor_stride", m_hor_stride);
  mpp_enc_cfg_set_s32(cfg, "prep:ver_stride", m_ver_stride);
  mpp_enc_cfg_set_s32(cfg, "prep:format", MPP_FMT_YUV420SP);

  // // rc CBR配置
  // uint64_t target_bps = (uint64_t)bitrate_kbps * 1000;
  // mpp_enc_cfg_set_s32(cfg, "rc:mode", MPP_ENC_RC_MODE_CBR); //恒定码率
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_target", target_bps);
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_min", target_bps * 8 / 10);
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_max", target_bps * 12 / 10);

  // // // rc VBR配置
  // uint64_t target_bps = (uint64_t)bitrate_kbps * 1000;
  // mpp_enc_cfg_set_s32(cfg, "rc:mode", MPP_ENC_RC_MODE_VBR); // VBR动态码率
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_target", target_bps);      // 期望平均码率
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_min", target_bps * 5 / 10); // 最低平均码率
  // mpp_enc_cfg_set_u64(cfg, "rc:bps_max", target_bps * 12 / 10);// 瞬时码率硬上限，防止爆码

  // // 新版帧率配置，替代旧的 rc:fps_num / rc:fps_den
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", fps);
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denom", 1);
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_out_flex", 0);
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", fps);
  // mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denom", 1);
  // mpp_enc_cfg_set_s32(cfg, "rc:gop", fps * 5);
  // // ========== 新增画质QP参数 ==========
  // mpp_enc_cfg_set_s32(cfg, "rc:qp_init", 32);    // 初始QP
  // mpp_enc_cfg_set_s32(cfg, "rc:qp_min", 26);    // 最小QP（最好画质上限）
  // mpp_enc_cfg_set_s32(cfg, "rc:qp_max", 40);    // 最大QP（最差画质上限）
  // mpp_enc_cfg_set_s32(cfg, "rc:qp_step", 4);    // 相邻帧QP最大变化步长，防止画面剧烈闪烁

  // - QP=30：画质更好，码率高，文件更大（你现在情况）
  // - QP=32：画质略降，码率下降
  // - QP=34：画质≈原 H264，预期码率 420~520kb，10 秒视频裸流大概 530~650KB，就能小于原来 H264 的 856KB
  // - QP=36：画质低于源 H264，码率更低
  // rc FIXQP 配置，本地存储 1080*1920 30fps
  mpp_enc_cfg_set_s32(cfg, "rc:mode", MPP_ENC_RC_MODE_FIXQP);
  mpp_enc_cfg_set_s32(cfg, "rc:qp_init", 33);
  mpp_enc_cfg_set_s32(cfg, "rc:qp_min", 33);
  mpp_enc_cfg_set_s32(cfg, "rc:qp_max", 33);
  mpp_enc_cfg_set_s32(cfg, "rc:gop", m_gop); // IDR 间隔（帧）：配置值 <=0 → fps（1 s 一个 I 帧）
  mpp_enc_cfg_set_s32(cfg, "prep:split_sps_pps", 1);

  // 帧率配置保留
  mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
  mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", fps);
  mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denom", 1);
  mpp_enc_cfg_set_s32(cfg, "rc:fps_out_flex", 0);
  mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", fps);
  mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denom", 1);

  ret = m_mpp_api->control(m_mpp_ctx, MPP_ENC_SET_CFG, cfg);
  mpp_enc_cfg_deinit(cfg);

  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP_ENC_SET_CFG failed ret:%d\n", ret);
    mpp_destroy(m_mpp_ctx);
    m_mpp_ctx = nullptr;
    m_mpp_api = nullptr;
    if (m_frm_grp)
    {
      mpp_buffer_group_put(m_frm_grp);
      m_frm_grp = nullptr;
    }
    return false;
  }

  m_opened = true;
  fprintf(stdout,
          "MPP Encoder Info: open success w=%d h=%d fps=%d gop=%d(帧, %.1fs) bitrate=%llu\n",
          w, h, fps, m_gop, (fps > 0 ? (double)m_gop / fps : 0.0),
          (unsigned long long)m_bitrate);
  return true;
}
bool MppEncoder::encode(FrameBuffer *fb)
{
  if (!m_opened || !m_mpp_ctx || !m_mpp_api)
    return false;
  if (fb->fmt != PixelFormat::FMT_NV12)
  {
    fprintf(stderr, "MPP Encoder Error: only support FMT_NV12\n");
    return false;
  }

  MPP_RET ret = MPP_OK;
  MppFrame frame = nullptr;
  MppPacket packet = nullptr;

  ret = mpp_frame_init(&frame);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP Encoder Error: mpp_frame_init fail\n");
    return false;
  }

  // 设置帧信息
  mpp_frame_set_width(frame, fb->width);
  mpp_frame_set_height(frame, fb->height);
  // 与 open() 里的 prep:hor_stride / prep:ver_stride 严格一致：
  // ver_stride 是**对齐后**的行数（1080 → 1088），不是画面高。
  mpp_frame_set_hor_stride(frame, m_hor_stride);
  mpp_frame_set_ver_stride(frame, m_ver_stride);
  mpp_frame_set_fmt(frame, MPP_FMT_YUV420SP);
  mpp_frame_set_pts(frame, fb->timestamp_ms * 1000); // 单位微秒

  // 把 FrameBuffer 的数据拷进 MppBuffer（NV12：Y 占 hor*ver、UV 紧跟其后，offset =
  // hor_stride * ver_stride）。
  //
  // 【必须逐行逐平面拷】两条历史教训叠在这段代码上：
  //   · 平面偏移：`FrameBuffer::data[1]` 的偏移由 `BindDataPointers()` 按**池块**分辨率算
  //     （`data[1] = base + stride[0] * 池块高`），**不**等于 `stride[0] * 本帧高`。本帧比池块
  //     小时（1024x576 的 mp4 跑在 1920x1080 池块上）一次性 memcpy 会把「本帧 Y 之后的内存残影」
  //     当成 UV → 播放端 Y 正常、UV 大块绿斑（P0-13）。
  //   · 行对齐：`ver_stride` 是**对齐后**的行数（1080 → 1088）。缓冲必须按 1088 分配，否则
  //     编码器最后一行 CTU 读到缓冲之外（本函数下方逐行拷的部分，BUG_CASES §2.51）。
  // 所以：每行只拷 `min(画面宽, hor_stride)` 字节，Y / UV 各自从自己的平面起算。
  if (!fb->data[0] || !fb->data[1] || fb->width <= 0 || fb->height <= 0)
  {
    fprintf(stderr, "MPP Encoder Error: fb->data[0]/data[1] invalid\n");
    mpp_frame_deinit(&frame);
    return false;
  }
  const int src_stride_y = (fb->stride[0] > 0) ? fb->stride[0] : fb->width;
  const int src_stride_uv = (fb->stride[1] > 0) ? fb->stride[1] : fb->width;
  const size_t y_bytes = static_cast<size_t>(m_hor_stride) *
                         static_cast<size_t>(m_ver_stride);
  const size_t uv_bytes = y_bytes / 2;

  MppBuffer buf = nullptr;
  // 用编码器自己的 DRM 组取输入缓冲（见头文件 m_frm_grp 的说明）；
  // 组没建起来时 m_frm_grp 是 nullptr，语义等同旧代码的「MPP 默认组」。
  ret = mpp_buffer_get(m_frm_grp, &buf, y_bytes + uv_bytes);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP Encoder Error: mpp_buffer_get fail\n");
    mpp_frame_deinit(&frame);
    return false;
  }
  uint8_t *dst_ptr = static_cast<uint8_t *>(mpp_buffer_get_ptr(buf));
  if (!dst_ptr)
  {
    fprintf(stderr, "MPP Encoder Error: mpp_buffer_get_ptr fail\n");
    mpp_buffer_put(buf);
    mpp_frame_deinit(&frame);
    return false;
  }

  // 逐**行**按平面拷贝（原来的做法是「从 data[0] 起 data_size 字节一次性 memcpy」：
  // 源 stride 与 hor_stride 不等、或源高 < ver_stride 时都会错位）。这里：
  //   · 源每行只拷 min(画面宽, hor_stride) 字节，padding 列不碰；
  //   · padding 列与尾部 padding 行先整块填「标准黑」（Y=16 / UV=128），
  //     让编码器在界外读到的是确定值，而不是上一帧/别的链路残留的内存。
  const int copy_w = (fb->width < m_hor_stride) ? fb->width : m_hor_stride;
  std::memset(dst_ptr, 16, y_bytes);
  std::memset(dst_ptr + y_bytes, 128, uv_bytes);
  for (int r = 0; r < fb->height; ++r)
  {
    std::memcpy(dst_ptr + static_cast<size_t>(r) * m_hor_stride,
                fb->data[0] + static_cast<size_t>(r) * src_stride_y, copy_w);
  }
  for (int r = 0; r < fb->height / 2; ++r)
  {
    std::memcpy(dst_ptr + y_bytes + static_cast<size_t>(r) * m_hor_stride,
                fb->data[1] + static_cast<size_t>(r) * src_stride_uv, copy_w);
  }
  // CPU 写完 → 交给 VPU 之前做一次 cache 同步。
  // DRM（非 cacheable）映射上是空操作；一旦缓冲组退化成 cached 映射（dma-heap），
  // 这一步就是**必需**的：不做的话 VPU 按 DMA 去物理内存读到的是旧行，运动画面上会
  // 散落 1 像素高的横条（静止时新旧像素相同所以看不出来）。BUG_CASES §2.53。
  mpp_buffer_sync_end(buf);
  mpp_frame_set_buffer(frame, buf);
  mpp_buffer_put(buf);
  // 送入编码
  ret = m_mpp_api->encode_put_frame(m_mpp_ctx, frame);
  if (ret != MPP_OK)
  {
    fprintf(stderr, "MPP Encoder Error: encode_put_frame fail ret:%d\n", ret);
    // mpp_buffer_put(buf);
    mpp_frame_deinit(&frame);
    return false;
  }

  // 循环取出编码后的码流包
  do
  {
    ret = m_mpp_api->encode_get_packet(m_mpp_ctx, &packet);
    if (ret != MPP_OK)
    {
      fprintf(stderr, "MPP Encoder Error: encode_get_packet ret:%d\n", ret);
      break;
    }
    if (!packet)
      break;

    void *stream_ptr = mpp_packet_get_pos(packet);
    size_t stream_len = mpp_packet_get_length(packet);
    if (m_cb && stream_len > 0)
    {
      uint64_t pts_us = fb->timestamp_ms * 1000;
      m_cb(reinterpret_cast<uint8_t *>(stream_ptr), stream_len, switchCodingType(m_encoding_type), pts_us, m_user_arg);
    }

    mpp_packet_deinit(&packet);
  } while (ret == MPP_OK);

  mpp_frame_deinit(&frame);
  return true;
}

void MppEncoder::set_encode_callback(EncodeCallback cb, void *user_arg)
{
  m_cb = cb;
  m_user_arg = user_arg;
}

void MppEncoder::close()
{
  if (m_mpp_ctx)
  {
    mpp_destroy(m_mpp_ctx);
    m_mpp_ctx = nullptr;
  }
  // 先 destroy ctx 再放组：ctx 内部可能还持有本组缓冲的引用（与 mpp_buffer_put 同序）。
  if (m_frm_grp)
  {
    mpp_buffer_group_put(m_frm_grp);
    m_frm_grp = nullptr;
  }
  m_cb = nullptr;
  m_user_arg = nullptr;
  m_opened = false;
}

bool MppEncoder::is_opened() const { return m_opened; }

// ---------------------------------------------------------------------------
// 平台层工厂：唯一一处 new MppEncoder()。
// 上层（pipeline/module_push）只通过 EncoderInterface* 用它，见
// src/platform/include/encoder_interface.h 的说明。
// ---------------------------------------------------------------------------
std::unique_ptr<EncoderInterface> CreateEncoder()
{
    return std::unique_ptr<EncoderInterface>(new MppEncoder());
}
