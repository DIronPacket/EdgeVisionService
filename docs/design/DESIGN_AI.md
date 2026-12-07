# AI 检测节点设计（`module_ai`：RKNN + YOLOv8n，NPU 零拷贝 + 旁路抽帧）

> 状态：**规划（未落地）** —— 只有设计与本机实测预算；`src/pipeline/module_ai/` 尚未创建，`BUILD_AI_RKNN` 开关尚未存在。
> 最后更新：2026-12-05；适用分支：`rk3588`；代码校准点见 [HANDOFF](../HANDOFF.md) §1.2（本轮只读勘察，未改代码）。
> 相关文档：[HANDOFF](../HANDOFF.md) §1.7 / §2.4 / R2 · [DESIGN_OSD.md](DESIGN_OSD.md)（节点范式 + 叠加闸门）· [DESIGN_PROCESS_SPLIT.md](DESIGN_PROCESS_SPLIT.md)（进程边界）· [TESTLOG §5.63](../history/TESTLOG.md)（本轮探针实测原始输出）

## 0. 一页结论

**一句话**：AI 检测**不进主链的同步路径**。主链只多一次「指针提交」（预算 ≤0.5 ms），推理在独立线程按 `target_fps`（默认 8 帧/秒）抽帧跑（**实测 NPU 18.0 ms + 输入转换 0.33 ms**），结果延迟 1–3 帧——这是海康/大华类 NVR、边缘盒子的通用做法，不是本项目自创。

| # | 结论 | 依据 |
| --- | --- | --- |
| C1 | **不做同步串联推理** | 实测单次 **18.4 ms**（`rknn_run` 18.03 + `rknn_inputs_set(UINT8)` 0.332，P0 §5.65），已是 30 fps 帧间隔 33.33 ms 的 **55%**；串联成 19+18=37 ms **必掉帧**（§5.2 预算表） |
| C2 | 主链增量压到 **≤0.5 ms/帧** | 提交槽位 + 读上次结果 + 画框；RGA 与 NPU 全在 AI 线程（§5.4 核算） |
| C3 | 预处理走 **RGA fd 直通**，实测 1080p→640 只要 **1.73 ms**；**RGA 可直写 rknn 的 dma-buf**（P0 实测 `improcess` status=1） | 探针 `/tmp/rga_bench.cpp`（MPP DRM 缓冲）+ `/tmp/rknn_p0/rga_probe.cpp`（§5.65 ⑤） |
| C4 | 后处理 **int8 直读 + `class_filter`**，实测 0.095 ms；官方 9 路输出里的 `sum` 单通道可先做快速筛 | 相比 fp32 80 类全扫 1.489 ms，**收益 15.7×**（§5.3）；快速筛见 `postprocess.cc:246` |
| C5 | 模型 **YOLOv8n（COCO 预训练）先跑通**，链路验证优先于精度调优 | 用户 2026-12-05 决策；「人/车」类 COCO 自带，零训练成本（§1.3） |
| C6 | 默认 **全关**：`BUILD_AI_RKNN=OFF` + `ai.enable=false` | 不接节点时行为与现在逐字节一致；x86 构建、T5/T8/T9 不受影响（§4.4） |
| C7 | **「输出帧率不掉到 30 fps 以下」这个指标可以保** | 4 路并发实测：主链正常帧只用 **19 ms / 33.33 ms**，余量 **14 ms**；AI 硬化版只吃 **0.15 ms**（§5.6 预算表），NPU 侧 18 ms 走**独立线程 + 独立核**，与主链不共享资源。**真正的风险不是 AI，而是既有编码毛刺**（`rtsp0` 7.1 → 26.5 ms 单帧），所以配套 4 条硬规则 + 帧率守护（§5.6） |
| C8 | **不为"零拷贝输入"改模型** | 输入是 int8 `zp=-128`，RGA 出 uint8 差 128；RK3588 的 RGA3 **不支持** `imquantize`/`nn`（P0 实测 `status=0`）。改用 `rknn_inputs_set(UINT8)` 让 runtime 转 = **0.332 ms/次**，8 fps 下 0.26% 单核占用，不值得维护改图模型（§5.5） |

**本机实测（2026-12-05，探针代码在 `/tmp`，未入库）**

| 项 | 实测值 | 说明 |
| --- | --- | --- |
| RGA `NV12 1920x1080 → RGB888 640x640` | **avg 1.734 ms / min 1.564 ms** | MPP DRM fd → RGA → DRM fd，N=300 |
| RGA `NV12 1920x1080 → RGB888 320x320` | avg 1.712 ms / min 1.488 ms | 与 640 几乎持平 → **瓶颈是读 3.1 MB 源，不是写目标** |
| RGA `NV12 1280x720 → RGB888 640x640` | **avg 1.008 ms / min 0.895 ms** | 喂副码流能省 0.7 ms/次 |
| 后处理 NMS（8400×84，fp32，80 类全扫） | avg 1.489 ms | 最坏情况：探针把候选做成 8400 个全过阈值 |
| 后处理 NMS（int8 直读 + 只扫 1 类） | **avg 0.095 ms** | 推荐配置，收益 15.7× |
| `memcpy` 640×640×3（1.17 MB） | avg 0.146 ms | 零拷贝省掉的就是这个量级的 CPU 时间 |
| **NPU 推理（YOLOv8n @640 int8，实测）** | **avg 18.031 ms / min 15.151 / p50 17.058 / p99 26.810** | `rknn_run` 单独计时，N=100，`core_mask=CORE_0`（§5.65 ②） |
| 单帧总计（含输入转换） | **≈18.4 ms** | 18.031（NPU）+ **0.332**（`rknn_inputs_set(UINT8)`，`UINT8→int8` 转换+拷贝） |
| 多核切分（1/2/3 核跑同一帧） | 20.563 / 22.624 / **18.485** ms | 2 核反而最慢；**切分对单帧基本无收益** |
| 多实例并发（3 ctx 各绑一核） | 各 16.6 / 17.2 / 18.3 ms → **145.8 fps** | 450 帧 / 3.087 s；三核真并行、互不拖慢 |
| RGA 直写 rknn 输入 dma-buf | `improcess` status=1，NPU 输出随输入变化 | **零拷贝通路成立**（§5.65 ⑤） |
| RGA 做 `-128` 偏移（`imquantize`/`nn`） | **不支持**（status=0 / offset 被忽略） | RK3588 只有 RGA3，`nn` 是 RGA2 功能（§5.65 ⑥） |

> 「本机实测」= 本机 `g++ -std=c++14 -O2` 编译后实际运行取的平均值，命令与原始输出见 TESTLOG §5.63。

## 1. 目标与非目标

### 1.1 目标（每条都可验收）

| # | 目标 | 验收口径 |
| --- | --- | --- |
| G1 | 4 路 1080p 链路上跑检测，**输出帧率不降** | 与基线（23.9–30.4 fps）比，fps 下降 ≤5%；主链单帧增量 ≤0.5 ms |
| G2 | 检测结果可被下游消费：画面有框 + MQTT 有 JSON | 录像里能看到框；`mosquitto_sub -t 'evs/v1/media/report/detect'` 收到带 `boxes[]` 的报文 |
| G3 | **零泄漏**：池块与 NPU 内存都不涨 | 30 min 压测 RSS 增长 ≤5%；`FreeMem: 释放 N 块` 与启用前一致 |
| G4 | 失败必降级，**绝不掐断视频** | 删掉模型 / `rknn_init` 失败 / fd 为负 → 节点纯透传 + 一条 error 日志，视频照旧出帧 |
| G5 | 版本与依赖可控 | 启动 `rknn_query(RKNN_QUERY_SDK_VERSION)` 自检；`T8` 断言 `evs_comm`/`evs_upgrade` 递归依赖不含 `librknnrt` |
| G6 | 不引入新第三方库、不改系统 | 只用板端已有的 `librknnrt.so` 2.3.0 + `librga` 1.9.1 + `librockchip_mpp`；`install/` 不加 OpenCV/NCNN |

### 1.2 非目标（明确不做，避免范围失控）

1. **不做完整跟踪**（ByteTrack 的卡尔曼 + 低分框二次关联）——留到 M2；首期「逐帧检测 + 天然抽帧」已能满足"有没有人"。
   （**M2-1 已补**：只做了补帧需要的部分 = IOU 贪心关联 + 匀速外推，见 §6.5 / `ai_track.cpp`；
   没有卡尔曼、没有低分框二阶段，理由见 `module_ai/README.md` §6.5 ③。）
2. **不做独立 AI 进程**——`evs_ai` 拆进程属于 [DESIGN_PROCESS_SPLIT](DESIGN_PROCESS_SPLIT.md) 的后续，首期在媒体进程内。
3. **不做模型训练平台**——训练/转换都在 PC 上手工完成，仓库只放 `.rknn` 产物路径约定。
4. **不做多模型并发**——一个进程一个模型一种任务；多任务用多条 `ai` 节点（各自 `model`）。
5. **不改 OSD 的参数模型**——首期检测框由 `AiNode` 自己画（§6.1），动态元素留给 M2。
   （**M2-2 已做**：`OsdParams` 加了 `ai` 元素类型（`OsdElementType::AI`），
   改的只是"多一个元素类型"，参数模型的三层结构 / 校验 / 回写三条链**没有变**；
   绘制侧新增 `osd_ai_draw.{h,cpp}` 纯函数，见 §7 M2-2 行与 `module_osd/README.md` §12。）
6. **不做 x86 推理**——`BUILD_AI_RKNN` 只在 `TARGET_PLATFORM=rk3588` 下可为 ON。
7. **不引入 OpenCV**——官方 demo 的 `postprocess.cc` 用了 `cv::Mat`，**只借推理与解码思路，不拷代码**（§2.3）。

### 1.3 为什么首期用 COCO 预训练 YOLOv8n（用户 2026-12-05 决策）

| 理由 | 说明 |
| --- | --- |
| 零训练成本 | COCO 80 类已含 `person`(0)/`car`(2)/`truck`(7)/`bus`(5) 等常用类，拿官方的 `yolov8n.rknn` 就能跑 |
| 先验链路、再谈精度 | 链路问题（fd 共享、抽帧、槽位、上报）与模型无关；链路不通时调模型是白费 |
| 换模型成本低 | 模型路径在 `config/ai.json`，换成自定义类只改配置 + 重训，不动代码 |
| 自定义类（安全帽等）不阻塞 | 数据采集成并行任务：链路用 COCO 跑通的同时准备数据集（≥300–500 张/类） |

**自定义类的门槛说清楚**：COCO 没有"安全帽"，必须自己标注 + 微调 + 转换；转换必须在 **x86 PC** 上（`rknn-toolkit2` 是 Python 包，板端不能转），且版本锁 **v2.3.0**（与 `librknnrt` 2.3.0 对齐，见 §8）。

## 2. 现状事实（方案前提，逐条实测）

### 2.1 板端能力

