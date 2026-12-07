#ifndef RK_MPP_DECODER_H
#define RK_MPP_DECODER_H
#include "decoder_interface.h"
#include "rockchip/rk_mpi.h"
#include "rockchip/mpp_log.h"
#include "rockchip/mpp_frame.h"
#include "rockchip/mpp_packet.h"
#include <unistd.h>
#include <vector>


class MppDecoder : public DecoderInterface
{
public:
    MppDecoder();
    ~MppDecoder() override;

    bool open(bool is_h265) override;
    bool decode(const uint8_t* pkt_data, size_t pkt_len) override;
    void set_decode_callback(DecodeFrameCallback cb, void* user_arg) override;
    void close() override;
    bool is_opened() const override;

    // ---- 配合 mp4/AVCC 源的两个可选能力（见 decoder_interface.h）----
    // 参数集预热：首包不带 SPS/PPS 时，先单独喂一次，解析器才能立刻工作
    bool set_extradata(const uint8_t* data, size_t len) override;
    // MPP 解析器只吃 Annex-B（起始码），采集侧必须开 h264_mp4toannexb
    bool needs_annexb() const override { return true; }

private:
    bool m_opened{false};
    DecodeFrameCallback m_cb{nullptr};
    void* m_user_arg{nullptr};

    MppApi* m_mpp_api{nullptr};
    // ★ MppCtx 本身就是句柄（typedef void*），不能再声明成 MppCtx*：
    //   那样 control(m_mpp_ctx, ...) 传进去的会是「指针变量的地址」而不是句柄。
    MppCtx m_mpp_ctx{nullptr};

    // 待喂给解析器的参数集（Annex-B，可能含 VPS/SPS/PPS）与「是否已喂过」
    std::vector<uint8_t> m_extradata;
    bool m_extradata_fed{false};

private:
    // 把一包码流塞进解码器（decode() 的唯一出口，参数集拼接也走这里）
    bool SendPacket(const uint8_t* pkt_data, size_t pkt_len);
    // 把解码器里已经出来的帧全部取走并回调；wait_ms 是「暂时没帧」时的轮询上界
    void DrainFrames(int wait_ms);
};
#endif
