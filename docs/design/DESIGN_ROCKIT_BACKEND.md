# DESIGN_ROCKIT_BACKEND —— 第二个媒体方案：rockit 后端（VI / VPSS / VGS / RGN / VENC，编译期切换）

> 状态：**规划（未落地）**
>
> 定位：给 `evs_media` 增加一条**可选**的 rockit 后端路线；原 V4L2 / RGA / MPP 方案、
> `evs_comm`、`evs_upgrade`、通信协议与全部指令**逐字节不变**。
> 相关：[design/README.md](README.md)（设计索引）· `src/platform/README.md` ·
> `scripts/tests/run_t8_deps.sh` · `scripts/tests/run_t16_cmd.sh` ·
> `docs/history/WORKLOG.md`（2026-12-14 条）· `docs/history/TESTLOG.md`

**一句话**：`make rockit` 产出 `out-rockit/bin/evs_media_rockit`；默认后端 = VGS（换掉 `rga_api` 的 TU）
+ VENC（换掉 `encoder` 的 TU）；VI 按 `rk:` 源前缀可选；VPSS / RGN 降级为编译期可选（默认 OFF，
仅当 S0 探针达标才打开）；通信协议层与全部 `0x01xx` / `0x02xx` 指令语义不变，`evs_comm` 不在 rockit
构建里重编。

**已拍板（2026-12-14 用户确认）**：

1. 允许在 `VpssNode` / `OsdNode` 里加 `#if EVS_WITH_ROCKIT` 的可选路径（默认关；原生构建预处理后
   逐字节一致）。同性质地，`module_vi.cpp::ResolveSrc()` 允许一处同款 `#ifdef` 分支用于 `rk:` 前缀
   （见 §3.4）。
2. rockit VGS 的 `backend()` 返回 **`"rockit-vgs"`**（`t9_osd.cpp` / `t11_ai.cpp` 的白名单要追加这一项）。
3. 独立构建目录 **`out-rockit/`**，产物 **`out-rockit/bin/evs_media_rockit`**；`make rockit` / `make run-rockit`。

## 0. 一页结论

| 项 | 结论 |
| --- | --- |
| 第二条路线怎么开 | `make rockit` = `cmake -B out-rockit -DEVS_MEDIA_BACKEND=rockit`（默认 `native`）；宏 `EVS_WITH_ROCKIT` 只由该后端定义 |
| 产物 | `out-rockit/bin/evs_media_rockit`（唯一可执行）；`evs_comm` / `evs_upgrade` 不编、不链、不重命名 |
| 哪些模块真换后端 | **VGS（默认 ON）· VENC（默认 ON）· VI（可选，按 `rk:` 源前缀）· VPSS / RGN（编译期可选，默认 OFF）** |
| 与原方案的关系 | 原 `out/`、`Makefile` 默认目标、`config/node.json` / `osd.json` / `push.json`、协议、指令全部不动；两套构建目录可并存 |
| 为什么不是「全 `SYS_Bind`」 | 现有节点是「取帧 → 处理 → 推槽位」的帧队列模型；rockit 的 VI→VPSS→VENC 绑定链要求一次性接管整条链路，会绕开 `module_*` 里的槽位 / 池化 / 延迟统计 / 上报 / 录像逻辑，且与 4 路混合源（UVC / 文件 / RTSP）不兼容（§2 方案 E） |
| 最大风险 | ① `RK_MPI_SYS_Init/Exit` 与现项目 `MppEncoder` / `mpp_buffer_group` 共存；② `RK_MPI_SYS_CreateMB` 包外部 dma-buf 的 `fd()==-1` / `pFreeCB` 时序；③ `0x0120 zoom.ratio` 全量程（100–700%）与 VGS 缩放上限；④ MIPI / ISP 当前无 overlay、无 `librkaiq`（VI 前提不具备） |
| 判级 | **L-B**（新能力：新构建后端 + 新目录 `src/platform/rockit/` + 新 target；不改校准点、不改默认构建）。若将来设为默认或进入交付包 → 升 **L-C** |

## 1. 判据：什么时候值得上 rockit，什么时候不值得

### 1.1 现状（为什么想要第二条路）

- **VGS**：RGA im2d 只暴露 `blit` / `crop_to_origin` 两个原语；PiP、AI 预处理、采集色转都是「一次
  blit」。rockit VGS 用 `RK_MPI_VGS_BeginJob` + add task + `EndJob` 能在一张 job 里串 crop / scale /
  fill，但当前 RGA 路径实测已达标（T12：YUYV→NV12 1920×1080 **1.65 ms/帧**；OSD PiP **0.76~1.20 ms/帧**）。
  **收益有限，价值是「打通另一套硬件抽象、可切换、可对照」**。
- **VENC**：现 MPP 编码器已跑通（T13/T14 回环、录像与推流）；rockit VENC 提供 `GetStream` + 通道属性
  统计。收益 = 统一走 rockit 时少一套 MPP 调用面；**风险 = 生命周期 / 统计字段 / 首帧延迟必须实测**。
- **VPSS**：RK3588 上 VPSS 与 RGA 是不同硬件块，可分担 2D 负载；但 `RK_MPI_VPSS_GetChnFrame` 返回
  **rockit 持有的 MB**，现有 `FrameBuffer` 是池化块 → 必须拷一次，**不是零成本**。
- **RGN**：`RK_MPI_RGN_AttachToChn` 只能挂 rockit 的通道（VI / VPSS / VENC），**不能直接挂项目池块**；
  且现 OSD 在 CPU / RGA 上已有全量断言覆盖（T9）。
