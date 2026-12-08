#include "v4l2_capture.h"
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <sstream>
#include <vector>
#include <iostream>
#include <chrono>
#include <fstream>

extern "C"
{
#include <libswscale/swscale.h>
// MJPG 源（2026-12-08）：相机输出 JPEG 压缩帧，用 libavcodec 软解成 NV12。
// 为什么不是 MPP 硬解：本机 MPP 的 jpeg 解码器没起来（探针跑 mpp_init(MJPEG) 成功
// 但 decode_get_frame 永远拿不到帧，日志 `mpp_platform: client 12 driver is not ready!`），
// 而软解实测 1080p 299 fps（纯解码）/ 116 fps（含转 NV12），30 fps 只需 ~10% 单核。
#include <libavcodec/avcodec.h>
}

V4l2Capture::V4l2Capture() = default;
V4l2Capture::~V4l2Capture() { close(); }

bool V4l2Capture::parse_src_param(const std::string &src, std::string &dev_path, int &w, int &h, PixelFormat &fmt, int &fps)
{
    std::vector<std::string> segs;
    std::stringstream ss(src);
    std::string item;
    while (std::getline(ss, item, ':'))
    {
        segs.push_back(item);
    }
    if (segs.size() != 5)
        return false;

    dev_path = segs[0];
    w = std::stoi(segs[1]);
    h = std::stoi(segs[2]);
    fps = std::stoi(segs[4]);

    m_src_mjpeg = false;
    if (segs[3] == "NV12")
        fmt = PixelFormat::FMT_NV12;
    else if (segs[3] == "YUV420P")
        fmt = PixelFormat::FMT_YUV420P;
    else if (segs[3] == "MJPG" || segs[3] == "MJPEG")
    {
        // 相机的第三种像素格式：输出 JPEG 压缩帧（UVC 的 MJPG）。
        // 为什么需要它：USB2 带不动 1080p 的 YUYV（1920*1080*2B*30 ≈ 124 MB/s），
        // 该相机 YUYV 1080p 只给 5 fps，而 MJPG 1080p 能给 30 fps —— 想要真 1080p30
        // 只能走这条；否则 640x480 采集 + RGA 放大 3 倍（横向 3×、纵向 2.25×，
        // 画幅比例还会变），运动时整幅糊成一片，看着就是「残影」。
        // 解出来的像素布局仍是 NV12，所以 fmt 记 NV12。
        fmt = PixelFormat::FMT_NV12;
        m_src_mjpeg = true;
    }
    else
        return false;

    return true;
}

void V4l2Capture::set_output_size(int w, int h)
{
    // NV12 要求宽高为偶数；sws 上下文在 open() 里按该尺寸创建，所以必须先调用本函数
    if (w <= 0 || h <= 0 || (w % 2) != 0 || (h % 2) != 0)
    {
        std::cerr << "V4l2Capture: 非法输出分辨率 " << w << "x" << h
                  << "（需为正偶数），保持 " << m_dst_width << "x" << m_dst_height << std::endl;
        return;
    }
    m_dst_width = w;
    m_dst_height = h;
}