| 事实 | 实测值 | 对方案的影响 |
| --- | --- | --- |
| SoC / 内核 | RK3588S（Orange Pi 5 Pro）、`6.1.99-rockchip-rk3588`、aarch64、8 核 | NPU 6 TOPS（3 核 × 2），与 RK3588 同款 NPU |
| NPU 驱动 | `RKNPU fdab0000.npu: Adding to iommu group 0` / `rknpu iommu is enabled, using iommu mode` | 可用；`dmesg` 里 `can't request region for resource` 是常见无害信息，P0 用真实 ioctl 复核 |
| RKNN runtime | `/usr/lib/librknnrt.so`（7,259,064 B）→ `librknnrt version: 2.3.0 (c949ad889d@2024-11-07T11:35:33)`，`rknn_query` 返回 `drv_version=0.9.8`；另有 `/usr/lib/librknn_api.so` | **不用重装 runtime**；转换端与 model_zoo 必须锁 v2.3.0 |
| RKNN 头文件 | 板端原本**缺失**；P0 已从 `rknn-toolkit2@v2.3.0` 取回并**落到 `install/rk3588/include/rknn/rknn_api.h`**（35,551 B / 803 行），同目录 `install/rk3588/lib/librknnrt.so`（7,259,064 B）也已补齐 | ⚠️ **必须用 tag v2.3.0**：master 版 `rknn_init_extend` 已加 `user_key`/`rknn_decrypt_key_mem`，结构体不兼容（`rknn_input`/`rknn_output` 两版一致）。已用 `-I install/rk3588/include/rknn -L install/rk3588/lib -lrknnrt` + `-Wall -Wextra` 编过探针：**0 warning，运行全通** |
| RGA | `rga_api version 1.9.1_[4]`，`imcheckHeader = Run successfully` | 复用；2026-12-07 起统一走 `src/platform/rga/`（`plat::RgaInterface`，OSD 与 AI 共用） |
| RGA 真实链路实测 | NV12 1080p(DRM) → RGB888 640×640 = **1.73 ms**；720p = **1.01 ms** | 预处理不是瓶颈（§5.2） |
| MPP | `FrameMemIsMpp=1`，DRM 组分配成功，`FrameMemFd` 返回有效 fd（探针拿到 8/9/10） | 池块天然可给 RGA/NPU 零拷贝；探针里 `mpp_platform: client 12 driver is not ready!` 不影响分配 |
| OpenCV / NCNN | **均未安装**，`install/rk3588` 里也没有 | 传统 CV 路线不可用（违反「不引入 `install/` 没有的库」）；也说明**不能照抄官方 demo** |

### 2.2 仓库侧接入点（都是现成的，不新造轮子）

| 接入点 | 位置 | 说明 |
| --- | --- | --- |
| 节点基类 | `src/pipeline/pipeline_node.h` | 四个纯虚 `create/start/stop/set_data` + `m_queue` + `push_input_pipe` |
| 节点范本 | `src/pipeline/module_vpss/module_vpss.cpp:249-318`、`module_osd/module_osd.cpp` | `getBlock(100)` → 槽位 → 处理 → push + release；失败分支必 release |
| 注册表 | `src/pipeline/node_factory.cpp::RegisterBuiltins()` | `register_type("ai", creator)` 一行 |
| 装配 | `pipeline_builder.cpp::build_one`（`create → node->create → set_data → link_to`）+ `check_order` 的 R1–R5 | 拓扑规则在 builder，不在节点里 |
| 槽位 | `MemMeta`（`common/MemManager/MemMeta.h`） | `set_ptr<T>(name, ptr)` / `data<T>(name)`；`clear()` 无条件 `delete` |
| fd 直通范式 | `src/platform/rga/rockchip_rga.cpp`（2026-12-07 前是 `module_osd/osd_rga.cpp`） | 契约在 `platform/include/rga_interface.h`（无 im2d 类型）；头库版本一致性自检 |
| 帧内存 | `src/common/frame_mem.h` | `FrameMemAlloc/FrameMemFd/FrameMemFree`，MPP DRM 组 |
| 配置 include | `node_config_manager.cpp::ExpandInclude` | `{"include":"ai.json"}` 与 `osd.json` 同款 |
| 上报通道 | `src/main/media/media_command_bridge.{h,cpp}` + `src/comm/protocol/media.json` | `report` 方向 + `media_protocol_gen.h` 主题常量 |
| 目录预留 | `src/algorithm/`（空目录，`add_subdirectory` 在 CMake 里被注释） | 官方预留的算法落点，但**节点**按 §2.7 命名仍放 `src/pipeline/module_*` |

### 2.3 三条硬约束对方案的影响

| 约束 | 影响 | 应对 |
| --- | --- | --- |
| C++14（HANDOFF §2.3） | 不能用 `std::any` / `if constexpr` / 结构化绑定 | 后处理用普通结构体 + `std::vector`；模板只在必要处用 |
| 不引入 `install/` 没有的库（§2.8） | **OpenCV / NCNN 都不可用**；官方 demo 的 `postprocess.cc`（含 `cv::Mat`/`cv::resize`）不能直接拷 | 自己写解码 + NMS（纯 C++，~200 行）；预处理用 RGA |
| 改代码必须编译 + 留痕（§2.1 第 6 条） | 不能"写完就交" | P0 探针 → P1 透传 → P2 推理，每步独立验收（§7） |

## 3. 主流业务怎么处理「AI 耗时」（本章回答"能不能更快、别人怎么做"）

### 3.1 先看耗时到底花在哪

单次检测（YOLOv8n @640）的完整预算，前三项是本机实测、第四项待 P0：

| 环节 | 时间 | 谁在跑 | 能否优化 |
| --- | --- | --- | --- |
| ① 取帧 → RGA 预处理（NV12 1080p → RGB888 640×640） | **1.73 ms** | RGA 硬件（异步） | 喂 720p 副码流 → **1.01 ms**；喂 320 → 与 640 持平（1.71），**省不了** |
| ② NPU 推理（v8n @640 int8） | **≈18–25 ms**（基准值，P0 实测） | NPU | 320 输入 ≈8–12 ms；开 3 核并行可再提吞吐（不降单帧延迟） |
| ③ 后处理（DFL 已解码时只算 NMS） | **0.095–1.49 ms** | CPU | `class_filter` + int8 直读 → 0.095 ms |
| ④ 画框 + 挂槽位 + 上报入队 | ~0.1–0.2 ms | CPU | 无需优化 |
| **合计** | **≈20–27 ms** | | |

**结论：92% 的时间在 ②。** 想"提速"，能动的只有三件事：**缩小模型/输入**、**用副码流省预处理**、**少算（只算关心的类）**。而这三件都有精度或覆盖面代价——所以真正的主流解法不是"把 25 ms 压到 5 ms"，而是**让这 25 ms 不占主链的预算**。

### 3.2 四种集成形态（判据：主链增量、检测延迟、崩溃影响、改造量）

| 形态 | 主链单帧增量 | 检测结果延迟 | 崩溃影响 | 改造量 | 本项目可行性 |
| --- | --- | --- | --- | --- | --- |
| **A. 同步串联**（`run()` 里直接 `rknn_run`） | **+20~27 ms** | 0 帧 | AI 崩 = 链路断 | 最小 | ❌ 直接否决：30 fps 只剩 6~13 fps |
| **B. 链内异步**（`AiNode` 提交指针 + 立即 push，推理在 `AiEngine` 线程） | **≤0.5 ms** | **1~3 帧**（8 fps 抽帧时 ~125 ms 内） | AI 崩 = 无框，视频正常 | 小（不需要改 builder） | ✅ **P1–P2 就做这个** |
| **C. 旁路订阅**（主链不知道 AI 存在，AI 从"最新帧"槽取帧） | **0**（连提交都不在主链上） | 1~3 帧 | 同上 | 中：builder 目前**不支持扇出**（STATUS §4.2 第 24 条） | ⏳ **P4 目标态**，要先让 builder 支持 `next: []` 或加 `FrameTap` |
| **D. 独立进程**（`evs_ai`，共享内存/fd 传帧） | ~0 | 1~3 帧 | AI 崩完全不影响媒体 | 大（IPC + 部署 + 升级两个进程） | ❌ 现在不做（§3.5） |

**判据来源**：本项目现有拓扑是严格单链（`vi → vpss → osd → push → record → print`），`check_order` 的 R1–R5 只认线性顺序，**扇出在 builder 层就是不可达的**（STATUS §4.2 第 24 条）。所以"旁路"必须先改 builder，这是 B 比 C 先做的唯一原因。

### 3.3 行业通用手法 × 本项目怎么落

| 主流手法 | 行业做法（NVR / 边缘盒子 / 算法盒子） | 本项目怎么落 | 本机数据 |
| --- | --- | --- | --- |
| **1. 双码流** | 主码流给录像/推流，**子码流（D1/720p）给 AI** | 现在只有一路 1080p → M1 用 1080p（1.73 ms 可接受）；P4 若加子码流，预处理降到 1.01 ms 且带宽减半 | 1.73 → 1.01 ms |
| **2. 抽帧** | AI 不等比跑全帧率：1/2~1/5（6~15 fps） | `target_fps`（默认 8）；抽掉的帧**只画上一次结果**，视觉上仍有框 | 4 路 × 8 fps = 32 次/秒，单核 40 fps 够用 |
| **3. 深度 1 覆盖式队列** | AI 队列满就丢最旧帧，**永不堆积** | 每路一个深度 1 的"最新帧槽"，新的覆盖旧的 | 直接消除"延迟越跑越大" |
| **4. 跟踪补帧** | 检测 8 fps + 跟踪 30 fps，输出每帧都有框 | ✅ **M2-1 已做（2026-12-06）**：IOU 贪心关联 + 匀速外推 + EMA 速度（`ai_track.cpp`，纯 CPU、零新库、可单测 21 项）；**没做**卡尔曼 / 低分框二阶段（不需要，见模块 README §6.5 ③） | 首期（M1）靠"画上一次结果"近似，框会粘 125 ms |
| **5. ROI / 缩放** | 只送感兴趣区域；输入 320/416 | `roi` 配置（P4）；`width/height` 可配（320 → 推理 8~12 ms） | 320 预处理不省（1.71），省的是 NPU |
| **6. NPU 多核** | 3 核分核跑多路，或 `RKNN_NPU_CORE_0_1_2` 合跑 | P2 先单核测吞吐；不够再 `rknn_set_core_mask` | 待 P0 |
| **7. 事件化上报** | 不逐帧上报，只在"变化/超阈值"时发 | `report.min_interval_ms` + `only_on_change` | 避免 MQTT 被 32 条/秒打满 |
| **8. 结果与帧解耦** | 检测结果带 `ts`，下游按最新结果渲染 | 结果存"该路最新结果" + 块槽位，OSD/画框取最新 | 允许 1~3 帧延迟 |

### 3.4 选型结论（为什么是 B → C，而不是 A）

