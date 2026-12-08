# 专题一：流水线节点优化

> 交付视角：这条链路凭什么能在 4 路 1080p 上稳定跑、并且每加一个能力（叠加 / 录像 / 检测）
> 都不会把主链拖垮。代码位置 `src/pipeline/`、`src/common/MemManager/`、`src/common/frame_mem.*`。
> 证据：`../history/TESTLOG.md` §5.7/§5.10/§5.28/§5.34/§5.40/§5.64/§5.76；
> 原理：`../history/BUG_CASES.md` §2.3/§2.20/§2.30；设计：`../design/DESIGN_MULTI_PIPELINE.md`、`../design/DESIGN_OSD.md`。

## 1. 要解决的四个工程问题

| # | 问题 | 朴素做法的后果 |
| --- | --- | --- |
| Q1 | 一条链上节点越来越多（采集 / 预处理 / 叠加 / 检测 / 编码 / 录像 / 统计） | 装配代码散落在 `main`，加一路要复制粘贴，拓扑错了编不出来才发现 |
| Q2 | 每帧 3 MB 级像素数据，4 路 30 fps ≈ 360 MB/s | 每级 `memcpy` 一次就把 DDR 带宽和 CPU 吃满 |
| Q3 | 某个节点慢一帧，整链抖动 | 无界队列 → 延迟越跑越大；直接阻塞 → 上游被拖死 |
| Q4 | 加一个能力就把"不该加载的库"带进别的进程 | 通信/升级进程也加载 MPP、字体库，启动变慢、崩溃同源 |

下面五节分别对应"怎么解"，每节都给出**落地位置 + 实测数据 + 边界**。

## 2. 数据面：内存池 + 引用计数（Q2）

```
MemManager::MemInit(50)   ← 预建 50 个 MemBlock，每块挂一个 1920x1080 NV12 FrameBuffer
  └─ FrameBuffer::Allocate() → pool::FrameMemAlloc()
       rk3588: mpp_buffer_group_get_internal(MPP_BUFFER_TYPE_DRM) + mpp_buffer_get + mmap
       其他平台: new[]                                  ← 非 rk3588 构建不引入 MPP
MemPool（单例 free_list_）  ← acquire / release
MemQueue(OWNER | USER)      ← 节点间唯一通道，深度 20，drop-oldest
```

| 设计点 | 实现 | 为什么这么做 |
| --- | --- | --- |
| 帧内存只有**一个**分配边界 | `common/frame_mem.{h,cpp}`（编在 `frame_pool_api`） | 换平台/换分配器只改一处；`rk3588` 上直接拿 **DRM 缓冲**，天然可给 RGA/NPU/编码器零拷贝 |
| 生命周期靠 `user_cnt` | `acquire→addUser(owner)`、`pushBlock→addUser(queue)`、`release→subUser`、归零才 `reset()` 回自由链表 | 一个块可被多个下游同时持有；多分支语义正确 |
| 失败分支必还 | 每个节点 `run()` 的所有 `continue`/错误出口都要 `m_queue.release(block)` | 漏一次就是池子被逐帧抽干 → 几十帧后整链**静默停摆**（`BUG_CASES` §2.3，现场最难查的形态之一） |
| 块内槽位 `MemMeta` | `set_ptr<T>(name, ptr)` / `data<T>(name)`，块回收时统一 `clear()` | 跨节点传"结果"不用加接口：OSD 从 `"ai"` 槽位读检测框，`print` 从 `"profiler"` 槽位读耗时 |
| 编码结果按需发布 | `PushNode::start()` 扫下游 `wants_encoded_packet()`；`nv12` 录像节点返回 `false` | 没有录像节点就**不发布** `"encoded"` 槽位 = 零额外开销 |

## 3. 控制面：配置驱动装配（Q1 + Q3 的可观测前提）

