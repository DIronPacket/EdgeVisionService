#include "capture_factory.h"
#include "encoded_packet_source.h"
#include "ffmpeg_capture.h"

// 只有RK平台才包含V4L头文件
#ifdef TARGET_PLATFORM_RK3588
#include "v4l2_capture.h"
#endif

std::unique_ptr<CaptureInterface> CreateCapture(CaptureType type)
{
    switch(type)
    {
    case CaptureType::CAPTURE_FFMPEG:
        return std::make_unique<FfmpegCapture>();
#ifdef TARGET_PLATFORM_RK3588
    case CaptureType::CAPTURE_V4L2:
        return std::make_unique<V4l2Capture>();
#endif
    default:
        return nullptr;
    }
}

// 编码包通路（只 demux、不解码）：目前唯一的实现是 FfmpegCapture
// （全平台通用）。给 MPP 硬解 / 录制 / 推流取裸码流用，与 CreateCapture 正交。
std::unique_ptr<EncodedPacketSource> CreatePacketSource()
{
    return std::unique_ptr<EncodedPacketSource>(new FfmpegCapture());
}