1. **A 被数字直接否决**：单帧 20~27 ms 对 33 ms 帧间隔 = 吃掉 60~80% 的时间预算，任何一次抖动（NMS 候选变多、RGA 与 OSD 抢硬件）都会立刻掉帧；而 AI 的价值是"有没有人"，1~3 帧延迟（≤125 ms）在业务上完全无感。
2. **B 够用且零拓扑改造**：`AiNode::run()` 里只做「RGA 写 NPU 内存 + 提交句柄 + 读上次结果 + 画框」，主链增量 ≤0.5 ms，实测预算见 §5.4。
3. **C 是终态**：等 builder 支持扇出后，AI 可以挂在 `vpss` 输出的一个 tap 上，连"提交"都不占主链；同时天然适合"只对某几路开 AI"。
4. **D 留到 AI 变成独立产品线时**（多模型、GPU/NPU 混跑、需要独立升级/重启），届时复用 [DESIGN_IPC](DESIGN_IPC.md) 的 shm/fd 传递设计。

### 3.5 为什么现在不做独立进程

| 理由 | 说明 |
| --- | --- |
| 跨进程传帧成本 > 收益 | 池块 fd 跨进程传要配 `SCM_RIGHTS` + 引用计数跨进程，工作量 ≥ 整个 AiNode；而 AI 崩溃只影响"有没有框" |
| 部署/升级复杂度翻倍 | `evs_ai` 要加 systemd unit、加 A/B 槽位、加组件版本（`install.sh::component_abi_inputs`） |
| 与用户诉求不符 | 用户明确"加在媒体处理进程里" |

> 如果将来 AI 需要独立重启/独立升级，再按 DESIGN_PROCESS_SPLIT 的同一套方法拆——**不要把两件事绑在一个任务里**。

## 4. 总体设计

### 4.1 数据流（形态 B：链内异步）

```
 ViNode  ──"nv12"槽位──> VpssNode ──>┌────────── AiNode（每链 1 个，标准 PipelineNode）──────────┐
                                     │ run(): getBlock(100)                                      │
                                     │  ① 抽帧：距上次 < 1000/target_fps ms → 只画旧框 + push      │
                                     │  ② RGA：FrameBuffer.fd()(NV12 1920x1080)                  │
                                     │          → rknn_create_mem 的 fd(640x640 RGB888)           │
                                     │  ③ engine->Submit(输入内存句柄)  ← 深度 1，覆盖式，不持块   │
                                     │  ④ engine->LatestResult(ch) → 画框 → 挂槽位 "ai" → 入上报队 │
                                     │  ⑤ push_input_pipe(block); m_queue.release(block)          │
                                     └───────────────────────┬───────────────────────────────────┘
                                                             │ 只传句柄（block 已 release）
                                     ┌───────────────────────▼───────────────────────────────────┐
                                     │ AiEngine（进程级单例：1 个 rknn_context + 1 个线程）        │
                                     │  loop: 任一通道有新输入 → rknn_run → rknn_outputs_get      │
                                     │        → 解码 + NMS → 写回该通道"最新结果" → outputs_release│
                                     └───────────────────────┬───────────────────────────────────┘
                                                             │ 最新结果（带 block ts）
 OsdNode ──> PushNode ──> RecordNode ──> PrintNode  ← 帧像素由 AiNode 画好（M1）或 OSD 动态渲染（M2）
                                                             │
                                        媒体主循环 drain() → MQTT `evs/v1/media/report/detect`
```

**为什么这样切**（每条对应一个会踩的坑）：

| 设计 | 防的坑 |
| --- | --- |
| RGA 在 `AiNode` 线程内**先写进 NPU 内存**，再 `release` 池块 | 池块 release 后会被别的链路改写 → 跨线程持块 = 读到脏数据（本项目 P0-5 一族的问题） |
| 深度 1「覆盖式」提交 | FIFO 队列在推理慢时会越积越多 → 延迟无界增长、内存膨胀 |
| 单 `rknn_context` + 单推理线程 | `rknn_run` 非线程安全；4 路各建 context 会让 NPU 内存 ×4 |
| 结果挂 `MemMeta` 槽位 + 保存"每路最新结果" | 槽位随块走（下游可读）；最新结果供"抽掉的帧"继续画框 |
| 上报只在媒体主循环 `drain()` 里 publish | `src/comm/README.md` §5 三条硬约束（回调只入队、业务在主循环） |

> **图中的 ② 在 `run()` 里，是 P2 的「简单版」**（主链线程做 RGA，平均 +0.46 ms/帧、毛刺 1.73 ms）。P4 硬化时按 §5.4 把 RGA 也搬进推理线程，主链只剩"交块引用 + 画框"（≈0.1–0.2 ms）。**先简单后最优**，因为简单版更容易验证块归还。

### 4.2 线程与所有权（谁负责释放什么）

| 对象 | 分配者 | 释放者 | 说明 |
| --- | --- | --- | --- |
| 池块 `MemBlock` | `MemPool` | `AiNode::run()` 的 `m_queue.release(block)` | **所有分支都必须走**，含"无源帧/抽帧/提交失败" |
| NPU 输入内存 `rknn_tensor_mem` | `AiEngine::Init` 一次 | `AiEngine::Deinit` | `fd` 交给 RGA 写；不每帧分配 |
| NPU 输出 `rknn_output` | `rknn_outputs_get` | `rknn_outputs_release`**紧随其后** | 漏一次 = NPU 内部内存逐帧泄漏（等价"取块不归还"） |
| `AiResult` | `new` 后 `set_ptr("ai")` | `MemMeta::clear()` / 同名覆盖 | 不能挂栈对象；同一裸指针不能挂两个槽位名 |

### 4.3 组件与文件（形状，可直接照写）

```
src/pipeline/module_ai/
├── module_ai.h / module_ai.cpp      # AiNode: PipelineNode 四纯虚 + run()（抽帧/提交/画框/上报）
├── ai_engine.h / ai_engine.cpp      # AiEngine: rknn_context 生命周期 + 推理线程 + 结果槽
├── ai_types.h                       # AiResult / DetBox / AiConfig（纯数据，无 rknn 类型）
├── ai_postprocess.h / .cpp          # 解码（DFL 可选）+ 阈值 + NMS（纯 C++14，可单测）
└── README.md                        # 模块文档（L-B 义务，P1 时落地；★ 2026-12-07 起 `ai_preprocess.*` 已删除，
                                     #   NV12→RGB888 移到 `src/platform/rga/`（`plat::RgaInterface::blit`））
```

| 文件 | 关键点 |
| --- | --- |
| `ai_engine.h` | **不出现任何 `rknn_*` 类型**（pimpl，同 `platform/rga/rockchip_rga.cpp` 的手法）；只暴露 `Init/RunOnce/Deinit/SdkVersion` |
| `ai_engine.cpp` | 全工程**唯一** `#include <rknn_api.h>` 的 TU |
| `ai_types.h` | C++14，POD + `std::vector`；`AiResult{ ts, infer_ms, dropped, std::vector<DetBox> }` |
| `ai_postprocess.cpp` | 不依赖 RKNN/RGA，可编成独立单测（`/tmp` 探针已验证算法本身性能） |
| ~~`ai_preprocess.cpp`~~ | **2026-12-07 已删除**：预处理改由 platform 层 `rga_api` 承担（`plat::RgaInterface::blit`，无后端时 `ready()==false` → 引擎逐帧失败并计入 `rga_fail`，与历史"未启用 RGA 构建"行为一致） |

### 4.4 接入点（四处，一行一处）

| 位置 | 改动 | 不改会怎样 |
| --- | --- | --- |
| `src/pipeline/node_factory.cpp::RegisterBuiltins()` | `register_type("ai", [](const std::string &n){ return std::shared_ptr<PipelineNode>(new AiNode(n)); })` | `create("ai")` 认不出 → builder 报未知 type |
| `src/pipeline/CMakeLists.txt` | 源文件进 `target_sources`；`if(TARGET_PLATFORM STREQUAL "rk3588" AND BUILD_AI_RKNN)` → `find_package(RKNN REQUIRED)` + **PRIVATE** 链接 + `target_compile_definitions(... EVS_ENABLE_RKNN=1)` | 头文件找不到；或 rknn 依赖从 `pipeline_api` 泄漏到 `evs_comm` |
| 顶层 `CMakeLists.txt` | `option(BUILD_AI_RKNN "AI detect node with RKNN (rk3588 only)" OFF)` | 默认构建行为改变（违反"默认零影响"） |
| `config/node.json` | ch0 的 `vpss` 与 `osd` 之间插 `{"type":"ai","name":"ai","config":{"include":"ai.json"}}` | 节点不装载 |

> `cmake/FindRKNN.cmake` 新建（§2.5 第 5 条：依赖查找只放这里），`FPHSA` 名字必须是 `RKNN`，并检查 `RKNN_INCLUDE_DIR` 里 `rknn_api.h` 是否存在。

## 5. 耗时预算与优化（本机实测，可复现）

### 5.1 实测方法（仓库外探针，未入库）

| 探针 | 测什么 | 关键做法 | 编译 / 运行 |
| --- | --- | --- | --- |
| `/tmp/rga_bench.cpp` | RGA 预处理 | 用 `pool::FrameMemAlloc` 拿 **MPP DRM 缓冲**（`FrameMemIsMpp=1`），`wrapbuffer_fd` 两端，`improcess(...,IM_SYNC)` 同步模式，先 20 次预热再 300 次取均值 | `g++ -std=c++14 -O2 -I src/common -I install/rk3588/include -o /tmp/rga_bench /tmp/rga_bench.cpp -L out/lib -lframe_pool_api -L install/rk3588/lib -lrga`，`LD_LIBRARY_PATH=out/lib:install/rk3588/lib /tmp/rga_bench` |
| `/tmp/nms_bench.cpp` | 后处理（基线） | 8400×84 fp32，conf 0.35，IoU 0.45，max_det 20，200 次取均值 | `g++ -std=c++14 -O2 -o /tmp/nms_bench /tmp/nms_bench.cpp && /tmp/nms_bench` |
| `/tmp/nms_bench2.cpp` | 后处理（优化项） | 同一数据集上对比 4 种配置 | 同上 |
| **`/tmp/rknn_p0/rknn_probe.cpp`**（P0） | RKNN 推理 / 模型 IO / 量化 / core_mask / 分段计时 | 读 `.rknn` → `rknn_init` → `QUERY_SDK_VERSION` / `IN_OUT_NUM` / `INPUT_ATTR` / `OUTPUT_ATTR` / `NATIVE_INPUT_ATTR` → `rknn_create_mem` + `rknn_set_io_mem` → warmup 10 + N 次；第 3 参可指定 `core_mask` | `g++ -std=c++14 -O2 -I/tmp/rknn_p0 -o /tmp/rknn_p0/rknn_probe /tmp/rknn_p0/rknn_probe.cpp -lrknnrt`；`/tmp/rknn_p0/rknn_probe /tmp/rknn_p0/yolov8n_rk3588.rknn 100 [mask]` |
| **`/tmp/rknn_p0/rga_probe.cpp`**（P0） | RGA 直写 rknn dma-buf + `imquantize`/`nn` 边界 + cache sync | 两个 `rknn_create_mem` 分别当源/目标，`wrapbuffer_fd` → `improcess` → `rknn_set_io_mem` + `rknn_run`；每次跨设备访问都调 `rknn_mem_sync` | `g++ -std=c++14 -O2 -I install/rk3588/include -I/tmp/rknn_p0 -o /tmp/rknn_p0/rga_probe /tmp/rknn_p0/rga_probe.cpp -lrknnrt -L install/rk3588/lib -lrga`；`LD_LIBRARY_PATH=install/rk3588/lib …` |
| `/tmp/rknn_p0/onnx_io.py`（P0） | 不装 `onnx` 库读 onnx 的输入/输出 shape 与 op 直方图 | 自写极简 protobuf 解析（`ModelProto.graph → input/output → shape.dim`） | `python3 /tmp/rknn_p0/onnx_io.py /tmp/rknn_p0/yolov8n.onnx` |