bool V4l2Capture::open(const std::string &src)
{
    if (m_opened)
        return false;

    std::string dev_path;
    if (!parse_src_param(src, dev_path, m_src_width, m_src_height, m_fmt, m_fps))
    {
        std::cerr << "parse src failed: " << src << std::endl;
        return false;
    }
    m_dup_dropped = 0; // 重复帧计数按会话统计（每次 open 重新计数）

    m_fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK, 0);
    if (m_fd < 0)
    {
        perror("open v4l2 failed");
        return false;
    }

    // 1. 设置格式
    //    · 默认强制 YUYV（历史行为，未压缩帧 + RGA 零拷贝转 NV12）
    //    · src 第 4 段写 MJPG 时改请求 V4L2_PIX_FMT_MJPEG（压缩帧，见 parse_src_param）
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = m_src_width;
    fmt.fmt.pix.height = m_src_height;
    const unsigned int want_fourcc = m_src_mjpeg ? V4L2_PIX_FMT_MJPEG : V4L2_PIX_FMT_YUYV;
    fmt.fmt.pix.pixelformat = want_fourcc;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;

    if (ioctl(m_fd, VIDIOC_S_FMT, &fmt) < 0)
    {
        perror(m_src_mjpeg ? "VIDIOC_S_FMT MJPEG failed" : "VIDIOC_S_FMT YUYV failed");
        return false;
    }

    // 回读校验：驱动**可以静默**把请求改成它支持的格式/尺寸（README §4 第 4 条的老薄弱点）。
    // 这里必须判死，否则会出现「配置写了 MJPG 1080p，实际给的是 YUYV 640x480」这种
    // 最难查的静默降级 —— 画面糊，但所有日志都"成功"。
    if (fmt.fmt.pix.pixelformat != want_fourcc)
    {
        fprintf(stderr,
                "[V4l2Capture] 驱动拒绝了请求的像素格式 %c%c%c%c，实际给的是 %c%c%c%c"
                "（该设备不支持这种格式；查 v4l2-ctl --list-formats-ext）\n",
                (want_fourcc) & 0xff, (want_fourcc >> 8) & 0xff, (want_fourcc >> 16) & 0xff,
                (want_fourcc >> 24) & 0xff, fmt.fmt.pix.pixelformat & 0xff,
                (fmt.fmt.pix.pixelformat >> 8) & 0xff, (fmt.fmt.pix.pixelformat >> 16) & 0xff,
                (fmt.fmt.pix.pixelformat >> 24) & 0xff);
        return false;
    }
    // 尺寸同样以驱动给的为准（sws / RGA / 解码都按真实尺寸建）
    if (fmt.fmt.pix.width != (unsigned)m_src_width || fmt.fmt.pix.height != (unsigned)m_src_height)
    {
        printf("[V4l2Capture] 驱动把采集尺寸改成 %ux%u（请求 %dx%d）\n",
               fmt.fmt.pix.width, fmt.fmt.pix.height, m_src_width, m_src_height);
        m_src_width = fmt.fmt.pix.width;
        m_src_height = fmt.fmt.pix.height;
    }

    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe.numerator = 1;
    parm.parm.capture.timeperframe.denominator = m_fps;
    if (ioctl(m_fd, VIDIOC_S_PARM, &parm) < 0)
    {
        perror("VIDIOC_S_PARM failed");
    }

    // 2. 申请缓冲区 & MMAP & 入队
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;

    if (ioctl(m_fd, VIDIOC_REQBUFS, &req) < 0)
    {
        perror("VIDIOC_REQBUFS failed");
        return false;
    }

    m_buffers.resize(req.count);
    for (int i = 0; i < req.count; ++i)
    {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;

        if (ioctl(m_fd, VIDIOC_QUERYBUF, &buf) < 0)
            return false;

        m_buffers[i].length = buf.length;
        m_buffers[i].start = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, buf.m.offset);

        if (m_buffers[i].start == MAP_FAILED)
            return false;

        // 顺手把这块内核缓冲导出成 dma-buf：RGA 只认 fd，不认 mmap 出来的 CPU 地址。
        // ★ 失败不是致命错误 —— 这版驱动/这个 UVC 不支持 EXPBUF 就走 sws_scale
        //   （SelectConvertBackend() 会据此二选一）。每个 plane 一条 fd，YUV 打包
        //   格式只有 plane 0。
        struct v4l2_exportbuffer exp;
        memset(&exp, 0, sizeof(exp));
        exp.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        exp.index = i;
        exp.plane = 0;
        exp.flags = O_CLOEXEC;
        if (ioctl(m_fd, VIDIOC_EXPBUF, &exp) == 0)
            m_buffers[i].dma_fd = exp.fd;

        if (ioctl(m_fd, VIDIOC_QBUF, &buf) < 0)
            return false;
    }

    // 3. 开启视频流
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(m_fd, VIDIOC_STREAMON, &type) < 0)
    {
        perror("VIDIOC_STREAMON failed");
        return false;
    }

    // 4. 转换 / 解码后端
    //    · YUYV 源：硬件 2D（RGA）零拷贝优先，不可用/导出失败退 sws_scale
    //    · MJPG 源：libavcodec 软解 → sws 到目标尺寸。这条路径**不用 RGA**：解码
    //      输出在 CPU 内存里（没有 dma-buf），RGA 只认 fd；而且 MJPG 采集本身
    //      就是「源尺寸 == 目标尺寸」，没有缩放需求。
    if (m_src_mjpeg)
    {
        if (!EnsureMjpegDecoder())
        {
            fprintf(stderr, "[V4l2Capture] MJPG 软解初始化失败，本链路放弃（不静默回落 YUYV）\n");
            close();
            return false;
        }
        printf("[V4l2Capture] MJPG %dx%d → NV12 %dx%d 解码后端: avcodec(mjpeg)%s\n",
               m_src_width, m_src_height, m_dst_width, m_dst_height,
               (m_src_width == m_dst_width && m_src_height == m_dst_height) ? "（不缩放）" : "+sws 缩放");
    }
    else
    {
        SelectConvertBackend();
    }
    m_opened = true;
    return true;
}