```json
// config/node.json（节选，ch0 七节点）
{"type":"vi",   "name":"vi0",   "config":{...}},
{"type":"vpss", "name":"vpss0", "config":{...}},
{"type":"ai",   "name":"ai0",   "config":{"include":"ai.json"}},
{"type":"osd",  "name":"osd0",  "config":{"include":"osd.json"}},
{"type":"push", "name":"rtsp0", "config":{...}},
{"type":"record","name":"rec0", "config":{...}},
{"type":"print","name":"print0","config":{...}}
```

| 环节 | 组件 | 做了什么 |
| --- | --- | --- |
| 解析 + 校验 | `common/configmgr/node_config_manager` | 字段级校验（错误带路径如 `elements[2].rect:`）、`${global.*}` 展开、`include` 外置、相对素材路径按**主配置目录**解析 |
| 建节点 | `pipeline/node_factory` | `register_type("vi"|"vpss"|"ai"|"osd"|"push"|"record"|"print", creator)`；未知 type 启动即报错 |
| 装配 | `pipeline/pipeline_builder` | `check_order()` 的 R1–R5 拓扑规则（源在前、汇在后、源唯一等）→ `build_one()`（`create → node->create → set_data → link_to`）→ 批量 `start_all` / `stop_all` |
| 编排 | `src/main/media/media_service.cpp` | 崩溃 handler → 配置 → `MemInit` → `build_all` → 信号 → 有序停止 → `FreeMem` |

**收益**：加一路 = 复制一段 JSON；加一个节点类型 = 1 个头 + 1 个 cpp + `register_type` 一行；
拓扑写错在**装配期**就报错，而不是跑到现场才崩。`T3` 的 118 项断言就是拿这套配置做契约测试。

## 4. 关得掉：零开销透传（Q3 的运行期保险）

| 开关 | 关闭后的行为 | 验证方式 |
| --- | --- | --- |
| `ai.json::enable=false` | `AiNode::run()` 只 `push_input_pipe + release`，不碰 RGA/NPU | T11 离线断言 + 实跑日志 `[ai0] 引擎未就绪，本节点全程透传` |
| `osd.json` 段缺 `enable` / 配置非法 | 整节点纯透传，零解析、零绘制 | T9 断言"非法配置整体拒 + 透传" |
| 录像 `format=nv12` | `wants_encoded_packet()==false` → 上游根本不发布码流 | T5/T9 + `module_record` 断言 |
| `EVS_MEDIA_COMM=0` | 不起通信通道，命令/上报全部丢弃（只计数） | 冒烟日志 |

这条纪律的价值在**现场**：怀疑"是不是 AI 拖的" → 关掉 `ai.enable` 再跑一次，5 秒内二分掉。

**运行期还能"远程关"**：OSD 总开关、变倍倍率、录像开关都有总线命令（`0x01xx` 段，共 13 条），
不重启进程、不碰配置文件：

```bash
# 关 OSD（ch0）：日志出现 [osd0] 热更: … → enable=false
mosquitto_pub -h 127.0.0.1 -t evs/v1/media/cmd -q 1 -m \
'{"v":1,"component":"media","action":"osd.enable","seq":11,"msg":{"channel":0,"value":false}}'
```

13 条命令的逐条报文与失败码 → `../../src/comm/protocol/README.md` §11；验收 T16（63 项）守"表 ↔ 分发器
↔ 节点归属"一致，真机 E2E 见 TESTLOG §5.89。**边界**：命令不落盘（重启回配置值）、改链路拓扑仍要重启。

## 5. 量得准：节点耗时可观测（Q3 的判据）

每块挂一个 `profile::NodeProfiler`（`MemMeta` 的 `"profiler"` 槽位，块回收时清空），
节点拿到块后 `begin("vi0")`、交给下游前 `end("vi0")`；终点 `PrintNode` 按 `print.interval` 打印一行：

```text
[print0] frame#60 耗时(ms): vi0=8.160 rtsp0=6.468 | 节点合计=14.628 首尾跨度=39.999 | 实测=29.94fps
```

