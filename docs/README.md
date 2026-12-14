# docs/ —— 文档总索引

> **先看这一页，再决定读哪篇。** 文档按「谁在用、什么时候用」分成 4 类，
> 根目录只放**每天都要碰的三篇**（接手 / 架构 / 现状），其余进子目录。
>
> 目录结构变了也不必慌：任何一篇文档开头的引用都指向新路径，链接全部可点。

## 1. 一屏导航（按场景找文档，不用记目录）

| 我想…… | 读这篇 | 在哪 |
| --- | --- | --- |
| **接手项目 / 换人 / 问"现在是什么状态、规矩是什么"** | [HANDOFF.md](HANDOFF.md)（唯一入口：事实卡 + 红线 + 操作规程） | 根 |
| 搞清**分层、数据流、内存/线程模型、怎么加一个节点** | [ARCHITECTURE.md](ARCHITECTURE.md) | 根 |
| 看**模块完成度、P0/P1 清单、哪些功能是假的** | [STATUS.md](STATUS.md) | 根 |
| **敲命令**：构建 / 运行 / 看内存 / 探针 / git / 崩溃 / 自启 | [ops/COMMANDS.md](ops/COMMANDS.md) | `ops/` |
| **用户说"更新" / "推送"时该怎么执行** | [../.clinerules/02-intent.md](../.clinerules/02-intent.md)（执行类指令按字面做 · "推送" = 授权，直接推不许再问） | `.clinerules/` |
| **终端怎么用 / 关掉多余的 VS Code 集成终端** | [../.clinerules/01-terminal.md](../.clinerules/01-terminal.md)（纪律）+ [ops/COMMANDS.md](ops/COMMANDS.md) §13（清理脚本与判据） | 仓库根 / `ops/` |
| **程序崩了 / 卡死 / 要抓 core 看变量** | [ops/CRASH_DUMP.md](ops/CRASH_DUMP.md) | `ops/` |
| 记测试结果 / 证明"已修复" / 查回归 | [history/TESTLOG.md](history/TESTLOG.md) | `history/` |
| 查**某次改动做了什么、边界在哪**（实现细节流水） | [history/WORKLOG.md](history/WORKLOG.md) | `history/` |
| 复盘某个 bug 为什么发生 / 面试怎么讲 | [history/BUG_CASES.md](history/BUG_CASES.md) | `history/` |
| 看**未来做什么**、三进程拆分、多链路设计、进程通信协议、叠加节点、AI 检测节点、rockit 媒体后端 | [design/ROADMAP.md](design/ROADMAP.md) · [design/DESIGN_MULTI_PIPELINE.md](design/DESIGN_MULTI_PIPELINE.md) · [design/DESIGN_PROCESS_SPLIT.md](design/DESIGN_PROCESS_SPLIT.md) · [design/DESIGN_IPC.md](design/DESIGN_IPC.md) · [design/DESIGN_OSD.md](design/DESIGN_OSD.md) · [design/DESIGN_AI.md](design/DESIGN_AI.md) · [design/DESIGN_ROCKIT_BACKEND.md](design/DESIGN_ROCKIT_BACKEND.md) | `design/` |
| 准备面试（怎么讲、内核问到哪、C 语言落点） | [interview/INTERVIEW.md](interview/INTERVIEW.md) | `interview/` |
| **对外交付 / 甲方评审 / 现场调试**（把项目当交付项目讲：总览 + 三条主线 + 排障手册 + 验收边界） | [delivery/README.md](delivery/README.md) | `delivery/` |
| 想弄清**哪个库带 MPP / 某个进程为什么不该加载视频栈** | [../src/README.md](../src/README.md)（库清单 + 依赖图）· [../scripts/tests/README.md](../scripts/tests/README.md) 的 T8 | 根 / `scripts/tests/` |
| 想看**代码之外**的目录怎么组织（脚本 / 依赖查找 / 配置 / 源码） | [../scripts/README.md](../scripts/README.md) · [../cmake/README.md](../cmake/README.md) · [../config/README.md](../config/README.md) · [../src/README.md](../src/README.md) | 仓库根各目录 |
| **改某个组件 / 节点 / 进程前想知道"这目录是干什么的"** | [../src/README.md](../src/README.md) **§9 目录索引**（34 份 README：目录 → README → 一句话职责） | 根 |

