#ifndef FFMPEG_SOURCE_H
#define FFMPEG_SOURCE_H

#include "capture_interface.h"
#include "encoded_packet_source.h"
extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libswscale/swscale.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
}
#include <vector>

/**
 * @brief FFmpeg 采集（两种能力，互不干扰）
 *   ① CaptureInterface  ：read_frame() 拉流 + 软解 + sws_scale 转 NV12 写池块（旧路径，行为不变）
 *   ② EncodedPacketSource：read_packet() 只 demux 出**编码包**，可选转 Annex-B（新路径，供 MPP 硬解）
 * 同一实例上两条路径不要混用：一边拉软解一边取裸包，内部包缓冲会打架。
 */
class FfmpegCapture : public CaptureInterface, public EncodedPacketSource
{
public:
    FfmpegCapture();
    ~FfmpegCapture() override;

    // ---------------- 旧路径：软解成 NV12（行为与之前完全一致）----------------
    bool open(const std::string& src) override;
    bool read_frame(FrameBuffer* frame) override;
    void set_capture_callback(CaptureFrameCallback cb, void* user_arg) override{};

    // ---------------- 新路径：只 demux，不解码 ----------------
    bool open_demux(const std::string& src) override;
    void set_annexb_output(bool on) override { m_annexb_output = on; }
    bool read_packet(EncodedPacketView* out) override;
    const uint8_t* extradata(size_t* len) override;

    void close() override;
    bool is_opened() const override;

private:
    void release();
    bool transfer_frame(AVFrame* av_frame, FrameBuffer* out_frame);

    // open() / open_demux() 共用：avformat_open_input + 找视频流（不含建解码器）
    bool OpenInput(const std::string& src);
    // 惰性建「AVCC → Annex-B」码流过滤器；源不是 H264/H265 或建失败返回 false（原样透传）
    bool EnsureAnnexBBsf();
    // 从 Annex-B 码流里挑出参数集 NAL（H264: 7/8，H265: 32~34）存进 m_param_sets
    void ExtractParamSets(const uint8_t* data, size_t len);
    // 时间戳换算：pps 为 AV_NOPTS_VALUE 时按上一帧 pts + 帧间隔兜底（单调不回退）
    int64_t ToMs(int64_t ts, AVRational tb);

    AVFormatContext* m_fmt_ctx = nullptr;
    AVCodecContext* m_codec_ctx = nullptr;
    const AVCodec* m_codec = nullptr;
    AVStream* m_video_stream = nullptr;

    AVPacket* m_pkt = nullptr;
    AVFrame* m_frame_raw = nullptr;
    AVFrame* m_frame_dst = nullptr;
    SwsContext* m_sws_ctx = nullptr;

    // ---- demux-only 通路 ----
    AVPacket* m_pkt_out = nullptr;        // BSF 输出包（read_packet 的视图指向它）
    AVBSFContext* m_bsf_ctx = nullptr;    // h264_mp4toannexb / hevc_mp4toannexb
    bool m_annexb_output = true;          // 默认转 Annex-B：MPP 解析器只吃起始码
    bool m_bsf_failed = false;            // 建失败只试一次，之后原样透传（不要每包重试）
    std::vector<uint8_t> m_param_sets;    // 带起始码的 SPS/PPS（H265 含 VPS）
    int64_t m_last_pts_ms = -1;           // 上一包时间戳（无 pts 时兜底）
    int m_pkt_count = 0;

    int m_video_idx = -1;
    bool m_opened = false;
};

#endif
