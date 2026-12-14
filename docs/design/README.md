# docs/design/ —— 设计与规划

> 这个目录回答「**以后怎么做、为什么这么选**」，**不描述现状**。
> 现状看 [../STATUS.md](../STATUS.md)，架构看 [../ARCHITECTURE.md](../ARCHITECTURE.md)，落地证据看 [../history/TESTLOG.md](../history/TESTLOG.md)。

## 1. 八篇文档

| 文档 | 状态 | 一句话 | 落地程度 |
| --- | --- | --- | --- |
| [ROADMAP.md](ROADMAP.md) | 规划 | H.264/H.265 参数化、RGA 预处理、OSD、录像、交叉编译、Docker、OTA 的目标与排期 | 功能级规划，绝大部分未开始 |
| [DESIGN_MULTI_PIPELINE.md](DESIGN_MULTI_PIPELINE.md) | **已部分落地** | 多链路配置（`node.json`）+ 进程级资源上提（媒体服务 / 内存池 / 配置中心） | 方案 A 已实现：`NodeConfigManager`(T2/T3)、`NodeFactory` + `PipelineBuilder`(T5)、真实入口(T6)、采集源配置化(T7)；`MediaServer` 上提(T4)、`global.pool.*` 接线(T10a) 未做 |
| [DESIGN_PROCESS_SPLIT.md](DESIGN_PROCESS_SPLIT.md) | 部分落地（2026-11-14/15/30/12-04） | 单进程 → 媒体 / 通信 / 升级 三进程 + 共享 `libcomm_api`（MQTT） | 媒体/通信进程、`comm_api`、升级进程（运行时 M0–M3）、**设备侧 broker（`config/mosquitto.conf` + `evs-broker.service` + `make run-broker`）**均已落地；命令路由、跨进程联调未做（设计稿见 DESIGN_IPC） |
| [DESIGN_UPGRADE.md](DESIGN_UPGRADE.md) | 运行时 M0–M3 已落地（2026-11-15 骨架 → 2026-12-04 补齐，已入库 `3cd5f4b`） | 应用级升级进程 `evs_upgrade`：目录 A/B + Ed25519 签名清单 + `boot_count` 自动回滚 + 单组件升级（硬链接组合 + `abi_stamp` 门禁）+ Docker 可行性评估 | `libupgrade_api.so` + `evs_upgrade` 可编可跑（T7 **264** 项全 PASS）；解包/校验/晋升/清理/多服务停起/ffprobe 帧率/单组件升级已落地，版本 = 语义版本 + 编译戳（`.versions` / `.build_stamp`），见 `src/upgrade/README.md` §6/§7；仍缺掉电轮转恢复 |
| [DESIGN_IPC.md](DESIGN_IPC.md) | **设计稿（2026-11-15，未落代码）** | 三进程通信分三条通道：控制面 MQTT / 同机高频 UDP 或共享内存 / 大块数据 fd 传递；含 MQTT topic 表、UDP 32 B 帧头、shm 环布局与读写算法 | 仅有 `comm_api`（UDP/MQTT）可复用；协议头、shm 环、eventfd、DMA-BUF 跨进程传递全部未实现（P1–P5） |
| [DESIGN_OSD.md](DESIGN_OSD.md) | **S0–S6 全部落地（2026-12-02）** | 声明式叠加节点 `module_osd`：五类元素（text/box/crosshair/track/pip）由 JSON 驱动，在 `push` 之前原地改 NV12 | S0 探针 + S1 骨架 + S2 像素基元 + S3 文字排版 + S4 元素接线（`draw_once()` → `draw_frame()`）+ S5 PiP 的 RGA 两段式（`imcrop` → 私有 `pip_buf`（stride 16 对齐）→ `improcess`，失败回退 CPU）+ **S6 参数对象（运行期热更 + 关机回写 `config/osd.json`）**；T9 **256 项** + 帧级像素采样 + 录像帧 PiP 区域 0 差异；`node.json` 已 `enable=true` 且配置外置到 `config/osd.json`（`general` + `channels["<id>"]` 整段替换，见 §5.3）；两条驱动下限（rect 宽 ≥ 68、中转缓冲 stride 16 对齐）见 §2.4；热更/回写口径见 §9 |
| [DESIGN_AI.md](DESIGN_AI.md) | **规划（未落地；P0 取证已完成，2026-12-05）** | AI 检测节点 `module_ai`：RKNN + YOLOv8n，NPU 零拷贝 + 链内异步抽帧；含四种集成形态比选（同步/链内异步/旁路/独立进程）与**本机实测耗时预算** | 设计与探针实测：RGA 1.73 ms、NMS 0.095–1.49 ms、**NPU `rknn_run` 18.03 ms（p99 26.81）**、`UINT8` 转换 0.332 ms、3 ctx 并发 145.8 fps；`rknn_api.h` v2.3.0 与 `librknnrt.so` 副本已落 `install/rk3588/{include/rknn,lib}`（`-Wall -Wextra` 0 warning 已验证）、`yolov8n.rknn` 5.68 MB 在 `/tmp/rknn_p0/`。**`src/pipeline/module_ai/` 与 `BUILD_AI_RKNN` 仍未创建**，P0–P4 分期见该文 §7 |
| [DESIGN_ROCKIT_BACKEND.md](DESIGN_ROCKIT_BACKEND.md) | **规划（未落地）** | 第二个媒体方案：rockit 后端（VI / VPSS / VGS / RGN / VENC，编译期切换 `make rockit` → `out-rockit/bin/evs_media_rockit`），不改原 V4L2 / RGA / MPP 方案与通信指令 | 设计稿 + 三条决策已确认（2026-12-14）；`src/platform/rockit/`、`EVS_MEDIA_BACKEND`、`run_t17_rockit.sh` 均未创建，S0 探针未跑 |

