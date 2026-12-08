#ifndef ENCODER_INTERFACE_H
#define ENCODER_INTERFACE_H
#include "frame_buffer.h"
#include <cstdint>
#include <memory>

/**
 * @brief 编码器抽象接口（回调版本）
 * RK平台 MPP硬编码；x86 FFMPEG软编码
 */
typedef enum {
    VIDEO_CodingH264=0,            
    VIDEO_CodingH265=1
} CodingType;
// 编码码流回调：编码输出H264/H265码流
// pkt_data:码流起始地址，pkt_len:码流字节长度，user_arg:用户自定义上下文
using EncodeCallback = void(*)(const uint8_t* pkt_data, size_t pkt_len,CodingType type,uint64_t pts_us, void* user_arg);

class EncoderInterface
{
public:
    EncoderInterface() = default;
    virtual ~EncoderInterface() = default;
    EncoderInterface(const EncoderInterface&) = delete;
    EncoderInterface& operator=(const EncoderInterface&) = delete;

    /**
     * @brief 打开编码器
     * @param w 宽
     * @param h 高
     * @param fmt 帧像素格式（NV12等，PixelFormat在frame_buffer.h定义）
     * @param fps 帧率
     * @param bitrate_kbps 码率，单位 kbps
     * @param gop 关键帧（IDR）间隔，单位**帧**；<=0 表示后端自己兜底（用 fps = 1 秒一个 I 帧）
     *
     * ★ gop 为什么必须走接口暴露（2026-12-08 加）：
     *   RTSP 播放端**只能从 IDR 开始解码**，服务端给新客户端补的正是「上一个 IDR 之后缓存的
     *   那一小段」。所以 I 帧间隔直接决定「一连上就落后多少秒」，而这个落后量**之后不会缩小**
     *   （媒体时间轴与真实时间 1:1 前进，见 TESTLOG 2026-12-08）。
     *   原来 MppEncoder 内部写死 fps*5（5 s），播放端启动慢 0~5 s，表现就是"延迟好几秒"。
     */
    virtual bool open(int w, int h, CodingType fmt, int fps, int bitrate_kbps, int gop) = 0;

    /**
     * @brief 送入一帧原始图像进行编码
     * @param frame 输入原始YUV帧
     * @return true 送入成功；false失败
     */
    virtual bool encode(FrameBuffer* frame) = 0;

    /**
     * @brief 注册码流回调，编码完成后触发
     * @param cb 回调函数指针，nullptr取消回调
     * @param user_arg 用户自定义参数，回调时原样带回
     */
    virtual void set_encode_callback(EncodeCallback cb, void* user_arg) = 0;

    virtual void close() = 0;
    virtual bool is_opened() const = 0;
};

/**
 * @brief 编码器工厂 —— 平台层对外**唯一**入口
 *
 * 上层（pipeline/*）只 include 本头 + 调 CreateEncoder()，**不许**再 include
 * rk_mpp_encoder.h 这类实现头。原因不是洁癖：实现头会继续 include
 * rockchip/rk_mpi.h，于是 pipeline 层（含 node_factory.cpp）的编译就绑死在
 * 厂商 SDK 上 —— 换芯片那天第一个编不过的是 pipeline，不是 platform。
 *
 *   rk3588         → MppEncoder（MPP 硬编，rk_mpp_encoder.cpp）
 *   其它平台/关闭 → NullEncoder（open() 恒 false，null_encoder.cpp）
 *
 * 两份 TU 各自提供本函数，CMake 按平台二选一编译，不会重复符号。
 * ★ 解码侧的工厂叫 create_decoder()（decoder_interface.h，历史命名）；
 *   两处名字不统一，统一改名属独立任务（见 src/platform/README.md §4）。
 */
std::unique_ptr<EncoderInterface> CreateEncoder();
#endif
