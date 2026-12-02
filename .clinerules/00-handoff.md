# 项目接手入口（Cline 自动加载 · 先读这一屏再动手）

> 本文件只是**索引 + 事实卡**，完整内容在 **`docs/HANDOFF.md`**（唯一权威接手文档）。
> **不要用 `search_codebase` 全仓扫描来"重新了解项目"**：文件清单在 HANDOFF §1.4，现状在 §0/§1.2，限制在 §2，任务→文件在 §1.9。

## 现状卡（2026-11-15 基线；若与 git 实际不符，以 git 为准并回写文档）

| 项 | 值 |
| --- | --- |
| 分支 / 基线 | `rk3588`（跟踪 `origin/rk3588`）· **代码校准点 = 本笔 `feat(osd)`（OSD S0–S6，2026-12-02，hash 用 `git log -1` 查）；前一个 = `14c00ab`（`build(deps)`，2026-11-30：拆出 `frame_pool_api` + T8 依赖守卫）**；远端 `origin/rk3588` = `05d821f`（2026-11-30 已推送 `4842da3..05d821f` 共 4 笔：`feat(record)` / `feat(comm)` 设备侧 broker / `build(deps)` 拆库 / `docs:` 全量对齐）· 领先笔数以 `git log --oneline origin/rk3588..HEAD` 为准（写本文件时 = 0）· 再前校准点 = `4842da3` / `55b7627` / `45466ae`（`flush`：注释掉历史兼容壳 `EdgeVisionService` 的 CMake target（`src/main/CMakeLists.txt`）、把 `config/2.mp4`（32.6 MB）提交入库、根 README 增 ffplay 拉流 demo；**`make`/`make run` 不再重建该壳**，`out/bin/EdgeVisionService` 为旧产物）· 再前 `017b19d`（2026-11-15：升级骨架 `src/upgrade/` + `evs_upgrade` + 三进程 systemd unit `scripts/deploy/` + `make run-all`；再前 `422b2c4` = ZLM 日志级别 error-only，再前 `0117907` = 2026-11-14 `comm:` 通信层 + 进程拆分）· 已入库（2026-12-02：叠加节点 `module_osd` 的 S0 探针 + S1 骨架 + S2 像素基元 + S3/S4 绘制接线 + S5 PiP + S6 参数对象，**已随 `feat(osd)` 入库**，见下表 OSD 行；`config/2.mp4` 已随 `45466ae` 入库、32.6 MB，按"C 接受现状"处理，不移出索引）· 更早校准点 `f0b7899` = 崩溃采集；再前 `45a070c` / `12f5480` / `15cf975` / `114c94d` / `c557d89` / `eac4bb0` / `29ab58b`） |
| 环境 | aarch64 板端本机编译 · **C++14** · cmake 3.22 · g++ 11.4 · 8 核 |
| 构建（已实测） | `make` → `cmake -S . -B out && cmake --build out -j"$(nproc)"`（默认构建目录 `out/`；2026-11-12 起，`build/` 为历史目录）。**进程可选编**（2026-11-14 起，11-15 增 `upgrade`）：`-DEVS_PROCESS=media\|comm\|upgrade`（可逗号组合；不指定 = 全编）、`make media` / `make comm` / `make upgrade`（单 target）、`make proc PROC=comm`（改默认集，持久）、`make info` 查当前值（含 `REC_DIR`）、`make delete-record`（清 `out/recordings` 录像产物，`REC_DIR=` 可指别处） |
| 冒烟运行 | 媒体 **`make run-media`**（`./bin/evs_media ../config/node.json`，4 路出帧 + `FreeMem` 后退出）；通信 **`make run-comm`**（`./bin/evs_comm ../config/comm.json`，无 broker 时按 `reconnect_delay_ms` 指数退避重试、不退出）；**MQTT 服务端（broker）`make run-broker`**（`install/rk3588/sbin/mosquitto -c config/mosquitto.conf`）；升级 **`make run-upgrade`**（`./bin/evs_upgrade ../config/upgrade.json`，默认常驻；一次性动作 `ARGS="--status"` / `"--check --dry-run"` / `"--verify=/path/manifest.json"`）；兼容壳 `make run`（`EdgeVisionService`，同 `evs_media`；**★ 该 target 已在 `45466ae` 注释掉，全新构建目录不再产出，`out/bin/EdgeVisionService` 为旧产物**）；**三进程一起跑 `make run-all`**（`scripts/run/run-all.sh`：**broker 先起**（端口就绪轮询 ≤5 s、1883 已占用则复用）→ media → comm / upgrade，日志 `out/logs/{broker,media,comm,upgrade}.log`，Ctrl+C 一次全收（media 先停走 `FreeMem`、broker 最后停），任一业务进程崩了整体收尾并返回非 0；`EVS_BROKER=0` 用外部 broker；单独调试仍用 `run-broker`/`run-media`/`run-comm`/`run-upgrade`，跟日志 `make logs`）。都等价 `cd out && LD_LIBRARY_PATH="lib:../install/rk3588/lib" ./bin/<目标>`；**ZLM 日志自 2026-11-15 起默认只留 error**（`EVS_ZLM_LOG_LEVEL=0~4` 临时放开，见 `docs/ops/COMMANDS.md` §2.6） |
| 开机自启 | **broker + 三进程 = 6 个 unit**（2026-11-30 增 `evs-broker`）：`sudo scripts/deploy/install.sh install`（`evs.target` + `evs-broker` / `evs-media` / `evs-comm` / `evs-upgrade` / `evs-rollback`；`enable evs.target` 即全起；`evs-broker` 写 `Before=` 三个业务 unit、`evs-comm` 写 `After=/Wants=evs-broker` **软依赖**）；`--dry-run` 只渲染 + `systemd-analyze verify`（本机实测 0 告警）、`status`（含 1883 实听）/ `uninstall`；历史单进程单元 `evs-edgevision.service` **会抢 8550**（脚本告警）。见 `docs/ops/COMMANDS.md` §12 + `scripts/deploy/README.md` |
| 真实主链路 | **两个进程 + 一个兼容壳 + 升级进程骨架**：`src/main/media/`（`evs_media`：`media_service.{h,cpp}` 编排 = 崩溃 handler → `load_with_fallback` → `MemInit` → `build_all` → `start_all` → 信号 → 有序停止 → `FreeMem`；`main_media.cpp` 只做入口）、`src/main/comm/`（`evs_comm`：`config/comm.json` → `CommManager` 建通道 → 收包/状态打印 → 信号 → `StopAll`+`Clear`）、`src/main/upgrade/`（`evs_upgrade`，2026-11-15 骨架：`upgrade_service.{h,cpp}` = 状态机 + 事件上报 + 命令入队；清单/验签/取数/槽位已实现，解包/`systemctl`/帧率为桩）、`src/main/main.cpp`（兼容壳 `EdgeVisionService`，调同一个 `evs::media::Run()`；**该 target 已在 `45466ae` 注释掉**）。**`src/comm/` 与 `src/upgrade/` 是库、`src/main/{comm,upgrade}/` 是进程**，别混。`src/main/test/main_node.cpp`（`testnode`）**当前不参与构建** |
| 技术栈 | V4L2/FFmpeg 采集 → `MemBlock` 内存池（块内内存 rk3588 = MPP DRM 缓冲，`common/frame_mem.*`）→ `PipelineNode` 流水线 → MPP 编码 → ZLMediaKit RTSP；通信进程 `evs_comm` = `comm_api`（UDP/MQTT）旁路，**媒体进程尚未接总线** |
| 通信层（2026-11-14，已入库） | `src/comm/` → `libcomm_api.so`：`CommBase` 抽象基类（五个钩子 `DoInit/DoStart/DoStop/DoSend/ReceiveLoop` + 内部接收线程 + 状态机 + `last_error()`）、`UdpComm`（POSIX socket/poll，**零第三方依赖**）、`MqttComm`（libmosquitto **C API** + pimpl，`install/rk3588` 2.0.22，重连重订阅）、全局单例 `CommManager`（`Create` 工厂 + 注册表 + 统一回调带通道名）。★ **UDP 无需 zltoolkit**（`install/` 无其 C++ 头，只有 ZLMediaKit 的 C API）；★ MQTT 的 `kServer` = 通配订阅 `evs/v1/#` 的**订阅端角色**，broker 是独立进程。验收 `./scripts/tests/run_t6_comm.sh` → 43 项 PASS。**媒体进程未接总线**（`media_service.cpp` 不创建通道），**通信进程已用它**（`src/main/comm/main_comm.cpp` 读 `config/comm.json`）。说明见 `src/comm/README.md` |
| 升级骨架（2026-11-15，已入库 `017b19d`） | `src/upgrade/` → `libupgrade_api.so`：`upgrade_types`（Phase 11 / ErrorCode 16+1）、`manifest`（清单解析 + semver + §5.5 判定 + `..`/绝对路径拦截）、`verifier`（SHA-256 + Ed25519，PEM 与 32 字节裸公钥；`OpenSslCompileTimeVersion()` vs `OpenSslRuntimeVersion()` 自检）、`fetcher`（file/http；`fork/execvp` 调 curl，`.part` + 重试退避，不走 shell）、`slot_manager`（releases/current/previous + 原子写 `fsync` 文件与目录 + 水位）、`health_check`（RTSP URL + TCP 探活）。进程 `src/main/upgrade/` → `out/bin/evs_upgrade`（状态机真源 `upgrade_service.cpp`；`main_upgrade.cpp` 只做 argv/崩溃 handler）。★ **验签口径 = `openssl pkeyutl -sign -rawin`（不预哈希）**；★ OpenSSL 默认取 `install/<平台>` 3.5.4（系统 3.0.2 不许混入，configure/启动都打印版本）。**桩（`E_NOTIMPL`，不假装成功）**：解包、逐文件校验、`systemctl`、ffprobe 帧率、旧版本清理、掉电轮转恢复。验收 `./scripts/tests/run_t7_upgrade.sh` → 146 单元 + 13 CLI 全 PASS。说明见 `src/upgrade/README.md`、设计见 `docs/design/DESIGN_UPGRADE.md` |
| 录像节点（2026-11-30，**已提交：`feat(record)`**） | `src/pipeline/module_record/` → 节点 `RecordNode`（`module_record.cpp`）+ 封装 `Mp4Muxer`（`mp4_muxer.cpp`，**唯一碰 libav\* 的地方**）+ `src/pipeline/encoded_packet.h`（`EncodedPacket` / `AnnexBHasIdr`）。数据来源：`PushNode::publish_encoded_packet()` 把本帧 Annex-B 挂到 `MemMeta` 的 `"encoded"` 槽位（`start()` 扫下游 `wants_encoded_packet()`，无录制节点时零开销；`push.enable=false` 也能录）。落盘三格式（`config` 的 `format`）：`fmp4`（默认）按关键帧切段 → fMP4（`frag_keyframe+empty_moov+default_base_moof`）/ `es` 同路 Annex-B 原样落 `.h264/.h265`（段首补 VPS/SPS/PPS，零封装，无时间戳索引）/ `nv12` 不经编码器直接落上游 `"nv12"` 槽位成紧凑 `.nv12`（剥 stride）+ 同名 `.json`（宽高/帧数/时长/估算 fps/`ffplay` 命令），`wants_encoded_packet()` 在 `nv12` 返回 false；三者统一 `.tmp` + `fsync`（文件+目录）+ 原子 `rename`；保留 `max_files` / `retention_days` / `min_free_mb`（删本节点最旧段）/ 内存水位（`/proc/meminfo` 1 s 缓存）。`config/node.json` ch0 = `vi → vpss → push → record → print`。实测：5 段 `hevc 1024x576` MP4（每段 5 s / 120 帧，MPP 实际 `gop=120`，`segment_seconds` 只是下限）、SIGINT 末段收口、`max_files=2` 清理生效；默认配置（ch0 摄像头 `dev:/dev/video0` 1080p@30 + 3 路文件并发）录 1 段 `hevc 1920x1080` / 282 帧 / 9.47 s / 162 KB，`rec0` 0.03 ms·帧⁻¹；全新构建树 `cmake -S . -B /tmp/evs_fresh && cmake --build -j8` RC=0。★ **本仓库 `install/<平台>/include` 的 FFmpeg 头没有 `extern "C"`**，C++ 里必须自己包（否则链接报 `undefined reference to av*`，BUG_CASES B15）。TESTLOG §5.28；三格式冒烟（fmp4 / es 段首参数集 / nv12 + `.json`）见 TESTLOG §5.30；**2026-11-30 全仓改名 `moudle_*` → `module_*`**（目录/源文件/头保护宏，TESTLOG §5.29）；**同日检查分析修 6 项**（磁盘/目录检查失败 5 s 退避（nv12 逐帧 `statvfs` + 日志刷屏 4 s 93 行 → 1 行）、es 参数集不齐不开段、0 帧段丢弃、保留同秒按文件名 tie-break、sidecar 增 `decode`（ffmpeg；本机无 `ffplay`）、内存水位日志真实阈值），7 个边界场景补测见 TESTLOG §5.31 |
| 帧内存池拆库（2026-11-30，**已提交：`14c00ab`**） | 新增 `frame_pool_api`（`MemManager/{MemPool,MemManager}.cpp` + `frame_mem.cpp`，MPP **PRIVATE**、`EVS_FRAME_MEM_MPP` 只给它），`common_api` 只剩 crash / configmgr / preprocess → `libcommon_api.so` 不再 `DT_NEEDED librockchip_mpp`，`evs_comm` / `evs_upgrade` 启动不再加载 MPP（板端那行 `mpp[..]: mpp_platform: client 12 driver is not ready!` 从这两个进程消失）。头文件不搬家 → `#include "MemPool.h"` 零改动；`pipeline_api` PUBLIC、`evs_media` / `decoder` PRIVATE 链它（decoder 的栈上 `FrameBuffer` 析构要 `FrameMemFree`）。新增 **T8 依赖守卫** `scripts/tests/run_t8_deps.sh`（13 条 `readelf`/`nm -D`/`ldd` 断言，`make test` 的 `run_t*.sh` glob 自动纳入；负向实验 6 条 FAIL 证明能抓回退）。实测：T8 12/12、T6 43 项 PASS、`make run-media` 仍 `[FrameMem] backend: MPP DRM buffer group` + `FreeMem: 释放 50 块 / 100 个槽位`；原理 BUG_CASES §2.20 / INTERVIEW §4.21 / TESTLOG §5.34 |
| 叠加节点 `module_osd`（2026-12-02，**工作树 S0–S6**） | 声明式 NV12 叠加节点 `src/pipeline/module_osd/module_osd.{h,cpp}`：`set_data` 一次把 JSON 编译成 `std::vector<OsdElement>`（颜色在配置期按 BT.601 有限范围 RGB→YUV），运行期零解析；五类元素 `text` / `box` / `crosshair` / `track` / `pip`；严格校验（未知字段忽略、已知字段类型/范围/枚举错**整体拒**、错误串带 `elements[2].rect:` 定位）；非法配置或 `enable=false` → **纯透传零开销**；`config/node.json` ch0 = `vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`（**S4 起 `enable=true`**）；`node_factory` 注册 `\"osd\"`；`pipeline_api` **PRIVATE** 链 `librga`（T8 第 13 条断言：只有 `evs_media` 的依赖闭包含 librga）。验收 T9 **256 项 PASS**（S1 104 + S2 的 J 段 47 + S4 的 K 段 21 + S5 的 L 段 19 + **S6 的 M 段 65**）/ T8 13/13 / T3 **116**（含 B2 段 include 断言）。★ **2026-12-02 配置外置**：osd 的 `config` 只写 `{"include": "osd.json"}`，内容在 `config/osd.json`（`general` = ch1~ch3 1024×576，`channels["0"]` = ch0 1920×1080，**命中通道整段替换 general、不合并**）；`NodeConfigManager::ExpandInclude()` 通用机制（独占该段 / 不递归 / 路径相对主配置文件目录），`node.json` 另加 ch1 的 osd 走 `general`；T3 增 B2 段 8 项 → **116 项**（B24：脚本原写死 `build/lib` 假绿灯，已改 `${BUILD:-out}`）。★ **S3+S4 已完成**：`OsdNode::draw_once()`（run() 与 T9 共用的唯一入口）→ `draw_frame()` → `draw_element()` 只做"配置 → `pre::` 结构体"翻译（**不写第二套 YUV 循环**），text/track 标签走 `pre::OsdRenderer`（需 `BUILD_FREETYPE_OSD=ON`，缺字体只跳文字 + 告警一次），box/crosshair/track 边框走 `pre::FrameDrawer`；★ **S5 已完成**：`draw_pip()` 改为 **RGA 两段式**（`imcrop` → 私有 `pip_buf_`（`FrameBuffer` + dma-buf，stride 按 16 对齐）→ `improcess` 贴到目标偏移），封装在 `osd_rga.{h,cpp}`（pimpl，头文件不出现 im2d 类型；`EVS_ENABLE_RGA` 宏；`imcheckHeader()` 启动检查），失败/不满足门禁时回退 `pip_copy_cpu()`（= S4 原实现）；门禁含 **框宽 ≥ 68**（驱动下限：66 FAILED / 68 SUCCESS）与**目标框整体在帧内**（RGA 不做裁剪），`pip_backend()` / `pip_stats(){cpu,rga,fallback}` 可查"这次是谁画的"（CPU 兜底后像素断言同样绿 —— B24 同源教训）。`enable=false` **一个像素都不读写**（K2 `memcmp` 全帧 0 差异）。★ **正式配置已接 PiP**（2026-12-02）：`config/osd.json` 的 `channels["0"].elements` 追加 `pip`（`src_rect [0,0,640,360]` → `dst_rect [1280,720,640,360]`，白框 2px；同帧自搬运、排在 text/crosshair 之后 → 右下那份带左上文字，目视即可确认），`general` 不动（1024 宽放不下 x=1280）；T3 断言随之 `元素数 2 → 3` + 断言第 3 个是 pip（**仍 116 项**）。同机三方实测（4 路负载，`[print0] osd0` 中位数）：无 pip **3.30** / RGA **4.02** / 强制 CPU **6.10** ms → 增量 RGA ≈0.7、CPU ≈2.8 ms/帧，均 29~30 fps 不掉帧、无回落告警；端到端像素证据（`osd.json` 符号链接正式配置 + ch0 `record{nv12}` 10 s）：第 100 帧 dst 内部 vs src **0 差异**（Y 636×356 / UV 636×178）（TESTLOG §5.40）。★ **帧级目视验收**（`file → osd → record{nv12}` 10 s，第 60 帧逐像素采样）：box 976 / crosshair 156 / track 471 / pip 边框 396 / 白字 149 命中，bbox 全部落在配置坐标；PiP dst 内部与 src **33728 像素 0 差异**；`enable=false` 负向对照五项命中**全 0**。真实配置 1080p `osd0` **0.94~1.54 ms/帧**、链路 29.2~30.4 fps 不掉帧；默认构建（`BUILD_FREETYPE_OSD=OFF`）RC=0、0 warning。★ **S0 板端 RGA 能力矩阵**（真实 DRM 池帧逐像素校验）：`imcrop` 1:1 **可用**（640×360 0.124/0.210 ms、1080p 0.775/1.269 ms），其余 `imfill`/`imfillArray`/`imrectangle`/`imblend`→NV12/`imcvtcolor` NV12↔RGBA **全 EIO**（dmesg `Failed to map attachment, ret[-5]`）→ **只有 PiP 用硬件，其余全 CPU 直写 NV12**；与 2026-11-11 探针不一致处只写"本仓库当前路径下不可用"（未二分）。★ 顺带修 `draw_banner()` 底条漏乘 `scale`（BUG_CASES §2.23 + M17）。设计 `docs/design/DESIGN_OSD.md`（§2.4 S5 探针 · §6 S5 已完成）；原理 BUG_CASES §2.21+§2.22+§2.23+§2.25（M19/M20）/ INTERVIEW §4.22+§4.23+§4.24+§4.27 / TESTLOG §5.35+§5.36+§5.37+§5.39+§5.40 |
| P0 问题 | 14 项（P0-2 / 3 / 4 / 6 / 7 / 12 / 13 / 14 已修复；P0-5 核实为假阳性；P0-9 / P0-11 于 2026-11-10 修复；P0-10 的「可拷贝 / 无析构」于同日 RAII 收口，**只剩 `capacity` 语义**；剩 3 项：P0-1 / P0-8 / P0-10（部分）），见 `docs/STATUS.md` §4.1 |

