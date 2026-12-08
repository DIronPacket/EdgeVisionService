#ifndef V4L2_CAPTURE_H
#define V4L2_CAPTURE_H

#include "capture_interface.h"
#include "rga_interface.h" // plat::RgaInterface / RgaImage（YUYV→NV12 走硬件 2D）
#include <vector>
#include <string>
#include <cstdint>
#include <linux/videodev2.h>

// libavcodec 的类型只在这里**前置声明**：头文件是对外 PUBLIC 的，不想把 ffmpeg 的
// 头链进上层（pipeline 层只 include capture_factory.h）。实现在 .cpp 里 inlcude。
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

// V4L2 内存映射结构体
struct V4L2Buffer
{
    void *start;
    size_t length;
    // 同一块内核缓冲的 dma-buf 句柄（VIDIOC_EXPBUF 导出；导出失败为 -1）。
    // 为什么需要它：RGA 只认 dma-buf fd，不认 CPU 虚拟地址；有 fd 才能让
    // 「YUYV→NV12 + 缩放」在硬件里一次做完，CPU 一个像素都不碰。
    // ★ 用 dup 出来的**新** fd，归本对象所有，close() 里要 close() 掉。
    int dma_fd{-1};
};

class V4l2Capture : public CaptureInterface
{
public:
    V4l2Capture();
    ~V4l2Capture() override;

    bool open(const std::string &src) override;
    bool read_frame(FrameBuffer *frame) override; // 【核心】同步读帧
    void set_capture_callback(CaptureFrameCallback cb, void *user_arg) override { /* 拉取模式不需要回调 */ }
    // 设置缩放输出分辨率（NV12 要求宽高为偶数），必须在 open() 之前调用
    void set_output_size(int w, int h) override;
    void close() override;
    bool is_opened() const override;

    // 当前「YUYV→NV12 + 缩放」用的后端：true = 硬 RGA（零 CPU 拷贝），false = sws_scale。
    // 与 osd 的 pip_backend() / ai 的「预处理后端: rga」同一用途：启动日志与验收
    // 要能一句话看出这次跑的是硬件还是 CPU 回退。
    const char *convert_backend() const { return m_rga ? "rga" : "sws(cpu)"; }

    // 本链路源格式是否为 MJPG（相机输出压缩帧，由 libavcodec 软解成 NV12）。
    // 给启动日志 / 验收脚本一句话看清「这次是不是真 1080p 采集」用。
    bool source_is_mjpeg() const { return m_src_mjpeg; }

    // 累计丢弃的重复帧数（见 read_frame 里的去重说明）；验收脚本读它判断
    // 「相机还在用重复帧凑帧率」这件事有没有发生。
    uint64_t duplicate_frames_dropped() const { return m_dup_dropped; }

private:
    bool parse_src_param(const std::string &src, std::string &dev_path, int &w, int &h, PixelFormat &fmt, int &fps);
    // 建 sws 上下文（CPU 回退路径专用；RGA 可用时压根不建）
    bool EnsureSws();
    // 一次性挑后端：导出 dma-buf + 建 RGA 实例，二选一。open() 里调一次。
    void SelectConvertBackend();

    // ---- MJPG 源（2026-12-08 加，见 README §3.1）----
    // 建 MJPEG 软解上下文（AVCodec）；失败则本链路 open 失败（不做「静默回落 YUYV」，
    // 因为用户显式写了 MJPG 就说明他要的是真分辨率，悄悄换回 640x480 更难查）。
    bool EnsureMjpegDecoder();
    void FreeMjpegDecoder();
    // 把一包 JPEG 解成 NV12 并写进调用方的 FrameBuffer（尺寸 = m_dst_*）
    bool DecodeMjpegFrame(const uint8_t *jpeg, size_t len, FrameBuffer *frame);
    // 解码输出 → NV12 目标尺寸的 sws 上下文（源格式/尺寸变了就重建）
    bool EnsureSwsJpeg(int src_fmt, int src_w, int src_h);
    // 快路径：平面 YUV420（MJPEG 解码输出的标准布局）→ NV12，同尺寸、无缩放。
    // 为什么不用 sws：本机 libswscale 没有 NEON，1080p 同尺寸转换 14 ms/帧，
    // 手写 LUT+交织 2.35 ms/帧（TESTLOG 2026-12-08）。
    bool ConvertYuv420ToNv12(const AVFrame *src, FrameBuffer *dst);

    bool m_opened{false};
    int m_fd{-1};

    int m_src_width{0};
    int m_src_height{0};
    int m_dst_width{1920};
    int m_dst_height{1080};
    int m_fps{0};
    PixelFormat m_fmt{PixelFormat::FMT_NV12};
    std::vector<V4L2Buffer> m_buffers;
    struct SwsContext *m_sws_ctx{nullptr};
    plat::RgaInterface *m_rga{nullptr}; // nullptr = 走 sws（无硬件 / 导出失败 / 已放弃）

    // ---- MJPG 源 ----
    bool m_src_mjpeg{false};               // 源格式 = V4L2_PIX_FMT_MJPEG
    AVCodecContext *m_jdec{nullptr};       // libavcodec MJPEG 解码上下文
    AVFrame *m_jframe{nullptr};            // 解码输出帧（复用，不每帧 alloc）
    AVPacket *m_jpkt{nullptr};             // 送进解码器的压缩包（复用）
    struct SwsContext *m_sws_jpeg{nullptr};// 解码输出 → NV12 目标尺寸
    int m_sws_jpeg_src_fmt{-1};            // 建 m_sws_jpeg 时用的源像素格式
    int m_sws_jpeg_src_w{0};
    int m_sws_jpeg_src_h{0};
    std::vector<uint8_t> m_last_jpeg;      // 上一帧压缩数据（重复帧判定用）
    uint64_t m_dup_dropped{0};             // 累计丢弃的重复帧
};

#endif