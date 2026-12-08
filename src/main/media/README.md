# src/main/media —— 媒体进程（`evs_media`，进程 1）

> 定位：**视频链路的一切编排都在这**。本目录不含像素代码，只有"读配置 → 建池 → 装配 →
> 起停 → 命令通道"的顺序与边界。
> 链路本身由 [../../pipeline/README.md](../../pipeline/README.md) 提供；
> 与历史兼容壳 `EdgeVisionService` 共用同一份 `evs::media::Run()`。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `main_media.cpp` | 短 | 入口：argv → `app_name="evs_media"` → `evs::media::Run(opt)` |
| `media_service.h` | 37 | `MediaServiceOptions{config_path, app_name, install_crash_handler}` + `int Run(opt)` 的**生命周期契约** |
| `media_service.cpp` | 长 | **编排真源**：崩溃 handler → 读配置 → `MemInit` → `build_all` → 信号 → `start_all` → 有序停止 → `FreeMem` |
| `media_command_bridge.h` / `.cpp` | 173 / 688 | 命令通道：订阅 `evs/v1/media/cmd/#` → 解码 → **按 `media.json` 的 `node` 分流**到 `OsdNode` / `VpssNode` / `RecordNode` 的 `hot_*` → 回执；P3 起兼做检测结果上报 |
| `CMakeLists.txt` | 42 | `find_package(FFMPEG/ZLMediaKit)` + 链接 5 个库 + `-rdynamic` |

## 2. `Run()` 的五步（顺序不能变）

```text
0) 装崩溃 handler           必须早于任何线程创建（common/crash）
1) 读配置 + 打印摘要         NodeConfigManager::load_with_fallback()；不碰节点、不碰设备
2) MemManager::MemInit(N)  进程级资源（帧内存池），N 来自 global.pool.blocks
3) PipelineBuilder::build_all()  装配；**单链失败只告警**，其余照跑（N3）
4) 装 SIGINT/SIGTERM → start_all() → 等信号
5) 有序退出：stop_all() → 释放节点 → FreeMem()
```

退出码：`0` 正常退出；`1` 配置 / 装配失败（一条链都没建成）。这里**不出现**任何节点名、
设备路径、像素参数 —— 加一路只改 `config/node.json`。

## 3. 命令通道（`MediaCommandBridge`）

```text
MQTT 收包（evs/v1/media/cmd/#）
  → CommManager 统一回调（**只入队**，不做解码 —— comm/README §5 第 1 条）
  → 主循环 drain()（脱离接收线程，可以慢慢解码）
  → cmd::ParseTopic → CheckTopicComponent → Decode → DecodeMediaCommand
  → FindMediaParam(mc.param)->node      → 目标节点类型（osd / vpss / record）
  → 按 channel 收集该类型节点（0xFFFF = 全部；找不到 → kNoChannel）
  → MediaParamToPatch → node->hot_apply_patch  /  hot_dump()  /  hot_save_now()
  → EncodeResultJson → SendText 到 evs/v1/media/rpy
```

要点：

1. **解码搬到主循环**，不在收包回调里做 —— 回调跑在接收线程里，在里面解析 JSON + 改节点参数
   会同时拖慢"收下一帧命令"和"热更本身"（三类节点各有写保护：`OsdParams` 写锁 /
   `zoom_want_*` 互斥锁 / `live_enable_` 原子变量）。
2. **`node` 是分发键，不是节点名**：`media.json` 每条命令声明归属（`osd` / `vpss` / `record`），
   分发器只认这个枚举 —— 加节点类型 = 表里多一个 `NodeTarget` 取值 + 分发器多一个 `case`，
   命令本身不用改。`CollectNodes<NodeT>()` / `ApplyPatchToNodes<NodeT>()` 两个模板把
   "按 channel 找节点""逐个打补丁并汇总错误"各写一次。
3. **队列给出背压边界**：broker 灌爆时丢最旧并计数（`dropped_count()`），不会无界吃内存。
4. **`seq=0` 不回执**（`send_result` 入口统一判一次，不要在每个调用点各判）。
5. **P3 上行**：同一通道把 `AiNode` 攒下的检测结果发到 `evs/v1/media/report/detect`；
   `publish` 只许在媒体主循环里做，**不在 `AiNode` 里直接发**。计数见
   `reports_sent()` / `reports_failed()` / `reports_dropped()`。
6. **通道配置走环境变量**（不新增配置文件）：`EVS_MQTT_HOST`（默认 127.0.0.1）、
   `EVS_MQTT_PORT`（默认 1883）、`EVS_MEDIA_COMM=0` 关闭整条通道。
7. **每条命令怎么发**（topic / JSON 原文 / 回执 / 失败码）：13 条命令的逐条示例在
   [`../../comm/protocol/README.md`](../../comm/protocol/README.md) **§11**，不要在这里再抄一份。

## 4. 容错策略（三条一致的原则）

| 失败 | 后果 |
| --- | --- |
| 某条链路装配失败 | 只清理该链，其余照跑（`build_all` N3） |
| 命令通道建不起来 | `start()` 返回 false 只写 `last_error()`，**视频链路照跑** |
| 连接断开 | `maybe_reconnect()` 指数退避重试；上报失败只计数，不影响视频 |

一句话：**通信与升级挂了不该让摄像头停摆**。

## 5. 已知限制

1. 运行期能改的是**节点内部参数**：OSD（`osd.*` 五条 + 元素级）、变倍倍率（`zoom.ratio`）、
   录像开关（`record.enable`）。改链路拓扑（`nodes` 数组、端口）或 `vpss.enable`（纯透传 ↔ 参与处理）
   必须重启进程 —— 前者要重新装配，后者要重新分配输出帧环。
2. 上报只有 `report/detect` 一路（AI 检测结果）；其他上报（状态汇聚、心跳）未接。
3. `EVS_MEDIA_COMM` 等参数是环境变量，systemd 里要写进 `Environment=`（见 COMMANDS §12）。
4. 视频帧不跨进程：`evs_comm` 拿不到帧，只能转消息（shm 环未落地）。