## 跳读表（**不要全文读**：先跑一条命令拿行号，再定向读区间）

```bash
grep -nE '^#{1,2} ' docs/HANDOFF.md     # ~150 token，一次拿全部章节行号
```

| 我要做的事 | 读 `docs/HANDOFF.md` 的哪些章节 |
| --- | --- |
| 不知道读哪篇 / 找某个子目录的说明 | 先看 **`docs/README.md`**（文档总索引）+ 各目录 `README.md`：`docs/` `scripts/` `cmake/` `config/` `src/` |
| 只想了解现状 | §0（30 秒事实卡）+ §1.2（关键坐标） |
| 动手改代码前 | §1.4（目录地图）+ §1.7（内存池/节点 API 速查） |
| **规定 / 红线（任何改动都必须读）** | §2 全部（2.1–2.9） |
| 修某个 P0/P1 | §1.5（构建坑）+ §1.9（任务→文件）+ R1 + R4 |
| 加一个新节点 | §2.4（流水线与内存池）+ R2 |
| **加通信通道 / 用 UDP·MQTT 收发 / 加通信后端** | **`src/comm/README.md`**（§3 server-client 语义 · §5 回调三条硬约束 · §9 已知限制）+ §1.4 的 `comm/` 块 + §1.9「用 UDP / MQTT 收发消息」行 |
| **改升级 / OTA（清单、验签、取数、槽位、回滚）** | **`src/upgrade/README.md`**（现状 · 桩清单 · 8 条实现约束 · API）+ **`docs/design/DESIGN_UPGRADE.md`**（§5 清单 · §6 状态机 · §7 回滚 · §9 topic · §10 配置 · §11 构建）+ §1.9「改升级 / OTA」行 + `config/upgrade.json`；验收 `scripts/tests/run_t7_upgrade.sh` |
| **改录像 / 加录制能力（分段、保留、磁盘/内存水位）** | `src/pipeline/module_record/`（`module_record.cpp` 分段与保留 · `mp4_muxer.cpp` fMP4 封装）+ `src/pipeline/encoded_packet.h` + §1.9「改录像」行；**FFmpeg 头必须 `extern "C"` 包裹**（BUG_CASES B15），验收记录 TESTLOG §5.28 |
| **拆分进程 / 只编一个进程（`evs_media` · `evs_comm`）** | §0「两个进程」行 + §1.5「进程可选编」行 + §2.5 第 7 条（`EVS_PROCESS`）+ §1.9「只编某个进程 / 加第三个进程」行 |
| **崩溃了 / 卡死 / 要看崩溃变量** | **`docs/ops/CRASH_DUMP.md`**（全流程 + core 命名 + 抓不到的原因（按链路 7 段 27 条））+ §1.10（四层与四条约束）+ `docs/ops/COMMANDS.md` §11（体检 / 归档改名 / 解析）+ `docs/history/BUG_CASES.md` B12/B13 |
| **程序开机自启** | `docs/ops/COMMANDS.md` §12（systemd unit；`LimitCORE=infinity` 决定 core 能不能落盘） |
| 排障 | R4（口诀） |
| **记测试 / 查回归结果 / 证明"已修复"** | 不在 HANDOFF：用 **`docs/history/TESTLOG.md`**（L1 冒烟表 + L2/L3 明细，含模板与必填项） |
| **复盘某个 bug 为什么发生 / 面试怎么讲** | 不在 HANDOFF：用 **`docs/history/BUG_CASES.md`**（原理剖析 + 代码位置 + 定位手法 + 面试说法；修 bug 后必须追加） |
| **命令怎么敲（构建 / 运行 / 看内存 / 临时探针 / git）** | 不在 HANDOFF：用 **`docs/ops/COMMANDS.md`**（分类命令手册，每条带作用与实测输出，末尾有踩坑表） |
| **准备面试（怎么讲 / 内核问到哪 / 练 C 去哪练）** | 不在 HANDOFF：用 **`docs/interview/INTERVIEW.md`**（高频 · 核心 · 深入问答，附内核边界与 C 语言落点） |
| 全量接手 / 换人 | 全文（约 450 行，~10k token，仅必要时代价） |

