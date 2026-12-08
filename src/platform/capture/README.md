# src/platform/capture —— 采集子库（`capture`）

> 定位：把"一个视频源"抽象成 `CaptureInterface`，并按 `src` 前缀在运行时选后端。
> 上层只认 `capture_factory.h`：`CreateCapture(type)` + `CreateCapture` 返回的空指针判空。
> 接口契约见 [../include/README.md](../include/README.md)；上层使用者是 `ViNode`
> （[../../pipeline/module_vi/README.md](../../pipeline/module_vi/README.md)）。

## 1. 构成

| 文件 / 目录 | 行数 | 内容 |
| --- | --- | --- |
| `capture_factory.h` | 17 | `enum class CaptureType { CAPTURE_FFMPEG, CAPTURE_V4L2 }` + `CreateCapture(type)` |
| `capture_factory.cpp` | 22 | 工厂：`CAPTURE_FFMPEG` 恒有；`CAPTURE_V4L2` **仅 `TARGET_PLATFORM_RK3588` 下存在**，否则落到 `default: nullptr` |
| `ffmpeg_source/` | — | 文件 / RTSP / HTTP 源（全平台）→ [README](ffmpeg_source/README.md) |
| `v4l2_source/` | — | `/dev/videoN` 设备（仅 rk3588）→ [README](v4l2_source/README.md) |
| `desktop_source/` | — | **空目录**（预留：桌面采集，未实现、未编进 CMake） |
| `CMakeLists.txt` | 38 | 全平台编 ffmpeg 源 + 工厂；rk3588 额外编 v4l2 源并把 `v4l2_source/` 加进 PUBLIC 头路径 |

## 2. 后端选择（前缀约定在 `ViNode::ResolveSrc()`，不在本目录）

| `vi.src` | 后端 | 备注 |
| --- | --- | --- |
| `dev:/dev/video0` | `V4l2Capture` | `ResolveSrc()` 会补齐成五段 `设备:宽:高:格式:fps` |
| `file:/data/a.mp4`、`rtsp://…`、`udp://…`、`http://…` | `FfmpegCapture` | 靠 FFmpeg 自己识别协议 |
| 无前缀 | `V4l2Capture` | 历史行为（默认设备） |

**注意**：工厂只认 `CaptureType`，前缀→类型的映射在**节点层**。想加一种源类型，
要么扩展映射 + 复用已有后端，要么新增 `CaptureType` 枚举 + 工厂分支 + 实现类。

## 3. 两种取帧模式

| 模式 | 谁在用 | 接口 |
| --- | --- | --- |
| **拉模式**（同步） | `ViNode`：循环 `read_frame(FrameBuffer*)` | 两个后端都实现了 |
| 推模式（回调） | 目前**没人用** | `set_capture_callback()`：`V4l2Capture` / `FfmpegCapture` 都是**空实现** |

所以现在的采集是"节点主动拉帧 + 自己按 fps 节流"，不是后端推帧。

## 4. 输出尺寸

`set_output_size(w, h)` **必须在 `open()` 之前**调用：

- `V4l2Capture`：用 `sws_scale` 把设备原始尺寸缩放到目标尺寸（NV12 要求宽高为偶数）；
- `FfmpegCapture`：`set_output_size` 是基类的空实现 → **按流本身的分辨率输出**
  （缩放实际发生在 `transfer_frame` 里按目标格式转换，不做尺寸缩放）。

`ViNode` 里 `vi.width/height` 与采集端分辨率是**解耦**的：配置写的是"要多大"，
后端负责能不能做到。

## 5. 已知限制

1. `desktop_source/` 空目录 —— 桌面采集不存在。
2. V4L2 后端只在 rk3588 编进来；x86 上选 `CAPTURE_V4L2` 会拿到 `nullptr`。
3. 回调模式（推帧）是空实现，别照着它写新代码。
4. 采集失败（`read_frame` 返回 false）没有内部重试：`ViNode` 只按帧率循环，不重连源
   （RTSP 断流需要外部重启进程）。
5. 格式支持面窄：V4L2 的 `src` 格式段只认 `NV12` / `YUV420P` / `MJPG`（其它返回 false）；
   其中 `MJPG` 自 2026-12-08 起是真·高分辨率采集通路（压缩帧 + libavcodec 软解），
   详见 [v4l2_source/README.md](v4l2_source/README.md) §3.1。