// ==========================================
// sws 上下文：只给 CPU 回退路径用
// ==========================================
bool V4l2Capture::EnsureSws()
{
    if (m_sws_ctx)
        return true;
    m_sws_ctx = sws_getContext(
        m_src_width, m_src_height, AV_PIX_FMT_YUYV422,
        m_dst_width, m_dst_height, AV_PIX_FMT_NV12,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_sws_ctx)
    {
        fprintf(stderr, "V4l2Capture: sws_getContext 失败（%dx%d YUYV → %dx%d NV12）\n",
                m_src_width, m_src_height, m_dst_width, m_dst_height);
        return false;
    }
    return true;
}

// ==========================================
// 后端二选一（open() 里调一次）
//
// 判据三条，任一不成立就走 sws_scale：
//   ① plat::CreateRga() 的 ready() —— 编译期有后端 + 运行期头/库版本一致；
//   ② 每块 V4L2 缓冲都 EXPBUF 成功 —— 没有 dma-buf fd 就没法让 RGA 直接读；
//   ③ 源宽为偶数 —— YUYV 是 4:2:2，奇数宽会被 RGA 参数闸门拒（提前判定，
//      免得第一帧 blit 失败后才回落，白打一条告警）。
// 为什么不用 sws 也建一份上下文兜底：RGA 真失败时 read_frame() 会就地
// EnsureSws() 补建，没必要在成功路径上多留一份 8 MB 的 sws 内部表。
// ==========================================
void V4l2Capture::SelectConvertBackend()
{
    bool all_exported = !m_buffers.empty();
    for (size_t i = 0; i < m_buffers.size(); ++i)
        if (m_buffers[i].dma_fd < 0)
            all_exported = false;

    m_rga = plat::CreateRga(); // 工厂**不会**返回 NULL（见 rga_interface.h）
    if (m_rga && !m_rga->ready())
    {
        printf("[V4l2Capture] RGA 不可用（%s）：%s\n", m_rga->backend(), m_rga->last_error().c_str());
        delete m_rga;
        m_rga = nullptr;
    }
    if (m_rga && !all_exported)
    {
        printf("[V4l2Capture] VIDIOC_EXPBUF 未导出全部缓冲（驱动不支持 dma-buf），"
               "YUYV→NV12 回退 sws_scale\n");
        delete m_rga;
        m_rga = nullptr;
    }
    if (m_rga && ((m_src_width & 1) != 0 || (m_src_height & 1) != 0))
    {
        // NV12 目标本身已要求偶数（set_output_size 把关）；源 YUYV 只要求宽偶数，
        // 但高为奇数时 RGA 的目标 420 半平面会错半格 —— 一并要求偶数最稳妥。
        printf("[V4l2Capture] 源分辨率 %dx%d 不适合硬件缩放，YUYV→NV12 回退 sws_scale\n",
               m_src_width, m_src_height);
        delete m_rga;
        m_rga = nullptr;
    }
    if (!m_rga)
        EnsureSws();

    printf("[V4l2Capture] YUYV %dx%d → NV12 %dx%d 色转+缩放后端: %s\n", m_src_width,
           m_src_height, m_dst_width, m_dst_height, convert_backend());
}

