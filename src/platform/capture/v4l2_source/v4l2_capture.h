#ifndef V4L2_CAPTURE_H
#define V4L2_CAPTURE_H

#include "capture_interface.h"
#include "rga_interface.h" // plat::RgaInterface / RgaImage（YUYV→NV12 走硬件 2D）
#include <vector>
#include <string>
#include <linux/videodev2.h>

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

private:
    bool parse_src_param(const std::string &src, std::string &dev_path, int &w, int &h, PixelFormat &fmt, int &fps);
    // 建 sws 上下文（CPU 回退路径专用；RGA 可用时压根不建）
    bool EnsureSws();
    // 一次性挑后端：导出 dma-buf + 建 RGA 实例，二选一。open() 里调一次。
    void SelectConvertBackend();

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
};

#endif