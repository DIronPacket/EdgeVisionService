# src/main/ —— 进程入口（3 个可执行 + 1 个历史壳）

> 定位：**只做入口与编排**，不放业务实现。每个进程一个子目录，一个子目录一个可执行。
> 编哪些进程由 `EVS_PROCESS` 决定（默认 `all`）；未选中的 target 仍存在，只是 `EXCLUDE_FROM_ALL`。
> 进程为什么要拆、怎么拆的见 [docs/design/DESIGN_PROCESS_SPLIT.md](../../docs/design/DESIGN_PROCESS_SPLIT.md)。

## 1. 三个可执行（+ 一个历史壳）

| 可执行 | 源文件 | 职责 | 链接的库 |
| --- | --- | --- | --- |
| `out/bin/evs_media` | `media/main_media.cpp` + `media/media_service.cpp` + `media/media_command_bridge.cpp` | **进程 1 媒体**：读配置 → `MemInit` → `build_all` → 信号 → `start_all` → 有序停止 → `FreeMem` | `common_api` `frame_pool_api` `comm_api` `pipeline_api` `platform_api` + FFmpeg/ZLM |
| `out/bin/evs_comm` | `comm/main_comm.cpp` | **进程 2 通信**：读 `config/comm.json` → `CommManager` 建通道 → 收包/状态打印 → 信号 → `StopAll+Clear` | `common_api` `comm_api` |
| `out/bin/evs_upgrade` | `upgrade/main_upgrade.cpp` + `upgrade/upgrade_service.cpp` | **进程 3 升级**：命令行/常驻两种模式，状态机在 `upgrade_service.cpp` | `common_api` `comm_api` `upgrade_api` |
| ~~`out/bin/EdgeVisionService`~~ | `main.cpp` | **历史兼容壳，当前不产出**：`src/main/CMakeLists.txt:71` 的 `add_executable(EdgeVisionService …)` 是**注释状态**。要恢复就取消注释并补回 `-rdynamic` 与库列表（与 `evs_media` 相同） | — |

链接边界是**有意的**：`evs_comm` / `evs_upgrade` 不链 `pipeline_api` / `platform_api` / `frame_pool_api`，
故障域最小、启动也不加载 MPP 与 FreeType（由 `scripts/tests/run_t8_deps.sh` 查 `DT_NEEDED` 守卫）。

## 2. `EVS_PROCESS`（编哪个进程）

```bash
cmake -S . -B out                          # 默认 all：media + comm + upgrade（兼容壳是注释，不编）
cmake -S . -B out -DEVS_PROCESS=comm       # 只把 evs_comm 放进默认构建
cmake -S . -B out -DEVS_PROCESS=media,comm # 逗号组合
make media | make comm | make upgrade      # 只编单个 target（等价于 --target）
make proc PROC=comm                        # 改默认集并写进 out/CMakeCache.txt
make info                                  # 看当前 EVS_PROCESS 与打开了哪些库
```

语义：**未选中的 target 仍然定义**，所以 `cmake --build out --target evs_comm` 随时可用，
临时只编一个进程不需要重新 configure。

## 3. 三个进程的关系

```text
        ┌─────────────┐   命令 evs/v1/media/cmd/#      ┌─────────────┐
        │  evs_media  │◀───────────────────────────────│  MQTT broker │
        │  (进程 1)   │──── evs/v1/media/rpy /report ──▶│ (独立进程)    │
        └─────────────┘                                 └──────▲──────┘
                                                                │ upgrade/cmd/#
        ┌─────────────┐   与自己相关的 topic，各建各的通道          │
        │  evs_comm   │──────────────────────────────────────────┘
        │  (进程 2)   │   （通用通信骨架：UDP/MQTT 收发 + 重连）
        └─────────────┘
        ┌─────────────┐
        │ evs_upgrade │   一次性动作（--check/--apply/--rollback/--on-media-started）
        │  (进程 3)   │   或常驻订阅 upgrade/cmd/#
        └─────────────┘
```

**进程之间不共享内存**：媒体链路靠块与队列（进程内），跨进程通道目前只有 MQTT/UDP 的消息面；
高频视频面（shm 环 / fd 传递）仍是设计稿（`docs/design/DESIGN_IPC.md`）。

## 4. 加一个进程要动哪些地方

1. 新建 `src/main/<name>/`：`main_<name>.cpp`（只做入口）+ 业务编排文件；
2. `main/<name>/CMakeLists.txt`：`add_executable(evs_<name> …)` + **最小链接集合** + `-rdynamic`
   （崩溃报告要出函数名）+ `if(NOT EVS_WITH_<NAME>) set_target_properties(... EXCLUDE_FROM_ALL TRUE)`；
3. `src/main/CMakeLists.txt`：加 `add_subdirectory(<name>)`、`EVS_PROCESS` 列表项与 `EVS_WITH_*` 开关；
4. 顶层 `Makefile`：加 `make <name>` / `run-<name>` 包装（可选）；
5. `docs/HANDOFF.md` §0「两个进程」段与 `src/README.md` §1 产物表同步更新。

## 5. 已知限制

1. **`EdgeVisionService` 当前不存在**：`src/main/main.cpp` 源码还在，但 `add_executable` 是注释状态，
   Makefile 也**没有 `make run`**：按进程的入口是 `run-media` / `run-comm` / `run-upgrade` / `run-all`，
   另有 `run-node` / `run-broker` / `run-sh` 三个辅助目标（`make help` 全列）。
   所以"旧名字仍可用"的旧说法已过期，以本节与 §1 表为准。
2. `main/test/` 整个目录当前 `# add_subdirectory(test)` 注释掉 → 里面 4 个验证程序**不参与构建**，
   见 [test/README.md](test/README.md)。
3. 进程间没有监督者：谁挂了由 systemd 拉起（`docs/ops/COMMANDS.md` §12），不是自己实现守护。
