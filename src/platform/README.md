# src/platform/ —— 平台适配层（`platform_api`）

> 定位：**"上层只认接口，下层按平台选实现"**。上层（`module_*` 节点）只 include
> `platform/include/*_interface.h` 的纯虚接口，不直接碰 `v4l2_capture.h` / `rockchip/*.h` / `libav*`。
> `platform_api` 是 **INTERFACE 库**（不产出 `.so`），它只做两件事：暴露 `include/` 的搜索路径 +
> 聚合四个子库（`capture` / `decoder` / `encoder` / `rtsp`）。
> 分层图见 [../README.md](../README.md) §3；红线见 HANDOFF §2.3。

## 1. 四个子库与开关

| 子库 | 源码 | 平台差异 | CMake 开关（默认 ON） |
| --- | --- | --- | --- |
| `capture` | `capture/ffmpeg_source/`（全平台）+ `capture/v4l2_source/`（仅 rk3588）+ 工厂 | `dev:` → V4L2（**YUYV→NV12+缩放 走 RGA**，2026-12-07）；`file:`/`rtsp://` → FFmpeg | `BUILD_SOURCE_MODULE` |
| `decoder` | `rk_mpp_decoder.cpp`（rk3588）/ `null_decoder.cpp`（其余）；`create_decoder()` **两份 TU 各一份实现** | 按 `TARGET_PLATFORM` **二选一编译** | `BUILD_DECODER_MODULE` |
| `encoder` | `rk_mpp_encoder.cpp`（rk3588）/ `null_encoder.cpp`（其余）；`CreateEncoder()` **两份 TU 各一份实现** | 同上 | `BUILD_ENCODER_MODULE` |
| `rtsp` | `zlm_push_server.cpp`（ZLMediaKit C 包装） | 全平台 | `BUILD_RTSP_MODULE` |
| `rga` | `rockchip_rga.cpp`（rk3588）/ `null_rga.cpp`（其余） | 按 `TARGET_PLATFORM` + `BUILD_RGA` **二选一编译** | `BUILD_RGA` |

> ★ **编解码两侧现在都有工厂**（2026-12-07）：`CreateEncoder()` 与 `create_decoder()`（后者是历史小写名，
> 声明早在 `decoder_interface.h` 里、实现却缺了半年，本轮补上）。上层只 include `*_interface.h` 调工厂，
> **不再 `new` 具体类、也不再 include 实现头**。非 rk3588 走空后端（`open()` 恒 false），
> 由调用方本来就有失败分支处理 —— 节点里一句 `#ifdef` 都不用写。

> ⚠ `rga` 子库 **故意不挂进 `platform_api`**（`platform_api` 是 INTERFACE 库，挂进来
> 会让 `evs_comm` / `evs_upgrade` 也 DT_NEEDED `librga.so`）。只有 `pipeline_api`
> PRIVATE 链接它；断言在 `scripts/tests/run_t12_rga.sh`。详见 [rga/README.md](rga/README.md)。

> ★ **2026-12-07 起 `capture` 也 PRIVATE 链 `rga_api`**：V4L2 采集的「YUYV → NV12 + 缩放」
> 由一条 `blit` 在硬件里做完（替掉 `sws_scale`，本板实测 **1.65 ms vs ≈8 ms**/帧），
> 所以 `libcapture.so` 的 `DT_NEEDED` 里也出现 `librga_api.so`（T12 断言 6 守着）。
> `evs_comm` / `evs_upgrade` 不链 `platform_api` → §2.5-8 的边界仍然成立。
> 无 RGA / 驱动不支持 `VIDIOC_EXPBUF` 时自动回落 `sws_scale`（行为与改前完全一致）。

> ⚠ `BUILD_RTSP_MODULE` 必须显式 `option()` 声明（见 `CMakeLists.txt` 注释）：不声明时新建构建目录
> 会默认假 → `rtsp` target 不加入 → `module_push` / `module_vi` 拿不到 ZLM/FFmpeg 头路径而编译失败。
> 历史坑记录：`docs/history/TESTLOG.md` §5.18 的「踩坑（P1-2 被换目录当场触发）」——
> 新建构建目录后 `rtsp` target 不加入，导致 `pipeline` 拿不到 `install/<平台>/include`
> （FFmpeg + ZLM 头的唯一来源），`module_push` / `module_vi` 直接编不过。

平台宏由 `capture/CMakeLists.txt` **PUBLIC** 导出：`TARGET_PLATFORM_RK3588` / `TARGET_PLATFORM_X86_64`，
供 C++ 里的 `#ifdef` 使用（如 `capture_factory.cpp` 只在 rk3588 下创建 `V4l2Capture`）。