## 2. 目录结构与定位

```text
docs/
├── README.md              ← 本页：总索引（新文档先在这里登记）
├── HANDOFF.md             ← 【根】接手唯一入口：现状事实卡 / 红线 §2 / 任务→文件索引 §1.9
├── ARCHITECTURE.md        ← 【根】当前架构：分层、数据流、内存/线程模型、扩展方式
├── STATUS.md              ← 【根】当前现状：模块完成度表 + P0/P1 清单
│
├── ops/                   ← 运维与排障（要动手敲命令时来这）
│   ├── README.md
│   ├── COMMANDS.md        ← 分类命令手册（每条带作用 + 实测输出 + 踩坑表）§11 崩溃 §12 自启
│   └── CRASH_DUMP.md      ← 崩溃全链路：信号→handler→core、命名格式符、抓不到的原因
│
├── design/                ← 设计与规划（决定"以后怎么做"时来这，不描述现状）
│   ├── README.md
│   ├── ROADMAP.md         ← 功能路线图（H.264 / RGA / OSD / 录像 / 交叉编译 / OTA）
│   ├── DESIGN_MULTI_PIPELINE.md  ← 多链路配置 + 进程级资源上提（T5/T6/T7 已按此落地）
│   ├── DESIGN_PROCESS_SPLIT.md   ← 单进程 → 媒体/通信/升级 三进程（三个进程均已落地）
│   ├── DESIGN_UPGRADE.md         ← 应用级升级 evs_upgrade（A/B + 签名清单 + 自动回滚 + 单组件升级；解包/逐文件校验/systemctl 停起/帧率已落地，见 src/upgrade/README.md §6）
│   ├── DESIGN_OSD.md             ← 声明式叠加节点 module_osd（五类元素 + RGA 探针结论；S0–S6 全部落地并 enable，配置外置到 config/osd.json，PiP 走 RGA 两段式，S6 参数对象热更 + 关机回写）
│   ├── DESIGN_AI.md               ← AI 检测节点 module_ai（RKNN 2.3.0 + YOLOv8n；**P1 骨架 + P2 推理打通 + P3 画框/上报 + P4 前半（四路压测 / 故障隔离）已完成（2026-12-06）**，见其 §7 P0–P4）
│   ├── DESIGN_ROCKIT_BACKEND.md  ← 第二个媒体方案：rockit 后端（VI / VPSS / VGS / RGN / VENC，编译期切换 `make rockit` → `out-rockit/bin/evs_media_rockit`；**规划（未落地）**，S0–S7 分期见该文 §7）
│   └── DESIGN_IPC.md             ← 三进程通信：控制面 MQTT / 高频 UDP 或 shm 环 / 大块 fd 传递（设计稿，未落代码）
│
├── history/               ← 记录与证据（"发生过什么"时来这）
│   ├── README.md
│   ├── TESTLOG.md         ← 测试留痕：L1 一行 / L2 任务小节 / L3 里程碑
│   ├── WORKLOG.md         ← 实现细节流水（按时间正序，一条一个日期标题；L-B 起才写）
│   └── BUG_CASES.md       ← bug 原理档案（现象→位置→根因→修复→为何难发现→面试说法）
│
├── interview/             ← 输出型文档
│   ├── README.md
│   └── INTERVIEW.md       ← 面试问答手册（高频 20 · 核心 15 · 深入 46 + 内核边界 + C 落点）
│
└── delivery/              ← 交付视角（对外评审 / 现场运维，2026-12-07 新增）
    ├── README.md          ← 交付文档索引：按角色选读 + 口径纪律 + 维护触发条件
    ├── DELIVERY_OVERVIEW.md  ← 总览：背景 / 交付形态 / 指标对照 / 交付物 / 里程碑 / 七条差距
    ├── TOPIC_PIPELINE.md  ← 专题一：流水线节点优化（配置装配 · 零拷贝 · 可观测 · 库边界）
    ├── TOPIC_AI.md        ← 专题二：算法预处理与异步（RGA 直通 · 覆盖槽 · 抽帧 · 三层隔离）
    ├── TOPIC_UPGRADE.md   ← 专题三：升级进程优化（A/B 闭包 · 六步激活 · ABI 门禁 · 下载自愈）
    ├── FIELD_DEBUG.md     ← 外场调试：体检 8 步 + 九类判定树 + core 7 段 + 五个案例复盘
    └── ACCEPTANCE.md      ← 验收矩阵 / 实测对照 / 遗留风险分级 / 降级开关 / 交付清单
```

