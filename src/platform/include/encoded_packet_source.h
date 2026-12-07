#ifndef ENCODED_PACKET_SOURCE_H
#define ENCODED_PACKET_SOURCE_H

// ============================================================
// EncodedPacketSource —— 「只 demux、不解码」的编码包采集源
//
// 为什么需要这条通路（2026-12-07）：
//   原来文件源只有一条路：FfmpegCapture::read_frame() = 拉流 + **软解** +
//   sws_scale 转 NV12 写池块。mp4 三路 1080p30 全压在 CPU 上，这是媒体进程
//   CPU 占比的大头；而板上有 VPU，MPP 硬解出口本来就是 NV12。
//   但要接硬解，需要的东西只有一样：**编码包**（H.264/H.265 码流），
//   不需要软解出来的那一帧。于是这里加一个只做 demux 的抽象接口：
//     open_demux() → set_annexb_output() → read_packet() 循环 → 喂 MppDecoder
//
// 与 CaptureInterface 的关系：
//   · 两者**正交**：FfmpegCapture 同时实现，read_frame()（软解，旧路径，
//     行为不变）和 read_packet()（直通，新路径）各自独立，同一实例不要混用；
//   · 单独抽成接口是为了守 platform 隔离：pipeline / 探针只 include 这个头，
//     不碰 ffmpeg_capture.h（那里 extern "C" 拉进一堆 libav* 头），
//     换芯片时上层不会因为 FFmpeg 头路径变化而编不过。
//
// 生命周期（与 FrameBuffer 池块的约定一致，务必记住）：
//   read_packet() 返回的 view.data 指向**源内部缓冲**，只在
//   「下一次 read_packet() / close()」之前有效；要跨帧保留必须自己拷。
// ============================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

// 一个编码包（一帧码流，可能含 SPS/PPS/SEI/IDR 等多个 NAL）的只读视图
struct EncodedPacketView
{
    const uint8_t *data = nullptr; // 码流首字节（Annex-B 时以 00 00 00 01 开头）
    size_t size = 0;               // 码流字节数
    int64_t pts_ms = 0;            // 显示时间戳（毫秒，已按流的 time_base 换算）
    int64_t dts_ms = 0;            // 解码时间戳（毫秒；无 B 帧时与 pts 相同）
    bool key = false;              // 是否关键帧（AV_PKT_FLAG_KEY）
};

class EncodedPacketSource
{
public:
    virtual ~EncodedPacketSource() = default;
    EncodedPacketSource(const EncodedPacketSource &) = delete;
    EncodedPacketSource &operator=(const EncodedPacketSource &) = delete;

    /**
     * @brief 打开源，**只做 demux**（不建软解器）
     * @note 与 CaptureInterface::open() 的区别：那边会 avcodec_open2 准备软解，
     *       这里不需要 —— 解码交给 MppDecoder（硬件）。
     */
    virtual bool open_demux(const std::string &src) = 0;

    /**
     * @brief 是否把包统一成 Annex-B（起始码）格式，默认开
     * @param on true  : mp4/mov 的 AVCC（长度前缀 + avcC extradata）→ Annex-B，
     *                   并在首包前自动插入 SPS/PPS。MPP 解析器只吃这种格式。
     *              false : 原样输出 demux 出来的包（长度前缀），只在调试对比时用。
     * @note 源本来就是 Annex-B（RTSP / MPEG-TS）时该开关无副作用：
     *       挂的 h264_mp4toannexb 会识别并原样透传。
     */
    virtual void set_annexb_output(bool on) = 0;

    /**
     * @brief 阻塞读一个**视频**编码包（音频/字幕包内部丢弃）
     * @param out 输出视图（data 指向内部缓冲，下次调用前有效）
     * @return false = 流结束 / 断流 / 未 open
     */
    virtual bool read_packet(EncodedPacketView *out) = 0;

    /**
     * @brief 参数集（Annex-B，带起始码）：H264 = SPS/PPS，H265 = VPS/SPS/PPS
     * @param len 输出长度
     * @return nullptr = 还没读到带参数集的包 / 源本身不带参数集
     * @note 用途是给硬解器预热（MppDecoder::set_extradata）。首包里已内联了
     *       参数集，所以常规路径不调它也能解；只在「半路接入 / 首包不是 IDR」
     *       时才需要。
     */
    virtual const uint8_t *extradata(size_t *len) = 0;

    virtual void close() = 0;
    virtual bool is_opened() const = 0;

protected:
    EncodedPacketSource() = default;
};

// 工厂：实现的平台绑定（目前统一是 FfmpegCapture，全平台可用）
std::unique_ptr<EncodedPacketSource> CreatePacketSource();

#endif
