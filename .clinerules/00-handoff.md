# 项目接手入口（Cline 自动加载 · 先读这一屏再动手）

> 唯一权威接手文档 = **`docs/HANDOFF.md`**。本文件只放**入口**：现状指针 + 跳读表 + 硬约束 + 收尾流程。
> **本文件不存现状**（2026-12-03 起）：同一段话曾在 `.clinerules` / `AGENTS.md` / HANDOFF §0 各存一份，
> 实测基线 `14c00ab` 被写进 11 个 md、`T9 256 项` 被写进 11 个 md。分级与分工见 `docs/HANDOFF.md` §2.10。
> **不要用 `search_codebase` 全仓扫描来"重新了解项目"**：文件清单 §1.4、现状 §0、限制 §2、任务→文件 §1.9。

## 现状：一行指针

分支 / 校准点 / 环境 / 构建 / 冒烟 / 能力缺口 → **`docs/HANDOFF.md` §0 事实卡 + §1.2 关键坐标**（唯一真源）。
30 秒自检：`git log -1 --oneline` · `git status --short` · `make info`（当前 `EVS_PROCESS`）。
历史实现细节（某次改了什么、边界在哪）→ **`docs/history/WORKLOG.md`**（按时间正序，一条一个日期标题）。

## 跳读表

```bash
grep -nE '^#{1,2} ' docs/HANDOFF.md     # 一次拿全部章节行号（行号会漂移，先刷新再定向读）
```

| 我要做的事 | 读哪里 |
| --- | --- |
| 只想了解现状 | `docs/HANDOFF.md` §0 + §1.2 |
| 动手改代码前 | §1.4 目录地图 + §1.7 内存池/节点 API + **§2 全部规定** |
| 修某个 P0/P1 | §1.5 构建坑 + §1.9 任务→文件 + R1 + R4 |
| 加一个新节点 | §2.4（流水线与内存池）+ R2 |
| 加/改通信通道、UDP·MQTT 收发 | `src/comm/README.md`（§3 语义 · §5 回调三条硬约束 · §9 限制）+ §1.9 |
| 加/改通信指令（协议 → OSD 参数） | `src/comm/protocol/README.md`（§5 接线链 · §6 限制 · §7 CMake 步骤 · §8 加命令）+ §1.9「加 / 改通信指令」行 |
| 改升级 / OTA | `src/upgrade/README.md` + `docs/design/DESIGN_UPGRADE.md` + §1.9 + `config/upgrade.json`；验收 `scripts/tests/run_t7_upgrade.sh` |
| 改录像 | `src/pipeline/module_record/` + `src/pipeline/encoded_packet.h` + §1.9；**FFmpeg 头必须 `extern "C"` 包裹**（BUG_CASES B15） |
| **加 / 改 AI 检测节点（RKNN + YOLO）** | `docs/design/DESIGN_AI.md`（§7 P0–P4 分期 · §8 八个坑）+ §1.9「加 / 改 AI 检测节点」行 + **BUG_CASES §2.39**（RGA3 没有 int8 通路 · `rknn_create_mem` 是 cacheable 必须 sync）；依赖已在 `install/rk3588/{include/rknn,lib}`；验收 `scripts/tests/run_t11_ai.sh`（待建） |
| **加第二个媒体方案（rockit：VI / VPSS / VGS / RGN / VENC · `make rockit`）** | `docs/design/DESIGN_ROCKIT_BACKEND.md`（§3 白名单与五条原生不变量 · §4 构建 / 生命周期 · §5 通信兼容 · §7 S0–S7 + 探针清单）+ §1.9「加 / 改第二个媒体方案」行；依赖 `3rdparty/rk3588/rockit-sdk`（不入库）；验收 `scripts/tests/run_t17_rockit.sh`（待建） |
| 拆分进程 / 只编一个进程 | §0「两个进程」+ §1.5 + §2.5 第 7 条（`EVS_PROCESS`）+ `make info` |
| 崩溃 / 卡死 / 看崩溃时变量 | `docs/ops/CRASH_DUMP.md` + §1.10 + `docs/ops/COMMANDS.md` §11 |
| 开机自启 | `docs/ops/COMMANDS.md` §12（`LimitCORE=infinity` 决定 core 能否落盘） |
| 记测试 / 查回归结果 | `docs/history/TESTLOG.md`（L1 一行 · L2 任务小节 · L3 里程碑） |
| 复盘 bug / 面试怎么讲 | `docs/history/BUG_CASES.md` / `docs/interview/INTERVIEW.md` §4 |
| 敲命令（构建/运行/内存/探针/git） | `docs/ops/COMMANDS.md` |
| **终端怎么用 / 关掉多余的集成终端** | **`.clinerules/01-terminal.md`**（单 agent 单终端 · 命令自证结束 · 收尾不留后台进程 · 存量清理 5 步）+ `docs/ops/COMMANDS.md` §13 |
| **用户说"更新" / "推送"时该怎么执行** | **`.clinerules/02-intent.md`**（执行类指令按字面做 · "推送"=授权，直接推不许再问 · 禁止顺手扩写/先审计后执行） |
| 全量接手 / 换人 | `docs/HANDOFF.md` 全文 |
| **对外交付 / 甲方评审 / 外场调试**（把项目当交付项目讲） | **`docs/delivery/README.md`**（总览 `DELIVERY_OVERVIEW.md` · 专题 `TOPIC_PIPELINE/AI/UPGRADE.md` · 排障 `FIELD_DEBUG.md` · 边界 `ACCEPTANCE.md`） |

