# src/platform/encoder —— 编码子库（`encoder`）

> 定位：把 NV12 帧编成 H.264/H.265 码流（Annex-B），通过回调交给上层。
> 上层只认 `EncoderInterface`（[../include/README.md](../include/README.md)）；
> 使用者是 `PushNode`（[../../pipeline/module_push/README.md](../../pipeline/module_push/README.md)）。

## 1. 构成

| 文件 | 平台 | 内容 |
| --- | --- | --- |
| `rk_mpp_encoder.h` / `.cpp` | rk3588（**唯一真正编进来的**） | `MppEncoder : EncoderInterface`：`MppCtx` / `MppApi` / `MppEncCfg` + `switchCodingType()` 双向转换 |
| `ffmpeg_encoder.h` / `.cpp` | x86 | FFmpeg 软编实现；**CMakeLists 里那行 `target_sources` 是注释状态** → 当前不参与构建 |
| `CMakeLists.txt` | — | `$<$<STREQUAL:${TARGET_PLATFORM},rk3588>:rk_mpp_encoder.cpp>`；rk3588 额外 PRIVATE 链接 MPP |

## 2. 接口

```cpp
bool open(int w, int h, CodingType type, int fps, int bitrate_kbps);  // 打开编码器
bool encode(FrameBuffer *frame);                                      // 送一帧（NV12）
void set_encode_callback(EncodeCallback cb, void* user_arg);           // 出码流回调
void close();  bool is_opened() const;
```

回调签名：`void(*)(const uint8_t* pkt_data, size_t len, CodingType type, uint64_t pts_us, void* user_arg)`
—— 一次回调给**一帧完整码流**（可能含 VPS/SPS/PPS/IDR 多个 NAL）。

`CodingType`（定义在 `encoder_interface.h`）：`VIDEO_CodingH264 = 0` / `VIDEO_CodingH265 = 1`。

## 3. 实现要点（`MppEncoder`）

1. **编码类型双向映射**：`switchCodingType(MppCodingType)` / `switchCodingType(CodingType)`
   两个重载，避免在业务代码里散落 `MPP_VIDEO_CodingAVC` 常量。
2. **码率单位是 kbps**：接口收 `bitrate_kbps`，MPP 侧按 bps 设置（换算在这一层收口）。
3. **`encode()` 是同步送帧**：出流在 MPP 的编码线程里回调，`PushNode::sendFrame()`
   在回调里**只累积**，帧边界由 `PushNode` 在 `encode()` 返回后统一推（一帧可能多 packet）。
4. **行/列对齐收在一处**：`m_hor_stride = align(w,128)`、`m_ver_stride = align(h,16)`
   （1080 → **1088**），`prep:hor_stride/ver_stride` 与 `mpp_frame_set_hor_stride/ver_stride`
   必须用同一对值。缓冲按 `hor*ver*3/2` 分配，**逐行逐平面**拷贝（源 stride ≠ hor_stride、
   源高 < ver_stride 都不会错位），padding 列与尾部 padding 行填「标准黑」（Y=16/UV=128）。
   只按画面高（1080）配 `ver_stride` + 按 1080 分配缓冲时，最后一行 CTU（16 行/宏块行）
   会**读到缓冲之外** 8 行 Y + 4 行 UV（1080p 共 23040 字节，BUG_CASES B51）。
5. **`close()` 要能重复调用**（`m_opened` 标志），析构里会调一次。
6. MPP 头（`rockchip/*.h`）只出现在本模块的 `.h/.cpp` 里，**没有通过接口头漏给上层**
   —— 这是"库边界"能守住的前提（`run_t8_deps.sh` 查 `DT_NEEDED`）。
7. **输入缓冲必须自己建 DRM 组，并在送编码前 `mpp_buffer_sync_end()`**（2026-12-08，BUG_CASES §2.53）。
   `open()` 建一个 `mpp_buffer_group_get_internal(&m_frm_grp, MPP_BUFFER_TYPE_DRM)` 的组（与池块
   `common/frame_mem.cpp` 同类型、**非 cacheable**），`encode()` 从它取块，拷完整帧后显式
   `mpp_buffer_sync_end(buf)` 再 `encode_put_frame()`；`close()` 与 `open()` 的失败分支都 `group_put()`。
   为什么不能省：`mpp_buffer_get(NULL, …)` 会让 MPP 按**内核默认优先级**自建组
   （`mpp_buffer.h`：kernel ≥5.10 是 `DMA_HEAP > DRM > ION`），dma-heap 可能是 **cached** 映射，
   而 CPU `memcpy` 进去的 3 MB 此时还脏在 D-cache 里 → VPU 走 DMA 读到**上一帧的旧行**。
   症状极具欺骗性：**静止画面完全正常，一运动就在平坦区冒出 1 像素高的横条**（新旧像素相同 ⇒ 读错等于没读错）。

## 4. 用法

```cpp
#include "rk_mpp_encoder.h"

MppEncoder enc;
enc.set_encode_callback(PushNode::sendFrame, this);
if (!enc.open(1920, 1080, VIDEO_CodingH265, 30, 4096, 30)) { /* 报错 */ }
                                    // ↑ fps=30      ↑ kbps   ↑ gop=30 帧(1 s)；<=0 → 用 fps 兜底
enc.encode(&frame);      // 每帧一次
enc.close();
```

## 5. 已知限制

1. **x86 上没有可用编码器**：`ffmpeg_encoder.cpp` 那行被注释，也没有 `CreateEncoder` 工厂。
   想在 x86 全链路调试需要先取消注释并补链接 FFmpeg。
2. **GOP 已可配**（2026-12-08）：`EncoderInterface::open(w,h,coding,fps,kbps,gop)`，单位帧，
   `<=0` → 用 `fps` 兜底。原先内部写死 `fps*5`（5 s），直接导致"播放端一连上就落后 0~5 s"（BUG_CASES §2.52）。
3. 不支持 ROI / 变码率策略 / 多档码流（子码流是 M2-3 的事）。
4. 没有音频编码。
5. 只在 rk3588 上实测；其它平台即使编进来也要自己确认 MPP 版本兼容（依赖 `install/<平台>`）。