> 这套跳读法把常任务的上下文成本压到 1–4k token；只有"第一次全量接手"才需要读全文。

## 硬约束（摘自 HANDOFF §2，违反即错误交付）

1. **C++14**：不用 `std::any` / `if constexpr` / 结构化绑定等 C++17+ 特性。
2. 不引入 `install/` 中没有的新第三方库；不顺手重命名目录（改名须作为独立任务；节点目录统一 `module_*`）。
3. 不提交 `out/`、`build/`、`install/`、`3rdparty/`、`.vscode/`（已在 `.gitignore`）。
4. 不 `git push --force`、不 `git reset --hard`、不碰 `main` 分支。
5. 内存池取块（`acquire` / `getBlock`）之后，**所有失败分支都必须 `release`**。
6. 没有实际执行编译/运行，不许声称"已修复 / 已通过"。
7. 不做任务范围之外的"顺手修"（格式化、改名、重构）。
8. **测试必须留痕**：改代码/改配置后按 `docs/history/TESTLOG.md` 的分级写记录（L1 一行冒烟 / L2 任务小节 / L3 里程碑），无记录的"已通过"视为未验证。
9. **修 bug 必须写档案**（用户 2026-11-09 明确要求）：凡是"有原理含量"的 bug（现象与根因跨层 / 只在并发时序内存残留下复现 / 涉及资源所有权与跨组件共享状态 / 曾被误判方向），修完必须在 **`docs/history/BUG_CASES.md`** 追加案例（现象 → 位置到函数级 → 根因原理 → 修复 → 为什么难发现 → 面试怎么讲），并更新其 §1 索引表；与代码同一批提交。纯笔误只在 `STATUS.md` 标注。
10. **`git push` 之前必须先问用户**（用户 2026-11-14 明确要求）：先说明**要推哪几个 commit、推到哪个分支、涉及哪些文件**，拿到明确答复（"推"/"可以"）后才执行 `git push`。**不许**在收尾流程里"顺手推一下"，也不许因为上一次同意过就默认继续推。`git push --force` 永远禁止（见第 4 条）。细则见 `docs/HANDOFF.md` §2.6 第 9 条。
11. **修完问题必须把「原因 + 解决措施」写进面试文档**（用户 2026-11-30 明确要求）：凡是"修掉一个问题 / 补上一个边界 / 纠正一个错误判断"，都要在 **`docs/interview/INTERVIEW.md` §4「深入问题」追加一题**（或并入已有题目），内容固定四段：**现象 → 根因原理（到函数级代码位置）→ 解决措施（改了什么、为什么这么改）→ 面试怎么讲**；同时按第 9 条写 `docs/history/BUG_CASES.md`、按第 8 条写 `docs/history/TESTLOG.md`，三份与代码同一批提交。只改代码不写"为什么 + 怎么修的"视为未交付。