**原始输出摘要**（全文见 TESTLOG §5.63）：

```
[rga_bench] NV12 1920x1080 -> RGB888 640x640 : avg= 1.734 ms  min= 1.564 ms (N=300)
[rga_bench] NV12 1920x1080 -> RGB888 320x320 : avg= 1.712 ms  min= 1.488 ms (N=300)
[rga_bench] NV12 1280x720  -> RGB888 640x640 : avg= 1.008 ms  min= 0.895 ms (N=300)
[nms_bench] avg=1.776 ms  min=1.706 ms  keep_avg=20.0
[nms_bench] [memcpy] 640x640x3 (1.17 MB) avg=0.146 ms
[nms_bench2] [1] fp32  80类全扫      avg= 1.489 ms  cand=8400
[nms_bench2] [2] fp32  只扫1类       avg= 0.139 ms  cand=1783
[nms_bench2] [3] int8 直读 80类全扫  avg= 1.106 ms  cand=8400
[nms_bench2] [4] int8 直读 + 只扫1类 avg= 0.095 ms  cand=1822   ← 推荐配置
```

**诚实标注**：探针用正态分布随机分数造数据，`conf=0.35` 时有 8400 个候选全过阈值 → 表中的 NMS 时间是**最坏情况上界**；真实画面候选通常几十到几百，NMS 会更便宜。`nms_bench` 的 1.776 ms 与 `nms_bench2` 的 1.489 ms 差异来自数据分布参数不同（前者每帧都保留满 20 个框，NMS 内层循环更久），**同口径比较只看 `nms_bench2` 的四行**。**NPU 推理本身已在 P0 补测**（`rknn_run` **18.03 ms**，见 §0 实测表与 TESTLOG §5.65 ②）；同时 P0 发现模型的真实输出是 **9 路**而不是 `[1,84,8400]`——后处理要按「`sum` 单通道快速筛 → 只对候选算 DFL → NMS」写，见 §6.1。

### 5.2 优化项收益排序（用实测数说话）

| # | 优化项 | 收益 | 代价 | 是否采用 |
| --- | --- | --- | --- | --- |
| 1 | **`class_filter`（只算关心的类）** | NMS **1.489 → 0.139 ms（10.7×）** | 只出指定类 | ✅ 默认 `[0]`（person），可配空=全部 |
| 2 | **int8 直读（`want_float=0`）** | 与 1 叠加后 **0.095 ms（15.7×）** | 自己做反量化（乘 scale 加 zp） | ✅ 采用 |
| 3 | **抽帧 `target_fps=8`** | NPU 占用 **1/3.75**（30fps 全跑 → 8fps） | 结果延迟 1~3 帧 | ✅ 采用（业务无感） |
| 4 | **喂 720p 副码流** | RGA **1.73 → 1.01 ms（-42%）** | 需要子码流（现在没有） | ⏳ P4 |
| 5 | **输入 320×320** | NPU ≈ **18–25 → 8–12 ms**（基准推算，P0 实测） | 小目标召回掉点（mAP 约 -5） | ⏳ 可配，默认 640 |
| 6 | **NPU 三核 `CORE_0_1_2`** | 吞吐 ↑（3 路并行），**单帧延迟不降** | 多核抢占、功耗↑ | ⏳ 只在 4 路都开且 fps 不够时 |
| 7 | **letterbox 用 RGA 而非 CPU** | 省掉每帧 1.17 MB memcpy（**0.146 ms**）+ CPU 双线性 | RGA 不能填边（需一次 `memset` 边条） | ✅ 采用（拉伸版先上，letterbox P2 补） |
| 8 | ROI 裁剪 | 源数据量 ↓ | 只覆盖部分画面 | ⏳ P4 |
| 9 | 更小模型（v8n vs v8s） | v8n 已是候选里最小的实用检测模型 | 精度 mAP 44.9 → 37.3 | ✅ 默认 v8n |

### 5.3 单次推理预算（推荐配置）

| 环节 | 时间 | 备注 |
| --- | --- | --- |
| RGA 预处理（1080p→640） | 1.73 ms | 若 720p 源：1.01 ms |
| NPU 推理（v8n @640 int8，**待实测**） | 18–25 ms | 320 输入：8–12 ms |
| 后处理（int8 + 只算 person） | 0.095 ms | 全类最坏 1.49 ms |
| 画框（≤20 个框，thickness 2） | ~0.1–0.2 ms | 只写 Y 平面边框 |
| **单次合计** | **≈20–27 ms** | 8 fps 时每秒占用 0.16–0.22 s → 单核 16–22% |

### 5.4 主链增量核算（形态 B 的核心承诺）

主链线程（`AiNode::run()`）每帧只做：抽帧判断（`steady_clock::now()` 两次比较，~1 μs）+ 每 `1/target_fps` 秒一次 RGA 提交（RGA 是硬件异步，但 `IM_SYNC` 会等 → **把 RGA 也放到 AI 线程/或异步 fence**）+ 读上次结果画框。

| 项 | 每帧成本 | 说明 |
| --- | --- | --- |
| 抽帧判断 | <1 μs | 纯时间戳比较 |
| 提交（若把 RGA 放主链线程） | 1.73 ms × (8/30) = **0.46 ms/帧平均** | ⚠️ 平均可接受但**单帧毛刺 1.73 ms** |
| 提交（RGA 也在 AI 线程，只投递 block 引用 + 加一次引用计数） | **~2 μs** | 需要池块支持跨线程安全持有一小段时间 |
| 读结果 + 画框 | 0.1–0.2 ms | CPU 写 Y 平面 |
| **合计（推荐：RGA 在 AI 线程）** | **≈0.1–0.2 ms** | 远低于 ≤0.5 ms 目标 |

**结论**：把 RGA 也放到 AI 线程后，主链只剩"交给 AI 线程一个块引用 + 画框"。这一步的关键是**块引用的线程安全持有**——本项目池子的引用计数是完整的（P0-5 已核实为假阳性），`getBlock` 后不 `release`、由 AI 线程 `release` 是合法用法；但必须**限制持有时间**（RGA 完成后立刻 release），否则会拖死整个池子。

> **30 fps 指标下，简单版不能当交付形态**（2026-12-05 补）：打通链路阶段可以先用"主链线程做 RGA"的简单版省事（0.46 ms 平均），但 §5.6 实测到主链本就有 **40.5 ms 的毛刺帧**，再叠 1.73 ms 会把"偶尔掉一拍"放大成"经常掉一拍"。**P2 验收（30 fps）之前必须切到硬化版**——分两步的理由是复杂度与可验证性，不是性能。

### 5.5 明确不做的优化（以及原因）

| 不做的 | 原因 |
| --- | --- |
| 换 NCNN/OpenCV 的 CPU 推理 | 4 路并发吃 2~3 核，而本项目 4 路软解已占 2.4~3.6 核；且违反依赖红线 |
| 模型剪枝/蒸馏 | 收益 < 换 320 输入，工程量却大一个量级 |
| 把 NMS 写成 NEON 汇编 | 已经 0.095 ms，占比 <0.5%，优化它没有意义 |
| 用 CPU 做 resize/色转（替代 RGA） | 1080p NV12→RGB 双线性在 A76 上约 8–15 ms，比 RGA 慢一个数量级 |
| 多线程并行 NMS | 单帧 NMS 已 <0.1 ms，线程开销比计算还大 |
| **为「零拷贝输入」改模型**（onnx 前插 `Sub(128)` 让输入变 uint8） | 省下的是 `rknn_inputs_set(UINT8)` 那 **0.332 ms**（单帧 18.4 ms 的 1.8%，8 fps 下 0.26% 单核），代价是**多维护一份改过图的模型 + 重新校准**。P0 实测（§5.65 ⑥）后判定：不值得 |
| 让 RGA 顺手做 `-128` 偏移（`imquantize` / `rga_buffer_t.nn`） | **硬件不支持**：RK3588 只有 RGA3，`imquantize()` 走 RGA2 的 blit 路径直接 `status=0`；`improcess()+nn` 返回成功但**静默忽略 offset**（输出仍是纯 CSC 结果）。API 在头文件里 ≠ 芯片能干（§5.65 ⑥） |
| 用 3 核切分加速**单帧**推理 | 实测 3 核 18.485 ms vs 单核 20.563 ms（**仅 10%**），2 核反而 22.624 ms 更慢。要吞吐应该**多 ctx 绑不同核**（实测 145.8 fps），不要切分单帧 |

### 5.6 30 fps 硬指标核算（4 路并发实测，2026-12-05 22:41）

**用户指标**：AI 接进链路后，**输出帧率不得跌破 30 fps**。本节只回答这一件事，数字全部来自一次真实运行，不是推算。

**实测基线**（`out/bin/evs_media config/node.json`，20 s，4 路并发；ch0 = `/dev/video0` 1080p@30 + OSD 三元素含 PiP，ch1~3 = 1024×576@23.976 mp4；原始输出见 TESTLOG §5.64）：

| 报表 | vi0 | osd0 | rtsp0 | rec0 | **节点合计** | 首尾跨度 | 实测 fps |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `frame#30` | 8.136 | 3.409 | 7.076 | 0.000 | **18.621** | 44.036 | 29.74 |
| `frame#60` | 8.159 | 3.337 | 7.262 | 0.001 | **18.759** | 44.169 | 29.92 |
| `frame#90` | 9.806 | 4.149 | **26.511** | 0.000 | **40.466** | 64.491 | 29.34 |
| `frame#120` | 8.791 | 3.353 | 7.086 | 0.001 | **19.231** | 44.002 | **30.55** |

> 首尾跨度（44 ms）> 帧间隔（33.33 ms）是因为 `end("vi0")` 写在节流 `sleep_for()` 之前，跨度含空闲时间（HANDOFF §1.7 / ARCHITECTURE §2.2）。**判断帧预算只看「节点合计」，别看跨度**。

**预算表**

| 项 | 时间 | 占 33.33 ms 帧间隔 |
| --- | --- | --- |
| 主链占用（正常帧） | 18.6 – 19.2 ms | 56 – 58% |
| 主链占用（毛刺帧 `#90`） | **40.5 ms** | **121% → 已超预算，掉一拍** |
| **当前余量（正常帧）** | **14.1 – 14.7 ms** | 42 – 44% |
| AI 增量：简单版（RGA 在 `run()`） | +0.46 平均 / **+1.73 毛刺** | 1.4 / 5.2% |
| AI 增量：硬化版（RGA 在 AI 线程） | **+0.15** | 0.5% |
| **加 AI 后余量（硬化版）** | **14.0 – 14.6 ms** | 42 – 43% |