// ==========================================
// MJPG 源（2026-12-08）：libavcodec 软解 + 重复帧去重
//
// 为什么加这条路径：该相机（UVC「1080P USB Camera」）的格式表里
//   YUYV 1920x1080 → 5 fps（USB2 带宽不够：1920*1080*2B*30 ≈ 124 MB/s）
//   MJPG 1920x1080 → 30 fps（压缩后 ~4.5 MB/s）
// 而采集层原来把 S_FMT 写死成 YUYV，于是「1080p」一直是 640x480 经 RGA 放大来的：
// 横向 3×、纵向 2.25×（4:3 → 16:9 连画幅比例都变了），运动画面必然糊成一片。
// 硬解不可用（本机 MPP 的 jpeg 解码器没起来，探针见 TESTLOG 2026-12-08），
// 软解实测 1080p 299 fps / 含转 NV12 116 fps —— 30 fps 只要 ~10% 单核。
// ==========================================
namespace
{
// JPEG（full range，0..255）→ TV/limited range（16..235）的 Y 查找表。
// MJPEG 从相机解出来通常是 AVCOL_RANGE_JPEG（full range），而 MPP 编码器默认按
// limited range 打 VUI —— 不转换的话播放端黑位/白位会压，对比度不对。
struct YFullToLimited
{
    unsigned char v[256];
    YFullToLimited()
    {
        for (int i = 0; i < 256; ++i)
        {
            int t = ((i * 219 + 127) / 255) + 16;
            v[i] = static_cast<unsigned char>(t < 16 ? 16 : (t > 235 ? 235 : t));
        }
    }
};
const YFullToLimited kYFullToLimited;
} // namespace

bool V4l2Capture::ConvertYuv420ToNv12(const AVFrame *src, FrameBuffer *dst)
{
    if (!src || !dst)
        return false;
    const int w = m_dst_width;
    const int h = m_dst_height;
    const int dy_ls = dst->stride[0];
    const int duv_ls = dst->stride[1];
    if (!dst->data[0] || !dst->data[1] || !src->data[0] || !src->data[1] || !src->data[2])
        return false;
    if (dy_ls < w || duv_ls < w || src->linesize[0] < w || src->linesize[1] < w / 2)
        return false;

    const bool full_range = (src->color_range == AVCOL_RANGE_JPEG);
    // Y 平面：full range 时逐像素查表（JPEG → TV range），否则等价 memcpy
    for (int r = 0; r < h; ++r)
    {
        const uint8_t *s = src->data[0] + static_cast<size_t>(r) * src->linesize[0];
        uint8_t *d = dst->data[0] + static_cast<size_t>(r) * dy_ls;
        if (full_range)
        {
            const unsigned char *lut = kYFullToLimited.v;
            for (int c = 0; c < w; ++c)
                d[c] = lut[s[c]];
        }
        else
        {
            std::memcpy(d, s, static_cast<size_t>(w));
        }
    }
    // UV：平面 → 交织（NV12 的 UV 平面每行 W 字节，U/V 交替）
    for (int r = 0; r < h / 2; ++r)
    {
        const uint8_t *u = src->data[1] + static_cast<size_t>(r) * src->linesize[1];
        const uint8_t *v = src->data[2] + static_cast<size_t>(r) * src->linesize[2];
        uint8_t *d = dst->data[1] + static_cast<size_t>(r) * duv_ls;
        for (int c = 0; c < w / 2; ++c)
        {
            d[2 * c] = u[c];
            d[2 * c + 1] = v[c];
        }
    }
    return true;
}

