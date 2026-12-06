# src/common/ —— 公共设施层（配置 / 崩溃 / 帧内存池 / OSD 预处理）

> 定位：**所有上层都要用、且与"具体节点"无关**的东西。这里没有业务语义，也不认识流水线。
> 本目录的源码编成**三个库**（不是一个大库），拆法就写在 `CMakeLists.txt` 里，本文只讲为什么这么拆。
> 分层与依赖方向见 [../README.md](../README.md) §3；红线见 [docs/HANDOFF.md](../../docs/HANDOFF.md) §2。

## 1. 三个库（一个目录、三种依赖闭包）

| 库 | 源码 | 谁链它 | 关键约束 |
| --- | --- | --- | --- |
| `common_api` | `crash/crash_handler.cpp` · `configmgr/node_config_manager.cpp` | 三个进程全都链 | **零第三方重量级依赖**：不碰 MPP、不碰 FFmpeg、不碰 FreeType |
| `osd_api` | `preprocess/*.cpp` | 只有 `pipeline_api` | 唯一允许 DT_NEEDED 到 `libfreetype` 的库（且只在 `BUILD_FREETYPE_OSD=ON` 时） |
| `frame_pool_api` | `MemManager/MemPool.cpp` · `MemManager/MemManager.cpp` · `frame_mem.cpp` | `pipeline_api` / `evs_media` / `decoder` | **唯一带 MPP** 的公共库 |

拆这三刀的理由是同一个教训（两次踩过，见 `CMakeLists.txt` 第 1 段与第 9 段注释）：

- `frame_mem.cpp` 用 `mpp_buffer_*`，放在 `common_api` 里会让 `libcommon_api.so` 对 `librockchip_mpp.so`
  产生 `DT_NEEDED` → `evs_comm` / `evs_upgrade` 这类**根本不碰视频的进程**一启动就把 MPP 拉起来
  （板端表现是多一行 `mpp_platform: client 12 driver is not ready!`）。
- `preprocess/osd_renderer.cpp` 在开 FreeType 时同理，会让通信/升级进程凭空加载一个字体解析器。

**头文件没有搬家**：`#include "MemPool.h"` / `"frame_mem.h"` / `"osd_renderer.h"` 写法都不变，
`common_api` 仍然 PUBLIC 暴露这些搜索路径 —— *include 得到声明 ≠ 能链接*，这条边界由
`scripts/tests/run_t8_deps.sh` 查 `DT_NEEDED` 断言，不靠人记。

## 2. 文件构成

```text
common/
├── CMakeLists.txt          # 三个库的定义（含拆分理由的原始记录）
├── json.hpp                # vendored nlohmann::json 单头（**不要替换版本**，25k 行）
├── frame_buffer.h          # 帧视图：data[3] / stride[3] / 宽高格式 + Allocate/BindMemory/fd()
├── frame_mem.{h,cpp}       # 帧内存的**唯一**分配边界（rk3588 = MPP DRM 缓冲；其他平台 new[]）
├── MemManager/             # 内存池：MemPool / MemBlock / MemQueue / MemMeta / MemManager → README.md
├── configmgr/              # node.json → 不可变配置快照 → README.md
├── crash/                  # 信号 → 可读报告 → 重抛 → core → README.md
├── profiler/               # 每帧每节点耗时（header-only）→ README.md
└── preprocess/             # 格式转换 / 画框贴图 / OSD 字形门面 → README.md
```

## 3. 两个最容易理解错的类型

**`FrameBuffer`（`frame_buffer.h`）是"视图"，不是"内存"。**

1. `Allocate()` → 调 `pool::FrameMemAlloc()` 拿内存，`owned_mem` 记 CPU 基址、`native` 记平台句柄；
   `Release()`（析构自动调）把它还回去。
2. `BindMemory(ptr,…)` → 只绑定**别人的**内存，两个所有权字段都为空，`Release()` 是 no-op。
3. **拷贝/赋值 `= delete`**：拷一份等于两个对象各自 `Release()` 同一块内存 —— MPP 下是同一个
   `MppBuffer` 被 put 两次，引用计数直接下溢。要共享就传 `FrameBuffer*`（槽位、池块都是这么传的）。

**`MemMeta` 的槽位是"所有权"，不是"缓存"。** `set_ptr<T>(name, ptr)` 之后这块数据归槽位管，
同名覆盖或 `clear()` 会 `delete` 它。只借用别人内存的视图（栈对象、`BindMemory` 出来的帧）
**不要放进槽位**。细节见 [MemManager/README.md](MemManager/README.md) §4。

## 4. 改动落点

| 我要改 | 去哪 | 必做 |
| --- | --- | --- |
| 配置字段 / 校验规则 | `configmgr/node_config_manager.cpp` | `scripts/tests/run_t2_node_config.sh`（53 项） |
| 池容量 / 块生命周期 / 槽位 | `MemManager/**` + `frame_mem.*` | 红线"取块必归还"；改完记 TESTLOG L2 |
| 崩溃报告内容 | `crash/crash_handler.cpp` | 只能加 async-signal-safe 的调用 |
| 叠加原语（画框/贴图/字形） | `preprocess/**` | `scripts/tests/run_t9_osd.sh` |
| 库的边界（谁带 MPP / FreeType） | `CMakeLists.txt` | `scripts/tests/run_t8_deps.sh` 必须绿 |

## 5. 已知限制

1. **C++14**：这里不允许用 `std::any` / `if constexpr` / 结构化绑定。
2. `json.hpp` 是 vendored 的固定版本，替换会影响全仓解析行为（各模块都用它读同一份配置）。
3. 池的"每路配额"（`global.pool.quota_per_channel`）**尚未接线**（T10a）；现在的模型是
   共享池 + 不限额，读配置里的值也不会生效。
