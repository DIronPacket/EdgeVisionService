# src/pipeline/ —— 流水线框架（`pipeline_api`）

> 定位：把"配置里的 `pipelines[]`"变成"跑起来的节点链"。本目录只有**框架**，
> 具体节点在同级 `module_*/` 子目录里。
> 装配顺序、拓扑规则、块所有权是三条不能猜的东西，本文 §3–§5 就是它们。
> 上层编排（读配置 → 建池 → build → start）在 [../main/media/README.md](../main/media/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `pipeline_node.h` / `.cpp` | 51 / 42 | 节点基类：生命周期纯虚函数 + 队列 + 上下游连线 + 块推送 |
| `node_factory.h` / `.cpp` | 72 / 123 | type 字符串 → 节点实例（集中注册表；未知 type 返回 `nullptr`） |
| `pipeline_builder.h` / `.cpp` | 111 / 241 | 配置 → 已连线链路；拓扑校验 R1–R5；`start_all` / `stop_all` |
| `encoded_packet.h` | 70 | `EncodedPacket`（一帧 Annex-B 码流）+ `AnnexBHasIdr()`（切段判据） |
| `module_vi/` | — | 采集源节点 → [README](module_vi/README.md) |
| `module_vpss/` | — | 图像处理（转码/叠加）→ [README](module_vpss/README.md) |
| `module_osd/` | — | 声明式叠加 → [README](module_osd/README.md) |
| `module_ai/` | — | AI 检测（RKNN）→ [README](module_ai/README.md) |
| `module_push/` | — | 编码 + RTSP 推流 → [README](module_push/README.md) |
| `module_record/` | — | 录像（fMP4 / ES / NV12）→ [README](module_record/README.md) |
| `module_print/` | — | 耗时统计终点 → [README](module_print/README.md) |

## 2. 节点基类（每个节点都有这四件事）

```cpp
class PipelineNode {
  virtual void create(int channel_id, const std::string &name) = 0; // 起名 + InitQueue
  virtual void set_data(const char *config) = 0;                    // 解析自己那一段 JSON
  virtual void start() = 0;   // 起线程
  virtual void stop()  = 0;   // 停线程 + join
  void link_to(PipelineNode *next);      // 连线（写 next_nodes_ / parent_nodes_）
  void push_input_pipe(pool::MemBlock*); // 把块推给下游队列
  virtual bool wants_encoded_packet() const { return false; } // 下游要不要编码包
};
```

**线程模型**：每个节点自己 `std::thread thread_` + `std::atomic<bool> running_`，
`run()` 里 `while (running_) { block = m_queue.getBlock(); …处理…; push_input_pipe(block); }`。
节点之间**不互相调用函数**，只通过 `MemQueue` 交接块 —— 队列就是并发边界。

**`push_data()` 推的是同一个 `MemBlock*`**（不拷贝）。因此"一个节点挂两个下游"意味着
**两个下游共享同一块内存**（谁改谁影响另一个），fan-out 的正确语义尚未设计
（见 `docs/STATUS.md` §4.2 #24）。要并联请各自从上游分出独立链路。

## 3. 装配顺序（`PipelineBuilder::build_one`，**不能换序**）

```text
1. NodeFactory::create(type)         造对象（未知 type → 失败，返回 nullptr）
2. node->create(channel, name)       建队列（队列名 = name + channel）
3. node->set_data(config_json)       灌自己那一段配置（**必须早于 start()**：
                                     PushNode 靠它决定端口/app/分辨率，ViNode 靠它决定源）
4. prev->link_to(next)               按配置里 nodes 的顺序连线
5. start_all() / stop_all()          启动停止，main 不直接碰节点
```

`build_all()` 的容错策略是 **N3：单链失败不影响其他链** —— 失败那条链把已建节点析构 +
解连线，其余照跑；`built_count()` / `skipped_count()` / `failed_count()` 供日志统计。

## 4. 拓扑规则 R1–R5（`check_order()`，违反 → 该链拒绝）

| 规则 | 内容 |
| --- | --- |
| R1 | `nodes` 至少 2 个（一个节点连不成"源 → 终点"） |
| R2 | 首个节点必须是源节点（`vi`） |
| R3 | 末个节点必须是终点节点（`push` / `print` / `record`） |
| R4 | 源节点只能出现在首位 |
| R5 | `print` 只能出现在末位（它负责把块还回池里） |

这些规则**不在** `NodeConfigManager` 里（它只管单节点字段合法性），因为它们是**跨节点**的。
新增节点类型时：源节点改 `is_source_type()`，终点节点改 `is_sink_type()`。

## 5. 启动 / 停止顺序

- `start_all()`：**逐链逆序**（终点先起、源头最后）。源开始产帧时，下游线程与队列已就绪，
  避免启动瞬间队列堆块。
- `stop_all()`：**逐链正序**（源头先停、终点最后）。先掐断入口，再让下游把队列里已到的块处理完。

## 6. 块的生命周期（谁 new、谁 release）

```text
ViNode     m_queue.getBlock()  ← OWNER 队列（块来自 MemPool::free_list_）
           capture->read_frame() 写进块的 "nv12" 槽位
           push_input_pipe(block)
中间节点    从自己的 USER 队列 getBlock()，在**同一个块**上加自己的槽位（如 "vpss_out" / "encoded"）
           任何失败分支都必须 m_queue.release(block)
终点节点    PrintNode / RecordNode 读完 → release(block) → 块回 free_list_ 并 reset()
```

**红线**：`getBlock()` / `acquire()` 之后的每一条 `return` / `continue` 都必须配 `release()`。
少了这一句的现象是"跑一会儿就卡在 `getBlock` 超时"（池里没空块了）。

## 7. 加一个新节点

1. 新建 `module_xxx/module_xxx.{h,cpp}`（**目录与源文件同名**，这是全仓约定）；
2. 继承 `PipelineNode`，实现 `create/set_data/start/stop` + 私有 `run()`；
3. `node_factory.cpp` 的 `register_builtin()` 加一行 `register_type("xxx", &CreateXxx)`；
4. 若它是源/终点，改 `pipeline_builder.cpp` 的 `is_source_type()` / `is_sink_type()`；
5. `pipeline/CMakeLists.txt` 加源文件；配置里写 `"type": "xxx"`；
6. 按 HANDOFF §2.4 检查内存池与队列约定，然后写测试（`scripts/tests/run_t*.sh`）。

## 8. 已知限制

1. 节点类在**全局命名空间**（历史遗留），只有配置模型在 `evs::config`。新代码沿用现有文件风格。
2. 没有运行时重连 / 动态改拓扑：改 `nodes` 必须重启进程；运行期只能改节点内部参数（如 OSD 热更）。
3. `link_to()` 会 `printf` 一行 `src:… dst:…`（历史调试输出，未收进日志级别控制）。