- **VI**：rockit VI 走 MIPI / ISP 管线（`rk_mpi_vi.h`），本机**没有 overlay、没有 `librkaiq`**（前序调查
  结论），且 `Image_Type` 需要 sensor / ISP 配置。UVC（V4L2，含 MJPG 软解 + RGA 色转）已经工作 →
  rockit VI 仅在 `media-ctl -p` 能看到 ISP 实体时才有意义。

### 1.2 判据表

| 模块 | 改基线风险 | 落地成本 | 现有能力是否够 | 判决 | rockit 构建默认 |
| --- | --- | --- | --- | --- | --- |
| **VGS** | 低（TU 替换；接口只有 `blit` / `crop_to_origin` 两原语） | 低 | 够（1.65 ms/帧） | 换 TU，作为第二条路的第一个验证点 | **ON** |
| **VENC** | 中（回调时序 / 统计 / 首帧） | 中 | 够（MPP 已跑通） | 换 TU；必须过 S0 探针 ②，不达标则 S2 不合并（rockit 构建退回 MPP） | **ON** |
| **VI** | 高（ISP / MIPI 前提不具备） | 高 | UVC 已够 | **可选**：`rk:` 源前缀显式开启；S5 独立步骤 | 按配置（默认无 `rk:` 即不用） |
| **VPSS** | 中（必须拷一次 + 节点钩子） | 中 | 够（电子变倍 RGA 一条 blit） | **编译期可选，默认 OFF**；S0 探针 ③ 量出每帧拷贝成本 < 0.5 ms 且确有多路并发需求才开 | **OFF** |
| **RGN** | 高（只能挂通道） | 中高 | 够（RGA + CPU 路径 + T9 断言） | **编译期可选，默认 OFF**；仅当探针 ④ 的「私有 VPSS 通道 + RGN」方案通过才开 | **OFF** |

### 1.3 非目标（明确不做）

- 不做运行时后端切换（改配置即 RGA ↔ VGS）→ 见 §2 方案 B。
- 不用 rockit TGI（固定 pipeline，适用 UVC/UAC，与现有节点模型冲突）。
- 不替换 `decoder`（MPP 硬解保留）。
- 不把 `evs_comm` / `evs_upgrade` 拉进 rockit 构建。
- 不让 `RK_MPI_SYS_Init` 出现在 `evs_media_rockit` 之外的进程。
- 不修改 `src/comm/**`、`src/common/**`、`src/upgrade/**`、`config/*.json` 基线。

## 2. 取舍（五个方案，为什么选 A）

| 方案 | 形状 | 优点 | 致命点 / 为什么淘汰 |
| --- | --- | --- | --- |
| **A 编译期 TU 替换 + 独立构建目录（采用）** | `EVS_MEDIA_BACKEND=rockit` → `out-rockit/`；`rga_api` / `encoder` / `capture` 按宏选 TU；节点只在 `#if EVS_WITH_ROCKIT` 处留可选路径 | 原生构建 0 行为变化且可验证（预处理 diff + T8/T9 回归）；`*_interface.h` 零改动；失败可整目录丢弃 | 一次构建只能一套后端 —— 但这正是目标（要双份就两个构建目录） |
| B 运行时配置选后端（`backend: rockit`） | 两套实现同一份二进制，工厂读配置 | 切换方便 | 二进制里同时有两套 `RK_MPI_SYS_Init` / MPP / rockit 生命周期；`librockit.so` 进默认 `evs_media` 依赖闭包 → 违反「原方案零影响」；T8 依赖守卫要放宽 |
| C 同一 `out/` 出两个 binary | 复用构建目录 | 省磁盘 | `out/lib` 里 `librga_api.so` / `libencoder.so` 只有一份 → 两个 binary 实际加载同一份后端库（假切换）；且污染现有 `out/` 产物 |
| D 新增 rockit 节点类型（`vi_rk` / `vpss_rk` …） | `node_factory` 多注册几个 type | 不动旧实现 | 每个节点复制一遍槽位 / 池化 / 统计 / 热更 / 上报逻辑；`config/node.json` 维护两套链路；失败面最大 |
| E 全 `RK_MPI_SYS_Bind` 直连链（VI→VPSS→VENC） | rockit 自己跑整条管线，进程只收码流 | 最贴近 rockit 官方示例、CPU 最低 | 绕过现有流水线全部节点（OSD / AI / 录像 / 推流复用 / 命令热更都要重写）；混合源（文件 / RTSP / UVC）不可用；与「不改原方案」根本矛盾 |

**结论**：选 **A**。判据 = 「新增后端必须能以正交开关加入，且原生路径的可验证不变量能被脚本证明」，
只有 A 同时满足。

## 3. 硬约束：不影响原方案（可验证不变量）

### 3.1 允许改动的文件白名单（超出即视为违反设计）

