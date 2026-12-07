# module_ai —— AI 检测节点（RKNN + YOLOv8n，形态 B「链内异步」）

> 设计稿与阶段计划：**`docs/design/DESIGN_AI.md`**（选型 / 四种集成形态 / 耗时实测 / P0–P4）。
> 本文件只说**代码怎么用、边界在哪、P1/P2/P3 到底做了什么**。数字一律引设计稿，不在这里重抄。

**当前状态（2026-12-06）= P3 结果消费**：抽帧 → RGA 预处理 → `rknn_run` → DFL 解码/NMS
→ 挂 `"ai"` 槽位 → **Y 平面画框** → **`report.detect` 上报**，全链在实机上跑通
（`[ai] ch0 infer=15.4ms det=2 out=120/120` / `[ai0] draw=439 帧 上报入队=13 条`）。
`enable=false`（默认）时仍是纯透传、零开销。

放置位置（ch0）：`vi → vpss → ai → osd → push → record → print`
（ai 画的框随后被 push 编码；osd 的静态元素叠在最上层）

---

## 1. 文件与职责

| 文件 | 干什么 | 边界 |
| --- | --- | --- |
| `module_ai.{h,cpp}` | `AiNode`：四个生命周期 + `run()`（抽帧 → 提交 → 挂槽位）+ 配置解析校验 | 主链**只做时间戳比较 + 提交 + 挂槽位**（`ai0` 段实测 4~26 μs）；画框/上报在 P3 |
| `ai_engine.{h,cpp}` | `AiEngine` 进程级单例：`rknn_context` + **推理线程** + 每路最新结果；内部 `RGA → inputs_set → run → outputs_get → 解码` | **全工程唯一** `#include <rknn_api.h>` 的 TU；头里不出现任何 `rknn_*` 类型（pimpl） |
| （硬件 2D） | **已移出本目录**：NV12→RGB888 的缩放/色转在 `src/platform/rga/`（`plat::RgaInterface::blit`），OSD 的 PiP 共用同一份实现 | 本目录不再 include 任何 RGA 头；换芯片只换 platform 层实现，见 [rga/README.md](../../platform/rga/README.md) |
| `ai_postprocess.{h,cpp}` | `DecodeYolov8()`（sum 快速筛 + 类别取最大 + DFL 4×16 + 反 letterbox）+ `FilterAndNms()` | 纯 C++14、不依赖 RKNN/RGA/池子，可独立单测 |
| `ai_types.h` | `DetBox` / `AiResult` / `AiRequest` / `AiFrameRef` / `AiConfig` 等纯数据 | 不依赖 RKNN / json / 内存池 |

为什么 AI 走"链内异步"而不是同步调用：单帧 `rknn_run` 实测 **18.03 ms**（P99 26.81），
同步调会把 30 fps（33.33 ms 预算）直接吃掉六成。形态 B 的主链线程每帧只做
"时间戳比较 + 提交 fd + 画旧框"（≈0.1–0.2 ms），推理在 `AiEngine` 自己的线程里跑。

---

## 2. 配置（`config/ai.json`，`node.json` 里只写 `include`）

```json
{ "type": "ai", "name": "ai", "config": { "include": "ai.json" } }
```

`config/ai.json` 是**普通对象**（不像 `osd.json` 有 `general` + `channels`）：
所有通道共用一份参数，当前只有 ch0 插了 ai 节点。

| 字段 | 默认 | 校验（违反 = 整份配置被拒，节点保持关闭） |
| --- | --- | --- |
| `enable` | `false` | bool；`false` = 纯透传（不装载模型、不碰 NPU） |
| `src_slot` | `"nv12"` | 非空字符串；上游帧槽位名 |
| `model` | `""` | `.rknn` 路径；`enable=true` 时**必须非空** |
| `input.width` / `height` | `640` | `64~1280` 且**必须 32 的倍数**（YOLOv8 stride=32，不是 32 倍数框会系统性偏移） |
| `input.fmt` | `"rgb888"` | 目前只支持 `rgb888` |
| `input.letterbox` | `true` | bool（P2 起生效；RGA 不会填边条，见 DESIGN_AI §8 坑 4） |
| `target_fps` | `8` | `1~120`；抽帧频率 |
| `conf_threshold` | `0.35` | `0.0~1.0` |
| `nms_threshold` | `0.45` | `0.0~1.0` |
| `max_det` | `20` | `1~300` |
| `class_filter` | `[0]` | 整数数组，每项 `0~999`；**空数组 = 不筛**（全 80 类，NMS 慢 ~10×） |
| `draw.enable` / `thickness` / `color` | `true` / `2` / `"0,255,0"` | 线宽 `1~20`；颜色写 `"r,g,b"` 或 `[r,g,b]`（各 `0~255`） |
| `report.enable` / `min_interval_ms` / `only_on_change` | `true` / `1000` / `true` | 间隔 `0~3600000` |
| `track.enable` / `iou_threshold` / `lost_ms` | `false` / `0.3` / `500` | bool / `0.05~0.95` / `50~5000`；**M2 跟踪补帧**，默认关（开了之后画框坐标 = 外推值，见 §6.5） |
| `track.max_predict_ms` / `min_hits` / `max_tracks` | `500` / `1` / `64` | `0~2000` / `1~10` / `1~256` |

`track` 默认 `enable=false` 是**故意的**：它改变画面上框的坐标（从"检测值"变成"外推值"），
属于必须显式开启的行为变化 —— 与 `draw` / `report` 同一条纪律（会改画面的开关不许靠默认值悄悄改）。