**三个口径必须分清（现场最容易误读）**：

| 口径 | 含义 | 怎么用 |
| --- | --- | --- |
| **节点合计** | 各节点 `end-begin` 之和 = 纯处理耗时 | **判断帧预算只看这个**（对 33.33 ms 比） |
| 首尾跨度 | 最早 `begin` 到最晚 `end` 的墙钟 | 含 `ViNode` 的帧率节流 sleep 与排队，**天然大于合计**，不能当处理耗时 |
| 实测 fps | 上一行报表到本行报表的平均产出 | 判断"是否真的出帧"，不能拿 `1000/跨度` 反推 |

**判读规则**（`FIELD_DEBUG.md` §2 复用）：跨度 ≈ 帧节拍 + 末端节点耗时 → 健康；
跨度明显超出这条线 → 下游跟不上、队列开始丢帧；某节点耗时突增（如 `rtsp0` 7→26 ms）→ 该节点毛刺，
先确认是**既有毛刺**还是新引入（改前先量基线，这是 AI 验收口径里的硬要求）。

## 6. 实测（同机同时刻、4 路并发）

| 项 | 数值 | 证据 |
| --- | --- | --- |
| 4 路出帧 | ch0 29.5~30.5 fps；ch1~3 29.1~30.7 fps | §5.76 |
| 节点合计（正常帧） | **14.6~19.2 ms / 33.33 ms**（余量 42~56%） | §5.64 / §5.76 |
| `vi0`（1080p 采集） | ~8.2 ms | §5.64 |
| `osd0`（3 元素：无 PiP / RGA PiP / 强制 CPU PiP） | **3.30 / 4.02 / 6.10 ms** | §5.40 |
| `rec0`（fMP4 封装） | **0.03 ms/帧** | §5.28 |
| `ai0`（含画框） | **0.042 ms/帧** | §5.73 |
| 队列排队 | ~0.1 ms（下游比上游快，未积压） | `../ARCHITECTURE.md` §2.2 |
| 退出释放 | `FreeMem: 释放 50 块 / 150 槽位` | §5.76 |

> PiP 那三行是同一时刻、同一负载下的三方对比：RGA 两段式比纯 CPU 省 **≈2.1 ms/帧**，
> 且分布更紧（max 6.29 vs 7.76）。这条数据的用法是"要不要为画中画买一块硬件通路"，见 `../design/DESIGN_OSD.md` §3。

## 7. 库边界瘦身（Q4：一次性能问题、两次可靠性事故）

**现象**：通信进程 `evs_comm`、升级进程 `evs_upgrade` 启动都打印
`mpp[..]: mpp_platform: client 12 driver is not ready!`；后来又发现两个进程都加载了 `libfreetype.so.6`。

**根因**：`DT_NEEDED` 是**链接期事实** —— 只要某个源文件编进了公共库、且该库 `PUBLIC` 链了第三方库，
所有链它的可执行文件在 `main()` 之前就会跑对方的 `INIT_ARRAY`。把 `PUBLIC` 改 `PRIVATE` **无效**
（传播是"加载"不是"调用"）。两次都是同一个错误模式：**功能上不需要，但被编进了共享库**。

**解法**：按"谁需要谁带"重新切库，并把边界变成可回归的断言。

| 库 | 内容 | 带的第三方 | 谁链它 |
| --- | --- | --- | --- |
| `common_api` | crash / configmgr | **无** | 三进程 |
| `osd_api` | `preprocess/*`（OSD / 画框） | FreeType（PRIVATE） | `pipeline_api` |
| `frame_pool_api` | `MemManager/*` + `frame_mem` | MPP（PRIVATE） | `pipeline_api` / `evs_media` / `decoder` |
| `pipeline_api` | 节点 / 工厂 / builder | FFmpeg、RGA、RKNN（PRIVATE） | `evs_media` |

