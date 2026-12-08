# 交付文档集（对外评审 / 甲方交付 / 现场运维）

> 这套文档解决什么问题：把仓库里"做了什么、做到什么程度、怎么验收、出问题怎么查"
> 整理成**不依赖内部交接文档**就能读懂的四类材料：总览 · 三个技术专题 · 外场排查手册 · 验收边界。
> 面向：甲方/评审、系统集成方、现场运维、新加入的工程师。
>
> 内部文档分工不变，**本目录不复制它们**，只做"交付视角的重组 + 指向"：
> 现状 → [`../HANDOFF.md` §0](../HANDOFF.md)；
> 测试证据 → [`../history/TESTLOG.md`](../history/TESTLOG.md)；
> 故障原理 → [`../history/BUG_CASES.md`](../history/BUG_CASES.md)；
> 缺口清单 → [`../STATUS.md`](../STATUS.md)；架构细节 → [`../ARCHITECTURE.md`](../ARCHITECTURE.md)。

## 1. 读哪篇（按角色）

| 角色 / 场景 | 读什么 | 时长 |
| --- | --- | --- |
| 甲方 / 评审：做了什么、做到什么程度 | 本文 + [`DELIVERY_OVERVIEW.md`](DELIVERY_OVERVIEW.md) | 30 min |
| 技术评审：三个专项怎么实现 | [`TOPIC_PIPELINE.md`](TOPIC_PIPELINE.md) → [`TOPIC_AI.md`](TOPIC_AI.md) → [`TOPIC_UPGRADE.md`](TOPIC_UPGRADE.md) | 各 20 min |
| 验收 / 质量：证据够不够 | [`ACCEPTANCE.md`](ACCEPTANCE.md) + 现场实跑 `make test` | 20 min |
| 现场 / 售后：设备出问题 | [`FIELD_DEBUG.md`](FIELD_DEBUG.md)（先 §1 体检 8 步、§2 判定树） | 10 min 起 |
| 新工程师接手 | 本文 → `../HANDOFF.md` §0 → `../ARCHITECTURE.md` | 3 h |
| 面试 / 简历口径 | `../interview/INTERVIEW.md`（§4 已把本目录技术点全覆盖成问答） | — |

## 2. 目录

| 文件 | 一句话 |
| --- | --- |
| `DELIVERY_OVERVIEW.md` | 项目背景、交付形态、指标对照表、交付物清单、里程碑与差距 |
| `TOPIC_PIPELINE.md` | 专题一：流水线节点优化（配置驱动装配 / 零开销透传 / 零拷贝边界 / 耗时可观测 / 库边界瘦身） |
| `TOPIC_AI.md` | 专题二：算法预处理与异步处理（RGA 直通 / 单引擎覆盖槽 / deadline 抽帧 / int8 后处理 / 三层故障隔离） |
| `TOPIC_UPGRADE.md` | 专题三：升级进程优化（A/B 组件闭包 / 六步激活 / ABI 门禁 / 下载自愈 / 幂等判重） |
| `FIELD_DEBUG.md` | 外场调试：体检 8 步 + 九类故障判定树 + core 抓不到怎么查 + 五个真实案例复盘 |
| `ACCEPTANCE.md` | 验收矩阵（14 套脚本 / ~1124 断言）、指标实测对照、遗留风险、降级开关一览 |

## 3. 口径纪律（写这类文档的红线）

1. **每个数字都要落到证据**：表格里的数一律注明 `TESTLOG §x` / `BUG_CASES §x` / 具体命令；
   没有实测的写"**未实测**"，不许写成"已完成"。
2. **不把未来计划写进现状**：分期还没做的集中放 [`ACCEPTANCE.md`](ACCEPTANCE.md) §4，
   专题正文只写已落地且实测过的东西。
3. **不与内部文档打架**：与 `HANDOFF` / `STATUS` / `TESTLOG` 冲突时以它们为准，并回来改本目录。
4. **涉密与合规**：本目录只写通用技术内容（SoC 型号、开源组件、自研机制、实测数字、故障现象），
   **不含**甲方型号、合同指标、现场拓扑、人员与地域信息。对外发送前按此再裁一刀。
5. **平台口径**统一写"**RK3588S（8 核，本机即板端，原生 aarch64 编译）**"，
   实测机型与依赖版本见 [`DELIVERY_OVERVIEW.md`](DELIVERY_OVERVIEW.md) §3 脚注；
   不要写成"RK3588 系列通用承诺"。AI 相关能力默认 `BUILD_AI_RKNN=OFF`，是**可选能力**而非默认交付项。

## 4. 维护（什么时候必须回来改）

| 变更 | 要改哪里 |
| --- | --- |
| 新增/删除验收脚本，或断言总数变化 | `ACCEPTANCE.md` §1 + `DELIVERY_OVERVIEW.md` §3 |
| 专题对应模块改了关键设计 | 对应 `TOPIC_*.md` 的「设计」与「边界」两节 |
| 出现新的外场故障形态 | `FIELD_DEBUG.md` §2 判定树 + §4 案例（同时按纪律写 `BUG_CASES.md`） |
| 交付范围变化（新增/砍掉能力） | `DELIVERY_OVERVIEW.md` §2/§6 + `ACCEPTANCE.md` §4 |
| 只修 bug、不改设计 | 只在 `FIELD_DEBUG.md` §4 加一行案例（其余不动） |

[返回文档总索引](../README.md) · [接手入口](../HANDOFF.md)