**AI 侧自身占用（P0 实测，原始输出见 TESTLOG §5.65）**

主链不受影响的前提是「AI 不占主链的 CPU 核与 NPU 队列」。把它量化（`target_fps=8`）：

| 资源 | 每次推理 | 8 fps 下占用 | 会不会挤占主链 |
| --- | --- | --- | --- |
| NPU（单核，`core_mask=CORE_1`） | **18.03 ms** | **14.4% 占空比** | 否 —— 独立硬件，不与 VI/VPSS/MPP 抢；实测 3 核并发各自延迟不退化 |
| CPU：`rknn_inputs_set(UINT8)` | **0.332 ms** | 0.27% 单核 | 否 |
| CPU：后处理（`sum` 快速筛 → 候选 DFL → NMS） | ≤0.1 ms | 0.08% 单核 | 否 |
| CPU：RGA 提交（在 AI 线程，1080p→640） | 1.73 ms | 1.4% 单核 | 否（§5.4 已把它移出主链） |
| DDR 带宽 | 读 1.2 MB + 写 1.7 MB ≈ 3 MB | ≈24 MB/s（RK3588 的 0.3%） | 否 |
| **CPU 合计** | — | **≈1.8% 单核 = 8 核的 0.22%** | 否 |

> **若要提到 30 fps 全帧推理**：NPU 54% + CPU 6.8%，仍然不碰主链的 CPU 预算，但余量转薄（硬编毛刺 `rtsp0` 26.5 ms 更容易被放大成连续掉帧）。所以首期的 `target_fps` 默认 8，**全帧推理列在 §1.2 非目标**。

**判定**：余量充足，**AI 不是 30 fps 的风险点**。三条关键发现：

1. **主链本来就有毛刺**：`rtsp0` 从 7.08 ms 跳到 **26.51 ms**（+19 ms，MPP 硬编偶发重试），ch3 的 `vi3` 也到过 24.38 ms（FFmpeg 软解抢占）。这些帧自身就掉一拍（`#90` 实测 29.34 fps）——**这是既有问题，与 AI 无关，但必须先量出基线**。
2. **所以简单版不能当交付形态**：1.73 ms 若正好落在 40.5 ms 那帧上 → 42.2 ms，把"偶发掉帧"放大成"频发掉帧"。这是 §5.4 要求 P2 切硬化版的**唯一理由**，不是平均耗时不好看。
3. **ch1~ch3 永远到不了 30 fps**：源是 23.976 fps，实测 23.79–24.07。**「总帧率 ≥30 Hz」只能对 ch0 成立**。若要 4 路都 30 fps，必须换 30 fps 素材；但换 1080p30 后单路 `vi` 从 8 ms 量级涨到 28 ms 量级（软解像素量 ×3.5），30 fps 反而保不住——**这是素材预算问题，不是代码问题**。

**保证 30 fps 的四条硬规则**（写进 P2 验收，缺一条就不承诺）

| # | 规则 | 落地方式 |
| --- | --- | --- |
| R1 | **主链禁止同步等硬件** | AI 相关（RGA / NPU / NMS）全部在 AI 线程；`AiNode::run()` 只有时间戳比较 + 槽位 `set_ptr` + 画框 |
| R2 | **RGA 分核**（不与 OSD 抢同一队列） | ❌ **P2 实测否决：不设核**。`imconfig` 确实是**线程级**的（4 线程 `split` = 2 线程 CORE0 + 2 线程 CORE1 的吞吐正好是强制单核的 **2 倍**，若是进程级全局则应为 1 倍），但**强制单核代价极大**：4 线程 1080p→640 的吞吐 强制 CORE0 **653 job/s** / CORE1 **618** / 混合 **1240** vs **不设核 5873 job/s（9 倍）**；单线程时三种设置都一样（1.6~1.8 ms/job）。→ 默认调度已经让驱动把两块 RGA3 并行用满，分核反而把 AI 钉在一条队列上。AI 侧占空比只有 1.4%（8 fps × 1.8 ms），根本不需要隔离 |
| R3 | **不抢解码的核** | AI 线程 `nice +10`；必要时 `sched_setaffinity` 绑到与软解不同的核（4 路软解占 2.4–3.6 核，8 核留 4+） |
| R4 | **帧率守护（AI 自我降级）** | AI 记录自己让主链多花的时间：单帧 > `0.4 × 帧间隔`（30 fps → 13 ms）累计 3 次 → `target_fps 8 → 4`；再累计 3 次 → `enable=false` 纯透传；连续 300 帧正常则逐级恢复。**降级的是 AI，不是视频帧率** |

**P2 验收口径**（可直接做成 `run_t11_ai.sh` 的断言）

1. 同一 20 s 窗口、4 路并发，**AI off / on 各跑 3 次**（毛刺基线必须先有，否则改完分不清是谁的责任）；
2. `[print0]` 实测 fps **均值 ≥ 29.5**，且不存在连续 3 帧掉帧；
3. `节点合计` 的 **Δ中位数 ≤ 0.5 ms**、**ΔP99 ≤ 2.0 ms**（on 减 off）；
4. `target_fps=8` × 20 s → AI 实际处理帧数 **160 ± 10%**（证明抽帧真的生效、没被拖成每帧都跑）；
5. 「无 AI」都达不到 30 fps 的帧只**记录不判失败**——那是既有毛刺，另开任务，不混进 AI 验收。

## 6. 接口与协议

### 6.1 结果结构与下游消费

```cpp
// src/pipeline/module_ai/ai_types.h（C++14，无 rknn 类型）
struct DetBox {
  int   cls;      // 类别 id（COCO：0=person）
  float score;    // 0~1
  int   x, y, w, h;  // 已还原到**源分辨率**（1080p），下游直接用
};

struct AiResult {
  uint64_t ts_ms;       // 对应帧的采集时间戳（从 FrameBuffer/MemMeta 取）
  float    infer_ms;    // 本次 NPU 推理耗时
  uint32_t dropped;     // 累计丢帧数（抽帧 + 覆盖式丢弃）
  std::vector<DetBox> boxes;  // 已过 conf + NMS + class_filter
};
```

| 出口 | 做法 |
| --- | --- |
| 块槽位 | `block->_memMeta->set_ptr<AiResult>("ai", new AiResult(...))`；`AiNode` 自己 `new`，`MemMeta` 负责析构 |
| 每路最新结果 | `AiNode` 成员 `std::shared_ptr<const AiResult> latest_`（`std::atomic_load/store` 或小锁），供"被抽掉的帧"继续画框 |
| 画面叠加（M1） | `AiNode` 自己在 Y 平面画矩形边框（`thickness` 可配）；标签文字 M2 再接 `pre::OsdRenderer` |
| 上报 | 推入每路的上报队列（`mutex + vector` 即可，频率 ≤10/s），媒体主循环 `drain()` 取走 publish |

> **M1 为什么不让 OSD 画**：`OsdParams` 是声明式静态元素 + COW 快照（`DESIGN_OSD` §9），要支持动态框得改参数模型、校验、回写三条链；而"画 20 个矩形边框"是 30 行 CPU 代码。M2 再做"OSD 从块槽位读动态框"。
>
> **M2-2 落地方式（2026-12-06）**：不是"改三条链"，而是**加一个元素类型** `type: "ai"` ——
> 它照样进 `raw_` / 快照 / `ApplyPatch` / 回写，所以那三条链一行都没改；
> 差异只在绘制期多读一次块上的 `kAiResultSlot` 槽位（见 `module_osd/README.md` §12）。
> 标签文字因此落到 OSD 侧（复用 `pre::OsdRenderer`），AI 节点仍然完全不碰字体。

### 6.2 配置 `config/ai.json`（外置，与 `osd.json` 同款 include）

```json
{
  "_comment": "AI 检测节点参数。node.json 里只写 {\"include\":\"ai.json\"}；改模型/阈值只改这里。",
  "enable": false,
  "src_slot": "nv12",
  "model": "/opt/edgevision/models/yolov8n.rknn",
  "input": { "width": 640, "height": 640, "fmt": "rgb888", "letterbox": true },
  "target_fps": 8,
  "conf_threshold": 0.35,
  "nms_threshold": 0.45,
  "max_det": 20,
  "class_filter": [0],
  "draw": { "enable": true, "thickness": 2, "color": "0,255,0" },
  "report": { "enable": true, "min_interval_ms": 1000, "only_on_change": true }
}
```

| 字段 | 默认 | 说明 |
| --- | --- | --- |
| `enable` | `false` | 关 = 纯透传；**上线默认关，验收时才开** |
| `model` | — | `.rknn` 绝对路径；不存在 → 节点降级为透传 + error 日志 |
| `input.width/height` | 640 | 320 可省一半推理时间（精度略降） |
| `target_fps` | 8 | 抽帧频率；4 路 × 8 = 32 次/秒 |
| `conf_threshold` | 0.35 | 与 NMS 前的候选筛选共用 |
| `class_filter` | `[0]` | **性能开关**：空数组 = 全 80 类（NMS 慢 10×） |
| `draw.enable` | true | 画框开关（录像是干净的，就不画） |
| `report.min_interval_ms` | 1000 | 最小上报间隔（事件化，避免刷屏） |
| `report.only_on_change` | true | 只在框数量/类别变化时上报 |

`config/node.json` 的插入位置（ch0 的 `nodes[]`，`vpss` 之后、`osd` 之前）：

```json
{ "type": "ai", "name": "ai", "config": { "include": "ai.json" } }
```

### 6.3 上报 `report.detect`（走已有 report 通道，不新开通道）

`src/comm/protocol/media.json` 的 `reports[]` 加一条（**真源在 json，`media_protocol_gen.h` 由 codegen 生成，不要手写主题字符串**）：

```json
{ "id": "0x01A6", "cxx": "kReportDetect", "name": "report.detect", "suffix": "detect",
  "qos": 0, "retain": false,
  "note": "AI 检测结果：ch / w·h（源分辨率） / frame_ts / infer_ms / dropped / boxes[{cls,score,x,y,w,h}]" }
```

报文（与**实际**信封一致：头在顶层、体在 `msg`、`action` 只编编号 —— 2026-12-06 按
`cmd_protocol.cpp::EncodeResultJson` 的口径订正过，旧稿里的 `from` / `action:"detect"` 是
2026-12-03「evt 并入 report」之前的写法）：

```json
{ "v":1, "component":"media", "action":422, "ts":1796551769700,
  "msg": { "ch":0, "w":1920, "h":1080, "frame_ts":1796551769628,
           "infer_ms":18.2, "dropped":12,
           "boxes":[{"cls":0,"score":0.91,"x":412,"y":208,"w":96,"h":184}] } }
```