bool V4l2Capture::EnsureMjpegDecoder()
{
    if (m_jdec)
        return true;

    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    if (!codec)
    {
        fprintf(stderr, "[V4l2Capture] 找不到 MJPEG 解码器（libavcodec 编裁剪版？）\n");
        return false;
    }
    m_jdec = avcodec_alloc_context3(codec);
    if (!m_jdec)
    {
        fprintf(stderr, "[V4l2Capture] avcodec_alloc_context3 失败\n");
        return false;
    }
    // 解码线程数：**不设 0（自动 = 核数）**。8 核全开时单帧确实更快，但会和
    // 编码/OSD 抢核，实时链路上得不偿失；2 线程在 1080p30 下余量足够。
    m_jdec->thread_count = 2;

    const int ret = avcodec_open2(m_jdec, codec, nullptr);
    if (ret < 0)
    {
        fprintf(stderr, "[V4l2Capture] avcodec_open2(mjpeg) 失败: %d\n", ret);
        FreeMjpegDecoder();
        return false;
    }
    m_jframe = av_frame_alloc();
    m_jpkt = av_packet_alloc();
    if (!m_jframe || !m_jpkt)
    {
        fprintf(stderr, "[V4l2Capture] av_frame_alloc/av_packet_alloc 失败\n");
        FreeMjpegDecoder();
        return false;
    }
    return true;
}

void V4l2Capture::FreeMjpegDecoder()
{
    if (m_sws_jpeg)
    {
        sws_freeContext(m_sws_jpeg);
        m_sws_jpeg = nullptr;
    }
    m_sws_jpeg_src_fmt = -1;
    m_sws_jpeg_src_w = 0;
    m_sws_jpeg_src_h = 0;
    if (m_jframe)
        av_frame_free(&m_jframe);
    if (m_jpkt)
        av_packet_free(&m_jpkt);
    if (m_jdec)
        avcodec_free_context(&m_jdec);
    m_last_jpeg.clear();
}

bool V4l2Capture::EnsureSwsJpeg(int src_fmt, int src_w, int src_h)
{
    if (m_sws_jpeg && m_sws_jpeg_src_fmt == src_fmt && m_sws_jpeg_src_w == src_w &&
        m_sws_jpeg_src_h == src_h)
        return true;

    if (m_sws_jpeg)
    {
        sws_freeContext(m_sws_jpeg);
        m_sws_jpeg = nullptr;
    }
    // 源格式由解码器给（MJPEG 通常是 YUVJ420P = 全范围 JPEG YUV），sws 会连
    // 色彩范围一起转成目标 NV12 的 limited range；不要手写死 yuv420p。
    m_sws_jpeg = sws_getContext(src_w, src_h, (AVPixelFormat)src_fmt, m_dst_width,
                                m_dst_height, AV_PIX_FMT_NV12, SWS_BILINEAR, nullptr,
                                nullptr, nullptr);
    if (!m_sws_jpeg)
    {
        fprintf(stderr, "[V4l2Capture] sws_getContext 失败（MJPG %dx%d fmt=%d → NV12 %dx%d）\n",
                src_w, src_h, src_fmt, m_dst_width, m_dst_height);
        return false;
    }
    m_sws_jpeg_src_fmt = src_fmt;
    m_sws_jpeg_src_w = src_w;
    m_sws_jpeg_src_h = src_h;
    return true;
}

