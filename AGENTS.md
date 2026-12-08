# AGENTS.md

本仓库的接手入口：**`docs/HANDOFF.md`**（唯一权威 = 现状快照 + 红线规定 + 操作规程）。
找不到某个子目录的说明 → 先看 **`docs/README.md`**（文档总索引）+ 各目录 `README.md`。

## 读哪里（不要全仓扫描）

| 想知道 | 看 |
| --- | --- |
| 现状（分支 / 校准点 / 构建 / 冒烟 / 缺口） | `docs/HANDOFF.md` §0 事实卡 + §1.2 |
| 改代码前必读 | §1.4 目录 + §1.7 API + **§2 全部规定** |
| 改哪个文件 | §1.9「任务 → 文件」索引表 |
| 测试证据 / 回归结果 | `docs/history/TESTLOG.md`（L1 一行 · L2 任务 · L3 里程碑） |
| 实现细节流水（某次改了什么、边界） | `docs/history/WORKLOG.md` |
| bug 原理 + 面试说法 | `docs/history/BUG_CASES.md` / `docs/interview/INTERVIEW.md` §4 |
| 命令怎么敲（构建 / 运行 / 看内存 / 临时探针 / git） | `docs/ops/COMMANDS.md` |
| 崩溃 / 卡死 / core | `docs/ops/CRASH_DUMP.md` + `docs/ops/COMMANDS.md` §11 |
| **对外交付 / 甲方评审 / 外场调试** | `docs/delivery/README.md`（总览 + 三个技术专题 + 外场排查手册 + 验收边界） |
| **终端怎么用 / 关掉多余的集成终端** | **`.clinerules/01-terminal.md`**（单 agent 单终端 · 命令自证结束 · 不留后台进程 · 存量清理）+ `docs/ops/COMMANDS.md` §13 |

行号会漂移：先 `grep -nE '^#{1,2} ' docs/HANDOFF.md` 拿行号，再定向读区间。

> 终端纪律是**硬要求**（用户 2026-12-03）：命令一律 `{ …; } > /tmp/x.log 2>&1; echo done` 再读日志，
> 不靠终端回显判断完成（本机 VS Code Remote 的 shell integration 会丢完成信号）。细则见 `.clinerules/01-terminal.md`。

## 三条硬要求（完整 12 条见 `.clinerules/00-handoff.md` 与 HANDOFF §2）

1. **执行类指令按字面执行**（用户 2026-12-09）：说"更新"就只更新、说"推送"就直接 `commit` + `push` 不先问；细则 `.clinerules/02-intent.md`。仍禁止 `push --force`、推 `main`。
2. **测试必须留痕**：改代码 / 改配置 → `docs/history/TESTLOG.md` 记一行；没记录 = 未验证。
3. **修完问题必须写「原因 + 解决措施」**：有原理含量的进 `docs/history/BUG_CASES.md`，全部进 `docs/interview/INTERVIEW.md` §4（现象 → 根因原理 → 解决措施 → 面试怎么讲）。

## 文档义务分级（2026-12-03 起：先判级，再动笔）

**L-A 内部/未入库试验** → 只写 TESTLOG L1 一行；
**L-B 新能力**（新模块 / 接口 / 构建目标）→ + `WORKLOG.md` 一条 + 模块 `README.md` 一节 + §1.9 一行；
**L-C 改基线**（入库改校准点 / 依赖闭包 / 进程结构 / 修 P0·P1 / 有原理含量的 bug）→ + §0 + §1.2 + 附录 B + STATUS。
判据与「不要写什么」见 `docs/HANDOFF.md` §2.10。

> 本文件**不存现状、不存实现细节**：现状唯一真源 = `docs/HANDOFF.md` §0，细节唯一真源 = `docs/history/WORKLOG.md`。
> Cline 自动加载入口 = `.clinerules/00-handoff.md`（跳读表 + 硬约束 12 条 + 收尾流程）。