| 字段 | 语义 |
| --- | --- |
| `ts` | **发布时刻**，墙钟 epoch ms（`system_clock`；与 `frame_ts` 同一基准） |
| `msg.frame_ts` | 结果对应帧的**采集时间**（同样 epoch ms）；与 `ts` 差 1~3 帧 = 抽帧 + 推理 |
| `msg.w/h` | 源分辨率 = `boxes` 的坐标系 |
| `msg.infer_ms` | 本次 NPU 推理耗时（保留 1 位小数） |
| `msg.dropped` | 该通道累计丢帧（抽帧 + 覆盖式丢弃） |
| `msg.boxes[]` | `cls` / `score`（3 位小数）/ `x,y,w,h`（已还原到源分辨率） |

改动流程按 `src/comm/protocol/README.md` §7/§8：改 `media.json` → 跑 codegen → 编译 `comm_api` → 同步 `run_t6_comm.sh` 的断言。

**发布路径**（这是本节最容易做错的地方）：

```
AiNode（节点线程）──maybe_queue_report（min_interval / only_on_change）──> 有界队列 32 条
        │                                                                    │
        └─ 绝不在这里 publish（comm/README §5 三条硬约束）                     │
                                                                             ▼
media_service 主循环 200 ms ──> MediaCommandBridge::drain() ──> publish_reports()
     ──> CommBase::SendTo(topic, json, spec->qos, spec->retain)  // 一条通道装全部上报
```

> **回执语义不变**：`seq=0` 静默（`report` 类上报不产生 `/rpy`），与现有约定一致。
> **通道不可用**（`EVS_MEDIA_COMM=0` / broker 没起）只计数丢弃：上报失败不许影响视频链路。


### 6.4 失败与降级（每一条都必须能跑）

| 失败 | 行为 | 日志 |
| --- | --- | --- |
| `model` 文件不存在 / `rknn_init` 失败 | 节点永久降级为**纯透传**（不重试、不阻塞） | `[ai] rknn_init failed(ret=%d) → passthrough` |
| `rknn_query(SDK_VERSION)` 与预期不符 | 同上（宁可不出结果，不可崩） | `[ai] sdk version mismatch` |
| 块上没有 `src_slot` 帧 / `fd()<0` | 该帧直接透传 | 每 100 帧限流打一条 |
| RGA 失败 | 该帧不推理，透传 | 限流 |
| 上报队列满 | 丢最旧的待发结果（不是丢帧） | 计数进 `dropped` |
| **连续 50 帧失败**（RGA/run/get/异常，8 fps ≈ 6.7 s） | **熔断**：本进程关闭 AI，清 pending（归还池块）与 latest，`submit()` 恒 false；晚到的成功也不再发布 → 视频继续透传，重启才重试 | `[ai] 熔断：连续 50 帧推不出结果（…）→ 本进程关闭 AI，视频继续透传` |
| **推理线程单帧 >3 s 未返回**（驱动/NPU 挂死） | **看门狗**：`detach` 线程（join 会冻住媒体线程）+ 熔断；ctx **有意不销毁**（线程可能复活，销毁 = UAF） | `[ai] 看门狗：推理线程单帧已 N ms 未返回（阈值 3000 ms）→ 判卡死…` |
| **`ProcessOne()` 抛 C++ 异常** | worker 内 `catch(...)`：本帧丢弃 + `fail_exc+1`；池块靠幂等 `Release()` 归还（异常跨线程边界 = `terminate`） | `[ai] chN 推理线程异常：…（本帧丢弃）` |
| 真 `SIGSEGV` / `abort` | 同进程内**无法**隔离 → `crash_handler` 抓 core + systemd 重启（要"一秒不断"只能拆进程，§3.5 形态 D） | 崩溃报告 + core |

---

## 7. 分阶段实施（每步都能独立验收）

| 阶段 | 内容 | 关键文件 | 工时 | 验收判据 |
| --- | --- | --- | --- | --- |
| **P0 取证** ✅ **已完成**（2026-12-05，仓库外，不入库） | `rknn_api.h` v2.3.0 + `yolov8n.rknn`(5.68 MB) → `/tmp/rknn_p0/rknn_probe.cpp`：init + 查 IO/quant + 100 次计时 + core_mask；`/tmp/rknn_p0/rga_probe.cpp`：RGA 直写 rknn fd + `imquantize` 边界 | `/tmp/rknn_p0/*` | 0.5 天 | ✅ **五项全达成**：SDK `2.3.0`/drv `0.9.8`、输入 `[1,640,640,3] NHWC int8 zp=-128`、**输出 9 路**（非 `[1,84,8400]`，DFL 在 CPU、sigmoid 已在图内）、**单帧 18.03 ms（p99 26.81）**、**RGA→rknn fd 零拷贝可行**；另查出 **RGA3 无 `nn`**、`UINT8` 转换只 **0.332 ms**（详见 TESTLOG §5.65） |
| **P1 骨架（透传）** ✅ **已完成**（2026-12-06） | `module_ai` + 注册 + CMake option(默认 OFF) + `node.json` 插节点（`enable:false`） | §4.3 六个文件 + §4.4 四处 | 1 天 | ✅ **全部达成**：`BUILD_AI_RKNN=OFF` 时 `make` 产物与改动前等价（`libpipeline_api.so` 不 `DT_NEEDED librknnrt`）；`T3 116`/`T8 17`/`T9 256`/`T5 65` 全绿；4 路 fps 29.7–29.9（ch0）/23.8–24.1（ch1~3）、RSS 116.7 MB、线程 28（对照 27）。**附带**：`AiEngine::init` 已写实（跑通 `FindRKNN`→头→库→版本这条链），但**init 成功路径未实测**（板端无 v2.3.0 转出的模型），只验了三种失败降级 + `ON` 构建可链接。证据 TESTLOG §5.66 / WORKLOG 2026-12-06 |
| **P2 推理打通** ✅ **已完成**（2026-12-06） | RGA 预处理（硬化版：RGA 在推理线程）+ `rknn_run` + DFL 解码/NMS + `"ai"` 槽位 + `NodeProfiler` | `ai_engine.cpp`、`ai_postprocess.cpp`、`ai_preprocess.cpp`、`module_ai.cpp` | 1.5~2 天 | ✅ **全部达成**：`[ai] ch0 infer=15.4~17.3ms det=1~3 dropped=0 out=N/N rga_fail=0 run_fail=0`（120 s soak 共 840 次推理、取放 **840/840 配平**）；主链 `ai0` 段 **3~12 μs**（目标 ≤0.5 ms）；ch0 29.8~30.6 fps / ch1~3 23.8~24.1（不掉）；`FreeMem 释放 50 块 / 150 槽位`（比 P1 多的 50 个 = 每块的 `"ai"` 槽位）；线程 29（P1 28 + 推理线程）；RSS 162~165 MB（P1 `enable=false` 116.7 MB，差值是 NPU ctx + 模型 + 输入 dma-buf）。**另**：`AiEngine::init` 成功路径首次实测（`api 2.3.0 / drv 0.9.8`）；解码用 bus.jpg 交叉验证（4 person + 1 bus）；R2「RGA 分核」实测结论见 §5.6（**不做**） |
| **P3 结果消费** ✅ **已完成**（2026-12-06） | 画框（Y 平面）+ `report.detect` 上报（节点入队 → 主循环 publish） | `module_ai.cpp`、`media.json`、`media_command_bridge.*`、`comm_base`/`mqtt_comm`（新增 `SendTo`） | 1~1.5 天 | ✅ **全部达成**：像素探针 **17/17**（四角/线宽 2 行/框内未改/越界裁剪/帧外 0/小框线宽夹住/非 NV12 返回 0）；`ai0` 段含画框仍 **0.042 ms/帧**；RTSP 抓帧在**上报框坐标处**看到 20 行连亮块（`thickness=20/白` 探针，长 955/397 px）；`mosquitto_sub -t 'evs/v1/media/report/detect'` 16 s 收 **36 条 / 结构 0 错**（字段齐、`ts` 与 `frame_ts` 同为 epoch ms）；`draw.enable=false` 时 `draw=0 帧`；fps 不掉（ch0 29.63 / ch1~3 23.83~23.99）、退出账 `50 块/150 槽位` |
| **P4 硬化**（✅ 2026-12-06：抽帧 / T11 / T8 边界完成；320 与 `class_filter` 见右） | 抽帧抖动 ✅（deadline 累加，7.5→**8.0 fps**）、`T8` rknn 边界断言 ✅（17~19）、`run_t11_ai.sh` ✅（5 步 / 离线 76 项）、4 路压测 ✅、故障隔离 ✅；可选 320 输入 ⚠️（缺 320 模型）、`class_filter` 调优 ⚠️（数据不足） | `scripts/tests/run_t8_deps.sh`（+3 条）、`scripts/tests/{t11_ai.cpp,run_t11_ai.sh}`（新建）、`src/pipeline/CMakeLists.txt`（`test_ai` target） | 1~2 天 | §10 全过；TESTLOG L2 记录。**已达成**：四路 120 s `run=3760`（31.3/s）、`dropped=0`、`out=3760/3760`、fps 不掉；故障隔离三层（异常兜底 / 熔断 / 看门狗）三种注入全过（TESTLOG §5.68）；**顺带修掉 B41**（多路下只有一路出框）。**未做**：抽帧抖动、320 输入、`run_t11_ai.sh`。**P4 后半（2026-12-06 完成）**：抽帧判据改 deadline 累加（`AiNode::ShouldSubmit`，30 fps 栅格 20 s 模拟 **160 次 vs 旧算法 150 次**；实跑 `run=80 / 10 s` = 8.0 fps）；新增 `test_ai`（76 项）+ `run_t11_ai.sh`（5 步，`--run` 实跑 **93 PASS**，含 `[ai0] draw=3`）；T8 加 17~19（`BUILD_AI_RKNN` ↔ `librknnrt`、`common_api`/`evs_comm` 不许带，共 20 PASS）。**仍未达成（诚实记录）**：① 320 输入 = "通路就绪 / 缺 320 模型"（引擎 `ai_engine.cpp:491` 以 `rknn INPUT_ATTR` 为准，配置写 320 不会错但也不会变快，要省一半 NPU 时间必须换 320 转出的 .rknn）；② `class_filter` 调优数据不足 —— 8 s 单次对比 `[]` 18.6 ms vs `[0]` 21.6 ms，但那段素材 `det=0`（NMS 根本没跑），差异与预热噪声同量级，故保守保留 `[0]`，不下结论 |

**合计 5~7 天（1 人）**；P0 与 P1 可并行（P0 在板端试模型，P1 只写骨架不碰 NPU）。

**P4 之后（M2，不在本设计承诺内）**：跟踪补帧 + OSD 动态元素 + 子码流喂 AI + builder 扇出（形态 C）。