bool V4l2Capture::DecodeMjpegFrame(const uint8_t *jpeg, size_t len, FrameBuffer *frame)
{
    if (!m_jdec || !m_jframe || !m_jpkt || !jpeg || len == 0 || !frame)
        return false;

    av_packet_unref(m_jpkt);
    if (av_new_packet(m_jpkt, static_cast<int>(len)) < 0)
    {
        fprintf(stderr, "[V4l2Capture] av_new_packet(%zu) 失败\n", len);
        return false;
    }
    std::memcpy(m_jpkt->data, jpeg, len);

    int ret = avcodec_send_packet(m_jdec, m_jpkt);
    if (ret < 0)
    {
        fprintf(stderr, "[V4l2Capture] avcodec_send_packet(mjpeg) 失败: %d\n", ret);
        return false;
    }
    ret = avcodec_receive_frame(m_jdec, m_jframe);
    if (ret == AVERROR(EAGAIN))
        return false; // 需要更多数据才出帧；MJPEG 一包一帧，正常不会走到这里
    if (ret < 0)
    {
        fprintf(stderr, "[V4l2Capture] avcodec_receive_frame(mjpeg) 失败: %d\n", ret);
        return false;
    }

    // 目标视图按本链路输出分辨率重绑（与 YUYV 路径同一处约定：P0-14 的老坑，
    // 池块是跨链路共享的「裸内存 + 视图」，视图必须按真实写入布局重算）
    if (!frame->BindMemory(frame->data[0], m_dst_width, m_dst_height, PixelFormat::FMT_NV12))
    {
        fprintf(stderr, "[V4l2Capture] BindMemory failed (%dx%d), drop frame\n", m_dst_width,
                m_dst_height);
        return false;
    }
    // 快路径：MJPEG 解码输出就是平面 YUV420，且源尺寸 == 目标尺寸（本链路的常态：
    // 相机 1080p、推流也是 1080p）→ 手写 LUT + UV 交织，2.35 ms/帧；
    // 需要缩放或其它像素格式时才走 sws（本机 libswscale 无 NEON，1080p 要 14 ms）。
    const bool planar420 = (m_jframe->format == AV_PIX_FMT_YUVJ420P ||
                            m_jframe->format == AV_PIX_FMT_YUV420P);
    if (planar420 && m_jframe->width == m_dst_width && m_jframe->height == m_dst_height)
    {
        if (!ConvertYuv420ToNv12(m_jframe, frame))
        {
            fprintf(stderr, "[V4l2Capture] YUV420→NV12 手写转换失败（%dx%d）\n", m_dst_width,
                    m_dst_height);
            return false;
        }
    }
    else
    {
        if (!EnsureSwsJpeg(m_jframe->format, m_jframe->width, m_jframe->height))
            return false;

        uint8_t *dst_data[4] = {frame->data[0], frame->data[1], nullptr, nullptr};
        int dst_linesize[4] = {frame->stride[0], frame->stride[1], 0, 0};
        const int out_h = sws_scale(m_sws_jpeg, m_jframe->data, m_jframe->linesize, 0,
                                    m_jframe->height, dst_data, dst_linesize);
        if (out_h != m_dst_height)
        {
            fprintf(stderr, "[V4l2Capture] MJPG sws_scale 输出行数异常 %d（期望 %d）\n", out_h,
                    m_dst_height);
            return false;
        }
    }

    frame->width = m_dst_width;
    frame->height = m_dst_height;
    frame->fmt = m_fmt;
    frame->data_size = static_cast<size_t>(m_dst_width) * m_dst_height * 3 / 2;
    frame->timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
    return true;
}

