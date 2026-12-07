# src/platform/decoder —— 解码子库（`decoder`）

> 定位：把 H.264/H.265 码流解成 YUV 帧。按平台**二选一编译**：x86 → FFmpeg 软解，
> rk3588 → MPP 硬解。上层只认 `DecoderInterface`（[../include/README.md](../include/README.md)）。
> 现状提醒：**这条路径目前没有节点在用**（链路是"采集 → 处理 → 编码 → 推流"，
> 编码方向才需要编解码器）。解码器是给回灌 / 二次分析预留的。
> 但**它已经不是"跑不起来的草稿"了**：2026-12-07 起 `create_decoder()` 工厂已闭环（T13 用
> 「编码 3 帧 → 喂解码器 → 吐 640×480」回环第一次真跑起来），T14 更把它接到真链路
> （mp4 只 demux → **逐包**喂 → 出 1920×1080 NV12，参数集预热生效）。

## 1. 构成

| 文件 | 平台 | 内容 |
| --- | --- | --- |
| `rk_mpp_decoder.h` / `.cpp` | rk3588 | `MppDecoder : DecoderInterface`；`MppCtx` + `MppApi`，`decode()` 送包、回调出帧 |
| `ffmpeg_decoder.h` / `.cpp` | x86_64 | FFmpeg 软解实现（同一接口） |
| `CMakeLists.txt` | — | `target_sources` 用生成表达式按 `TARGET_PLATFORM` 选一个 `.cpp`；rk3588 额外 PRIVATE 链接 MPP |

关键细节：`target_link_libraries(${TARGET_NAME} PRIVATE frame_pool_api)` ——
解码器会在**栈上构造 `FrameBuffer`**（`rk_mpp_decoder.cpp` / `ffmpeg_decoder.cpp` 里的局部帧），
析构会调 `pool::FrameMemFree`，而该符号在 `frame_pool_api`（不在 `common_api`）。漏了就是链接期
undefined reference。

## 2. 两个实现

| | `MppDecoder` | `FfmpegDecoder` |
| --- | --- | --- |
| 后端 | Rockchip MPP（`rockchip/rk_mpi.h`） | FFmpeg `avcodec` |
| 打开 | `open(is_h265)`：按 bool 选 `MPP_VIDEO_CodingHEVC` / `AVC` | `open(is_h265)` 选 `AV_CODEC_ID_HEVC` / `H264` |
| 送包 | `decode(data, len)` → MPP packet | `decode(data, len)` → `avcodec_send_packet` |
| 出帧 | `DecodeFrameCallback(const FrameBuffer&, user_arg)` | 同左 |
| 参数集预热 | `set_extradata()` 覆写：缓存 Annex-B 参数集，**只在第一次 `decode()` 时**拼在包前 | 用默认空实现（软解器自己从码流里吃 SPS/PPS） |
| 码流格式要求 | `needs_annexb() → true`：必须 Annex-B（有 `00 00 00 01`） | `false`（`avcodec` 两种都吃） |
| 输入背压 | `MPP_ERR_BUFFER_FULL(-1012)` 要**重试**（见 §3 第 5 条） | `avcodec_send_packet` 返回 `EAGAIN` 时先收帧再送 |
| 硬件加速 | 是（VPU） | 否（纯 CPU，x86 调试用） |

回调类型是裸函数指针 + `void* user_arg`（见 `decoder_interface.h`），不用 `std::function`。

## 3. 实现要点

1. **回调里不能长时间阻塞**：MPP 的出帧回调跑在解码线程里，阻塞会把解码流水线堵住。
2. **`open(false)` = H.264，`open(true)` = H.265** —— 参数是 bool，没有第三种状态；
   码流类型必须由调用方事先知道（本项目从 `EncodedPacket::codec` 得到）。
3. **帧内存走 `frame_pool_api`**（见 §1 的链接说明）；不要自己 `new uint8_t[]`。
4. `close()` 之后再 `decode()` 是未定义行为，调用方负责判 `is_opened()`。
5. **`MPP_ERR_BUFFER_FULL(-1012)` 是背压，不是错误**（2026-12-07 修，BUG_CASES §2.50）：
   `mpp_init(MPP_CTX_DEC)` 的输入 port 是**有界**的（`mInputTaskCount = 4` +
   `MPP_POLL_NON_BLOCK` 由 MPP 内部设置），`mpp_put_packet` 抢不到 task 就立刻返回 -1012。
   持续喂包时**必然**撞上，正确做法是**有界重试**（`SendPacket()`：`kPutRetryMs = 200`，
   每轮 `DrainFrames(0)` 收帧腾空 task + `usleep(1000)`，超时打丢包字节数后放弃——
   官方 `mpi_dec_test` 也是这么重试的）。`mpp_packet_init` **不持有**调用方缓冲、
   `mpp_put_packet` 成功时已把数据拷进内部池，所以重试前必须**重新** `mpp_packet_init`。
6. **非阻塞取帧「没帧」= `MPP_OK` + `frame == NULL`**，不是 `MPP_ERR_TIMEOUT`：MPP 内部
   非阻塞模式下队列空直接返回 OK + 空指针。所以 `DrainFrames(wait_ms)` 必须写成
   「**第一帧**按 `wait_ms` 等 deadline，**取到过帧之后**改成非阻塞排空」，且 deinit 之后
   把 `frame` 置回 `nullptr`（否则同一个指针会在循环里被二次使用）。原实现
   `if (!frame) return;` 让 `wait_ms` 形同虚设、put 与 get 之间正在解码的帧一帧都拿不到。
7. **参数集预热**：MP4/MOV 的首包不保证带 SPS/PPS（它们在 `extradata` 里），
   所以 `set_extradata()` 缓存的那段只在第一次 `decode()` 时拼一次；之后不再拼。

## 4. 已知限制

1. ~~**工厂 `create_decoder()` 只有声明、没有实现**~~ —— **2026-12-07 已闭环**：实现分别落在
   `rk_mpp_decoder.cpp`（rk3588）与 `null_decoder.cpp`（其它平台，`open()` 恒 false）里，
   两份 TU 互斥编译（`decoder/CMakeLists.txt` 用生成表达式选一个）。T13 的「编码 3 帧 →
   喂解码器 → 吐 640×480」回环是它第一次真跑起来；顺带修掉死代码里 3 个必崩点（BUG_CASES §2.48）。
   注意命名是历史包袱：编码侧叫 `CreateEncoder()`（PascalCase），解码侧叫 `create_decoder()`，
   **统一改名属独立任务**，别在本目录"顺手改"。
2. **没有节点消费者**：`pipeline/` 里没有 decode 节点。2026-12-07 的 T14 造了「mp4 只 demux →
   **逐包**喂硬解」的验收链路（`scripts/tests/run_t14_demux_mpp.sh`），但喂包的是测试程序，
   不是节点；节点化还差**帧内存归属**这一关（MPP 出口是 `FrameBuffer` 自有内存，不是池块）。
3. 只支持 H.264 / H.265，没有 AV1/VP9；也没有音频解码。
4. x86 与 rk3588 的实现**互斥编译**，两套代码不能同时存在一个二进制里（想在板端跑软解需要改 CMake）。
5. **没有 EOS flush**：喂完最后一包直接 `close()`，解码线程里可能还有 1~2 帧没吐出来。
6. 直通路径只验过 **H.264 mp4**（`config/2.mp4`）；H.265 mp4、RTSP/TCP、MPEG-TS 源未测，
   也**没有**动态分辨率重配（`open(false)` 之后改流参数会花屏，需 close→open）。