**分区判据（新增文档按这个对号入座）**：

| 子目录 | 放什么 | 判据 |
| --- | --- | --- |
| 根 | 入口 / 架构 / 现状 | 「**所有人每天都要看**」或「**只有一个权威版本**」 |
| `ops/` | 命令、排障流程、部署 | 内容主体是「**步骤 / 命令 / 判据**」，读者要立刻执行 |
| `design/` | 设计提案、路线图 | 内容主体是「**取舍 / 方案 / 排期**」，回答"为什么不那样做" |
| `history/` | 测试记录、bug 档案 | 内容**只追加不改写**（每条的日期与结论是证据，事后不能改） |
| `interview/` | 面试问答 | 面向**对外表达**，同一份事实换一种讲法 |
| `delivery/` | 交付总览、技术专题、现场排障、验收边界 | 读者是**外部**（甲方 / 评审 / 售后）；只写通用技术内容，不含涉密信息；数字必须有 TESTLOG 锚点 |

## 3. 建议阅读顺序

| 你的目标 | 顺序 |
| --- | --- |
| 只想跑起来 | [HANDOFF §0](HANDOFF.md)（事实卡）→ [ops/COMMANDS.md §1–§2](ops/COMMANDS.md) → `make && make run-media` |
| 要改代码 | [HANDOFF §2](HANDOFF.md)（红线，必须全读）→ [ARCHITECTURE](ARCHITECTURE.md) → [STATUS](STATUS.md) → [../src/README.md](../src/README.md)（源码分层与改动落点） |
| 要抓崩溃 | [ops/CRASH_DUMP.md](ops/CRASH_DUMP.md) → [ops/COMMANDS.md §11](ops/COMMANDS.md) → [history/BUG_CASES.md](history/BUG_CASES.md) B12/B13 |
| 要上线部署 | [ops/COMMANDS.md §12](ops/COMMANDS.md)（systemd）→ [ops/CRASH_DUMP.md](ops/CRASH_DUMP.md) §5（`LimitCORE`） |
| 要面试 | [interview/INTERVIEW.md](interview/INTERVIEW.md) §0 三段话 → §9 速查表 → [history/BUG_CASES.md](history/BUG_CASES.md) 挑 3 个案例 |
| 要交付 / 评审 / 现场接手 | [delivery/README.md](delivery/README.md)（按角色选读）→ [delivery/DELIVERY_OVERVIEW.md](delivery/DELIVERY_OVERVIEW.md) → 对应专题 → [delivery/ACCEPTANCE.md](delivery/ACCEPTANCE.md) §4 缺口 |

## 4. 维护规则（改文档前必读）

1. **单一权威**：同一事实只在一处详写，其余地方给一句话 + 链接。
   例：规矩只在 [HANDOFF §2](HANDOFF.md)，命令只在 [ops/COMMANDS.md](ops/COMMANDS.md)。
2. **新增文档**：先按 §2 判据选目录，再在**本页 §1 表格**登记一行，否则等于没写。
3. **移动 / 改名**：必须同时改所有引用（`grep -rn '<旧名>' docs README.md AGENTS.md .clinerules scripts src`），
   并跑一次链接体检：`python3 - <<'PY'` 自检所有相对链接（见 [ops/COMMANDS.md §8](ops/COMMANDS.md)）。
4. **history/ 只追加**：`TESTLOG.md` 与 `BUG_CASES.md` 的既有条目不得回改结论；新结论另起一条并注明日期。
5. **先判级再动笔**：改动的文档义务按 [HANDOFF §2.10](HANDOFF.md) 分 **L-A（只写 TESTLOG 一行）/ L-B（+ WORKLOG 一条 + 模块 README + §1.9 一行）/ L-C（+ §0 + §1.2 + 附录 B + STATUS）**；未进 CMake、未接总线的一律按 L-A 处理。
6. **行号会漂移**：读大文件前先 `grep -nE '^#{1,2} ' <文件>` 拿章节行号，再定向读区间。
