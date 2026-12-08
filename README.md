# EdgeVisionService

> **边缘视觉服务原型**：配置驱动装配 → 视频采集 → 统一内存池 → 节点流水线 → MPP 硬件编码 → RTSP 推流。
> 主平台 **RK3588**（aarch64 板端本机编译，MPP / V4L2 / RGA）；x86_64（FFmpeg）作为开发调试目标。
> 工程标准 **C++14** · CMake 3.22 · g++ 11.4 · 8 核 · 无 CTest / CI（回归靠 `scripts/tests/` 的可重跑脚本）。

## 1. 这是什么

| 项 | 值 |
| --- | --- |
| **能跑什么** | `config/node.json` 描述的 **4 路链路**（1 个摄像头 + 3 路 mp4）同时出帧并推 RTSP；`Ctrl+C` → 正序停线程 → 释放 ZLM 流 → `FreeMem` 归还 50 块 → 程序退出码 0（2026-12-08 复核：ch0 真 1080p / `MJPG`，出帧 **24.9~25.5 fps** = 相机唯一帧率，TESTLOG §5.87） |
| **进程形态** | **三个进程 + 一个兼容壳**（2026-11-14 拆分 + 2026-11-15 加升级）：`evs_media`（媒体）/ `evs_comm`（通信）/ `evs_upgrade`（OTA 升级：检查/验签/取数/槽位切换/**解包/逐文件 sha256+mode 校验/`systemctl` 逆序停正序起/ffprobe 帧率**均已落地，2026-12-04 起源码内已无 `E_NOTIMPL` 桩）/ `EdgeVisionService`（旧名字，与 `evs_media` 共用同一份 `media_service` 逻辑；**该 target 已在 `45466ae` 注释掉，`make` 不再重建，`out/bin/EdgeVisionService` 为旧产物**） |
| **通信** | `src/comm/` = `libcomm_api.so`：`CommBase` + `UdpComm` / `MqttComm` + 全局 `CommManager`，`scripts/tests/run_t6_comm.sh` 43 项断言。**媒体进程已接命令下行（2026-12-03；2026-12-09 起 13 条命令按 `node` 分流到 OSD / 变倍 / 录像）**：`media_command_bridge` 订阅 `evs/v1/media/cmd/#` → 对应节点的 `hot_*` → 回执 `/rpy`（**`seq=0` 不回执**）；上报 `report/*` 只接了 `detect`；`libcomm_api.so` 不链帧内存池 / MPP（T8 守卫） |
| **升级（OTA）** | `src/upgrade/` = `libupgrade_api.so`（清单解析 / semver 兼容判定 / SHA-256 + Ed25519 验签 / file·http 取数 / releases·current·previous 槽位原子切换 / 解包 + 逐文件校验 + 原子晋升 / `systemctl` 停起 / RTSP+TCP+ffprobe 探活 / ELF ABI 戳门禁）+ `evs_upgrade` 进程，`scripts/tests/run_t7_upgrade.sh` **264 项**（库单测 + CLI 段，全 PASS）。**每进程一个版本号**（`.versions`，设备侧 `CheckManifest` 按它判重 → 同版本 18 ms 收尾、不重复下载 8.4 MB）+ **构建戳跟着编译走**（`.build_stamp`：真重编才刷新，同一份二进制反复打包版本号不变，`src/upgrade/README.md` §7.10 / §7.11）。**未做**：掉电轮转恢复、配置外置到 `data_root/config`、真实 `/opt/edgevision` 安装（需 root）、跨机 ABI 戳一致性；`libupgrade_api.so` 不链 MPP（T8 守卫） |
| **叠加（OSD）** | `src/pipeline/module_osd/` = 声明式叠加节点（`text` / `box` / `crosshair` / `track` / `pip` / `ai`（检测框），配置里写"画什么"），在 `push` 之前原地改 NV12；配置外置 `config/osd.json`（`general` + `channels["<id>"]` **整段替换**）；PiP 走 RGA 两段式（`imcrop` → 私有缓冲 → `improcess`，框宽 < 68 回退 CPU），文字 / 框 / 十字全 CPU 直写 NV12（板端 `imrectangle` / `imblend`→NV12 均 EIO）。**S6 起带参数对象 `OsdParams`**：运行期 `hot_*` 热更（写时复制快照，绘制线程看不到半份配置）+ `stop()` 时原子回写该段（`.tmp` + fsync + rename，只写 dirty，保留 `_comment`）；`scripts/tests/run_t9_osd.sh` **307 项**（含 M2-2 `ai` 检测框元素 O 段 51 项）。★ **通信入口已接（2026-12-03）**：`evs_media` 收 MQTT 命令 → `hot_*` → 回执 `/rpy`（见上「通信」行；`seq=0` 不回执） |
| **AI 检测（`module_ai`，P1–P4 已完成 + M2-1 跟踪 / M2-2 OSD 动态框）** | 链路 `vi → vpss → ai → osd → push`：抽帧(`target_fps`) → RGA `NV12→RGB888` → `rknn_inputs_set(UINT8)` → `rknn_run` → 9 路 int8 输出 → DFL 解码/NMS → `"ai"` 槽位 → **Y 平面画框** → **`report.detect` 上报**（走已有 report 通道）。`option(BUILD_AI_RKNN)` 默认 **OFF**（OFF 时 `pipeline_api` 不 `DT_NEEDED librknnrt`，产物与不接节点等价）；`config/ai.json` 默认 `enable=false` = 纯透传零开销。实测：单路 `infer≈16 ms`（P0 探针 18.03 ms）、主链 `ai0=0.042 ms`（含画框）、**四路 120 s** `run=3760`（31.3/s）、`dropped=0`、`out=3760/3760`、fps 不掉；**三层故障隔离**（异常兜底 / 连续 50 帧失败熔断 / 单帧 >3 s 看门狗，钩子 `EVS_AI_FAULT`）；画框像素探针 17/17、RTSP 抓帧在上报坐标处见 20 行连亮块；上报 16 s 36 条报文（`mosquitto_sub -t 'evs/v1/media/report/detect'`）。**未做**：320 输入（通路就绪 / 缺 320 模型）、框上文字；**P4 已完成**（抽帧 deadline 累加修 B44、`run_t11_ai.sh` **115 项**落地），**M2-1 跟踪 / M2-2 OSD 动态框已入库 `b683b69`**。设计 / 四种集成形态 / 实测预算 / P0–P4 分期见 [docs/design/DESIGN_AI.md](docs/design/DESIGN_AI.md)，证据 TESTLOG §5.66–§5.69 |
| **主要缺口** | 无日志 / 指标体系、无单测 / CI、扇出拓扑不可达（T9）、池块数与队列深度未接线（T10a）、x86 依赖缺失（P0-1）；**上行上报 `report/*` 与 `evs_comm` 的转发/分发仍未接**（命令下行已通）；升级的掉电轮转恢复 / 配置外置 / 真实 `/opt` 安装未做 |
| **P0 现状** | 共 **16** 项：已修 **13** 项、核实非缺陷 1 项（P0-5）、部分修复 1 项（P0-10 残余：`FrameBuffer::capacity` 恒 `w*h*3`）、未修 1 项（P0-1：x86 缺 `install/x86_64`，配置阶段即失败）。明细见 [docs/STATUS.md](docs/STATUS.md) §4.1 |

## 2. 30 秒跑起来

```bash
# 0) 依赖不入库：FFmpeg 5.x / Rockchip MPP / ZLMediaKit / mosquitto 2.0.22 需自备到 install/rk3588/{include,lib}
#    （OpenSSL 3.5.4 与 FreeType 可选；查找策略见 cmake/README.md）
make                     # 首次自动 configure；产物在 out/bin、out/lib
make run-all             # ★ 三进程一起跑（media → comm → upgrade）；Ctrl+C 一次全停，日志 out/logs/*.log
make logs                # 另开终端跟三份日志（tail -f out/logs/*.log）
make run-media           # 只起媒体：4 路出帧；Ctrl+C → 有序停止 → FreeMem → 程序自身退出码 0
make run-comm            # 只起通信：无 broker 只报 Connection refused，不退出
make run-upgrade ARGS="--status"   # 升级进程一次性动作（常驻不带 ARGS）
make info                # 看当前编哪些进程（EVS_PROCESS）、构建参数与构建戳
make package ONLY=media  # 打包发版：版本 = 语义版本 + **编译戳**（编译时生成，纯打包不刷新 → 见下）
```

- **打包与版本号（2026-12-04 改）**：`make package` 出的版本 = `.version` 里的语义版本 + 构建戳（如 `1.00.00.20261204.210618`）。戳存在仓库根 `.build_stamp`，**只在真重编过时才刷新** —— 同一份二进制反复打包得到**同一个版本号**，设备侧判重命中（不重复下载、不切链）；要「只改配置也出新版本」就 `make package VERSION=1.00.01`。每进程自己的版本号在 `.versions`（`make package ONLY=media COMP_VERSIONS="media=1.00.01"`，**合并**写回，其余组件保留）。细节 `src/upgrade/README.md` §7.10 / §7.11。

- **只编一个进程**：`make media` / `make comm` / `make upgrade`；**改默认集**：`make proc PROC=comm`（写进 `out/CMakeCache.txt`，`PROC=all` 恢复）；等价 CMake 写法 `cmake -S . -B out -DEVS_PROCESS=media,comm,upgrade`（不指定 = 全编）。
- **`make run` 与 `make run-media` 是同一个程序**：两者都调 `evs::media::Run()`，`EdgeVisionService` 只是历史兼容的可执行名，日志只差 ZLM 前缀（`[EdgeVisionService]` / `[evs_media]`）；通信进程请用 `make run-comm`（`[comm]` 前缀）。**想三个一起跑用 `make run-all`** —— `make run` 只起 media 一个进程。★ 注意：`45466ae` 已把 `EdgeVisionService` 的 CMake target 注释掉，全新构建目录下 `make run` 不再产出该二进制（现有 `out/bin/EdgeVisionService` 为旧产物），等价用法请直接用 `make run-media`。
- **退出码 130 ≠ 崩溃**：`make run-*` 里 Ctrl+C 的 SIGINT 会同时打到 make，所以 **make 自身返回 130**，程序仍是 0（尾部有 `进程正常退出`）。要看程序的 rc 用 `bash scripts/run/out/start.sh` 或 `(cd out && ./bin/evs_media ../config/node.json)`。2026-11-14 起运行配方末尾加了 `exec`，**关程序后不会再出现 `make: *** [Makefile:…] Interrupt` 那一行**。
- **ZLM 日志太吵**：2026-11-15 起默认只留 **error**（启动时仍有 14 行 `Load codec: …`，那是库静态初始化打的，压不掉）；排查时 `EVS_ZLM_LOG_LEVEL=2 make run-media` 临时放开，级别表与实测见 [docs/ops/COMMANDS.md](docs/ops/COMMANDS.md) §2.6。
- **播放**：`ffplay rtsp://<板端IP>:8550/live/ch0`（每路 `ch0`~`ch3`）。
- **自检**：`bash scripts/tests/run_t6_comm.sh`（43 项）/ `bash scripts/tests/run_t7_upgrade.sh`（**264 项**）/ `bash scripts/tests/run_t8_deps.sh`（**20** 条库边界断言）/ `bash scripts/tests/run_t9_osd.sh`（**307** 项 OSD：解析 / 像素 / 接线 / PiP / 参数对象热更与回写 / `ai` 检测框）；**共 14 套**（T1/T2/T3/T5/T6/T7/T8/T9/T11/T12/T13/T14/T15/T16，`make test` 一条命令跑 **~1124** 项），都需先 `make`，逐套清单与断数见 [scripts/tests/README.md](scripts/tests/README.md)。
- 命令细节、实测输出与踩坑：**[docs/ops/COMMANDS.md](docs/ops/COMMANDS.md)** §1 构建 / §2 运行 / §3 内存 / §11 崩溃 / §12 自启 / §13 终端。
- **发 MQTT 命令改 OSD / 变倍 / 录像**（2026-12-03 起，2026-12-09 扩到 **13 条**）：先 `make run-broker`，再 `make run-media`；命令发到 `evs/v1/media/cmd`、回执在 `evs/v1/media/rpy`。**回执必须带 `seq >= 1` 才回**（`seq=0` / 不带 `seq` = 不需要关联回执，命令照常生效但静默）。报文样例、13 条命令编号表（含 `zoom.ratio` / `record.enable` / `osd.enable`）与校验规则见 [src/comm/protocol/README.md](src/comm/protocol/README.md) §3/§4。

## 3. README 索引（每个目录一篇，改哪块先看哪篇）

| 位置 | README | 里面有什么 |
| --- | --- | --- |
| `docs/` | [docs/README.md](docs/README.md) | **文档总索引**：按场景导航 + 目录分区判据（不知道读哪篇从这里进） |
| `src/` | [src/README.md](src/README.md) | 编译出什么、每层职责、帧怎么流动、改哪类需求去哪个目录 |
| `src/comm/` | [src/comm/README.md](src/comm/README.md) | 通信层：server/client 语义、回调三条硬约束、已知限制 |
| `src/common/preprocess/` | [README.md](src/common/preprocess/README.md) | 预处理框架：能力边界、怎么调、哪里还没实现 |
| `src/pipeline/module_osd/` | [README.md](src/pipeline/module_osd/README.md) | 叠加节点：配置形状、五类元素、像素基元、PiP 后端、`hot_*` 热更与关机回写 |
| `config/` | [config/README.md](config/README.md) | `node.json`（v1 多链路）/ `osd.json`（叠加元素，支持 `general` + 按通道，S6 起可热更回写）/ `push.json`（v0）/ `comm.json` / `upgrade.json` / `mosquitto.conf` 每个字段 |
| `cmake/` | [cmake/README.md](cmake/README.md) | `Find*.cmake` 查找策略、`TARGET_PLATFORM` 判定、交叉编译工具链 |
| `scripts/` | [scripts/README.md](scripts/README.md) | 脚本总览（约定：一律从仓库根执行） |
| `scripts/tests/` | [README.md](scripts/tests/README.md) | **十四套**回归脚本清单（T1 / T2 / T3 / T5 / T6 / T7 / T8 / T9 / T11 / T12 / T13 / T14 / T15 / T16，`make test` 一条命令跑 **~1124** 项断言；逐套断数只在 [docs/HANDOFF.md](docs/HANDOFF.md) §0 记一处） |
| `scripts/coredump/` | [README.md](scripts/coredump/README.md) | 崩溃现场采集与解析（core 命名、符号化、gcore） |
| `scripts/run/` | [README.md](scripts/run/README.md) | `out/` 与 `build/` 两个同名 `start.sh` + `run-all.sh`（三进程一键起停） |
| `scripts/deploy/` | [README.md](scripts/deploy/README.md) | broker + 三进程开机自启：`evs.target` + broker/media/comm/upgrade/rollback 六个 unit + `install.sh` |
| `docs/design/` | [README.md](docs/design/README.md) | 设计与规划（多链路 / 三进程拆分 / 升级 OTA / 通信协议 / OSD / **AI 检测（RKNN + YOLOv8n）** / ROADMAP） |
| `docs/history/` | [README.md](docs/history/README.md) | `TESTLOG.md`（测试证据）+ `WORKLOG.md`（实现细节流水）+ `BUG_CASES.md`（bug 原理复盘） |
| `docs/ops/` | [README.md](docs/ops/README.md) | `COMMANDS.md`（命令手册）+ `CRASH_DUMP.md`（崩溃链路） |
| `docs/interview/` | [README.md](docs/interview/README.md) | 面试问答（高频 / 核心 / 深入 + 内核边界 + C 落点） |
| `docs/delivery/` | [README.md](docs/delivery/README.md) | **交付文档集**（2026-12-07）：总览 + 三个技术专题（流水线节点优化 / 算法预处理与异步 / 升级进程优化）+ 外场调试手册 + 验收边界；面向甲方评审与现场运维 |
| 仓库根（AI 入口） | [AGENTS.md](AGENTS.md) · [.clinerules/00-handoff.md](.clinerules/00-handoff.md) · [.clinerules/01-terminal.md](.clinerules/01-terminal.md) · [.clinerules/02-intent.md](.clinerules/02-intent.md) | 自动加载的接手卡（指向 `docs/HANDOFF.md`）+ **终端纪律**（单 agent 单终端 · 命令自证结束 · 不留后台进程 · 存量清理）+ **指令意图**（说"更新"就只更新、说"推送"就直接推，不许先审计后执行） |

## 4. 四篇必读（按这个顺序）

| 顺序 | 文档 | 什么时候读 |
| --- | --- | --- |
| 1 | [docs/HANDOFF.md](docs/HANDOFF.md) | **接手第一天**：30 秒事实卡 + 红线 §2 + 任务→文件索引 §1.9 |
| 2 | [docs/STATUS.md](docs/STATUS.md) | **动手之前**：模块完成度、P0–P2 明细、优化建议 |
| 3 | [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | **改结构之前**：分层、数据流、内存池与线程模型、扩展方式 |
| 4 | [docs/history/TESTLOG.md](docs/history/TESTLOG.md) | **想声称"已修复"之前**：怎么验、验过什么（没有记录视为未验证） |

## 5. 红线摘要（全文见 [docs/HANDOFF.md](docs/HANDOFF.md) §2，违反即错误交付）

1. **C++14**：不用 `std::any` / `if constexpr` / 结构化绑定等 C++17+ 特性。
2. 不引入 `install/` 里没有的新第三方库；不顺手重命名既有目录（改名要作为独立任务，规则见 `docs/HANDOFF.md` §2.2 / §2.7）。
3. 内存池取块（`acquire` / `getBlock`）之后，**所有失败分支都必须 `release`**。
4. 不提交 `out/`、`build/`、`install/`、`3rdparty/`、`.vscode/`；不 `git push --force`、不 `git reset --hard`、不碰 `main`。
5. **`git push` 只在用户说"推送"时执行；说了就是授权，立刻 `commit` + `push`，不许再问、不许先补文档或跑全量**（2026-12-09 起，细则 `.clinerules/02-intent.md` §5）。仍然禁止：`git push --force`、推 `main`、改其他远程分支、有未提交改动时 `git reset --hard`。
6. 测试必须留痕（`docs/history/TESTLOG.md`）；修"有原理含量"的 bug 必须写 `docs/history/BUG_CASES.md`。

## 6. 手动拉流测试demo
1. **ffplay**：ffplay -rtsp_transport tcp -fflags nobuffer -flags low_delay -framedrop -x 1280 -y 720 rtsp://<板端IP>:8550/live/ch0
---

最后更新：2026-12-09（**倍率回 1.00× 后推流卡最后一帧**：`VpssNode` 透传分支补 `mount_src_as_output()` —— 只要 `enable_`，`out_slot_` 每帧都指向本帧，下游不再读到池化块上残留的上一轮 `FrameRef`；TESTLOG §5.91 / BUG_CASES §2.58 / INTERVIEW §4.69）。此前同日：媒体进程三类控制命令扩到 **13 条**并按 `node` 分流（OSD 开关 / 变倍 / 录像开关，`eb4e9d8`）；12-08 三连修（推流时间轴微秒→毫秒、`push.gop` 真接线、编码器输入缓冲 cache 一致性、残影 = 假 1080p + 相机重复帧 → 真 1080p MJPG 采集）。
适用分支：`rk3588` · 代码校准点 = `87b6064`（`fix(vpss)`，2026-12-09），前一个 `b683b69`（`feat(comm,osd,ai)`，2026-12-06），再前 `3cd5f4b`（`feat(upgrade)`，2026-12-04）· 远端是否一致实时 `git rev-list --left-right --count origin/rk3588...HEAD`（`0 0` = 已同步；不写死 sha）