## 会话收尾

**提交 ≠ 推送**：`git commit` 后默认停手；要不要 `git push` 由用户决定（硬约束第 10 条：推送前必须先问，报「推哪几笔 + 哪个分支 + 哪些文件」）。

代码/构建/依赖发生变化时（新的代码提交 / 构建方式改了 / 修掉某个 P0；**纯 `docs:` 提交不算**），同步更新：
`docs/HANDOFF.md` 的 §0 事实卡、§1.2 关键坐标、附录 B 变更记录，以及本文件的现状卡。

任何构建/运行/测试之后，把结论追加到 `docs/history/TESTLOG.md`（L1 一行式即可；修 P0/P1 或完成一个任务时写 L2 小节），提交时与代码同一 commit。

修掉"有原理含量"的 bug（见硬约束第 9 条）时，同时追加 `docs/history/BUG_CASES.md` 案例并更新其 §1 索引表。

**修完任何问题**（bug / 边界 / 纠正过的错误判断）时，按硬约束第 11 条在 **`docs/interview/INTERVIEW.md` §4「深入问题」** 追加一题（现象 → 根因原理（到函数级位置）→ 解决措施 → 面试怎么讲），与代码同一批提交。

## 已入库追加（2026-12-02，OSD **S6：参数对象 + 运行期热更 + 关机回写**）