## 2. 目录

```text
platform/
├── CMakeLists.txt          # platform_api（INTERFACE）+ 四个子库开关
├── include/                # 纯虚接口（上层唯一可见的契约）→ README.md
├── capture/                # 采集：工厂 + 三种 source → README.md
│   ├── ffmpeg_source/      #   file:/rtsp://…（全平台）→ README.md
│   ├── v4l2_source/        #   dev:（仅 rk3588）→ README.md
│   └── desktop_source/     #   空目录（预留，未实现）
├── decoder/                # 解码：ffmpeg / rk_mpp 二选一 → README.md
├── encoder/                # 编码：rk_mpp（ffmpeg 后端未启用）→ README.md
├── rga/                    # 硬件 2D（RGA/TDE）：rockchip_rga / null_rga 二选一 → README.md
└── rtsp/                   # 推流：ZLMediaKit 一键服务 + 送帧 → README.md
```

## 3. 三条约定（违反会立刻编不过或跑飞）

1. **接口头不暴露第三方类型**：`capture_interface.h` / `encoder_interface.h` /
   `decoder_interface.h` / `processor_interface.h` / `encoded_packet_source.h`（2026-12-07 新增，
   只 demux 的编码包契约，给 MPP 硬解喂包用）里只有 `FrameBuffer`、`PixelFormat`、`CodingType`
   这些自定义类型；MPP / FFmpeg / V4L2 的头只出现在**实现**的 `.h/.cpp` 里。
2. **上层不 include 实现头**：`module_vi.cpp` 只用 `CaptureInterface` + `CreateCapture()`，
   `module_push.cpp` 用 `EncoderInterface` + `CreateEncoder()`（P0：2026-12-07 起；此前它直接
   include `rk_mpp_encoder.h` 并按值持有 `MppEncoder`，等于把 `rockchip/*.h` 拖进 pipeline 的
   头依赖链 —— 换芯片时第一个编不过的会是 `node_factory.cpp`）。断言在 `run_t13_adapters.sh` 断言 1。
3. **依赖方向单向**：`platform` 依赖 `common`（`FrameBuffer` / `frame_pool_api`），
   `common` 绝不反向依赖 `platform`。

## 4. 已知的例外 / 不一致（改之前先看）

1. **已消除（2026-12-07）**：`module_push.h` 曾直接 `#include "rk_mpp_encoder.h"` 并按值持有
   `MppEncoder enc;`，`module_vi.h` 还留着一行死 include —— 两处都把 `rockchip/*.h` 拉进 pipeline
   的头依赖链。现在 push 走 `EncoderInterface` + `CreateEncoder()`，vi 的死 include 已删；
   `run_t13_adapters.sh` 断言 1 会 grep 整棵 `src/pipeline` 防回归。
   **仍剩一处同类问题**：`module_push.h` 还 include `zlm_push_server.h`（ZLM 句柄/枚举直接出现在
   节点里）。ZLM 跨平台、不在"换芯片"清单上，所以本轮没动；要收口就照 `encoder_interface.h`
   的样子加一个 `push_interface.h`。
2. `encoder/CMakeLists.txt` / `decoder/CMakeLists.txt` 里 x86 的 `ffmpeg_encoder.cpp` / `ffmpeg_decoder.cpp`
   仍是**注释状态**：它们的签名/字段还是旧口径（`open(int,int,PixelFormat,…)`、`fb.linesize` /
   `fb.pixel_fmt`），与当前 `EncoderInterface` / `DecoderInterface` / `FrameBuffer` 都对不上。
   所以非 rk3588 平台编的是空后端（`null_encoder.cpp` / `null_decoder.cpp`，`open()` 恒 false）——
   `CreateEncoder()` / `create_decoder()` **在所有平台都存在**，只是没有硬件时打不开。
   复活软件编解码是独立任务。
3. `desktop_source/` 是**空目录**（没有实现也没有 CMake 引用），不要以为有桌面采集后端。
4. `processor_interface.h` 目前只有接口，没有实现类被任何节点使用（图像处理走 `common/preprocess`；
   硬件 2D 从 2026-12-07 起走 `rga_interface.h`，原因见 [include/README.md](include/README.md) §4-1）。
5. **工厂命名不一致**：encoder 是 `CreateEncoder()`（PascalCase，与 `CreateCapture` / `CreateRga` 一致），
   decoder 是 `create_decoder()`（历史小写名，早于命名约定）。统一改名会动 `decoder_interface.h` 的对外
   契约，属独立任务；本轮只补实现、不改名，两处都在头注释里标了这一点。