| 文件 / 目录 | 允许的改动 | 原生（`out/`）编译结果要求 |
| --- | --- | --- |
| `Makefile` | 新增 `rockit` / `run-rockit` 目标（调 `cmake -B out-rockit -DEVS_MEDIA_BACKEND=rockit`）+ `info` 打印后端 | 默认目标行为不变 |
| 顶层 `CMakeLists.txt` | 解析 `EVS_MEDIA_BACKEND`（`native` 默认 / `rockit`）；`rockit` 时 `add_compile_definitions(EVS_WITH_ROCKIT)`、媒体可执行名变量 | 默认分支与原文件等价 |
| `cmake/FindRockit.cmake`（新） | 查 `librockit.so` + 头目录；找不到 `FATAL_ERROR`（只被 rockit 分支调用） | 不被 native 流程调用 |
| `src/main/CMakeLists.txt` | rockit 分支：目标名 `evs_media_rockit`、`EVS_PROCESS` 只保留 media、向 `src/main/media` 传 `EVS_WITH_ROCKIT` | native 目标名仍 `evs_media` |
| `src/platform/rga/CMakeLists.txt` | 新 `elseif(EVS_WITH_ROCKIT)` → `rockit_vgs_rga.cpp` + PRIVATE 链 `rockit_util` | 原 `rk3588 AND BUILD_RGA` 分支不变 |
| `src/platform/encoder/CMakeLists.txt` | 新 `elseif(EVS_WITH_ROCKIT)` → `rockit_venc_encoder.cpp` + PRIVATE 链 `rockit_util` | 原 generator 表达式不变 |
| `src/platform/capture/CMakeLists.txt` + `capture_factory.{h,cpp}` | 枚举追加 `CAPTURE_ROCKIT` + `#ifdef EVS_WITH_ROCKIT` 分支建 `RockitViCapture`；rockit 分支链 `rockit_util` | 枚举在平台库内部头，无外部 ABI；分支被 `#ifdef` 包住 |
| `src/platform/rockit/`（新目录） | `CMakeLists.txt`（target `rockit_util`）+ `rockit_runtime.{h,cpp}` + `rockit_mb.{h,cpp}` + `rockit_err.{h,cpp}` + `rockit_vgs_rga.cpp` + `rockit_venc_encoder.cpp` + `rockit_vi_capture.{h,cpp}` + `README.md` | 不在 native 构建中编译 |
| `src/platform/include/media_runtime.h`（新） | 只声明 `plat::MediaRuntimeInit()` / `plat::MediaRuntimeShutdown()`，**无任何 rockit 类型** | 头文件本身无害；native 不调用 |
| `src/main/media/media_service.cpp` | 仅 `#ifdef EVS_WITH_ROCKIT` 两处调用（启动 / 退出，位置见 §4.5） | `#ifdef` 预处理后与改前**逐字节一致** |
| `src/pipeline/module_vpss/` | 仅 `#if EVS_WITH_ROCKIT` 可选路径（`vpss.backend:"rockit"`，缺省不走） | 预处理逐字节一致；默认值不变 |
| `src/pipeline/module_osd/` | 仅 `#if EVS_WITH_ROCKIT` 可选 RGN 路径（`osd.engine.rgn`，默认 `false`） | 同上 |
| `src/pipeline/module_vi/module_vi.cpp` | 仅 `ResolveSrc()` 内 `#ifdef EVS_WITH_ROCKIT` 的 `rk:` 前缀分支（→ `CAPTURE_ROCKIT`） | 同上 |
| `scripts/tests/run_t17_rockit.sh` + `scripts/tests/t17_rockit.cpp`（新） | 见 §6 | native 不构建 |
| `scripts/tests/t9_osd.cpp` / `t11_ai.cpp` | `backend()` 白名单**追加** `"rockit-vgs"`（不删原值） | native 断言数不变 |
| `scripts/tests/run_t8_deps.sh` | 追加 rockit 侧依赖断言（§6） | native 断言不变 |
| 文档 | 见 §9 | — |

**零改动区**（`git diff --name-only` 不得出现）：`src/pipeline/**`（除上表三处 `#ifdef` 钩子）、
`src/common/**`、`src/comm/**`、`src/upgrade/**`、`src/main/comm/**`、`src/main/upgrade/**`、
`src/platform/include/{rga,encoder,capture,decoder}_interface.h`、`encoded_packet_source.h`、
`config/**`、`src/comm/protocol/**`（含 `media.json`、`*_protocol_gen.*`、`gen_protocol.py`）。

### 3.2 五条原生不变量（每条都要有命令 / 脚本证据）

1. **产物不变**：`make` 后 `out/bin/evs_media` 行为与改前一致；`make test` 现有脚本全绿。
2. **依赖闭包不变**：`librockit.so` 只出现在 `out-rockit/` 的闭包里；`out/lib` 的 `libcommon_api.so` /
   `libframe_pool_api.so` / `libcomm_api.so` / `out/bin/evs_comm` / `out/bin/evs_upgrade` 的
   `readelf -d` 递归**不含** `librockit`。
3. **头文件边界**：`src/common/**`、`src/pipeline/**` 的**头文件**不得出现 `rockit` / `rk_mpi_` /
   `rk_comm_`（`grep` 断言，与 T13 的厂商头 grep 同款）。
4. **行为回归**：`make test`（T3 / T7 / T9 / T11 / T12 / T13 / T14 / T15 / T16 …）结果与改前一致；
   `run_t16_cmd.sh` 面向 native 的结果不变。
5. **生命周期只在媒体进程**：`RK_MPI_SYS_Init/Exit` 只编进 `rockit_util`，只有 `evs_media_rockit`
   链它；`evs_comm` / `evs_upgrade` 不在 rockit 构建里（`EVS_PROCESS` 强制仅 `media`）。

### 3.3 `backend()` 字符串

- `RgaInterface::backend()`：native 原值不变（`"rga"` / `"cpu(no-rga)"` / `"cpu(version-mismatch)"`）；
  rockit VGS 实现返回 **`"rockit-vgs"`**（用户拍板）。
- 断言更新：`t9_osd.cpp` / `t11_ai.cpp` 对 `backend()` 的白名单**追加** `"rockit-vgs"`；
  `pip_backend()` / `pip_stats()` 的统计口径不变。

### 3.4 钩子纪律（`#if EVS_WITH_ROCKIT` 统一规则）