// ==========================================
// 【核心】同步读取一帧
// ==========================================
bool V4l2Capture::read_frame(FrameBuffer *frame)
{
    if (!m_opened || !frame)
        return false;

    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;

    auto frame_start_time = std::chrono::steady_clock::now();
    // 1. 尝试出队
    if (ioctl(m_fd, VIDIOC_DQBUF, &buf) < 0)
    {
        // 如果没数据，为了不卡死外层循环，稍微睡一下
        usleep(2000);
        // printf("not ioctl frame\n");
        return false;
    }
    auto frame_end_time = std::chrono::steady_clock::now();
    // 【修复】直接相减，不进行 duration_cast，让 auto 自动推导类型
    auto process_cost = frame_end_time - frame_start_time;
    // 1. 转换成毫秒（浮点数，可以保留小数，比如 1.23 ms）
    auto cost_ms = std::chrono::duration_cast<std::chrono::microseconds>(process_cost).count() / 1000.0;
    // printf(" -- 1 [ioctl Cost] %.2f ms\n", cost_ms);
    // 2. 此时拿到了图像数据，在 m_buffers[buf.index].start 里
    uint8_t *yuyv_data = (uint8_t *)m_buffers[buf.index].start;

    // ---- MJPG 源：压缩帧，先判重复再软解（见 README §3.1 / §5 第 7 条）----
    if (m_src_mjpeg)
    {
        const uint8_t *payload = yuyv_data;
        const size_t max_len = m_buffers[buf.index].length;
        // MJPEG 的 buf.length 是这块缓冲的上限，真实帧长在 bytesused 里
        const size_t plen = (buf.bytesused > 0 && buf.bytesused <= max_len) ? buf.bytesused
                                                                           : max_len;
        // 重复帧判定：UVC 在弱光下拿不到标称帧率时会**重复上一帧凑数**
        // （本机实测 640x480@30 与 1920x1080@30 都是每 ~7 帧重复 1 帧 ≈ 16%，
        //  TESTLOG 2026-12-08）。重复帧对运动画面没有任何新信息，原样编码出去就是
        // 「画面卡住一帧」，观感正是**残影/拖影**。压缩帧逐字节相同 → memcmp 就够
        // （152 KB ≈ 15 µs），不必解码后再比。
        const bool same = (plen > 0 && plen == m_last_jpeg.size() &&
                           std::memcmp(m_last_jpeg.data(), payload, plen) == 0);
        if (!same && plen > 0)
            m_last_jpeg.assign(payload, payload + plen);

        // 先还驱动再解码：解码 3~8 ms，早点把这块缓冲还给设备，少一次抖动
        if (ioctl(m_fd, VIDIOC_QBUF, &buf) < 0)
        {
            perror("VIDIOC_QBUF failed");
            return false;
        }
        if (same)
        {
            ++m_dup_dropped;
            if ((m_dup_dropped % 60) == 1)
                printf("[V4l2Capture] 已丢弃重复帧 %llu 个（相机弱光下用重复帧凑帧率，"
                       "属正常现象；见 README §5 第 7 条）\n",
                       (unsigned long long)m_dup_dropped);
            return false;
        }
        return DecodeMjpegFrame(m_last_jpeg.data(), m_last_jpeg.size(), frame);
    }

    // ==========================================
    // 【P0-14】写入前按本链路分辨率重绑视图
    // 池块是跨链路共享的「裸内存 + 视图」，FrameBuffer 的 width/height/stride
    // 是块级状态：文件源（FfmpegCapture）用完块会把视图改成它自己的分辨率
    // （如 1024x576/stride=1024）再释放回池子。本链路复用到该块时视图已过期，
    // 若直接沿用 frame->stride[0]=1024 让 sws_scale 写 1080 行，Y 平面只会
    // 覆盖前 1024*1080 字节（= 576 行 x 1920），下半屏保持旧数据/0 ——
    // 表现就是「上半屏正常、下半屏绿」。data[0] 恒指向块首地址，可安全复用。
    // 布局格式固定按 NV12：open() 里 sws_getContext 输出的就是 AV_PIX_FMT_NV12，
    // 视图必须与真实写入的字节布局一致（src 里的 fmt 段不参与 sws 输出）。
    if (!frame->BindMemory(frame->data[0], m_dst_width, m_dst_height,
                           PixelFormat::FMT_NV12))
    {
      fprintf(stderr, "V4l2Capture: BindMemory failed (%dx%d), drop frame\n",
              m_dst_width, m_dst_height);
      ioctl(m_fd, VIDIOC_QBUF, &buf);
      return false;
    }

    // 3. 转码写入 FrameBuffer
    //    · 硬件路径（m_rga 非空）：一条 improcess 同时做「YUYV→NV12 + 缩放」，
    //      源是 V4L2 内核缓冲的 dma-buf、目标是池块的 dma-buf —— **CPU 一个像素
    //      都不碰**。IM_SYNC 同步返回，返回时像素已经写完，可以直接交给下游。
    //    · CPU 路径（m_rga 为空）：原 sws_scale 实现，作为回退保留（无 RGA /
    //      EXPBUF 失败 / 该分辨率被硬件拒）。
    bool wrote = false;
    if (m_rga && m_buffers[buf.index].dma_fd >= 0 && frame->fd() >= 0)
    {
        const plat::RgaImage src(m_buffers[buf.index].dma_fd, m_src_width, m_src_height,
                                 m_src_width /* stride 是像素：YUYV 2 字节/像素 */,
                                 plat::RgaFormat::YUYV422);
        const plat::RgaImage dst(frame->fd(), m_dst_width, m_dst_height, frame->stride[0],
                                 plat::RgaFormat::NV12);
        wrote = m_rga->blit(src, plat::RgaRect(0, 0, m_src_width, m_src_height), dst,
                            plat::RgaRect(0, 0, m_dst_width, m_dst_height));
        if (!wrote)
        {
            // 失败一次就永久退回 CPU：接口约定 ready() 只查一次，别每帧刷日志。
            // 常见原因 = 该缩放倍率/裁剪框被驱动拒（如奇数宽），或 dma-buf 映射失败；
            // 两种情况 CPU 路径都能出正确画面，只是慢。
            fprintf(stderr,
                    "[V4l2Capture] RGA blit 失败（%dx%d→%dx%d），永久回退 sws_scale：%s\n",
                    m_src_width, m_src_height, m_dst_width, m_dst_height,
                    m_rga->last_error().c_str());
            delete m_rga;
            m_rga = nullptr;
        }
    }
    if (!wrote)
    {
        if (!EnsureSws())
        {
            ioctl(m_fd, VIDIOC_QBUF, &buf);
            return false;
        }

        const uint8_t *src_data[4] = {yuyv_data, nullptr, nullptr, nullptr};
        int src_linesize[4] = {m_src_width * 2, 0, 0, 0}; // YUYV 一像素2字节

        uint8_t *dst_data[4] = {frame->data[0], frame->data[1], nullptr, nullptr};
        int dst_linesize[4] = {frame->stride[0], frame->stride[1], 0, 0};

        int ret_h = sws_scale(m_sws_ctx, src_data, src_linesize, 0, m_src_height, dst_data, dst_linesize);
        if (ret_h != m_dst_height)
        {
            fprintf(stderr, "V4l2Capture: sws_scale 输出行数异常 ret_h=%d expect=%d\n",
                    ret_h, m_dst_height);
            ioctl(m_fd, VIDIOC_QBUF, &buf);
            return false;
        }
    }
    // 4. 更新元数据
    frame->width = m_dst_width;
    frame->height = m_dst_height;
    frame->fmt = m_fmt;
    frame->data_size = m_dst_width * m_dst_height * 3 / 2;
    frame->timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
    frame_end_time = std::chrono::steady_clock::now();
    // 【修复】直接相减，不进行 duration_cast，让 auto 自动推导类型
    process_cost = frame_end_time - frame_start_time;
    // 1. 转换成毫秒（浮点数，可以保留小数，比如 1.23 ms）
    cost_ms = std::chrono::duration_cast<std::chrono::microseconds>(process_cost).count() / 1000.0;
    // printf(" -- 2 [ioctl Cost] %.2f ms\n", cost_ms);
    // 5. 重新入队，把 buffer 还给内核
    if (ioctl(m_fd, VIDIOC_QBUF, &buf) < 0)
    {
        perror("VIDIOC_QBUF failed");
        return false;
    }
    frame_end_time = std::chrono::steady_clock::now();
    // 【修复】直接相减，不进行 duration_cast，让 auto 自动推导类型
    process_cost = frame_end_time - frame_start_time;
    // 1. 转换成毫秒（浮点数，可以保留小数，比如 1.23 ms）
    cost_ms = std::chrono::duration_cast<std::chrono::microseconds>(process_cost).count() / 1000.0;
    // printf(" -- 3 [ioctl Cost] %.2f ms\n", cost_ms);
    return true;
}

