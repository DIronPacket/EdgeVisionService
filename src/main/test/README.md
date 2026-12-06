# src/main/test —— 历史验证程序（**当前不参与构建**）

> 状态：`src/main/CMakeLists.txt` 末尾的 `# add_subdirectory(test)` 处于**注释状态**，
> 所以本目录整体不进构建；`build/bin` 里若出现同名可执行，是 2026-11 的旧产物。
> 想临时启用：取消那一行注释 → `make reconfigure && make`。

## 1. 构成

| 文件 | 曾用途 | 在 CMakeLists 中的状态 |
| --- | --- | --- |
| `main_node.cpp` | 单链路节点联调（`testnode`：建 vi→push→print 串起来跑） | `add_executable(testnode …)` **未注释** |
| `main_testpool.cpp` | 内存池 / 槽位验证（`testpool`：取块、挂槽位、归还） | 无 target（需自己加） |
| `main_encode.cpp` | 采集 → 编码 → 落文件（`test_encoder`） | `add_executable` **被注释** |
| `main_pushStream.cpp` | 采集 → 编码 → ZLM 推流（`test_pushStream`），含 VPS/SPS/PPS 缓存 | `add_executable` **被注释** |
| `CMakeLists.txt` | 上面四个 + `test_builder`（T5 验收，源码在 `scripts/tests/t5_builder.cpp`） | 文件存在，但目录不被 add_subdirectory |

`CMakeLists.txt` 里仍保留 `testnode` / `test_builder` 的定义（未注释），
这样一旦取消父目录那行注释，这两个目标就能直接编出来。

## 2. 它们和现在的验收脚本的关系

**现在的验收不靠这些程序**，而是 `scripts/tests/run_t*.sh` 下的独立用例（源码在 `scripts/tests/*.cpp`，
由脚本编译运行）：

| 关注点 | 现行验收 |
| --- | --- |
| 节点工厂 / 装配 / 拓扑规则 | `run_t5_builder.sh`（`t5_builder.cpp`） |
| 通信层 | `run_t6_comm.sh`（`t6_comm.cpp`） |
| 升级库 | `run_t7_upgrade.sh`（`t7_upgrade.cpp`） |
| 库边界（谁带 MPP/FreeType） | `run_t8_deps.sh` |
| OSD 节点 | `run_t9_osd.sh`（`t9_osd.cpp`） |
| AI 节点 | `run_t11_ai.sh`（待建） |

## 3. 为什么留着不删

1. 它们是**最短的可运行样例**：想弄清"一帧从采集到编码怎么走"，读 `main_encode.cpp`
   比读整条流水线快得多；
2. `main_pushStream.cpp` 里的 `m_cache_vps / sps / pps` 是封装参数集逻辑的**最早版本**，
   `module_record` 与 `mp4_muxer` 的同类逻辑可以对照它理解；
3. 它们用 `platform_api` 直接调后端，不经过节点框架 —— 排查"是后端的问题还是节点的问题"
   时这是最有用的对照实验。

## 4. 启用时的注意

1. 这些程序**不走内存池**（多数直接 `FrameBuffer::Allocate()` 或栈上视图），
   与节点路径的内存所有权语义不同，不要拿它们的写法当节点模板；
2. `testnode` / `test_builder` 链接 `common_api` + `pipeline_api` + `platform_api`，
   但没有显式链 `frame_pool_api`；若编译时报 `pool::FrameMemAlloc` 未定义，补上该库；
3. 启用后记得**在 TESTLOG 记一行**（否则视为未验证），并在用完后再注释回去，避免污染默认构建。