- 钩子内**不得引用 rockit 头**：只调用平台层已有抽象（`RgaInterface` / `EncoderInterface` /
  `CaptureInterface`）；若 RGN 需要新抽象，新增**纯虚接口头**（`src/platform/include/rgn_interface.h`），
  厂商类型一律不出 `src/platform/rockit/`。
- native 侧必须能证明不参与编译：对带钩子的原生 TU 做预处理对照（§6 第 2 步）。
- 默认值不变：无 `rk:` 前缀不走 `CAPTURE_ROCKIT`；`vpss.backend` 缺省沿用现逻辑；`osd.engine.rgn`
  默认 `false`；钩子里的可选路径**失败一律回落原路径**（沿用 `osd_rga` 的「告警一次 + 回落」口径）。

## 4. 形状（可直接照写的构建 / 目录 / 接口 / 生命周期）

### 4.1 构建契约

```text
# 默认（不变）
make            → cmake -B out          → out/bin/evs_media, out/bin/evs_comm, out/bin/evs_upgrade
# 第二条路
make rockit     → cmake -S . -B out-rockit -DEVS_MEDIA_BACKEND=rockit → out-rockit/bin/evs_media_rockit
make run-rockit → 同上产物 + 同 config/node.json 冒烟
make info       → 多一行：EVS_MEDIA_BACKEND=native|rockit
```

- 顶层 `CMakeLists.txt`：
  ```cmake
  set(EVS_MEDIA_BACKEND "native" CACHE STRING "媒体后端：native(V4L2/RGA/MPP) | rockit")
  if(EVS_MEDIA_BACKEND STREQUAL "rockit")
      add_compile_definitions(EVS_WITH_ROCKIT)   # 只在本构建目录生效
      set(EVS_MEDIA_BACKEND_ROCKIT ON)
  endif()
  ```
- `cmake/FindRockit.cmake`：查 `ROCKIT_ROOT`（默认 `${PROJECT_SOURCE_DIR}/install/${PLATFORM}`，回退
  `${PROJECT_SOURCE_DIR}/3rdparty/${PLATFORM}/rockit`）下的 `include/rockit/rk_comm_vgs.h` 与
  `lib/librockit.so`；导出 `ROCKIT_INCLUDE_DIRS` / `ROCKIT_LIBRARIES` / `Rockit_FOUND`。资产布局
  （与 `rknn` 同规矩）：
  ```text
  install/rk3588/include/rockit/rk_comm_{mb,vgs,vpss,rgn,vi,venc,sys}.h  rk_mpi_{sys,vgs,vpss,rgn,vi,venc}.h  ...
  install/rk3588/lib/librockit.so     # 现成副本在 3rdparty/rk3588/rockit/{include,lib}/（3rdparty 不入库）
  ```
  ★ 依赖来源 = `3rdparty/rk3588/rockit-sdk/mpi/sdk/include/*.h` + `lib/lib64/librockit.so`；
  `librockit.so` 的 `DT_NEEDED` 含 `librockchip_mpp.so.1`，与项目 MPP 副本 sha256 一致（前序调查结论）。
  优先 `.so` 而非 `librockit.a`：保持 `DT_NEEDED` 可被 T8/T17 机械断言。
- `rockit_util`（`src/platform/rockit/CMakeLists.txt`）：
  ```cmake
  set(TARGET_NAME rockit_util)
  add_library(${TARGET_NAME} ${MODULE_LIB_TYPE})
  find_package(Rockit REQUIRED)
  target_sources(${TARGET_NAME} PRIVATE rockit_runtime.cpp rockit_mb.cpp rockit_err.cpp)
  target_include_directories(${TARGET_NAME} PUBLIC
      ${PROJECT_SOURCE_DIR}/src/platform/include
      ${ROCKIT_INCLUDE_DIRS})
  target_include_directories(${TARGET_NAME} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/common)
  target_link_libraries(${TARGET_NAME} PRIVATE ${ROCKIT_LIBRARIES} frame_pool_api)
  ```
  该子目录只在 `EVS_MEDIA_BACKEND STREQUAL "rockit"` 时 `add_subdirectory`。
- TU 二选一表（每个工厂仍然**只有一个定义**）：

| target | native | rockit（`EVS_WITH_ROCKIT`） |
| --- | --- | --- |
| `rga_api` | `rockchip_rga.cpp`（或 `null_rga.cpp`） | `src/platform/rockit/rockit_vgs_rga.cpp`（定义 `plat::CreateRga()`） |
| `encoder` | `rk_mpp_encoder.cpp`（或 `null_encoder.cpp`） | `src/platform/rockit/rockit_venc_encoder.cpp`（定义 `CreateEncoder()`） |
| `capture` | `v4l2_capture.cpp` / `ffmpeg_capture.cpp` | 追加 `src/platform/rockit/rockit_vi_capture.cpp`；`capture_factory.cpp` 的 `#ifdef EVS_WITH_ROCKIT` 分支建 `RockitViCapture` |
| `evs_media` → `evs_media_rockit` | 链 `rga_api` / `encoder` / `capture` / `frame_pool_api` / … | 追加 PRIVATE 链 `rockit_util` |

### 4.2 新目录文件清单（`src/platform/rockit/`）

