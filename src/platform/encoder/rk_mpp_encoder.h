#ifndef RK_MPP_ENCODER_H
#define RK_MPP_ENCODER_H
#include "encoder_interface.h"
#include "rockchip/rk_mpi.h"
#include "rockchip/mpp_buffer.h"
#include "rockchip/mpp_frame.h"
#include "rockchip/mpp_packet.h"
#include <vector>
#include <mutex>
typedef enum {
Mpp_FRAME_VIDEO_H264 = 0,
Mpp_FRAME_VIDEO_H265,
Mpp_FRAME_AUDIO_AAC
} MppFrameCodec;
class MppEncoder : public EncoderInterface
{
public:
    MppEncoder();
    ~MppEncoder() override;

    // gop = IDR 间隔（帧）；<=0 → 用 fps 兜底（1 秒一个 I 帧），见 encoder_interface.h 的说明
    bool open(int w, int h, CodingType type, int fps, int bitrate_kbps, int gop) override;
    bool encode(FrameBuffer* frame) override;
    void set_encode_callback(EncodeCallback cb, void* user_arg) override;
    void close() override;
    bool is_opened() const override;

    static CodingType switchCodingType(MppCodingType type);
    static MppCodingType switchCodingType(CodingType type);

private:
    MppCtx          m_mpp_ctx = nullptr;
    MppApi*         m_mpp_api = nullptr;
    MppEncCfg       m_enc_cfg = nullptr;
    bool            m_opened = false;
    MppCodingType   m_encoding_type = MPP_VIDEO_CodingAVC;

    int m_width = 0;
    int m_height = 0;
    int m_fps = 0;
    uint64_t m_bitrate = 0;

    // IDR 间隔（帧），open() 里落定：配置值 <=0 → fps 兜底（1 秒一个 I 帧）。
    // 它同时是「播放端一连上就落后多少秒」的上界，见 encoder_interface.h / BUG_CASES §2.52。
    int m_gop = 0;

    // 编码器实际使用的对齐步长（open() 里算一次，encode() 逐帧复用）
    //   hor_stride = 宽按 128 对齐；ver_stride = 高按 **16** 对齐（1080 → 1088）。
    //   两者决定 mpp_buffer_get 的尺寸和逐行拷贝的落点，必须与 prep:*_stride 一致。
    int m_hor_stride = 0;
    int m_ver_stride = 0;

    // 编码器**输入缓冲**专用的 MPP 缓冲组（open() 建、close() 放）。
    // 必须显式要 MPP_BUFFER_TYPE_DRM，不能像原来那样给 mpp_buffer_get 传 NULL：
    // NULL 会让 MPP 按内核默认优先级**自建**一个组（kernel >= 5.10 的优先级是
    // DMA_HEAP > DRM > ION），dma-heap 有可能是 cached 映射；那样 CPU memcpy 进去的
    // 3 MB 还留在缓存里，VPU 按 DMA 去物理内存读到的就是**旧行** —— 表现是运动画面
    // 上散落 1 像素高的横条（静止时新旧像素相同，看不出来）。见 BUG_CASES §2.53。
    MppBufferGroup m_frm_grp = nullptr;

    EncodeCallback m_cb;
    void*                m_user_arg = nullptr;

};
#endif