## 硬约束（违反即错误交付；完整版见 `docs/HANDOFF.md` §2）

1. **C++14**：不用 `std::any` / `if constexpr` / 结构化绑定等 C++17+ 特性。
2. 不引入 `install/` 中没有的新第三方库；不顺手重命名目录（改名须独立任务；节点目录统一 `module_*`）。
3. 不提交 `out/` / `build/` / `install/` / `3rdparty/` / `.vscode/`（已在 `.gitignore`）。
4. 不 `git push --force`、不 `git reset --hard`、不碰 `main` 分支。
5. 内存池取块（`acquire` / `getBlock`）之后，**所有失败分支都必须 `release`**。
6. 没有实际执行编译 / 运行，不许声称"已修复 / 已通过"。
7. 不做任务范围之外的"顺手修"（格式化、改名、重构）。
8. **测试必须留痕**：改代码 / 改配置后按 `docs/history/TESTLOG.md` 分级写记录（L1 一行 / L2 任务小节 / L3 里程碑），无记录视为未验证。
9. **修 bug 必须写档案**："有原理含量"的 bug（跨层根因 / 并发时序 / 资源所有权 / 曾被误判方向）→ `docs/history/BUG_CASES.md` 案例 + 更新其 §1 索引；与代码同批提交。
10. **`git push` 只在用户说"推送"时做；说了就是授权，立刻推，不许再问**（细则 `.clinerules/02-intent.md` §5）。
    仍然禁止：`git push --force`、推 `main`、改其他远程分支、有未提交改动时 `git reset --hard`。
11. **修完任何问题必须写「原因 + 解决措施」**（用户 2026-11-30 明确要求）：`docs/interview/INTERVIEW.md` §4 追加一题，固定四段 = **现象 → 根因原理（到函数级代码位置）→ 解决措施 → 面试怎么讲**；同时按第 9 条写 BUG_CASES、按第 8 条写 TESTLOG。只改代码不写"为什么 + 怎么修的"视为未交付。
12. **文档按 `docs/HANDOFF.md` §2.10 判级后再写**（用户 2026-12-03 明确要求）：
    **L-A 内部 / 未入库试验**（未进 CMake、未接总线、不改基线）→ 只写 TESTLOG L1 一行（**例外**：若本轮修了 bug 或纠正了有原理含量的错误判断，仍按第 11 条写 INTERVIEW §4）；
    **L-B 新能力**（新模块 / 对外接口 / 构建 target / 配置项）→ + `docs/history/WORKLOG.md` 一条 + 模块 `README.md` 一节 + `docs/HANDOFF.md` §1.9 一行；
    **L-C 改基线**（入库改校准点 / 改依赖闭包或构建方式 / 改进程结构 / 修 P0·P1 / 有原理含量的 bug）→ + §0 事实卡 + §1.2 + 附录 B + `STATUS.md`（修 bug 再加 BUG_CASES + INTERVIEW §4）。
    **禁止**把现状或过程细节复制进本文件 / `AGENTS.md`：一处一份，其余写字号 + 指针。

## 收尾（一轮工作结束）

1. **先判级**（硬约束 12），只写该级"必须写"的文件；过程细节进 `docs/history/WORKLOG.md`，不要塞回 §0。
2. TESTLOG 追加（L1 一行 / L2 小节），与代码同一 commit。
3. 只有 **L-C** 才回写 `docs/HANDOFF.md` §0 / §1.2 / 附录 B。
4. 修 bug → `BUG_CASES.md` 案例 + `INTERVIEW.md` §4 一题（硬约束 9 / 11）。
5. **提交 ≠ 推送**：`git commit` 后停手，要不要 `git push` 由用户决定（硬约束 10）。
