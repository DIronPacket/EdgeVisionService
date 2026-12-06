# src/common/MemManager —— 帧内存池（`frame_pool_api`）

> 定位：**进程级**的帧块池。源节点从池里拿空块 → 写帧 → 沿队列传给下游 → 终点节点归还。
> 一句话模型：**块是载体，槽位是数据，队名是节点名**。
> 红线：`acquire()` / `getBlock()` 之后的**所有**失败分支都必须 `release()`（HANDOFF §2 第 5 条）。
> 池与流水线的关系见 [../../pipeline/README.md](../../pipeline/README.md) §3。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `MemPool.h` | 149 | `MemBlock`（块 + owner/user 引用计数）· `MemQueue`（块队列）· `MemPool`（单例：空闲链表 + 队名注册表） |
| `MemPool.cpp` | 219 | 队列与块的实现：`InitQueue` / `getBlock` / `pushFrame` / `release` / `registerQueue` / `acquire` |
| `MemMeta.h` | 180 | 块的"附加数据池"：**槽位 KV**（`set_ptr` / `data<T>` / `has` / `clear`） |
| `MemManager.h` | 31 | `MemManager` 单例：`addImgConfig` / `MemInit(size)` / `FreeMem()` |
| `MemManager.cpp` | 85 | 建池（每块挂初始帧 + profiler 槽位）与整体回收 |
| `media_define.h` | 6 | 媒体侧的小常量 |

编译归属：本目录的实现编进 **`frame_pool_api`**（唯一带 MPP 的公共库），头文件仍由 `common_api`
PUBLIC 暴露。原因见 [../README.md](../README.md) §1。

## 2. 三个类怎么配合

```text
MemPool（单例）
 ├── free_list_           空闲 MemBlock 链表（源节点 acquire 的地方）
 ├── all_blocks_          只读的全体块（不需要锁）
 └── queueMap_  队名 → MemQueue*（registerQueue 时登记）

MemBlock  ──▶ MemMeta（槽位 KV：本例里是 "nv12" 的 FrameBuffer*、"profiler" 的 NodeProfiler*）
          └─ owner / user_cnt / user_list（谁在用这块，用于释放判定）
```

- **两种队列**（`QueueType`）：`OWNER` 给源节点（块来自全局池），`USER` 给下游节点
  （块来自上游）。名字决定身份，节点里 `m_queue.InitQueue(name, depth, type)` 一次成型。
- **队列深度**：`InitQueue(name, size)` 的 `size` 是队列上限，满了 `pushFrame` 会失败/丢最旧
  （按实现走背压），所以 `global.pool.queue_depth` 不是装饰参数。
- **归还语义**：`release(block)` 把块的 user 计数减一，归零后 `pushBlock` 回 `free_list_`
  并 `MemBlock::reset()`（清 profiler，清节点自建的临时槽位）。

## 3. `MemInit` 到底做了什么

```cpp
MemManager::getInstance().MemInit(50);   // 建议值：global.pool.blocks
```

1. 取 `pool::MemPool` 单例；
2. 循环 `size` 次：`new MemMeta` → 按 `imgMap`（默认 `1920x1080 NV12` 名 `"nv12"`）为每块
   `new FrameBuffer` 并 `Allocate()`；**只走 `Allocate()`，绝不再跟一句 `BindMemory()`**
   （两处都记所有权 = 将来 `Release()` 变空操作，这是历史 P0-9 的老路）；
3. 每块再挂一个 `profile::NodeProfiler`（槽位名 `"profiler"`）；
4. `pool.addBuffer(meta)` 把块加进池。

`FreeMem()`（进程退出时调一次）：把池里剩余块逐个取出 → `MemMeta::clear()` 统一释放
**所有槽位**（含节点后来挂上去的，如 vpss 的 `vpss_out`）→ 删 `MemMeta` 与 `MemBlock` →
最后 `pool::FrameMemDeinit()` 真正把 MPP 缓冲组还给系统。

> 为什么不能按 `imgMap` 点名遍历释放：那样只回收 `MemInit` 自己登记的槽位，
> 节点后挂的全部漏掉（历史 P0-11）。

## 4. 槽位（`MemMeta`）的三条约定

槽位**就是所有权凭据**，这就是跨节点传数据的机制（不是节点指针，也不是全局变量）：

1. `set_ptr<T>(name, ptr)` 之后这块数据归槽位管；同名覆盖时**旧槽位会被 delete**，
   旧对象随之析构（曾经是纯覆盖导致泄漏 → P0-11）。
2. `data<T>(name)` 会 `dynamic_cast` 校验类型，类型写错返回空并打一行 stderr
   （曾经是 `void*` 硬转 → UB，P1-10）。**取出来的对象不要自己 delete。**
3. 只借用别人内存的视图（栈上 `FrameBuffer`、`BindMemory` 出来的帧）**不要放进槽位**。

现有槽位名一览：

| 槽位 | 谁写 | 谁读 |
| --- | --- | --- |
| `"nv12"`（`ImgSpec::name`） | `MemInit` 预分配；`ViNode` 写入 | 各处理节点 |
| `"profiler"` | `MemInit` | `PrintNode`（`profile::get_profiler`） |
| `"vpss_out"` | `VpssNode` | 下游（可配成 `"nv12"` 直接喂 PushNode） |
| `"encoded"` | `PushNode` | `RecordNode`（`EncodedPacket`） |
| `"ai"` | `AiNode` | `OsdNode` 的 `type:"ai"` 元素 |

## 5. 已知限制

1. **每路配额未接线**：`global.pool.quota_per_channel` 解析了但池不读它（T10a），
   当前是"共享池 + 不限额"，一路吃光会让其他路 `getBlock` 超时。
2. `MemInit(size)` 的 `size` 是**块数**，每块容量由 `imgMap` 里的规格决定（默认 1080p NV12）；
   多路不同分辨率需要先 `addImgConfig()` 再 `MemInit()`。
3. MPP 模式下 `mpp_buffer_put` 只是把缓冲挂回组的 unused 链表，`FrameMemUsage()` **不会下降**；
   只有 `FrameMemDeinit()`（`FreeMem()` 末尾）才真还系统。
4. `MemPool` 是**进程内**单例，跨进程共享需要 shm/fd 传递（`docs/design/DESIGN_IPC.md`，未落地）。
