# src/platform/decoder —— 解码子库（`decoder`）

> 定位：把 H.264/H.265 码流解成 YUV 帧。按平台**二选一编译**：x86 → FFmpeg 软解，
> rk3588 → MPP 硬解。上层只认 `DecoderInterface`（[../include/README.md](../include/README.md)）。
> 现状提醒：**这条路径目前没有节点在用**（链路是"采集 → 处理 → 编码 → 推流"，
> 编码方向才需要编解码器）。解码器是给回灌 / 二次分析预留的。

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
| 硬件加速 | 是（VPU） | 否（纯 CPU，x86 调试用） |

回调类型是裸函数指针 + `void* user_arg`（见 `decoder_interface.h`），不用 `std::function`。

## 3. 实现要点

1. **回调里不能长时间阻塞**：MPP 的出帧回调跑在解码线程里，阻塞会把解码流水线堵住。
2. **`open(false)` = H.264，`open(true)` = H.265** —— 参数是 bool，没有第三种状态；
   码流类型必须由调用方事先知道（本项目从 `EncodedPacket::codec` 得到）。
3. **帧内存走 `frame_pool_api`**（见 §1 的链接说明）；不要自己 `new uint8_t[]`。
4. `close()` 之后再 `decode()` 是未定义行为，调用方负责判 `is_opened()`。

## 4. 已知限制

1. **工厂 `create_decoder()` 只有声明、没有实现**（`grep -rn create_decoder src/` 只命中头文件）。
   现在要用解码器必须自己 `new MppDecoder` / `new FfmpegDecoder` 并 `#include` 实现头 ——
   这与"上层只认接口"的约定不符，是待补的口子。
2. **没有节点消费者**：`pipeline/` 里没有 decode 节点，所以这条路径只在测试/工具里可用。
3. 只支持 H.264 / H.265，没有 AV1/VP9；也没有音频解码。
4. x86 与 rk3588 的实现**互斥编译**，两套代码不能同时存在一个二进制里（想在板端跑软解需要改 CMake）。
