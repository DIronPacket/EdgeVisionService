# 面试问答手册（高频 · 核心 · 深入 · 内核 · C 语言落点）

> 用途：把这个仓库**真实做过什么、为什么这么做、哪里还没做完**讲清楚。
> 分工：[BUG_CASES.md](../history/BUG_CASES.md) 是「单个 bug 的原理档案」，[TESTLOG.md](../history/TESTLOG.md) 是「证据」，本文是「**别人问起来怎么答**」。
> **写入门槛（强制，用户 2026-11-30 提出）**：**修完任何问题都要进来补一题**（bug / 边界 / 纠正过的错误判断）。固定四段：**现象 → 根因原理（到函数级代码位置）→ 解决措施（改了什么、为什么这么改）→ 面试怎么讲**；与代码、BUG_CASES 案例、TESTLOG 记录同一批提交。只改代码不写这一节视为未交付（`docs/HANDOFF.md` §2.1 第 12 条）。
> 原则：**只讲代码里能指到行号的东西**。凡本文写「已验证」的，都能在 TESTLOG 找到对应记录；凡是没做完的，§8.2 有一张诚实清单——面试时说「这块我还没做/只知道思路」比编一个实现要安全得多。
> 基线：分支 `rk3588`、代码校准点 `43383a2`（`feat(comm)`：指令协议层 + `evs_media` 命令通道，2026-12-03）、C++14、aarch64 板端本机编译（`record` 节点三种 `format` 随 `4842da3`、OSD 节点 §4.21–§4.28 随 `feat(osd)`、§4.29–§4.34（指令协议层 / 文档治理 / topic 与事件表进真源 / 方向→表映射 / 命令通道接线与 `seq=0` 不回执）随 `43383a2` 入库）。

## 目录

<!-- TOC -->

- [0. 先背这三段话（不同时长）](#0-先背这三段话不同时长)
- [1. 项目速览（答任何问题前先在脑里过这张图）](#1-项目速览答任何问题前先在脑里过这张图)
- [2. 高频问题（20 题 · 一定会被问）](#2-高频问题20-题--一定会被问)
- [3. 核心问题（15 题 · 考的是"你真的想过为什么"）](#3-核心问题15-题--考的是你真的想过为什么)
- [4. 深入问题（69 题 · 决定你是"用过"还是"做过"）](#4-深入问题69-题--决定你是用过还是做过)
- [5. 这个项目到底"碰没碰内核"？（面试最容易被追问的一块）](#5-这个项目到底碰没碰内核面试最容易被追问的一块)
  - [5.1 一句话结论](#51-一句话结论)
  - [5.2 直接碰内核：V4L2 的完整时序（能背下来就赢一半）](#52-直接碰内核v4l2-的完整时序能背下来就赢一半)
  - [5.3 `mmap` 这一层，面试官最爱问什么](#53-mmap-这一层面试官最爱问什么)
  - [5.4 间接碰到的内核子系统（说得出名字就够，别硬编细节）](#54-间接碰到的内核子系统说得出名字就够别硬编细节)
  - [5.5 内核向连环问（10 问 · 每题给"能站住"的答法）](#55-内核向连环问10-问--每题给能站住的答法)
  - [5.6 能主动说的加分点（面试官会眼前一亮）](#56-能主动说的加分点面试官会眼前一亮)
  - [5.7 不能吹的边界（说错就掉分）](#57-不能吹的边界说错就掉分)
  - [5.8 内核中断：会问到哪一层 + 10 问速答](#58-内核中断会问到哪一层--10-问速答)
- [6. 项目里能练 C 语言熟练度的 8 个落点](#6-项目里能练-c-语言熟练度的-8-个落点)
- [7. 准备路线（4 周 · 每周都能产出可讲的东西）](#7-准备路线4-周--每周都能产出可讲的东西)
- [8. 收尾三件事](#8-收尾三件事)
- [9. 速查表（问题 → 代码位置 → 档案）](#9-速查表问题--代码位置--档案)

<!-- /TOC -->

---

## 0. 先背这三段话（不同时长）

### 0.1 一句话（15 秒）

> 一个跑在 RK3588 上的**多路视频接入与推流服务**：V4L2/FFmpeg 采集 → 自研固定块内存池 → 线程化节点流水线（vi→vpss→push/print）→ MPP 硬编码 → ZLMediaKit 出 RTSP，配置驱动、可多通道并发。

### 0.2 三十秒（面试官说"介绍一下你的项目"）

> 主体是 C++14，但**底层一整条都是 C ABI**：V4L2 用 `ioctl + mmap` 直接跟内核交互，采集/解码走 FFmpeg 的 C API，编码走瑞芯微 MPP 的 C API，出流走 ZLMediaKit 的 C API。
> 架构上我把"帧"和"内存"拆开了：内存是进程级预分配的固定块（默认 50 块，每块 1080p NV12），帧只是块上的一个**视图**，节点之间传的是 `MemBlock*`，靠引用计数决定什么时候归还池子。
> 我做的主要工作是把原来写死在 `main` 里的单链装配改成**配置驱动**（JSON → 工厂 → 构建器），并修掉了一批跨层 bug——最典型的是"四路并发时 1080p 那路下半屏变绿"，根因是池块上的视图被另一条链路改写。这些都留了测试记录和 bug 档案。

### 0.3 三分钟（要展开时按这个顺序，别跳）

1. **数据流**：`ViNode` 取块 → 采集写入 → `push_input_pipe` → 下游 `MemQueue` → `VpssNode`（可选）→ `PushNode` 编码送 ZLM → 终点 `release` 回池。
2. **两个解耦**：①节点之间只认 `MemBlock*`，不认具体实现；②配置只认 `type/name/channel/config`，`main` 里没有任何节点名。
3. **一处硬骨头**：池块是共享的，`FrameBuffer` 的 `width/height/stride` 是**块级状态**——谁都能改，这就是 P0-14 的来源。
4. **怎么证明**：`mallinfo2` 6 轮零增长、ASAN 零泄漏、四路 45s 编码错误 0、SIGINT 后 `FreeMem 释放 50 块 / 100 个槽位`、`EXIT=0`。
5. **边界**：`VpssNode` 的 `process_frame()` 现在只做**电子变倍**（`zoom.ratio`，一条 RGA `blit` 同时完成裁 ROI + 放大 + 色转，1.0 时纯透传、`vpss.enable=false` 更是零开销零额外内存），**任意分辨率缩放 / 拼接仍未做**；`preprocess` 里的颜色矩阵等仍是占位 —— 这些我不装成"已完成"。

---

## 1. 项目速览（答任何问题前先在脑里过这张图）

```
配置 node.json (v1) / push.json (v0)
   │  NodeConfigManager：校验 + ${global.*} 展开 + 不可变快照
   ▼
PipelineBuilder：check_order(R1~R5) → NodeFactory.create → create/set_data/link_to
   ▼
┌──────────── 每条链路一组节点，每个节点一个线程 ────────────┐
│ ViNode ──MemQueue──▶ VpssNode ──MemQueue──▶ PushNode        │
│ (OWNER 队列)          (USER 队列)            (USER 队列)     │
│   取块/采集/缩放        转码/叠加(待实现)       MPP 编码→ZLM   │
└──────────────────────────────────────────────────────────────┘
   │ 终点 release → 引用计数归零 → MemBlock::reset → 回 free_list
   ▼
MemManager::FreeMem()：槽位 clear() → FreeBuffer/Profiler/MemMeta/MemBlock 全回收
```

| 事实 | 值 | 出处 |
| --- | --- | --- |
| 代码规模 | `src/` 下 64 个 `.cpp/.h`，约 8.9k 行（不含 `json.hpp` 25.5k） | `find src` 实测 |
| 池块 | 默认 50 块，每块 `Allocate(1920,1080,NV12)`，`capacity = w*h*3` = 6.22 MB | `MemManager.h` / `frame_buffer.h:101` |
| 队列 | 每节点 `MemQueue(name, 20)`，满则 **drop-oldest** | `MemPool.h:73`、`MemPool.cpp:109-121` |
| 节点 | `vi`（采集）/ `vpss`（预处理，当前透传）/ `push`（编码推流）/ `print`（终点+报表） | `node_factory.cpp:32-37` |
| 通道 | 4 条链路同时跑（1 路 V4L2 + 3 路 mp4），实测 29.9 / 23.9×3 fps | TESTLOG §5.12 |
| 内核接触面 | **直接**：`/dev/video*` 的 V4L2 `ioctl` + `mmap`；**间接**：MPP、ZLM、FFmpeg | §5 |
| 已修 P0 | 14 项中 10 项（含 P0-2/3/4/6/7/9/11/12/13/14；P0-5 核实为假阳性） | STATUS §4.1 |
| 剩余 | P0-1（x86 配置路径）、P0-8（MPP 解码越界）、P0-10 ③（`capacity` 语义） | STATUS §4.1 |

---

## 2. 高频问题（20 题 · 一定会被问）

每题给「**30 秒答**」+「**追问往哪走**」。带 ⚠️ 的是**答错的坑**。

### 2.1 为什么用内存池，不直接 `new` 或 `std::vector`？

**答**：视频帧是**固定尺寸、高频、跨线程**的东西。`new`/`delete` 每帧两次（4 路 ×30fps = 120 次/秒）会带来堆碎片和不可控延迟；`vector` 拷贝等于 memcpy 一整帧（6.2 MB）。所以启动时一次性预分配 50 块，运行期只在链表上摘挂，**零分配、零拷贝**，帧内容原地被下一个节点改写。
⚠️ 别说"为了避免内存泄漏"——池子解决的是**延迟与碎片**，泄漏靠 RAII 和所有权约定。

**追问**：池子耗尽怎么办？→ `acquire()` 返回 `nullptr`，`ViNode::run` 里 `continue` 并 `sleep_for(1ms)` 退避（`module_vi.cpp:240-244`），是**背压**而不是崩溃。

### 2.2 讲一下池子的数据结构

`MemPool`（进程级单例）里：`free_list_` 空闲块队列 + `queueMap_` 名字到队列的映射 + `all_blocks_`（只读）；锁只保护 `free_list_`（`MemPool.h:137-146`）。块本身 `MemBlock` 带 `owner_name`、`user_cnt`、`user_list`（`MemPool.h:53-65`）。
关键是**块不认识帧格式**：块里挂一个 `MemMeta`，用 `set_ptr(name, ptr)` 把"帧/统计结构/中间结果"挂上去，按名字取（`MemMeta.h:86-136`）。

### 2.3 引用计数是干什么的？现在真的用到了吗？

一帧可能同时被多个下游消费（比如既推流又录像），谁最后释放谁归还。实现：`acquire→addUser`、`push→addUser`、`release→subUser`，`userCnt()==0` 才 `reset()` 回池（`MemPool.cpp:164-213`）。
**诚实回答**：机制完整，但**当前拓扑用不到**——`PipelineBuilder` 只连 `i → i+1`（`pipeline_builder.cpp:156-159`），扇出没有配置语法，所以多下游分支从未被真实执行。这条风险记在 STATUS §4.2 第 24 条。
⚠️ 别吹"我们支持一帧多路分发"——面试官追问"配置怎么写"就露馅。

### 2.4 队列满了怎么办？为什么不阻塞生产者？

`MemQueue::push` 里 `size >= max_cnt` 就 `pull()` 出最老的一块 `release` 掉（`MemPool.cpp:109-121`）。直播场景**保低延迟、丢旧帧**：阻塞会让采集端积压，延迟越滚越大。代价是画面偶发跳帧（DESIGN §11.3 明确写了这个取舍）。

### 2.5 为什么每个节点一个线程？代价是什么？

采集/编码都是**阻塞式**的（`VIDIOC_DQBUF`、`encode_put_frame`），同线程串行会让采集被编码拖住。代价：线程数 = 节点数 × 链路数（4 路 × 3~4 节点 ≈ 11~16 个线程，实测 `Threads=11`），上下文切换与调试成本上升，且**必须自己定义停机顺序**。

### 2.6 一帧从摄像头到播放器的完整路径？

`ViNode::run` 取块（`m_queue.getBlock(100)`，OWNER 队列走 `MemPool::acquire`）→ `read_frame(fb)` 里 `DQBUF`/`sws_scale` 写进块 → 更新 `width/height/stride/timestamp` → `push_input_pipe(block)` 交给下游队列 → `PushNode::run` 取到后 `enc.encode(fb)` → MPP 回调 `sendFrame` → `zlm_rtsp_input_encodeData` → `mk_media_input_h264/265` → ZLM 的 RTSP 服务推给客户端 → 终点 `m_queue.release(block)` 引用归零回池。

### 2.7 NV12 的内存布局？stride 是什么？为什么 128 对齐？

NV12：`Y` 平面 `w×h` 逐行，紧跟一个 `UV` 交错平面 `w×h/2`（每 2×2 块共用一组 UV）。`stride`（行跨距）≥ 宽度，因为硬件/`sws_scale` 按对齐写：本仓库 FFmpeg 侧 `hw_stride=((w+127)/128)*128`（`ffmpeg_capture.cpp:141`），MPP 侧同样算法（`rk_mpp_encoder.cpp:76`）。**三者必须一致**，否则就是花屏/绿边。
⚠️ `FrameBuffer::BindDataPointers` 里 `data[1] = base + stride[0] * height`（`frame_buffer.h:146-163`）—— 这里的 `height` 是**池块的高**，不是本帧的高，这正是 P0-13/P0-14 的引信。

### 2.8 "后半屏绿"和"UV 绿斑"是两个 bug 还是一个？

**两个，根因不同**，这是本项目最能体现深度的题：
- **UV 绿斑（P0-13）**：编码器把 `data[0]` 起 `data_size` 字节**一次性** `memcpy` 进 MPP buffer，但 `data[1]` 的偏移按池块（1920×1080）算，1024×576 的帧拷到的是 Y 平面之后的内存残影 → UV 全是脏数据。修法：Y、UV 各从自己的平面指针拷（`rk_mpp_encoder.cpp:203-216`）。
- **下半屏绿（P0-14）**：两个采集后端共用池块，`FrameBuffer` 视图被**跨链路改写**（另一个后端把自己的 1024×576/stride=1024 写在块上），1080p 那路沿用 `stride=1024` 写 1080 行 → 只能覆盖 1024×1080 字节，剩下的保持旧值。修法：写之前 `BindMemory(data[0], 本链路宽, 高, NV12[,128])` 重绑视图（`v4l2_capture.cpp:202-209`、`ffmpeg_capture.cpp:175-179`），并校验 `sws_scale` 返回行数。

### 2.9 为什么用 MPP 硬编，而解码用 FFmpeg 软解？

编码在 RK3588 上是**硬**的（MPP/VPU），1080p30 四路在能力内且几乎不占 CPU；解码三路 mp4 走 `avcodec_send_packet/receive_frame` 软解，是本项目 CPU 的主要消耗（DESIGN §11.1 估算 2.4–3.6 核）。所以"软解降 720p"是最有效的降载开关。

### 2.10 RTSP 服务是怎么起来的？为什么有"服务/流"两层引用计数？

ZLMediaKit 提供 C API：`mk_rtsp_server_start(port)` 起服务 → `mk_media_create(vhost, app, stream, ...)` 建媒体 → `mk_media_init_video(...)` 声明编码参数 → 每帧 `mk_media_input_h264/265(...)`。
多路共用同一端口时，服务只能起一次、也只能在**最后一个流停止后**停：所以 `RtspServerCtx.ref_cnt` 计数，`ReleaseServerRef()` 是**唯一**递减入口，归零才 `mk_stop_all_server()` 并从 map 注销（`zlm_push_server.cpp:63-78`）。原实现里"重复注册"分支 `ref_cnt++` 后直接 `return`，泄漏一个引用 → 服务永驻（P0-6/B1）。

### 2.11 怎么优雅退出？为什么不能 `kill -9`？

`SIGINT/SIGTERM` → 处理函数只写 `volatile sig_atomic_t g_run = 0`（异步信号安全：不加锁、不打日志、不分配）→ 主循环退出 → `stop_all()` 逐链**正序**停（源头先停）→ `sets.clear()` → `FreeMem()` → `return 0`（`main_node.cpp:95-115`）。`-9` 会跳过这一切：块不归还、`mk_media` 不释放、端口可能还占着，日志里看就是"泄漏"。

### 2.12 为什么"终点先起、源头先停"？

起点先起：源一开始产帧，下游线程已经在队列上等了，否则第一帧要等消费者创建，且队列容易瞬间打满走丢帧逻辑（`pipeline_builder.cpp:217-230` 逆序 start）。
源头先停：掐断入口后，下游把队列里已有的块处理完再退，不会出现"下游停了、块还在队列里没人还"（`stop_all` 正序，`pipeline_builder.cpp:232-241`）。

### 2.13 配置是怎么驱动整条链路的？

`NodeConfigManager`：读文件 → `nlohmann::json` 解析 → **字段级校验**（错误带路径如 `pipelines[0].nodes[1].config.port`）→ 展开 `${global.*}` 整值引用（解析不出就报错，不静默）→ 发布**不可变快照**（校验失败不破坏已生效快照）。v0 `push.json` 由 `ParseV0` 合成单链（`node_config_manager.cpp:590-684`），显式路径不回退。
`main` 只做四件事：加载配置、`MemInit`、`BuildAll`、信号+启停——**入口里没有任何节点名**（`main_node.cpp`）。

### 2.14 新增一个节点要改哪些地方？

① 继承 `PipelineNode` 实现 `start/stop/create/set_data` + 自己的 `run()`；② 在 `node_factory.cpp` 写 `CreateXxx()` 并 `register_type("xxx", ...)`；③ 加进 `pipeline/CMakeLists.txt`；④ 配置里写 `type: xxx`。红线：`getBlock()` 之后**每条失败分支都要 `release`**，`run()` 里 `push_input_pipe` + `release` 成对。

### 2.15 怎么保证没有内存泄漏？凭什么让人信？

三层证据：①**RAII**：`FrameBuffer` 析构 `Release()`、禁拷贝；`MemMeta` 析构 `clear()`、槽位虚析构；②**结构**：块只有"在池里"和"被引用"两种状态，归还唯一入口是引用计数归零；③**测量**：`mallinfo2().uordblks + hblkhd` 口径下 `MemInit+FreeMem` 6 轮恒定 82,080 B（修复前每轮 +12.44 MB），ASAN 探针零泄漏，四路 SIGINT 打印 `FreeMem: 释放 50 块 / 100 个槽位`。

### 2.16 最难查的 bug 是哪个？怎么定位的？

推荐讲 **P0-14（下半屏绿）**，因为它"只在并发+块复用时出现"：先发现**单跑 ch0 时 176 帧全好、四路时 51/64 坏**，由此把"分辨率/素材"假设推翻（同一份代码同一路只差"有没有别人用池子"）；再顺着"块是共享的 → 谁改了块级状态"找到 `FrameBuffer` 视图被另一后端改写；最后用"写前重绑"验证：坏帧 0/166。完整档案见 BUG_CASES §2.7。

### 2.17 4 路 1080p30 在 RK3588 上跑得动吗？怎么估？

块数公式：`路数 × (队列深度 + 2)`（采集写着 1 + 队列 N + 正在编码 1），4×(8+2)=40，取 64 留余量。CPU 主要花在软解（2.4–3.6 核）+ 采集缩放（0.5–1 核）≈ 4–5 核 / 8 核。**现状对不上**：默认 50 块、队列深度 20/路 → 最坏需要 80 块，必须配置化（DESIGN §11.2，T10a 未完成）。

### 2.18 这个项目有没有做零拷贝？到什么程度？

诚实分级：**池内零拷贝**（节点间只传指针，同一块内存被下游原地改写）；**不是全链路零拷贝**——采集侧 `sws_scale` 必须写一次（YUYV→NV12 + 缩放），编码侧还要再 `memcpy` 进 MPP buffer（`rk_mpp_encoder.cpp:203-216`）。真正零拷贝要 DMA-BUF 导入（V4L2 `VIDIOC_EXPBUF` → RGA/MPP 直接消费），这是 ROADMAP 的方向、当前**没做**。

### 2.19 `print` 节点为什么有用？它不就是打日志吗？

它是**终点 + 汇总点**：唯一知道整条链产出速率的地方（fps 按窗口在 `module_print.cpp:120-141` 算），同时负责 `release` 让块回池。耗时统计不做全局单例，而是把 `NodeProfiler` 挂在块上（`MemMeta` 槽位 `profiler`），随帧流动、**无锁**（同一时刻块只属于一个节点）。

### 2.20 你这个项目最大的短板是什么？

三条，主动说比被问出来好：①`VpssNode::process_frame()` 还是透传，预处理像素级实现是框架占位（`preprocess/README.md` §6）；②扇出拓扑没有配置语法，引用计数的多下游路径没被验证过；③x86 上构建配置仍指向不存在的 `install/x86_64`（P0-1），只能板端开发。

---

## 3. 核心问题（15 题 · 考的是"你真的想过为什么"）

### 3.1 `getBlock(timeout)` 里 `condition_variable` 的正确姿势是什么？

`wait_for(lock, ms, pred)` 必须带谓词，否则虚假唤醒会让 `user_queue.front()` 炸掉；本仓库写法正确（`MemPool.cpp:61-97`）：
```cpp
if (!_queue_cond.wait_for(lock, std::chrono::milliseconds(timeout),
        [this]{ return this->user_queue.size() > 0 || this->_stopped; }))
  return nullptr;              // 超时
if (user_queue.size() <= 0) return nullptr;   // 被 _stopped 唤醒
```
**扣分点（本项目真实存在）**：参数是 `uint64_t`，函数里却判 `timeout < 0`——死分支，也无法表达"永久等待"（STATUS §4.2 第 23 条）。正确做法：`int64_t` + `-1` 表示永久，或枚举 `Wait{Forever, NoWait, Ms(n)}`。
**追加**：`_stopped` 目前**没有任何地方置位**，所以停机只能靠 100ms 超时轮询 `running_`——能工作，但不优雅（应该 `stop()` 里置位并 `notify_all`）。

### 3.2 `MemQueue::push` 先无锁读 `size` 再加锁，有问题吗？

有 **TOCTOU**：`unsigned size = this->Size()`（无锁读 `queue.size()`）与后面的 `user_queue.push()` 不在同一临界区（`MemPool.cpp:109-121`）。
后果分两级：①统计判断可能偏差一块（丢帧策略多丢/少丢一块）；②`std::queue::size()` 与 `push()` 并发是**数据竞争**，标准上是 UB（实践中多数实现只是读到旧值）。修法：整个 `push` 在同一把锁内完成"判满 + 弹出 + 压入"，参考 STATUS §4.2 第 20 条。

### 3.3 这个项目里有几把锁？会不会死锁？

四类：`MemPool::free_mtx_`（保护 `free_list_`）、`MemBlock::_mutex`（保护 `user_cnt/user_list`）、`MemQueue::user_mutex`（保护队列）、`MemMeta::mtx_`（保护槽位表），另有各节点的 `cfg_mtx_`、`link_mtx_`。
风险点：`MemQueue::release` 持 `user_mutex` 调 `MemPool::release`，后者持 `free_mtx_` 再调 `block->subUser`（内部 `_mutex`）→ **固定顺序 user → free → block**。只要没有反向路径就不死锁；但这是"隐式锁序"，没有文档化，新增代码容易破坏。面试时能说出"我会把它写成显式锁序注释/统一走一个入口"就是加分。

### 3.4 `MemMeta` 每个操作都加锁，热路径不慢吗？

`MemMeta` 的操作只在**帧级切换点**发生（`data<FrameBuffer*>("nv12")` 每节点每帧 1~2 次，30fps × 4 路 ≈ 240 次/秒），不是像素级，锁开销可忽略。真正热的是像素循环和 `memcpy`。
但要注意 `std::unordered_map<std::string, MemSlotBase*>` 用**字符串键**查：每次构造 `std::string` 可能分配。要再优化就改 `enum` 键或 `const char*` + 自定义哈希（`NodeProfiler` 那条路已经用固定槽位名常量）。

### 3.5 `FrameBuffer` 为什么直接**禁拷贝**，而不做引用计数？

因为它**不是所有权对象，是视图**：真正的内存归池块，`FrameBuffer` 只记 `data[]/stride/width/height`。允许拷贝等于允许两个对象各自 `delete[]` 同一块 `owned_mem` → 双释放（P0-10 ①）。
引用计数会引入每次跨节点传递的原子加减，而"共享"这件事在架构上已经由 `MemBlock` 的引用计数承担了——**一层所有权就够，两层必然打架**。

### 3.6 "内存"和"视图"分离，代价是什么？

好处：一块 6.2 MB 的物理内存可以被任意分辨率/格式复用，`VpssNode` 还能按块懒创建输出帧。
代价（P0-14 的教训）：`width/height/stride/fmt` 是**块级可变状态**，谁写谁生效，跨链路共享时上一个人的视图会污染下一个人。工程上的补救是"**每次写入前按本次布局重绑**"，但更彻底的方案是把布局放进 `MemBlock` 的不可变属性或按 `(w,h,fmt)` 分池——我们选了前者，因为改动面最小且能立即可验证。

### 3.7 stride 到底由谁决定？三处不一致会怎样？

三个"权威"：`FrameBuffer::CalcMemoryLayout`（按 `align` 算，`frame_buffer.h:96-143`）、`sws_scale` 的 `dst_linesize`（采集侧传 `frame->stride[]`）、MPP 的 `prep:hor_stride`（`rk_mpp_encoder.cpp:76`，固定 128 对齐）。
不一致的直接后果：**行错位**（画面斜切/绿边）；UV 偏移错则**整片绿**。所以我们的约定是"采集侧把 `stride` 写进 `FrameBuffer`，编码侧只读它"（`mpp_frame_set_hor_stride(frame, fb->stride[0])`，`rk_mpp_encoder.cpp:173`）。

### 3.8 为什么统计用 `steady_clock`，而帧时间戳用 `system_clock`？

统计要的是**单调**（NTP 校时跳变会让耗时变成负数或巨大值），所以 `NodeProfiler::now_us()` 用 `steady_clock`（`node_profiler.h:22-28`）。
而 `timestamp_ms` 要跟**外部世界**对齐（录制文件、RTSP 播放端的墙钟），所以采集里用 `system_clock`（`v4l2_capture.cpp:231-233`）。这是"两种时间语义不要混用"的典型例子。

### 3.9 编码器什么时候 `open()`？为什么用帧的真实尺寸而不是配置值？

`PushNode::run` 里第一帧到达时用 `fb->width/height` 打开编码器（`module_push.cpp:246-281`），配置尺寸不一致只**告警一次**（`warned_size_mismatch_`）。
理由：MPP 的 `prep:width/height` 必须是真实输入尺寸，配错就直接报错；而"配置与上游不符"是配置问题，应该让链路继续跑并留下明确日志，而不是崩掉。这也暴露一个架构事实：**只有 V4L2 采集会按配置缩放**，FFmpeg 采集不读该配置（`ffmpeg_capture.cpp:161-163` 里 `sws` 是 `w,h → w,h`，同尺寸）。

### 3.10 停机为什么靠 100ms 超时轮询，而不是 `notify_all`？

因为 `getBlock` 的阻塞在**队列**上是无条件的（没有 `_stopped` 置位），节点自带的 `cv_` 与队列的 `_queue_cond` 也不是同一个条件变量——`PushNode::stop` 里 `cv_.notify_all()` 实际叫不醒队列等待（`module_push.cpp:37-49`）。
现行方案：所有 `getBlock` 都传 `100ms` 超时，`stop()` 把 `running_` 置 false 后最多 100ms 内线程自然退出，再 `join()`。**能工作**，但代价是停机延迟与空转唤醒（30fps 下每秒 10 次空唤醒可忽略）。正确写法是把 `_stopped` 接进 `MemQueue`，`stop()` 里置位 + `notify_all`。

### 3.11 节点之间为什么用**裸指针**连，而不是 `shared_ptr`？

`next_nodes_`/`parent_nodes_` 是 `std::list<PipelineNode*>`（`pipeline_node.h:36-37`）：节点生命周期由 `PipelineSet::nodes`（`vector<shared_ptr>`）统一持有，连线只是**引用关系**，用 `shared_ptr` 会形成环（双向链表必然循环引用）。
⚠️ 既然继承 `enable_shared_from_this`，正确姿势是用 `weak_ptr` 表达"不拥有"，并在 `unlink_all()` 里清空；现在用裸指针 + `unlink_all()`，靠"先 `stop_all` 再 `nodes.clear()`"的顺序保证不悬空。

### 3.12 单例为什么是 `static` 局部变量？

`MemPool::getInstance(){ static MemPool instance; return instance; }`（`MemPool.h:108-112`）、`NodeFactory`、`MemManager` 同理。C++11 起局部静态初始化是**线程安全**的（magic statics，编译器生成 `__cxa_guard_acquire`），比双检锁更简洁且无内存序问题。
析构顺序的坑：单例析构发生在 `main` 返回后，若此时还有节点线程在跑就会用已析构的对象——所以我们把"停线程 → `FreeMem`"放在 `main` 里显式做，**不依赖单例析构**（`MemPool::~MemPool` 里注释也写了"保证线程已全部退出"）。

### 3.13 `dynamic_cast` 做槽位类型校验，代价可接受吗？

`MemMeta::data<T>` 每次取都 `dynamic_cast<MemSlot<T>*>`（`MemMeta.h:128-134`）。这是 RTTI 比较（不是遍历继承树的重操作），每帧每节点几次，可接受；收益是**类型写错时返回空 + 一行明确日志**，而不是原来把 `void*` 硬转成 `MemSlot<T>*` 的 UB（P1-10）。
更快的替代：槽位里存 `const std::type_info*` 比较 `typeid(T)`，或干脆用模板化 `SlotKey<T>` 在编译期区分。当前选 `dynamic_cast` 是"先正确，后性能"。

### 3.14 `NodeProfiler` 为什么不加锁？凭什么说它线程安全？

因为**同一时刻一个块只属于一个节点**：块在 `MemQueue` 里交接时经过 `user_mutex`，这构成 happens-before，前一个节点的写对后一个节点可见，不需要 profiler 自己加锁（`node_profiler.h:45-54`）。
边界：如果将来做扇出（同一块同时给两个下游），这个前提就破了——那时要么每下游一份 profiler，要么加锁。这是"无锁设计的隐含前提"，能讲出来就是深度。

### 3.15 构建系统为什么这么分层？`PUBLIC` 传递依赖解决了什么问题？

`common_api`（池+配置+预处理）← `platform_api`（capture/encoder/decoder/rtsp 四个 `option` 子模块）← `pipeline_api` ← 可执行。
`pipeline_api` 声明 `target_link_libraries(... PUBLIC common_api platform_api)`（`pipeline/CMakeLists.txt:34-38`）——`PUBLIC` 让最终可执行自动继承头文件路径与链接库，避免"符号无提供者"（STATUS §4.2 第 1 条曾是这个毛病）。
平台差异靠 `TARGET_PLATFORM_RK3588` 宏 + `#ifdef`（`capture_factory.cpp:5-18`）：V4L2 后端只在 RK 平台编译，x86 下工厂返回 `nullptr`，调用方必须判空（P0-2 就是没判空）。

---

## 4. 深入问题（69 题 · 决定你是"用过"还是"做过"）

### 4.1 为什么"下半屏绿"只在四路并发时出现？

因为坏的不是代码路径，而是**共享状态的时序**：`FrameBuffer` 挂在池块上，`width/height/stride` 是块级字段。单跑 ch0 时，块回到池子前视图没被别人改过，`stride` 恰好等于自己的 1920；四路混跑时，1024×576 的 mp4 链路用完块会把视图改成 `stride=1024` 再归还，1080p 那条链路拿到块后沿用旧视图 → `sws_scale` 按 1024 字节/行写 1080 行 = 只有 1.06 MB 被覆盖，Y 平面剩余部分与上一帧残影混合，下半屏表现为绿/花。
**证据链**（面试就按这个讲）：单跑 176 帧零坏帧 → 四路 51/64 坏帧 → 修复后 0/166。没有这条对照，任何"我觉得是视图问题"的说法都站不住。

### 4.2 为什么 UV 拷错只是"绿"，不是崩溃？

因为越界发生在**块内部**：`capacity = w*h*3`（6.22 MB）远大于 1080p NV12 实际需要的 3.11 MB，`data[0] + data_size` 之后还有 3 MB 的合法映射内存，`memcpy` 读到的是上一帧/其它链路的残留亮度数据，不会触发 SIGSEGV。
这正好说明"**没崩 ≠ 正确**"：`capacity` 的虚高既是缓冲（救了你），也是掩盖（让你查不出来）。真正的解法是"Y/UV 各拷各的"（`rk_mpp_encoder.cpp:203-216`），而不是靠容量兜。

### 4.3 `void*` 类型擦除为什么会导致每轮漏 12.44 MB？

原实现 `unordered_map<string, void*> data_map_` 存 `MemSlot<T>*`（P0-11）。`void*` 的两宗罪：①`delete (void*)` 是 UB（不调析构），所以谁都不敢删 → 槽位里的 `FrameBuffer` 永远不析构；②即使想删也删不干净——`MemSlot<T>::freeObj()` 根本走不到。
修法：`MemSlot` 继承 `MemSlotBase`（**虚析构**），map 存 `MemSlotBase*`，`MemMeta::clear()` 里 `delete item.second` → 虚析构分派到 `MemSlot<T>::~MemSlot` → `slot_free(t)`。再让 `~FrameBuffer()` 调 `Release()`，一句 `delete` 就能把"结构体 + 堆数据"一起还掉。
数字：修复前 `MemInit(2)+FreeMem()` 每轮 +12.44 MB，修复后 6 轮恒定 82,080 B。

### 4.4 为什么"只加析构、不禁拷贝"会双释放？

`FrameBuffer` 的 `owned_mem` 是它自己 `new[]` 的。加了 `~FrameBuffer(){Release();}` 而保留默认拷贝构造时，`FrameBuffer b = a;` 会让 `b.owned_mem == a.owned_mem`，两个对象析构各 `delete[]` 一次 → **double free**（glibc 直接 `free(): double free detected` 并 abort，ASAN 报 heap-use-after-free）。
所以 P0-10 的两条修复必须**同批**：`~FrameBuffer()` + `FrameBuffer(const FrameBuffer&) = delete`、`operator=` 也 `delete`。要共享就传 `FrameBuffer*`——槽位和池块本来就是这么传的。

### 4.5 `capacity = w*h*3` 错在哪？为什么危险？

`CalcMemoryLayout` 无论格式都写 `capacity = w*h*3`（`frame_buffer.h:101`）：1080p NV12 实际 3.11 MB，却声明 6.22 MB。危险有两层：①**越界保护失效**——上游可以"合法地"往 3.11 MB 的布局里写 6 MB（`ffmpeg_capture.cpp:145` 的容量校验就是拿它比的）；②`BindMemory()` 也会重算 `capacity`，把"真实分配大小"覆盖掉，于是校验永远通过。
正确做法：`capacity` 只由 `Allocate()` 写（真实分配字节数），`BindMemory()` 不改它，另外单独记 `plane_size[]`。这就是 P0-10 ③ 还没收口的部分。

### 4.6 为什么看内存不能只看 `VmRSS`？

`VmRSS` 是**已映射且已触页**的部分，池子刚 `new[]` 完如果没写满，RSS 还没上去；`malloc` 的大块（≥128 KB）走 `mmap`，释放时 `munmap`，RSS 会掉。而泄漏检测要的是"**堆上还有多少活着的字节**"，所以用 `mallinfo2()`：`uordblks`（在用块）+ `hblkhd`（mmap 段）才是"分配器账本"。
本项目实测口径就写死了这两个字段，`mem_probe 2 3` 给出 82,080 B 稳态；如果只看 RSS 会得出"没泄漏"的错觉（因为页被换出/复用）。

### 4.7 "6 轮零增长"这个结论怎么才算可信？

四个条件缺一不可：①**同口径**（每轮都 `MemInit(2) + FreeMem()`，不夹带其它分配）；②**绝对值**（82,080 B 是进程基线，不是 0，要能解释它是什么：libstdc++/locale/静态初始化）；③**逐轮 delta**（打印每轮值，而不是只给首尾）；④**对照**（修复前同样方法得到每轮 +12.44 MB，说明方法能看见泄漏）。
再加两条旁证：ASAN 的 leak report 为空；四路 `SIGINT` 后 `FreeMem: 释放 50 块 / 100 个槽位` 与 `MemInit` 的账对得上。**能用"方法本身被验证过"来支撑结论，比数字本身更有说服力。**

### 4.8 扇出没实现，那引用计数代码是"死代码"吗？

部分是。`push_input_pipe` 遍历所有下游、`MemPool::release` 按 `user_cnt` 判断（`pipeline_node.cpp:26-39`、`MemPool.cpp:199-213`）都写好了，但 `PipelineBuilder` 只连 `i→i+1`，所以从未有"一帧两下游"的真实执行。
风险有两面：①**未被验证的代码**在启用时最容易出事（比如两个下游都 `release` 同一块但名字不同，`subUser` 只减一次计数 → 计数失衡）；②现在把它当"已支持"写进简历，是**过度声明**。我的处理是：STATUS 立项、配置语法（`next: []`）与 L2 用例一起做，再宣称支持。

### 4.9 `MemBlock::reset()` 不重置 `user_cnt`，会怎样？

`reset()` 只清 `user_list`、`owner`、profiler（`MemPool.cpp:30-44`）。`user_cnt` 与 `user_list` 就出现**两套账**：计数走 `userAdd/userSub`，列表走 `push_back/remove`。正常路径下二者同步（都减到 0 才回池），但只要出现一次"少减"（漏 `release`），块就永远回不了池——而且**日志上看不出来**，因为 `user_list` 已经清空。
修法：`reset()` 里 `user_cnt = 0` 并加一行断言/日志（若不为 0 说明有人漏还），把"漏还"从静默变成可观测。

### 4.10 `subUser(name)` 为什么"同名减一次却删光所有同名项"？

`userSub()` 只 `--user_cnt`，但 `user_list.remove(name)` 会删掉**全部**同名元素（`MemPool.cpp:23-28`）。若同名 `addUser` 两次（比如同一节点因重试把块挂了两次），一次 `subUser` 就把计数减 1、列表清空 → 计数虚高、列表为空，后续判断全乱。
正确做法两种：`list` 只删第一个（`find` + `erase`），或改用 `unordered_map<string,int>` 记"每名字几次"。这是 P1-22。

### 4.11 `MppDecoder` 里 `memcpy(fb.data, buf_ptr, total_size)` 为什么是越界？

`FrameBuffer::data` 是 `uint8_t *data[3]`——**3 个指针共 24 字节**的数组。`fb.data` 在表达式里退化成 `uint8_t**`，`memcpy` 就往这 24 字节里灌 `total_size`（1080p 约 3.11 MB）→ 立刻栈溢出/踩烂相邻内存（P0-8，STATUS 未修）。
正确写法：`fb.Allocate(w,h,NV12)`（或 `BindMemory` 到池块），然后按平面 `memcpy(fb.data[0], ...)`、`memcpy(fb.data[1], ...)`。
**延伸考点**：`sizeof(data)` vs `sizeof(data[0])`、数组退化、`if (!out_frame->data)` 这种"对数组判空永远为真"的写法（`ffmpeg_capture.cpp:154` 就有一处，属 P2）。

### 4.12 首帧"只开编码器不编码"和 `gop` 没透传，影响多大？

首帧跳过编码（`module_push.cpp:283-287` 的 `else` 分支）意味着每路起步多等一帧（33ms），对直播无所谓，但**录制/抓拍**场景会少一帧；STATUS P1-13 建议改成"打开后同帧继续编码"。
`gop` 未透传更要紧：默认 GOP 决定播放器**首个可解码帧**与 seek 粒度，也影响丢包恢复。配置里写了 `gop` 但不生效，属于"配置说谎"，比缺功能更危险——文档已在 STATUS P1-11 标注剩余项。

> 4.13–4.19 都来自 `record` 节点新增 `format`（`fmp4` / `es` / `nv12`）之后的**一次检查分析**：先把「数据来源 / 所有权 / 失败分支」走一遍，再用实测去证伪，查出 6 个问题同批修掉。证据在 TESTLOG §5.31（7 个边界场景），原理档在 BUG_CASES §2.16–§2.18。

### 4.13 磁盘满的时候，录像节点为什么能把日志刷爆？为什么修法是"时间退避"而不是"计数器"？

`min_free_mb` 设成比剩余空间大的值跑 4 s，日志出现 **93 行**一模一样的告警（1080p30 下正好 ~30 行/s），同时每帧一次 `statvfs` + `opendir`（`ListRecordings`）——磁盘本来就吃紧，还额外加负载。

根因不在"日志没限频"，而在**重试节奏被绑在帧上**：`run()` 每帧都调 `prepare_segment()`，任何一次 `EnsureDir` / `disk_has_room` 失败都会变成"本帧一次系统调用 + 一行日志"，帧率多高就重试多快。
修法是在入口加时间窗（`module_record.cpp:30` `kIoRetryMs = 5000`、`:590-612`）：失败后写 `io_retry_after_ms_ = now + 5s`，窗口内直接 `return false`，不 `statvfs`、不打日志。同一场景修后**只有 1 行**。

为什么选时间而不是"连续失败 N 次就熔断"：
1. **恢复延迟要有上界**：磁盘 3 s 后被清理掉，最多等 5 s 就复工；计数器方案要等 N 帧，帧率一掉（比如文件源 24fps→5fps）就变成几十秒，而且不可控。
2. **失败代价是"少录一帧"，不是"状态坏了"**：不需要用 N 来判定"真的坏了"。真要做熔断，那是**错误分类**问题（区分可重试/不可重试），不能拿计数当限频。

面试延伸：逐帧热路径里所有"失败就重试"的写法都要审一遍 —— **定时/退避是唯一能同时钉住「单次开销」与「恢复延迟」的做法**，计数器两样都钉不住。

### 4.14 裸流 `es` 分段，"段首补 VPS/SPS/PPS"为什么还不够？

"补齐参数集"只解决"我**收到过**参数集之后，怎么让每段独立可解"。反例很常见：进程刚起，第一帧就是 IDR，但流里**还没出现过**参数集（或者上游只发 IDR）——此时 `vps_/sps_/pps_` 是空的，"补参数集"补的是空气，落盘得到一个 `xxd` 看着像 H.265、播放器却解不开的文件。

所以门槛必须在**开段前**：`open_segment()` 的 es 分支先查 `!sps_.empty() && !pps_.empty() && (!hevc || !vps_.empty())`，不齐就 `return false` 等下一帧，并且只告警一次（`module_record.cpp:629-644`）。`fmp4` 不需要这层：`Mp4Muxer::open()` 自己校验 extradata，缺了直接失败。

两个方向都实测了：`vi → record(es)`（没有 push，块上根本没有编码包）只告警一次、不产文件、不崩；`push.enable=false` + `es` 两段都以 `00 00 00 01 40 01`（VPS）开头，各自能 `ffmpeg -f hevc` 独立解码（TESTLOG §5.31 T6/T7）。

考点延伸：**"写成功"与"产物可用"是两个判据**。文件系统只保证字节落盘；能不能解码是**格式层契约**，得由生产者自己守 —— 这就是"录了但没用"比"没录"更危险的原因。

### 4.15 0 帧的分段为什么必须丢？`fsync` + `rename` 到底保证什么、不保证什么？

`fsync` + 原子 `rename` 保证的是「读者要么看到完整旧文件、要么看到完整新文件，看不到半个」——它**不保证文件里有内容**。刚开段就收到 SIGINT（或只来了参数集包、还没来帧）时 `frames_ == 0`，产物是 0 字节 `.h265/.nv12`、一个空 mp4，外加 `"frames": 0` 的 sidecar。下游按"有文件就是有录像"回放，就拿到一个 0 帧文件，比没有文件更糟——因为它看起来成功。

修法：`close_segment(true)` 里把 `commit && frames_ == 0` 降级为 abort（fmp4 走 `muxer_.abort_and_remove()`；es/nv12 走 `close + unlink`，**不写 sidecar**、不计 `segments_`），见 `module_record.cpp:885-976`。

掉电/崩溃语义要分开说：
1. **正常收口**：`fsync(file)` → `rename` → `fsync(dir)`。掉电最多丢"当前正在写的段"，已 `rename` 的段不会变成半个。
2. **崩溃路径**：`.tmp` 残留会留下，本节点**不会**自动清理（识别只认最终后缀）——这是已知限制，要清理得靠启动时扫本 stream 的陈旧 `.tmp` 或运维脚本。

### 4.16 `std::sort` 不稳定，在保留策略里会造什么真实后果？

`max_files` / `retention_days` / 磁盘水位三个策略都是"先按时间排序、再从最旧往后删"。原比较器只比 `mtime`（**秒级**），而 `segment_seconds=1` 时同一秒能切出好几段 —— 相等元素的顺序由**不稳定的 `std::sort`** 随意决定，于是"最旧"其实是随机的：可能删掉刚写好的段、留下更旧的段，甚至先删掉唯一还能播的那段。

修法：把比较器补成**全序**——`mtime` 相同用 `path` 兜底（`module_record.cpp:240-247`）。录像文件名是 `ch0_YYYYmmdd_HHMMSS_001`，字典序天然等于时间序，所以兜底零成本且确定。

考点延伸：凡是"排序后按位置删/取"的逻辑都要问一句——**比较器是不是严格弱序的"全序"**？只比较非唯一字段是这类 bug 的经典来源；`stable_sort` 只能掩盖症状，修不了语义（它保的是"输入顺序"，而输入顺序本身也没定义）。

### 4.17 `nv12` 直录算不算零拷贝？代价是多少？为什么不做默认格式？

采集/VPSS 出来的就是 NV12，`record` 直接把块上的 `"nv12"` 视图按行写文件：**不过编码器、不额外 memcpy**（只有 `stride != width` 时才逐行剥 padding）。从"帧数据不动"看算零额外拷贝，但它把成本换成了**存储与 IO**：1920×1080×1.5 = **3.11 MB/帧**，30 fps → **约 93 MB/s ≈ 335 GB/h（单路）**；1024×576 是 884736 B/帧。

所以它不是默认：`fmp4` 走 MPP 硬编，1080p 一段 10 s 只有 **162 KB**（实测 282 帧），相差三个数量级。`nv12` 的定位是**调试 / 取证**：要原始质量、要看编码前的画面、或者在**没有硬件编码器**时也要能录。它甚至不需要 push 节点——实测 `vi → record(nv12)`（`push.enable=false` 且没有 push 节点）直接跑出 5 段、字节数精确等于 `帧数 × 884736`。

sidecar（同名 `.json`）给的是 `width/height/frames/bytes/duration_seconds/fps_estimated`（`fps_estimated` = 帧数 ÷ 实测时长，**不是**标称帧率），外加两条命令：`play`（ffplay）与 `decode`（`ffmpeg -f rawvideo -pixel_format nv12 … -f null -`）。本机 `3rdparty` 只带 `ffmpeg/ffprobe`、**没有 `ffplay`**，所以真正被验证过的是 `decode` —— 「示例命令里有一条在本机跑不了」也是我自查出来的问题之一。

### 4.18 内存水位和磁盘水位的判据差在哪？为什么暂停后是"从下一个关键帧"而不是"下一帧"？

两者都是"不足就不开新段"，但口径不同：
- 磁盘：`剩余字节 ≥ min_free_mb`；不足时先**删本节点最旧的分段**再判断（`disk_has_room()`，`module_record.cpp:1046-1066`）。
- 内存：`MemAvailable ≥ max(总内存 × min_free_mem_percent, min_free_mem_mb)`，由 `mem_need_mb()` 统一算（`:996-1005`）；`/proc/meminfo` **每秒最多读一次**（4 路 30fps 逐帧读等于白送开销），读不到就**放行**——监控自己失败不该把录像停掉。

"从下一个关键帧"是 **fmp4/es 的格式约束**：新文件首帧必须是 IDR，否则播放器要等下一个 GOP 才出图；`nv12` 没这个约束，恢复后直接续写下一帧。所以暂停文案要按格式分开说，不能一句"恢复后继续"糊过去（这也是自查修掉的一条：日志原来会打出"总内存 × 0%"这种自相矛盾的阈值）。

另一个刻意的选择：**水位不足只拦"开新段"，不截断正在录的段** —— 宁可多录完当前这一段（最多 `segment_seconds`），也不留下一个"看起来完整、其实被砍断"的段。

### 4.19 "你怎么验证你以为对的东西？"——这次检查分析的流程

四步，每一步都能落到代码行和命令上：

1. **追所有权**：nv12 的帧来自内存池、record 线程异步读 → 先证明块不会被上游提前回收：`MemQueue::push` → `MemPool::pushBlock` 给下游 `addUser(name)`，只有 `userCnt()==0` 才 `reset()` 回池（`MemPool.cpp:109-121` / `199-213`）。**这条是所有 nv12 零拷贝的前提**，也是"异步节点读共享块"这类设计的通用验证点。
2. **追契约**：`set_data()` 只在 `PipelineBuilder::build()` 里调用、且契约写明"必须在 `start()` 之前"（`pipeline_builder.h:19`）→ 直接排除"运行中改 format 导致 `close_segment` 走错分支"这一整类假设。
3. **追失败分支**：把 `record` 的每个 `return false` 走一遍（建目录失败、磁盘不足、开文件失败、封装器打开失败、sidecar 写失败、`rename` 失败），找"失败但留下半成品"的路径 —— 参数集门槛、0 帧降级、`.tmp` 清删都是这一步发现的。
4. **构造负向场景去证伪**：不只测"能录"，还要测"不该录时是否真的没录"（磁盘不足 / 内存不足 / 没有编码包）和"不该依赖的没依赖"（`vi → record(nv12)` 不起 push）。7 个场景全 PASS 的矩阵在 TESTLOG §5.31。

一句话总结答法：**先证明"我以为的机制"真的成立（读代码 + 定位到行），再去构造"它不成立"的场景（负向测试）；两者都对上了，才算验证过。**

---

### 4.20 broker 没起时 `evs_comm` 报「运行中」却永久 `error` —— 重连为什么一次都没发生？

**现象**：先起 `evs_comm` 再起 broker（或 broker 被单独重启），日志只有一行
`部分通道启动失败: 连接 broker 127.0.0.1:1883 失败: Connection refused`，紧接着
`运行中（Ctrl+C 退出）`，然后**永远**是 `状态 通道=cmd → error`；broker 起来 3 s / 30 s / 10 min 都不会自己连上，只有重启进程才恢复。反方向（broker 先起）完全正常。

**根因原理**（到函数级）：`evs_comm` 的两段自愈路径互相不接。
- `CommBase::Start()`（`src/comm/comm_base.cpp:61-96`）：`DoStart()` 失败 → `SetLastError` + `SetState(kError)` + `return false`，**`rx_thread_` 从未创建**；
- 唯一的断线重连在 `MqttComm::ReceiveLoop()`（`src/comm/mqtt_comm.cpp:258-294`）里那段 `MOSQ_ERR_NO_CONN → mosquitto_reconnect`，**跑在接收线程里**。

于是「启动期连接失败」这条路径上没有任何执行者 —— 重连代码不是写错，是**没机会被执行**（自举依赖：只有连上之后才存在的线程，承载着「连不上时该怎么办」）。第二层原因：`kError` 在库里是**终态**，回到 `kRunning` 只能靠调用方再 `Start()`，而 `main_comm.cpp` 主循环原本只做 `nanosleep` + 等信号，没人看 `state()`。systemd 的 `Restart=always` 也无效——进程没退出。

**解决措施**（策略放进程层，库契约不动）：
1. `main_comm.cpp` 主循环每 200 ms 扫 `mgr.names()`，对 `state()==kError && !running()` 的通道按 `reconnect_delay_ms` 起步做**指数退避** `Start()`（1→2→4→…→30 s 封顶），成功即删记录、退避复位，日志带「第 N 次 / 多久后 / 上次错误」。**不改 `Start()` 的失败语义**，T6 的 43 项断言照旧（实测全 PASS）。
2. 先起 broker：新增 `evs-broker.service`（`Restart=always` + `Before=` 三个业务 unit），`evs.target` 用 `Wants=` 拉进同一事务；`evs-comm.service` 加 `After=/Wants=evs-broker.service`（**软依赖**，broker 停掉不连坐；绝不能 `Requires=`）。
3. 开发态 `make run-broker` / `run-all` 第一步起 broker + 端口就绪轮询。
4. **运行期**掉线重连也统一成指数退避（`MqttComm::ReceiveLoop`，原来是固定 1 s）：×2 增长、封顶 `min(max(base×8, 5 s), 30 s)`，成功后重订阅 + `ClearLastError()`，失败原因写进 `last_error()`。注意 `mosquitto_reconnect_delay_set()` 只对 libmosquitto 的 `loop_forever/loop_start` 生效，对这里手写的 `mosquitto_reconnect()` 无效。
5. 先用探针确认「上次连接失败后 `mosquitto_connect()` 可以再调」（实测 `rc=14` → 起 broker 后同一句柄 `rc=0`），才敢用「重试 = 再 `Start()`」这个最省事的方案。

**面试怎么讲**：「这是个**自举依赖**缺陷：重连逻辑写在接收线程里，而接收线程只在连接成功后才创建 —— 失败期没人干活。定位时我先看 `Start()` 的失败分支（确认线程没起），再看重连代码在哪（确认在 `ReceiveLoop`），两句话就能把『为什么一次都没重连』讲死。修法分两层：进程层做指数退避重试（库保持 `Start()` 返回 false 的契约，不污染语义），编排层用 `Wants=` + `Before=` 表达『broker 先起』，而**不用 `Requires=`**（否则 broker 一重启就把通信进程连坐停掉）。另外补一句工程教训：`Restart=always` 只治『退出』，不治『活着但僵死』，这类状态要靠状态机 + 重试去兜。」

---

### 4.21 纯 MQTT 客户端 `evs_comm` 启动就加载了 MPP —— 库边界该怎么划，怎么防止它退回去？

**现象**：`evs_comm`（只链 `common_api` + `comm_api`）与 `evs_upgrade` 启动时，日志最前面有一行
`mpp[..]: mpp_platform: client 12 driver is not ready!`；功能一切正常，`evs_comm` 能连 broker、`evs_upgrade --status`
`exit=0`。`Evs_media` 打印这行是合理的（它真的用 MPP），问题在于**不碰视频的进程也在加载硬件编解码库**。

**根因原理（到函数级/文件级）**
- `src/common/frame_mem.cpp` 的 `pool::FrameMemAlloc/Free/Deinit` 在 `#if defined(EVS_FRAME_MEM_MPP)` 下调用
  `mpp_buffer_group_get_internal / mpp_buffer_get / mpp_buffer_put / mpp_buffer_group_clear`；
  拆分前它编进 `common_api`，且 `src/common/CMakeLists.txt` 写的是
  `target_link_libraries(common_api PUBLIC ${MPP_LIBRARIES})`。
- 于是 `libcommon_api.so` 的 dynamic section 有 `NEEDED librockchip_mpp.so.1`。
  **`DT_NEEDED` 是库级、链接期事实**：只要有一个 TU 引用了 `mpp_*`，整库就带上这条依赖，
  "谁调用 FrameMemAlloc"和它无关。
- `PUBLIC`/`PRIVATE` 只控制 CMake 的**传递性**（include 路径、链接行是否传给使用者），
  **不会重写已生成的 `NEEDED`** —— 实测改成 `PRIVATE` 后 `readelf -d` 里那条仍在，这条"教科书修法"在本题无效。
- 动态链接器先按 `NEEDED` 递归加载（跑各库的 `INIT_ARRAY`），再进 `main()`。MPP 的平台探测就在 `INIT_ARRAY` 里，
  所以"进程没调用 MPP"挡不住它被加载：依赖继承自**链接图**，不是**调用图**。
  验证方式：一个只 `-lrockchip_mpp` 的空 `main()` 也会打印这行（证明与业务代码无关；`client 12` 是平台表下标不是错误码）。

**解决措施**
1. 按"谁真的分配帧"重新划库（不是按目录）：新增 `frame_pool_api` = `MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`，
   MPP 用 **PRIVATE**、`EVS_FRAME_MEM_MPP` 只给它；`common_api` 只留 crash / configmgr / preprocess。
2. 头文件不搬家（仍是 `src/common/MemManager/`、`src/common/frame_mem.h`），两库都 PUBLIC 暴露同样搜索路径 → 调用方 include 零改动；
   依赖单向（`frame_pool_api` 不依赖 `common_api`：profiler 是 header-only）。
3. 使用者按需链：`pipeline_api`（`MemQueue::getBlock/pushFrame`、`FrameBuffer::Allocate`）、`evs_media`（`MemManager::MemInit/FreeMem`）、
   `decoder`（`rk_mpp_decoder.cpp:104` / `ffmpeg_decoder.cpp:62` **栈上** `FrameBuffer`，析构就要 `FrameMemFree`）。
   **判据不是"include 了 MemPool.h"，而是"这个 TU 里有没有构造 `FrameBuffer` / 调 Allocate / 用 MemQueue"**。
4. 加 `scripts/tests/run_t8_deps.sh`（12 条静态断言，`readelf`/`nm -D`/`ldd`），并入 `make test`；
   并做了负向实验（用 `libframe_pool_api.so` 冒充 `libcommon_api.so` → 6 条 FAIL），证明守卫**真能抓回退**。
5. 结果：`libcommon_api.so` 的 `NEEDED` 只剩 `libstdc++/libgcc_s/libc/ld-linux`；`evs_comm`/`evs_upgrade` 的
   `ldd` 递归无 MPP/FFmpeg/ZLM/frame_pool；`evs_comm` 日志首行直接是 `[crash] 崩溃处理已安装…`；
   `evs_media` 仍有 `[FrameMem] backend: MPP DRM buffer group …` + `FreeMem: 释放 50 块 / 100 个槽位`（功能未受影响）；
   T6 43 项、T8 12 项全 PASS。

**面试怎么讲**：*"这是**依赖泄漏**：库边界按目录划，不按消费者集合划，结果帧内存池的 MPP 依赖被通信/升级进程继承。
定位三步：`readelf -d` 看 `DT_NEEDED` → 追是哪个 target 链了 MPP → 确认 `PUBLIC→PRIVATE` 无效（`NEEDED` 是链接期事实，
改可见性只影响传递性）。修法是按'谁真的需要'拆库 + 单向依赖，再把这条边界写成 `readelf`/`nm -D`/`ldd` 断言放进 CI。
一句话结论：**架构约束不能只写在文档和 `PUBLIC/PRIVATE` 上，要能被构建产物验证**，否则下一个人把文件挪回去就静默复发。
另外注意用 `dlopen` 根治不是免费的：那是把链接期错误推迟到运行期，板端上不值得。"*

---

### 4.22 RGA 能裁剪却不能填充/混合 —— 同一个句柄，为什么只有 `imcrop` 成功？

**现象**：给 OSD 节点做板端能力探针（2026-12-02），同一个 `rga_buffer_t`（`wrapbuffer_fd` + 内存池的
dma-buf fd + `im2d` 1.9.1），`imcrop` 1:1 拷 640×360 / 720p / 1080p 全部成功，像素逐行比对一致
（0.124 / 0.368 / 0.775 ms，30 次平均）；但 `imfill` / `imfillArray` / `imrectangle(thk=-1)` /
`imrectangle(thk=2)` / `imrectangleArray` 共 6 个变体**全部返回 EIO**，`imblend` 只有 RGBA→RGBA 成功、
RGBA→NV12 与 `imcvtcolor` NV12↔RGBA 也 EIO。另有一条更诡异的：`wrapbuffer_virtualaddr`（CPU 虚拟地址）+
`imfill` **在 libRGA 内部 SIGSEGV**。

**根因原理（到调用级）**
- `dmesg` 给了直接证据：`rga: Failed to map attachment, ret[-5]` + `rga_mm_map_dma_buffer core[4]`。
  `-EIO` 来自 **dma-buf attachment 映射失败**，不是参数校验错（参数错会是 `EINVAL` 并且库侧
  先报 `Invalid parameters`）。也就是说：句柄合法、fd 合法、格式合法，是 RGA 用的**那条映射路径**
  在这个缓冲区上走不通。
- `imcrop/imcopy` 属于 **RGA2/RGA3 的普通搬运模式（bitblt）**，走 direct 模式即可；而
  `imfill/imrectangle`（填充）与 `imblend`（alpha 混合）、`imcvtcolor`（色彩空间）在 RGA3 上会落到
  **带 CSC/端口混合的 RGA2 通道 / 需要额外的 attachment 或虚拟地址**，于是额外做一次
  `rga_mm_map_dma_buffer` → 在 MPP DRM 池块（`mpp_buffer_group_get_internal` 的 group buffer）上失败。
  一句话：**同一条"库调用"并不对应同一套驱动路径**，能不能跑取决于这张 buffer 支持哪种 attachment 方式。
- `wrapbuffer_virtualaddr` 直接段错误则是库的问题：`im2d` 在拿不到 `dma_buf` 时对
  `va` 的处理没有兜底（`imcheck` 之后仍进入映射流程），这是**库内崩溃**，不是调用方越界
  —— 所以节点代码里绝不能为了"试试能不能用"去乱试 API 组合，必须先把能力矩阵探明再写。

**解决措施**
1. **不猜，先探**：写一次性探针（`/tmp` 下，不入库）把 6 类调用 × 3 种 buffer 来源（池块 fd / 虚拟地址 /
   自建 `malloc` 缓冲）跑一遍，并把 `dmesg` 的 `rga:` 行一起抓 —— 只有 dmesg 能区分"参数错"和"映射错"。
2. 把结论固化成**约束**写进 `module_osd.h` 的成本表注释和 `DESIGN_OSD.md` §2：
   **只有 PiP（1:1 `imcrop`）走硬件，文字 / 框 / 十字 / 半透明混合一律 CPU 直写 NV12**；
   `engine.blend` 的 `auto/cpu/rga` 三个值当前**语义等价**（都走 CPU），字段留着等后续标定。
3. PiP 设计成**两段式**（`src → 本节点私有 pip_buf → dst`）：`imcrop(src,dst,rect)` 的 `rect` 同时是
   源裁剪框和落位，`src_rect` 与 `dst_rect` 重叠时会读到已被自己覆盖的像素；两段式把重叠变成两次
   不相交搬移，不依赖驱动对重叠 src/dst 的处理策略。
4. 文档口径改硬：`ROADMAP.md` 原先写"RGA 叠加 + `stb_truetype`"、"先做板端 PoC 验证 RGA 能否把 RGBA
   叠到 NV12"——探针结论是**不能**，于是把该段改成"CPU 直写 + 只有 `imcrop` 可用"，并标注这是
   实测约束而非偏好。**错误的乐观假设留在文档里比没有文档更危险。**

**面试怎么讲**：*"RGA 的能力不是'支持/不支持'两个状态，而是**按调用 × 缓冲区来源**的一张矩阵。
我一开始按文档以为 `imcrop/imfill/imblend` 都能用，探针打了脸：同一个句柄 `imcrop` 好、`imfill` 全 EIO。
关键手法是**别只看返回值，去看 dmesg** —— `Failed to map attachment, ret[-5]` 一眼区分'我的参数写错了'
和'这张 buffer 喂不进这条驱动路径'。结论是硬件只用在 1:1 拷贝上（PiP），逐像素的绘制反而 CPU 更快，
因为每次 RGA 调用都有固定开销（ioctl 往返 + 任务提交，本节点没单独标定，属量级判断）。还有一个反面教材：
`wrapbuffer_virtualaddr + imfill` 直接在库内 SIGSEGV，
说明**能力探针必须放在一次性脚本里跑，不能写成运行期'试试看'的降级循环**。"*

### 4.23 半透明 OSD 底条画出来偏深 —— 公式没错，错在"几个像素共享一对 UV"

**现象**：给 `module_osd` 写 S2 像素基元（2026-12-02），`draw_box` 用 `alpha=128`、蓝底（U=90,V=240）
画在灰底（U=V=128）上，按公式 `(90*128+128*127+127)/255` 应得 **U=109**，实测 **96**。
亮度混合值（Y=126）完全正确，只有色度偏；而且**随绘制次数单调退化**，4×4 块里四个色度单元一个比一个深。

**根因原理（到函数级位置）**
- `src/common/preprocess/frame_drawer.cpp` 的 `locate_pixel()` 表达了 4:2:0 的共享规则：
  对 `x&~1`、`y&~1` 取单元起点，所以 `(0,0)/(1,0)/(0,1)/(1,1)` 返回**同一个 `uv` 指针**。
- 而第一版混合循环是**行优先、逐像素**：`for y { for x { *up = blend(*up, fg, a) } }`。
  半透明混合是读改写，对同一个 `uv` 做 4 次读改写 =
  `bg*(1-a)^4 + fg*(1-(1-a)^4)` → **alpha 复合 4 次**（a=0.5 时等效 0.94）；
  而 Y 每个像素只混 1 次（0.5）。同一块像素亮度对、色度错 → 看上去"颜色发闷/偏深"。
  数字链：`U: 128→109→99→96→94`。
- 这不是公式错，是**遍历顺序 × 存储布局**的交叉错：两个模块各自正确，组合起来错。
  且天然"自愈"于小面积 / 高 alpha 场景，很容易被当成"颜色调深了点"。

**解决措施**
1. 写入侧改成 **色度单元优先遍历**：外层 `cy/cx`（各自对齐偶数），内层只走落在区域内的 2×2 像素；
   亮度逐点混合，**色度每单元只写一次**。
2. **不用 `visited` 去重表**：第一版试过"记住上一个写过的单元指针"，结果跨行就漏 ——
   一行最后一个单元是 `uv[2]`、下一行第一个单元是 `uv[0]`，指针比较判不出"已混过"（U 仍掉到 99）。
   改遍历顺序是**结构性**保证：同一单元在嵌套循环里只被访问一次，不依赖状态。
3. 把"共享"写进函数契约：私有原语拆成 `put_pixel()`（只写 Y；BGR888 目标写整像素三通道）与
   `put_chroma()`（只写 UV，注释写明"调用方保证每单元只调一次"）。不透明路径继续 `fill_span()` 逐行整段写
   （同单元重复写同值幂等，不必单元优先）。
4. 断言写**具体数值**而不是返回码：T9 新增 J7（U=109 / V=184 / 四个单元 U 全 109）与
   J7b（半透明空心框内部单元保持 128、边框单元 109）。只断言"返回 OK"永远抓不到这类错。

**面试怎么讲**：*"半透明底条偏深，我先算公式——公式没问题；再看存储布局，NV12 的 UV 是 2x2 共享的，
而我按行按像素做 read-modify-write，同一对 UV 被混了四次，等于 alpha 复合四次，亮度却只混一次。
判据很硬：U 应该 109，实测 96，而且随写入次数单调变。修复我没加去重集合（跨行会漏，第一版就漏了，
掉到 99），而是把遍历顺序改成**色度单元优先**——外层单元、内层 2x2 像素，每个单元天然只写一次，
是结构保证而不是状态保证。然后把原语拆成'只写 Y'和'只写 UV 且每单元一次'，把共享约束写进函数契约。
这类 bug 的通用教训是：**凡是几个像素共享一个存储单元的格式（NV12/NV21/YUV420P 的色度，
以及 plana 格式的子采样平面），叠加/调色这类读改写操作必须以单元为粒度。**"*


### 4.24 `scale=2` 的文字底条只有字宽一半 —— "测量"和"绘制"用了两套几何口径

**现象**：给 `module_osd` 接 S4（2026-12-02），目视验收时发现 `pre::OsdRenderer::draw_banner()`
（整行底条 + 文字）在 `style.scale=2` 下底条只有字形宽度的一半，右半截字直接压在原画面上；
`scale=1` 时完全正常。字的位置、大小、颜色都对，只有背景条宽度不对。

**根因原理（到函数级位置）**
- `src/common/preprocess/osd_renderer.cpp` 里"文本宽度"有两个口径：
  - 排版口径 `text_width()`：`glyph.advance` 直接求和，返回**1x 像素**宽度；
  - 绘制口径 `draw_text()` / `draw_glyph()`：`x += glyph.advance * scale`，按放大倍数步进。
- `draw_banner()` 用 **`text_width(text) + pad*2`** 算底框宽，却用 `draw_text()`（带 scale）画字 →
  两者**只在 `scale=1` 时相等**。同函数里高度那行是 `font_height() * scale + pad*2`（正确），
  宽高两个方向口径不一致，本身就是漏乘的线索。
- 默认 `scale=1` 时数学上恒等，所以任何"断言底条存在/返回 OK"的测试都过；只有放大 + 深背景
  + 真看画面才会暴露 —— 这是**默认参数掩盖口径不一致**类缺陷。

**解决措施**
1. 底框宽度改成 `text_width(text) * scale + pad * 2`，与绘制口径对齐；原地写注释说明"必须乘 scale，
   否则 scale>1 时底条比字窄"，防止后人"简化"回去。
2. 顺带统一"半透明底条"的两条路径：逐字形底块原来硬编码 `alpha=255`，改成读新增的
   `TextStyle::bg_alpha`，与 `draw_banner()` 一致。
3. 验收方式升级：S4 不再只看返回码，而是**录一段 `.nv12` 逐像素采样**（按颜色分类统计命中数与
   bounding box）+ 用 `enable=false` 做**负向对照**，证明判据不是素材自带颜色（TESTLOG §5.37）。
   同时给 T9 加 K 段 21 项断言（`draw_once()` 层面：enable=false 全帧 `memcmp` 0 差异、
   PiP 逐像素一致、源越界不改帧、缺字体只跳文字）。

**面试怎么讲**：*"OSD 放大 2 倍时底条只覆盖半个字。根因是同一份文本宽度有两个口径——测量函数返回
1x 宽度，绘制函数按 scale 步进；我用测量口径算底框、用绘制口径画字，scale=1 时两者恰好相等，
所以默认配置永远测不出来。修法是把底框宽度乘回 scale，让尺寸与绘制同源。更值得讲的是怎么发现的：
我意识到'返回值 OK'这种断言对绘图没意义，于是改成录一帧 NV12 直接数像素——五类元素各自统计颜色
命中数和 bbox，PiP 要求源/目标逐像素相同，再跑一遍 enable=false 做负向对照证明判据有效。
这件事的通用教训是：**有'测量'和'绘制'两套几何的地方，尺寸必须来自同一个口径；
而绘图类改动必须落到像素判据上，返回码是会骗人的。**"*


### 4.25 加了 `include` 后自检 8 条断言全红，真程序却是对的 —— 自检链到了几周前的 `.so`

**现象**：给 `NodeConfigManager` 加「节点配置外置 + 按通道选择」（`node.json` 里 osd 只写
`{"include": "osd.json"}`）。`cmake --build out` 后真程序 `out/bin/evs_media` 日志明确打出
`[configmgr] 节点 pipelines[0].nodes[2].config 的配置来自外部文件 ../config/osd.json ← channels["0"]`
和 `← general`，`osd0`/`osd1` 照常叠加；但 `scripts/tests/run_t3_node_json.sh` 新增的 8 条断言
**全部 FAIL**，报的症状是"`include` 还在配置里、没展开"。

**根因原理（到文件级位置）**
- `scripts/tests/run_t3_node_json.sh` 编译验收程序时写死 `-L build/lib` 和
  `-Wl,-rpath,"$ROOT/build/lib"`（`run_t2_node_config.sh` 同）。仓库在 `45a070c`（2026-11-12）把默认
  构建目录改成 `out/`，脚本没跟着改，而 `build/` 这个历史目录还在 → 脚本**不报错**，只是链到了
  几周前的 `build/lib/libcommon_api.so`。
- 动态链接是链接期事实：产物里记 `DT_NEEDED libcommon_api.so` + `DT_RUNPATH=/…/build/lib`。
  只要该目录里有同名库，加载器**不会**去看 `out/lib`。于是"源码改了 / `make` 过了"与
  "自检跑的是哪份代码"完全解耦。
- 之所以看着像"断言写错了"：T3 的**旧断言**（节点数、`vi.src` 前缀、端口）用旧库也全 PASS；
  只有我新加的、依赖新代码的断言才红。若这次没加新断言，脚本会一直"绿"。
- 同类事实见 §4.21 / BUG_CASES §2.20：`NEEDED` 与 rpath 是链接/加载期信息，改可见性、改注释都动不了它。

**解决措施**
1. 两个脚本改成可覆盖构建目录：T3 `LIB_DIR="${LIB_DIR:-$ROOT/out/lib}"`；T2 `BUILD="${BUILD:-out}"`，
   并同步 `-L` 与 `-rpath`（`rpath` 必须与 `-L` 指向同一目录，否则运行期又会去别处找）。
2. 重跑：T3 **116 项 PASS / fail=0**、T2 `ALL PASS`、T9 172 项、T8 13 项；真程序日志与断言一致。
3. 流程固化：`scripts/tests/README.md` §3 从"已知不一致"改成"假绿灯"警示，并给反查手法
   `ldd $OUT_DIR/t3_node_json | grep common_api`；T1/T5 仍写死 `build/` 已标为待办。
4. 断言设计上加了一条"只有新代码才能满足"的项（`include` 已展开 + 元素数证明未合并），
   这样旧库必然红，能立刻区分"代码没生效"与"断言写错"。

**面试怎么讲**：*"改完配置管理器，真程序日志证明两个通道分别走了 channels 和 general，但我的自检脚本
新加的 8 条断言全红。我没有先改断言——先怀疑自检和真实程序不是同一份代码。查下来脚本写死了
`-L build/lib`，而 build 是几周前的历史构建树；动态库按 DT_RUNPATH 只认同名 .so，
我 make 出来的新库根本没被加载。把构建目录改成 `${BUILD:-out}` 后 116 项全过。
这件事的教训：**验收脚本必须链接'正在构建的目录'，而且至少有一条断言只有新代码才能满足**，
否则旧产物也能全绿，你永远不知道自检到底测了谁；看到'真程序对、自检错'时，
先怀疑工具链而不是先改断言——改断言等于把正确行为改成错误基线。"*

### 4.26 OSD 参数抽成 `osd.json`：通道专属为什么是"整段替换"而不是"深合并"

**现象**（需求形态）：四路视频分辨率不同（ch0 1080p 摄像头、ch1~ch3 1024×576 文件源），
OSD 配置如果写在 `node.json` 里，要么每路复制一整段 `elements`，要么四路共用一份——而
`elements` 的坐标是**绝对像素**（1080p 准星在 960,540；576p 应在 512,288），共用一份必然有一半是错的。

**根因原理 / 设计取舍**
- 叠加元素的位置/尺寸与分辨率强绑定，所以"配置"天然带**通道**维度：需要"通用通道参数 +
  通道专属覆盖"两层，且覆盖必须**可预测**。
- 深合并（把 `channels[id]` 递归 merge 到 `general`）的问题不是实现难，而是**结果不可读**：
  `elements` 是数组，合并要定义"按索引替换？追加？清空？"；一旦按索引替换，
  `general` 加一个元素就会改变所有通道的下标含义，配置之间产生**隐式耦合**。
  一旦画面出错，得同时读两个文件、按合并规则推演才能说出"到底哪个元素生效"。
- 所以选择**整段替换**：`channels[id]` 命中就完全不用 `general`，两者都没有才回落 `{}`（节点用自己
  默认值，osd 即 `enable=false` 纯透传）。规则一条，排查只需看"命中哪个分支"。
- 同时把机制做成**通用**（`NodeConfigManager::ExpandInclude()`，任何节点可用），而 `include`
  必须是**该段唯一键**（`_comment` 除外）：不允许"一半内联一半外置"，否则"哪个键赢"又变成隐式规则。

**解决措施**
1. `src/common/configmgr/node_config_manager.cpp`：新增 `DirOf()` / `JoinPath()`（路径相对
   **主配置文件所在目录**，与 cwd 无关，`out/` 里跑 `../config/node.json` 与仓库根等价）、
   `ExpandInclude(cfg, channel, base_dir, where, err, used)`；`ParseV1` 增 `base_dir` 形参；
   节点循环里先 `ExpandInclude`，**仅内联配置**再 `ExpandRefs`（外部文件已按自身根展开过）。
2. `config/osd.json`：`general`（ch1~ch3 576p：text"EVS" + crosshair(512,288) + box）+
   `channels["0"]`（1080p：text"CAM0 1920x1080" + crosshair(960,540)，**故意没有 box**）；
   `node.json` 里 ch0/ch1 都只写 `{"include": "osd.json"}`（ch1 是新加的，用来跑 general 分支）。
3. 可观测：加载时打印 `[configmgr] 节点 <where> 的配置来自外部文件 <path> ← <general|channels["N"]>`，
   出问题第一眼就知道走了哪一支。
4. 验收分两层：配置层（T3 B2 段 8 项：`include` 已展开 / 首元素文本 / **元素数 = 2 vs 3** 证明没合并）；
   画面层（录 `.nv12` 采样：general 的 crosshair 71/71、box 116/116 命中；`channels["0"]` 的
   crosshair 71/71 命中而 **general 的 box 命中 0/116** —— 这 0 才是"替换不合并"的直接证据）。

**面试怎么讲**：*"OSD 配置我从主配置里抽成了单独文件，支持'通用通道参数 + 按通道覆盖'。
关键决定是覆盖做成**整段替换**而不是深合并：元素坐标是绝对像素，合并看似省事，但数组的合并语义
（按下标替换还是追加）会让配置之间产生隐式耦合——我加一个通用元素，就可能悄悄改变某一路的画面，
而错误只在画面上看得出来。整段替换只有一条规则：命中通道就用它，没命中就用通用，都没有就用节点默认。
为了排查方便，加载时打印每个节点到底走了哪一支；验收也做了负向证据——通道专属里故意不放通用里的那个
box，然后去录下来的帧里数黄色像素，命中 0 才证明真的没合并。机制本身做成通用的 include，
任何节点都能用，且要求 include 独占该段，不允许'一半内联一半外置'。"*

### 4.27 画中画搬到 RGA：`imcrop` 一次不够，还要两条"参数下限"

**现象**
1. 按 S0 探针的结论「`imcrop` 1:1 可用」写第一版硬件 PiP，结果图块**总是出现在中转缓冲左上角** ——
   目标偏移根本没被用上。
2. 改成两段式后，用测试里 128×64 的 DRM 帧跑，`imcrop` 返回 `IM_STATUS_FAILED`；
   libRGA 打印 `RGA_BLIT fail: Invalid argument`，dmesg 是
   `RGA_MMU unsupported memory larger than 4G!`、`job buffer map failed!` —— 像是"这块缓冲的物理地址在 4G 以上"。
3. 换缓冲、换 `wrapbuffer_fd` 的 stride 写法都照样失败；直到把 rect 宽度从 64 调到 68 才一次成功。

**根因原理（到函数级）**
- `src/pipeline/module_osd/osd_rga.cpp` 的 `crop_to_origin()` 里，`imcrop(src, dst, rect)` 的 `rect`
  **只约束源**，目标固定落 `(0,0)`。S0 的探针把 dst 开成与 src 同尺寸，于是"落点 = 裁剪偏移"
  这个假象成立（`rect.x/y` 恰好相同），语义矛盾没暴露。PiP 需要 src/dst 偏移不同 → 只能
  `improcess`（`srect` / `drect` 独立，见同文件 `paste_from_origin()`）。
- RGA3 的 rect **宽度下限是 68**（本板实测 66 FAILED / 68 SUCCESS，与 rect 高、缓冲尺寸、stride 都无关）。
  这解释了为什么 128×64 的测试帧必失败：宽度 64 已在下限之下。
- 中转缓冲的 stride **必须 16 对齐**：`stride == w`（68）时 `imcrop` 失败，补到 80（逻辑宽仍 68）
  就成功且逐像素一致。`wrapbuffer_fd(fd, w, h, fmt, wstride, hstride)` 里 `w` 是逻辑宽、
  `wstride` 才是行跨度，混成一个值就踩这条。
- dmesg 里的「memory larger than 4G / job buffer map failed」是 job 提交失败的**连带信息**，
  不是根因 —— 判据应该是"单维变量二分"，不是报错文本。

**解决措施**
1. `draw_pip()`（`module_osd.cpp`）的硬件门禁写死两条硬条件：`w >= kRgaMinRectWidth(68)`、
   目标框整体在帧内（RGA 不做裁剪，越界会写到别的内存）；不满足**直接走 CPU**，
   不往驱动里塞注定失败的 job（否则每帧一次 EIO + 刷日志）。
2. `ensure_pip_buf()` 改成 `FrameBuffer::Allocate(w, h, FMT_NV12, kPipBufStrideAlign(16))`，
   wrapbuffer 时把 `pip_buf_.stride[0]` 单独传；逻辑宽高仍是用户配的值。
3. 失败语义：两段式任一段非 OK → `++pip_fallback_count_` + **只告警一次**（带 `last_error()`）
   → 本帧落回 CPU（`pip_copy_cpu()`，S4 原实现一字未改），视频不断流。
4. 夹具与判据：T9 新增 L 段 19 项 —— L5 用「同一份帧、同一份配置，RGA 与 CPU 各画一次再整块
   `memcmp`」当判据（含 src/dst 相交场景）；L6 专门锁 `align=16`（改回 1 立刻红）；
   并暴露 `pip_stats()` / `pip_backend()`，因为 CPU 兜底后像素断言同样全绿 ——
   只有计数能证明"这次是硬件画的"。
5. 端到端：`file → osd(pip 320×180) → record{nv12}` 真跑一遍，日志
   `[OsdNode] PiP 后端: rga`、无回退告警、`osd0 ≈ 0.76~1.20 ms/帧`、24fps 不掉帧，
   录下来的 `.nv12` 第 10 帧目标区与源区 **Y/UV 0 不一致**。

**面试怎么讲**：*"画中画从 CPU 拷贝换到 RGA 时踩了三次。第一次是语义：`imcrop` 的 rect 只裁源，
目标永远落原点，我误以为它能'从 A 搬到 B'——真正的搬移要用 `improcess` 给独立的源矩形和目标矩形，
所以我做成两段：先裁到一块私有中转缓冲（顺带避免帧内自重叠），再贴到目标偏移。
第二次是尺寸：测试帧 128×64 上必失败，dmesg 指向'内存地址大于 4G'，很像环境偶发；
我把变量拆成单维探针分别扫缓冲尺寸、stride 写法、rect 尺寸，最后发现是**rect 宽小于 68 一定失败**——
这跟驱动里 colorfill 那条 68 边界是同一类参数约束。第三次是 stride：中转缓冲按 68 分配也失败，
补到 16 的倍数（80）就过，说明 wrapbuffer 的逻辑宽和行跨度必须分开传。
这三条现在都写进代码：宽度不够直接走 CPU（不塞注定失败的 job）、中转缓冲按 16 对齐、
两段任一失败只告警一次并回退 CPU。验收我加了'谁画的'计数，因为 CPU 兜底后画面看起来完全一样，
只比像素的话，硬件路径死了也发现不了。"*



### 4.28 「运行期改 OSD 参数 + 关机落盘」怎么做得既不撕裂画面，也不少写一个字节

**现象**
1. 需求是「上位机发指令 → 关 OSD / 只关光标 / 换颜色」，而 S1~S5 的配置是 `set_data` 一次编译、
   运行期只读（`enable_` / `elements_` 都是节点成员），改配置只能改文件 + 重启进程。
2. 直接给 `elements_` 加锁是最直觉的做法，但绘制线程每帧要遍历 element 几十次存取 —— 细粒度锁
   既容易和"元素被删掉"的下标错位撞上，又把热路径搞复杂。
3. 落盘更绕：节点拿到的只是**一段 JSON**（`NodeConfigManager::ExpandInclude()` 展开后的
   `channels["0"]` 段），谁也不知道它来自哪张文件的哪一段；而且 `config/osd.json` 同一份文件
   里还有 `general` 段给别的通道用，写错一段就把 ch1~ch3 一起改了。

**根因原理（到函数级）**
- **并发**：`OsdNode::run()` 里 `params_.snapshot()` 返回 `shared_ptr<const OsdConfig>`，
  整帧使用同一份；热更走 `OsdParams::ApplyPatch()` → `Commit()` → `snapshot_ = make_shared<...>()`
  **整份替换**。老的快照在最后一帧用完自然析构 —— 读写分离不靠锁粒度，靠"不可变对象 + 引用计数"。
  C++14 没有 `atomic<shared_ptr>`，但"锁内拷指针、锁外整帧用"已经满足一致性：绘制线程永远不会
  看到"改了一半的 elements"（下标错位 / 新颜色配旧几何这种）。
- **原子性**：`ApplyPatch()` 全程在 `raw` 的**副本**上合并，`ParseOsdSegment()` 通过才 `Commit`。
  所以"第 1 条 enable=false 合法、第 2 条 select 越界失败"时，第 1 条也不会生效 —— 这是控制面
  该有的语义（要么整条指令生效，要么整条拒绝），也是 T9 M5 的判据。
- **回写定位**：`ExpandInclude()` 展开成功后把 `_include_file`（`realpath` 后的绝对路径）与
  `_include_key`（`channels/<ch>` / `general` / 空 = 整文件）注入到段里 —— 只有它知道来源。
  这两个键以 `_` 开头（与 `_comment` 同类元信息），`hot_dump()` / `Persist()` 都会剔掉。
- **回写安全**：读原文件 → 只替换目标段 → 先 `doc.dump()` 再 `json::parse` **自检一次** →
  `.tmp` + `fsync(file)` + `rename` + `fsync(dir)`。任何一步失败都**不覆盖**原文件（现场比
  "写进去一半"重要）。
- **两个只有真做才发现的细节**：① 旧段的 `_comment` 必须带进新段，否则一次热更把用户的说明
  抹了；② `nlohmann::json` 的对象是 `std::map`，`dump()` 会按 key **字典序重排**整份文件 ——
  值不变但手写格式会变，所以只在 `dirty()` 时写（没热更过的进程一个字节都不碰、mtime 不动）。

**解决措施**
1. 新增 `src/pipeline/module_osd/osd_params.{h,cpp}`：数据结构从 `module_osd.h` 搬来（避免两份定义）
   + 新增元素 `id` / `id_explicit`（显式 id 优先，否则自动 `<type>#<下标>`，这样"关光标"能按
   类型名/名字/下标三种方式寻址，且不写脏用户的配置文件）+ `OsdParams`（`Load` / `snapshot` /
   `ApplyPatch` / `SetEnabled` / `SetElementEnabled` / `SetElementColor` / `Dump` / `Persist`）。
2. 解析/校验从 `module_osd.cpp` **整段搬**到 `osd_params.cpp`：配置文件和热更必须走同一个
   `ParseOsdSegment()`，否则会出现"文件里被拒、热更却能塞进去"的两套口径；错误串格式也统一
   （`elements[2].rect: 宽必须 > 0`），可直接回给上位机。
3. 节点侧：`set_data` = `params_.Load()`；`run()` / `draw_once()` 每帧取快照；
   `draw_frame/draw_element/draw_pip` 改成收 `const OsdConfig&`；`open_font(const OsdFontCfg&)`
   + `maybe_reload_font()`（只比三个字段，变了才重开字体）；`stop()` 里 `Persist()`
   （先停线程再写盘，避免"写盘参数"和"最后一帧参数"错开），析构再调一次是幂等的。
4. 新增 7 个 `hot_*` 入口（线程安全）：整节点开关 / 单元素开关 / 改颜色 / 通用 patch /
   `hot_dump()` 回执 / `dirty`·回写目标查询 / `hot_save_now()`。**媒体进程不接通信**，
   只留接口 —— 将来 `evs_comm` 收到指令后调它们。
5. 验收：T9 新增 **M 段 65 项**（全量 256 项 PASS）。关键判据：`enable=false` 后整帧 `memcmp`
   **0 差异**；改颜色后目标像素 `Y/U/V` 与 `rgb_to_yuv` 逐分量一致；非法 patch 后
   `hot_dump()` 一字未变；回写后"段内新值 + 注释保留 + `general` 段不动 + 无 `.tmp` + 往返一致"；
   `stop()` 自己回写；绘制线程与热更线程并发 300 次不撕裂。

**面试怎么讲**：*"OSD 参数要能在运行期改、还要关机后留着。我没给 `elements` 加细锁，而是把配置
做成一个可替换的不可变对象：绘制线程每帧开头拷一个 `shared_ptr<const Config>`，热更在写锁里
'拷一份 JSON → 改 → 用与配置文件完全相同的那套校验 → 原子换指针'。好处是绘制永远看到一致的
一份，失败时旧参数原样保留，不需要给热路径加锁粒度。落盘这块，节点本身只知道一段 JSON，
所以我让配置加载器在展开 `include` 时把'来自哪个文件的哪一段'（`_include_file` / `_include_key`）
注入进段里，关机时就能原位写回：读原文件→只换那一段→先自检能解析回来→`.tmp`+fsync+rename+fsync 目录。
还踩了两个细节：注释要随段带回去；`nlohmann::json` 会把 key 排序，所以只在真被改过时才写，
不然一次关机就把别人手写的格式全重排了。验收我用'整帧 memcmp 0 差异''非法 patch 后 dump 一位
不变''回写后往返一致''并发 300 次不撕裂'这些能红的断言，而不是只看日志。"*


### 4.29 一个端口要寻址三个进程：命令协议怎么分层，才不会互相"吃错命令"

**现象**
1. 要让上位机改 OSD 参数，就得先定"命令长什么样"。最省事的写法是"全局一个 `cmd` 枚举 + 一个
   `value`"，但仓库已经是三进程（`evs_media` / `evs_comm` / `evs_upgrade`），**一个 UDP 端口或
   一个 broker 上会同时出现三种进程的命令**，扁平枚举分不清"这条该谁处理"，最后只能靠 if 里
   手写区间判断，加一个进程就得改所有分发点。
2. 第二个坑是"参数怎么落到节点"：`OsdNode` 的 `hot_*` 接口有 9 个（`hot_set_enabled` /
   `hot_set_element_enabled` / `hot_set_element_color` / `hot_apply_patch` / `hot_dump` /
   `hot_dirty` / `hot_include_file` / `hot_include_key` / `hot_save_now`），如果协议层直接去调
   它们，协议层就得链 `pipeline_api`，而 `evs_comm` / `evs_upgrade` 只需要"解析命令"、
   **不该为了一个头文件把整条流水线（MPP / RGA / FFmpeg）拖进依赖闭包**。
3. 第三个坑是选择器语义：一开始想写"不填 selector = 全部元素"，真去读 `osd_params.cpp` 才发现
   `FindElements()` **要求 select 至少给 `id` / `type` / `index` 之一**，空 select 直接报
   `没有匹配的元素`。协议若按"空 = 全部"设计，第一个 `osd.color` 就会在真机上被打回。

**根因原理（到函数级）**
- **分层**：`cmd` 是 `uint16_t`，**高字节 = 目标进程**（`0x01xx` media / `0x02xx` comm /
  `0x03xx` upgrade），低字节 = 该进程里的参数号。这样"路由"退化成一次移位，
  `cmd_protocol.cpp:TargetOfCmd()` 一行就能答"这条归谁"；`ValidateEnvelope()` 再做一次交叉校验：
  `msg.target` 与 `cmd` 高字节不一致 → `kBadTarget`（防止 `evs_comm` 把 OSD 命令当自己的，
  也防止 `evs_media` 拿到升级命令后一动不动却不报错）。
- **通道**：`channel` 单独一个字段（`uint16_t`，`kChannelAll=0xFFFF` 表示"所有通道"），
  而不是塞进 `cmd` —— 因为"哪一路视频"和"改什么参数"是两个正交维度，塞一起会指数爆炸
  （`0x0101` × 4 路 = 4 个编号）。
- **值**：`CmdValue` 用 `ValueType` 标签联合（bool / int / 字符串），不用 `JSON` 直接穿透 ——
  协议层要先做**类型与范围**校验（`crosshair.size` 是 `1..4096`，和 `osd_params.cpp` 的
  `kMaxCrosshairSize` 一致），否则非法值一路传到 `ApplyPatch` 才被拒，回执里只能报一句
  含糊的 `elements[0].size: 越界`。
- **不链 `pipeline_api`**：`media_protocol.cpp:MediaParamToPatch()` 只负责把
  `{"param":"osd.enable","value":true,"selector":""}` 翻译成 `hot_apply_patch()` 认的
  patch JSON（顶层 `{"enable":true}`；元素级 `{"elements":[{"select":{...},"color":"#RRGGBB"}]}`），
  形状严格对齐 `osd_params.cpp:975`（顶层 `enable`）与 `:1052`（`elements[].select` + 字段合并）。
  翻译完就交棒给媒体进程，协议库自己不知道 `OsdNode` 长什么样 → `comm_api` 只多两个 `.cpp`，
  依赖闭包里不会出现 MPP / RGA / FFmpeg（T8 那套 `readelf` 守卫要能继续绿）。
- **选择器归一化**：`osd.color` 的 selector 为空时**必须**能落到一个具体类型，所以默认填
  `text`（`FindElements` 的硬约束决定的，见现象 3）；三个 crosshair 命令默认填 `crosshair`；
  `osd.enable` / `osd.patch` / `osd.query` / `osd.save` 都是"整节点"动作，带 selector 直接
  回 `kBadValue` 并在 `err` 里写 `selector: …`（**不做"忽略多余字段"**——控制面静默吞字段，
  排障时最费时间）。★ 协议层的 `CmdError` 只有 9 个值（`kOk` / `kBadVersion` / `kBadTarget` /
  `kUnknownCmd` / `kBadValue` / `kNoChannel` / `kNoElement` / `kNotReady` / `kRejected`），
  **没有** `kBadType` / `kOutOfRange` / `kBadSelector` / `kTooLong` —— 类型、范围、长度、
  selector 四类错误统一是 `kBadValue`，靠 `err` 的字段前缀（`cmd:` / `channel:` / `value:` /
  `selector:`）区分。这是刻意的：枚举值越少，上位机越好写 switch，而"到底哪个字段错了"由
  人能读的原文回答。
- **`gen` 填不出来的原因**：`OsdParams::generation()` 每次成功提交 +1，但 `OsdNode` 的 9 个
  `hot_*` 里**没有**把它转出来，所以回执里 `gen` 只能是 0。这不是协议设计问题，是"节点少一个
  转发函数"—— 记在 README §5 注 1，下一轮一行补上，不假装成功。

**解决措施**
1. 新增 `src/comm/protocol/`：`cmd_protocol.{h,cpp}`（信封 + 编解码 + 回执）、
   `media_protocol.{h,cpp}`（`MediaParam` 五条命令 + 预留段 + patch 翻译；**2026-12-09 已扩到 13 条并给每条加 `node` 归属**，见 §4.67）、
   `comm_protocol.h` / `upgrade_protocol.h`（空骨架，占住 `0x02xx` / `0x03xx`）+ `README.md`。
   **按进程分文件**是核心约定：加命令只动自己那一个文件，信封一行不改。
2. 严格校验、错误可定位：`DecodeJson` 只认 `v=1`；未知助记符 / 未映射的数值 → `kUnknownCmd`；
   类型不符 / 越界 / 超长（`selector` >96、文本值 >4096）**都归 `kBadValue`**，靠 `err` 前缀区分作用域
   （`cmd:` / `channel:` / `value:` / `selector:`）。全表只有 **9 个值**：`kOk` `kBadVersion` `kBadTarget`
   `kUnknownCmd` `kBadValue` `kNoChannel` `kNoElement` `kNotReady` `kRejected` —— 故意的，上位机的 switch
   越短越好维护，分类信息放 `err` 原文里而不是铺枚举。所有失败都带**原文**，直接可以回给上位机看。
3. 颜色只接受两种写法：`"#RRGGBB"` 或 `[r,g,b(,a)]`。这条是照着下游能力划的 ——
   `osd_params.cpp` 的颜色校验是 `sscanf("#%6x")`，协议层若放行 `"red"` / `"#FFF"`，
   真机上必然被打回，不如在边界就拒（并回 `FormatHexColor()` 归一化后的形式）。
4. 本轮**不进 CMake、不接总线、不订阅任何 topic**（README §7 写清了接线三步），
   用仓库外验收程序 `/tmp/t_cmd_protocol.cpp` 覆盖 8 条正向 + 10 条负向 + 回执编码 +
   `Encode→Decode` 往返：`g++ -std=c++14 -Wall -Wextra -Wswitch …` → **RC=0、0 warning**，
   运行 **RESULT: PASS**。**没有真跑 OSD 节点**——patch 形状是读 `osd_params.cpp` 核对的，
   真接线时必须按 README §5 再做一次落地像素验收（这是"没做就不许说已通过"的边界）。
5. 两条被纠正的判断写进 README §6 与 TESTLOG §5.42：① 没有"空 select = 全部"，
   `osd.color` 默认 `text` 且要求该通道真有 text 元素；② `gen` 暂时填 0。

**面试怎么讲**：*"我们有三个进程要共用一条控制链路，所以我没做一张全局命令表，而是把 cmd 做成
'高字节 = 目标进程、低字节 = 参数'，路由就是一次移位，再加一条信封校验挡住'目标与命令段不符'
的包。通道单独一个字段，因为'哪一路'和'改什么'是两个正交维度。第二个设计点是依赖方向：
协议库只负责把命令翻译成节点认的 patch JSON，不 include pipeline 的头，这样通信进程编进去也
不会把 MPP/RGA 拖进依赖闭包——我们有个 readelf 脚本守着这条。第三个点是别自己发明语义：
我原本想'不填 selector 就全选'，读代码发现下层要求至少给 id/type/index，于是改成默认落到 text，
并在 README 里写明这个通道必须真有 text 元素；颜色也只放行 #RRGGBB 和数组两种写法，因为下层是
sscanf("#%6x")。回执里我留了 gen 字段想证明命令真落地，但节点没转出 generation()，我就老实在文档里
写'现在只能填 0'，而不是编一个假的自增。"*

### 4.30 一个"只加几个文件、还没进 CMake"的改动，为什么最后改动了 6 个 md？

**现象**：2026-12-03 落协议层（`src/comm/protocol/`，5 个文件 + `README.md`，**没进 CMake、没接总线**）。
按当时的流程，收尾要"同步现状卡"——结果 `docs/HANDOFF.md` §0 / §1.9 / 附录 B、`.clinerules/00-handoff.md`、
`AGENTS.md`、`TESTLOG.md`、`INTERVIEW.md`、`src/comm/README.md` 各改一遍。量化审计：基线 `14c00ab`
被写进 **11** 个 md、`T9 256 项` 被写进 **11** 个 md；`.clinerules`（88 行 / 25,371 B）与 `AGENTS.md`
（36 行 / 20,604 B）里的「现状卡 + 工作树追加」互为近似重复，**约九成是同一段话的两个版本**——
改一行代码要同步 6 处散文，文档成本开始超过代码成本。

**根因原理**（到文件级）：
1. **没有"改动级别"概念，只有一种义务 = 回写全部文档**。规则写在 `docs/HANDOFF.md` R6 第 2 条
   （"同步更新 `.clinerules` 与 `AGENTS.md` 里的现状卡"）与 `.clinerules/00-handoff.md` 原「会话收尾」段：
   只要动了代码，义务清单就是全量，**与实际影响面无关**——没进构建的东西也被迫写进 §0 事实卡。
2. **同一事实有三个"真源"**：§0 事实卡本应权威，但两个入口文件各存一份"现状卡"，且由不同批次追加，
   内容已经漂移（`AGENTS.md` 停更在 OSD S0–S6 段的简版，`.clinerules` 有 S6 与协议层）。于是每轮都要
   判断"三份里改哪几份"，漏改就会出现自相矛盾的文档——同类事故已有前例（`run_t3_node_json.sh` 写死
   `build/lib` 造成假绿灯，见 B24）。
3. **文档按"主题"组织而不是按"变更"组织**：实现细节（谁做了什么、边界、验收数据）被塞进 §0 表格与
   入口文件；这两处本来是给"接手的人 30 秒看懂"的，越写越长反而破坏了入口的作用。

**解决措施**（2026-12-03，纯文档，按 §2.10 自身判级 = L-A）：
1. `docs/HANDOFF.md` 新增 **§2.10 文档义务分级**：**L-A** 内部/未入库试验（未进 CMake、未接总线、不改基线）
   → 只写 TESTLOG L1 一行；**L-B** 新能力（新模块 / 接口 / 构建目标）→ + `WORKLOG.md` 一条 + 模块 README
   + §1.9 一行；**L-C** 改基线（入库 / 依赖 / 进程结构 / 修 P0·P1 / 有原理含量的 bug）→ + §0 + §1.2 + 附录 B + STATUS。
2. 新建 `docs/history/WORKLOG.md` 作为**实现细节的唯一归属**（按时间正序、一条一个日期标题），
   把两处入口的历史段落**逐字搬过去**——不删内容，只搬家。
3. 入口瘦身成"指针 + 跳读表 + 硬约束"：`AGENTS.md` 20,604 B → **2,415 B（-88%）**、
   `.clinerules/00-handoff.md` 25,371 B → **5,764 B（-77%）**；两份 + 新建 WORKLOG 合计 45,975 B → 27,743 B（**-40%**）。
4. **同时改掉会再生产拷贝的规则**：R5 文档分工表登记 `WORKLOG.md`、R6 第 2 条改为"只有 L-C 才回写 §0"、
   §2.9 自检清单加"是否按 §2.10 判级"、`docs/README.md` 维护规则加一条判级——否则下一轮又会写回去。
5. 顺手纠正一处**文档不实**：本节前一条（§4.29）原写"类型不符 → `kBadType`；越界 → `kOutOfRange`；
   超长 → `kTooLong`"，而 `cmd_protocol.h` 的 `CmdError` **只有 9 个值**（这些情况全归 `kBadValue`，
   靠 `err` 前缀 `cmd:` / `channel:` / `value:` / `selector:` 区分作用域）。已当场改掉——
   **文档写错枚举比没文档更贵**，因为接手的人会照着错的写代码。

**面试怎么讲**：*"AI 深度参与开发后我遇到一次典型的文档熵增：一个没进构建的改动，收尾要在 6 个 md 里
各写一段散文，同一段话存在三份拷贝。我没有选择'更努力地同步'，而是先量化（grep 统计某个基线 hash
出现在 11 个文件里），再动结构：第一，给改动分级，级别决定文档义务，未进构建的一律只留一行测试记录；
第二，把实现细节从入口文件搬到一个按时间追加的 WORKLOG，入口只留指针，体量降了四成；第三，也是最关键的，
把会制造新拷贝的规则一起改掉——收尾流程、文档分工表、自检清单，否则下一轮必然写回去。顺带还发现一处
文档里写的错误码在代码里根本不存在，所以我现在要求文档里出现的枚举、字段名必须能 grep 到定义。"*

### 4.31 协议真源里为什么一条 topic 都没有？topic 该带动作名吗？

**现象**：被问「media 协议里怎么没有 topic」，去查 `src/comm/protocol/media.json`（唯一真源）——
**零个 topic**。而三份文档都写着 `evs/v1/media/cmd/{start,stop,set_osd}`：`DESIGN_IPC.md` §5.1 表 + §5.3 示例、
`DESIGN_PROCESS_SPLIT.md` §5.1、`src/comm/protocol/README.md` §4。更严重的是 `start` / `stop` / `set_osd`
这三个动作名在真源里**一个都不存在**（真实动作是 `osd.enable` / `osd.color` / `osd.crosshair.size` /
`osd.query` …）。附带查到 `media.json` 里有个**死键** `target`：`target→component` 改名后只剩
`gen_protocol.py` 的必填列表里还有它，**没有任何代码读它**。

**根因原理**（到函数级）：
1. **topic 里带动作段 = 同一事实两个可写位置**。动作已经是信封头 `action`（`u16`，`Envelope.action`，
   `ValidateEnvelope()` 的入参），topic 再写一遍名字就有两处能表达"要做什么"；
   两处不一致时**没有仲裁者** —— 实测就是漂了，而且没人发现，因为本轮之前**没有任何代码订阅过这些 topic**。
2. **真源边界画错**：`media.json` 覆盖了"命令表"（编号 / 助记符 / 值类型 / 范围 / patch 形状），
   却把"传输"留给文档。于是 topic 的真源变成 md，而 md **不会被 `gen_protocol.py --check` 比较、
   不会随代码编译验证**。任何"只存在于文档里的协议事实"都会漂，只是时间问题。
3. **改名后没清理旧键**：`gen_protocol.py` 的 `REQUIRED_KEYS` 还留着 `target`，校验只查"必填键是否存在"
   → 所有 json 都必须写一个没人读的键，校验反而更"绿"。**校验"存在"是很弱的校验，要校验"被消费"。**
4. **事件的 suffix 不是装饰**：`heartbeat` / `offline` 必须 `retain=1`、`stats` 必须 `retain=0`。
   这些策略只有和事件编号**同表**才能保持同步；写进部署脚本/运维文档就是第二个真源。

**解决措施**（2026-12-03，L-B；已随 `43383a2` 入库）：
1. `media.json` 增 `transport` + `events[]`（6 条 `0x01A0`–`0x01A5`，每条
   `suffix`/`qos`/`retain`），删 `target`；`gen_protocol.py` 生成 topic 常量
   （`kMediaTopicCmd/Report/Evt` + 两个通配）+ `MediaEvent` 枚举 + `kMediaEvents[]` + `MediaEventTopic()`
   （switch 返回**静态字符串**，运行期不拼串）。`transport` 同日晚又改成
   `directions{cmd,report,evt}.{segment,table}`，把"方向 → 表"变成可校验字段（见 §4.32）。
2. 动作**不进 topic**：方向段只有 `cmd` / `report` / `evt`（`TopicDir` 固定三值，生成器拒绝重名；
   `ack` 于同日改名为 `report` —— 它表达"结果上报"而不是"确认收到"）。
3. **交叉自检**：topic 第 3 段与信封头 `component` 同源（同一个 json 的 `component` 键）；
   `cmd::ParseTopic()` 解段、`cmd::CheckTopicComponent()` 比对 —— 否则「订阅 `comm/cmd`、
   信封却带 `component=media`」会被 comm 执行 = **跨进程越权**。
4. 撞号**两处拦**：生成时 `validate_events()`（与 commands 交叉比对，一次列全）、运行期
   `ValidateMediaEventTable()`（用 `FindSpec` 反查命令表，防"生成物被手改"）。
5. 验收：4 TU + 临时测试 `g++ -std=c++14 -Wall -Wextra` **RC=0 / 0 warning**、39 项断言全 PASS、
   `--check` RC=0、4 个负向 json（撞号 / suffix 含 `/` / 方向重名 / 编号出段）**全部报错且一次列全**。
6. 边界（不许当成已实现）：`evt` **只有表没有收发器**（无发布函数、无 `suffix→EventSpec` 反查）；
   `Decode*` 只解 cmd 方向，`action=0x01A3` 进去会被判 `kUnknownCmd` —— 事件不是命令，设计如此。

**面试怎么讲**：*"我给设备做了套命令协议，真源是一份 json，脚本生成枚举和查表函数。有天被问
'协议里怎么没有 topic'，我去查，json 里真的一条 topic 都没有，而三份文档都写着 `.../cmd/{start,stop,set_osd}`
—— 这三个动作名在协议里一个都不存在，真实动作是 `osd.enable`、`osd.crosshair.size` 这些。
也就是说 topic 的真源一直是文档。两条教训：第一，topic 里不该带动作名，动作已经是报文头里的编号字段，
topic 再写一遍就是同一个事实两个可写位置，不一致时没有仲裁者；第二，任何只存在于文档里的协议事实都会漂，
只是没人订阅过所以没暴露。修法是把 topic 也搬进 json：加 `transport` 段生成主题常量，加一张事件表把
编号、子主题、QoS、retain 放一起——retain 这种策略是事件语义的一部分，不该散在运维脚本里。再加一条
交叉校验：topic 第三段必须等于报文头里的 component，否则'订阅 comm 的命令主题、却带 media 的报文头'
就能跨进程越权执行。顺带删掉一个改名遗留的死键——它只在生成器的必填列表里，没有任何代码读它，
属于'校验存在'给的安全感假象。"*




### 4.32 `transport.cmd` 和顶层 `commands` 是什么关系？映射为什么不能放消息里？

**现象**：`media.json` 里 `transport.cmd` 是裸字符串 `"cmd"`，顶层表叫 `commands` —— 两者之间
**没有任何机器可校验的链接**。读者只能靠"`cmd` 和 `commands` 长得像"去推断"这条路走命令表"；
写成 `"command"`（少个 `s`）`--check` 照样是绿的；`report` 方向干脆没有表，只能靠 README 散文解释。
用户原话：*"别人一看只能靠猜。"*

**根因原理**（到字段级）：
1. **方向与表是两个概念，原来只表达了一个**。`transport` 描述"地址"，`commands[]` / `events[]`
   描述"消息类型"，而"这条路承载哪种消息"完全缺失 —— 信息不在真源里，就只能靠约定俗成。
2. **为什么不能给 `commands[]` 每条加 `"transport": "cmd"`**：同一条命令**同时出现在两个方向**上 ——
   `osd.enable (0x0101)` 在 `cmd` 方向是"把 OSD 打开"，在 `report` 方向是"`osd.enable` 的执行结果"
   （`EncodeResultJson` 把请求的 `action` 原样回带，等价于 HTTP 的 response）。
   给它标一个方向，`report` 方向无处安放；标两遍就得写两个不同的值，字段语义直接崩。
   **方向是通道的属性，不是消息的属性。**
3. **主流协议都这么做**：AsyncAPI 3.0 把方向提升为 `operations`（`action: send|receive` +
   `channel: $ref` + `messages: [$ref]`），2.x 是 `channel.publish.message.$ref`；OpenAPI 3 是
   `requestBody` / `responses.200` 各自 `$ref`；gRPC 是 `rpc M(Req) returns (Resp)`。
   **没有一家把方向标在消息定义上**，全都标在"通道 / 操作 / 方法"这一侧。
4. 顺带的收益：映射一旦是数据，就能生成成运行期表 —— 下一轮的 `evt` 分发器要"按方向选表"，
   否则只能 `switch` 硬编码，而硬编码的 `switch` 就是第二份真源。

**解决措施**（2026-12-03 晚，L-B）：
1. `transport` 从 `{"root":…, "cmd":…, "report":…, "evt":…}` 改成
   `{"root":…, "directions":{"cmd":{"segment":…,"table":"commands"}, …}}` ——
   每个方向显式写明它的 topic 段与承载的消息表，**键 / 段名 / 表三者在同一处，无冗余**。
2. `validate_transport()` 强制四条（一次列全）：方向键必须正好三值、`segment` 合法且互不相同、
   `table` 必须指向**真实存在的表**、**每张表至少被一个方向引用**（死表报错）。
3. 生成 `DirectionSpec{segment, table}` + `kMediaDirections[]` + `FindMediaDirection(const char*)`；
   用法链：`ParseTopic() → TopicDir → ToString(dir) → FindMediaDirection() → ->table`。
4. 验收：4 TU `-Wall -Wextra` **RC=0 / 0 warning**；测试 **53 passed / 0 failed**（新增 10 条）；
   `--check` **RC=0**；**6 个负向 json**（缺方向 / 表名写错 / 段重复 / 死表 / 未知方向 / 段非法）
   **全部 exit=2，报错精确到 json 路径**。
5. 边界：`MESSAGE_TABLES` 是生成器里的硬编码常量（加第三张表要人工确认，见 README §6 第 11 条）；
   该轮仍未进 CMake、未接总线（随后已随 `43383a2` 进 `comm_api` 并接上 `evs_media`）。

**面试怎么讲**：*"我的协议真源里有 `transport.cmd` 字段和一张 `commands` 表，看着挺对，但两者之间
没有任何机器可校验的链接 —— 读者只能靠'名字像'去猜，拼错了也不报错。有人问我这俩到底什么关系，
我发现我答不上来，因为真源里压根没写。第一反应是给每条命令加个 direction 字段，立刻发现不行：
同一条命令既走命令方向（请求）又出现在上报方向（结果回带），一条消息怎么能同时属于两个方向？
标两遍就是自相矛盾。所以方向是通道的属性，不是消息的属性。主流协议都这么切：AsyncAPI 3.0 把方向
做成 operation，在 operation 上引用消息类型；OpenAPI 是 requestBody 和 responses 各自引用；
gRPC 是 rpc 的请求响应位置。我把 transport 改成每个方向显式写 segment 和 table，让生成器强制四件事：
方向键必须正好三个、段名不能重、table 必须指向真实存在的表、每张表必须被至少一个方向引用 ——
最后这条抓住了死表。映射变成数据之后还能生成成 C++ 表，下一轮写事件分发器就不用 switch 硬编码选表了。"*


### 4.33 把删掉的表键放回 json，生成器既不报错也不生成 —— 白名单外的键没有任何消费者

**现象**：删掉 media 协议的 `evt` 方向与 `events` 表（6 条上报搬进 `reports[]`）后做负例验收，
其中一条是「把 `events` 键加回 json」，**预期报死表**，实测 `rc=0` 正常生成、`--check` 照样绿。

**根因原理（到函数级）**：`scripts/protocol/gen_protocol.py` 的所有表知识都来自顶部硬编码的
`MESSAGE_TABLES = ("commands", "replies", "reports")`。`validate_transport()` 里的死表检查
是 `for tbl in MESSAGE_TABLES: if tbl not in used: bad(...)` —— 它遍历的是**白名单**，
不是「json 里实际有哪些表」；`gen_header()` / `gen_source()` 也只按下标取
`doc["commands"]` / `doc["reports"]`。于是白名单外的顶层键**没有任何代码读它**：
「这张表不该存在」与「这张表不存在」在生成期是同一件事 —— 都没人碰它，也就都不会报错。

**解决措施**：在 `validate()` 加两条检查（一次列全风格）——
① 已知废弃键残留就报错并给出新键名（`events` → `reports`、`event_segment` → `report_segment`、
`event_enum` → `report_enum`、`event_array` → `report_array`）；
② 通用兜底：顶层出现「像消息表」的键（非空 `list`、首元素是带 `id` 的 `dict`）却没登记进
`MESSAGE_TABLES` → 报错。② 的形状判据刻意避开 `notes`（`list of str`）与 `limits` / `id_segment`
（`dict`），所以不必维护第二份白名单。验收：3 个新负例全部 `exit=2` 且报错含关键词，
正例 `--check` 仍 RC=0。

**面试怎么讲**：*"我删协议里一条上行通道，验收时把删掉的表键又加回 json，本以为会报错，
结果它安安静静生成成功了。查下去发现生成器的所有表知识都来自一个硬编码白名单，
白名单外的顶层键没有任何代码读 —— 所以'这张表不该存在'和'这张表不存在'是同一件事：都没人碰它。
这比报错危险，因为报错会逼你处理，静默只会让人以为删干净了。我加了两条检查：一条点名叫出
已废弃的键并给出新键名，一条用形状判据兜底（顶层非空数组、元素带 id，就算一张没登记的表）。
教训是：删功能时不能只删消费者，还得留一条'旧键还在'的守卫，否则删除永远静默不彻底。"*

---

### 4.34 协议写着"`seq=0` 不要求回执"，那这个判断该由哪一层执行？

**现象**：命令通道接上后，发一条**不带 `seq`** 的 `osd.color`，颜色正常改了，但
`evs/v1/media/rpy` 上仍收到一条回执 —— 体里**没有 `seq`**，订阅方无法把它关联到任何请求。
而 `Envelope::seq` 的注释（`src/comm/protocol/cmd_protocol.h:108`）和 `protocol/README.md:230`
都写着"0 = 不要求关联回执"。

**根因原理（到函数级）**：`EncodeResultJson()`（`src/comm/protocol/cmd_protocol.cpp`）里只有
`if (res.hdr.seq != 0)` —— 它决定**写不写这个字段**；"发不发这条消息"由
`media_command_bridge.cpp:268` 那个**局部 lambda** `send_result` 的三个调用点
（信封解码失败 `:319` / `no_channel` `:334` / 正常结果 `:410`）各自 `SendText` 决定，三个点都没看 `seq`。
也就是说"不要求回执"这条**发送策略**从来没有执行点，被误当成了编码器的语义。
更深一层：**回执是被请求的，不是被产生的** —— 请求方用 `seq` 表达"要不要关联"，
响应方必须先读请求再决定发不发；原实现把决定权交给"字符串能不能拼出来"（永远能拼）。

**解决措施**：把判断提到 `send_result` 的**第一件事**（`:273`）：

```cpp
const auto send_result = [this, &msg](unsigned int ch, evs::cmd::CmdError c,
                                      const std::string &e, bool dirty) {
    if (msg.hdr.seq == 0)   // 0 = 不要回执（Envelope::seq 的声明 / protocol/README.md §5.1）
    {
        std::cout << "[media/comm] seq=0（不要求回执）→ 不回执，code="
                  << evs::cmd::ToString(c) << std::endl;
        return;
    }
    ...
};
```

三个理由：① **不放进 `EncodeResultJson`** —— 编码器是纯序列化职责，加"发不发"的副作用会让
"只想拿字符串自己发"的调用点被无声吞掉；② **放 lambda 入口而不是每个调用点** —— 入口是三条路径的
唯一公共点，一处判断全覆盖，避免"只修了正常路径"；③ **不回执但必打一行日志** ——
`seq=0` 的调用方本来不要回执，这行日志就是"命令到底到没到"的唯一线索。
验收（TESTLOG §5.50）：`seq=77` → 恰 1 条回执且带 `seq`；不带 `seq` → 命令生效、
**0 条回执**、日志出现 `seq=0（不要求回执）`。对外契约写进 `protocol/README.md` §5.1 + §6 第 12 条。

**面试怎么讲**：完整版见 `docs/history/BUG_CASES.md` §2.28（B28）的"面试怎么讲"段。
一句话版本：**"写进注释的语义必须有明确的执行点，而且这个执行点要放在所有路径都必经的地方；
否则它只是愿望。"**

### 4.48 RGA 预处理每帧都 `Invalid argument`，把能换的都换了一遍——最后发现是 `wstride` 的单位错了（2026-12-06）

**现象**：AI 节点（`module_ai`）P2 打通推理链，第一步 `improcess(NV12 1920×1080 → RGB888 640×640)`
（目标缓冲是 `rknn_create_mem` 的 dma-buf，因为 NPU 要直接读）**每一帧都返回 `IM_STATUS_FAILED`**，
librga 只打一句 `RGA_BLIT fail: Invalid argument`。换了七种组合都不行：dst 从 MPP 缓冲换 rknn 缓冲、
src 也换 rknn 缓冲（排除 MPP）、复刻 P0 验过的 RGBA→RGB888 组合、`importbuffer_fd(fd, size)` 显式给尺寸、
dst stride 试 2048/2560 —— 全是 `FAILED`。

**根因原理（到函数级位置）**：`im2d` 的 `wstride` 语义是**像素/行**，字节步长由 librga 按像素格式
自己乘（RGB888 ×3、RGBA ×4）。代码把**字节步长**（`640*3=1920`）当像素传了进去
（`ai_preprocess.cpp` 里 `wrapbuffer_fd(dst_fd, dst_w, dst_h, RK_FORMAT_RGB_888, dst_stride, dst_h)`，
而 `dst_stride` 传的是 `in_w*3`），于是驱动认为一行 1920 像素 → 要求
`1920 × 640 × 3 = 3,686,400 B`，而 dma-buf 只有 `1,228,800 B` → `rga_job_commit` 在 **map 阶段**失败
（`dst channel map job buffer failed!`），返回用户态就只剩 `EINVAL`。

关键证据**只在 `dmesg` 里**（用户态 dump 里的 `rect/format/buffer` 全都"看起来正确"）：

```
rga: Only get buffer 1228800 byte from dma_buf_ptr = …, but current image required 3686400 byte
rga: memory param: w = 1920, h = 640, f = RGB888(0x2), size = 0
rga: ID[6606]: dst channel map job buffer failed! → submit failed!
```

反直觉点：**NV12 按像素给恰好等于字节**（1 B/样本），所以 OSD 的 PiP（NV12→NV12）一直是对的；
只有 24/32bpp 格式才暴露 3/4 倍差异 —— "照抄一份能跑的参数"正好会踩这个坑。
更隐蔽的是**返回成功也可能错**：`320×320` 那次因为缓冲（1,638,400 B）恰好大于错误要求（921,600 B），
校验通过、`status=1`，但行宽是错的 → **画面静默变花**。

**解决措施**：
1. `AiPreprocess::nv12_to_rgb888` 的 `dst_stride` 语义改成**像素**，参数闸门从
   `dst_stride < dst_w * 3` 改为 `dst_stride < dst_w`，并把"驱动内部会乘 bpp"写进头文件注释
   （让下一个人改代码时看得见）。
2. letterbox 的落笔区域另开参数（`dst_x/dst_y/dst_rect_w/dst_rect_h`），不再把"矩形"和"步长"
   压进一个数里。
3. 定位手法固化：**尺寸矩阵探针**收敛变量（固定源、只改 dst 尺寸/格式/分配大小）+ **去看 `dmesg`**
   （用户态只回 `FAILED`，驱动会直说 `required … vs buffer …`）+ 用**纯色单值断言**确认行宽真的对了。
4. 写进 `DESIGN_AI` §8 坑 9 与模块 README §7：凡 fd/虚拟地址包装，`wstride` 一律给像素数。

**面试怎么讲**：完整版见 `docs/history/BUG_CASES.md` §2.40（B40）。
一句话版本：**"`EINVAL` 不一定是参数写错，可能是参数单位和驱动理解的不一样；
这种错用户态看不出来，只在 `dmesg` 里 —— 而且它可能返回成功、只是画错。"**



## 5. 这个项目到底"碰没碰内核"？（面试最容易被追问的一块）

### 5.1 一句话结论

**这是纯用户态程序，没有内核模块、没有写驱动；但它直接使用内核 ABI——V4L2 的 `ioctl` + `mmap` 是"用户态直接跟驱动对话"的典型代码；另外三条链路（MPP / ZLMediaKit / FFmpeg）在库内部大量使用内核子系统。**
所以准确的自我定位是：**"做过用户态与内核的交界层"**，而不是"做过内核开发"。这个区分一定要说清楚，否则一追问 `file_operations` 就崩。

| 层级 | 内容 | 在仓库里能看到吗 |
| --- | --- | --- |
| **直接** | `/dev/video*` 的 V4L2 全流程：`open/ioctl/mmap/munmap/close` | ✅ `v4l2_capture.cpp`（全文 276 行） |
| **直接** | 信号（`SIGINT/SIGTERM`）、线程、`usleep`、`clock_gettime`（`steady_clock`） | ✅ `main_node.cpp`、各节点 |
| **间接** | MPP（`/dev/mpp_service` ioctl + DMA 堆分配）、ZLM（epoll/socket）、FFmpeg（read/mmap/pthread） | ❌ 库内部，仓库里只有 C API 调用 |
| **完全没碰** | 内核模块、字符设备驱动、设备树改动、`io_uring`、eBPF、`/dev/mem` | — |

### 5.2 直接碰内核：V4L2 的完整时序（能背下来就赢一半）

`V4l2Capture::open()` → `read_frame()` → `close()` 这条线就是标准 V4L2 流式 IO（`v4l2_capture.cpp`）：

| 步骤 | 代码 | 内核侧发生了什么 |
| --- | --- | --- |
| 打开设备 | `::open("/dev/video0", O_RDWR \| O_NONBLOCK)`（:73） | V4L2 驱动 `open`，返回文件描述符 |
| 设格式 | `VIDIOC_S_FMT`（:89，强制 `V4L2_PIX_FMT_YUYV`） | 驱动校验/协商格式，写入 `fmt.fmt.pix`（**必须回读**，见 P1-4） |
| 设帧率 | `VIDIOC_S_PARM`（:100） | 驱动调整 `timeperframe` |
| 申请缓冲 | `VIDIOC_REQBUFS`，`count=4`，`V4L2_MEMORY_MMAP`（:112） | **驱动**分配 4 块 DMA 缓冲（videobuf2 的 `vb2_dma_sg_alloc` 之类） |
| 查缓冲 | `VIDIOC_QUERYBUF`（:127） | 得到每块的 `length` 与内核偏移 |
| 映射 | `mmap(NULL, length, PROT_READ\|PROT_WRITE, MAP_SHARED, fd, offset)`（:131） | 把 DMA 缓冲映射进进程地址空间，**不拷贝** |
| 入队 | `VIDIOC_QBUF`（:136） | 把空缓冲还给驱动：`vb2` 队列 |
| 开流 | `VIDIOC_STREAMON`（:142） | 启动 DMA，硬件开始往缓冲里写 |
| 取帧 | `VIDIOC_DQBUF`（:176） | 阻塞/非阻塞地取一块"已填满"的缓冲 |
| 复用 | `VIDIOC_QBUF`（:241） | 用完还回驱动，形成**4 缓冲流水** |
| 释放 | `munmap`（:265）+ `::close`（:271） | 解除映射；缓冲由驱动在 `close` 时回收 |

**要点**：`REQBUFS` 之后缓冲归**驱动**所有，只有 `QBUF` 之后驱动才能往里写；`DQBUF` 拿到的缓冲在 `QBUF` 之前**仍然是你的**——所以中间任何失败分支都必须 `QBUF`（本仓库在 `BindMemory` 失败和 `sws_scale` 行数异常两处都补了，`v4l2_capture.cpp:207`、`:223`），否则 4 块缓冲用完之后 `DQBUF` 永远拿不到帧，表现为"采集卡死"。

### 5.3 `mmap` 这一层，面试官最爱问什么

1. **为什么不用 `read()`？** `read()` 会把每帧从内核缓冲**拷一次**到用户缓冲；`mmap` 是把 DMA 缓冲直接映射进进程，零拷贝。补充一个常被忽略的点：`close(fd)` 之后映射**仍然有效**（映射持有 `struct file` 的引用），但**不能再用这个 fd 发 ioctl**（EBADF）——所以工业写法是先 `munmap` 再 `close`（本仓库 `close()` 就是这个顺序）。
2. **`MAP_SHARED` 与 `MAP_PRIVATE` 的区别？** 共享映射才看得见驱动的写入；`MAP_PRIVATE` 是写时复制，用来采视频会拿到永远不变的旧数据。
3. **`mmap` 之后数据什么时候可见？** 对 `MAP_SHARED` + 非一致 DMA 的平台，驱动在 `DQBUF` 前会做 cache 同步（`dma_sync_single_for_cpu`）；用户态**不需要**手动 `msync`/清 cache——但如果你自己做 DMA-BUF 导入给 RGA，cache 一致性责任就转到你的调用路径上。
4. **`DQBUF` 失败为什么不能 `continue` 空转？** 本仓库 `O_NONBLOCK` + 失败 `usleep(2000)`（:179），属于**忙等 + 固定退避**；正确做法是 `poll(fd, POLLIN, timeout)` 睡在驱动的事件上（P1-3 已记录，未做）。这也是"非阻塞 IO 的正确姿势"标准答案。
5. **为什么是 4 块缓冲？** 驱动在填一块、你这在消费一块、队列里还有备用的；太少会丢帧（`DQBUF` 拿不到），太多增加延迟和内存。4 是延迟/吞吐的折中（V4L2 常见 3~8）。

### 5.4 间接碰到的内核子系统（说得出名字就够，别硬编细节）

| 子系统 | 谁在用 | 与本项目的关系 | 面试可讲的点 |
| --- | --- | --- | --- |
| `/dev/mpp_service`（Rockchip VPU） | `librockchip_mpp` | `MppEncoder` / `MppDecoder` 每帧 `encode_put_frame` / `decode_get_frame` | MPP 是**厂商私有 ioctl**：用户态下发寄存器配置，VPU 中断回填，缓冲来自 DMA 堆（中断路径与实测见 §5.8） |
| DMA 堆（`/dev/dma_heap/*`，老内核是 ION） | `librockchip_mpp` | `mpp_buffer_get()` 一次 6 MB 的物理连续缓冲 | 为什么必须**物理连续 + 对齐**：VPU/RGA 只认物理地址；这也是"零拷贝要 DMA-BUF"的原因 |
| socket / epoll | ZLMediaKit 静态库 | RTSP 服务端收发 RTP | ZLM 内部 epoll 事件循环，我们的 `mk_media_input_h264` 是线程安全的入队，不是直接 `send()` |
| 文件 IO / page cache | FFmpeg（mp4 文件源） | `av_read_frame` 读本地 mp4 | 文件源"想读多快就多快"，所以**必须靠 `ViNode` 的 fps 节流**，否则 3 路文件源会瞬抽干池子（DESIGN §11.3） |
| 调度器（CFS） | 所有节点线程 | 每节点一个线程，阻塞在 `condvar`/`ioctl` 上 | 30fps 是软实时；`sleep_for` 精度约数十 µs~ms，**不能**当作帧同步的硬保证 |
| procfs / sysfs | 运维与测试 | `/proc/<pid>/status`、`/proc/loadavg`、`/sys/class/thermal/*` | 实测阈值表就是读这三个（DESIGN §11.4） |

### 5.5 内核向连环问（10 问 · 每题给"能站住"的答法）

1. **"你们这个项目要不要写驱动？"**
   不要。RK3588 上摄像头走标准 UVC/V4L2 驱动、编码走 MPP、网络走内核协议栈。我们做的是**用户态把这些能力编排起来**；唯一"贴内核"的代码是 V4L2 的 `ioctl + mmap`。
2. **"`ioctl` 和 `read/write` 有什么区别？"**
   `read/write` 是字节流；`ioctl` 是**命令 + 结构体**的控制通道：`VIDIOC_S_FMT`、`VIDIOC_REQBUFS` 都是"带参数的命令"，返回值和结构体回填共同表达结果。V4L2 是典型的 ioctl 型设备。
3. **"为什么 V4L2 要 `QUERYBUF` 再 `mmap`，不能直接 mmap？"**
   得先知道每块缓冲的 `length` 和内核偏移（`buf.m.offset`），`mmap` 的 `offset` 必须是页对齐的缓冲偏移；`QUERYBUF` 就是拿这两个数。
4. **"`munmap` 和 `close` 的顺序有讲究吗？"**
   先 `munmap` 再 `close` 更清晰（本仓库 `close()` 里就是这个顺序，`v4l2_capture.cpp:263-273`）。技术上先 `close` 映射也还在（映射持有 `struct file` 引用），但**再发 ioctl 会 EBADF**，而且驱动的缓冲要等最后一个引用释放才回收。
5. **"非阻塞 `DQBUF` 拿不到帧，返回什么？你怎么区分'没帧'和'真错'？"**
   返回 `-1` 且 `errno == EAGAIN`（`O_NONBLOCK`）；本项目只 `usleep(2000)` 后返回 `false`，**没有区分 errno**——这是可改进点（`poll()` + 区分 `EAGAIN`/`EIO`）。
6. **"`select`/`poll`/`epoll` 怎么选？"**
   一个 fd：`poll` 足够；本项目只有一路 `/dev/video0`，所以 `poll` 就够，`epoll` 是给"成千上万连接"用的（ZLM 内部就是 epoll）。
7. **"设备树（DT）跟你有什么关系？"**
   关系只在"设备节点是谁"：`/dev/video0` 由 DT 里的 camera/CSI 节点 + 驱动 probe 出来。**改 DT 不在本项目范围**，但要知道"换一路 CSI 摄像头可能换的是 `/dev/videoN`"，所以配置里 `vi.src` 是**可配**的（`dev:/dev/video0`）。
8. **"怎么确认摄像头真的在出 YUYV 1080p30？"**
   `v4l2-ctl --list-devices` 找节点、`v4l2-ctl -d /dev/video0 --list-formats-ext` 看支持项、`v4l2-ctl -d /dev/video0 --get-fmt-video` 看当前格式；`dmesg | tail` 看驱动 probe/带宽报错。这些命令在 `docs/ops/COMMANDS.md` §6 有。
9. **"用户态怎么知道自己用的内存有没有泄漏到内核？"**
   用户态泄漏看 `mallinfo2`；内核侧看 `/proc/meminfo` 的 `Slab`/`SUnreclaim` 与 DMA 预留（`/proc/meminfo` 的 `CmaTotal/CmaFree`）。DMA 缓冲泄漏的典型表现是 `CmaFree` 单调下降——MPP `mpp_buffer_put` 漏调就会这样。
10. **"实时性怎么保证？要不要 `SCHED_FIFO`？"**
    当前 30fps（33ms 预算）+ CFS 足够；要更稳就提升采集/编码线程优先级（`pthread_setschedparam`）并绑核（`taskset`），代价是可能饿死其它线程。本项目**没做**，也不建议在没实测前做。

### 5.6 能主动说的加分点（面试官会眼前一亮）

- "我们的池块**本身就是 MPP 的 DMA 缓冲**（`mpp_buffer_get` 从 DRM 堆分配，`common/frame_mem.*` 是唯一分配边界），所以硬件模块能直接 import：`mpp_buffer_get_fd()` → RGA `importbuffer_fd()` → `wrapbuffer_handle()`，缩放 / 格式转换 / 裁剪 / 粘贴都实测通过，**既不需要物理地址，也不需要 memcpy**。剩下的零拷贝两处还没做：编码器侧 `mpp_frame_set_buffer` 直接吃池块（省掉 4 路 1080p 约 360 MB/s 的整帧拷贝），采集侧 `VIDIOC_EXPBUF` 导出的 DMA-BUF 直接灌池——这是 ROADMAP 明确项。"
- "踩过 RGA 的硬坑：**RGA3 不接受宽度 < 68 的矩形**（64、66 都被驱动拒成 `RGA_BLIT fail: Invalid argument`，68 起才过，高度没这限制）；另外 `imblend()` 没有 rect 参数，会按整块 dst 算缩放比，64×32 贴到 720p 上直接报 `scaling more than 1/16 ~ 16 times`，必须用 `improcess()` 显式给 `dst_rect`。"
- "板端 `/usr/local/include/rockchip/` 下那 17 个 RGA 头是 **0 字节空壳**（只有 MPP 头正常），`find_path` 照样命中并误判 `RGA_FOUND`——所以我们的 CMake 必须校验头文件非空或试编。"
- "V4L2 的非阻塞 `DQBUF` 失败我只做了 `usleep(2ms)` 退避，**这是已知缺陷**（STATUS P1-3）；正确的是 `poll()`，因为它能区分超时与错误，也不会有固定延迟。"
- "`VIDIOC_S_FMT` 之后我没有回读 `fmt.fmt.pix.width/height`——驱动可能协商成别的分辨率（P1-4）。这在 UVC 摄像头上很常见，是典型的'用户态假设 ≠ 硬件实际'。"

### 5.7 不能吹的边界（说错就掉分）

| 别说 | 因为 |
| --- | --- |
| "我写过 V4L2 驱动 / 字符设备" | 仓库里没有内核模块，`file_operations`、`vb2_ops` 都没出现 |
| "我改了设备树" | 没有 `.dts` 文件 |
| "我们做了 DMA-BUF 零拷贝" | 编码前是显式 `memcpy`（`rk_mpp_encoder.cpp:203-216`） |
| "MPP 的 ioctl 细节我很熟" | 仓库只调 C API；`/dev/mpp_service` 的 ioctl 编号、寄存器布局都在库里 |
| "用了 io_uring / eBPF" | 一处都没有 |

### 5.8 内核中断：会问到哪一层 + 10 问速答

> 先给结论：**仓库里没有一行 ISR、没有驱动、没有 `.dts`；但整条链路是「中断驱动」的**。所以面试官通常不会让你写 `request_irq`，而是顺着「你怎么拿到一帧」往下追 2~3 层。追到哪一层停取决于岗位；**答不上来的地方要主动划边界**（话术在本节末）。

**按岗位判断会被问多深**

| 面试岗位 | 问到概率 | 会追到哪 | 你的落点 |
| --- | --- | --- | --- |
| 嵌入式 Linux 应用 / 音视频 | 高（80%+） | 追 2~3 层就停 | 本节前 4 问 + 实测数据 |
| 嵌入式 BSP / 驱动 | 必问 | 上下半部、`file_operations`、`smp_affinity` | 讲链路 + 划边界；`IRQF_ONESHOT`、GIC 寄存器别背 |
| 纯 C++ 后端 | 低（~20%） | 只问「信号算不算中断」「handler 里为什么不能 `printf`」 | 第 4、5 问；本项目 `crash_handler` 正好答得上 |
| 算法 / 平台 | 极低 | 不问 | 一句「编码在 VPU 里做，CPU 只搬指针」带过 |

**板端事实（本机实测，可直接报）**

```
内核        6.1.99-rockchip-rk3588        8 核：CPU0~3 Cortex-A55 @1.8GHz + CPU4~7 Cortex-A76 @2.35GHz
中断控制器  GICv3（SPI / PPI / SGI；网卡走 ITS-MSI Edge）
编码驱动    mpp_service mpp-srv / mpp_rkvenc2 rkvenc-ccu
解码驱动    mpp_rkvdec2 fdc30000.rkvdec-ccu（本项目没用：解码走 FFmpeg 软解）
摄像头驱动  rockchip-mipi-csi2-hw ... probe success, v4l2_dev:mipi0-csi2-hw
实测        4 路 1080p 跑 12s：rkvenc-core 中断 +1224（≈1 次/帧）；vepu / rkvdec / rga 全 0
```

**一帧数据的「中断路径」（能画出来就赢）**

```
CSI 摄像头 ──DMA──▶ vb2 缓冲（REQBUFS 之后归驱动所有）
                        │ 一帧填满
                        ▼
              硬件中断（GICv3，rockchip-mipi-csi2-hw）
                        │ 上半部：ack + 清状态
                        ▼
              下半部 / vb2 done 回调：标记 buffer done + wake_up()
                        ▼
   用户态线程被唤醒（waitqueue，TASK_INTERRUPTIBLE）→ VIDIOC_DQBUF 返回
                        ▼
   sws_scale 转 NV12 → 写池块 → VIDIOC_QBUF 还回驱动（4 缓冲循环）
```

编码侧同构：**池块（`mpp_buffer_get` 拿到的 DMA 堆缓冲）→ ioctl 下发寄存器 → VENC 硬件编码 → 完成中断（GICv3 133/136，`rkvenc-core`）→ MPP 库内部收到事件 → `encode_get_packet`**。
这就是「4 路 1080p 的 CPU 占比不高、30fps 还稳」的原因：**CPU 只在中断完成后搬指针**。

**10 问速答（每题 30 秒内）**

| # | 问法 | 能站住的答法 | 项目落点 |
| --- | --- | --- | --- |
| 1 | 一帧怎么从摄像头到你的进程？ | DMA 填满缓冲 → 帧完成中断 → vb2 标记 done 并 `wake_up` → `DQBUF` 返回；`QBUF` 还回去形成 4 缓冲流水 | `v4l2_capture.cpp:176`、`:241` |
| 2 | `DQBUF` 阻塞时线程在干嘛？ | 睡在驱动的**等待队列**（`TASK_INTERRUPTIBLE`），不占 CPU；信号能把它唤醒成 `-EINTR` | 同上；本项目实际是 `O_NONBLOCK` + `usleep(2ms)` 轮询（P1-3 已知缺陷，应改 `poll`） |
| 3 | 中断为什么分上半部 / 下半部？ | 上半部**关中断**只做 ack / 清标志 / 唤醒，耗时活交给 softirq / workqueue / **threaded IRQ**；V4L2 的 vb2、MPP 都是「中断 + 线程化处理」 | 只讲原理，不吹实现 |
| 4 | 中断上下文为什么不能 sleep / `malloc`？ | 它没有自己的 `task_struct`、不参与调度，一睡内核直接崩；只能 `GFP_ATOMIC`、自旋锁。**用户态同构**：崩溃 handler 里也不能 `printf` / `malloc`，只能 `write` | `crash_handler.cpp:109-135`（自己写 hex/UTC，避开 `strsignal` / `localtime_r`） |
| 5 | `SIGSEGV` 算中断吗？ | **不算。** 它由 CPU 执行到那条指令时**同步**产生（异常 / trap），Linux 再转成信号；外部**异步**事件才是中断（IRQ） | `crash_handler.cpp:310-326`（解除屏蔽后重抛拿 core） |
| 6 | Ctrl+C 是中断吗？ | 物理层是键盘 / 串口中断，但到你程序已经是**软件中断（信号）**：tty 驱动给前台进程组发 `SIGINT` | `media_service.cpp:129-130`，handler 只写 `sig_atomic_t`（`:40-44`） |
| 7 | 网络包怎么到 ZLM？ | 网卡 **MSI 中断** → NAPI（**中断 + 轮询混合**，防中断风暴）→ socket 唤醒 → epoll 就绪 → ZLM 工作线程 | 库内部，点到为止 |
| 8 | 你怎么证明中断在工作？ | `/proc/interrupts` 前后取差：4 路跑 12s，两个 `rkvenc-core` 合计 **+1224 ≈ 1 次/帧**；`rkvdec-core` / `vepu` 为 0 也解释得通（软解 / H.264 不用 VEPU） | 本节「板端事实」 |
| 9 | 中断亲和 / 实时性怎么保证？ | 我们**没做**：30fps 属软实时，CFS 够用；要做就 `irq_set_affinity` / `smp_affinity` + 采集线程 `pthread_setschedparam` + `taskset` 绑核，代价是可能饿死其它线程 | 诚实说没做（§5.7） |
| 10 | 中断风暴 / 丢帧怎么查？ | 看 `/proc/interrupts` 增速 + `top` 的 `si` / `hi` 列（软 / 硬中断占比）+ `dmesg` 看驱动报错；缓冲不够或漏 `QBUF` 的表现是「采不到帧」，不是「中断太多」 | `docs/ops/COMMANDS.md` §11（体检脚本） |

**最小背诵集（只背这些，别贪）**

```
GICv3 · SPI / PPI / SGI 的区别 · 上半部 / 下半部（softirq · tasklet · workqueue · threaded irq）
中断 → waitqueue → 唤醒阻塞线程（"中断与本项目"的桥梁，必须能画出来）
DMA 完成中断 · MSI / MSI-X · NAPI（中断 + 轮询混合）· /proc/interrupts · top 的 si / hi
异常（trap）≠ 中断（IRQ）；信号 = 软件中断
```

**能主动说的 3 个加分点（都来自真实代码 / 实测）**

1. **`/proc/interrupts` 差值 1224 ≈ 1 次/帧** —— 一句话就能把「你是不是只会调库」的质疑顶回去；同时要能解释另外三条为什么是 0（软解 / 不用 VEPU / 本轮没走 RGA）。
2. **崩溃 handler 执行期间该信号被内核自动屏蔽，必须先 `sigprocmask(SIG_UNBLOCK)` 再 `tgkill` 重抛，否则 core 一个字节都没有**（`crash_handler.cpp:310-326`，注释写着本机实测踩过）。这是「中断 / 信号上下文语义」在用户态的漂亮类比，多数候选人讲不出来；配套还有 `sigaltstack`（栈溢出时不二次崩溃，`:407-415`）与 `SA_RESETHAND | SA_ONSTACK`（`:434-438`）。
3. **`EINTR` 处理**：`poll` / `recvfrom` / `write` 三处 `EINTR → continue`（`udp_comm.cpp:201-227`、`crash_handler.cpp:113`）；同时**主动承认** `DQBUF` 没区分 `errno` 是缺陷（P1-3，正确解 `poll(fd, POLLIN, timeout)`）。承认未完成项比装懂加分。

**不能吹的边界（中断专属；总表见 §5.7）**

| 别说 | 因为 |
| --- | --- |
| "我调过中断 / 配过 `request_irq`" | 仓库里一行都没有 |
| "我写过软中断 / tasklet 回调" | 只有 V4L2 驱动与 MPP 库内部有 |
| "我配过中断亲和 / 绑过核" | 没做；`taskset`、`smp_affinity` 只能作为「知道怎么做」讲 |
| "我们 30fps 是硬实时" | CFS + `sleep_for` 精度是数十 µs~ms，属软实时 |

**边界话术（建议原话背）**

> 「驱动是 Rockchip BSP 内核 6.1.99 自带的（`mpp_rkvenc2`、`rockchip-mipi-csi2-hw`），我没写也没改。我只做到 **ABI 层**：`ioctl` 命令 + `mmap` + `/proc/interrupts` 验证。再往下 `file_operations` 那一层没做过——要往那边聊我只能讲原理。」

**现场验证命令（面试前自己跑一遍，心里有数）**

```bash
grep -E 'rkvenc-core|vepu|rkvdec-core|mipi' /proc/interrupts   # 跑前跑后各一次，算差值
head -1 /proc/interrupts                                       # CPU0~7：确认 8 核
dmesg | grep -iE 'mpp_service|rkvenc|mipi.*csi2' | head        # 驱动 probe 名（可直接报）
top -H -p "$(pgrep -f evs_media)"                              # 每线程占用；另看 si / hi 两列
```

**深挖到这几样就主动停手**：`request_irq` 的参数语义、`IRQF_ONESHOT`、GIC distributor / redistributor 寄存器、RT 补丁下的线程化中断、`irqbalance`。这些没做过，**说「只知道概念」比编细节安全**。

---

## 6. 项目里能练 C 语言熟练度的 8 个落点

这个项目主体是 C++14，但**"C 的那一半"恰恰是含金量最高的部分**：系统调用、字节布局、裸指针、C ABI。下面每个落点都标了"练什么 / 怎么练 / 面试怎么问"。

### 6.1 `v4l2_capture.cpp` —— 系统调用层（最纯粹的 C）

- **C 概念**：`open/ioctl/mmap/munmap/close`、`errno` + `perror`、`struct` 零初始化（`memset(&fmt, 0, sizeof(fmt))`）、`O_NONBLOCK` 位掩码、`uint8_t*` 与 `void*` 互转。
- **现成代码**：`parse_src_param`（:21-46）解析 `设备:宽:高:格式:fps` 五段；`read_frame` 里 `(uint8_t *)m_buffers[buf.index].start`（:190）。
- **怎么练**：
  1. 把 `usleep(2000)` 换成 `poll(fd, POLLIN, 100)` 并按 `errno`（`EAGAIN`/`EIO`/`ENODEV`）分支处理 —— 顺手修掉 P1-3；
  2. `close()` 里 `if (m_fd > 0)` 改成 `>= 0`（**fd 可以是 0**，这是典型 C 细节 bug）；
  3. 加 `v4l2-ctl` 对照实验：`--get-fmt-video` 验证 S_FMT 后是否被驱动改写。
- **面试问法**："为什么 `memset` 结构体？不 memset 会怎样？"（未初始化字段被驱动当输入参数 → `VIDIOC_S_FMT` 的 `field`/`bytesperline` 垃圾值）。

### 6.2 `frame_buffer.h` —— 指针算术与字节布局

- **C 概念**：多维数据的**一维化**（`data[0]` + `stride` 表示二维）、对齐向上取整 `(w+align-1)/align*align`、`size_t` 与 `int` 混算、数组 vs 指针。
- **现成代码**：`CalcMemoryLayout`（:96-143）、`BindDataPointers`（:146-163）。
- **怎么练**：
  1. 用纯 C 写一个 `struct fb { uint8_t *data[3]; size_t stride[3]; int w, h; }` + 同样的 `layout/bind` 函数，再用 `mprotect(PROT_NONE)` 做"越界必崩"的测试；
  2. 修 `FMT_YUV422` 的第三平面偏移（`frame_converter.cpp:43-47` 已注明**已知不一致**：用的是 420 的算法）——这是"一个 assert + 20 行测试"就能发现的问题。
- **面试问法**："`data[1] = base + stride[0]*height` 里 `height` 应该是谁的？"（答：必须是**这块内存的**高度，不是本帧的；这正是 P0-13/P0-14 的分水岭）。

### 6.3 `rk_mpp_encoder.cpp` —— `memcpy` 与 `size_t` 算术

- **C 概念**：按平面拷贝、`size_t` 乘除的**溢出与整除截断**、`const` 正确性、`mpp_buffer_get/put` 的配对（C 资源管理）。
- **现成代码**：`frame_size/3*2` 求 Y 大小（:211-214）；`fallback_stride` 兜底（:191-195）。
- **怎么练**：
  1. 把 `frame_size/3*2` 换成显式 `y_size = stride*h; uv_size = stride*(h/2)`，并用 `assert(y_size + uv_size == data_size)` 自证；
  2. 给 `memcpy` 前加"目标容量 ≥ 源长度"的检查（现在只检查了 `data[0]/data[1]` 非空，:203）。
- **面试问法**："`/3*2` 和 `*2/3` 有什么区别？"（整除顺序不同，1080p 下前者恰好对，但换分辨率就可能少 1 字节 → UV 偏移错 → 绿边）。

### 6.4 `zlm_push_server.cpp` —— C ABI 与不透明句柄

- **C 概念**：`extern "C"`、`void*` 作为**不透明句柄**、函数指针 typedef 作回调、`static` 文件作用域全局变量 + 锁。
- **现成代码**：句柄 `ZlmServerStreamHandle`（`zlm_push_server.h`）、回调 `ZlmOutputCb`、`static std::unordered_map` 两张表 + `g_mtx`。
- **怎么练**：
  1. 用纯 C 写一个"注册/注销句柄表"的小模块（`create/find/destroy` + 引用计数），练**句柄失效检测**——本项目的 `zlm_rtsp_input_encodeData` 就是"先查表再解引用"，而不是直接 `static_cast`（:195-205），这就是防 use-after-free 的 C 惯用法；
  2. 把 `ref_cnt` 的"唯一递减入口"写成 C 函数并加断言。
- **面试问法**："为什么句柄不能直接强转回来用？"（客户端可能传已释放/伪造的句柄 → 必须先在表里查存在性）。

### 6.5 `MemMeta.h` —— `void*` 的诱惑与代价

- **C 概念**：`void*` 泛型容器（C 里没有模板）；`delete` 一个 `void*` 是 UB 且不调析构。
- **现成代码**：`slot_free<T>` 特化、`MemSlot<T>` 继承 `MemSlotBase`、map 从 `void*` 改成基类指针（`MemMeta.h:27-37`、`176`）。
- **怎么练**：用纯 C 实现同样功能——`struct slot { void (*free_fn)(void*); void *obj; }`，靠**函数指针存析构**（这是 C 里做"类型擦除 + 自动释放"的标准手法，也是内核里 `kfree`/`release` 回调的思路）。
- **面试问法**："C 里怎么实现 RAII？"（答：`goto cleanup` 统一出口 + 每个资源一条 `free_fn`；或 `__attribute__((cleanup))`）。

### 6.6 `node_profiler.h` —— 定长数组与字符串截断

- **C 概念**：`char name[32]` 定长、`strncpy` + 手工补 `'\0'`（:95-96）、`static const int` 作为编译期常量、结构体数组顺序扫描。
- **怎么练**：
  1. 把 `begin/end` 的线性扫描（最多 8 项）改成"插入时记 `index`"，顺便练"**用返回值表达失败**"的 C 风格；
  2. 加一个 `report()` 的单测，覆盖"节点数超过 `kMaxStages`"的溢出分支。
- **面试问法**："`strncpy` 有什么坑？"（源长度 ≥ n 时不补 `'\0'`；本项目手工补了，很多人会漏）。

### 6.7 `preprocess/frame_converter.cpp` —— 像素级循环（最能练出"手写 C"的手感）

- **C 概念**：逐行 `memcpy`、嵌套循环的下标计算、`size_t`/`int` 混用、边界检查（`check_pair`）、三平面/两平面布局差异。
- **现成代码**：`calc_layout`（:49-109）、`check_pair`（:114-121）、同格式深拷贝（:151-153 的 `rows = plane_size / stride`）。
- **怎么练**（按难度递增）：
  1. 实现 NV12 → YUV420P（UV 解交错），要求"只读一行 UV 写两行 U/V"；
  2. 实现 YUV420P → BGR888，练 BT.601/709 定点数转换（`(y-16)*298 >> 8` 这类，避免浮点）；
  3. 加"越界哨兵"测试：分配时多给 64 字节填 `0xCD`，转换后检查哨兵未被改写。
- **面试问法**："怎么写一个不会越界的像素循环？"（答：先算 `plane_size`，用 `stride` 走行，`assert` + 哨兵测试，不信任上游给的 `width/height`）。

### 6.8 `main_node.cpp` —— 异步信号安全

- **C 概念**：`volatile sig_atomic_t`（:32-38）、信号处理函数里**只能**做异步信号安全操作、`std::signal` vs `sigaction`。
- **怎么练**：换成 `sigaction` + `SA_RESTART` 语义验证；在信号处理里**不要** `printf`/`malloc`/加锁（现在没做，是对的），改为写 `eventfd`/自管道唤醒主循环——这是"信号 + IO 多路复用"的标准工业写法。
- **面试问法**："信号处理函数里为什么不能 `printf`？"（`printf` 内部有锁和缓冲区，可能重入死锁/破坏状态；`write()` 到 `eventfd` 是安全的）。

### 6.9 明确标注：项目里**没有**、但值得单独练的 C 主题

| 主题 | 项目现状 | 建议练习 |
| --- | --- | --- |
| 位域 / `union` | 无 | 手写 RTP 头（12 字节，V/P/X/CC/M/PT/seq）解析与打包 |
| 大小端 | 无（RTSP 由 ZLM 处理） | 手写 `htonl`/`ntohl` 与 NAL 长度前缀（AVCC ↔ Annex-B） |
| `__attribute__((packed))` | 无 | 定义一个"线上格式"结构体并验证 `sizeof` |
| `<stdatomic.h>` | 用的是 C++ `std::atomic` | 用 C11 原子实现无锁单生产者单消费者队列 |
| `container_of` | 无 | 手写一遍，理解"成员指针反推结构体"（内核链表核心手法） |
| `goto cleanup` | 无（用 C++ RAII） | 把一个多资源初始化的 C 函数改写成单出口 |

## 7. 准备路线（4 周 · 每周都能产出可讲的东西）

| 周 | 读什么 | 动手做什么 | 产出（面试可讲） |
| --- | --- | --- | --- |
| 1 | `frame_buffer.h` + `MemManager/MemPool` 全部 + HANDOFF §1.7 | 用纯 C 重写 `layout/bind`，加哨兵越界测试 | "我能手写多平面布局 + 证明不越界" |
| 2 | `v4l2_capture.cpp` + `main_node.cpp` | `poll()` 替换 `usleep`；`sigaction` + `eventfd` 改造退出 | "我改过采集的非阻塞/信号路径，能说清 errno 与异步信号安全" |
| 3 | `rk_mpp_encoder.cpp` + `zlm_push_server.cpp` | 平面拷贝改成显式 `y_size/uv_size` + `assert`；写一个 C 版句柄表 | "我能在 C ABI 边界上做资源与生命周期管理" |
| 4 | `BUG_CASES.md` 全部 + `TESTLOG.md` §5 | 按 §4 的 12 个问题各写 5 行口述稿，录音回听 | "每个坑我都能给出证据链，而不是感觉" |

读的顺序很重要：**先内存池（数据所有权）→ 再采集（内核边界）→ 再编码/推流（C ABI）→ 最后 bug 档案（工程判断）**。反过来读会在 `MemMeta` 的类型擦除上卡住。

---

## 8. 收尾三件事

### 8.1 反问面试官（问这些显得你真做过）

1. "你们这边视频链路是**单进程多线程**还是多进程？多路之间怎么隔离故障？"（对应本项目"单链失败不拖垮其它链"，但仍是同进程）
2. "内存是**池化 + 引用计数**还是每帧 malloc？有没有做 DMA-BUF 零拷贝？"
3. "从采集到出流的延迟目标是多少毫秒？靠什么手段保证（丢帧策略 / 队列深度 / 优先级）？"
4. "线上出问题是靠日志还是指标？有没有类似我们 `NodeProfiler` 那种**逐帧分段耗时**？"
5. "这个岗位需要我补的是内核驱动方向，还是媒体/流媒体方向？"（把边界问清楚，避免入职错配）

### 8.2 诚实清单（被问到"还有什么没做完"就照这张表说）

| 未完成/缺陷 | 一句话说法 | 依据 |
| --- | --- | --- |
| `VpssNode::process_frame()` 透传 | "节点框架通了，像素级处理还是占位，所以我只讲框架不讲算法" | `module_vpss.cpp:386-429` |
| preprocess 像素实现占位 | "布局计算、字库解析、配置校验已验证；像素结果未验证" | `preprocess/README.md` §6 |
| 扇出未实现 | "引用计数机制在，但只有单链拓扑，多下游没验证过" | STATUS §4.2 #24 |
| `MppDecoder` 越界 | "解码路径没接进主链路，有个已知越界（P0-8）还没修" | `rk_mpp_decoder.cpp:104-106` |
| x86 构建失败 | "只支持板端 aarch64 开发，x86 配置路径是 P0-1" | STATUS §4.1 #1 |
| `capacity` 语义 | "容量声明虚高，>1080p 时失去越界保护" | STATUS §4.1 #10 ③ |
| `gop` 未透传 | "配置里有但没生效，属于配置说谎" | STATUS §4.2 #11 |
| 池块数/队列深度未配置化 | "默认 50 块 / 队列 20，4 路最坏要 80 块，T10a 才能配" | DESIGN §11.2 |
| 录像 `.tmp` 崩溃残留 | "正常收口的原子性我保证；崩溃/掉电留下的 `.tmp` 本节点不自动清，需要启动时扫或运维脚本" | `module_record.cpp` 识别只认最终后缀 |
| `stride != width` 未真机验证 | "剥 padding 分支只走了代码，本机 1024/1920 的 stride 都等于宽度" | TESTLOG §5.31 |
| nv12 多路并发未测 | "4 路同时 nv12 直录、`retention_days` 分支我没构造场景" | TESTLOG §5.31 |
| 本机没有 `ffplay` | "sidecar 里的 `play` 字段只是参考，我实际用 `decode`（ffmpeg）验的" | TESTLOG §5.31 |

### 8.3 简历怎么写（三条 bullet，全部可量化可追问）

- 设计并实现**固定块内存池 + 帧视图**模型（50 块 × 1080p NV12，块级引用计数、有界队列 drop-oldest），支撑 4 路并发 30fps；用 `mallinfo2` 6 轮 `MemInit/FreeMem` 证明**零增长**（修复前每轮泄漏 12.44 MB）。
- 直连 V4L2（`ioctl` + 4 缓冲 `mmap` 流式 IO）与 FFmpeg 双采集后端，按配置前缀选路；修复**跨链路共享视图**导致的"1080p 半屏绿"（坏帧 51/64 → 0/166）。
- 把硬编码装配重构为**配置驱动**（JSON → 校验 → 工厂 → 构建器），支持多通道与单链失败隔离；实现 `SIGINT` 有序退出（源头先停 → `FreeMem` → `EXIT=0`）。

---

## 9. 速查表（问题 → 代码位置 → 档案）

| 主题 | 代码位置 | 深入档案 |
| --- | --- | --- |
| 内存池申请/归还 | `MemPool.cpp:164-213` | BUG_CASES §2.3（B3 漏 release） |
| 有界队列 drop-oldest | `MemPool.cpp:109-121` | DESIGN §11.3 |
| 槽位类型擦除 | `MemMeta.h:86-176` | BUG_CASES §2.11（B11） |
| `FrameBuffer` RAII | `frame_buffer.h:23-75` | BUG_CASES §2.10（B10） |
| NV12 平面拷贝 | `rk_mpp_encoder.cpp:203-216` | BUG_CASES §2.6（B6） |
| 采集写前重绑视图 | `v4l2_capture.cpp:202-209`、`ffmpeg_capture.cpp:175-179` | BUG_CASES §2.7（B7） |
| V4L2 全流程 | `v4l2_capture.cpp:61-275` | 本文 §5.2 |
| 采集后端选择 | `module_vi.cpp:17-78` | BUG_CASES §2.5（B5） |
| RTSP 引用计数 | `zlm_push_server.cpp:45-78` | BUG_CASES §2.1（B1） |
| 配置校验 + v0 适配 | `node_config_manager.cpp:104-172`、`:590-684` | BUG_CASES §2.9（B9） |
| 拓扑规则 R1~R5 | `pipeline_builder.cpp:40-96` | DESIGN §5.4 |
| 起停顺序 | `pipeline_builder.cpp:217-241` | BUG_CASES §2.8（B8） |
| 有序退出 | `main_node.cpp:95-115` | TESTLOG §5.9 |
| 录像三格式（fmp4/es/nv12） | `module_record.cpp:624-682` | 本文 §4.14 + TESTLOG §5.30 |
| 录像原子收口 / 0 帧丢弃 | `module_record.cpp:885-976` | BUG_CASES §2.16（B16） |
| 录像重试退避（日志风暴） | `module_record.cpp:30`、`:590-612` | BUG_CASES §2.17（B17） |
| 保留策略（`max_files`/天数/磁盘水位） | `module_record.cpp:1007-1066` | BUG_CASES §2.18（B18） |
| nv12 sidecar（`play`/`decode`） | `module_record.cpp:820-882` | 本文 §4.17 + TESTLOG §5.31 |
| 逐帧耗时 | `node_profiler.h:55-193` | TESTLOG §5.11 |
| 未修的越界 | `rk_mpp_decoder.cpp:41-121` | 本文 §4.11 |
| 内核中断 / 信号 / 上下文 | `v4l2_capture.cpp:176`、`crash_handler.cpp:310-326`、`udp_comm.cpp:201-227` | 本文 §5.8 + `docs/ops/COMMANDS.md` §11 |
| 组合式晋升的校验顺序（先验收后动盘） | `slot_manager.cpp::PromoteComponentStaged` | BUG_CASES §2.31（B31）+ 本文 §4.37 |
| 远程命令通道：`check` 卡 `CHECKING` → 后续命令 `E_BUSY` / 无终态事件 | `upgrade_service.cpp::HandleCommand` / `Busy` / `DoCheck` | BUG_CASES §2.32（B32）+ 本文 §4.38 |
| 升级期 ELF/ABI 判定（`DT_NEEDED` / 导出符号 / 戳） | `elf_abi.cpp`、`abi_stamp.cpp`、`slot_manager.cpp::Check{Closure,AbiRequirements}` | DESIGN_UPGRADE §12.3 + `src/upgrade/README.md` §7 |
| OTA 下载：`.part` 被污染 / 远端不支持 Range → 永久 `E_HASH`·`E_NET`；进度恒 0；父进程被停后孤儿 curl | `fetcher.cpp::RunCurl` / `FetchHttpOnce` / `MapCurlExit`、`upgrade_service.cpp::DoDownload` | BUG_CASES §2.33（B33）+ 本文 §4.40 |
| 远程命令通道：`download` 动作**不发终态**（脚本等满超时 `rc=3`，设备日志却显示"完成"） | `upgrade_service.cpp::OnFrame` 的 `download` 分支（对照 `check` 分支） | BUG_CASES §2.34（B34）+ 本文 §4.41 |
| 组件版本判重：`evt/done` 报 `from=0.9.0, to=0.9.0`，与设备真实版本不符（云端判断全错） | `upgrade_service.cpp::DoCheck` / `state_.from` ↔ `current_version_` | BUG_CASES §2.36（B36）+ 本文 §4.42 |
| 只打包一个组件 → `.versions` 被截断、另两个组件的 `component_version` 静默消失（判重退化） | `Makefile::package` 写回、`build_packages.sh::component_version_of`、`tools/manifest.py` | BUG_CASES §2.37（B37）+ 本文 §4.43 |
| 版本戳跟着**打包**走：同一份二进制重打包就换版本号，设备判重永不命中 | `Makefile`（`stamp` target / `.build_stamp`）、`manifest.cpp::CheckManifest`、`slot_manager.cpp::CurrentVersion` | BUG_CASES §2.38（B38）+ 本文 §4.44 |
| 头文件里有 `im_nn_t`/`imquantize`，RGA3 却做不出 int8（`improcess` 返回成功但静默丢 offset）；同期 `rknn_create_mem` 的 `virt_addr` 读到陈旧值 | `im2d_single.h:264`（`imquantize`）、`im2d_type.h:275-282`/`:303`（`im_nn_t`/`nn`）、`rknn_api.h:85`（cacheable 警告） | BUG_CASES §2.39（B39）+ 本文 §4.45 |
| 接手文档里「HEAD = 具体 hash / 领先 N 笔未推」每次提交后都失真（自指字段 + 外部状态无法离线自证） | `docs/HANDOFF.md` §0 事实卡（只写死**代码校准点**；HEAD / 领先笔数 / 工作树改为 `git log`·`git status` 查询命令） | 本文 §4.46 |
| 一条过时断言红了两个星期没人发现（`FAIL: E10 ch0 是 7 节点`）：验收脚本从没被执行 + `test_builder` 被默认关掉 | `scripts/tests/t3_node_json.cpp:200`、`scripts/tests/run_t5_builder.sh`、`src/main/CMakeLists.txt:103`（`BUILD_LEGACY_TEST`） | BUG_CASES §2.45（B45）+ 本文 §4.47 + TESTLOG §5.66 |
| AI 预处理 `improcess(NV12→RGB888)` 一律 `Invalid argument`：`wstride` 的单位是**像素**不是字节 | `src/platform/include/rga_interface.h::RgaInterface::blit()` + `src/platform/rga/rockchip_rga.cpp`（`wrapbuffer_fd_t` 参数闸门；老位置 `module_ai/ai_preprocess.cpp::nv12_to_rgb888()` 已在 2026-12-07 收敛进 platform 层，见 §4.58） | BUG_CASES §2.40（B40）+ 本文 §4.48 |
| 四路 AI 压测三路每帧 `参数越界`：闸门拿「整块画布」跟每一路源比大小 | `src/pipeline/module_ai/ai_engine.cpp::ComputeDstRect()`（letterbox 落笔矩形）+ `src/platform/rga/rockchip_rga.cpp` 的参数闸门 | BUG_CASES §2.41（B41）+ 本文 §4.49 |
| 「推理线程崩了别带死视频」能做到哪一步：异常兜底 + 熔断 + 看门狗 | `src/pipeline/module_ai/ai_engine.cpp`（`fail_streak` / `Impl::OnFrameOk()`）、`module_ai.cpp::run()`（本帧跳过 + 限流日志） | 本文 §4.50 + TESTLOG §5.68 + `DESIGN_AI.md` §6.4 |
| 一条报文里两个时间戳必须同一基准（`steady_clock` 混进跨系统字段，差三个数量级） | `src/main/media/media_command_bridge.cpp::NowMs()` → `report.detect` 的 `ts` 与 `frame_ts`（都要 epoch ms） | BUG_CASES §2.42（B42）+ 本文 §4.51 |
| 「配好了却没框」：三层静默降级（模型路径 / 引擎 / OSD 元素），每层都只管自己那一行 | `config/ai.json`（`model` 默认值）、`src/pipeline/module_ai/module_ai.cpp`、`src/pipeline/module_osd/module_osd.cpp`（`needs_ai()` 决定是否查槽位） | 本文 §4.52 + `src/pipeline/module_ai/README.md`；同批真 bug = BUG_CASES §2.43（B43：`_comment` 里的 `${REPO}` 让整份配置被拒） |
| 按时间触发：`last = now` 会漂，`next_due += interval` 不会（`target_fps=8` 实跑 7.5） | `src/pipeline/module_ai/module_ai.cpp` 的抽帧闸门（`target_fps` / `next_due`） | BUG_CASES §2.44（B44）+ 本文 §4.53 |
| 跨节点传业务数据：加一个元素类型比「改参数模型三条链」便宜；顺带冷启动误告警 | `src/pipeline/module_ai/module_ai.cpp::run()`（`set_ptr<AiResult*>(kAiResultSlot, …)`）、`src/pipeline/module_osd/osd_params.h/.cpp`（`OsdElementType::AI` + `ParseElement`）、`module_osd.cpp::run()` | 本文 §4.54 + TESTLOG（OSD `ai` 元素 O 段 51 项） |
| `make test` 因 `set -e` 只跑前 4 个脚本、后 8 个一年没执行 | `Makefile`（`test` target 的 `set -e` + 串行执行） | BUG_CASES §2.45（B45）+ 本文 §4.55 |
| 配置里写本机绝对路径 → 换机器后三路静默不出图（进程正常退出、内存配平） | `config/*.json` 一律仓库相对路径 + `node_config_manager.cpp` 的路径解析 | BUG_CASES §2.46（B46）+ 本文 §4.56 |
| 「可见光 1080p 那 8 ms 要不要改 FFmpeg 转码」：先量出是缩放还是色彩转换 | `src/platform/capture/ffmpeg_source/ffmpeg_capture.cpp` 的 `sws_scale` 路径 vs `v4l2_source/v4l2_capture.cpp::ConvertYuv420ToNv12()` 手写快路径 | 本文 §4.57 + TESTLOG §5.78 |
| RGA 调用散在两个节点 → 收敛成 `src/platform/rga/` 平台模块（顺手踩到自研库与厂商库同名） | `src/platform/include/rga_interface.h` + `src/platform/rga/{rockchip_rga.cpp,null_rga.cpp}`、`rga_api` 目标 | 本文 §4.58 + BUG_CASES §2.47（B47：`librga.so` 同名导致链接期 `undefined reference`） |
| 「接口声明了、库也编了，一次都没跑过」：死代码里 3 个必崩点 | `src/platform/include/decoder_interface.h::create_decoder()` → `src/platform/decoder/rk_mpp_decoder.cpp`（145 行零调用方）、`null_decoder.cpp` | BUG_CASES §2.48（B48）+ 本文 §4.59 |
| `EIO` 不一定是参数错：三平面 `YUV420P` 被派到 RGA2E，而它映射不了 dma-buf | `src/platform/rga/rockchip_rga.cpp` 的格式选择 / `RgaFormat` 枚举（`src/platform/include/rga_interface.h`；`YUV420P` 在本板是装饰性枚举值） | BUG_CASES §2.49（B49）+ 本文 §4.60 |
| `BUFFER_FULL` 是背压、`MPP_OK` 也不代表有帧：逐包喂硬解一帧都出不来 | `src/platform/decoder/rk_mpp_decoder.cpp::decode()`（`decode_put_packet` 返回码 + 一帧多包） | BUG_CASES §2.50（B50）+ 本文 §4.61 |
| 推流时间轴：时间戳单位（µs 喂给收 ms 的接口）、一帧多包按包推、`ver_stride` 没按 16 对齐 | `zlm_push_server.cpp::sendFrame()`（改按帧推 + 单位换算）、`rk_mpp_encoder.cpp::open()`（`prep:ver_stride` 取 1088） | BUG_CASES §2.51（B51）+ 本文 §4.62 |
| `push.gop` 配了没接线 → I 帧 5 s 一个 → 直播恒定「起播落后」 | `EncoderInterface::open()` 第 6 参 `gop`、`module_push.cpp::start()`、`rk_mpp_encoder.cpp::open()` 的 `rc:gop` | BUG_CASES §2.52（B52）+ 本文 §4.63 |
| 编码器输入缓冲走 MPP 默认组（可能 cached）且从不 `sync` → 运动时横条 | `rk_mpp_encoder.cpp::open()`（`mpp_buffer_group_get_internal(..., MPP_BUFFER_TYPE_DRM)`）、`::encode()`（`mpp_buffer_sync_end`） | BUG_CASES §2.53（B53）+ 本文 §4.64 |
| 假 1080p（YUYV 640×480 写死 + RGA 放大）、相机重复帧、libswscale 无 NEON | `v4l2_capture.cpp::parse_src_param()` / `EnsureMjpegDecoder()` / `DecodeMjpegFrame()` / `read_frame()` 逐字节判重 / `ConvertYuv420ToNv12()` | BUG_CASES §2.54（B54）+ 本文 §4.65 |
| 电子变倍：`blit()` 就是缩放；节点自持输出帧怎么让下游看见（槽位 + 所有权） | `module_vpss.cpp::process_frame()` / `VpssNode::ZoomRoi()`、`MemMeta.h::frame(name)` + `FrameRef`、`module_push.h::src_slot_` | BUG_CASES §2.55（B55）+ 本文 §4.66 + TESTLOG §5.88 |
| 运行期开关（录像）：push 的一次性快照、`wants_encoded_packet()` 用配置项、参数集只从"正在录的码流"里攒 | `module_push.cpp::publish_encoded_packet()`（每帧重算）、`module_record.cpp::wants_encoded_packet()` / `observe_packet()`、`media_command_bridge.cpp` | BUG_CASES §2.56（B56）+ 本文 §4.67 + TESTLOG §5.89 |
| 断言钉「两侧不变式」，不钉某一时刻的配置取值（T3 长期红一条、代码没错） | `scripts/tests/t3_node_json.cpp`（vi.src 五段 / `vpss ↔ push.src_slot` 三段）、`scripts/tests/run_t15_vpss.sh` 源码守卫 | BUG_CASES §2.57（B57）+ 本文 §4.68 + TESTLOG §5.90 |
| 输出槽位"每帧都在"契约：停止发布 ≠ 下游取不到，池化块的槽位有记忆（倍率回 1.00× 画面冻结） | `module_vpss.cpp::run()` 透传分支 + `mount_src_as_output()`（`FrameRef` 借用挂 `out_slot_`）、`MemPool.cpp::release()`（`block->reset()` 不清槽位表） | BUG_CASES §2.58（B58）+ 本文 §4.69 + TESTLOG §5.91 |



> 本文只做"怎么讲"。要**证据**去 `docs/history/TESTLOG.md`，要**原理长文**去 `docs/history/BUG_CASES.md`，要**命令**去 `docs/ops/COMMANDS.md`。

### 4.35 A/B 升级"代码全对、单测全绿"，为什么在板上切了链接一点效果都没有？

**现象**：`SlotManager` 有 `releases/` + `current`/`previous` + 原子换链 + 回滚状态机，T7 一百多项
断言全绿；可板上跑一轮"升级"，版本号没变、进程还是旧的，而且 `evs_comm` 根本没被停过
（升级后可能"半新半旧"）。没有任何报错。

**根因原理（到函数级）**：`scripts/deploy/install.sh` 的 `ROOT` 是**仓库根**
（`install.sh:28` `ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"`），`render_one()` 把 `@@EVS_ROOT@@`
渲染成它；而 `scripts/deploy/evs-media.service:36` 写的是
`ExecStart=@@EVS_ROOT@@/out/bin/evs_media` —— 渲染结果是**源码树里的构建产物**，
进程启动路径**从不穿过 `current`**。`SlotManager::SwitchCurrent()`（`slot_manager.cpp:296`）
换的是 `install_root/current` 这个符号链接，而符号链接本身不产生任何效果：
效果来自"下一次 `execve` 解析的是链接"。所以链接换得很漂亮，没人读它。
同一轮还牵出两个同源问题：① `install.sh:30` 的 `DATA_DIR=/var/lib/evs` 与
`config/upgrade.json:9` 的 `data_root=/data/edgevision` 各写一份（现场 `/data` 都不存在）；
② `upgrade_service.cpp:202` 只读 `services.media`，`DoApply()` 的 ACTIVATING 也只停起它 ——
`evs_comm` 没有任何被停起的入口，于是"多服务升级"在配置里根本没被建模。

**解决措施**：① `install.sh` 新增 `layout` 动作，把产物按**组件闭包**装成
`<install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}`，用 `mv -T` 原子落
`current`/`previous`（出厂预置 `previous = current`，保证第一次升级就有回滚点）；
② unit 新增 `@@EVS_APP@@`，`ExecStart`/`LD_LIBRARY_PATH` 改指
`<install-root>/current/<组件>/{bin,lib}`，并把 `out/lib` 从搜索路径移除（否则残留旧构建会盖住
release 里的库）；③ 数据根统一成 `/data/edgevision`；④ `services` 扩成 `units[]`（启动顺序，
停服逆序）+ `allowed[]` 白名单，ACTIVATING = 「逆序停 → 切链 → 正序起」，停服失败**不切链**、
切链失败把服务起回，另加 `systemctl restart --no-block` 重启自身。
验收：T7 171 项 + T8 17 项 + `install --dry-run` 渲染出的绝对路径逐条核对（TESTLOG §5.51）。

**面试怎么讲**：**"符号链接不是魔法。换链接只有在『下一次 `execve` 的路径穿过它』时才生效，
所以『切换有效』是部署形态（`ExecStart` 指哪里）的契约，不是切换代码的功劳。"**
再补两个可迁移的判据：① **一个事实只允许一个可写位置** —— 数据根写两份、服务清单写两份，
单看每份都对，合起来必然出问题；② 原子性保证的是"指针换得干净"，**不保证"有人读指针"**，
这一类 bug 的正确验证方式是打印"渲染后的绝对路径"（`--dry-run` + `systemd-analyze verify`），
而不是读代码推断。原理长文见 `BUG_CASES.md` §2.29。

### 4.36 两个不画图的进程为什么会加载字体库？共享 `.so` 的故障到底怎么传播？

**现象**：`ldd out/bin/evs_comm` 与 `ldd out/bin/evs_upgrade` 里都有 `libfreetype.so.6`，
而这两个进程一行 OSD 代码都没调用。

**根因原理（到函数级）**：`src/common/CMakeLists.txt` 把
`preprocess/{osd_renderer,freetype_glyph_source,…}.cpp` 与 `crash/crash_handler.cpp`、
`configmgr/node_config_manager.cpp` 编在**同一个** `common_api` 里，并在
`if(BUILD_FREETYPE_OSD)` 段 `target_link_libraries(common_api PUBLIC FreeTypeOSD::FreeTypeOSD)`。
`DT_NEEDED` 是**链接期**事实：加载器在 `main()` 之前就把整条依赖链 `mmap` 进来并跑 `INIT_ARRAY`，
**与"这条代码有没有被执行"无关**。所以"我不用 OSD"完全挡不住 freetype 被加载。
再往上抽象一层：**共享 `.so` 不会在进程间"传染"内存错误**（各自私有地址空间、COW），
真正的风险是**同源同时崩** —— 三个进程加载同一份有 bug 的代码，于是同一触发条件
在三个进程里同时炸；而当前 `crash_handler` 只有 `backtrace_symbols_fd`、没有 `dladdr` 与
`/proc/self/maps` 快照，连"崩在哪个 `.so`"都说不清，所以**止损只能靠库边界**。

**解决措施**：把 6 个 preprocess 源文件拆成新库 `osd_api`（FreeType 改 `PRIVATE` 只给它），
`common_api` 只剩 crash + configmgr，`pipeline_api` 显式 `PUBLIC osd_api`；T8 依赖守卫新增
4 条断言（`libcommon_api.so` 不许有 freetype 的 `DT_NEEDED`；`libosd_api.so` 必须存在且与
`BUILD_FREETYPE_OSD` 开关一致；`evs_media` 必须加载 `osd_api`；`evs_comm`/`evs_upgrade` 的 `ldd`
里不许出现 `libfreetype|libosd_api`）。实测 freetype 计数 1/1 → **0/0**（TESTLOG §5.51 第 8/9 项）。

**面试怎么讲**：**"依赖是链接期决定的，不是运行期决定的。`DT_NEEDED` 一旦写上，
加载器在 `main()` 之前就跑完了；『这个库该不该进这个进程』只能在 CMake 的库边界上回答。"**
止损话术：**"共享 `.so` 的危险不是 ABI 传染，而是同源同时崩 —— 把只有一条链路需要的依赖
隔离成独立库，等于把爆炸半径从三个进程缩回一个进程；而且必须用 `readelf -d`/`ldd` 断言固化，
否则下一个人加一行 `target_link_libraries` 就全回来了。"**（这是 B20 的第二次发生：
第一次把 MPP 从 `common_api` 拆出去，没意识到同一反模式还在 preprocess 上。）原理长文见
`BUG_CASES.md` §2.30。

### 4.37 单组件升级失败后重试，为什么反而报「暂存目录不存在」？

**现象**：M3 单组件升级，在一台「盘上还没有 previous release」的机器上跑：第一次失败码
`E_APPLY`（"没有 previous，首装请用整包"）—— 完全正确。同一个包再走一遍，报的却是
`暂存目录不存在: …/.staging/2.0.1`。运维会去查"包是不是没下全"，而真实原因（previous 缺组件）
被这条假错误彻底盖住。

**根因原理（到函数级）**：`src/upgrade/slot_manager.cpp::SlotManager::PromoteComponentStaged()`。
原顺序是「校验 → `MakeDirs(releases/<ver>)` → `rename(.staging/<ver> → releases/<ver>/<c>)` →
**才**判断 `prev_ok` 并检查 previous 里其余组件目录」。`rename(2)` 是**同文件系统内的原子搬移**，
不是复制：成功后源路径就不存在了。于是第二步之后的任何失败都不可回退 —— `fail_compose` 里的
`RemoveTree(releases/<ver>)` 只删得掉目标，暂存内容既没复制也没留副本。状态机再走一次 STAGING
就找不到包。本质错误是**「验收前置条件」和「消耗前置条件」的顺序排反了**：校验必须在不可逆操作之前。
（对比：原子写文件的 `.tmp → fsync → rename` 之所以安全，是因为那里丢弃的是**可重建**的临时副本；
这里丢弃的是**唯一一份**下载产物。）

**解决措施**：把所有前置条件（组件名 / 版本号 / 是否在 `components` 列表 / `.staging` 存在 /
`prev_ok` / previous 里其余组件目录齐全）**全部前移到动盘之前**，通过后才 `MakeDirs` + `rename`；
后半段的克隆循环只做"已知可达"的硬链接。副作用是错误码更准：缺 previous 组件 → `E_DEPS`
（组合不出完整 release），首装用多组件包 → `E_APPLY`（用法错），两者都在动盘前报出。
回归断言在 T7 第 13 段最后两项（多组件包被拒 + 单组件系统首装放行，**同一个暂存目录连续走两次**）。

**面试怎么讲**：**"`rename` 是搬移不是复制，一旦成功源就没了 —— 凡是'消耗唯一副本'的操作，
必须排在所有校验之后。'失败可以回滚'要拆开看：回滚得掉的是你复制出来的临时副本，
回滚不掉的是你搬走的唯一那份。"** 可迁移判据：① 先验收、后动盘（副作用顺序 = 正确性的一部分）；
② 这类 bug **只有跑第二遍才暴露**，所以测试要覆盖"同一个输入连续两次"，而不只是"失败一次"。
原理长文见 `BUG_CASES.md` §2.31。

### 4.38 远程下发 `check` 之后，为什么后续每条命令都被 `E_BUSY` 拒？

**现象**：真 MQTT 命令打到 `evs/v1/upgrade/cmd/check`，升级进程日志一切正常（`IDLE → CHECKING`、
验签通过、发现新版本、`命令 check 完成`）。但**紧接着**再发任何命令（第二条 `check`，或本该执行的
`apply`）都被拒：`已有升级在进行（CHECKING）`，云端收到 `evt/failed {"code":"E_BUSY"}`。
而且云端从头到尾**只收到 `progress(checking)`，没有终态事件**，平台侧永远显示"检查中"。
重启进程也没用 —— `phase` 落盘了，读回来还是 `CHECKING`。

**根因原理（到函数级）**：`src/main/upgrade/upgrade_service.cpp`
① `Session::DoCheck()` 的成功分支只写 `state_.from / state_.to` 并落盘，
**没有把 `state_.phase` 从 `kChecking` 收回去**；
② `Session::Busy()` 把 `kChecking` 归入"有升级在跑"（与 `kDownloading/kStaging/…` 一组）；
③ `Session::HandleCommand()` 的 `check` 分支成功后只 `Log(...)`，**不发 `evt/done`**。
本质：`CHECKING` 这个**阶段名**描述"正在检查"，而命令 `check` 是**一次性、无副作用**的动作
（不下载、不停服、不切链），做完就已经不在飞了；`apply` 内部的 `DoCheck` 才是"在飞的一环"
（紧接着 `DOWNLOADING`）。同一段代码被两种语义复用，收尾责任却没人定义 → 常驻模式下状态卡死。

**解决措施**：把收尾责任交给**调用方**（`HandleCommand`），不动 `DoCheck`/`DoApply` 语义：
① `check` 成功后补发 `evt/done`（带 `from`/`to`）+ 审计 `check/found`；只在"发现新版本"分支发，
因为"已是最新"分支在 `DoCheck` 内部已发过 `done(up_to_date)`，重复发会让云端收到两条终态；
② `check` / `download` 结束后 `phase = kIdle` 并落盘。`apply` 内部也调这两个函数，但它紧接着
`EnterPhase(kDownloading/kStaging…)` 覆盖，不受影响。
回归：T7 247 项无变化；远程真命令复测 `E_BUSY` 计数 0、`check` 收到 `done {"to":"1.4.2"}`。

**面试怎么讲**：**"`check` 是无副作用动作，做完就该回到 idle；但它把状态留在了 `checking`，
而 busy 判定把 `checking` 当成'升级在跑'，于是云端第二步 `apply` 永远被 `E_BUSY` 拒 —— 根子是
'阶段'和'在飞动作'被同一段代码复用，收尾责任没定义。改法只有两行：命令处理完收回 idle，
并补发终态事件（云端只收 progress 判断不了结果）。"**
再补两条可迁移判据：① 常驻服务里"一次性动作"和"多步事务"必须分别定义收尾；
② 这类 bug **只有真发两条命令才撞得到** —— CLI 一条命令一个进程，247 项全绿也照不出来，
"CLI 通过 ≠ 远程链路通"。原理长文见 `BUG_CASES.md` §2.32。

### 4.39 一个"成功"返回的脚本，凭什么证明它真的干了活？

**现象**：写了个 `examples/mqtt_upgrade.sh`（`--broker` 发 `cmd/apply`、订阅 `evt/#` 收事件）。
端到端测 `apply` 时一切正常（阶段一路打到 `E_HEALTH` 回滚，`rc=2`）；可另外两条命令
`--action check` / `--action rollback` **什么都没打印、`rc=0`** —— 看起来"成功"，实际设备一条
命令都没收到。修好之后又出现第二种表现：设备明明回了
`evt/failed {"code":"E_NET","message":"取清单失败: ...http://127.0.0.1:8099/1.0.0/full/manifest.json"}`
，脚本却把它当**未知行原样打印**、然后一直等到 `--wait` 超时，`rc=3`（本该 `rc=2`）。

**根因原理（两处，都在脚本自己身上）**：
① **整段"发命令 / 等事件"被 `if` 吞掉**。插入代码时落点差一行，`--serve` 那个分支的收尾 `fi`
被推到了第 3 段之后 → 脚本结构变成
`if [ -n "$SERVE_DIR" ]; then …<第2段>… <第3段：订阅+发布+等终态> fi`。
于是**不带** `--serve` 时条件为假，直接跳到文件末尾的 `fi` 就结束：不订阅、不发布、`trap` 只收空 pid
→ 进程退出码 0。`apply` 那次"通过"纯粹是因为它带了 `--serve`，进了分支才执行到第 3 段 ——
**用例覆盖把 bug 掩住了**（同一份脚本，两条路径走的是完全不同的代码）。
定位方法：`bash -x` 看 xtrace，`trap cleanup EXIT` 之后直接 `cleanup`，第 3 段一行都没执行。
② **事件叶片解析被 payload 内容打断**：`leaf="${line##*/}"` 取的是**最后一个 `/`** 之后。
`mosquitto_sub -v` 的输出是 `<topic> <payload>`，而失败事件的 `message` 里恰好有
`http://127.0.0.1:8099/1.0.0/full/manifest.json` → `leaf` 变成 `manifest.json（已尝试`，
`case "$leaf" in progress|done|failed` 全部不匹配 → 走 `*)` 打印原文，`final` 永远不置位。
**这是"控制流依赖数据内容"的典型坑**：解析 topic 时必须先按第一个空格切开，
topic 段里才没有 payload 的 `/`。

**解决措施**：
① 结构上把三段改成严格平铺（`if --serve … fi` 之后才是订阅/发布/等待），并在修完后**逐条跑
不带 `--serve` 的路径**（`check` / `rollback` / 无 broker / broker 在但设备不在），
四条错误路径的退出码 `1/1/1/3` 与正常路径 `0/2/0` 全部对齐；
② `topic="${line%% *}"; leaf="${topic##*/}"` —— 先切 topic 再取叶片；
③ 顺带把"设备对 rollback 上报 `failed+rolled_back=true+code空`"识别为**回滚成功**（`rc=0`），
否则用户主动回滚永远只能拿到 `2`。

**面试怎么讲**：**"一个脚本 `rc=0` 不等于它做了事。我第一版把'发命令'那段写进了 `--serve`
的 `if` 里，不带 `--serve` 时整段被跳过、进程干净退出 0；而我的冒烟用例恰好都带 `--serve`，
所以全绿。是 `bash -x` 里 `trap` 之后直接 `cleanup` 才露馅。第二个坑更隐蔽：解析 MQTT 输出的
topic 时我用了 `${line##*/}` 取最后一个斜杠之后，结果被失败消息里的 URL 打断，`case` 匹配不上，
**失败事件被降级成一行普通日志、终态永远等不到**。这两条合起来是一句话：
**解析是把外部数据映射成控制流，边界必须由格式定义（空格/topic），不能由数据内容定义。**"**
再补两条可迁移判据：① "零输出 + 退出码 0" 是最危险的失败模式，脚本至少要有
「我发了什么 topic、payload 长什么样」这类回显，否则空跑和成功无法区分；
② 冒烟用例要按**分支**覆盖，不是按"最常见参数"覆盖 —— 同一脚本两条路径可能是两份不同代码。




### 4.40 OTA 断点续传明明"续上了"，为什么重试一万次都是 `E_HASH`？

**现象**（2026-12-04，沙箱 + 自建 Range 服务实测）：一次下载被中断（留下 40% 的 `.part`），
期间远端把包换成了新版本。之后每次升级都是
`包体校验失败（payload_sha256 不符：清单 7ea713f6…，实际 61e45f65…）` → `E_HASH`；
重跑十次、重启进程、重新下发命令，结论**一模一样**，只能人工进板子 `rm` 掉 `.part`。
而那一轮日志里 `percent` 是从 **39%** 开始涨的 —— 续传"看起来工作得很好"。

同一批实测里还有三条同源表现：① 换成不支持 Range 的服务器（`python3 -m http.server`）+
残留 `.part` → 永久 `E_NET` + 裸「curl 退出码 33」，重试 3 次全是它；
② 限速下载中 `kill -9 evs_upgrade` → **curl 继续把 19 MB 下完**（孤儿），`.part` 还在长；
③ `evt/progress` 的 `percent` 从头发到尾都是 0，云端只知道"在下载"。

**根因原理**：**"续传"被当成了"续传内容"**。HTTP Range 的全部契约是
「从第 N 字节开始给我剩下的」—— 它保证**偏移**，不保证**内容属于同一个版本**。
所以 `curl -C -` 成立的前提是「`.part` 的 1..N + 远端的 N+1..end 拼起来 = 目标文件」，
这**只在远端文件没变过时**成立。`fetcher.cpp::FetchHttpOnce` 判断"能不能续"只看
`stat(part).st_size > 0`，而 `upgrade_service.cpp::DoDownload` 在校验失败后
`return Fail(kHash, …)` —— **不删 `.part`**。两条合起来就是**自持的永久失败**：
`.part` 让校验失败，校验失败保留 `.part`，下一轮继续拿它续。

33 那条是同一原理的另一面：`.part` 在**不支持 Range 的服务器**上不是帮手而是障碍 ——
只要文件在，curl 就带 `-C -`，服务器回 200 全量，curl 判"cannot resume"→ 33；
`MapCurlExit` 把它归到 `default`（`kNet`）并重试，而**重试不改变"文件还在"这个前提**。

后两条不是设计错误而是**黑盒 exec 的两个缺口**：`::RunCurl` 里
`waitpid(pid,&st,0)` 阻塞到子进程退出（中间没有观测点，所以进度只能是 0），
子进程也没有 `PR_SET_PDEATHSIG`（父进程一死就被 `init` 收养，继续下载）。

**解决措施**（`fetcher.{h,cpp}` + `DoDownload`，零新增依赖、不进新库）：
1. **把校验失败回灌到续传的入参上**：`DoDownload` 变成「下载 + 校验」最多两轮循环，
   size / sha256 不符 → 删包 + 删 `.part` → 整包重下一次（**只允许一次**，不做无限重试，
   否则流量计费被放大）；两轮都错才 `E_HASH`。
2. **Range 不回退就自愈**：`FetchHttpOnce` 遇 curl **33** 且 `.part` 在 → 打印
   「远端不支持断点续传（curl 33），丢弃 .part 从头下载」→ 删 `.part` → 递归一次全量下载
   （`allow_range_restart=false` 防无限递归）；`MapCurlExit` 补 `case 33` 文案。
3. **进度用磁盘事实**：新增 `ProgressFn(done_bytes)`，`RunCurl` 用 `waitpid(WNOHANG)` +
   200 ms 轮询 `stat(.part).st_size` 回调，`DoDownload` 换算百分比（两级节流、上限 99，
   100 留给校验通过之后）。**不解析 curl 的 `--progress-bar`**：那是终端控制序列，随版本漂；
   盘上大小才是事实，也不破坏"`fork/exec` 不解析子进程输出"这条既有约束。
4. **子进程跟着父进程死**：`fork` 后 `execvp` 前 `prctl(PR_SET_PDEATHSIG, SIGKILL)`；
   `.part` 停在原地当续传点（半成品本来就是合法状态）。

实测（TESTLOG §5.58）：file:// 回归 rc=0 且 `percent` 只有 `0/100`（本地拷贝不回调）；
http 限速下 `percent` 0→5→…→99 每 200 ms 一条、0 只发一次；毒化 `.part` → 首条 `percent:39`
（证明真在续传）→ 丢弃重下 → 第二轮通过；`kill -9` 后 curl 归零、`.part` 停在 851,968 B 不再增长；
Range 不支持的场景从 **rc=2 永久失败变成 rc=0 自愈**；T7 **247 项全 PASS / 0 失败**。

**面试怎么讲**：**"HTTP Range 续传只保证偏移、不保证内容 —— 它成立的前提是远端文件没变过。
我们把'`.part` 存在'当成'可以续'，于是远端换包或残留旧包时，`-C -` 会拼出
'前一半旧包 + 后一半新包'：长度可能恰好对，sha256 一定不对；而校验失败不删 `.part`，
就变成自持的永久失败。修法不是多试几次，而是把校验失败回灌到续传的入参上 ——
删掉 `.part` 整包重下一次，且只允许一次，避免把流量放大。
同一条原理的另一面：服务器不支持 Range 时 `.part` 是障碍不是帮手，curl 报 33，
而重试不改变'文件还在'这个前提，所以只能删文件重来或者永远失败。
顺带补上黑盒 exec 的两个缺口：`PR_SET_PDEATHSIG` 让父死子死（不留孤儿下载），
进度用 `stat(.part).st_size` 而不是解析 curl 的终端进度条 —— 磁盘上的大小才是事实。"**
三条可迁移判据：① 任何"断点 / 缓存 / 增量"机制都必须回答"我续的那个东西还是同一个东西吗"；
② 失败分类要落到**用户能改的那一维**（"退出码 33"没法行动，"远端不支持续传，已改全量下载"可以）；
③ `fork/exec` 的子进程等于借出去的生命周期，父进程必须显式声明"我死了你怎么办"。

### 4.41 远程下发了 `download`，设备日志说"完成"了，为什么云端还在等？

**现象**（2026-12-04，板端真 MQTT 链路：broker + `evs_upgrade` 常驻 + `mqtt_upgrade.sh`）：

`--action check` → `rc=0`，`✅ 有新版本可升：1.0.0`。
紧接着 `--action download`：

```text
[ota] checking           0.9.0 → 1.0.0
[ota] downloading        0.9.0 → 1.0.0  0%
[ota] downloading        0.9.0 → 1.0.0  99%
[ota] verifying          0.9.0 → 1.0.0
          ← 停在这里，900 s 后 rc=3（超时）
```

设备侧日志**没有任何错误**，最后一行是 `[upgrade] 命令 download 完成`。
对照同轮的 `check`，它有 `[upgrade] evt/done {…}`，`download` 没有。

**根因原理**：**"动作完成"有两个观测面，代码只更新了本进程那个。**
`Log("命令 X 完成")` 是**本进程视角**（journald，人看）；`PublishDone/PublishFailed` 才是
**协议视角**（`evt/done|failed`，云端唯一的返回通道）。
精确位置：`src/main/upgrade/upgrade_service.cpp::OnFrame` 的
`else if (cmd.action == "download")` 分支 —— `DoDownload(cmd.url)` 之后直接落进
`if (ok) Log("命令 %s 完成", …)`，**整条路径没有 `PublishDone`**；
而同函数的 `check` 分支与 `DoApply` 成功路径都有。

原理层面：请求-响应搬到消息总线上之后**没有返回值**了，`evt/done|failed` 就是那个 `return`。
漏发不是"少一条通知"，而是**调用方永远挂起** —— 它既拿不到成功也拿不到失败，只能等超时。
这比失败更糟：失败能重试/告警，挂起只能等。
更本质的是**隐式契约**：`OnFrame` 没有任何一处强制"每条命令必须有且只有一条终态"，
全靠每个 `else if` 自觉 —— 于是 B32 修 `check` 时，同款缺陷原封不动留在 `download` 上，
**同一类 bug 换了条分支重演**。

**解决措施**（`upgrade_service.cpp::OnFrame`，只动 download 分支）：
在 `DoDownload` 成功返回后补 `PublishDone(false, up::NowMs() - action_start_ms_)` +
`AppendAudit("download", "done")`。三条边界必须同时成立，缺一条引入新 bug：
① **失败分支不能补** —— `DoCheck/DoDownload` 内部 `Fail()` 已发 `evt/failed`，再发就是两条终态；
② **已是最新（`v.empty()`）不能补** —— `DoCheck` 内部已发 `done(up_to_date)`；
③ **`apply` 不受影响** —— 它走 `DoApply()`，不经过这个分支。
实测（TESTLOG §5.59）：修前 `download` 卡满 900 s `rc=3`；修后 `rc=0` 且打印
`✅ 已下载并校验（to=1.0.0，未切换）`，同轮 `check`/`apply` 行为不变；
`run_t7_upgrade.sh` 重跑仍 **247 PASS / 0 FAIL**（T7 只走 CLI，压根不覆盖 MQTT 通道，这也是它能漏网的原因）。

**面试怎么讲**：**"消息总线上的请求-响应，返回值要自己造出来。"**
RPC 里 `return` 是语言强制你写的；换成 MQTT 没人强制，于是每个命令分支都要自己记得发终态事件。
我这次修的是 `download` 分支只打了本地日志、没发 `evt/done` —— 云端就只能死等 900 s。
根因不是某个函数写错，而是**'完成'被理解成了本进程的日志，而不是协议里的终态**。
修法是补齐 `PublishDone`，并且**只补在'成功且真的做了事'的分支上**：
失败由 `Fail()` 发、'已是最新'由 `DoCheck` 发，多补一条就变成双终态。
更彻底的解法是把契约下沉到分发处 —— '命令结束但没发过终态 → 自动补一条 failed'，
让漏发从'静默挂起'变成'立刻报错'。
可迁移判据：① 跨进程的请求-响应必须显式定义终态，新增分支时三问
**谁发终态？失败时谁发？无需动作时谁发？**；② 日志里的"完成"不能替代协议里的"完成"
（一个给人看、一个给机器看）；③ 靠自觉的契约迟早被下一个分支破坏，要靠框架强制。

### 4.42 设备明明跑在新版本上，云端收到的 `evt/done` 却说它还在老版本 —— 为什么？

**现象**：加了「每个进程一个版本号」的判重后，一次「组件 media 已是 1.00.00」的幂等收尾
发出 `evt/done {"from":"0.9.0","to":"0.9.0","result":"up-to-date"}`，而 `readlink current`
明明指向 `releases/1.00.00.20261204.201001`。同一轮的 `evt/progress` 更早露馅：
`to` 是上一轮失败留下的 `1.00.00.20261204.194342`。

**根因原理（到函数级）**：
`upgrade_service.cpp::PublishDone()` 与 `PublishProgress()` 都直接读 `state_.from` / `state_.to`。
而 `state_` 是**持久化状态**（`data/state/upgrade.json`），进程启动时被 `ReadState` 原样恢复，
它表达的是「**上一次升级会话**的起点与目标」，不是「设备现在是什么版本」。真实版本来自
`current` 符号链接，每轮由 `slots_.ReadCurrentVersion(&current_version_)` 重新读 ——
两个来源、两套语义，代码里从未对齐。正常升级流每次都用 `state_.from = from_version_` /
`state_.to = m.version` 把残值覆盖掉，所以问题只在「**上一轮非正常结束 + 本轮走判重收尾**」
这条窄路上出现；而 `PublishDone(true)` 又把 `to` 特意取成 `state_.from`（"没变"的语义），
于是 `from == to == 0.9.0` 错得**自洽**，看起来完全像一条正常的上报。

**解决措施**：`Session::DoCheck()` 里，在 `EnterPhase(kChecking)` **之前**三行：
`state_.from = current_version_`（有变化时）+ `state_.to.clear()`（清单还没解析，目标未知）。
顺序不能反：`EnterPhase` 内部就会 `PublishProgress`，晚一步照样发一条假上报。
实测改完 `evt/progress {from:201001,to:""}` → `evt/done {from:201001,to:201001}`，
T7 264 项全 PASS。归档 BUG_CASES §2.36 / TESTLOG §5.60。

**面试怎么讲**：一句话 ——「**上报字段必须来自本轮的真实观测，不能来自持久化残值**」。
再展开两层：
① 状态文件的定位是「崩溃后可恢复的**进度快照**」，不是「当前状态真源」；凡是上报/计费/对账
用的字段，都必须每轮重新探测（这里是 `readlink current`），否则就是把上电前的记忆当现实。
② 这类 bug 的可怕之处是**错得自洽**：`from == to` 在 "up-to-date" 语义下毫无违和感，
单测和正常流程都测不出来（正常流程每次覆盖残值），只有拿设备现场状态对照才暴露。
可迁移判据：**同一个概念只能有一个真源**；如果两个来源同时存在（持久化 vs 现读），
就必须在入口处显式对齐，并思考「谁在什么时刻覆盖谁」—— 尤其别把对齐动作放在会触发上报的
函数之后。


### 4.43 「只改一个组件的版本号」，为什么另外两个组件的版本会凭空消失？

**现象**：`make package ONLY=media COMP_VERSIONS="media=1.00.02"` 打包成功（rc=0、签名正常、
包大小不变），但仓库根的 `.versions` **只剩 `media=1.00.02` 一行**，`comm` / `upgrade` 两行没了；
下一次不传 `COMP_VERSIONS` 的打包里，这两个组件的 `component_version` 就缺失，
设备侧判重静默失效 —— 从「18 ms up-to-date」退化成「每次都重下 8.4 MB」。

**根因原理（到函数级位置）**：
一个语义混淆，在两个层面各犯一次：**「这次没提到这个键」被当成了「这个键没有值」**。
① `Makefile::package` 的写回是 `printf '%s\n' "$(COMP_VERSIONS)" | tr ',' '\n' > $(VERSIONS_FILE)`
—— `>` 是**全量覆盖**，而 `COMP_VERSIONS` 的语义只是「要改哪些」（增量）。改一个=删两个。
② `build_packages.sh::component_version_of()` 对命令行没提到的组件返回空串，下游
`tools/manifest.py` 写的是 `cv = ENV.get("COMP_VER"); if cv:` —— **空就不写这个字段**。
于是：缺省 → 缺失 → 字段消失 → 判重退化。三层各自都在自己的契约内正确，**没有任何一层报错**，
这就是它比「打包失败」难查的地方：构建链路零告警，症状只出现在远端设备的行为（变慢，不是变错）。

**解决措施**：
① Makefile 写回改成 **awk 合并**：已存在的键就地改值、未提到的键原样保留、新键追加；
临时文件 + `mv`，中途失败不留半截。
② `build_packages.sh` 在命令行只给部分组件时，其余从 `.versions` **补齐**（命令行优先），
并打一行 `组件版本：命令行未提到的按 .versions 补齐（comm=…,upgrade=…）` —— 让「补了什么」可见。
③ 三处帮助文本都改成「只写要改的那一个；写回是合并」。实测：
`make package ONLY=media COMP_VERSIONS="media=1.00.02"` → `.versions` 三行齐全、包内
`component_version=1.00.02`、`requires` 两条 ABI 戳都在。归档 BUG_CASES §2.37 / TESTLOG §5.61。

**面试怎么讲**：一句话 ——「**「没提到」和「没有值」是两个语义，中间少一个 merge 就把前者
降级成了后者，而链路上每一层都认为自己没错**」。展开两层：
① 写回配置文件时，输入是「增量」还是「全量」必须在代码里定死一种；`COMP_VERSIONS` 天生是增量，
所以写回必须 merge（同理适用任何 `--set key=value` 型 CLI）。
② 「空即跳过」的宽容只在**消费端**是对的（老包没有这个字段要兼容），在**生成端**是危险的 ——
生成端应该「缺就报错」。判据：同一个宽容写法，放在读老数据的地方是兼容，放在写新数据的地方
就是**静默降级**。


### 4.44 一行代码都没改，重新打一次包版本号就变了；设备为什么还把它当成新包？

**现象**：
发布侧只是「重新打一次包」（改了个 config、或者手滑又跑了一次 `make package`），版本号就从
`1.00.00.20261204.210618` 变成 `1.00.00.20261204.211530`。设备收到后老老实实下载 8.4 MB、
解包、切 `current`、把三个进程全重启一遍 —— 跑起来的二进制**和上一版字节完全一致**。
反过来更糟的一种：只重编了 `comm`，`media` 的二进制一个字节没变，整包版本照样变，
设备侧也就照样"全量升一遍"。也就是说，「同版本就跳过」这条判重路径**永远命中不了**，
判重等于不存在，每次重发都是白装。

**根因原理（到函数级位置）**：
1. 旧 `Makefile` 写的是 `BUILD_STAMP := $(shell date +%Y%m%d.%H%M%S)` —— 这个 `$(shell …)`
   在 **make 解析 Makefile 时**求值，也就是**每次调用 make（打包时）都拿当前时刻**。
   所以它记录的从来不是"这批二进制什么时候编出来"，而是"这次打包动作发生在几点"。
2. 设备侧那条短路在 `src/upgrade/manifest.cpp::CheckManifest` 的最前面：
   `if (!force && !SemverNewer(manifest.version, current)) return E_UP_TO_DATE`；
   `current` 由 `slot_manager.cpp` 从 `releases/<ver>` 目录名（即 `current` 软链）读。
3. 于是链条闭合：**目录名 = 打包时刻拼出来的版本** → 同一批产物每次打包生成一个新目录名 →
   `SemverNewer` 恒为真 → 短路分支永不进入 → 必然重下、必经切链。
4. 本质是**语义错位**：版本号本该是「这批二进制的身份」（内容/编译的派生量），
   却被实现成「这次打包动作的身份」（时间的派生量）。凡是「每次执行都会变」的量
   （`date` / 随机数 / PID / 自增计数器），只要它不由内容变化驱动，就不可能当内容指纹用。

**解决措施**：
1. `Makefile` 把戳从「打包时算」改成「**编译时持久化 + 按产物 mtime 判新旧**」：
   新增 `stamp` target，拿 `out/bin/evs_*` 与 `out/lib/lib*.so` 去和 `.build_stamp` 比
   （`find … -newer`）—— 只有产物比戳新、或戳不存在，才写入新戳；否则打印
   「产物未变，构建戳保持」直接返回。
2. `build` / `media` / `comm` / `upgrade` / `proc` 每个编译入口**编译完都调 `stamp`**
   —— 单进程构建（`make media`）不调的话，「只编 media + 打包」会得到「二进制变了、
   版本没变」的包，设备反而误判成同一个包（比原来更难查）。
3. `package` 改成 `package: build`（增量），并在戳为空时直接报错：保证「打进包的二进制」
   和「戳」是同一批产物；顺带打印戳的来源文件，提示「same stamp ⇒ same version」。
4. 一个必须记住的实现细节：`BUILD_STAMP ?= $(shell cat $(STAMP_FILE))` 要**递归展开**。
   写成 `:=` 会在 Makefile 解析时（编译之前）就把旧戳读进变量，结果是"这轮改完代码打包，
   版本号还是上一次的"——看起来像没生效，其实是求值时机错了。
5. 纯配置变更确实需要新版本时，给个显式出口：`make package VERSION=1.00.01`
   （抬语义版本），而不是靠时钟。组件级变更仍走 `.versions` / `component_version`（§4.43）。
6. 验证方式就是幂等性本身（TESTLOG §5.62）：`rm -f .build_stamp && make` → 得到新戳；
   紧接着再 `make` → 「产物未变，构建戳保持」；`make package ONLY=media` 连打两次（间隔 3 s）
   → **两次都是 `1.00.00.20261204.210618`**，`dist/<ver>/` 被原地覆盖；
   `touch media_service.cpp && make` → 戳变 `…210908`，重打才换版本。

**面试怎么讲**：
一句话 —— 「**版本号必须是产物的身份，不能是动作的身份；由时钟驱动的量，不可能识别内容。**」
展开三点：
① 判重/缓存/增量更新这类机制，全部依赖「同一个输入 → 同一个标识」，所以标识必须由
   内容或编译事件派生，而不能由「我第几次做这件事」派生。这就是内容寻址（`sha256`）比
   时间戳更可靠的原因；用时间戳是可以的，但**必须由内容变化来触发刷新**。
② 排查这类 bug 的抓手是**幂等性测试**：同一份输入跑两遍，输出应当一致。我们在本机连打两次包
   比对版本号，一次就暴露了 —— 而所有单元测试都是绿的，因为每一层都在自己的契约内正确。
③ 知道局限才能讲得可信：mtime 不是内容哈希（`make` 判定无需重编时就不刷新，这正是要的语义；
   但 `touch` 一个文件也会让戳变）；更强的是对产物做内容哈希当版本后缀，代价是每次都要扫全量
   产物、且失去人可读的时间序。当前选择 mtime 是**成本/收益**权衡，若要跨机复现（同源码不同机器
   出同版本号），就得换成内容哈希。

### 4.45 头文件里明明有 `im_nn_t` 和 `imquantize`，为什么 RGA 就是做不出 int8？

**现象**：
AI 节点要做 RKNN 推理，模型输入是 int8、`zp=-128`、`scale=1/255`，而 RGA 只能出 uint8(0..255)，差个 128。
方案看起来现成：RGA 头文件里 `im2d_type.h:275-282` 有 `im_nn_t{scale_r/g/b, offset_r/g/b}`，
`:303` 的 `rga_buffer_t` 里有 `nn` 字段，`im2d_single.h:264` 还有专门的 `imquantize(src,dst,nn_info,sync)`。
填 `offset_r=g=b=-128` 就该一步到位、直写 NPU 的 dma-buf，全程零拷贝。
实际跑：`imquantize` 直接 `status=0`（日志 `RgaBlit(1483) RGA_BLIT fail: Invalid argument`）；
换成 `improcess()` + `src.nn`，**返回 `status=1`（成功）**，但输出是 `00 00 FF` —— 纯 CSC 结果，
`-128` 完全没生效、**也不报错**。
更糟的是同一时刻还踩了第二个坑：CPU 通过 `rknn_create_mem` 的 `virt_addr` 去读 RGA「刚写进去」的内容，
一次读到 `00 00 00 00`、下一次同样的代码读到 `FF 00 00 FF` —— 于是先怀疑「RGA 根本没写进去」，方向错了半天。

**根因原理（到函数级位置）**：
1. `nn` / `imquantize` 是 **RGA2 时代**的 normalize 硬件通路（RK3288/RK3399/RK3568 那代）。
   RK3588 只有 **RGA3**，没有这条通路：`imquantize` 内部仍走老的 `RockChipRga` blit 接口 → `Invalid argument`。
2. `improcess` 的路径更阴：参数**被解析、被打进日志**（`nn: scale[r,g,b]=[1,1,1], offset[r,g,b]=[0xffffff80,…]`），
   但 RGA3 的 job 组装阶段**把这个字段丢了**，于是对外返回 `SUCCESS`、对内什么都没做 —— **静默降级**。
3. 第二个坑的根因在 `rknn_api.h:85` 的注释里写着：`rknn_create_mem` 分配的是 **cacheable** 内存，
   *"Users cannot directly access `output_mem->virt_addr` … you must use `rknn_mem_sync(ctx, mem, RKNN_MEMORY_SYNC_FROM_DEVICE)` to flush the cache."*
   RGA/NPU 是 DMA 设备，写的是 DDR；CPU 读 `virt_addr` 可能命中自己 cache 里的旧行。
   **「功能没生效」与「观测看到的是旧值」两个缺陷互相掩护**，这才是真正难查的地方。

**解决措施**：
1. **不碰这条死路**：RGA 出 uint8 就够了，改用 `rknn_inputs_set(type=RKNN_TENSOR_UINT8, fmt=NHWC)` 让 runtime 转 int8。
   实测代价 **0.332 ms/次**（1.2 MB 转换+拷贝）= 单帧 18.4 ms 的 **1.8%**，8 fps 下 0.26% 单核占用。
   → 因此**也没有**去改模型（onnx 前插 `Sub(128)`）：为省 0.3 ms 多维护一份改过图的模型，不划算。
2. **跨设备共享 buffer 一律 sync**：CPU 写后 `SYNC_TO_DEVICE`、设备写后 CPU 读 `SYNC_FROM_DEVICE`；
   后处理读输出优先用 `rknn_outputs_get()`（runtime 内部管 cache），别自己绑输出再手工 flush。
3. **验证手法**：用纯色 + 单值断言（期望 `80 80 7F`，实际 `00 00 FF`）把「功能是否生效」从「整条链路」里剥出来；
   再用**独立证据链**交叉验证（NPU 输出从 `09 E7…` 变到 `06 E5…` ⇒ RGA 确实写进去了）——
   **「没生效」和「看不到」必须分开证明**。
4. 落成规则：设计阶段凡是「头文件里有 API 就认为芯片能做」的假设，**P0 必须用 20 行探针验证**才写进文档。

**面试怎么讲**：
一句话 ——「**头文件里有 API，不代表这块硅能做；它甚至可能返回成功、只是悄悄不做。**」
展开：① 这类缺陷最贵的地方不是"报错"，而是"不报错"：`improcess` 把 `nn` 解析了、打印了、返回 `SUCCESS`，
   RGA3 的 job 组装却没这个字段 —— **错误不在你的参数上，而在这代硬件没有这个功能**；
② 定位靠**构造单值断言**而不是看真实画面效果，后者变量太多（模型、画面、推理、后处理都可能是"不对"的原因）；
③ 同时踩到的 cache 一致性坑说明**跨 CPU/设备共享内存要区分"没写进去"和"读不到"**，
   我们最终是用"NPU 输出变了"这条独立证据把两者拆开的；
④ 工程判断上要有成本意识：既然剩下的开销只有 0.332 ms（1.8%），
   就不该为了"零拷贝"的洁癖去维护一份改过图的模型 —— **先问收益够不够付维护成本，再问能不能做**。

### 4.46 文档里的「当前分支 / HEAD / 领先 N 笔」为什么一年改三次还是错的？

**现象**：
项目的接手文档（`docs/HANDOFF.md`）§0「事实卡」里有一行状态：
`HEAD = \`7ec5320\`，工作树脏（54 项未提交），领先 \`origin/rk3588\` 1 笔未推`。
它是一年前写的，后来每次有代码提交都会"顺手更新一下"，但**从来没有一次是对的**：

- 某次发现基线 hash `14c00ab` 被抄进了 **11 个 md 文件**，改一次漏 9 处；
- 改成 `3cd5f4b` 之后，又散进 5 个文件；
- 今天推完两笔提交，文档里 **6 处**「本地领先 1 笔纯文档、未推」当场全部过期；
- 最讽刺的一次：把 `HEAD = a9f6d3a` 写进 `a9f6d3a` 这个提交**自己**的改动里 —— 提交一创建，HEAD 立刻变成新 hash，**这个字段从诞生那一秒就是错的**。

**根因原理（到字段级位置）**：
1. **自指失效**。`HEAD = X` 是"记录自身所在版本"的字段。设文档在提交 `C` 中被写入 `HEAD = X`，则按定义 `C` 创建后 `HEAD = C`，而 `X = C` 的前提是"写入时 HEAD 已经是 C" —— 鸡生蛋。任何"记录自己所在版本"的字段都无法自洽，这与编译器自举（`cc1` 编译 `cc2`、`cc2` 再编译 `cc3`，`cc3` 里记录的"编译器版本"永远比源码新一步）是同一个结构。
2. **快照寿命 ≠ 文档修订寿命**。§0 事实卡是**快照**（snapshot），快照的有效期 = 到下一次 `git commit` 为止（分钟到小时级）；而文档的修订周期是天到周级。**寿命差两个数量级的状态，不该用同一种方式记录**。
3. **外部状态无法离线自证**。"是否已推"描述的是**远端**（`origin/rk3588`）的状态，本地工作树里没有任何东西能证明它 —— 唯一真源是现跑 `git rev-list --count origin/rk3588..HEAD`。把它写死，等于缓存了一个**没有失效机制（invalidation）**的值，必然返回脏数据。这和"C++ 里缓存 `size()` 却在 `push_back` 后不更新"是同一类 bug，只是宿主从内存变成了 Markdown。
4. **一处多份 = 多写多错**。同一句状态被复制进 11 个文件时，一致性维护成本从 O(1) 变成 O(n) 且没有编译器帮你检查 —— Markdown 没有类型系统，**拼错的 hash 和正确的 hash 长得一模一样**。

**解决措施**：
1. **按寿命分层，只写死稳定的那一层**：
   - 写死：**代码校准点** `3cd5f4b`（只在 `feat`/`fix` 级别变化，寿命天/周级，且真的影响"我该基于哪个版本改代码"）。
   - 不写死：HEAD hash / 领先笔数 / 工作树脏否 / 是否已推 —— 一律写成**查询命令**：
     `HEAD 以 \`git log -1 --oneline\` 为准` / `领先笔数以 \`git log --oneline origin/rk3588..HEAD\` 为准` / `工作树以 \`git status --short\` 为准`。
     读的人现算一次是毫秒级，比信任一个可能过期的缓存便宜得多。
2. **一处一份**（已写进 `docs/HANDOFF.md` §2.10）：状态只许出现在 §0，其余位置写字号 + 指针（"见 §0"），禁止复制正文。实测：`14c00ab` 那次之所以要改 11 个文件，就是因为"同一段话在三份入口文档里各存一份"。
3. **把"改文档"当代码来验证**：每次批量改完必须跑
   `git diff --check`（尾随空格/冲突标记）+ 全仓 `grep -rn '未推' .`（断言残留 = 0）+ md 结构自检（表格列数 / 代码块配对）。
   **肉眼过 diff 不算验证** —— 见下面第 4 条。
4. **批量改文档的工具纪律**：本轮踩到一个静默破坏的坑 ——
   `python3 -c "...replace('**已入库 \`3cd5f4b\`**', ...)"` 里，**反引号被 bash 的命令替换抢先执行**（`$(...)` 的孪生语法），`python3` 实际收到的是 `` `3cd5f4b` `` 的**执行结果 = 空串**，于是写进文件变成 `**已入库 **` —— hash 凭空消失，而破坏后的文本"看起来仍然正常"，grep 原 hash 甚至查不出来。
   修法：`cat > /tmp/x.py <<'PY'`（**单引号** heredoc，禁用一切替换）+ 脚本内 `Q = chr(96)` 拼反引号；每处替换 `assert s.count(old) == 1` 防误伤。

**面试怎么讲**：
一句话 ——「**文档里最容易写错的不是笔误，是那个会变的数值；而记录"自己所处版本"的字段，在定义上就不可能正确。**」
展开：① 判断标准是**寿命匹配**：值的变化频率比文档更新频率快一个数量级以上，就别写值、写查询命令 —— 这不是"勤快点多改几次"能解决的，是设计问题；
② 更本质的是**自指**：`HEAD = X` 写在提交 `C` 里，`C` 一生效 `X` 就过期，和编译器自举、`git describe` 不把自身 hash 写进产物是同一个道理；
③ 外部状态（远端是否已推）**本地无法自证**，写死等于缓存一个没有失效机制的值 —— 和 C++ 里缓存 `vector::size()` 不更新同构；
④ 落地靠**一处一份 + 可执行断言**（`git diff --check`、`grep` 残留为 0），而不是靠人记得改全 —— Markdown 没有类型系统，拼错的 hash 和正确的 hash 长得一模一样；
⑤ 附带一个 shell 教训：批量改文档也会遇到"静默成功但结果错"（反引号被命令替换），所以**改完必须断言，不能只看 diff**。

### 4.47 一条测试断言红了两个星期，为什么没人发现？（`FAIL: E10 ch0 是 7 节点`）

**现象**：
给 AI 节点（`module_ai`）插进 ch0、把 T5 的节点数断言从 6 改成 7 之后，临时打开
`add_subdirectory(test)` 跑 `test_builder`，结果 `passes=64 fails=1`：

```
FAIL : E10 ch0 是 7 节点（含 vpss + ai + osd），ch1~ch3 各 3 节点（vi->push->print）
ok   : E11 ch0 顺序 vpss0 -> ai0 -> osd0 -> rtsp0（下标 1/2/3/4）
```

链**建对了**（`vpss0 -> ai0 -> osd0 -> rtsp0`，E11 绿），红的是"ch1~ch3 各 3 节点"这半句：
`config/node.json` 里 ch1 自 2026-12-02 起就有 `osd`（4 节点）。也就是说这条断言**在 AI 之前就已经红了**，
我改的只是让它暴露出来。

**根因原理（到行级位置）**：
1. **断言是"基线快照"，不是一个可推导的性质**。E10 写的是
   `sets[1].nodes.size() == 3`（`scripts/tests/t5_builder.cpp:388`），它的真值来自"当时 ch1 有 3 个节点"。
   2026-12-02 给 ch1 加 `osd` 时，改动落在 `config/node.json` + T3 断言（`t3_node_json.cpp:200` 及时改成 4），
   **T5 的 E10 没人改** —— 同一个事实在两条测试里各写一份，改一处漏一处（与 INTERVIEW §4.46 的"一处多份"同源）。
2. **它不在任何默认门禁里**。`src/main/CMakeLists.txt:103` 的 `add_subdirectory(test)` 是**注释状态**，
   所以 `test_builder` 根本不会被 `make` 构建；而 `make test` 是 `set -e` + glob 跑 `scripts/tests/run_t*.sh`，
   第一个动作是 `cmake --build build --target test_builder` → `gmake: No rule to make target 'test_builder'` →
   **整个 `make test` 在 T5 这一步就退出**。于是既没人跑 T5，也没人跑完整的 `make test`
   （`Makefile:339-351` 其实已用注释写着"T5 需先取消注释"，只是没人把它当门禁）。
3. **红着的断言比没有断言更糟**：`FAIL` 与"目标没构建"混在一起时，下次真出问题会被当成"又是那条老红"。
   这也是为什么本轮必须先把它改对，再谈"T5 全绿"。

**解决措施**：
1. 把 E10 改成真实形状（ch0=7 含 `ai`、ch1=4 含 `osd`、ch2/ch3 各 3），并在注释里写明
   "这条曾写死 3，ch1 加 osd 后就一直红着（目标不在默认构建里，没人跑它）"；
   E11 从"osd 在下标 2"扩成 `vpss0 -> ai0 -> osd0 -> rtsp0`（一次断言覆盖 ai 与 osd 的相对位置）。
2. 验证方式写进 TESTLOG §5.66：临时取消注释 → configure 到 `/tmp/evs-t5` → build `test_builder` →
   **立刻恢复** `src/main/CMakeLists.txt` 并用 `git status --short` 断言该文件无改动。
3. 遗留（未在本轮做，已记录）：要么把 `test_builder` 重新纳进默认构建（并让 `run_t5_builder.sh` 不再写死
   `build/`），要么在脚本开头显式检测目标缺失并给出"需先取消注释"的一行提示 —— 二选一，
   别让"目标不存在"继续伪装成"测试失败"。

**面试怎么讲**：
一句话 ——「**测试断言是基线快照；基线动了而断言没动，它就从"守护"变成"噪声"，而且比没有测试更危险。**」
展开：① 同一个事实（"ch1 有几个节点"）被两条测试各写一份，就是"一处多份"在测试里的版本 ——
一致性没有编译器帮你检查；② 只改配置就能让断言失效的测试，**必须在默认构建 / 默认门禁里跑**，
否则它红不红取决于"谁今天想起来跑它"；③ 我这次靠"改一处、跑一次"发现它，
这恰恰说明**那条断言在生产里没有生效**；④ 处理顺序是"先把它改对，再说全绿" ——
带着一条老红的测试去验收新功能，等于给自己留了一个将来会误判的坑。

### 4.49 四路 AI 压测里三路每帧 `参数越界`：闸门拿「整块画布」跟源比大小（2026-12-06）

**现象**：P2 单路验收（ch0 = 1920×1080）全绿：`out=840/840`、`rga_fail=0`。把 ch1~3
（`build/file/test*.mp4`，**1024×576**）也接上 `ai` 节点做四路压测，120 s 里**只有 ch0 在推理**
（`run=880`，理应是 3 500+），`rga_fail=2846`，每路日志都是
`[ai] chX RGA 预处理失败（nv12_to_rgb888: 参数越界（… src 1024x576 stride 1024，dst 640x640
stride 640，rect (0,140) 640x360)）`。视频侧 fps 一点没掉（23.8~30.6）。

**根因原理（到函数级代码位置）**：

1. `ai_engine.cpp::ComputeDstRect()` 在 letterbox 模式下算出的落笔矩形是
   `(0,140) 640×360` —— **比源小**；外面那圈 640×640 是"模型输入画布"，其中大半是 114 灰边条。
2. `ai_preprocess.cpp::nv12_to_rgb888()` 的参数闸门里写的是
   `dst_w > src_w || dst_h > src_h` —— **拿画布跟源比大小**。`640 > 576` 恒真 →
   每一帧都在"进 RGA 之前"被拒（`ret=false`，`last_error` 就是"参数越界"）。
3. `module_ai.cpp::run()` 的失败语义是"本帧跳过 + 限流日志"（DESIGN_AI §6.4），
   视频链路照常 30 fps，节点 `profiler` 段仍是 μs 级 → **所有"看视频好不好"的验收都是绿的**。
4. 单路为什么发现不了：ch0 是 1080p，`640 ≤ 1920`、`640 ≤ 1080`，这条判据一次都没触发。
   **判据和"源的形状"耦合，而单路验收只覆盖了一种形状。**

**解决措施**：

1. 闸门只校验与落笔矩形相关的量（`dst_rect_w/h > 0`、正偶数、`dst_x+dst_rect_w ≤ dst_w`、
   `dst_y+dst_rect_h ≤ dst_h`），**删掉跟源尺寸的比较**；注释写明两种模式都可能出现
   "落笔块 > 源"（拉伸模式 1024×576 → 640×640 就是 1.11× 放大，RGA 支持）。
2. 验收口径补一条：多路压测看 **`run` 增速 ≈ 路数 × target_fps**，且 `rga_fail/run_fail` 必须为 0。
   修复后四路 120 s：全局 `run=3760`、`infer=15.3~18.5 ms`、`dropped=0`、`out=3760/3760`、fps 不掉。
3. 档案：`BUG_CASES` §2.41（含"为什么单路抓不到"与定位过程）。

**面试怎么讲**：一句话 ——「**校验要校验"真正会写的那块区域"，不是外框；这类错只有换一种输入形状
才暴露，所以异分辨率的多路压测是必需项，不是锦上添花。**」
展开：① 边界检查"比错对象"不会报错，只会**永远拒绝** —— 日志里写"参数越界"，其实是"我算错了"；
② 降级语义越优雅越容易藏 bug：视频全绿、日志还限流，只有 `run` 计数和 `rga_fail` 能说话，
**验收必须看计数**；③ 修的时候把"画布 / 落笔区"写进注释，下一个人（很可能是我）才知道两者不能混。

### 4.50 「推理线程崩了别带死视频」到底能做到哪一步？——异常兜底 + 熔断 + 看门狗（2026-12-06）

**现象/诉求**：要求"推理线程 crash 隔离"。但**同进程内捕获不了 SIGSEGV**（在信号处理器里
`siglongjmp` 是 UB，`std::terminate` 之后也没有"回到主循环"这条路），所以先要把"崩溃"拆开看。

**根因原理（三类失败，三种对策；位置都在 `ai_engine.cpp`）**

| 失败形态 | 原来的后果 | 现在怎么处理 |
| --- | --- | --- |
| C++ 异常从 `ProcessOne()` 逃出 worker | 异常跨线程边界 → `std::terminate`，**整个媒体进程退出** | `WorkerMain()` 里 `try/catch(...)` 兜住，计 `fail_exc`；`AiRequest::frame.Release()` **幂等**，异常路径也不会漏还池块 |
| 持续失败（模型/驱动/权限不对） | 每帧一条错误日志，`latest` 永远空，日志被刷爆 | `fail_streak` 连续 50 帧（8 fps ≈ 6.7 s）→ **熔断**：`degraded=true`、清 pending（归还池块）与 latest、`submit()` 恒 false → 节点转纯透传 |
| 驱动/NPU 挂死（`rknn_run` 不返回） | 每路 1 个池块永不归还、线程静默停摆、**没人知道** | `busy` + `busy_since_us`（worker 置/清）＋ `submit()` 侧看门狗：>3 s（正常 16~20 ms、P99 26.8 ms）→ `TripHang()`：**detach**（join 会把媒体线程一起冻住）+ 熔断 + **有意不销毁 ctx** |
| 真 SEGV / abort | 进程死 | 同进程无解 → `crash_handler` 抓 core + systemd 重启；要"一秒不断"只能拆进程（DESIGN_AI §3.5 形态 D） |

**几个实现上的关键判断**

1. **熔断判据是"连续"不是"累计"**：一次 RGA 抖动、一次 NPU 超时都是正常的，只要中间有一次成功
   就把 `fail_streak` 清零（`Impl::OnFrameOk()`）。
2. **看门狗只能 detach，不能 join**：卡死的线程正占着调用它的媒体线程要等的东西，join 等于把
   **视频线程也冻住** —— 那正是我们要避免的事。代价是那一个 `rknn_context` 不能销毁
   （线程随时可能复活并继续用它），所以 `deinit()` 里 `abandoned==true` 时**有意泄漏**并打一行日志。
   这是"用泄漏换存活"的明确取舍，不是疏忽。
3. **熔断之后连"晚到的成功"也不能发布**：被放弃的线程 8 s 后可能真跑完手头那一帧，第一版我漏了这条，
   它把结果写回 `latest` → 下游会拿着一个冻结的框一直画（等于没熔断）。测试里 `FreeMem` 从
   `100 槽位` 变 `150 槽位` 把这条暴露出来，现已在发布点加 `if (!degraded)`。
4. **只在坏硬件上才走的路径必须能回归**：加了测试钩子 `EVS_AI_FAULT=rga|run|hang:<ms>`
   （`getenv` 读一次，默认不设 ⇒ 生产行为完全不变）。

**解决措施 / 证据**（TESTLOG §5.68）：三种注入各自复现一次 —— `run`/`rga`：第 50 帧熔断，
四路各打一条"引擎拒绝提交（已熔断…）"，视频照常 30/24 fps，退出 `FreeMem 50 块 / 100 槽位`、
`[main] FreeMem 完成，进程正常退出`；`hang:8000`：看门狗在 **3006 ms** 触发，
`deinit` 打"因看门狗放弃过推理线程，本次不销毁 rknn ctx（有意泄漏，避免 UAF）"，进程照样正常退出。

**面试怎么讲**：一句话 ——「**"隔离崩溃"先要分清是哪一种崩溃：可返回的错误、卡死、还是 SIGSEGV。
前两种能在进程内解决（熔断 + 看门狗），第三种只能靠进程边界。**」
展开：① 熔断用"连续失败"而不是"单次失败"，偶发抖动不能被判死；② 看门狗只能 detach 不能 join，
因为 join 会把调用方也冻住；detach 的代价是资源不能释放，**用泄漏换存活是有意的取舍**，
必须打日志让运维知道为什么内存不降；③ 熔断要把"晚到的成功"也挡住，否则下游用一个冻结结果一直画；
④ 只走坏路径的代码不写故障注入就等于没测过。

### 4.51 一条报文里两个时间戳，为什么必须同一基准？（2026-12-06）

**现象**：`report.detect` 第一次跑通，抓包看到

```json
{"v":1,...,"ts":6635927,"msg":{"frame_ts":1796551418145,...}}
```

两个"时间"差三个数量级：`ts` ≈ 6.6e6，`frame_ts` ≈ 1.79e12。下游想算「检测结果相对采集时刻
晚了多久」，减出来是 `-1.79e12` 这种垃圾值；想按 `ts` 排序/对齐云端日志，也全部落在 1970 年附近。

**根因原理（函数级）**：`media_command_bridge.cpp` 的 `NowMs()` 用的是
`std::chrono::steady_clock`（**自开机**起的单调毫秒，本机 ≈ 1.8 小时 = 6.6e6 ms），
它的正确用途是**进程内超时/退避比较**（`next_retry_ms_` / `retry_delay_ms_`，单调、不受 NTP 调钟影响）；
而 `msg.frame_ts` 来自 `FrameBuffer::timestamp_ms`，是**墙钟 epoch ms**（`system_clock`）。
我在写 `publish_reports()` 时图省事复用了同一个 `NowMs()`，于是同一条报文里混了两个时间基准。
**这类 bug 只在"跨系统消费"时才疼**：本机看日志两个数字都"像个毫秒值"，不会报错；
一旦下游要算延迟 / 做对齐，才发现它们不在同一个坐标轴上。

**解决措施**：新增 `NowEpochMs()`（`std::chrono::system_clock::now()` 的毫秒）**只**给信封 `ts` 用，
`NowMs()` 继续只做进程内比较；两者注释里互相点名（"不要混用"）。验证：抓包 `ts=1796551769700`
与 `frame_ts=1796551769628` 差 72 ms（1~3 帧，符合抽帧 + 推理的预期），结构断言脚本 0 失败
（TESTLOG §5.69）。文档里同时写死口径：`ts` = 发布时刻、`frame_ts` = 采集时刻，**都是 epoch ms**。

**面试怎么讲**：一句话 ——「**时间戳先问基准，再问精度。**`steady_clock` 单调但无绝对含义
（适合测超时），`system_clock` 有绝对含义但会被 NTP 调（适合跨系统对齐）；两者混在一条报文里，
测超时的那套代码没毛病，消费方却永远算不对差值。」
展开：① 接口里出现两个时间字段，就必须在类型/命名/文档上钉死"各自是什么基准"，否则下一个人
（包括三个月后的自己）一定会拿错；② 单元测试抓不到这类错 —— 两个数都合法，只有**跨系统语义**
错了，所以要么加"结构断言"（本轮的 `/tmp/p3_rep_assert.py` 就是断 epoch 区间），要么在抓包上人眼核；
③ 同一个道理适用于"设备开机时间 vs 云端时间"、"帧 PTS vs 墙钟"——凡是跨进程/跨设备比较时间，
先把基准对齐再谈精度。

### 4.52 「配好了却没框」：三层静默降级，一行日志都不显眼（2026-12-06）

**现象**：`config/ai.json` 里 `enable=true`、`draw.enable=true`，模型路径填了，按文档跑起来
`evs_media`——**画面一个框都没有**，进程不报错、fps 正常、视频流畅。

**根因（三个独立的"配了但没生效"，任何一个都足以让框消失）**

1. **构建是 OFF 版**：用户跑的是默认 `make` 产出的 `out/bin/evs_media`（`BUILD_AI_RKNN=OFF`），
   `ai` 节点从 `start()` 就降级成透传。日志只有一行 `[ai0] AiEngine 初始化失败: 本构建未启用 RKNN`
   ——夹在 100+ 行启动日志里，很容易漏。
   更坑的是**按文档改成 ON 也可能无效**：`make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON"` 在
   `out/` 已 configure 过时**静默不生效**（顶层 `build` 目标只在 `$(BUILD)/Makefile` 不存在时才 configure），
   必须 `... reconfigure`。
2. **模型路径不存在**：`config/ai.json` 默认写的 `/opt/edgevision/models/yolov8n.rknn` 在本机
   根本不存在（真实副本在 `install/rk3588/model/yolov8n_rk3588.rknn`）→ `rknn_init` 前就被拒 →
   同样降级透传。**我上一轮验收用的是 `/tmp/ai4cfg/ai.json` 临时配置，所以"我这儿绿、用户那儿空"**。
3. **画面里没人**：模型和引擎全就绪（`infer=16.0ms run=120 rga_fail=0`）但 `det=0` →
   `draw=0 帧`。`class_filter=[0]` 只算 person，摄像头对着空场景时本来就没有框可画。

**顺带踩到的一个真 bug**：我在 `config/ai.json` 的 `_comment` 里写了 `${REPO}/install/...`，
配置管理器把**注释里的 `${...}` 也做变量展开**、展开失败就拒掉整份配置：

```
[main] 配置加载失败: ... config.include(整个文件)._comment[19]: 无法解析引用 ${REPO}（路径不存在）
```

**解决措施**

1. `Makefile` 的 `make info` 增加 `BUILD_AI_RKNN = ON/OFF（…能画框 / …纯透传，画面不会有框）`
   —— **让静默的编译期开关变成可观察状态**；文档里的命令统一改成
   `make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON" reconfigure && make media`。
2. `config/ai.json` 的 `model` 默认值改成本机真实存在的副本，注释里把"三步缺一不可"和
   "`make` 不会重新 configure"写死；`thickness` 2 → 4（1080p 缩略图上 2 px 几乎看不见）。
3. `module_ai/README.md` 新增 §5.1「画面没有框？按这四步查」：**构建有无 NPU 通路 → 模型文件在不在
   → 是不是在看 ch0（只有 ch0 插了 ai 节点）→ `[ai0] draw=N 帧` 计数**，每步给日志指纹。
4. `config/README.md` §5.7 增加一条规则：**`_comment` 也会被展开，示例里别写 `${...}`**。
5. 验证（§TESTLOG 5.70）：ON 构建 + 修正后的默认配置 + 有人素材，`[ai0] draw=3 帧`，
   把 NV12 原帧录像后扫 Y 平面 → 3 帧命中 `bbox x=0..319 y=141..493`，**上下各 4 行、左右各 4 列**
   的 149 灰度长段（= `thickness=4` 的边框）。

**面试怎么讲**：一句话 ——「**降级要静默，但状态必须可观察**：AI 挂了不能拖死视频，所以逐级降级是对的；
但代价是"没生效"和"生效了没结果"看起来一模一样，所以（a）每个降级点要有可 grep 的唯一指纹，
（b）关键的**编译期**开关要能被 `make info` 这类命令直接读出来，（c）验收必须用**和用户完全相同的
默认配置**跑一遍，不能拿临时配置代过。」

展开：① "三个条件缺一个就静默失效"这类问题，正确解法不是加更多断言，而是**给排查指定顺序**（先看构建、
再看依赖、再看数据、最后看输出计数），让人 30 秒内走到答案；② `make` 的 `CMAKE_FLAGS` 只在首次
configure 生效，是 CMake 的固有行为，文档层面必须写成 `reconfigure`，否则用户会以为"我已经开了 ON"；
③ 配置文件里的"注释"不是注释——JSON 没有注释语法，`_comment` 只是普通字符串，配置层照样做变量展开，
所以**文档示例里的 `$`、`{}`、`${}` 都要小心**（同族的还有 shell 变量、正则 `\`、XML 实体）。

### 4.53 "按时间触发"的任务：为什么 `last = now` 会漂、`next_due += interval` 不会（2026-12-06）

**现象**：`config/ai.json` 写 `target_fps=8`，节点日志换算只有 **7.5 fps**（20 s 跑 150 次推理）。
P2 压测时四路 `run=3760 / 120 s`（标称 32/s）也是同一档偏差，当时用"10% 容差"把它稳在 7.5 就记成
"可接受"了 —— 等于把 bug 记成了参数。

**根因原理（到函数级代码位置）**

`AiNode::run()` 里抽帧判据原来是：

```cpp
const uint64_t due_us = submit_interval_us_ - submit_interval_us_ / 10;  // 0.9 × 125 ms
if (now_us - last_submit_us_ >= due_us) {   // 125000-12500 = 112500
  /* 提交 */
  last_submit_us_ = now_us;                 // ★ 下一次从"这次实际提交的时刻"重算
}
```

* `run()` 只在**帧到达时**被调用 → `now_us` 只能落在帧栅格上。30 fps 源 = 33.33 ms 栅格；
  `target_fps=8` 的 125 ms 落不到栅格上：`125 / 33.33 = 3.75`，只能取 **4 格 = 133.3 ms**。
* `last = now` 把"这一次晚了 8.3 ms"丢掉 → 下一拍又得整 4 格 → 稳态 `1 / 0.1333 = **7.5 fps**`。
  误差既不累积（不会越跑越慢）也不抵消（永远差那 0.25 格）。
* 10% 容差把阈值降到 112.5 ms，只够把"3 格（100 ms）差一点点够不着"这一档救回来上（7.0 → 7.5），
  **改不了栅格粒度** —— 想拿到 8.0 fps，判据必须是"绝对 deadline"，不能是"距上次多久"。

**解决措施（`module_ai.cpp` 顶部，纯函数 + 被 `test_ai` 直接断言）**

```cpp
bool AiNode::ShouldSubmit(uint64_t now_us, uint64_t interval_us, uint64_t *next_due_us) {
  if (next_due_us == NULL || interval_us == 0) return false;
  if (*next_due_us == 0) { *next_due_us = now_us + interval_us; return true; }   // 首帧立即
  if (now_us < *next_due_us) return false;                                       // 没到点
  *next_due_us += interval_us;                                                   // ★ 累加
  if (*next_due_us <= now_us) *next_due_us = now_us + interval_us;               // 落后→重新对齐
  return true;
}
```

* deadline 序列严格是 `interval` 的整数倍 → 长期平均**严格等于** `target_fps`，单次间隔在
  100 / 133 ms 之间跳（帧栅格决定的，不可能更平滑）。
* 落后超过一个间隔（长时间没帧 / 引擎连续拒绝）→ **重新对齐、不补跑**：补跑会把 NPU 打满，
  而引擎队列深度 1 是覆盖式的，补的请求也会被下一帧盖掉。
* 魔数容差删除：`target_fps` 改成 30（interval=33333）也不用重新猜参数。
* 验证：`test_ai` D7 = 同一段 600 帧栅格 **160 次**（8.0 fps），D8 = 旧算法 **150 次**（7.5 fps，
  把旧行为也留在测试里做反向断言）；实跑 `[ai] run=80 / 10 s` = **8.0 fps**。

**面试怎么讲**

一句话 ——「**"按时间触发"的任务用"下一个 deadline"，不要用"距上次多久"**：`last = now` 会把每次的
量化误差重新吃一遍、误差不抵消；`next_due += interval` 只让单次抖动、长期无漂移。实测和配置对不上时，
先找**量化源**（帧栅格 / 定时器精度 / 整数除法），别用容差去盖 —— 容差只能把 bug 变得像参数。」

展开：① 这类问题难在**发现**而不是修：7.5 与 8.0 差 6%，混在丢帧/启动耗时里看不出来，只有把
"20 s / N 次"的口径固定成断言才现形；② 我保留了旧算法的反向断言，这样"7.5 fps 是旧行为"本身也
成了被测对象，防止后人改回去；③ 同期还有一类同族坑：把"每帧 +1"当时间（心跳漂）、用 1 s 定时器
做 `min_interval` 节流（实际 1.02 s），判据都应该落在**单调时钟的绝对量**上。

### 4.54 跨节点传数据：为什么"加一个元素类型"比"改参数模型三条链"便宜？顺带一条冷启动误告警（2026-12-06）

**现象**

M2-2 要在 OSD 上画 AI 检测框 + 类名/置信度。设计文档（DESIGN_AI §7 的 M2 表）当时写的是：
"要改 `OsdParams` 参数模型 + 校验 + 回写三条链"，估的是"1 天起"。实际动手只加了一个
**元素类型** `type: "ai"`，`osd_params.cpp` 里 `ApplyPatch` / `Persist` / 快照那三条链
**一行没改**，热更寻址与关机回写自动就有了。

同时第一版一启动就报一条错：

```
[osd0] 配置里有 ai 元素，但块上没有 "ai" 槽位（上游没接 AiNode 或接在 osd 之后）
```

而链路明明是 `vi → vpss → ai → osd`，AI 那边也在正常推理。

**根因原理（到函数级代码位置）**

1. **参数模型本来就是类型无关的**。`OsdParams`（`osd_params.{h,cpp}`）的三层是
   `raw_`（文件段镜像）→ `ParseOsdSegment()` → `snapshot_`（`shared_ptr<const OsdConfig>`），
   所有写路径（`ApplyPatch` / `SetElementEnabled` / `Persist`）都只做"改 `raw_` → 重跑同一个
   `ParseOsdSegment` → 原子替换快照"。**没有任何一处 switch 元素类型**（唯一按类型分支出错的是
   `ParseElement` 里的校验分支和 `SelectorToJson` 的类型名表）。
   所以"加一个类型"= 在 `ParseElement` 加一个 `case`，其余全自动；而"改参数模型"是个伪需求 ——
   文档写的是"要支持动态框"，不是"要改三层结构"。
2. **节点间传业务数据用"块上的槽位"，不用指针**。`AiNode::run()` 每帧
   `block->_memMeta->set_ptr<AiResult*>(kAiResultSlot, new AiResult(*latest))`；`OsdNode::run()`
   只是 `data<AiResult*>(kAiResultSlot)`。为什么不让 `OsdNode` 持有 `AiNode*`：块已经在节点间
   流动、**生命周期由池子的引用计数管**（`getBlock`/`release`），槽位跟着块走，所以"数据可见性"
   与"帧可见性"天然一致；而节点指针在重建链路 / 热更新 / 多通道场景下随时失效，还得额外回答
   "AI 节点没起来时读什么"。
3. **误告警的根因是判据分不清"还没到"与"永远不来"**。AI 引擎冷启动要 `rknn_init` + 首次推理
   ≈ 0.3~0.5 s，这期间块上确实没有槽位 —— 第一版实现用 `if (!ai && !warned_)` 立刻告警，
   等于把**正常的启动时序**报成了配置错误。

**解决措施**

* `osd_params.h`：`enum class OsdElementType { …, AI = 5 }` + `OsdElement::label_mode/max_labels`
  + `OsdConfig::needs_ai()`（只统计 `enable=true` 的 AI 元素 —— 没配这个元素就**连哈希查找都不做**）；
* `osd_params.cpp::ParseElement()`：`case OsdElementType::AI` 只做校验（`label` 是枚举
  `none|cls|cls_score|score`、`max_labels` 1~100、空心框 `thickness>=1`）；`SelectorToJson()`
  的类型名表 5 → 6 项（**这是最容易漏的一处**，T9 O6 专门钉它）；
* 新增 `module_osd/osd_ai_draw.{h,cpp}`（纯函数，`OsdAiDraw` / `OsdAiLabelText` / `OsdAiClassName`）：
  框走 `pre::FrameDrawer::draw_box`、标签走 `pre::OsdRenderer`，**不写第二套 YUV 循环**；
* `module_osd.cpp::run()`：`const AiResult *ai = cfg->needs_ai() ? block->_memMeta->data<AiResult*>(kAiResultSlot) : NULL;`
  → `draw_frame(fb, *cfg, ai)`；告警改成**连续 60 帧（30 fps ≈ 2 s）都没有槽位才报一次**
  （`kAiMissWarnFrames`，见 `module_osd.cpp` 匿名命名空间），拿到槽位立刻 `ai_miss_ = 0`；
* `draw_frame()` 里对"AI 元素 + 没有结果"**提前 `continue`**（计入 `no_ai`），不算"画失败" ——
  否则"画面里没人"会每帧触发一次"一个元素都没画成"的告警；
* 验收：T9 **O 段 51 项**（含"无结果 / 空 boxes → 帧 0 字节改动"）、实跑
  `[osd0] ai 元素累计画框=176 个（300 帧）`、负对照（`ai` 元素关 → 无计数行）。

**面试怎么讲**

一句话 ——「**先分清"要改的是数据模型还是它的用法"**：声明式参数对象（raw → 校验 → 不可变快照）
对元素类型是开放的，加类型只需要加一个 `case`；真正的成本在"谁把数据给它"，而那部分我用
**块上的槽位**（随池块生命周期的 KV）而不是节点互指，于是两个节点谁都不用认识谁。
另外**告警的判据要能区分"还没到"和"永远不来"** —— 冷启动、首帧、握手期都属于"还没到"，
给它一个宽限期，日志里留下的是真问题。」

展开：① 这件事的价值不在代码量（新增 ~400 行），在于**没有把 OSD 的既有约束（COW 快照 / 原子回写 /
热更寻址）复制成第二套** —— 元素类型是配置，不是架构；② 槽位方案让"AI 挂了"退化成"OSD 少画几笔"，
与 DESIGN_AI 的"失败必降级、绝不掐断视频"是同一个纪律；③ 误告警那条本质上和"心跳超时要区分
未连接与失联"是同一类问题：**状态机的第一拍不该当故障**。

### 4.55 一条过时断言，为什么能让 8 个验收脚本一年没跑？（2026-12-07）

**现象**

审计时跑 `make test`，每次都在同一个地方停：

```
==== T3 node.json 自检结果: passes=115 fails=1 skips=0 ====
FAIL : ch0 osd 元素数 = 3（text + crosshair + pip，不与 general 合并）
make: *** [Makefile:344: test] Error 1
```

`scripts/tests/` 下有 9 个 `run_t*.sh`，实际只跑到第 4 个。

**根因原理（到函数级）**

1. `scripts/tests/t3_node_json.cpp` 的 B2 段直接写死 `seg["elements"].size() == 3`。
   `config/osd.json` 的 `channels["0"]` 在 `b683b69`（M2-2 检测框）里加了一个 `ai` 元素 → 变 4。
   代码是对的（osd 就是该画 4 个元素），**测试的期望值留在上一版**。
2. `Makefile:344` 的 `test` 目标是
   `@set -e; for s in scripts/tests/run_t*.sh; do echo "=== $$s ==="; bash "$$s"; done`。
   `set -e` + **字母序** glob ⇒ 第一个非 0 退出就整体中止：`run_t11_ai` → `run_t1` → `run_t2` → `run_t3`（红）
   → **`run_t5` / `run_t6` / `run_t7` / `run_t8` / `run_t9` 一次都没执行**。
   输出里只留 `Error 1`，不写"还有 5 个脚本没跑"。
3. 第二处隐形地雷：`run_t5_builder.sh` 依赖 target `test_builder`，而 `src/main/CMakeLists.txt:103`
   早就把 `add_subdirectory(test)` 注释掉了 ⇒ 就算修好 T3，T5 也会以
   `No rule to make target 'test_builder'` 再次中止整条链。

**解决措施**

* 断言跟上配置：期望值 3 → 4，并**同时断言第 3/4 个元素类型**（`pip`、`ai`）——这样"数量对了但顺序错"也能抓到，
  注释里写清"`pip` / `ai` 分别是哪次提交加进来的"（下一个改配置的人知道要同步这里）。
* 给历史调试 target 一个显式开关：`option(BUILD_LEGACY_TEST OFF)` 包住 `add_subdirectory(test)`，
  `testnode`（`main_node.cpp`，早期手写链路）再单独 `option(BUILD_TESTNODE OFF)` 把住；
  `run_t5_builder.sh` 自己 `-DBUILD_LEGACY_TEST=ON` generate —— **默认构建不受影响，验收脚本按需打开**。
* 结果：T3 `116/0/0`、T5 `65/0/2`、`make test` **RC=0**（9 个脚本全部执行）。

**面试怎么讲**

一句话 ——「**红灯不可怕，'红灯被当成常态'才可怕**：`set -e` + 字母序脚本让一个过时断言
静默停掉后面 8 个验收脚本，而失败信息只显示那一条断言，于是'CI 一直是红的'被读成'就是那条老断言'，
整个回归其实已经空转。修法不是删掉断言，而是①断言跟上配置并断言得更死（数量 + 顺序 + 类型），
②把'历史调试 target'做成默认关、脚本按需开的开关，别让它成为构建图里的隐形地雷。」

展开：① 这类问题的识别点是"测试失败了，但**你只看到一个**失败"——`set -e` + 顺序执行天然会遮蔽后续；
② 我后来给自己定的规则：**红灯出现的当天就修**，因为掩盖掉的不是一条断言，是后续所有脚本的覆盖面。

### 4.56 配置里写绝对路径，为什么能在开发机上"永远正常"？（2026-12-07）

**现象**

`config/node.json` 的 ch1~ch3 写的是

```jsonc
"src": "file:/mnt/nvme/workspace/EdgeVisionService/build/file/test1.mp4"
```

`config/ai.json` 的 `model` 同样是本机绝对路径。换一台机器：

* `build/` 在 `.gitignore` 里 → 三个 mp4 根本不存在；
* 失败形态极温和：`ViNode::run()` 里 `if (!m_capture->open(m_src)) { m_queue.release(block); break; }`
  → **该链路的线程直接结束**，其余三路照常跑，`SIGINT` 后 `FreeMem` 照样配平、退出码 0；
  日志里只有一行 `[vi1] open failed: …`，混在几百行 `frame#N` 统计中间。

**根因原理（到函数级）**

1. **配置把"环境"编码进去了**：绝对路径 = 用一台机器的状态描述长期配置，
   而 JSON 没有"相对谁解析"的语义（`include` 有：`JoinPath(base_dir, rel)`，`base_dir` = 主配置所在目录）。
2. **失败粒度与可见性错配**：`module_vi.cpp:228-233` 对"采集实现不可用"会在 `return` 前打一行明确错误，
   而 `module_vi.cpp:253-260` 的 `open` 失败只 `break`——同一类失败两种口径，"少三路"没有汇总行。
3. **开发机不可复现**：`build/file/*.mp4` 一直在，`make run-media` 每次四路出图 → 缺陷只在别人的机器上出现。

**解决措施**

* 新增 `NodeConfigManager` 的 `ResolveAssetPath()`（`src/common/configmgr/node_config_manager.cpp`）：
  `vi.src` 的 `file:` 部分与 `ai.model` 若是相对路径，按**主配置文件所在目录**解析（与 `include` 同一条规则，
  复用已有的 `JoinPath`）；**只处理这两个字段**，`record.dir` 保持"相对 cwd"的既有语义（否则录像会跑到 `config/` 下）。
  解析后打印 `[configmgr] <where>.src: 相对路径按配置目录解析 "file:2.mp4" -> "../config/2.mp4"`。
* 配置本身改成自洽：ch1~ch3 → `"file:2.mp4"`（`config/2.mp4` 已入库，h264 1920x1080@30），
  vi/push 的宽高 fps 四点同步改 1920/1080/30；`ai.model` → `"../install/rk3588/model/yolov8n_rk3588.rknn"`。
* 失败日志补后果：`open failed` 明确写"该链路不会再出帧，其余链路继续；先查文件是否存在，再看上面的解析结果"。
* 验收脚本一起对齐：`run_t3_node_json.sh` 的 ffprobe 探测也按配置目录解析相对路径（否则 E 段 9 条断言会
  **SKIP** 而不是 FAIL——总数从 116 掉到 108 却仍显示 `fails=0`）；`run_t11_ai.sh` 的临时配置在 `/tmp`，
  基准变了，脚本里把 `model` 改回仓库绝对路径。

**面试怎么讲**

一句话 ——「**配置里出现绝对路径，等于把'我的机器'写进了产品**。它不崩、不报错、内存还配平，
只是三路没有画面；而且在我机器上永远复现不出来。修法给配置一个明确的路径基准（相对配置文件目录，
和 `include` 同规则）、加载时把解析结果打出来、把'这条链路已经死了'写进日志 ——
**多链路系统里，静默降级比崩溃更难查**。」

展开：① 判断"该不该相对"的关键是**这个值属于谁的语境**——`vi.src` 属于配置（跟着仓库走），
`record.dir` 属于运行环境（跟着 cwd 走），所以只给前者加解析是对的，全量加会把录像写进 `config/`；
② 顺带学到的：测试`skip()` 比测试`fail()` 更危险（它会用"减少断言总数"换取绿灯），
所以改配置后必须回头改**探测逻辑**，不能只看 `fails=0`。

---

### 4.57 "可见光 1080p 那 8 ms 要不要改 FFmpeg 转码？"——先量出它是缩放还是色彩转换（2026-12-07）

**现象**

交付参考配置时我写了一句「要把可见光提到 50/60 fps，先削掉采集侧 `sws_scale` 的 8 ms」，用户反问
「是不是得改 FFmpeg 的转码」。这句话本身就含糊：`vi0 = 8.1 ms` 里既有**分辨率放大**又有**色彩格式转换**，
两者归因不同、改法也不同，而"FFmpeg 转码"又是第三件事（解码+编码）。另外三路同跑时 ch0 的 `vi0` 会抬到
13~23 ms，更容易把"抖动"误当成"转换太慢"。

**根因原理（到函数级 + 一行硬件能力）**

1. 采集链是这条：`module_vi.cpp:47` 对只写 `dev:/dev/video0` 的 src 补成 `dev:/dev/video0:640:480:NV12:30`
   → `v4l2_capture.cpp:84-86` 用 **640×480 + 硬写 `V4L2_PIX_FMT_YUYV`** 做 `VIDIOC_S_FMT`
   → `:149-152` `sws_getContext(640x480 YUYV422 → 1920x1080 NV12, SWS_BILINEAR)`
   → `:218` 每帧 `sws_scale`。所以"1080p"是**软件放大**出来的，不是相机出的。
2. 两个成本必须分开量：把 `vi`/`push` 都设 640×480（同尺寸、只转格式）→ `vi0 = 2.45 ms`；保持输出 1920×1080
   → `vi0 = 8.1~9.5 ms`。差值 ≈5.7 ms 就是**双线性放大**的代价（1080p 输出要写 3.1 MB：Y 2.07 MB + UV 1.04 MB），
   2.45 ms 是 YUYV→NV12 的色彩转换。
3. 相机能力是硬约束（`v4l2-ctl --list-formats-ext -d /dev/video0`）：**只有 MJPG 能 1080p@30**，
   YUYV / NV12 的 1080p 只有 5 fps，**没有任何 60 fps 模式**。要"真 1080p30 免放大"就只能走 MJPG + 硬解。
4. 采集格式其实没得选：`:86` 硬写 YUYV，`src` 第 3 段（NV12 / YUV420P）只写到 `frame->fmt`（`:228`）当标签，
   **不参与协商** —— 这也是个潜在坑：写 `YUV420P` 会得到"标着 YUV420P、实际 NV12"的帧。
5. "FFmpeg 转码"在哪一层：采集路**不解码**；文件 / RTSP 路才有 `avcodec_send_packet/receive_frame`
   （`ffmpeg_capture.cpp:111-112`，1080p H.265 软解 ≈6~8 ms）；编码侧已经在 MPP 硬件上
   （`rtsp0 = 7.1 ms`，里面只剩编码前整帧 memcpy 的 1~2 ms 可捞）。

**解决措施**

1. **先证伪再动手**：两个探针只改 `vi`/`push` 的宽高（配置放 `/tmp`，代码零改动），20 s 单链路各跑一次，
   拿到 2.45 ms / 8.1~9.5 ms 的对照 —— 结论直接落到"放大 5.7 ms + 转换 2.45 ms"，不需要靠猜。
2. **提速抓手排序**：① 用 **RGA** 做 640×480 YUYV→1920×1080 NV12（硬件，≈1.5~2 ms，省 ≈6 ms；
   RGA 的 im2d 支持 YUYV422 输入与缩放）；② 直接**降输出分辨率**（VGA 整链 4.7 ms，实测仍 29.8 fps）；
   ③ 换 USB3 / MIPI 相机拿原生 1080p30（MIPI 可到 60 fps）；④ 真要用 MJPG 1080p30 则需补 MPP 硬解封装
   （工程目前只有 `rk_mpp_encoder`，没有硬解）。
3. **交付口径改正**：`config/node.3ch.json` 注释与 `config/README.md` §6 原来写"ch0 = 摄像头 1920×1080@30"
   是错的（那是输出尺寸，不是相机能力），已改成"640×480@30 YUYV 采集 → 软件放大到 1920×1080"，
   并附相机能力表 + 三条提速路径（TESTLOG §5.78）。

**面试怎么讲**

一句话——「**帧率问题的第一步是把一段耗时拆成可归因的几块，而不是先挑一个熟悉的技术去改**」。
我先把 `vi` 的 8 ms 用"同尺寸输出"和"放大输出"两个零代码探针对照，拆成 5.7 ms 缩放 + 2.45 ms 颜色转换；
再用 `v4l2-ctl` 打出相机能力表，发现这块 USB 相机 **YUYV 1080p 只有 5 fps、根本没有 60 fps 模式** ——
所以"改 FFmpeg 转码参数"是打错靶子：采集路连解码都没有，编码早就在 MPP 硬件上。真正能动的只有采集侧：
换成 RGA 做缩放+转换（省 6 ms）、或承认相机上限换硬件。**顺带一个教训：配置里写了 5 段 `dev:W:H:格式:FPS`，
不代表采集真的按它协商** —— 得看 `VIDIOC_S_FMT` 附近代码，这里就是硬写 YUYV，第三段只当标签用。

### 4.58 「RGA 海思和 RK 各不相同」——怎么把散在两个节点里的硬件调用收敛成一个平台模块（2026-12-07）

**现象**

用户提了一个架构问题，不是 bug：「RGA 涉及硬件版本，比如海思、RK 是不一样的，需要整理成一个通用模块，
而不是哪里需要就在哪里用，放到 platform 适配层」。当时的事实是：

* `module_osd/osd_rga.{h,cpp}`（PiP 两段式：`imcrop` → 中转缓冲 → `improcess`）；
* `module_ai/ai_preprocess.{h,cpp}`（NV12 dma-buf → RGB888 dma-buf 的缩放 + 色转）。

两份都是 pimpl，都把 `rockchip/im2d.h` 关在自己的 `.cpp` 里 —— 手法对，但**内容是重复的**：
`imcheckHeader()` 头库版本自检、`IM_STATUS` → 字符串的 switch、参数闸门（偶数/越界/步长）、
`wrapbuffer_fd` 的 `wstride` 是像素不是字节这条坑的注释，各写一份。换一家芯片（海思 TDE、
旧 RGA2）要改两个节点；节点里还都写着 `#ifdef EVS_ENABLE_RGA`，等于**节点绑死了后端**。

**根因原理**

1. **抽象边界选错了一层**：把"硬件 2D 能力"当成节点的**实现细节**，而不是平台的**契约**。
   于是每加一个使用者就复制一份封装 —— 封装的成本（自检、错误映射、参数校验）随之复制。
2. **接口形状取决于调用方的最小公倍数**，而不是某一家的 API。两个调用方的真实需求只有两条：
   「把 A 的某个矩形（可缩放/转格式）落到 B 的某个矩形」和「把 A 的某个矩形 1:1 裁到 B 的原点」。
   用这两条正好覆盖：PiP 第一段（`crop_to_origin`）、PiP 第二段与 AI letterbox（`blit`，一个带目标偏移、
   一个带缩放 + 色转）。**原语越少，每个平台越容易实现**（这是抽象层的成本模型）。
3. **"平台差异"要在编译期二选一，而不是在运行期到处 `#ifdef`**：`CMakeLists` 按
   `TARGET_PLATFORM` + 开关选一份 TU（`rockchip_rga.cpp` / `null_rga.cpp`），
   两份各自提供工厂 `plat::CreateRga()` —— 节点代码里一个宏都不用写；
   没有硬件时 `ready()==false`，节点走它本来就有的 CPU 回退路径，行为与"构建里没启用 RGA"完全一致。
4. **依赖边界是链接期事实**：新子库 `rga_api` 由 `pipeline_api` **PRIVATE** 链接，
   **不挂进 `platform_api`**（INTERFACE 库）—— 否则 `evs_comm` / `evs_upgrade` 也会
   `DT_NEEDED librga.so`（B20/B30 两次教训的同一条纪律）。

**解决措施**

1. 新增 `src/platform/include/rga_interface.h`：`plat::RgaInterface`（`ready`/`backend`/`last_error` +
   `blit` + `crop_to_origin`），入参用自有的 `RgaImage{fd,w,h,stride,fmt}` / `RgaRect`，
   **`stride` 语义钉死为像素**（3 字节格式的字节→像素换算只保留在调用方一处）。
2. 新增 `src/platform/rga/`：`rockchip_rga.cpp`（唯一 `#include "rockchip/im2d.h"` 的 TU，
   `imcrop` / `improcess` + 参数闸门 + 状态码翻译）、`null_rga.cpp`（空后端）、
   `CMakeLists.txt`（二选一编译）。删掉两个节点里的私有封装，节点只留
   `std::unique_ptr<plat::RgaInterface>` + 一次 `CreateRga()`。
3. 新增 `scripts/tests/run_t12_rga.sh`：**静态**查 SONAME 与 `DT_NEEDED` 边界，
   **动态**做像素级四例（`crop_to_origin` 8192/8192 一致、`blit` 框内=源且框外未写、
   `blit` NV12→RGB888 灰值对得上、越界被拒且有可读错误串）。`make test` 自动纳入。
4. **顺带修一个链接期坑（B47）**：子库 target 一开始叫 `rga`，产物 `out/lib/librga.so`
   与厂商 `librga.so` 同 soname → `DT_NEEDED librga.so` 被解析到自己身上，
   链接可执行文件时报一堆 `undefined reference to imcrop/improcess`。改 `rga_api`
   **并删掉残留旧产物**才通；SONAME 已进 T12 断言。

**面试怎么讲**

一句话 ——「**平台差异不是靠 `#ifdef` 打败的，是靠"接口放平台层、实现按平台二选一编译"**」。
我会先问：这两个调用方到底需要什么能力？答案是两个原语（任意矩形→任意矩形、1:1 裁到原点），
于是接口只留这两个方法，入参是自己的 POD（`RgaImage`/`RgaRect`），厂商头一个字节都不出现在头文件里。
然后实现按平台分文件：RK 是 `rockchip_rga.cpp`（`imcrop`/`improcess`），海思将来加 `hisi_rga.cpp`，
再加一个 `null_rga.cpp` 兜底（`ready()==false`，节点走原本的 CPU 回退）——**节点代码零改动**。
依赖上还有个容易翻车的点：新库只能 `PRIVATE` 链给真正用的那个库，
不能让 INTERFACE 库（`platform_api`）带出去，否则不画图的 comm/upgrade 进程也会加载硬件库；
这条我写成了测试断言（`readelf -d`），因为它只在链接期暴露。
顺带踩到一个经典坑：自研库不能和厂商库同名 —— soname 撞了之后链接器会在"我的库"里找厂商符号，
报错看起来像自己缺符号，其实是被自己的产物挡住了。**这类问题只信 `objdump -p` / `readelf -d` 的输出。**」

### 4.59 「接口声明了、库也编了，为什么这条路径一次都没跑过？」——死代码里藏着三个必崩点（2026-12-07）

**现象**

做「外层只调用」收口时按用户的问题盘点 platform 层：`decoder_interface.h` 里声明了工厂
`std::unique_ptr<DecoderInterface> create_decoder();`，但 `grep -rn create_decoder src/` **只命中这个头**；
同时 `rk_mpp_decoder.cpp`（145 行）每天都编进 `libdecoder.so`，却**一个调用方都没有** —— 全仓找不到
`new MppDecoder`。也就是：**声明缺实现（谁调谁链接失败）+ 实现零调用（永远不会链接失败）**，
两件事正好互相掩护，让这条解码路径从写下那天起一次都没执行过。

再顺着读代码，发现三处"一调就崩"：

```cpp
MppCtx* m_mpp_ctx{nullptr};                 // ① MppCtx 本身就是 void* 句柄
mpp_create(m_mpp_ctx, &m_mpp_api);          //    传 void**，应为 &m_mpp_ctx
m_mpp_api->control(m_mpp_ctx, …);           //    拿到的是「指针变量的地址」
// （全文没有 mpp_init —— control / put_packet 在 init 之前一律无效）
FrameBuffer fb{}; memcpy(fb.data, …);        // ② data[3] 全是 nullptr → 踩栈
// ③ do{…}while(ret==MPP_OK) 里 timeout 分支 continue → 没有帧时每 1ms 空转且永不退出
```

**根因原理**

1. **"能编"与"能跑"是两件事，而构建系统只保证前者**。`libdecoder.so` 每天产出、`make` 零 warning、
   连 `T8` 的依赖断言都是绿的 —— 这些事实全是真的，但它们**没有一个证明这条路径被跑过**。
   这和"断言过时导致 8 个脚本一年没跑"（§4.55）是同一类认知错误：把绿的构建/测试当成正确性证明。
2. **`MppCtx` 是句柄本身（`typedef void*`），不是句柄的指针**。多声明一层 `*` 后，
   `void**` → `void*` 是**合法隐式转换**，编译器不会报错；`control()` 于是拿到栈上那个指针变量的地址，
   MPP 内部当对象解引用 —— 只有真跑才炸。**类型系统在这里帮不了你，C 风格句柄 API 都这样。**
3. **`mpp_create` ≠ 可用**：`mpp_init(ctx, MPP_CTX_DEC, coding)` 才把 ctx 绑成"解码器 + 某编码协议"。
   缺这一步，后面每个 `control()` 都返回失败，写代码的人却只会看到"解码不出帧"。
4. **`FrameBuffer::data` 是 `uint8_t*[3]`（指针数组），不是缓冲区**。`fb{}` 之后三个元素是 `nullptr`，
   `memcpy(fb.data, …)` 的写入目标是数组对象自身（栈上 24 字节）→ 必踩栈；而且 MPP 输出的
   `hor_stride × ver_stride` 与本帧宽高不等，必须**逐行按 stride 拷**（NV12 的 UV 起点 = `hor_stride × ver_stride`）。
5. **`continue` 会跳过 `while` 的条件求值**：`do{… if (timeout) { usleep; continue; } …} while (ret==MPP_OK)`
   在"没帧"时形成无限空转 —— 有帧时完全正常，只在异常路径上把线程钉死。

**解决措施**

1. 类型与生命周期：`MppCtx* m_mpp_ctx` → `MppCtx m_mpp_ctx`，`mpp_create(&m_mpp_ctx, &m_mpp_api)`；
   补 `mpp_init(...)`（**自由函数**，不是 `MppApi` 成员）；失败走 `close()` 回收。
2. 输出改成 `EmitDecoded()`：`FrameBuffer::Allocate(w,h,NV12)` → 按源 `hor_stride` / 目标 `stride`
   逐行拷 Y 与 UV → 回调期间有效、返回后 RAII 自动 `Release`。
3. 取帧改成 `DrainFrames(wait_ms)`：`steady_clock` 截止时间 + 有限重试；`frame==nullptr` 立即返回；
   `info_change` 分支补 `MPP_DEC_SET_OUTPUT_FORMAT` + `MPP_DEC_SET_INFO_CHANGE_READY`。
4. 补 `create_decoder()` 实现（rk3588 = `MppDecoder`，非 rk3588 = `null_decoder.cpp` 空后端），
   声明与实现闭环，调用方不再 `new` 具体类。
5. **把"能编 ≠ 能跑"变成机制**：新增 T13 `scripts/tests/{t13_adapters.cpp,run_t13_adapters.sh}` +
   `test_adapters` target —— 静态断言 `libdecoder.so` **必须导出** `create_decoder`（防"声明了没实现"再次出现），
   动态跑「编码 3 帧 → 收 Annex-B → 喂解码器 → 必须吐帧、尺寸对、Y 抽样非一色」。
   同时把「pipeline 不许 include RK 实现头」也写成断言（同脚本断言 1）。

**面试怎么讲**

一句话 ——「**没被调用过的代码不是"没问题的代码"，是"问题还没暴露的代码"**」。
我会把这个过程讲成三步：先**发现矛盾**（工厂只有声明没有实现、实现编进 `.so` 却零调用方），
再**判断风险**（不是补个工厂就完事，而是"这条路径从没跑过"，必须先让它真跑一次），
最后**留下机制**（回环写成可执行验收 + 一条符号表断言，谁删掉工厂或让实现掉出编译，测试立刻红）。
技术上可以顺带讲三个可复用的坑：C 风格句柄 API 里 `void*` 和 `void**` 只差一个 `*` 却语义天差地别，
而编译器不拦；`create` 之后往往还要 `init` 才能用；结构体里的"指针数组"字段被 `{}` 初始化后往里
`memcpy` 是踩栈 —— 这三点都是"必须真跑才暴露"的类型，所以**能不能真跑，本身就是一种工程质量**。


### 4.60 「EIO 不一定是参数错」：三平面 YUV420P 被派到 RGA2E，而它映射不了 dma-buf；顺带把一个"待优化项"量没了（2026-12-07）

**现象**

性能待办里挂着一条：「mp4 采集（三路 FFmpeg 软解）的 `yuv420p→NV12` 交给 RGA，省掉 `sws_scale`，
目前 ≈2~2.5 ms/帧」。写 T12 探针（真 dma-buf、真像素）验证替代方案，直接拿到：

```text
[probe] YUV420P → NV12 1920x1080 1:1 返回=0
[probe]   err=improcess: IM_STATUS_FAILED(EIO/驱动失败)
```

按以往经验先怀疑自己（stride 传字节还是像素、宽高要不要偶数、缓冲类型、只看一侧），于是把
**源/目标 × 三种缓冲**（MPP DRM / dma-heap `system` / `system-uncached`）全排列试了一遍 —— **全 EIO**，
只有 NV12→NV12 对照成功。

**根因原理**

1. **RK3588 是异构 2D 引擎，驱动按能力派活**：4 个 RGA3 + 1 个 RGA2E（core 4）。三平面
   （`RK_FORMAT_YCbCr_420_P`）**只有 RGA2E 收**，所以任务一定落到 core 4。
2. 真正的失败点看 dmesg 才清楚：

   ```text
   rga: rga_mm_map_dma_buffer core[4] map dma buffer error!
   rga: Failed to map attachment, ret[-5]      # -EIO，发生在 dma_buf map_sg_table
   ```

   **RGA3 支持 dma-buf 导入，RGA2E 在本板内核驱动上映射不了** —— 与"我们传了什么"无关（三种缓冲
   一样失败就是证据）。所以 `RgaFormat::YUV420P` 在本板是**装饰性枚举值**：合法、但跑不了。
   这同时解释了早先 `imfill / imblend→NV12 / imcvtcolor NV12↔RGBA` 的全 EIO（同一根因：也只能走 core 4）。
3. **性能数字必须同链路**：同一个 `sws_scale`，源在 `malloc` 上 **0.53 ms/帧**，源在 dma-buf 上
   **2.92 ms/帧**（1919×1080 I420→NV12，50 次均值）。因为 DRM 映射**读**只有 ≈1.3 GB/s（不可 cache），
   而**写**有 ≈11 GB/s（write-combining）。mp4 路的源是解码器自己的 `malloc` 缓冲 → 本来就在 0.53 ms
   那一行；`STATUS` 里那句 2~2.5 ms 是 **V4L2（相机缓冲）那一路**的数字被搬过来的。
   ⇒ 这条"待优化项"即使硬件支持也只值 0.05 核（3 路 × 30 fps × 0.53 ms），**从根上不值得做**。

**解决措施**

1. **决策：不做，生产代码零改动**（`FfmpegCapture` 仍 `sws_scale`）。要真省这一步只能换 MPP 硬解
   （出口即 NV12，色转"连存在都不存在"），另立任务。
2. **把结论做成翻红告警**：T12 第 ⑦ 段改成**期望失败**的断言 —— 本板被拒 → PASS；哪天驱动修好 →
   FAIL 并写明"请把色转接进 `FfmpegCapture`，本段改成像素 + 耗时断言"。文档会过期，测试不会。
3. **写在离代码最近的地方**：`rga/README.md` §4/§5-6、`rockchip_rga.cpp` 顶部实测表、
   `rga_interface.h` 的枚举注释、`ffmpeg_source/README.md` §3、`STATUS.md` §5.2。枚举值是合法值，
   不注明就一定有人再试一遍。

**面试怎么讲**

一句话 ——「**EIO 不一定是参数错，先问'这活派给了哪个 core'**」。
完整版：怀疑自己 → 把缓冲类型和源/目标位置全排列试一遍（全失败 = 排除参数）→ 看 dmesg 拿到
`core[4]` → 结合"三平面只有 RGA2E 收"推出真正原因（RGA2E 在本板不能导入 dma-buf）。
后半段更值钱：**改之前先量**。同一份 `sws_scale` 在两种源内存上差 5.5 倍，说明"待优化项"的毫秒数
必须来自**同一条链路**；量完发现要改的那条本来只要 0.53 ms，于是任务从"该做"变成"不该做"。
最后把结论写成一条会翻红的断言 —— 让"环境变了"这件事自己冒出来，而不是靠人记得回来改文档。

### 4.61 「`BUFFER_FULL` 是背压、`MPP_OK` 不等于有帧」：逐包喂硬解为什么一帧都出不来（2026-12-07）

**现象**

新写「mp4 只 demux → 编码包 → MPP 硬解」的回环探针（T14）。同一个解码器在 T13 的
「编码 3 帧 → 整块喂进去 → 吐 640×480」里是绿的，但换成 demux 循环**逐包**喂，就变成：

```text
mpp_err: decode_put_packet ret:-1012      ← 刷屏
decode() 每次都返回 true                  ← 上层以为送进去了
解码回调 0 次                              ← 帧数恒 0
```

最容易被带偏的地方：看起来像「mp4 的包格式不对（Annex-B？SPS/PPS 丢了？）」，因为日志里全是
`-1012`。

**根因原理**

两个独立 bug，都藏在「厂商 API 的返回值语义」里：

1. **`MPP_ERR_BUFFER_FULL(-1012)` 是背压，不是错误。** `mpp_init(ctx, MPP_CTX_DEC, …)` 建解码器
   时输入 port 是**有界**的：`mInputTaskCount = 4` 个 task，且 `mInputTimeout = MPP_POLL_NON_BLOCK`
   （`mpp.c` 的 `mpp_init`）。`mpp_put_packet` 抢不到 task 就立刻 `ret = MPP_ERR_BUFFER_FULL` 返回，
   **一毫秒都不等**。原实现 `if (ret != MPP_OK) return false;` 把它当致命错 ⇒ 逐包喂时只有前 4~5 包
   进得去，IDR 之后的 P 帧全被丢（上层拿到 false 也别无选择，包已经不在自己手里了）。
   官方 `mpi_dec_test` 的写法就是 `while (ret == MPP_ERR_BUFFER_FULL) { retry }` —— 「满了就等一等再塞」。
2. **没有帧时 `decode_get_frame` 返回的是 `MPP_OK` + `*frame = NULL`，不是 `MPP_ERR_TIMEOUT`。**
   同一个 `mpp_init` 把 `mOutputTimeout` 也设成 `MPP_POLL_NON_BLOCK`；输出 list 为空的分支就是
   `*frame = NULL; return MPP_OK;`。原 `DrainFrames` 里 `if (!frame) return;` 一看到空的就走
   ⇒ **`wait_ms` 参数从来没生效**。而 `decode()` = 「put 一次 → `DrainFrames(50)`」，MPP 解码是
   异步的，put 成功那一刻帧还在解码线程里 → 逐包喂没有「下一轮」可用，帧数恒 0。

**为什么 T13 是绿的**：三个包 < 4 个 task（永远不 `BUFFER_FULL`），而且送完之后调用方还在继续喂，
总有一次 get 撞上帧已就绪。两个 bug 都需要「**持续**逐包喂」才暴露 —— 这就是「小规模验收通过、
真链路一上就废」的典型。

**解决措施**

1. `SendPacket()` 对 `BUFFER_FULL` **有界重试**（`kPutRetryMs = 200`：4 个 task / 30 fps ≈ 1 帧周期，
   留足余量）：每轮**重新** `mpp_packet_init`（上一轮的包已被消费）、顺手 `DrainFrames(0)` 让输出侧
   不堆积 + `usleep(1000)`；超过 deadline 才 `return false` 并**打印丢了几个字节**——
   「有界」是关键：真卡死不能把调用方永久挂住。
2. `DrainFrames(wait_ms)` 两段式：**第一帧**等到 deadline（这才是 `wait_ms` 的语义），**取到过帧之后**
   就不再等（否则每个空包都白等一个 `wait_ms`，实时链路会被拖慢）；「没帧」的两种表征
   （`MPP_ERR_TIMEOUT` / `MPP_OK + !frame`）都要判；`mpp_frame_deinit(&frame)` 后显式清空指针。
3. 包体生命周期先想清楚再写：`mpp_packet_init` 建的是「无 buffer 的包」，`mpp_put_packet` 走
   `mpp_packet_copy_init` 把数据拷进内部 pool ⇒ put 完立刻 `mpp_packet_deinit`、
   调用方的 `std::vector` 下一行析构都安全（不用为「重试」再拷一份包体）。
4. 把两种规模都写进验收：T13 证明「能解」，T14（12 条）证明「**持续逐包**能解、且旧软解路径不回归」。
5. `open()` 日志按参数打 `H264`/`HEVC`（原来写死 `HEVC`，H.264 的用例里日志直接把人带偏）。

**面试怎么讲**

一句话 ——「**用厂商 API 先分类返回值**：哪些是'正常反馈'（背压/暂时没有），哪些才是错误。
把背压当错误，会表现为'功能全 false 但没崩'；把'暂时没有'当成功，会表现为'送进去了一直不出帧'」。

完整版：现象是 `decode()` 全 true、回调 0 次；先横向比（同一解码器在 T13 是绿的 ⇒ 不是格式问题），
再往源码里看 `mpp_init` 的两个 `MPP_POLL_NON_BLOCK` 和 `mInputTaskCount = 4`，两个坑就同时浮出来：
写侧要有界重试（照官方 `mpi_dec_test`），读侧要在第一次等 deadline 之后转非阻塞排空。
这里有两个可迁移的判断：**① 一切重试必须有界，并在放弃时留下可观测的东西（丢了多少字节）；
② 等待时间要顺手用来推进流水线（重试期间取帧），而不是纯 sleep。**
最后一句话收尾：验收不能只测「能跑通」，要测「**按真实速率持续跑通**」—— 只留小规模用例，
这类 bug 会一直绿着。

---

### 4.62 「底部横条纹」先别改画图那一层：把现象翻译成可判定的量，再顺手修掉时间戳单位与行对齐（2026-12-08）

**现象**

用户报 P0：**0 通道镜头移动 → 底部横条纹闪烁**。链路是
`/dev/video0`（640×480 YUYV@30）→ RGA 色转+放大到 1080p → OSD → H.265 → RTSP。
只在**画面动**的时候明显，静止时基本看不出。

**根因原理**

"底部 + 运动才显"能对上至少六种机制（源帧丢包 / RGA 少写底部行 / RGA 残留上一帧 /
编码器越界读 / 池块别名竞争 / 播放端丢帧）。逐级量完之后，采集、RGA、编码都被**证伪**，
缺陷其实在推流侧，是三个同源问题：

1. **单位错**：`smooth_pts_us = frame_index_ * frame_interval_us_` 是**微秒**，
   而 ZLMediaKit 的 `mk_media_input_h264/h265(media, data, len, dts, pts)` 收**毫秒**。
   录下来的流实测相邻帧只差 **90 tick**（90 kHz 时基 = 1 ms），应为 2970 tick（33 ms），
   还有重复 dts（ffmpeg：*non monotonically increasing dts*）。播放端只能按到达时刻渲染 +
   丢弃重复项 → **运动时**"上半幅新、下半幅旧"，静止时新旧一样看不出来。
2. **帧边界算错**：`sendFrame()` 每收到一个 MPP packet 就推一次、`frame_index_` 也 +1，
   而同一个函数上方注释写的是"一帧可能由多个 packet 组成"。一帧多包时下半幅会变成
   独立的一"帧" —— 形态就是用户描述的"底部横条纹闪烁"。
3. **行对齐差 8 行**：`prep:ver_stride` 传画面高 1080（16 对齐应为 1088），
   `mpp_buffer_get` 也只按 1080 分配 → 最后一行 CTU 越界读 8 行 Y + 4 行 UV（23040 字节）。
   本机没污染可见画面（界外行被 conformance window 裁掉），但把边界内容交给运气。

**解决措施**

- 推流改**按帧**：`sendFrame()` 只累积进 `pending_encoded_`，`enc_->encode()` 返回后由
  新增的 `push_frame_to_rtsp()` 推**整帧**一次；`pts_ms = frame_index_ * 1000 / fps`
  （整数精确、严格单调、按帧自增），仍然不信系统时钟（防时钟跳变回退）。
- 编码器把对齐**收成一处**：`m_hor_stride=align(w,128)` / `m_ver_stride=align(h,16)`，
  cfg 与 `mpp_frame_set_*_stride` 用同一对值；缓冲按对齐尺寸分配、**逐行逐平面**拷、
  padding 填标准黑（Y=16/UV=128）。
- 顺手做了一次**"该不动的地方"实验**：3 线程抢 MPP 缓冲 + 主线程编码 30 帧零异常，
  证明 `mpp_buffer_put` 早于 `encode_put_frame` 是安全的（帧持引用）→ 不改。

**面试怎么讲**

一句话 ——「**"画面底部有问题"先别改画图那一层**：把'底部 + 运动才显'翻译成可判定的量
（行有没有被写、是否随时间更新、与参考实现差多少），一级一级证伪，剩下的那一级才是根因」。

展开：先给目标帧预填哨兵证明"RGA 写满 1080 行"，再用 60 帧逐行帧间差证明"底部一直在更新"
（排除残留上一帧），再用同源 `sws_scale` 的梳状度/行均值剖面/自相关对齐（排除隔行横带），
再用"底部 16 行标记"+"40 帧真实运动内容"证明编码器保真 —— 每一步都在**证伪**一个假设，
而不是看画面猜。最后用 `ffprobe` 看 `pts` 步长把推流侧的问题**量化**出来：90 tick vs 2970 tick、
外加重复 dts，于是"ZLM 要毫秒、我们喂微秒"一眼定住；顺着代码又发现帧边界按 packet 算
（正好对应"底部"这个形态）和 `ver_stride` 未 16 对齐的越界读。
**能讲出"我排除了什么、凭什么排除"，比讲出"我改了哪三行"更值钱。**




---

---

### 4.63 「延迟好几秒」先别怀疑时钟漂移：量它会不会随时间变长——不变的那个叫「起播落后」，由 IDR 间隔决定（2026-12-08）

**现象**

时间戳单位修完（§4.62）之后用户说「延迟非常高，几乎好几秒钟」。注意顺序：**改对之后才明显**，
所以要先分清「本来就有的落后」和「这次引入的退化」。

**根因原理（到函数级）**

`src/platform/encoder/rk_mpp_encoder.cpp::open()` 里 `rc:gop` 写死 `fps * 5`（150 帧 = 5 s），
而 `config/push.json` 的 `"gop": 30` 只被 `PushNode::start()` 读进 `m_gop`、**从未往下传**
（`module_push.h` 注释写着"预留未生效"）。链路断了但没有任何症状：配置有值、日志不报错、码流也正常，
只是 I 帧每 5 s 才来一个。

直播流（RTSP/RTP）的播放端**只能从 IDR 起解码**（P 帧要参考前面的帧），所以 ZLM 给新客户端补的是
「上一个 IDR 之后的缓存」→ 客户端**连上就落后 `[0, gop)` 秒**；而媒体时间轴之后与真实时间
1:1 前进（实测 1.01×），这个落后量**永远追不回来**：直播延迟 = 起播落后，恒定不变。
**结构上界**：gop=150 → ≤ 5 s；gop=30 → ≤ 1 s（是上界不是实测值，绝对偏移需画面里有时间基准才能量）。

为什么改对时间戳才暴露：修前每帧时间戳只前进 1 ms（微秒当毫秒），媒体时钟比真实时间慢 33 倍，
播放端为了追真实时间只能丢弃/跳帧 —— **跑飞的时间轴把起播落后掩盖了**。

**解决措施**

1. 量法固定：`ffmpeg -t N -c copy -f null -` + **墙钟**，`落后量 = N − 墙钟耗时`；
   4 分钟长跑 5 个采样点：-0.14/0.64/0.40/0.77/0.55 s，**不随时间增长**、斜率 1.01× ⇒ 没有漂移。
   但要知道这个量算的是**斜率不是偏移**（`-t N` 从"客户端收到的第一帧"起算，而第一帧是流里第几秒它不知道）。
2. `EncoderInterface::open()` 增第 6 参 `gop`（帧，`<=0` → `fps` 兜底），`MppEncoder` 用它设 `rc:gop`，
   `PushNode` 把配置的 `gop` 真传下去并打进启动日志（`gop=30(1000ms)`），`ffmpeg_encoder` / `null_encoder` /
   T13 同步；
3. 现场核对两条：`ffprobe -show_packets` 数 I 帧间隔直方图（A/B 实测 **150 → 30**）；
   抓流看**首包是否 IDR** + 关键帧 `pts` 间隔（实测首包即 IDR、间隔精确 **1.000 s**）。
4. 作废自己四类测量：`code:-99`（8550 被残留进程占）时拉到的是**别人进程的流**（34.4 fps 对不上配置的 30）；
   `-progress pipe:1` 管道采样有缓冲偏差；A/B 两条腿结果一样（0.79 vs 0.66 s）说明 `-t 5` 量不出 GOP 效果；
   `-copyts` 也没用（ffmpeg 仍把首包 pts 重定基到 0.023）⇒ 绝对偏移改用"**秒表进画面**"交用户侧量。

**面试怎么讲**

一句话 ——「**延迟高先问一句：它会不会随时间变长？会 → 漂移；不会 → 起播落后，而直播的起播落后上限
就是 I 帧间隔，因为播放端只能从 IDR 开始解码。**」

展开：我用 `-t N -c copy` 量墙钟做了 4 分钟长跑，落后量在 0.4~0.8 s 抖动而不线性增长，媒体时钟斜率 1.01×，
漂移被证伪；于是找"什么决定起点"→ 只有 IDR 间隔 → `grep rc:gop` 看到写死的 `fps*5` 和一个**没接线的配置项**
（"配置有值、日志不报错、码流也正常"——这类 bug 最容易骗过自己）。
接着做 A/B：把 gop 改回 150 再跑，两条腿的落后量**几乎一样**（0.79 vs 0.66 s）→ 说明我这个量法量的是
**时钟斜率、不是起播偏移**；`-copyts` 也救不回来（ffmpeg 仍把首包 pts 重定基到 0.023）。
于是把结论**降级成"能量什么就说什么"**：能证明"不漂移 + I 帧间隔已从 5 s 变 1 s + 客户端首包即 IDR"，
不能证明"这台播放器现在晚 0.5 s"；绝对延迟改用"**手机秒表放进画面，截图对比**"交给用户侧量
（那一层还包含播放器 jitter buffer，本来也不该由服务端背）。
最值得讲的是"**我先作废了自己的四类测量**"：残留进程占着端口时我拉的是别人的流（`code:-99` 就在日志里），
`-progress` 采样有缓冲偏差，`-t N` 量不出偏移，`-copyts` 被 ffmpeg 重定基 ——
**测量工具必须先自证"测的是我这条流、而且是我以为的那个量"**，否则一个假数字会把人带去查时钟、
查编码器，而真凶只是断了一根配置线。原理 → `BUG_CASES §2.52`；证据 → TESTLOG §5.85。

### 4.64 「只在运动时出现的横条纹」：先证伪"解码没对齐"，再用 I 帧和 `YMIN` 把锅钉到编码器输入缓冲的 cache 一致性上（2026-12-08）

**现象**

延迟（§4.63）修好之后用户说：「延迟好了很多，但这个条纹还存在，**只要镜头移动、场景变的地方就会有横条纹**」，
并猜「会不会是硬解没对齐」。

**根因原理（到函数级）**

`src/platform/encoder/rk_mpp_encoder.cpp::encode()` 取输入缓冲时把 group 传了 `NULL`：

```cpp
ret = mpp_buffer_get(NULL, &buf, y_bytes + uv_bytes);   // ← MPP 按"内核默认优先级"自建组
...逐行 memcpy 整帧（1080 行 Y + 540 行 UV，约 3 MB）...
mpp_frame_set_buffer(frame, buf);
m_mpp_api->encode_put_frame(m_mpp_ctx, frame);           // 交给 VPU 硬件编码器
```

`mpp_buffer.h` 写明 kernel ≥ 5.10 的默认优先级是 `DMA_HEAP > DRM > ION`，而 dma-heap 的 `system` 堆
在 RK3588 上**可能是 cached 映射**；我们**从未调用过** `mpp_buffer_sync_end()`。于是：

1. CPU `memcpy` 把 3 MB 写进缓冲 → 数据在 **D-cache** 里标脏，还没写回物理内存；
2. VPU 用 **DMA 直接读物理内存** → 读不到新数据，读到**上一帧的旧行**；
3. 码流里就是「旧行 + 新行」拼起来的画面 → 解码出来是**散落的横条**。

**为什么只在运动时看得见**：静止画面里「上一帧那行」和「这一帧那行」内容相同，读错**等于没读错**。
这类 bug 最阴的地方是：它在静态场景下**正确地**呈现了一个**错误**的状态。

对照：池块（`src/common/frame_mem.cpp:32`）显式用 `MPP_BUFFER_TYPE_DRM`，该映射**非 cacheable**，
文件里就写着「CPU 写完 VPU 直接可见」—— 这条为 DRM 成立的前提，在换成一个 MPP 默认组时被悄悄打破了。
同一台 SoC 上「谁分配、谁 sync」的规则**换了分配者就失效**（同类：BUG_CASES §2.39 的 `rknn_create_mem`）。

**解决措施**

1. `open()` 里显式建**编码器自持的 DRM 缓冲组**（`mpp_buffer_group_get_internal(&m_frm_grp, MPP_BUFFER_TYPE_DRM)`
   + `limit_config(0,0)`），与池块同类型；建组失败不致命（`nullptr` 时语义等同旧代码）。
2. `encode()` 从该组取块；拷完后、交 VPU 前 `mpp_buffer_sync_end(buf)`（DRM 上是空操作，退化成 cached 时必需）。
3. `close()` 与 `open()` 的两条失败分支都 `mpp_buffer_group_put()`（失败分支也要还）。

**怎么判定（本轮方法本身可复用）**

1. **先证伪用户的猜测**：① 文件源 1080p 走同一编码器 → `record` 落盘 → **软件解码**抽帧干净（编码/封装没问题）；
   ② 池块是 DRM 非 cacheable；③ RGA 是 `improcess(..., IM_SYNC)` 且 `QBUF` 在转换之后。
   并指出物理上不可能：pitch/stride 错是整幅斜切，与"画面动没动"无关。
2. **造可判定的工况**：静态场景拍 20 s（段 59~79 KB、P 帧 100~250 B）什么都看不出 → 请用户**平移镜头 15 s**，
   段大小涨到 **719~805 KB**（10 倍）确认拍到了运动。
3. **抽 I 帧**：gop 边界上的 I 帧帧内编码、不参考任何帧 —— 横条**同样存在** ⇒ 与运动补偿/参考帧/解码器 DPB 全无关。
4. **客观指标 A/B**：固定墙面裁剪区 `crop=700:400:1150:150` 逐帧 `YMIN`（暗条必然拉低最小值）：
   改前 `82 82 90 90 89 … 83 78`（抖 17 级）→ 改后 **恒 84**（另一段恒 83）。

**边界**：没单独归因"换 DRM 组"与"`sync_end`"各自贡献（两处一起上，均为 MPP 官方写法）；
快速平移 + 高细节内容（笔记本屏幕里的电影）仍有横向拖影，那是 FIXQP `qp=33` 的量化/运动补偿损失，
与 cache 陈旧不是一回事 —— 判据是**看平坦区**：cache 陈旧会在纯色墙面上凭空造暗条，量化损失只在纹理/边缘。
原理 → `BUG_CASES §2.53`；证据 → TESTLOG §5.86。

**面试怎么讲**

一句话 ——「**"只在运动时出现"本身就是最大线索：它说明新数据没到、旧数据还在。**」

展开：用户猜"硬解没对齐"，我先用三条证据否掉它（编码器输出软解干净 / 池块非 cacheable / RGA 是同步且
`QBUF` 在转换之后），再指出 pitch 错会整幅斜切、与运动无关。然后把现象变成可判定的量：晃镜头 15 s
（段大小 76 KB → 750 KB 证明动起来了），抽到 **I 帧也有条** ⇒ 帧内编码不参考任何帧，只能是编码器吃进去的像素；
最后用**固定墙面裁剪区的 `YMIN`** 做 A/B（抖 17 级 → 恒定），钉到 `mpp_buffer_get(NULL, …)` + 没做 cache 同步。
修法：自己建 DRM 组 + 送编码前 `sync_end`。**最值得讲的是取证顺序**：先证伪，再复现，再用客观指标定量，
而不是看到条纹就去改画图/解码那一层。

### 4.65 「镜头一动就拖影」：先用有真值的文件源把编码器摘干净，再绕开自己的代码抓相机（2026-12-08）

**现象**：横条纹修好后用户把优先级提到「首要解决残影」——镜头一动整幅糊，静止时能看。
方向直觉是编码器（`qp=33`）或码率不够。

**根因原理**（三条叠加，函数级位置）

1. **假 1080p**：`v4l2_capture.cpp::open()` 里 `fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV`
   **写死**（不支持 MJPEG）；而 `module_vi.cpp::ResolveSrc()` 对只写设备路径的 `dev:/dev/video0`
   会补成 `:640:480:NV12:30`。于是推流声明的 1920×1080 其实是 **640×480 经 RGA 放大**
   （`v4l2_capture.cpp::read_frame()` 的 blit：横向 3×、纵向 2.25×，4:3 → 16:9 连画幅都变）。
   源里没有的细节放大不出来 —— 这就是「糊/残影」。为什么不能要 `YUYV 1080p`：
   USB2 带宽 `1920*1080*2B*30 ≈ 124 MB/s` 带不动，该相机只给 **5 fps**；压缩的 `MJPG 1080p` 才能 30 fps。
2. **相机 16% 重复帧**：弱光下 UVC 拿不到标称帧率会**重复上一帧凑数**（实测 `YUYV 640x480@30`
   与 `MJPG 1080p` 的 `-c copy` 流都是每 ~7 帧一帧逐字节相同）。重复帧被原样编码 = 画面卡住一帧。
3. **libswscale 无 NEON**：`install/rk3588/lib/libswscale.so` 与 `3rdparty/rk3588/ffmpeg/lib` **md5 相同**、
   416 KB、0 个 neon 符号 ⇒ 1080p 同尺寸 `YUVJ420P→NV12` 实测 **14.3 ms/帧**（手写 2.35 ms）。
   这条只有在「真 1080p 采集」接上以后才会咬人，所以以前没人注意到。

**解决措施**

1. `v4l2_capture.cpp::parse_src_param()` 认 `MJPG`/`MJPEG` 令牌 → `open()` 请求 `V4L2_PIX_FMT_MJPEG`；
   新增 `EnsureMjpegDecoder()` / `DecodeMjpegFrame()` 用 libavcodec 软解（MPP 的 jpeg 解码器在本机
   起不来：`mpp_init(MPP_VIDEO_CodingMJPEG)` 返回 0 但 `decode_get_frame` 2000 次轮询无帧）。
2. `open()` 里 **S_FMT 回读校验**：驱动静默换格式/尺寸一律判死（旧 README §4 第 4 条的老薄弱点）。
3. `read_frame()` 里对压缩帧 **逐字节判重**（152 KB `memcmp` ≈ 15 µs），相同则 QBUF 后直接丢弃。
4. `ConvertYuv420ToNv12()` 手写快路径：Y 用 256 项 LUT 做 full→limited、UV 交织（2.35 ms），
   只有缩放/异格式才回 `sws_scale`。
5. `config/node.json` / `node.3ch.json` 的 ch0 改成 `dev:/dev/video0:1920:1080:MJPG:30`；
   T3 里把「ch0 vi.src == dev:/dev/video0」的旧断言换成「必须显式五段且含 `:MJPG:`」。

**结果**：`vi0` 8.1 ms、画面文字清晰/比例正确、重复帧被丢、出帧率 24.9 fps（= 相机真实唯一帧率）、
`make test` RC=0。证据 TESTLOG §5.87，原理档案 BUG_CASES §2.54。

**面试怎么讲**

一句话 ——「**「糊」有两种：编码器丢细节，或源里根本没有细节。先分清，再动手。**」

展开：用户指编码器，我先用**有真值的文件源**（`config/2.mp4` → 同一条编码链 → 录回逐帧比）
把编码器摘干净：PSNR Y 36.2 dB / SSIM 0.972，qp=33 只有正常量化损失。再排掉 pts 抖动
（33/34 ms 二值）和「帧被混」（P/IDR 两帧同款）。然后**绕开自己全部代码**直接 `ffmpeg -f v4l2` 抓相机 ——
一次抓到两个代码里看不见的事实：16% 帧逐字节重复、`YUYV 1080p` 只有 5 fps。
回头一看采集层把 `S_FMT` 写死 YUYV、配置只写了设备路径 ⇒ 「1080p」一直是 640×480 放大 3 倍。
修法：MJPG 采集 + 软解 + 丢重复帧 + 避开没有 NEON 的 sws（顺手用 `/tmp/probe` 把
「解码 7 ms / sws 14 ms / 手写 2.35 ms」量出来，才知道该优化哪里）。
**最值钱的一句**：`v4l2-ctl --list-formats-ext` + 裸 `ffmpeg` 抓一遍，胜过在流水线里猜十次；
「码流里写着 1920×1080」不等于「这 1080p 是真的」。

---
### 4.66 电子变倍：先问「RGA 有没有 zoom 函数」，再问「节点自持的输出帧怎么让下游看见」——两处都栽过（2026-12-08）

**现象**

用户要求给 `VpssNode` 加电子变倍。两个阶段各踩了一次：

1. 第一个念头是"给 RGA 加一个 `zoom()` 接口"。`rga_interface.h` 里明确写着
   「只有两个原语…每加一个原语，每个平台都要实现一遍（这才是抽象层的成本）」，
   而 `blit(src, srect, dst, drect)` 的语义本来就是 `srect → drect`：
   **两边尺寸不同就是缩放**。所以答案不是加接口，而是**换参数**。
2. 为了省内存，把输出帧从"每块一份"改成"节点自持 12 帧环"。改完日志一切正常
   （`电子变倍已就绪` / `变倍首帧 ROI=(480,270) 960x540 → 1920x1080`），
   但流里**根本没有变倍** —— `[PushNode] 块上没有 "vpss_out" 槽位，已回退编码 "nv12"`。

**根因原理（到函数级）**

- 第 1 条：`rga_impl`/`rockchip_rga.cpp` 的 `blit()` 最终是一条
  `improcess(src, dst, {}, &srect, &drect, {}, -1, NULL, NULL, IM_SYNC)` ——
  裁、放、色转三件事由**同一条硬件指令**完成，`srect.w/h ≠ drect.w/h` 时 RGA 内部
  走缩放通路。加 `zoom()` 只会得到"一个调 `blit` 的壳"，代价却是每个平台各写一遍。
- 第 2 条：下游是靠**槽位名**找帧的（`block->_memMeta->data<FrameBuffer*>("vpss_out")`），
  而"节点自持"意味着帧**不在槽位里**。两个子坑：
  - 直接 `set_ptr("vpss_out", dst)` 会踩 `MemMeta` 的所有权契约 ——
    `MemMeta::clear()`（`FreeMem()` 调用）会 `delete` 槽位里的对象，
    节点自己的 `release_out_frames()` 也会 `delete` ⇒ **双重 delete**。
  - 改用 `FrameRef`（借用视图，`slot_free<FrameRef*>` 只删包装体）挂上去之后，
    用 `data<FrameBuffer*>()` 取帧仍然失败：`MemMeta::data<T>()` 有
    `dynamic_cast<MemSlot<T>*>` 类型校验，类型不符会返回空**并往 stderr 打一行** ——
    30 fps 下就是刷屏。

**解决措施**

1. 不加原语：`process_frame()` 里一条
   `rga_->blit(RgaImageOf(*src), ZoomRoi(...), RgaImageOf(*dst), 整幅)`。
   ROI 的三条硬约束（4:2:0 偶数对齐 / 帧内 / ≥2×2）抽成纯函数 `ZoomRoi()`，
   由 T15 单测覆盖 —— 违反任一条都是**整帧** `IM_STATUS_FAILED`，而不是降级。
2. `MemMeta` 增 `FrameRef` + `frame(name)`：借用视图只挂指针、`frame()` 两种挂法都认
   （所有权型 `FrameBuffer*` 与借用型 `FrameRef*`），下游一行调用拿到帧，不再刷 stderr。
3. `PushNode` 增可配 `src_slot`（默认 `nv12`）并在取不到时**回退 `nv12` + 告警一次**：
   槽位配错的表现是黑屏，比"没变倍"难查十倍。
4. `need_process_` 与 `run()` 的透传判据都必须算上 `zoom_enabled_` ——
   只配变倍时 `pre_.open()` 本来就不开（`pre_opened_==false`），只看它会静默透传；
   这两处已写入 T15 的源码守卫（grep 断言），防回归。
5. 内存：环深 12（`out_frames`）→ 35 MiB；老方案在池 64 块上会撑出 190 MiB。

**实测**：探针 1.0~7.0× 均 1.2~1.9 ms、8× `IM_STATUS_FAILED`；节点 `vpss0=1.78~1.98 ms`、
`实测=24.9~25.7 fps`；像素判据 PSNR：中心 2× 假设 **24.0 dB** ≫ 未变倍 11.6 dB / 3× 13.9 dB；
`make test` RC=0（T15 **39 PASS**；该轮之后加源码守卫增到 41 项，见 §4.69）。证据 TESTLOG §5.88、原理档案 BUG_CASES §2.55。

**面试怎么讲**

一句话 ——「**"变倍"不是新能力，是 `blit` 的另一种参数；真正难的是让下游看见节点自持的帧。**」

展开：用户问 RGA 有没有 `zoom()` 函数。我先去看接口契约，发现 `blit(srect→drect)`
天然含缩放，加专用函数只会让每个平台的适配层各写一遍（接口注释自己就写了这条纪律），
于是"评估"变成了"量代价"：写个探针在真实 dma-buf 上跑全倍率 —— 结论是**缩放几乎免费**
（2× 只比 same-size 多 0.45 ms，成本主要在写满 1080p），但**单次放大有硬上限 7×**
（8× 被驱动拒单），所以约束应该写在配置校验里而不是等运行时失败。
落地时最大的坑不在 RGA，在**内存所有权**：为了省 190 MiB 我把输出帧改成节点自持环，
结果下游按槽位名找帧找不到（日志"异常安静"—— 只在 push 里回退了一次）；再往深里看，
槽位即所有权，直接挂进去会和 `MemMeta::clear()` 抢着 delete。
最后加了个"借用视图 + 统一取帧入口"才把两件事同时成立：**帧归节点、下游能按名字拿到**。
**最值钱的一句**：把"加个功能"先翻译成"这个接口的语义够不够用、代价多少"，
往往发现**不需要新代码，只需要新参数**；而真正会咬人的，是**谁拥有这块内存**。

---

### 4.67 「命令回执 ok，但一段都没录到」：运行期开关必须让**三个参与者**都同意，且参数集要提前攒（2026-12-09）

**现象**

总线上发 `record.enable=true`（`0x0130`），回执 `{"code":"ok"}`，节点日志也有
`[rec0] 录制已按命令开始（下一个 IDR起开新段）` —— 但 `recordings/` 目录是空的。
再发 `record.enable=false`，日志说"当前段已收口，累计 1 段"，可**一个文件都没有**。
同一次会话里 `zoom.ratio=300` 一次就通（`变倍已生效（后端=rga）`），
所以问题不在协议层、也不在分发器（回执的 code 是节点原文透传）。

**根因原理（到函数级）**

三层，逐层修完才出文件，前两层任缺一个都会"静默成功"：

1. **`PushNode` 只在 `start()` 扫一次下游**（`publish_encoded_`）：
   `start()` 时 `RecordNode::wants_encoded_packet()` 读到配置 `enable=false`
   → `publish_encoded_=false` → `publish_encoded_packet()` 直接 `return`，
   **整条会话都不往块上挂 `"encoded"` 槽位**。`RecordNode` 那边只打一行
   "块上没有编码包"，看起来像录像节点的 bug。
2. **`RecordNode::wants_encoded_packet()` 用配置项 `enable_`** 而不是运行期开关：
   即使 push 每帧问一次，关闭期它仍然回答"不要"。
3. **参数集只从"正在录的码流"里攒**：`handle_packet()` 里 `CollectParamSets()`
   仅在 `!segment_open()` 且**正在录**时才被调用。MPP 只在**流启动后的头几个 IDR**
   里带 VPS/SPS/PPS，之后周期性 IDR 不带 —— 默认配置 `record.enable=false` 起机，
   等命令来时参数集早已过去，于是 `Mp4Muxer::open()` → `BuildHvcC()` 拿不到 extradata
   → `参数集不完整（h265 需要 VPS+SPS+PPS）` → `open_segment()` 失败 →
   每个 IDR 重试一次，永远打不开。

**解决措施**

1. `PushNode::publish_encoded_packet()` **每帧重算**下游 `wants_encoded_packet()`
   （每帧 1~2 次虚函数调用，纳秒级；相对一次编码毫秒级可忽略）。
2. `RecordNode` 用 `std::atomic<bool> live_enable_` 作运行期开关，
   `wants_encoded_packet() = format != NV12 && (live_enable_ || !param_ready_)`。
3. 新增 `observe_packet()`：**关闭期也读码流攒参数集**（不写盘、不建文件），
   攒齐即置 `param_ready_=true` → push 立刻停止发布，回到零开销；
   600 帧仍见不到参数集就放弃并告警一次（避免"永远不录"的链路白付每帧分配）。
4. 开/关的成对动作由**录制线程**在帧边界做（关 = `close_segment(true)`：
   trailer + fsync + 原子 rename）；下发命令的线程只写 atomic，绝不碰 muxer / fd。

**实测**：改完同一条 E2E —— `[rec0] 参数集已就绪（VPS+SPS+PPS，各 23/41/7 B）`（起机 4 s 内）
→ `record.enable=true` → `[rec0] 开始录像: recordings/ch0_20261208_145428.mp4 (1920x1080,h265)`
→ `record.enable=false` → `录制已按命令停止（累计 1 段）`；`ffprobe` 判 **hevc 1920×1080
13.834 s / 137843 B 可播**；`实测≈25 fps`、`rec0=0.008~0.046 ms/帧`。证据 TESTLOG §5.89、T16 63 项。

**面试怎么讲**

一句话 ——「**"回执 ok"只证明命令被接下了，不证明效果成立；运行期开关要问到每一个参与者。**」

展开：这个 bug 是"一个开关被三个参与者各自缓存"的典型样本 —— ① 分发器（协议）
② push（决定发不发码流）③ record（决定收不收、能不能封装）。只看第一层就会得出
"功能已实现"的错觉，因为**每一层都在自己的职责范围内正确地失败了**：push 认为
"没人要码流所以不发"，record 认为"没包所以不录"，封装器认为"没参数集所以不开"。
排查靠的是**日志的先后顺序**而不是报错：`录制已按命令开始` 后面紧跟 `参数集不完整`，
就说明"开始"只改了意愿、没拿到原料。
顺带一个通用教训：**参数集这种"流头部一次性信息"必须提前缓存**（同样的坑在硬解侧
T14 也踩过 —— `set_extradata` 拿不到 SPS/PPS 就一帧都出不来）；把"攒参数集"与
"是否在录"解耦，功能才可能运行期打开。

---

### 4.68 「测试红一条但代码没错」：断言该钉不变式，不该钉某一时刻的配置取值（2026-12-09）

**现象**：`run_t3_node_json.sh` 长期只有一条红 ——
`FAIL : ch0 的 vpss 当前为 enable=false`；而同一份代码 `make` 全绿、四路出流正常、
电子变倍实测可用。

**根因原理（到函数级代码位置）**：`scripts/tests/t3_node_json.cpp:258` 写的是
`check(seg2.value("enable", true) == false, "ch0 的 vpss 当前为 enable=false（不在链路上）")`。
它写下时 `VpssNode` 是**桩**（纯透传），所以"`enable` 必须 false"是当时真实的设计决策；
但 2026-12-08 节点变成能用的电子变倍、2026-12-09 真机 E2E 把 ch0 打开 ⇒ 这条断言必然过期。
**它把"某个时刻的配置取值"当成了契约**，而契约本该是"两侧的关系"。
同类坑第二次（B45 = `elements.size()==3` 追不上 `pip`/`ai`），说明病根不在"数值没跟着改"。

**解决措施**：删掉取值断言，换成三条**不随基线变化**的不变式（都在 `t3_node_json.cpp`）：

1. `zoom.ratio ∈ [1.0, 7.0]`（8× 被 RGA 驱动拒单，超了只在运行期炸）；
2. `(push.src_slot == "vpss_out") == (vpss.enable && ratio > 1)` ——
   这是**唯一有信息量的那条**：`ratio>1` 却仍取 `nv12` ⇒ 变倍白配（画面没变，
   人眼分不清是配置错还是代码没生效），`ratio=1` 却取 `vpss_out` ⇒ 每帧一次回退告警；
   ★ 2026-12-09 后续（见 §4.69）：那个"回退告警"本身就是缺陷（实际表现为**画面冻结**），
   修好后 `ratio=1` 配 `vpss_out` 变成**合法组合**，这条不变式随之放宽成三段；
3. 原有的拓扑位置 `nodes[1].type == "vpss"`。

结果 `passes=118 fails=0`（删 1 加 3），`config/node.json` 一个值都没改 ——
默认基线 = `enable=true` / `zoom.ratio=2.0` / push `src_slot="vpss_out"`（= E2E 验证过的状态）。
这与 T15 第 3 步（"`ratio` 与 `push.src_slot` 必须一致"）是同一条不变式，两处从不同角度守：
T3 守**配置文件**，T15 守**加载后的运行期解释**。

**面试怎么讲**：一句话 ——「**红灯要么指向代码，要么指向测试自己；指向测试自己的必须当天修掉，
否则团队会学会忽略红灯**。修法不是把期望值改成新值，而是找到不随配置演进而失效的关系。」
展开：先确认不是回归（`make` 绿 + 画面正常 + 功能在用），再回答"这条测试原本想守什么" ——
不是"vpss 必须关"，而是"**vpss 关着的时候，push 别去读一个不存在的槽位**"。
把它写成 `(src_slot=="vpss_out") == (enable && ratio>1)` 后，守的东西一行没少，
但从此改默认基线不用再动测试。这和"用 `== 3` 断言 OSD 元素个数"是同一课：
**测试钉不变式，不钉快照**。

---


### 4.69 「倍率发回 1.00× 画面就卡死」：停止发布 ≠ 下游取不到，池化块的槽位有记忆（2026-12-09）

**现象**：RTSP 客户端画面正常，总线下发 `zoom.ratio=100`（=1.00×）后**停在最后一帧**，
无报错、无断流、服务端无异常日志；再发 `zoom.ratio=250` 立刻恢复。定点抓帧的判据：
倍率切换前后两张截图 PSNR **46.6 dB 且帧 hash 完全相同**（= 没换帧），恢复后又掉到 12.4 dB。

**根因原理（到函数级代码位置）**：`VpssNode::run()`（`module_vpss.cpp`）的透传分支
`if (!enable_ || !need_process_ || (!pre_opened_ && !zoom_enabled_))` 里只做了
`push_input_pipe(block)`，**没有再挂 `out_slot_`**。而槽位挂在**池化块**上：
`MemPool::release()` 只调 `block->reset()`（不清槽位表），块被 `ViNode` 重新
`set_ptr("nv12", …)` 后再次流到 vpss —— 这块上仍留着**上一轮**的 `FrameRef`
（指向变倍输出帧环里某一帧）。`PushNode::run()` 按 `src_slot_="vpss_out"` 每帧
`_memMeta->frame("vpss_out")` **都取到非空指针**，于是连"取不到就回退 `nv12`"的告警都不打，
编码器逐帧编同一张图 ⇒ 客户端画面冻结。
一句话：`ratio≤1` 时上游**单方面停止发布**，下游的兜底只挡 `nullptr`，挡不住"取到旧指针"。

**解决措施**：透传分支补 `mount_src_as_output(block)` —— 把**本帧源帧**以 `FrameRef`
借用方式挂到 `out_slot_`（零拷贝零额外内存；`src_slot_==out_slot_` 时跳过，`enable_=false`
时不挂）。契约改成"**只要节点 enable，`out_slot_` 每帧都指向本帧**：处理过 → 输出帧环，
没处理 → 源帧本身"，于是 `push.src_slot="vpss_out"` 可以全倍率常驻、不用跟着倍率改配置。
回归：T15 加 `4d`（`mount_src_as_output(block)` 在源码里）+ `4e`（必须是
`set_ptr(out_slot_, new FrameRef(src))` 借用而非转移所有权）两条源码形状守卫，
T3/T15 配置口径放宽成三段（`!enable`→`nv12`；`ratio>1`→`vpss_out`；`ratio=1`→皆可）；
T15 **41/0/0**、T3 **118/0/0**。同时把 `module_vpss/README` 里"ratio 回 1.0 会回退并告警一次，
别当 bug 报"这句**错误结论**改掉 —— 它曾让下一个人主动放弃排查。

**面试怎么讲**：一句话 ——「**'停止发布'不等于'下游取不到'**：池化对象的槽位是粘的，
块被复用时槽位不会被清，下游拿到的永远是**同一个非空的旧指针**，所以画面冻结却零告警。」
展开：现象看起来像编码器/网络问题，但"再发 250 立刻恢复"把范围锁死在"每帧送去编码的那张图"。
定位靠**否掉分支**而不是猜：两张截图 PSNR 46.6 dB ⇒ 确实同一张图；日志无回退告警 ⇒
下游不是取空，而是取旧。修法选**补齐上游契约**（透传也挂源帧，借用语义不变）而不是给下游
加"检测旧帧"——前者顺手让配置可以常驻，后者会让每个下游节点都长一份脏检测。
测试上必须用**源码形状守卫**：这是运行期状态迁移，任何"读配置做断言"的测试天生看不见它。

