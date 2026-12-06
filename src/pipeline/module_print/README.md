# src/pipeline/module_print —— 耗时统计终点节点（`PrintNode`）

> 定位：流水线**终点**。读块上的 `profile::NodeProfiler` → 周期性打印报表 → **把块还给内存池**。
> 它是"块的最后一个使用者"，`release()` 就在这里发生（除 `record` 作终点的情况）。
> 统计结构的产生见 [../../common/profiler/README.md](../../common/profiler/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_print.h` | 60 | `PrintNode` 声明 + 打印配置 + fps 窗口状态 |
| `module_print.cpp` | 147 | `run()`：取 profiler → 算窗口 fps → 打印 → `release(block)` |

## 2. 功能

- 每 `interval` 帧输出一行（默认 30；`1` = 逐帧）：

```text
frame#300 耗时(ms): vi=5.120 push=12.480 | 节点合计=17.600 首尾跨度=21.300 | 实测=24.00fps
```

- **实测 fps** 的口径：**上一行报表到本行报表**之间的 `帧数 / 墙钟时长`，即这段窗口的平均产出速率
  （第一行从首帧算起，等价于累计平均）。用 `steady_clock`，与各节点耗时同一基准。
- 自身不参与耗时统计：它不做数据处理，打印时自身还没结束，记进去只会多一条 `running`。

## 3. 配置

```json
"print": { "enable": true, "interval": 30 }
```

缺省也能工作（`enable=true` / `interval=30`），所以老的 `push.json` 不带这一段也不会报错。

## 4. 实现要点

1. **必须 `release(block)`**：这是链路终点唯一的归还点；漏了等于每帧泄漏一块，
   池耗尽后源头会卡在 `getBlock` 超时。
2. **缺 profiler 只告警一次**（`warned_no_profiler_`）：块上没有 `"profiler"` 槽位通常意味着
   `MemInit` 没跑或块不是从池里来的，逐帧刷日志没有意义。
3. **fps 窗口初始化的判据是 `fps_last_frame_ == 0`**：首帧到达时初始化窗口起点，
   之后每行报表推进一次窗口。

## 5. 已知限制

1. 只打印到 `std::cout`，没有落文件 / 上报（日志重定向靠启动脚本或 systemd）。
2. `interval` 是**帧数**不是秒数：帧率低时两行报表的间隔会变长。
3. 报表行数上限受 `profile::kMaxStages`（8）限制，超过的阶段不会出现在报表里。