void V4l2Capture::close()
{
    if (m_sws_ctx)
    {
        sws_freeContext(m_sws_ctx);
        m_sws_ctx = nullptr;
    }

    // MJPG 软解链路（解码上下文 / sws_jpeg / 复用帧包）一起还，顺序无关但必须先于 fd，
    // 因为解码上下文里可能还引用着上一帧的缓冲。
    FreeMjpegDecoder();

    // 硬件 2D 实例与它读的 dma-buf fd 都是本对象的资源：先拆 RGA 再关 fd，
    // 顺序反过来在"驱动还持有引用"时更容易掩盖泄漏（关掉 fd 后 RGA 侧不会报错）。
    delete m_rga;
    m_rga = nullptr;

    for (auto &b : m_buffers)
    {
        if (b.dma_fd >= 0)
        {
            ::close(b.dma_fd); // EXPBUF 给的是 dup 出来的 fd，必须自己关
            b.dma_fd = -1;
        }
        if (b.start && b.start != MAP_FAILED)
        {
            munmap(b.start, b.length);
        }
        b.start = nullptr;
    }
    m_buffers.clear();

    if (m_fd > 0)
    {
        ::close(m_fd);
        m_fd = -1;
    }
    m_opened = false;
}

bool V4l2Capture::is_opened() const { return m_opened; }