| 文件 | 职责 | 关键点 |
| --- | --- | --- |
| `CMakeLists.txt` | `rockit_util` target | 只被 rockit 分支 `add_subdirectory` |
| `rockit_runtime.{h,cpp}` | `plat::MediaRuntimeInit/Shutdown` = `RK_MPI_SYS_Init()` / `RK_MPI_SYS_Exit()`，幂等（重复调用只计数）并打一行 `[rockit] init/exit` | 只由 `media_service.cpp` 的 `#ifdef` 调用；与 MPP `mpp_buffer_group` 生命周期错开（§4.5） |
| `rockit_mb.{h,cpp}` | `FrameBuffer` dma-buf → `MB_BLK` 包装（`RK_MPI_SYS_CreateMB` + `MB_EXT_CONFIG_S`），`pFreeCB` 只记账**不释放池块**；`fd()<0` / 失败返回无效句柄让调用方走兜底 | MB 包装生命周期 = 单次调用；**不跨帧缓存**（池块会被回收） |
| `rockit_err.{h,cpp}` | `RK_S32` → 字符串（`RK_ERR_*` 表）+ `LogOnce(tag, rc)` | 统一日志前缀 `[rockit]` |
| `rockit_vgs_rga.cpp` | `plat::CreateRga()` 的 rockit 实现：`blit` = 单 job 单 task（`RK_MPI_VGS_BeginJob` → `AddScaleTask` / `AddDrawTask`（按格式）→ `RK_MPI_VGS_EndJob`）；`crop_to_origin` 同构；`backend()` 返回 `"rockit-vgs"`；构造时探测一次 VGS，失败 `ready()==false`（上层按既有契约回落 CPU） | 输入输出用 `rockit_mb` 包 `RgaImage::fd`；`stride` 按像素 → 字节（换算留在一处，禁止节点再算）；格式映射见 `rk_comm_vgs.h` 的 `PIXEL_FORMAT_E` |
| `rockit_venc_encoder.cpp` | `CreateEncoder()` 的 rockit 实现：`open()` = `RK_MPI_VENC_CreateChn` + `SetChnAttr`（H264/H265、rc/bitrate/gop/fps）；`encode()` = `SendFrame` + **同一调用内** `GetStream` 取完本帧全部 packet，逐包回调 `EncodeCallback`（`pts_us` 透传帧时间）；`close()` = `StopChn` + `DestroyChn` | ★ **契约 = 一次 `encode()` 的回调恰好属于这一帧**（`module_push.h` 的单帧码流累积靠它把回调归并成录像/推流用的一帧）；异步吐流会破坏时间轴 → 必须同步循环到 `NO_BUF/TIMEOUT` 再返回；profile/align 对齐 MPP 现有值 |
| `rockit_vi_capture.{h,cpp}` | `CaptureInterface` 实现：`open()` 解析 `rk:` 后同构五段（`dev:width:height:format:fps`）；`RK_MPI_VI_SetDevAttr/EnableDev/SetChnAttr/EnableChn/Start`；`read_frame()` = `GetChnFrame` → 拷进 `FrameBuffer` → `ReleaseChnFrame`；`close()` 逆序停 | 仅当 `media-ctl -p` 有 ISP 实体且 sensor / ISP 资产在位才可用；本机当前**不可用**（S0 探针 ⑤ 留证） |
| `README.md` | 模块说明（L-B「模块 README 一节」） | 现状 / API / 限制 / 探针结论 |

新增纯接口头（**不含厂商类型**，放 `src/platform/include/`）：

```cpp
// media_runtime.h —— 平台运行期初始化（rockit 构建里 = RK_MPI_SYS_Init/Exit）
namespace plat {
bool MediaRuntimeInit();
void MediaRuntimeShutdown();
}
```

（RGN 若 S6 落地，另加 `rgn_interface.h`：`class RgnInterface { virtual bool attach(uint32_t chn, int region_id) = 0; ... }`
+ 工厂 `CreateRgn()`；S1–S5 不出现。）

### 4.3 五个模块的映射与开关

| 模块 | rockit API（头） | 落点 | 配置入口 | 帧归属 | rockit 构建默认 |
| --- | --- | --- | --- | --- | --- |
| **VGS** | `rk_mpi_vgs.h`（Scale / Draw / Cvt task）+ `rk_comm_mb.h` | TU `rockit_vgs_rga.cpp` 替换 `rga_api` | 无（走既有 `RgaInterface`） | 调用方 dma-buf，零拷贝 | **ON** |
| **VENC** | `rk_mpi_venc.h` + `rk_comm_venc.h` + `rk_comm_mb.h` | TU `rockit_venc_encoder.cpp` 替换 `encoder` | `config/push.json` 的 `push.*`（字段不变：`codec`/`fps`/`bitrate`/`gop`） | 输入 `FrameBuffer` 包 `MB_BLK`（零拷贝；`fd()<0` 则拷贝） | **ON** |
| **VI** | `rk_mpi_vi.h` + `rk_comm_vi.h` | 新 TU `rockit_vi_capture.cpp` + 工厂 `#ifdef` 分支 + `ResolveSrc()` 的 `rk:` 前缀 | `vi.src = "rk:dev:...:格式:fps"` | `GetChnFrame` 的 MB → 拷进池块 | **可选（配置显式）** |
| **VPSS** | `rk_mpi_vpss.h` + `rk_comm_vpss.h` | `VpssNode` 的 `#if EVS_WITH_ROCKIT` 路径 + 新 TU `rockit_vpss.{h,cpp}` | `vpss.backend: "rockit"`（缺省不走） | `GetChnFrame` MB → 拷进节点输出帧环（一次拷贝） | **OFF（编译期可选）** |
| **RGN** | `rk_mpi_rgn.h` + `rk_comm_rgn.h` | `OsdNode` 的 `#if EVS_WITH_ROCKIT` 路径 | `osd.engine.rgn: true`（缺省 `false`） | 只能挂 rockit 通道 → 私有 VPSS 通道转发（§4.7） | **OFF（编译期可选）** |