**读之前先看状态列**：把「设计提案」当成「已实现」是最常见的误读。八篇里 `DESIGN_MULTI_PIPELINE`、`DESIGN_UPGRADE`（骨架部分）、`DESIGN_OSD`（S0–S6）有真实代码对应；`DESIGN_IPC` 目前**一行代码都没有**，`DESIGN_AI` 只有设计 + 探针实测（`module_ai` 未创建）；`DESIGN_ROCKIT_BACKEND` 只有设计 + 决策确认（`src/platform/rockit/` 未创建）。

## 2. 设计文档的写作要求

一篇合格的设计文档必须同时给出这四样，缺一样就会在落地时被重新讨论一遍：

| 要素 | 要求 | 反例 |
| --- | --- | --- |
| **判据** | 用什么标准筛出「该上提 / 该拆分」的对象 | "感觉媒体服务应该独立" |
| **取舍** | 至少 2 个备选方案 + 为什么淘汰 | 只写了最终方案 |
| **形状** | 目录、文件名、类/接口签名（能直接照着写代码） | "加一个管理层" |
| **顺序** | 拆成可独立验收的步骤（T4/T5/…），每步有验收判据 | "一次性重构" |

`DESIGN_MULTI_PIPELINE.md` 是本文档目录的范例：§0 一页结论、§3 判据筛出 16 项、§6 方案 A/B/C/D 对比、§7 拆成 T10a/T10b 顺序落地。

## 3. 状态标记约定（写新设计时照抄）

文档开头必须有一行状态，取值只用这四个：

```text
> 状态：**规划（未落地）**         —— 只有想法与设计，代码没有对应实现
> 状态：**设计提案，尚未实现**     —— 同上的另一种写法，保持原文不改
> 状态：**已部分落地**            —— 指明哪几个任务号已实现、哪些没有
> 状态：**已落地（YYYY-MM-DD）**   —— 全部实现，链接到 TESTLOG 的验收记录
```

落地进度变化时**只改状态行与「落地程度」列**，正文的设计推理保留（它记录的是"当时为什么这么选"，不是"现在是什么样"）。

## 4. 与其他目录的关系

```text
design/（为什么这么设计）
   ↓ 落地成任务 T2/T3/T5/T6/T7/T10a…
src/（代码）+ config/（配置）+ scripts/tests/（验收脚本）
   ↓ 跑出结果
history/TESTLOG.md（证据）· history/BUG_CASES.md（踩到的坑）
   ↓ 现状收敛
../STATUS.md（完成度与剩余问题）· ../HANDOFF.md（红线与任务索引）
```