| M2 子项 | 状态 | 说明 |
| --- | --- | --- |
| **M2-1 跟踪补帧** | ✅ 2026-12-06 | `ai_track.{h,cpp}`：IOU 贪心关联 + 匀速外推 + EMA 速度 + `lost_ms`/`max_predict_ms`/`min_hits`/`max_tracks`；`track.enable` 默认关；只影响画框、**不影响上报**（仍发检测原框）。验收：`test_ai` F1~F21 + `run_t11_ai.sh` 12t/12u + 实跑日志 `draw=N 帧(轨迹 K)` |
| M2-2 OSD 动态元素 | ✅ 2026-12-06 | `OsdParams` 新增元素类型 `ai`（`OsdElementType::AI`：`label`/`max_labels` + 复用 `color`/`thickness`/`scale`/`bg*`）+ `OsdConfig::needs_ai()`；绘制侧新增 `module_osd/osd_ai_draw.{h,cpp}`（COCO 80 类名 + `OsdAiLabelText` + `OsdAiDraw`，纯函数可单测）；`OsdNode::draw_once(fb, const AiResult*)` / `run()` 从块上 `kAiResultSlot` 槽位读结果。**三条链（raw/快照/补丁·回写）一行未改** —— 元素类型本来就是数据驱动的。验收：T9 O 段 **51 项**（全量 307 项 PASS）+ 实跑 `[osd0] ai 元素累计画框=176 个（300 帧）`；与 `ai.json` 的 `draw.enable` **二选一**（都开 = 同框画两遍） |
| M2-3 子码流喂 AI | ⏳ 未做 | 需要 ViNode/VpssNode 出子码流（预处理 1.73 → 1.01 ms） |
| M2-4 builder 扇出（形态 C） | ⏳ 未做 | 架构改动（STATUS §4.2 第 24 条：builder 不支持 `next: []`） |

## 8. 依赖与版本矩阵（五个坑，逐条核对）

| 项 | 现状 | 需要做什么 |
| --- | --- | --- |
| `librknnrt.so` | ✅ `/usr/lib`，`2.3.0 (c949ad889d@2024-11-07)`；**P0 已在 `install/rk3588/lib/librknnrt.so` 放一份副本**（7,259,064 B，与 `librga.so` 同处，供 `FindRKNN.cmake` 用 `NO_DEFAULT_PATH` 找） | 本地推理直接调它，**不需要 `rknn_server`**（那是 adb/远程推理用的）。系统那份不要动 |
| `librknn_api.so` | ✅ `/usr/lib` | 不动（本项目只用 `librknnrt`） |
| `rknn_api.h` | ✅ **已就位**：`install/rk3588/include/rknn/rknn_api.h`，35,551 B / 803 行，来自 tag **v2.3.0** | 已验：`-I install/rk3588/include/rknn -L install/rk3588/lib -lrknnrt` + `-Wall -Wextra` **0 warning**、运行全通。⚠️ **不要用 master 分支的头** |
| 模型 | ✅ **已有**（P0）：`Qengineering/YoloV8-NPU@main:rk3588/yolov8n.rknn`，**5,683,348 B**，`rknn_init` 通过 | 官方 model_zoo **只发 onnx**（zbox 网盘，12,650,184 B 可下），板端转不了 → 预转模型只能取自社区仓库。落地放 `install/rk3588/model/`，文件名带 target（`yolov8n_rk3588.rknn`） |
| `rknn-toolkit2`（转换） | ❌ 板端没有（也装不上：wheel 只有 `linux_x86_64`，`pip`/`ensurepip` 本机均不可用） | **只在 x86 PC 上用**，锁 v2.3.0；ONNX opset ≤17；INT8 校准集用 200–500 张本场景图 |
| NPU 驱动 | ✅ 内核 6.1.99 + IOMMU，`drv_version=0.9.8` | 不动；`/sys/kernel/debug/rknpu/*` 需 root，非 root 拿不到加载率 |
| RGA | ✅ im2d 1.9.1_[4]，`imcheckHeader=1`；**可直写 rknn 的 dma-buf** | 复用；头库版本一致性检查在 `src/platform/rga/rockchip_rga.cpp`（2026-12-07 起，OSD 共用）。**⚠️ 不能做 `-128` 量化**（见坑 6） |

**八个坑（前 5 条是设计期预判，后 3 条是 P0 实测新增，都带代码位置）**：

1. **模型版本 > runtime**：用 2.3.2+ 转的模型在 2.3.0 runtime 上 `rknn_init` 返回错误码 → 转换端与 model_zoo 全部锁 v2.3.0，模型文件名带版本。
2. **头文件版本与 `librknnrt` 不一致**：结构体布局差异 → 编译通过、运行乱参/段错误。启动时 `rknn_query(RKNN_QUERY_SDK_VERSION)` 打印并校验。
3. **`rknn_outputs_get` 不配对 `release`**：NPU 内部内存逐帧泄漏，表现像"内存缓慢上涨"。等价于本项目的"取块必归还"纪律，加计数日志。
4. **RGA/NPU 的 stride 与对齐**：RGB888 宽 640 天然 4 对齐；若改成非对齐宽（如 641）会花屏。letterbox 的填充边要 `memset`（RGA 不会帮你填色）。
5. **在推理线程里 publish MQTT**：违反 `src/comm/README.md` §5 三条硬约束（回调只入队、业务在主循环）→ 上报一律入队，由媒体主循环发。
6. **⚠️ 假设「RGA 顺手能出 int8」**（P0 实测否决）：模型输入是 `int8 zp=-128 scale=1/255`，RGA 只能出 `uint8(0..255)`，两者差 128。`imquantize()`（`im2d_single.h:264`）在 RK3588 上**直接 `status=0`**（它走 `RGA_BLIT` = RGA2 路径，芯片只有 RGA3）；`improcess()` + `rga_buffer_t.nn`（`im2d_type.h:303`）**返回成功但静默忽略 offset**（输出仍是纯 CSC 结果）。→ **API 存在 ≠ 芯片支持**，写代码前必须实测，不能只看头文件。
7. **`rknn_create_mem` 是 cacheable，跨 CPU/设备访问必须 `rknn_mem_sync`**：`rknn_api.h:85` 原文警告 `virt_addr` 直接访问会有 cache 一致性问题。实测不 sync 时 CPU 读 RGA 刚写的 buffer 会读到**陈旧值**（同一份代码两次读到 `FF 00 00 FF` 与 `00 00 00 00`）。→ CPU 写后 `RKNN_MEMORY_SYNC_TO_DEVICE`，设备写后 CPU 读 `..._FROM_DEVICE`；后处理读输出优先用 `rknn_outputs_get()` 绕开手工 flush。
8. **输出的 `size_with_stride` 远大于 `size`**：`[1,1,80,80]` 是 `6400` vs `102400`（**16×**）、`[1,1,40,40]` 是 `1600` vs `30720`、`[1,64,40,40]` 是 `102400` vs `122880`。若自己 `rknn_create_mem` 按 `size` 分配输出缓冲 → **踩内存**。→ 一律按 `size_with_stride` 分配，或干脆用 `rknn_outputs_get()`。
9. **`wrapbuffer_fd` 的 `wstride` 是「像素」不是「字节」**（P2 实测，2026-12-06）：RGB888 的 `wstride` 传 `640*3=1920` 时，驱动会当成 **1920 像素/行**再乘 3 → 要求 `1920*640*3 = 3.6 MB` 的 dma-buf，实际只有 1.2 MB → `RGA_BLIT fail: Invalid argument`（`improcess` 只返回 `IM_STATUS_FAILED`，**看不出原因**）。真凶在 `dmesg`：`Only get buffer 1228800 byte from dma_buf_ptr …, but current image required 3686400 byte / memory param: w = 1920, h = 640, f = RGB888`。→ **凡是 fd/虚拟地址包装，`wstride` 一律给像素数**（`ai_preprocess.h` 已把语义写进函数注释；案例见 `BUG_CASES` §2.40）。

## 9. 风险与回滚

| 风险 | 概率 | 影响 | 预防 / 回滚 |
| --- | --- | --- | --- |
| 模型版本与 runtime 不匹配 | 中 | 起不来 | 版本锁死 + 启动自检；换模型只改配置 |
| `rknn_create_mem` 的 fd 给 RGA 不通 | 低-中 | 预处理退化为 CPU 拷贝（+0.15 ms/帧，实测 memcpy 1.17 MB = 0.146 ms） | P0 先探针；退路成本极低，**不阻塞方案** |
| INT8 量化掉点（自定义类） | 中 | 漏检 | 校准集用本场景图；必要时 hybrid 量化；先用 COCO 验证链路 |
| 4 路同时开 AI 打满 NPU | 中 | 检测帧率下降（**不影响视频帧率**） | `target_fps` 降 / `class_filter` / 只开 2 路 / 三核 |
| RGA 与 OSD 抢硬件 | 低 | 偶发 1–2 ms 抖动 | 分别测 RGA 占用（4 路 × 8 fps × 1.73 ms = 5.5% 占空比，可忽略） |
| 抽帧导致"框滞后"被业务投诉 | 中 | 体验问题 | M1 画上一次结果；**M2-1 跟踪补帧（2026-12-06 已上）** |
| 崩溃影响视频 | 低 | 严重 | AI 线程内 try/catch 不跨边界不现实 → 用"所有 rknn 返回值检查 + 失败降级透传"；崩溃处理器已有（`crash_handler`）。**2026-12-06 补三层隔离**（§6.4）：异常兜底 / 连续 50 帧失败熔断 / 单帧 >3 s 看门狗（detach + 熔断，ctx 有意不销毁）；实测三种注入下视频 fps 全不掉（TESTLOG §5.68） |

**回滚（一条命令回到现状）**：`BUILD_AI_RKNN=OFF`（或不改它，直接 `ai.enable=false`）。因为链接是 **PRIVATE** + 独立 `option`，关掉后 `pipeline_api` 不再 DT_NEEDED `librknnrt`，产物与现在等价。

## 10. 验收标准（写进 TESTLOG L2 的口径）

| 项 | 阈值 | 怎么测 |
| --- | --- | --- |
| 单次推理 | ≤25 ms（v8n@640 单核） | 日志 `infer_ms` 的 P50 / P99 |
| 主链增量 | ≤0.5 ms/帧（平均）、≤2 ms/帧（P99） | `NodeProfiler` 的 `ai` 段 + 与基线对比 |
| 4 路 fps | 下降 ≤5%（基线 23.9–30.4） | `PrintNode` 的 fps 行 |
| **多路推理是否真在跑** | `run` 增速 ≈ 路数 × `target_fps`（4 路 × 8 ≈ 30/s，实测 31.3/s）；`rga_fail/run_fail` 必须 0 | `[ai]` 统计行的 `run=` / `rga_fail=`（**只看视频不掉帧抓不到 B41 这类错**） |
| **故障隔离** | 三种注入下视频 fps 不掉、退出账不变、进程正常退出 | `EVS_AI_FAULT=run` / `=rga` / `=hang:8000`（TESTLOG §5.68） |
| CPU | 增量 ≤0.5 核 | 开/关对比 `top -H` |
| 内存 | 30 min RSS 增长 ≤5%；`FreeMem` 释放块数不变 | 压测脚本 + 退出日志 |
| NPU 内存 | 无逐帧增长（`outputs` 计数配平） | `[ai] outputs get/release` 计数日志 |
| 透传等价 | `enable:false` 时帧字节零变化 | 沿用 T9 的像素采样断言方式 |
| 上报 | `report.detect` 报文结构与 §6.3 一致 | `mosquitto_sub` 抓包 + JSON 字段断言 |
| 降级 | 删模型后视频照常出帧、进程不退 | 手工删文件重启验证 |

