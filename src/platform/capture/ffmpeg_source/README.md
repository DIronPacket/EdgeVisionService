# src/platform/capture/ffmpeg_source —— FFmpeg 采集后端（`FfmpegCapture`）

> 定位：用 FFmpeg 打开**文件 / RTSP / UDP / HTTP** 等任意协议源，解出视频帧并统一转成
> **NV12** 交给上层。全平台编译（x86 调试、rk3588 读文件测试都靠它）。
> 接口契约见 [../../include/README.md](../../include/README.md)；选后端的逻辑见 [../README.md](../README.md) §2。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `ffmpeg_capture.h` | 79 | `FfmpegCapture : CaptureInterface, EncodedPacketSource`（**两条通路一个类**）+ `AVFormatContext/AVCodecContext/AVPacket/AVFrame/SwsContext` + demux 侧的 `AVBSFContext` / 输出包 |
| `ffmpeg_capture.cpp` | ~500 | 软解路径 `open` / `read_frame` / `transfer_frame`；直通路径 `open_demux` / `read_packet` / `set_annexb_output` / `extradata`；共用 `close` / `release` |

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

### 2.1 第二条通路：只 demux（2026-12-07，给 MPP 硬解用）

```text
open_demux(src)   avformat_open_input → find_stream_info → 记住 video stream index（**不建解码器**）
read_packet()     循环 av_read_frame → 只取视频包 →
                  [set_annexb_output(true) 时] av_bsf_send_packet / av_bsf_receive_packet
                  （h264_mp4toannexb / hevc_mp4toannexb：AVCC(长度前缀) → Annex-B(00 00 00 01)）
                  把 data/size/pts_ms/dts_ms/key 填进调用方的 EncodedPacketView（**零拷贝视图**）
extradata(len*)   流本身是 Annex-B、或已读到带 SPS/PPS 的包时，给出 Annex-B 参数集（否则 nullptr）
close()           同时释放软解侧与 demux 侧资源（BSF / 输出包 / 每流状态全复位）
```

两条通路**正交**：`open()` + `read_frame()` 的老行为一字不变（T14 断言 4 专门回归它），
`open_demux()` 不建 `AVCodecContext`，也不写 `FrameBuffer`。
为什么要 BSF：MPP 的解析器只吃 Annex-B，而 mp4/mov 里是 AVCC（4 字节长度前缀 + `extradata` 里的
SPS/PPS），直接喂 MPP 会「包进了但一帧都不出」。BSF 建失败（老 FFmpeg 缺该 filter）只试一次
（`m_bsf_failed` 置位）之后**原样透传**——不至于把整个直通路径拖垮。
`view.data` 只在下一次 `read_packet()` / `close()` 之前有效（指向内部 `AVPacket` 的缓冲）。

## 3. 实现要点

1. **`read_frame()` 自己循环**：`av_read_frame` 会返回音频/字幕包，本函数一直读到视频包为止；
   流结束（EOF）返回 `false`，`ViNode` 会把它当成"这一帧没拿到"处理。
2. **每帧 `BindMemory` 再 `sws_scale`**：`transfer_frame()` 用
   `out_frame->BindMemory(out_frame->data[0], w, h, FMT_NV12, 128)` 把视图重新绑到调用方
   **已 `Allocate()` 的内存**上，然后写像素。调用方（`ViNode` / 测试程序）**必须先给帧分配内存**。
3. **`sws_getCachedContext` 而不是 `sws_getContext`**：每帧重建上下文会反复分配表，性能直接崩。
4. **`set_capture_callback()` 是空实现**：本后端走拉模式（同步 `read_frame`），不支持推模式。
5. `close()` / 析构都调 `release()`，逐级释放 `SwsContext / AVFrame / AVPacket / codec / format`。
6. **色转留 CPU（已定案，别再改）**：`sws_scale` 这步（yuv420p→NV12，1080p 1:1）实测只要
   **0.53 ms/帧**（源是解码器自己 `malloc` 的缓冲 —— 慢的是"读" dma-buf，不是"写"，
   见 TESTLOG §5.82）；而 `platform/rga` **做不了**：三平面 `YUV420P` 只能跑 RGA2E(core 4)，
   本板它映射不了 dma-buf（T12 第 ⑦ 段钉住了，`rga/README.md` §4 有矩阵），**换 CPU 指针喂也一样
   不行且会让 librga 段错误**（§5.82 探针 C）。
   要真正省掉这一步只能换 MPP 硬解（`platform/decoder`，出口即 NV12）。

## 4. 用法

```cpp
auto cap = CreateCapture(CaptureType::CAPTURE_FFMPEG);
if (!cap || !cap->open("rtsp://192.168.1.10:554/live")) { /* 报错退出 */ }

FrameBuffer fb;
fb.Allocate(w, h, PixelFormat::FMT_NV12, 16);   // 内存由调用方准备
while (cap->read_frame(&fb)) { /* 用 fb.data[0..1] */ }
cap->close();
```

### 4.1 只 demux → 硬解（2026-12-07）

```cpp
auto src = CreatePacketSource();                     // 工厂在 capture_factory.cpp
if (!src || !src->open_demux("config/2.mp4")) { /* 报错退出 */ }
src->set_annexb_output(true);                        // 默认就是 true；显式写出来便于阅读

auto dec = create_decoder();                         // rk3588 → MppDecoder
if (!dec || !dec->open(/*is_h265=*/false)) { /* 报错退出 */ }
size_t ext_len = 0;
const uint8_t *ext = src->extradata(&ext_len);       // nullptr = 还没有参数集，可跳过预热
if (ext && ext_len) dec->set_extradata(ext, ext_len); // 幂等：只在第一次 decode() 时拼一次

EncodedPacketView pkt;
while (src->read_packet(&pkt)) {
  dec->decode(pkt.data, pkt.size);                   // 视图只在下一次 read_packet 前有效
}
src->close();
dec->close();                                        // 注意：没有 EOS flush，末尾 1~2 帧可能丢
```

`CreatePacketSource()` 目前**所有平台**都返回 `FfmpegCapture`（它本来就全平台编译），
返回 `nullptr` 的路径留给将来「板端走 V4L2/MPP 自带解析器」的实现。

## 5. 已知限制

1. **不做尺寸缩放**：`set_output_size()` 是基类空实现，输出就是流本身的分辨率
   （要改尺寸请在链路里加 `vpss` 节点）。
2. **不做重连**：RTSP/UDP 断流后 `read_frame` 会持续返回 false，重连靠重启进程。
3. **不支持硬件解码**（走 FFmpeg 默认解码器）——但**同一个类现在能只 demux**：`open_demux()` +
   `read_packet()` 交出 Annex-B 编码包，交给 `platform/decoder` 的 `MppDecoder` 硬解（T14 已验证
   mp4 逐包喂出 1920×1080）。软解路径本身仍是纯 CPU。
4. 只取视频，音频/字幕包被丢弃；时间戳只用于内部排序，不往外传（`FrameBuffer::timestamp_ms`
   不是由本后端填的）。
5. 打开失败只打 FFmpeg 自己的错误码，没有分协议给出人话建议。
