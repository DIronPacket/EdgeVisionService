# src/platform/ —— 平台适配层（`platform_api`）

> 定位：**"上层只认接口，下层按平台选实现"**。上层（`module_*` 节点）只 include
> `platform/include/*_interface.h` 的纯虚接口，不直接碰 `v4l2_capture.h` / `rockchip/*.h` / `libav*`。
> `platform_api` 是 **INTERFACE 库**（不产出 `.so`），它只做两件事：暴露 `include/` 的搜索路径 +
> 聚合四个子库（`capture` / `decoder` / `encoder` / `rtsp`）。
> 分层图见 [../README.md](../README.md) §3；红线见 HANDOFF §2.3。

## 1. 四个子库与开关

| 子库 | 源码 | 平台差异 | CMake 开关（默认 ON） |
| --- | --- | --- | --- |
| `capture` | `capture/ffmpeg_source/`（全平台）+ `capture/v4l2_source/`（仅 rk3588）+ 工厂 | `dev:` → V4L2；`file:`/`rtsp://` → FFmpeg | `BUILD_SOURCE_MODULE` |
| `decoder` | `ffmpeg_decoder.cpp`（x86）/ `rk_mpp_decoder.cpp`（rk3588） | 按 `TARGET_PLATFORM` **二选一编译** | `BUILD_DECODER_MODULE` |
| `encoder` | `rk_mpp_encoder.cpp`（rk3588）；ffmpeg 后端那行在 CMake 里是注释 | 同上 | `BUILD_ENCODER_MODULE` |
| `rtsp` | `zlm_push_server.cpp`（ZLMediaKit C 包装） | 全平台 | `BUILD_RTSP_MODULE` |
| `rga` | `rockchip_rga.cpp`（rk3588）/ `null_rga.cpp`（其余） | 按 `TARGET_PLATFORM` + `BUILD_RGA` **二选一编译** | `BUILD_RGA` |

> ⚠ `rga` 子库 **故意不挂进 `platform_api`**（`platform_api` 是 INTERFACE 库，挂进来
> 会让 `evs_comm` / `evs_upgrade` 也 DT_NEEDED `librga.so`）。只有 `pipeline_api`
> PRIVATE 链接它；断言在 `scripts/tests/run_t12_rga.sh`。详见 [rga/README.md](rga/README.md)。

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
   `decoder_interface.h` / `processor_interface.h` 里只有 `FrameBuffer`、`PixelFormat`、`CodingType`
   这些自定义类型；MPP / FFmpeg / V4L2 的头只出现在**实现**的 `.h/.cpp` 里。
2. **上层不 include 实现头**：`module_vi.cpp` 只用 `CaptureInterface` + `CreateCapture()`，
   `module_push.cpp` 用 `MppEncoder`（它是 `EncoderInterface` 的实现，见 §4 的例外）。
3. **依赖方向单向**：`platform` 依赖 `common`（`FrameBuffer` / `frame_pool_api`），
   `common` 绝不反向依赖 `platform`。

## 4. 已知的例外 / 不一致（改之前先看）

1. `module_vi.h` 直接 `#include "rk_mpp_encoder.h"`、`module_push.h` 直接持有 `MppEncoder` ——
   严格说违反了"只认接口"的约定，历史上是为了先跑通硬编码路径。新增后端时**不要**照抄这个写法。
2. `encoder/CMakeLists.txt` 里 x86 的 `ffmpeg_encoder.cpp` 那行是**注释**状态：x86 上
   `CreateEncoder` 不存在（也没有工厂），只有 rk3588 能真编码。
3. `desktop_source/` 是**空目录**（没有实现也没有 CMake 引用），不要以为有桌面采集后端。
4. `processor_interface.h` 目前只有接口，没有实现类被任何节点使用（图像处理走 `common/preprocess`；
   硬件 2D 从 2026-12-07 起走 `rga_interface.h`，原因见 [include/README.md](include/README.md) §4-1）。
