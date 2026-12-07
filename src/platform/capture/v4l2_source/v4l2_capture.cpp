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

    if (segs[3] == "NV12")
        fmt = PixelFormat::FMT_NV12;
    else if (segs[3] == "YUV420P")
        fmt = PixelFormat::FMT_YUV420P;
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

    m_fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK, 0);
    if (m_fd < 0)
    {
        perror("open v4l2 failed");
        return false;
    }

    // 1. 设置格式 (强制 YUYV)
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = m_src_width;
    fmt.fmt.pix.height = m_src_height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;

    if (ioctl(m_fd, VIDIOC_S_FMT, &fmt) < 0)
    {
        perror("VIDIOC_S_FMT YUYV failed");
        return false;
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

    // 4. 挑「YUYV→NV12 + 缩放」的后端：硬件 2D（RGA）优先，不可用/导出失败退 sws_scale
    SelectConvertBackend();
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