错误串带字段路径（形如 `ai.input: 宽高必须是 32 的倍数（YOLOv8 stride=32，当前 600x640）`），
由 `AiNode::ParseConfig()` 产出 —— 纯函数，不碰硬件、不起线程、不装载模型，
P4 的 `run_t11_ai.sh` 会像 T9 那样直接调它做断言。

---

## 3. P1 → P2 → P3 做了什么 / 还剩什么

| 项 | 状态 | 说明 |
| --- | --- | --- |
| 节点 + 四生命周期 + `run()` | ✅ P1 | — |
| 配置解析 / 校验（`ParseConfig`，18 个字段全查） | ✅ P1 | 纯函数，可独立单测 |
| 注册 `register_type("ai", …)` + `config/node.json` 插节点 | ✅ P1 | ch0 `vpss → ai → osd` |
| `FindRKNN.cmake` + `option(BUILD_AI_RKNN)`(默认 OFF) + **PRIVATE** 链接 | ✅ P1 | OFF 构建不 `DT_NEEDED librknnrt` |
| `AiEngine::init`：装载模型 + `rknn_query` 版本/IO + 输出配成 3 尺度 + 建输入 dma-buf | ✅ P1 实现 / **P2 成功路径实测** | 板端 `api 2.3.0 / drv 0.9.8`，模型 5,683,348 B |
| 输入 dma-buf 预填 letterbox 边条（114）+ `SYNC_TO_DEVICE` | ✅ P2 | RGA 不填边条（§8 坑 4），只覆盖中间那块 |
| 推理线程 + 深度 1 覆盖式队列（`submit` 真的投递了） | ✅ P2 | 旧请求被覆盖时立刻归还池块并计入 `dropped` |
| 池块的跨线程归还（`AiFrameRef` 回调） | ✅ P2 | RGA 一结束就还，**不跨 NPU 持有**（§5.4） |
| RGA 预处理（NV12→RGB888 + 落笔矩形 + `IM_SYNC`） | ✅ P2 | 实测 1.59–1.79 ms（1080p→640）；2026-12-07 起实现在 `src/platform/rga/`（`blit`），本目录只剩调用 |
| `DecodeYolov8`：sum 快速筛 → 类别取最大 → DFL 4×16 → 反 letterbox | ✅ P2 | bus.jpg 实测 4 person + 1 bus |
| `NodeProfiler` 接进 `run()`（`ai0` 段） | ✅ P2 | 实测 4~26 μs/帧 |
| 挂 `"ai"` 槽位（`set_ptr<AiResult*>`） | ✅ P2 | 每帧覆盖；`MemMeta` 负责析构 |
| **画框（Y 平面矩形边框）** | ✅ **P3** | `AiNode::DrawBoxes`，实测 `ai0=0.042 ms`/帧（含画框）；像素探针 17/17 |
| **`report.detect` 上行** | ✅ **P3** | 节点入队 → 媒体主循环 `publish_reports()` → `evs/v1/media/report/detect` |
| 热更（类似 `OsdParams`） | ❌ | 未排期（改 `config/ai.json` 需重启进程生效） |
| **抽帧调度：deadline 累加** | ✅ **P4** | `AiNode::ShouldSubmit`（纯函数）；旧的 `last=now` 在 30 fps 栅格上把 125 ms 量化成 133 ms → 7.5 fps，改后实跑 `run=80 / 10 s = 8.0 fps` |
| **`run_t11_ai.sh`（验收脚本）** | ✅ **P4** | 5 步：离线 101 项断言（配置/亮度/画框/调度/节点/**跟踪**）→ 构建开关 → 配置自检（含 `track` 12t/12u）→ 可选实跑（`draw>0`） |
| **跟踪补帧（M2-1）** | ✅ **M2-1** | `ai_track.cpp`：IOU 贪心关联 + 匀速外推；`track.enable` 默认 false；只影响画框、上报仍发检测原框（§6.5） |
| **320 输入** | ⚠️ 通路就绪 / 缺 320 模型 | 引擎以 `rknn INPUT_ATTR` 为准（`ai_engine.cpp:491`），`input.width=320` 的 32 倍数校验与 stride 自适应都已覆盖；**要真省一半 NPU 时间必须换 320 转出的 .rknn**（本机只有 640 模型） |

**P2 的两条关键设计决定**

1. **RGA 放推理线程，不放主链**（DESIGN_AI §5.4 的"硬化版"）：主链只比较时间戳、把
   `AiRequest{fd, AiFrameRef}` 塞进槽位，`ai0` 段因此稳定在 **个位数微秒**；若把 RGA 留在
   主链，1.73 ms 的平均值可接受、但**毛刺**会叠在既有的 40.5 ms 尖峰上（§5.6 唯一理由）。
2. **池块引用计数跨线程**：`submit()` 成功即转移所有权，推理线程 RGA 完成立刻
   `m_queue.release(block)`。这是"池子引用计数完整"这一事实的第一次生产用法 ——
   持有时间被限制在 RGA 那 1.8 ms 内，所以池子不会被抽干。

**P3 的三条关键设计决定**

1. **画框只写 Y 平面**：`draw.color` 折成一个亮度值（`RgbToY`，纯绿 → 149），U/V 保留原
   图像色度。这样不需要第二条 RGA 通路、也不需要 CPU 存一份 RGB，20 个框 ≈ 2.4 万字节
   `memset`。实测整节点 `ai0` 段仍 **0.042 ms**（DESIGN_AI §5.3 预算 0.1–0.2 ms）。
2. **上报不在节点里发**：`AiNode` 只把 `AiReport` 压进**有界队列**（32 条，满了丢最旧），
   由 `MediaCommandBridge::publish_reports()` 在媒体主循环取走 publish —— `src/comm/README.md`
   §5 的三条硬约束（收/发都不许在业务线程）。通道不可用时只计数丢弃，视频链路零影响。
3. **`only_on_change` 比较的是「数量 + 类别序列」**，不是坐标：8 fps 下同一个人的框每帧抖
   1–2 px，把坐标算进签名等于"每帧都变"，这个开关就退化成 always。要连续坐标就把
   `only_on_change` 设 `false`（届时由 `min_interval_ms` 当下限）。

---

## 4. 数据流、线程与所有权

```
AiNode::run()（每链 1 个线程）
  getBlock(100)
    ├─ !active_（未启用 / 引擎没起来）→ push_input_pipe + release   ← 零开销
    └─ active_ → ① 抽帧判断（时间戳，<1 μs）
                 ② 取源帧 fd + AiFrameRef（块 + 归还回调）
                 ③ AiEngine::submit(ch, AiRequest)  ← 深度 1 覆盖式；**成功即转移所有权**
                 ④ latest(ch) → set_ptr<AiResult>("ai")（P3 再加画框/上报）
                 ⑤ push_input_pipe + release（③ 成功的那一路不 release）
AiEngine 推理线程（进程级单例：1 个 rknn_context + 1 个线程）
  ① RGA：src fd → 输入 dma-buf（letterbox 只写中间那块）→ **立刻 frame.Release()**
  ② rknn_mem_sync(FROM_DEVICE) → inputs_set(UINT8) → rknn_run
  ③ outputs_get(int8) → DecodeYolov8 → outputs_release（严格配对）
  ④ latest[ch] = 结果（主链下一帧就能读到）
```

| 对象 | 谁分配 | 谁释放 | 要点 |
| --- | --- | --- | --- |
| 池块 `MemBlock` | `MemPool` | 主链 `m_queue.release(block)`，**或**推理线程经 `AiFrameRef` 归还 | `submit()` 返回 true = 所有权已转移，主链不得再 release；其余分支（抽帧/无源帧/提交失败）主链自己 release |
| NPU 输入内存 | `AiEngine::init` 一次 | `AiEngine::deinit` | fd 给 RGA 直写，不每帧分配 |
| NPU 输出 `rknn_output` | `rknn_outputs_get` | `rknn_outputs_release` **紧随其后** | 日志里 `out=get/release` 计数必须相等（120 s soak 实测 840/840） |
| `AiResult` | `new` 后 `set_ptr("ai", …)` | `MemMeta::clear()` / 同名覆盖 | 不能挂栈对象；同一裸指针只能挂一个槽位名 |

**为什么块要跨线程归还**：RGA 是"设备读源帧"，必须等它做完才能让池子回收这块内存；
而 RGA 只要 1.8 ms、推理要 15~17 ms，所以**归还点卡在 RGA 之后**（不是推理之后）。
反过来，如果主链提交完就 release，ViNode 可能立刻把这块写上新帧 —— RGA 会读到撕裂的画面
（这正是 DESIGN_AI §4.1 表里"RGA 先写进 NPU 内存，再 release 池块"那条）。

**引擎是进程级单例**：`init/deinit` 内部引用计数，多通道开 AI 时共享同一个
`rknn_context`（4 个 context 会让 NPU 内存 ×4，且 `rknn_run` 非线程安全）。

---

## 5. 构建与开关

```bash
# 默认（OFF）：AiNode 编译进去，但只有骨架透传；libpipeline_api.so 不 DT_NEEDED librknnrt
make reconfigure && make

# 打开 NPU 通路（rk3588）：pipeline_api **PRIVATE** 链 librknnrt + 定义 EVS_ENABLE_RKNN
# ★ 必须带 reconfigure：out/ 一旦 configure 过，`make` 只跑 cmake --build、不再 configure，
#   此时 CMAKE_FLAGS 会被**静默忽略**，编出来的还是 OFF 版（画面没有框的头号原因）
make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON" reconfigure && make media

# 核对当前构建到底带不带 NPU 通路（会打印 ON / OFF + 含义）
make info | grep BUILD_AI_RKNN
```

| 项 | 口径 |
| --- | --- |
| 依赖查找 | `cmake/FindRKNN.cmake`：只认 `install/<平台>/{include/rknn,lib}`（`NO_DEFAULT_PATH`），头 < 4 KB 视为占位空文件直接报错 |
| 链接位置 | `pipeline_api` **PRIVATE**（与 OSD 的 `librga`、帧池的 MPP 同一条纪律）：`evs_comm` / `evs_upgrade` 不会跟着加载 NPU 库 |
| 回滚 | `-DBUILD_AI_RKNN=OFF` 重新 configure，或直接把 `ai.enable` 置 false（两条互不依赖） |
| 依赖清单 | `install/rk3588/include/rknn/rknn_api.h`（v2.3.0，35 KB）+ `install/rk3588/lib/librknnrt.so`（7.0 MB）；模型放 `/opt/edgevision/models/`（与 `data_root` 一致，不进 A/B 槽位）；**本机验收时 `config/ai.json` 的 `model` 指向仓库内副本 `install/rk3588/model/yolov8n_rk3588.rknn`**（`/opt/edgevision` 是 root 所有） |

### 5.1 画面没有框？按这四步查（2026-12-06 实际踩过）

按顺序看**启动日志**，每一步都有唯一指纹，不用猜：

| # | 查什么 | 日志指纹 | 处理 |
| --- | --- | --- | --- |
| 1 | 构建有没有 NPU 通路 | `[ai0] AiEngine 初始化失败: 本构建未启用 RKNN（EVS_ENABLE_RKNN 未定义…）` → 紧接着 `[ai0] 引擎未就绪，本节点全程透传` | `make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON" reconfigure && make media`（**必须 reconfigure**），再 `make info \| grep BUILD_AI_RKNN` 确认 ON |
| 2 | 模型路径存在吗 | `[ai0] AiEngine 初始化失败: 模型文件读不到或为空: "<路径>"` | 改 `config/ai.json` 的 `model` 为**本机真实存在**的文件（`ls -l` 先确认） |
| 3 | 你是不是在看通道 … | 启动日志里只有 `ch0` 那条链路有 `ai0`（`vi0 -> vpss0 -> ai0 -> osd0 -> rtsp0`） | 只有 **ch0** 插了 ai 节点；看 `rtsp://<板端IP>:8550/live/ch0`，ch1~ch3 永远不会有框 |
| 4 | 框真的画了吗 | 运行几秒后 `[ai0] draw=<N> 帧`（`N>0` = 真的写过像素；`draw=0` = 结果为空或 `draw.enable=false`） | `draw=0` 且模型正常 → 画面里没人（`class_filter=[0]` 只算 person）；框细看不清 → 调大 `draw.thickness`（默认已从 2 提到 4，1080p 缩略图上 2 px 几乎看不见） |

> 一句话：**`ai` 节点任何前置条件缺失都只降级、不报错**（这是刻意的：AI 挂了不能拖死视频），
> 所以"没框"永远先看 `[ai0]` 那几行，而不是去看画面。

---

## 6. 验证（P2 实测，2026-12-06）

```bash
# 0) 模型就位（板端 /opt/edgevision 是 root 所有，验收用 install/ 下的副本，config 临时指过去）
curl -sSL -o install/rk3588/model/yolov8n_rk3588.rknn \
  'https://cdn.jsdelivr.net/gh/Qengineering/YoloV8-NPU@main/rk3588/yolov8n.rknn'   # 5,683,348 B
md5sum install/rk3588/model/yolov8n_rk3588.rknn    # 83a34f14f91062f6c9433aadc32a9f9d

# 1) 仓库外全链路探针（/tmp/p2_ai/ai_pipe_probe.cpp）：NV12 文件 → RGA → rknn → DFL 解码
#    bus.jpg（ultralytics 官方素材）转 1920x1080 NV12 喂进去，全 80 类、conf 0.35：
#      RGA 1080p→640 : status=1 avg=1.789 ms
#      inputs_set(UINT8)=0.633 ms  rknn_run=23.7 ms（首轮含冷启，稳定后 17 ms）
#      解码: cand=8400 sum_pass=60 kept=5 → 4×person(0.85~0.89) + 1×bus(0.86)，坐标与画面吻合
#    ⇒ 9 路输出的「通道数 + H/W 配对」「DFL 4×16」「sum 快速筛」三件事全部验证成立。

# 2) 默认构建（OFF）+ 四项回归
cmake --build out -j8                                  # 0 warning
./scripts/tests/run_t3_node_json.sh   # 116 PASS / 0 FAIL
./scripts/tests/run_t8_deps.sh        # 17 PASS（rknn 不进 common_api / evs_comm / evs_upgrade）
./scripts/tests/run_t9_osd.sh         # 256 PASS
# T5 的 test_builder 不在默认构建里；临时取消 src/main/CMakeLists.txt 的注释后：
#   ==== T5 builder 自检结果: passes=65 fails=0 skips=2 ====（随后立刻还原，该文件无改动）

# 3) ON 构建 + 4 路冒烟（ai enable=true，模型指向 install 副本）
cmake -S . -B /tmp/evs-ai-build -DBUILD_AI_RKNN=ON && cmake --build /tmp/evs-ai-build --target evs_media -j8
LD_LIBRARY_PATH=/tmp/evs-ai-build/lib:install/rk3588/lib timeout -s INT 120 \
  /tmp/evs-ai-build/bin/evs_media config/node.json
```

```
[ai0] 预处理后端: rga
[ai0] AiEngine 就绪: api_version: 2.3.0 (c949ad889d@2024-11-07T11:35:33), drv_version: 0.9.8
[ai] ch0 infer=15.9ms det=2 dropped=0 run=40  out=40/40   rga_fail=0 run_fail=0
...
[ai] ch0 infer=17.3ms det=2 dropped=0 run=840 out=840/840 rga_fail=0 run_fail=0   ← 120 s soak 末行
[print0] frame#1560 耗时(ms): vi0=8.220 ai0=0.007 osd0=0.002 rtsp0=8.734 rec0=0.001 | 实测=29.71fps
[MemManager] FreeMem: 释放 50 块 / 150 个槽位
[main] FreeMem 完成，进程正常退出
```

| 指标 | P2（`enable=true`） | P1 基线（`enable=false`） | 结论 |
| --- | --- | --- | --- |
| `ai0` 段（主链增量） | 3~12 μs | 不出现（未接 profiler） | 远低于 ≤0.5 ms 目标 |
| ch0 fps | 29.7~30.6 | 29.70~29.91 | 不掉 |
| ch1~3 fps | 23.82~24.09 | 23.82~24.09 | 不掉 |
| 线程数 | 29 | 28 | +1 = 推理线程 |
| 推理次数 / 取放配平 | 840 / **840:840** | — | `outputs_get` 无泄漏 |
| FreeMem 退出账 | 50 块 / **150 槽位** | 50 块 / 100 槽位 | 多的 50 = 每块的 `"ai"` 槽位 |
| RSS | 162~165 MB | 116.7 MB | 差值 = NPU ctx + 模型 + 输入 dma-buf（非泄漏：两次采样 162.2 → 164.8 MB，早期预热） |
| 推理耗时 | 14.5~17.3 ms | — | ≤25 ms 目标 |

### 6.1 四路 AI 压测（2026-12-06）

临时配置 `/tmp/ai4cfg/`（`config/` 的副本：ch1~3 的 `nodes[]` 里也插 `ai`、`enable=true`、
`model` 指 `install/rk3588/model/yolov8n_rk3588.rknn`、`class_filter=[]`），跑 120 s：

| 指标 | 单路（上表） | **四路** | 判定 |
| --- | --- | --- | --- |
| 全局推理次数 | 840 / 120 s（≈7.0 fps） | **3 760 / 120 s（31.3 ≈ 4×7.8）** | ✅ 四路都在推理 |
| 每路 `infer` | 15.9~17.3 ms | **15.3~18.5 ms** | ✅ 单 worker 串行、`dropped=0` |
| `dropped`/`rga_fail`/`run_fail` | 0/0/0 | **0/0/0** | ✅ 无背压、无降级 |
| `out` 取放配平 | 840/840 | **3760/3760** | ✅ 无 NPU 输出泄漏 |
| fps | ch0 29.7~30.6；ch1~3 23.8~24.1 | **ch0 29.48~30.60；ch1 23.96 / ch2 24.09 / ch3 23.82** | ✅ 不掉 |
| 线程数 | 29 | **32**（+3 = 新增三条链路各一个节点线程） | ✅ |
| RSS | 162~165 MB | **169.4 MB**（`VmRSS 173 464 kB`） | 增量 = 3 个 ViNode 的 FFmpeg 解码上下文 |
| AI 线程 | — | **nice=10、12.5 s CPU / 120 s ≈ 10% 单核** | ✅ 让出 CPU 给软解/编码生效 |
| 退出账 | 50 块 / 150 槽位 | **50 块 / 150 槽位** | ✅ 无残留 |

> ★ 日志里的 `run=` 是**全局**计数。判断"是不是每路都在推理"要看 **`run` 增速 ≈ 路数 × target_fps**
> （31.3 ≈ 4×7.8）与 `rga_fail=0`；只看"视频没花屏"是不够的 —— 第一版压测就是在
> 这两个数上抓到 B41（1024×576 的三路每帧 `参数越界`，只剩 ch0 在跑，视频完全正常）。

### 6.2 故障隔离（crash / hang，2026-12-06）

三层，全在 `ai_engine.cpp`（原理与取舍见 INTERVIEW §4.50）：

| 层 | 触发条件 | 行为 | 怎么确定性复现 |
| --- | --- | --- | --- |
| ① 异常兜底 | `ProcessOne()` 抛 C++ 异常（`bad_alloc` 等） | worker 内 `catch(...)`：本帧丢弃、`fail_exc+1`；池块靠**幂等** `AiFrameRef::Release()` 归还 | 代码路径，无注入钩子 |
| ② 熔断 | **连续** 50 帧失败（RGA/run/get/异常；8 fps ≈ 6.7 s） | `degraded=true`：清 pending（归还池块）与 latest、`submit()` 恒 false；节点打一条"已熔断"后转纯透传；**晚到的成功也不再发布** | `EVS_AI_FAULT=run` / `=rga` |
| ③ 看门狗 | 单帧处理 > 3 s 未返回（正常 16~20 ms、P99 26.8 ms） | `TripHang()`：**detach** 线程（不能 join —— join 会把媒体线程一起冻住）+ 熔断；**ctx 有意不销毁**（线程可能复活，销毁 = UAF），`deinit` 打一行说明 | `EVS_AI_FAULT=hang:8000` |

**实测**（四路配置，各 30~40 s）：`run` 注入在第 **50** 帧熔断、四路各一条"引擎拒绝提交（已熔断…）"；
`hang:8000` 在 **3007 ms** 触发看门狗；三种注入下 **fps 全部不掉**，退出账
`FreeMem 50 块 / 100 槽位`（从头到尾没发布过结果 ⇒ 没有 `"ai"` 槽位）且 `[main] FreeMem 完成，进程正常退出`。

**边界（别指望它做更多）**：`SIGSEGV` / `abort` / `std::terminate` 属**进程级**崩溃，同进程内无法
隔离（信号处理器里 `siglongjmp` 是 UB）→ 靠 `crash_handler` 抓 core + systemd 重启；
要"AI 崩了视频一秒不断"只能拆进程（DESIGN_AI §3.5 形态 D，本期不做）。

**未验证 / 已知限制**

1. **抽帧实际 7.5 fps 而非 8**：只能在"帧到达时"判断，125 ms 间隔在 30 fps 的 33.3 ms 帧栅格上
   落成 133 ms（-6%）；加 10% 容差（`interval - interval/10`）前实测 **7.0 fps**、加之后 **7.5 fps**。
   验收口径「8 fps × 20 s ≈ 160 ± 10%」应理解为 **150 左右**；要精确 8 fps 需按"下一帧应到时刻"调度（P4）。
2. **多路已压测（见 §6.1），但只到 4 路 / 120 s**：单 worker 串行推理在 4 路 × 8 fps 下
   `dropped=0`；>4 路或 30 min 长稳未做。
3. **crash 隔离已做三层（见 §6.2），但不含 SEGV**：`SIGSEGV` / `abort` 属进程级，
   同进程内无法隔离，靠 `crash_handler` + 重启兜底。
4. `imquantize` / `rga_buffer_t.nn` **不能用**（RK3588 只有 RGA3）：int8 的 `-128` 偏移只能由
   `rknn_inputs_set(UINT8)`（实测 0.22~0.63 ms/次）承担，别在 platform 的 RGA 后端里加这条路
   （`src/platform/rga/rockchip_rga.cpp` 只做 blit 两个原语）。
5. **RGA 分核不做**（P2 实测）：`imconfig` 是线程级，但强制单核把 4 线程吞吐从 5873 job/s
   砍到 653（9×），默认调度已经是双核并行（详见 DESIGN_AI §5.6 R2 与 TESTLOG §5.67）。
6. **模型是社区转换版**（Qengineering，v2.3.0 导出）：上线前应用自己的 x86 + toolkit2 重转一次
   并核对 9 路输出布局不变（DESIGN_AI §11 Q8）。

### 6.3 画框 + `report.detect` 上报（P3，2026-12-06）

**画框**（`AiNode::DrawBoxes`，只写 NV12 的 Y 平面）

| 验证 | 做法 | 结果 |
| --- | --- | --- |
| 像素级 | 仓库外探针 `/tmp/p3_draw_probe.cpp`：`BindMemory` 一帧 NV12，直接调 `DrawBoxes` | **17/17 PASS**：四角 / 上下边 2 行 / 左右边 2 列 / 框内未改 / 框外未改 / 越界裁剪 / 帧外 0 像素 / 8×8 小框线宽被夹到 ≤4（写入 64 px，不糊成实心）/ 非 NV12 返回 0 / 空框返回 0 |
| 主链成本 | `[print0] ai0=` 段（含画框） | **0.042 ms/帧**（P2 时 4~26 μs；画框增量约 10~30 μs） |
| 真的画进画面 | 把 `draw` 临时改成 `thickness=20 / color="255,255,255"`（Y=255），ffmpeg 抓 RTSP 帧后统计「连续 ≥100 像素且亮度 ≥240」的行块 | 抓到 **20 行连续亮块**，起止与上报框坐标吻合（实测 x≈338 长 955 / x=1273 长 397，对应上报的 `x=323,w=972` / `x=1252,w=421`）→ 框确实经 `push` 编码进了 RTSP |
| 关掉就不画 | 同配置 `draw.enable=false`（A/B 两组跑同一个二进制） | `[ai0] draw=0 帧`（P3 之前的行为）；B 组仍正常出帧与上报 |

**上报**（节点入队 → 主循环 publish）

* 主题：`evs/v1/media/report/detect`（`media.json` 的 `reports[]` 新增 `0x01A6 kReportDetect`，
  suffix `detect` / **qos 0** / **retain 0**，由 `MediaReportTopic()` + `ReportSpec` 提供，
  不手写字符串也不手写数字）。
* 报文（信封与回执同构；`action` 只编编号）：
  ```json
  {"v":1,"component":"media","action":422,"ts":1796551769700,
   "msg":{"ch":0,"w":1920,"h":1080,"frame_ts":1796551769628,"infer_ms":15.4,"dropped":0,
          "boxes":[{"cls":62,"score":0.589,"x":209,"y":287,"w":1060,"h":773}]}}
  ```
  `ts` 是**墙钟** epoch ms（= 发布时刻），`frame_ts` 是结果对应帧的采集时间 —— 两者差
  1~3 帧（抽帧 + 推理），下游算端到端延迟就用这一对。**两个字段同一时间基准**：
  早期实现里 `ts` 误用了 `steady_clock`（开机毫秒），与 `frame_ts` 差三个数量级，
  已改（见 INTERVIEW §4.51）。
* 节流：`report.min_interval_ms` 是**下限**；`only_on_change` 比较「数量 + 类别序列」。
  实测 16 s：`上报入队 13 条 / 丢弃 0 / 报文 36 条`（四路，ch1~3 无框时 ch 各 1 条 + 变化时的更新）。
* 通道不可用（`EVS_MEDIA_COMM=0` 或 broker 没起）：只计数丢弃，视频链路照跑
  （`[media/comm] 上报 detect 丢弃（命令通道未启用）：累计 N 条` 只打一条）。

### 6.4 P4 硬化（2026-12-06）：抽帧不再漂 + 验收脚本落地

**① 抽帧漂移（真 bug，D8 断言可复现）**

旧判据是 `now - last_submit >= 0.9 * interval`，每次提交都 `last = now`：

| 口径 | 30 fps 栅格（33.3 ms）下 target_fps=8 | 20 s 提交次数 |
| --- | --- | --- |
| 旧（`last = now` + 10% 容差） | 每次都被量化到 133 ms | **150（7.5 fps）** |
| 新（`next_due += interval`） | 单次在 100/133 之间跳，长期平均 125 ms | **160（8.0 fps）** |

`AiNode::ShouldSubmit(now_us, interval_us, &next_due_us)` 是纯函数（`module_ai.cpp` 顶部），
`run()` 每帧只调一次；`next_due` 落后超过一个间隔（长时间没帧 / 引擎连续拒绝）时**重新对齐**
而不是补跑 —— 补跑会把 NPU 瞬间打满、队列（深度 1）也挡不住。
`test_ai` 的 D7/D8 用同一段 600 帧栅格同时跑新旧两套算法，把"改之前 7.5 / 改之后 8.0"变成断言。

实跑证据（`run_t11_ai.sh --run 10`，ch0 = `build/file/test1.mp4`）：
`[ai] ch0 infer=21.0ms det=0 dropped=0 run=80 out=80/80` → **80 次 / 10 s = 8.0 fps**。

**② `scripts/tests/run_t11_ai.sh`（5 步）**

| 步 | 内容 | 需要硬件 |
| --- | --- | --- |
| 1 | `cmake --build --target test_ai`（链接 `pipeline_api`，复用同一份实现） | 否 |
| 2 | `test_ai` 101 项断言：A 配置 40 · B 亮度 6 · C 画框 15 · D 抽帧 11 · E 节点 8 · **F 跟踪 21** | 否 |
| 3 | 构建开关：`BUILD_AI_RKNN` ↔ `libpipeline_api.so` 的 `librknnrt` 必须一致；`common_api` / `evs_comm` 不许带 | 否（静态检查） |
| 4 | `config/ai.json` / `node.json` 自检：JSON、32 倍数、只有 ch0 挂 ai、参数走 `include` | 否 |
| 5 | （`--run [秒]`）实跑：`AiEngine 就绪` + 实测算出的 fps + `[ai0] draw=N>0` | **是**（rk3588 + 模型） |

第 5 步默认**自动生成确定性配置**（`/tmp/t11_cfg`：ch0 换成 `build/file/test1.mp4`、1024x576@24），
否则摄像头画面里没人时 `det=0`、画框断言只能 SKIP —— 等于没验证。

**③ 320 输入：通路就绪，缺模型**

引擎 `init` 里 `impl_->cfg.input.width = in_w;`（`ai_engine.cpp:491`，注释「以模型为准」），
stride 也是 `in_w / grid_w` 自适应（80 格→8 / 40→16 / 20→32）。所以：

* 配置写 `320x320` **不会**出错（`ParseConfig` 已断言 A12 通过），但**也不会变快** —— RGA 仍按
  模型的 640 出图；
* 真要省一半 NPU 时间（≈17 ms → ≈6 ms）必须换 **320 转出的 .rknn**（`input.width` 与模型一致）；
* 本机 `install/rk3588/model/` 只有 640 模型，板上也没有 rknn-toolkit2 → 该项保持"通路就绪/缺模型"。

### 6.5 M2 跟踪补帧（2026-12-06）：8 fps 检测 → 30 fps 画框

**① 要解决的是观感，不是精度**

抽帧 8 fps（125 ms 一拍）+ 画面 30 fps（33 ms 一帧）。P3 的画法是"每帧把**上一次**的框原样画上去"：

| 时刻 | 检测结果 | P3 画出来的框 |
| --- | --- | --- |
| t=0 | 人在 x=100 | x=100 |
| t=33 / 66 / 99 | （没有新结果） | x=100 / x=100 / x=100 —— **原地粘住** |
| t=125 | 人在 x=125 | x=125 —— **突然跳 25 px** |

录像里看到的就是"框一顿一顿"。人眼对 3 帧的静止非常敏感，这就是 M1 留的那条尾巴。

**② 做法（`ai_track.{h,cpp}`，纯 CPU、零依赖、可单测）**

`TrackManager` = **SORT 的最简形态**：

* `Update(dets, ts_ms)`：只在**新结果**（8 fps）时调用。同类别 + IOU ≥ `iou_threshold` 的检测与轨迹按
  IOU 降序贪心配对（NMS 输出顺序不稳定，靠排序而不是靠下标对应）→ 配对上的更新位置/命中数，
  并用 `(新中心 − 旧中心) / 真实帧时间差` 更新速度（EMA，α=0.6）；配不上的检测建新轨迹，
  配不上的轨迹 `misses++`，静默超过 `lost_ms` 才删除。
* `Predict(now_ms)`：**每帧**调用一次，把每条轨迹按 `now_ms − last_seen` 匀速外推。
  位移上限 `max_predict_ms`（默认 500）—— 目标离开画面后框会停在 `last + v×500`，不会飞出去。

于是 30 fps 下框每帧都在动，漏检 1~4 拍也还在动（这是"补帧"真正的价值：轻微漏检不再闪一下）。

**③ 为什么不叫 ByteTrack（诚实记录）**

ByteTrack 的两大件在这里都用不上：卡尔曼滤波（8 维 + 协方差传播）与低分框二次关联。
`max_det=20` ⇒ 一次关联最多 20×64 = 1280 次 IOU（实际 `max_tracks` 通常远小于 64），
实测是 μs 级、比矩阵运算更便宜，且**不需要引入 Eigen**（硬约束 2：不许加 `install/` 外的库）；
低分框二次关联的价值是"遮挡后接上轨迹 ID"，而我们只在**画框**上用轨迹（上报发的仍是检测原框），
接不上最坏丢一帧框。所以文档、注释、日志一律写"跟踪补帧"。

**④ 行为差异（开关两条路径）**

| `track.enable` | 画出来的框 | 上报的框 | 主链开销 |
| --- | --- | --- | --- |
| `false`（默认 / P3 口径） | 上一次检测的原坐标 | 检测原坐标 | 无（不进 `Update`/`Predict`） |
| `true` | **外推坐标**（可能比检测值超前 ≤ `max_predict_ms`） | **仍发检测原坐标** | 8 fps 一次关联 + 30 fps 一次外推（μs 级） |

为什么上报不发外推框：上报语义是"这一刻检测到了什么"，发猜出来的坐标会让下游无法区分
实测值与预测值；要连续轨迹是下游的跟踪问题，不该由检测节点替他猜。

**⑤ 诊断与验收**

* 配置：`"track": { "enable": true, "iou_threshold": 0.3, "lost_ms": 500,
  "max_predict_ms": 500, "min_hits": 1, "max_tracks": 64 }`（全字段见 §2）；
* 启动日志：`[ai0] 跟踪补帧: 开（iou>=0.3 lost=500ms predict<=500ms min_hits=1 max=64）`；
* 周期日志：`[ai0] draw=N 帧(轨迹 K) 上报入队=M 条（...） 轨迹=J`
  —— `N` 累计画框帧数、`K` 其中**用外推轨迹画的**帧数（K>0 才证明补帧真的在工作，
  `draw>0` 也可能是退回原框画的）、`J` 当前轨迹数（含正在外推的）；
* 离线断言：`test_ai` F1~F21（IOU 数值 / 建轨迹 / ID 稳定 / 外推数值 / 上限截断 /
  类别不关联 / lost 保留与删除 / 漏检仍外推 / min_hits / max_tracks / 顺序颠倒 ID 不变 /
  `SelectDrawBoxes` 两条路径 / Reset·SetCfg）。

---

## 7. 改这个模块时必读

- **`rknn_api.h` 只能出现在 `ai_engine.cpp`**：头文件里一旦漏出 `rknn_*` 类型，
  `evs_comm` 之类不跑 AI 的目标也会被逼着加 include 路径（这正是 pimpl 存在的理由）。
- **每个 `rknn_outputs_get` 后面必须跟 `rknn_outputs_release`**（DESIGN_AI §8 坑 3）。
- **输出缓冲按 `size_with_stride` 分配**（`[1,1,80,80]` 是 6400 vs 102400，差 16×），
  或者干脆用 `rknn_outputs_get()` 让 runtime 自己管（DESIGN_AI §8 坑 8）。
- **`rknn_create_mem` 是 cacheable**：CPU 写完要 `RKNN_MEMORY_SYNC_TO_DEVICE`，
  设备写完 CPU 读要 `..._FROM_DEVICE`，否则读到陈旧值（DESIGN_AI §8 坑 7）。
- **不要在推理线程里 publish MQTT**：上报一律入队，由媒体主循环 `drain()` 发
  （`src/comm/README.md` §5 三条硬约束）。
- **画框只写 Y 平面，且必须夹线宽**：`thickness` 超过框宽/高一半会把边框糊成实心块
  （`DrawBoxes` 里已夹）；要染成真正的彩色得写 U/V，那属于另一套方案（DESIGN_AI §6.1 M2）。
- **跟踪补帧只影响画框，不许影响上报**：`SelectDrawBoxes()` 在 `track.enable=true` 时返回**外推坐标**，
  而 `maybe_queue_report()` 永远拿 `latest->boxes`（检测原框）。两者混用 = 下游拿到猜出来的位置
  却以为是实测值（README §6.5 ④）。同理 `Update()` 的 `ts_ms` 必须传**帧采集时间**
  （`FrameBuffer::timestamp_ms`），传 `now_us/1000` 会让速度被处理延迟污染。
- **上报的两个时间戳不许混基准**：信封 `ts` 是墙钟 epoch ms（`NowEpochMs`），
  `msg.frame_ts` 是帧采集时间（也是 epoch ms）。`NowMs()` 是 `steady_clock`，只用于进程内
  超时/退避比较 —— 拿它填 `ts` 会让下游拿到的两个字段差三个数量级（曾踩过，INTERVIEW §4.51）。
- **上报队列是有界的（32 条，丢最旧）**：`drain_reports()` 只能在**主循环**调用，
  在节点线程里自己 drain 会拿到半截状态；主循环停摆时队列满 → 计数丢最旧，不会无界涨内存。
- 改配置校验 → 记得同步 §2 的表格；改位置（谁在谁前面）→ 同步 T3/T5 的断言。
- **改熔断/看门狗阈值（`kMaxFailStreak=50`、`kHangTimeoutUs=3 s`）前先想清楚代价**：
  熔断太敏感（比如 3 帧）会把一次 RGA 抖动判成"设备坏了"；太钝（比如 500 帧）等于日志刷爆才停。
  看门狗阈值必须远大于 P99（26.8 ms），否则正常慢帧会被当成卡死、白白泄漏一个 ctx。
- **熔断/看门狗路径必须能确定性回归**：`EVS_AI_FAULT=rga|run|hang:<ms>` 三个钩子
  （只在 `init()` 读一次 `getenv`，默认不设 ⇒ 生产行为完全不变）。改这块代码后至少跑一遍
  `EVS_AI_FAULT=run`（熔断）与 `EVS_AI_FAULT=hang:8000`（看门狗），看退出账是否仍为
  `FreeMem 50 块 / 100 槽位` 且 `[main] FreeMem 完成，进程正常退出`。
- **熔断之后不能发布结果**：`ProcessOne()` 末尾的 `if (!impl->degraded)` 是必须的 ——
  被看门狗放弃的线程可能晚几秒跑完并"成功"，一旦写回 `latest`，下游就会拿着冻结结果一直画。