## 11. 待决项（落地前需要定，不影响本设计成立）

| # | 待决 | 建议 |
| --- | --- | --- |
| Q1 | 模型文件放哪 | `/opt/edgevision/models/`（与 `data_root` 一致，不进 A/B 槽位；升级走配置 + 模型独立下发） |
| Q2 | 4 路都开 AI，还是只开 1–2 路 | 先 ch0 单路验证（P2/P3），P4 再按 NPU 实测吞吐决定 |
| Q3 | 画框是否进录像 | `draw.enable` 可配；默认**开**（便于人工核对），验收后按业务定 |
| Q4 | 自定义类（安全帽等）数据从哪来 | 与 COCO 链路并行准备；≥300–500 张/类，标完在 PC 上微调 |
| Q5 | 上报频率与下游 | 默认 1 s + 变化触发；下游是云平台还是本地告警，决定要不要加 `event_id` |
| Q6 | **AI 输入怎么喂**（P0 已给建议，待定） | **用 `rknn_inputs_set(UINT8, NHWC)`**（0.332 ms/次），不做零拷贝改模型；若将来要压到极致再考虑 onnx 前插 `Sub(128)` |
| Q7 | **`target_fps` 默认值** | 建议 **8**（NPU 占空比 14%）；若 4 路都开 → 4 路 × 8 fps = 32 fps 推理需求，仍在单核 50 fps 能力内，但建议 P4 压测后再定 |
| Q8 | **模型来源与校验** | P0 用的 `Qengineering` 版是社区转换，**上线前应用自己的 x86 + v2.3.0 toolkit2 重转一次**并核对 9 路输出布局不变（社区版可能是不同导出配置） |

## 12. 变更记录

| 日期 | 变更 | 证据 |
| --- | --- | --- |
| 2026-12-05 | 初稿：选型（RKNN + YOLOv8n）+ 四种集成形态对比 + 耗时实测预算（RGA 1.73 ms / NMS 0.095–1.49 ms）+ P0–P4 分期。**无代码改动** | TESTLOG §5.63（探针原始输出） |
| 2026-12-05 | **P0 完成，全部实测数字回填**：§0 C1/C3/C4/C7 改实测、新增 **C8**（不为零拷贝改模型）；§2.1 头文件/库位置纠正；§5.5 新增 3 条「不做」（改模型 / RGA 做 -128 / 3 核切单帧）；§5.6 新增 **AI 侧资源占用表**；§7 P0 标 ✅；§8 补 3 个实测硬坑（RGA3 无 `nn` / cacheable sync / `size_with_stride`）；§11 加 Q6–Q8。**未写生产代码** | TESTLOG §5.65（全部原始输出） |
| 2026-12-06 | **P1 完成**：`src/pipeline/module_ai/` 六文件 + `register_type("ai")` + `option(BUILD_AI_RKNN)`(默认 OFF) + `cmake/FindRKNN.cmake` + `config/ai.json` + ch0 插节点。`enable=false` 纯透传（零开销）、`AiEngine` 生命周期与 `AiPreprocess`/`FilterAndNms` 已实现，但 `submit()` 恒 false（推理 P2）。`AiEngine::init` 成功路径未实测（缺 v2.3.0 模型）。§7 P1 标 ✅ | TESTLOG §5.66 / WORKLOG 2026-12-06 / `src/pipeline/module_ai/README.md` |
| 2026-12-06 | **P2 完成（推理打通）**：init 成功路径首次实测（`api 2.3.0 / drv 0.9.8`）+ 输出按「通道数 + H/W」配成 3 尺度 + 输入 dma-buf 预填 letterbox 边条；推理线程（深度 1 覆盖式）做 `RGA → inputs_set(UINT8) → run → outputs_get(int8) → DecodeYolov8`；池块经 `AiFrameRef` 回调在 RGA 结束立刻归还；主链接 `NodeProfiler`。实测 ch0 `infer=15.4~17.3 ms`、`det=1~3`、120 s soak **840/840 取放配平**、`ai0=3~12 μs`、fps 不掉、`FreeMem 50 块/150 槽位`。**R2 实测否决分核**（不设核 5873 job/s vs 强制单核 653，9×）；新增坑 9（`wstride` 单位）；§7 P2 标 ✅ | TESTLOG §5.67 / BUG_CASES §2.40 / `src/pipeline/module_ai/README.md` |
| 2026-12-06 | **P4 前半：四路压测 + 故障隔离**。压测用 `/tmp/ai4cfg`（ch1~3 也接 `ai`）→ **首轮抓到 B41**（1024×576 三路每帧 `参数越界`，`run=880 rga_fail=2846`，视频却正常）→ 修 `ai_preprocess` 闸门（只校验落笔矩形）后四路 120 s `run=3760`、`dropped=0`、`out=3760/3760`、fps 不掉、线程 32、RSS 169.4 MB。新增**三层隔离**（§6.4 / §9）：异常兜底、连续 50 帧失败熔断、单帧 >3 s 看门狗（detach + ctx 有意不销毁）；用 `EVS_AI_FAULT=rga|run|hang:<ms>` 三种注入验证，视频 fps 全不掉、退出账干净。§10 新增两条验收口径；§7 P4 标"进行中" | TESTLOG §5.68 / BUG_CASES §2.41 / INTERVIEW §4.49·§4.50 |
| 2026-12-06 | **P3 完成（结果消费）**：① 画框 `AiNode::DrawBoxes`（只写 NV12 的 Y 平面，颜色按 BT.601 折亮度，线宽夹到框宽高一半内）；② `report.detect` 上报：`media.json` 增 `0x01A6`（qos 0 / retain 0）→ codegen；节点侧有界队列（32 条，丢最旧）+ `min_interval_ms` 下限 + `only_on_change`（比较「数量 + 类别序列」）；媒体主循环 `MediaCommandBridge::publish_reports()` 编码信封并用**新增的** `CommBase::SendTo(topic, …, qos, retain)` 发布（UDP 没有主题概念，基类默认返回 false）。§6.3 报文按**实际**信封订正（`component` + 数字 `action` + `ts`/`frame_ts` 同为 epoch ms；旧稿的 `from` / 字符串 action 是「evt 并入 report」之前的写法）。§7 P3 标 ✅ | TESTLOG §5.69 / `src/pipeline/module_ai/README.md` §6.3 / `src/comm/README.md` §2 / INTERVIEW §4.51 |

| 2026-12-06 | **M2-1 跟踪补帧（8 fps 检测 → 30 fps 画框）**：新增 `src/pipeline/module_ai/ai_track.{h,cpp}`（`TrackManager`：IOU 贪心关联 + 匀速外推 + EMA 速度 + `iou_threshold`/`lost_ms`/`max_predict_ms`/`min_hits`/`max_tracks`；**SORT 最简形态，不是 ByteTrack** —— 卡尔曼与低分框二阶段在本场景无收益且要引 Eigen，理由见模块 README §6.5 ③）；`AiConfig::track`（默认 `enable=false`）+ `ParseConfig` 校验 + `config/ai.json` 显式开；`AiNode::SelectDrawBoxes()`（`track` 开画外推框，**上报仍发检测原框**）；诊断行 `draw=N 帧(轨迹 K) … 轨迹=J`。验收：`test_ai` **101 项**（+A37~A40 +F1~F21）、`run_t11_ai.sh` **120 PASS / 0 FAIL / 0 SKIP**（+12t/12u）、实跑 `--run 20` `run=160 out=160/160`（8.0 fps）+ `[ai0] draw=12 帧(轨迹 12)` | TESTLOG §5.72 / WORKLOG 2026-12-06 / `src/pipeline/module_ai/README.md` §6.5 |
| 2026-12-06 | **M2-2 OSD 动态元素（OSD 侧画 AI 框 + 标签）**：`osd_params.{h,cpp}` 加元素类型 `ai`（`OsdElementType::AI`、`label_mode` 0~3、`max_labels` 1~100、`OsdConfig::needs_ai()`、选择器类型表 5→6 项）；**参数模型的三条链（raw / 校验+快照 / 补丁·回写）一行未改** —— 元素类型本来就是数据驱动的（纠正 §7 M2 表原先"要改三条链"的判断）。新增 `src/pipeline/module_osd/osd_ai_draw.{h,cpp}`（COCO 80 类名 + `OsdAiLabelText` + `OsdAiDraw`，纯函数可单测）；`OsdNode::draw_once(fb, const AiResult*)` 重载 + `run()` 只在 `needs_ai()` 时读块上 `kAiResultSlot` 槽位（该常量加在 `ai_types.h`，与 `AiNode` 共用）；无槽位连续 60 帧才告警（冷启动不误报）、`boxes` 为空不算"画失败"。`config/osd.json` ch0 加 `ai` 元素（**默认 `enable:false`**，与 `ai.json` 的 `draw.enable` 二选一）。验收：T9 **O 段 51 项 → 全量 307 PASS**；实跑 `[osd0] ai 元素累计画框=176 个（300 帧）`、负对照（元素关 → 无计数行） | TESTLOG §5.73 / WORKLOG 2026-12-06（M2-2） / `src/pipeline/module_osd/README.md` §12 / INTERVIEW §4.54 |

| 2026-12-06 | **P4 完成（硬化）**：① **抽帧判据改 deadline 累加**（`AiNode::ShouldSubmit(now, interval, &next_due)`，`next_due += interval` 而非 `last = now`）—— 旧判据在 30 fps 栅格上把 125 ms 量化成 133 ms（`125/33.3 = 3.75`，只能取 4 格），误差每拍重吃一遍 → 稳态 7.5 fps；新判据 20 s 模拟 **160 次（8.0 fps）**、旧算法 **150 次**，实跑 `run=80 / 10 s`。② **`run_t11_ai.sh` 落地**（5 步：编译 `test_ai` → 离线 **76 项**（A 配置 36 / B 亮度 6 / C 画框 15 / D 调度 11 / E 节点 8）→ 构建开关 → 配置自检 → `--run` 实跑；实跑默认自动生成 `/tmp/t11_cfg` 用 `test1.mp4` 换取确定性），`--run 10` **93 PASS / 0 FAIL**，含 `[ai0] draw=3`。③ **T8 加 17~19**（`BUILD_AI_RKNN` 与 `libpipeline_api.so` 的 `librknnrt` 必须一致；`common_api` / `evs_comm` 不许带），T8 共 **20 PASS**。④ **诚实未达成**：320 输入只有"通路就绪 / 缺 320 模型"（引擎以 `rknn INPUT_ATTR` 为准，配置写 320 不变快）；`class_filter` 调优数据不足（8 s 单次 `[]` 18.6 ms vs `[0]` 21.6 ms，该段 `det=0` → NMS 没跑，差异属预热噪声），保守保留 `[0]` | TESTLOG §5.71 / BUG_CASES §2.44 / INTERVIEW §4.53 |

[返回文档索引](README.md) · [接手入口](../HANDOFF.md)