### 4.4 内存互操作规则（`rockit_mb`）

1. **零拷贝优先**：`FrameBuffer::fd() >= 0` 时用 `RK_MPI_SYS_CreateMB` 包装外部 fd（`MB_EXT_CONFIG_S`
   填地址 / 大小 / fd / cache 属性）；`pFreeCB` 只归还包装对象、**绝不释放池块**（池块归 `MemPool`）。
   每帧创建、每次调用结束销毁包装，不跨帧持有。
2. **`fd() < 0` 或 `CreateMB` 失败**：VGS 按既有契约 `blit()` 返回 false → 上层回落 CPU（PiP 同现有实现）；
   VENC 退化为 `memcpy` 进 rockit 内部 `MB_BLK` 再送（功能不断）。
3. **cache 一致性**：包装外部 fd 是否 cacheable 由 `MB_EXT_CONFIG_S` 决定；若 cacheable，送 VGS / VENC
   前按需 flush / 取帧后 invalidate（`RK_MPI_SYS_MmzFlushCache` 或等价接口）——**不假设，S0 探针 ① 用
   反复读写 30 帧 + 抽像素验证**。
4. **对齐**：`RgaImage::stride` 是像素；rockit 的 `u32VirWidth` 也是像素级，但 `u32Width` / 输出宽高要满足
   各模块对齐（S0 探针测 VGS 输出宽度对齐）；换算与 `rockchip_rga.cpp` 同处，**节点里不许再算一遍**。
5. **不新增 FD / MB 池**：不修改 `frame_mem.{h,cpp}`、`MemPool`、`FrameBuffer`（零改动区）。

### 4.5 生命周期（rockit 构建）

```text
InstallCrashHandler
  → 读配置
  → [EVS_WITH_ROCKIT] plat::MediaRuntimeInit()      # RK_MPI_SYS_Init()（MemInit 之前）
  → MemInit()                                        # MPP 缓冲组照旧
  → build_all() / start_all()
  → ... 主循环 ...
  → stop_all() / sets.clear()
  → MemManager::FreeMem()
  → [EVS_WITH_ROCKIT] plat::MediaRuntimeShutdown()   # RK_MPI_SYS_Exit()（FreeMem 之后）
```

- 顺序理由：`RK_MPI_SYS_Exit()` 必须在所有 rockit 通道 / MB 销毁之后（`stop_all`）；`FreeMem` 释放池块前
  若仍有 rockit 线程持有包装 MB，`pFreeCB` 会迟到回调到已回收块 → 先 `stop_all` 停通道、再 `FreeMem`、
  最后 `SYS_Exit`。
- 正常退出与信号 / 异常退出都走同一处 `MediaRuntimeShutdown()`（放媒体服务收尾函数，内部幂等）。
- `evs_comm` / `evs_upgrade` 不含该调用（也不在 rockit 构建内）。

### 4.6 配置兼容

- **同一份 `config/node.json` + `osd.json` + `push.json`**：rockit 构建直接消费现有配置，**无新必填字段**。
- 新增字段全部**可选且默认关闭**：`vi.src` 的 `rk:` 前缀；`vpss.backend:"rockit"`；`osd.engine.rgn:true`。
- native 构建遇到这些值：`ResolveSrc` 原生分支不认 `rk:` 前缀（按既有「无前缀」规则处理并失败）；
  `vpss.backend` 未知值保持现有忽略 / 告警口径（**不新增报错**，避免改变 native 行为）。

### 4.7 VPSS / RGN 可选路径的形状（钩子只做选择题）

`VpssNode`（`#if EVS_WITH_ROCKIT`）：

```cpp
// 仅当 data["backend"] == "rockit" 且 rockit 构建时：
//   open_zoom() 改走 rockit_vpss_open()；process_frame() 走 rockit 分支
//   （RK_MPI_VPSS_GetChnFrame → 拷到 next_out_frame() → ReleaseChnFrame）
// 其它分支（缺省路径）一行不变
```

`OsdNode`（`#if EVS_WITH_ROCKIT`）：

```cpp
// 仅当 engine.rgn == true 且 rockit 构建时：建私有 VPSS 通道把本帧送进 RGN 覆盖再取回
// 失败 / 未配置：回落原 CPU / RGA 路径（告警一次）
```

（两处缺省路径**一行不变**；`#if` 未定义时预处理输出与原文件一致 —— T17 第 2 步断言。）

### 4.8 构建产物与目录布局

```text
out-rockit/
├── bin/evs_media_rockit          # 唯一二进制（不覆盖 out/bin/*）
├── lib/librga_api.so libencoder.so libcapture.so librockit_util.so ...
└── ...
```

- `out-rockit/` 需进 `.gitignore`（若现有规则只写 `out/` 则补一行 `out-rockit/`，S1 检查项）。
- 运行 / 冒烟沿用 `out/logs` 之外的独立目录或环境变量（不覆盖默认 `out/` 的输出）。

## 5. 通信指令兼容（不改协议、不改语义）