**守卫**：`scripts/tests/run_t8_deps.sh` 用 `readelf -d` / `nm -D` / `ldd` 做 **20 条**断言
（含"`evs_comm` / `evs_upgrade` 的递归依赖不含 MPP / FFmpeg / ZLM / RGA / freetype / RKNN"），
做过负向实验（冒充 `.so` → 6 条 FAIL）证明它真能抓回退。原理 → `BUG_CASES` §2.20 / §2.30。

**收益**：`evs_comm` / `evs_upgrade` 的 `DT_NEEDED` 只剩 `libstdc++/libgcc_s/libc/ld-linux`；
启动不再拉起 MPP 与字体解析；三进程不再"一崩同源"。

## 8. 边界（不能吹的部分）

| 项 | 现状 | 影响 / 应对 |
| --- | --- | --- |
| `VpssNode` 能力 | 已有**电子变倍**（`zoom.ratio` 100…700，一条 RGA `blit` 裁 ROI+放大+色转，输出仍 1920×1080）；"链内改分辨率 / 裁剪拼接"未做 | 分辨率由采集侧 `vi` 的 `width/height` 决定；变倍可通过总线热更（`0x0120`），`vpss.enable` 本身仍需改配置重启 |
| 扇出（一个源接多条链） | `PipelineBuilder` 只连 `i→i+1`，**不可达** | AI 走"链内异步"而非旁路 tap（见 `TOPIC_AI.md` §3） |
| 背压 | 只有 drop-oldest，**丢帧无计数指标** | 用"实测 fps + 跨度"间接判断；指标导出列产品化项 |
| 池容量 | `global.pool.blocks` 仍未接线（固定 50 块） | 1920×1080 NV12 × 50 ≈ 155 MB；多于 4 路需先做 T10a |
| 日志 | `printf`/`cout` 混用、无级别 | 关键路径已有固定指纹（`[print0]` / `[ai0]` / `[configmgr]`），现场靠 grep |

## 9. 汇报口径（可直接照读）

**30 秒**："流水线这块主要解决两件事。一是装配配置化：4 路链路由一份 JSON 决定，
加节点、加一路都不用改代码，拓扑写错在装配期就报错。二是每帧 3 MB 的像素数据全程只有一份，
内存池加引用计数，节点之间传块不传拷贝，失败分支必须归还。实测 4 路 1080p30 稳定出帧，
主链单帧 15~19 毫秒，占 33 毫秒预算的六成，留四成余量给叠加和检测。"

**3 分钟**：再加"可观测"和"库边界"两段 —— 每块挂 profiler 打印节点耗时，判帧预算只看节点合计、
不看首尾跨度（跨度含节流睡眠）；库边界上把 MPP 和字体分别从公共库拆出去，
用 `readelf` 断言递归依赖里不许出现，并做了负向实验证明断言有效。

**会被追问的 4 个问题**：

| 问题 | 回答落点 |
| --- | --- |
| 为什么不用 `shared_ptr<Frame>`？ | 帧内存在 DRM 缓冲上（`fd`），生命周期要与"设备侧是否还在读"对齐；引用计数要能跨队列/跨线程，且必须**显式归还**（漏还 = 池子被抽干）。这套语义在 `MemPool/MemQueue`，OSD/AI 共用 |
| 队列满了怎么办？ | drop-oldest（丢最老帧）并归还池子；实时预览宁可丢帧也不能无限延迟。代价是丢帧没计数，列在边界 |
| 每节点一个线程，8 核够吗？ | 4 路软解占 2.4~3.6 核；节点线程只在有帧时干活、单帧毫秒级。实测 4 路 + AI 共 32 线程、RSS 169 MB、fps 不掉 |
| 为什么坚持 C++14？ | 板端工具链固定（g++ 11.4 + cmake 3.22），共用代码要能在所有目标上编；C++17 的收益在本项目没有决定性好处，反而增加移植风险 |

[返回交付文档索引](README.md) · 下一条主线 → [`TOPIC_AI.md`](TOPIC_AI.md)

