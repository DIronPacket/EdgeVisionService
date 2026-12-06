# src/common/profiler —— 每帧每节点耗时统计（header-only）

> 定位：回答"这一帧在哪个节点上花了多少毫秒"。
> 两个头文件、零 `.cpp`、零第三方依赖；统计结构挂在块的槽位上，随块在节点间流动。
> 谁打印：`PrintNode`（[../../pipeline/module_print/README.md](../../pipeline/module_print/README.md)）。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `node_profiler.h` | 198 | `StageCost` / `NodeProfiler`（一帧最多 8 个阶段）· `now_us()` · `kProfilerSlot` |
| `block_profiler.h` | 54 | `get_profiler(block)`（从槽位取）· `NodeCostScope`（RAII：构造 begin / 析构 end） |

## 2. 数据模型

```text
MemBlock ──▶ MemMeta ──槽位 "profiler"──▶ NodeProfiler
                                            ├── StageCost[0]  name="vi"    begin/end(us)
                                            ├── StageCost[1]  name="push"  begin/end(us)
                                            └── …
```

- 每个块一个 `NodeProfiler`，由 `MemManager::MemInit()` 在**建池时**挂上（不是节点自己 new）。
- `MemBlock::reset()`（块回池时）会调 `NodeProfiler::reset()`，所以下一帧从零开始。
- 常量：`kMaxStages = 8`（超出的阶段丢弃并在报表里注明）、`kStageNameLen = 32`。

## 3. 实现要点

1. **时间基准** `steady_clock`，不是 `system_clock`：NTP 校时会让墙上时钟跳变，耗时会算成负数。
2. **不加锁**：块在同一时刻只属于一个节点（节点间通过带锁的队列交接），所以在热路径上
   （每帧每节点 `begin` + `end` 两次调用）省掉锁开销。
3. **同名阶段复用**：同一帧内同节点被处理两次时，`begin(name)` 覆盖开始时间而不是新增一条。
4. **`busy_us()` vs `span_us()`**：
   - `busy_us()` = 各节点耗时之和（真实计算开销）；
   - `span_us()` = 首个 begin → 最后一个 end（**含节点间排队时间**）。
   两者差值大 ⇒ 瓶颈在下游消费慢，而不是某个节点算得慢。
5. **帧率不在本类算**：`report(frame_no, fps)` 的 `fps` 由调用方传；`fps < 0` 就不输出该段。
   原因：帧率是"整条流水线的产出速率"，只有末端节点知道。

## 4. 两种用法

```cpp
#include "block_profiler.h"

// 用法 A：显式配对（能精确排除 sleep / 等待）
profile::NodeProfiler *p = profile::get_profiler(block);
if (p) p->begin("push");
/* … 处理 … */
if (p) p->end("push");

// 用法 B：RAII（推荐，提前 return 也不会漏掉结束时间戳）
profile::NodeCostScope scope(profile::get_profiler(block), "push");
```

> ⚠ `NodeCostScope` 的作用域里**不要包含等待下一帧的 sleep**——那会把空闲时间算成节点耗时。
> 这种场景用显式 `begin`/`end` 把 sleep 排除在外。

## 5. 报表格式

```text
frame#300 耗时(ms): vi=5.120 push=12.480 print=running | 节点合计=17.600 首尾跨度=21.300 | 实测=24.00fps
```

- 只列已结束的节点，未结束的标 `running`（打印节点自己就是这样，它有意不统计自身）；
- 缺 `"profiler"` 槽位时 `get_profiler()` 返回 `nullptr`，节点应只告警一次而不是每帧刷屏。

## 6. 已知限制

1. 超过 8 个节点/阶段的链路会被截断（报表末尾有 `[节点数超过 8…]` 提示）。
2. 只有"开始/结束"两个时间点，**没有**采样、没有直方图、没有 P99 —— 需要更细的分析请用 `perf`。
3. 统计只在**进程内**：跨进程（media / comm / upgrade）没有聚合。