| 类别 | 编号 | 落点 | rockit 构建的要求 | 守门 |
| --- | --- | --- | --- | --- |
| 参数命令 | `0x0101`–`0x0112`、`0x011F`、`0x0180`、`0x0181`（OSD） | `media_command_bridge` → `OsdNode::hot_*` | 热更入口不加条件；未启用 RGN 时仍是 CPU / RGA 路径 | `run_t16_cmd.sh` 在 `BUILD=out-rockit` 上重跑（T17 第 7 步） |
| 变倍 | `0x0120 zoom.ratio`（`VpssNode::hot_set_zoom`） | `module_vpss.cpp` | 必须接受**全量程 100–700%**；VGS / VPSS 缩放上下限在 S0 探针核对；硬件不支持的倍率**不能返回成功却丢帧**（要么拒绝并回 `kBadParam`，要么回落 RGA blit） | T17：100 / 250 / 700 边界 + 回执语义与 native 一致 |
| 录像开关 | `0x0130 record.enable`（`RecordNode::hot_set_enabled`） | `module_record.cpp` | 不改（rockit VENC 码流喂同一个 `EncodedPacket` 链） | T17 + T16 回归 |
| 周期上报 | `0x01A0`–`0x01A6`（含 `report.stats` 的帧率 / 码率 / 编码耗时；`0x01A6` 检测框） | `media_service.cpp::publish_reports()` | 字段继续有值：VENC 的统计由 `rockit_venc_encoder` 自测 + `RK_MPI_VENC_GetChnAttr` 提供；`0x01A6` 与 VENC 无关 | T17 字段存在且数值非 0 |
| 错误回执原因码 | `cmd_protocol` 既有枚举 | `src/comm/protocol/**` | 复用既有码，不新增、不改含义 | `git diff src/comm` 为空（编译期枚举集合不变） |
| comm 通道命令 | `0x0201` / `0x0202` | `src/comm/**` | 完全不改、不重编 | T8 native 断言不变 |

- **协议零改动**：`src/comm/protocol/media.json`、`media_protocol_gen.*`、`cmd_protocol.*`、`comm_protocol.*`、
  `gen_protocol.py` 不在白名单（`git diff` 必须为空）。
- `evs_comm` 不在 rockit 构建里：rockit 构建 `EVS_PROCESS` 强制 `media`；`make rockit` 不重编
  `out/bin/evs_comm` —— 原来的 comm 进程照常与 rockit media 跨进程通过 MQTT 通信（两边只依赖 JSON 协议
  语义，不共享二进制布局）。
- 回执策略不变：`seq >= 1` 才回；`ParseTopic` / 解码失败码不变。

## 6. 验收：`scripts/tests/run_t17_rockit.sh`

每步独立可判定：

1. **native 零回归**：`make` → `make test`（现有脚本结果与改前一致；T3 / T7 / T9 / T11 / T12 / T13 / T14 /
   T15 / T16 全绿）。
2. **native 预处理等价**：对白名单里 4 个带钩子的原生 TU（`media_service.cpp` / `module_vpss.cpp` /
   `module_osd.cpp` / `module_vi.cpp`）做预处理对照（同编译选项，`EVS_WITH_ROCKIT` 未定义）与改前一致
   → 证明钩子不参与 native 编译。
3. **原生依赖闭包**：`run_t8_deps.sh` 原断言 + 新增：`out/bin/evs_media`、`out/lib/libcommon_api.so`、
   `libframe_pool_api.so`、`libcomm_api.so`、`out/bin/evs_comm`、`out/bin/evs_upgrade` 的 `readelf -d`
   递归**不含** `librockit`。
4. **rockit 构建**：`make rockit` RC=0；`out-rockit/bin/evs_media_rockit` 存在；`out-rockit/bin/evs_comm`
   与 `evs_upgrade` **不存在**；`readelf -d out-rockit/bin/evs_media_rockit` 含 `librockit.so` 与
   `librockit_util.so`；`out/lib`（native）未受影响。
5. **静态边界**：`grep -rn 'rk_comm_\|rk_mpi_\|rockit' src/common src/pipeline --include=*.h` 0 命中；
   `git diff --name-only -- src/comm src/upgrade src/common` 空。
6. **rockit 功能探针**（`t17_rockit.cpp`，仅 rockit 构建编）：`CreateRga()` 存在且
   `backend() == "rockit-vgs"`；VGS `blit` 像素抽样与 CPU 对照；VENC 编码 → 解包（首包 IDR、能被 MPP
   解码器解出同尺寸帧）；`MediaRuntimeInit/Shutdown` 幂等；`fd() < 0` 兜底路径。
7. **通信兼容**：`BUILD=out-rockit` 重跑 `run_t16_cmd.sh`（或 T17 内置同款断言）——含 `0x0120` 的
   100 / 250 / 700 边界与录像开关。
8. **退出**：限时跑 `out-rockit/bin/evs_media_rockit`（或 `timeout 20 make run-rockit`）→ 正常退出、
   无残留、`[rockit] exit` 一行、`FreeMem` 正常。

## 7. 顺序（S0–S7，每步有独立验收）

