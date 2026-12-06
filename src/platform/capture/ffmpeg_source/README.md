# src/platform/capture/ffmpeg_source —— FFmpeg 采集后端（`FfmpegCapture`）

> 定位：用 FFmpeg 打开**文件 / RTSP / UDP / HTTP** 等任意协议源，解出视频帧并统一转成
> **NV12** 交给上层。全平台编译（x86 调试、rk3588 读文件测试都靠它）。
> 接口契约见 [../../include/README.md](../../include/README.md)；选后端的逻辑见 [../README.md](../README.md) §2。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `ffmpeg_capture.h` | 44 | `FfmpegCapture : CaptureInterface` + `AVFormatContext/AVCodecContext/AVPacket/AVFrame/SwsContext` |
| `ffmpeg_capture.cpp` | ~230 | `open` / `read_frame` / `transfer_frame` / `close` / `release` |

FFmpeg 头在本文件里用 `extern "C" { … }` 包裹 —— **这是硬要求**（漏了是链接期符号错乱，
见 `docs/history/BUG_CASES.md` B15 一类问题）。

## 2. 数据流

```text
open(src)      avformat_open_input → find_stream_info → avcodec_find_decoder → avcodec_open2
read_frame()   循环 av_read_frame → 只取视频流 → avcodec_send_packet / receive_frame
transfer_frame(AVFrame*)  sws_getCachedContext(src_fmt → AV_PIX_FMT_NV12) → sws_scale 写进调用方的 FrameBuffer
```

**输出格式固定 NV12**（`enum AVPixelFormat dst_fmt = AV_PIX_FMT_NV12`），不管源是什么格式。
这就是为什么下游节点（vpss / osd / push）默认都读 `"nv12"` 槽位。

## 3. 实现要点

1. **`read_frame()` 自己循环**：`av_read_frame` 会返回音频/字幕包，本函数一直读到视频包为止；
   流结束（EOF）返回 `false`，`ViNode` 会把它当成"这一帧没拿到"处理。
2. **每帧 `BindMemory` 再 `sws_scale`**：`transfer_frame()` 用
   `out_frame->BindMemory(out_frame->data[0], w, h, FMT_NV12, 128)` 把视图重新绑到调用方
   **已 `Allocate()` 的内存**上，然后写像素。调用方（`ViNode` / 测试程序）**必须先给帧分配内存**。
3. **`sws_getCachedContext` 而不是 `sws_getContext`**：每帧重建上下文会反复分配表，性能直接崩。
4. **`set_capture_callback()` 是空实现**：本后端走拉模式（同步 `read_frame`），不支持推模式。
5. `close()` / 析构都调 `release()`，逐级释放 `SwsContext / AVFrame / AVPacket / codec / format`。

## 4. 用法

```cpp
auto cap = CreateCapture(CaptureType::CAPTURE_FFMPEG);
if (!cap || !cap->open("rtsp://192.168.1.10:554/live")) { /* 报错退出 */ }

FrameBuffer fb;
fb.Allocate(w, h, PixelFormat::FMT_NV12, 16);   // 内存由调用方准备
while (cap->read_frame(&fb)) { /* 用 fb.data[0..1] */ }
cap->close();
```

## 5. 已知限制

1. **不做尺寸缩放**：`set_output_size()` 是基类空实现，输出就是流本身的分辨率
   （要改尺寸请在链路里加 `vpss` 节点）。
2. **不做重连**：RTSP/UDP 断流后 `read_frame` 会持续返回 false，重连靠重启进程。
3. **不支持硬件解码**：走 FFmpeg 默认解码器；rk3588 上要硬解请用 `platform/decoder` 的 MPP 实现。
4. 只取视频，音频/字幕包被丢弃；时间戳只用于内部排序，不往外传（`FrameBuffer::timestamp_ms`
   不是由本后端填的）。
5. 打开失败只打 FFmpeg 自己的错误码，没有分协议给出人话建议。