- 新增 `src/pipeline/module_osd/osd_params.{h,cpp}`：`OsdElement`/`OsdFontCfg`/`OsdEngineCfg`/`OsdConfig` 从 `module_osd.h` 搬来；元素新增 `id`/`id_explicit`（显式 id 优先，否则自动 `<type>#<下标>`）；`ParseOsdSegment()`（解析/校验与配置文件**共用一套**）；**`OsdParams`** = 参数对象（`raw_` 文件段镜像 + `snapshot_` 写时复制快照 + `include_*` 回写目标；`Load`/`snapshot`/`ApplyPatch`/`SetEnabled`/`SetElementEnabled`/`SetElementColor`/`Dump`/`dirty`/`Persist`）；`WriteFileAtomic`（`.tmp`+fsync+rename+fsync dir）。
- `NodeConfigManager::ExpandInclude()` 展开后注入 `_include_file`（realpath 绝对路径）+ `_include_key`（`channels/<ch>` / `general` / 空）→ 节点才知道"写回哪个文件的哪一段"；`hot_dump()`/`Persist()` 前剔掉这两个键。
- 节点：`run()`/`draw_once()` 每帧取快照；`stop()` 里 `Persist()`（**只在 dirty 时写**、`_comment` 保留、写前自检、内联配置明确拒绝）；新增 7 个线程安全 `hot_*` 入口（整节点 / 单元素 / 颜色 / 通用 patch / `hot_dump` 回执 / dirty·目标查询 / `hot_save_now`）。**通信总线仍未接**（`evs_comm` 侧无命令），接口已就绪。
- `config/osd.json`：元素加显式 `id`（`title`/`center`/`pip`/`gen-*`）+ `_comment` 增热更说明。
- 验收：T9 **256 项 PASS**（新增 M 段 65）、T3 116、T8 13/13、构建 RC=0、真实 `evs_media` 打印 `[OsdNode] 参数回写目标: …/config/osd.json ← channels/0`；记录 TESTLOG §5.41 / INTERVIEW §4.28 / DESIGN_OSD §9 / `module_osd/README.md` §11。
- **别忘**：`run_t5_builder.sh` 仍 RC=2（`test_builder` target 早已被 `src/main/CMakeLists.txt:103` 注释），与本轮无关。