| 步 | 内容 | 产物 | 验收判据 | 是否合入 |
| --- | --- | --- | --- | --- |
| **S0 探针** | 下列 ①–⑤（不是生产代码） | `/tmp/` 探针日志 + TESTLOG L1 一行 | 每条给出数字 / 结论（写回 §7.1） | 纯探针，不合入代码 |
| **S1 骨架** | `EVS_MEDIA_BACKEND` / `FindRockit.cmake` / `rockit_util`（runtime + mb + err）/ `rockit` CMake 分支 / `Makefile` 目标 / `evs_media_rockit` / `run_t17_rockit.sh` 第 1–4 步 | `src/platform/rockit/` 骨架 | `make` 与 `make test` 全绿；`make rockit` RC=0；产物名 / 依赖符合 §6 第 4 步；T17 第 1–4 步 PASS | 合入（L-B） |
| **S2 VENC** | `rockit_venc_encoder.cpp` + 统计 / 码流契约测试 | TU + T17 第 6 步 VENC 段 | 1 帧 1 回调契约；GOP / 码率 / 首帧 IDR；与 MPP 输出帧数一致；与 `MppEncoder` 同进程共存 30 s 无冲突 | 合入（探针 ② 不过则不合并） |
| **S3 VGS** | `rockit_vgs_rga.cpp` + `backend()=="rockit-vgs"` + t9 / t11 白名单追加 | TU | rockit 构建下 T12 像素对照一致；OSD PiP / AI 预处理 / 采集色转不回归；`backend()` 断言 | 合入 |
| **S4 VPSS（可选）** | `VpssNode` 的 `#if EVS_WITH_ROCKIT` 路径 + `rockit_vpss.{h,cpp}` | 钩子 + TU | 探针 ③ 拷贝成本 < 0.5 ms/帧 才进入；电子变倍像素 / 热更 / T15 同口径 | 默认 **OFF**；探针达标后合入 |
| **S5 VI（可选）** | `RockitViCapture` + `ResolveSrc` 的 `rk:` 前缀 + 工厂分支 | TU + 1 处 `#ifdef` 分支 | 探针 ⑤ 前提具备（ISP 实体 + rkaiq）；否则只落骨架 + 文档声明「硬件前提不具备」 | 可选 |
| **S6 RGN（可选）** | `OsdNode` 钩子 + `rockit_rgn` | 钩子 + TU | 探针 ④ 通过（私有 VPSS 通道开销可接受）；像素与 T9 一致 | 默认 **OFF** |
| **S7 文档** | 本文件状态行 → 落地程度；`src/platform/rockit/README.md`；WORKLOG / HANDOFF §1.9；T17 收尾 | 文档 | 按 `HANDOFF §2.10` 判级（仍 L-B，除非改默认） | — |

### 7.1 S0 探针清单（下一步立即做，仍不是生产代码）

1. **MB 包装 ↔ VGS 往返**：`FrameBuffer`（dma-buf）→ `RK_MPI_SYS_CreateMB` → VGS scale / cvt → 抽 4 点
   像素；30 帧延迟；`fd()==-1` 兜底分支；缩放 1.0×–7.0×（对应 0x0120 的 100–700）；`pFreeCB` 次数 / 时机。
2. **VENC 契约**：`SendFrame` + `GetStream` 单帧延迟、每帧 packet 数、首包是否 IDR、GOP 是否按 `gop`、
   与项目 `MppEncoder` 同进程共存、`RK_MPI_SYS_Init/Exit` 重复 10 次是否干净。
3. **VPSS 拷贝成本**：`GetChnFrame` → 拷到 `FrameBuffer` 每帧耗时（NV12 1920×1080，4 路并发）与
   `ReleaseChnFrame` 时序。
4. **RGN 通道**：`AttachToChn` 到私有 VPSS 通道 vs 挂 VENC 通道的开销与像素结果；复核「不能挂用户池块」。
5. **VI 前提**：`media-ctl -p` 实体名、`/dev/video*` 分布、`librkaiq` 是否在盘、无 ISP 配置时
   `EnableChn` 的返回码。

## 8. 风险与未验证项（每条挂探针）

| # | 风险 | 未知点 | 探针 | 兜底 |
| --- | --- | --- | --- | --- |
| R1 | rockit 与 MPP 共存 | `RK_MPI_SYS_Init` 与 `mpp_buffer_group` / MPP 平台初始化相互影响（两者都带 `librockchip_mpp.so.1`） | S0-② | 冲突则整条路重估；不达标不进主线 |
| R2 | 外部 fd 包装 | `CreateMB` 对外部 dma-buf 的 `pFreeCB` / cache / flush 语义 | S0-① | `fd()<0` 或失败 → VENC 拷贝兜底 / VGS 回落 CPU |
| R3 | zoom 全量程 | VGS / VPSS 缩放比上下限是否覆盖 100–700% | S0-① | 超限返回错误码，不回「成功但丢帧」；必要时回落 RGA blit |
| R4 | VENC 时序 | `GetStream` 是否同步、是否跨帧残包、停流清理 | S0-② | 同步循环到无包；不达标 → S2 不合并 |
| R5 | MIPI / ISP | 本机无 overlay、无 rkaiq → VI 不可端到端 | S0-⑤ | S5 停在骨架 + 记录限制（不影响 VGS / VENC） |
| R6 | 依赖闭包漏泄 | `rockit_util` / `librockit.so` 被 native 库间接链上 | T8 + T17 第 3 / 4 步 | 全部 PRIVATE 链；断言失败即阻断 |

## 9. 文档义务（L-B）

- **本轮（纯设计，2026-12-14）**：新增本文件 + `docs/design/README.md` 索引一行 + `docs/README.md`
  索引登记 + `docs/HANDOFF.md` §1.9 一行（+ §1.4 design 树一行）+ `docs/history/WORKLOG.md` 一条 +
  `.clinerules/00-handoff.md` 跳读表一行；**不动** §0 / §1.2 / 附录 B / `STATUS.md`（未改基线）。
- **S1 起每步**：TESTLOG L1 一行（探针 / 构建证据）；模块落地时补 `src/platform/rockit/README.md`
  （L-B 的「模块 README 一节」）；若后续将 rockit 设为默认或纳入交付包 → 升 **L-C**
  （§0 / §1.2 / 附录 B / `STATUS.md`）。
- 不改原方案的行为 / 依赖 / 协议 → 不写 `BUG_CASES` / `INTERVIEW`（除非实现期踩到有原理含量的坑，
  按硬约束 9 / 11 补）。
