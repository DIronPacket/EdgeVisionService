# 专题三：升级进程优化

> 交付视角：现场设备怎么"不拆机、不停太久、升坏能回滚"，以及为什么升级是个**状态机 + 磁盘事务**问题，
> 不是一个"下载并覆盖文件"的动作。代码 `src/upgrade/`（8 文件）+ `src/main/upgrade/upgrade_service.cpp`
> + `scripts/deploy/install.sh`；设计 `../design/DESIGN_UPGRADE.md`；
> 用法 `../../src/upgrade/README.md` §6/§7；证据 `../history/TESTLOG.md` §5.51–§5.62；
> 原理 `../history/BUG_CASES.md` §2.29–§2.38。

## 1. 现场痛点（决定设计的三条约束）

| 痛点 | 事故形态 |
| --- | --- |
| 现场几百上千台，不能拆机、不能返厂 | 必须远程可升级，且**必须能远程回滚** |
| 现场随时可能断电 | 落盘必须原子：断电最多丢"正在写的那一个分片/文件"，不能丢"整个版本" |
| "只换一个进程"是刚需 | 整包一起换风险高；但"只换一半"是最难查的故障（新 comm 起得来，老 media 一调新符号才 `-ENOSYS` → 表现为"升级成功但不出图"） |

**分层选择**：bootloader 级 / 分区级 / **应用层**。首期只做应用层 —— 板端自己能完成、
不依赖恢复模式、不需要改分区表；代价是"内核/驱动升级"不在范围内（与交付边界一致，见 `ACCEPTANCE.md` §4）。

## 2. 部署形态：组件闭包 + 两条相对指针

```
<install-root>/
├── releases/<ver>/
│   ├── media/{bin,lib}      ← 8 个 .so（自研闭包）
│   ├── comm/{bin,lib}       ← 2 个
│   ├── upgrade/{bin,lib}    ← 3 个
│   └── …/version.json、…/abi.json
├── current  → releases/<ver>     ← 原子换它 = 三进程下次启动即新版本
└── previous → releases/<ver>     ← 出厂预置 = current（第一次升级就有回滚点）
数据根 /data/edgevision/{crash,config,state,ota,download,logs,run}
```

| 设计 | 为什么 |
| --- | --- |
| 用 `readelf -d` **递归算闭包** | 只装自研 `.so`，第三方库仍留 `install/<平台>/lib` 当平台基线；实测 media 8 / comm 2 / upgrade 3 = **59 MB** |
| `current`/`previous` 是**相对**符号链接 + `mv -T` | 相对链接换 install-root 不会失效；`mv -T` 是原子的，进程要么看到老目录、要么看到新目录 |
| unit 的 `ExecStart` 指 `current/<组件>/bin` | 进程**必须**经过 `current`，否则切链无效（这是 B29 的第一根因：`ExecStart` 渲染成了仓库源码目录） |
| `out/lib` 从 `LD_LIBRARY_PATH` 移除 | 否则残留旧构建会盖住 release 库，切链后行为不变，排查极费时 |
| 数据根统一 `/data/edgevision` | 升级状态、下载缓存、录像、崩溃报告同根，权限与备份只处理一处 |

## 3. 状态机：六步激活，顺序不可交换

```
IDLE → CHECKING → DOWNLOADING → VERIFYING → STAGING → ACTIVATING → HEALTH_CHECKING → COMMITTED
                                                 │            │              │
                                                 └─ 失败 ─────┴─ 失败 ───────┴─ 不健康 → ROLLING_BACK → FAILED
```

**ACTIVATING 的六步（每一步失败都定义了"回哪去"）**

| # | 动作 | 失败处理 | 为什么不能换顺序 |
| --- | --- | --- | --- |
| ① | 逆序停服务（comm → media） | 直接放弃，**不切链** | 切了链但进程没停 = "链指向新版、进程还是旧版"的半死状态，比升级失败更难收拾 |
| ② | 一次 `rename` 切链 | 把服务按原样起回 | 切链是单点原子动作，放在停服之后、起服之前，窗口最小 |
| ③ | 正序起服务 | 触发回滚（回滚自带"控制不了服务就不切链"防护） | 起不来必须回到 previous，不能留在"新链 + 起不来" |
| ④ | 健康检查（TCP 探活 + `ffprobe` 算帧率） | 回滚 | "进程活着"≠"在出帧"，必须验业务面 |
| ⑤ | 清理旧版本（保 current/previous + 最近 N 个） | 非致命，下次启动重试 | 清理失败不能把已成功的升级判失败 |
| ⑥ | `systemctl restart --no-block` 重启自身 | — | 阻塞式 restart 会与自己互相等到超时（自锁） |

`--apply --dry-run` 打印**完整计划**且不落盘、不停服 —— 现场先看计划再执行，是这条流程的基本操作。

## 4. 包与清单：签什么、验什么

```
payload.tar.gz（或裸 tar）
├── manifest.json      version / hw / abi / files[]（path,size,sha256,mode）/ payload_sha256 / kind / component / abi_stamp / requires[] / component_version
├── manifest.sig       Ed25519 签名（对 manifest.json 原文）
└── <组件>/{bin,lib}
```

| 关卡 | 做法 | 失败码 |
| --- | --- | --- |
| 验签 | OpenSSL `pkeyutl -sign -rawin`（**不预哈希**，与签名侧口径一致）；启动打印 OpenSSL 版本 | `E_SIGN` |
| 兼容性 | `hw` / `abi` / 防降级 / `min_from` | `E_COMPAT` / `E_DOWNGRADE` |
| 解包 | `tar -xf`（GNU tar 自动识别压缩）→ 若内含 `payload.tar.gz` 就地再解一层 → **拒绝一切非普通文件**（符号链接/设备/FIFO）→ 逐文件 + 逐目录 `fsync` → `rename` 到 `.staging/<ver>` | `E_APPLY` / `E_SPACE` |
| 逐文件校验 | `files[]` 每条：存在 + 普通文件 + **sha256 + mode** 一致（不一致先 `chmod` 再验）+ **白名单**（不许有清单外文件） | `E_HASH` / `E_SCHEMA` |
| 晋升 | `.staging/<ver>` → `releases/<ver>`，同一文件系统 `rename` | `E_APPLY` |

## 5. 单组件升级 + 三道切链前门禁（本专题最有含量的一段）

**问题**：整包升级要重启三个进程、传 59 MB；现场常常只想换一个组件。
但"只换一半"会产生**最隐蔽的故障** —— 新组件能起来，老组件调到新符号才失败。

**组合式 release**：`.staging/<ver>` 只带本组件，`rename` 进 `releases/<ver>/<comp>`；
**其余组件从上一版硬链接克隆**（同 inode 省空间、删旧版不会悬空 —— 软链接会），
`version.json` 记每个组件来源（`package` / `hardlink` / `absent`）。

**abi_stamp（戳）= `sha256(component | proto_ver | libs | non_elf | exports_sha256 | headers_sha256)`**

| 决策 | 做法 | 理由 |
| --- | --- | --- |
| 自己解析 ELF | 只读解析 ELF64-LE 的 `DT_NEEDED` 与 `.dynsym` 导出符号 | ① 板端不一定有 binutils；② `nm -D` 输出格式会随版本漂移，而它是**哈希输入**；③ 不 `dlopen`（验证手段不能污染正在跑升级的进程） |
| **公开头也进哈希** | `component_abi_inputs()` 显式列"哪个头目录进哈希" | 只比导出符号会漏掉"结构体加字段但符号名没变"这类破坏 |
| **不自动扫 `src/`** | 显式列表 | 一次无关注释改动就改戳 → 正常升级被判 `E_ABI` |

**三道门禁（全部在切链之前）**：

| 门禁 | 判定 | 失败码 |
| --- | --- | --- |
| `CheckOwnAbiStamp` | 清单声明的戳 ?= 装好的 `<comp>/abi.json` | `E_ABI` |
| `CheckAbiRequirements` | `requires[]` ?= 设备上各组件戳（`abi.require_stamp=true` 时缺 `abi.json` 也拒） | `E_ABI` |
| `CheckClosure` | `DT_NEEDED` 命中 `own_lib_prefixes` 的，必须在本 release 任一 `<comp>/lib/` 或 `platform_lib_dirs` 里（**系统库不判**） | `E_DEPS` |

> 补一条工程教训：`PromoteComponentStaged` 原先**先 `rename`（消耗暂存区）再校验**，
> 于是失败重试反而报"暂存目录不存在"，把真因（previous 缺组件）盖住了。
> 现在**所有前置条件前移到动盘之前**（`BUG_CASES` §2.31）。

## 6. 下载层：四个"机制短板"硬化（不是加防护层）

| 症状 | 根因 | 现在的做法 |
| --- | --- | --- |
| `evt/progress.percent` **恒 0** | `curl -sS` 关掉输出 + `waitpid(…,0)` 阻塞 = 中间没有任何观测点 | `waitpid(WNOHANG)` + 每 **200 ms** `stat(.part).st_size` → 回调 `done_bytes` → 换算百分比；**两级节流 + 上限 99**（100 留给校验通过）；**不解析 `curl --progress-bar`**（终端控制序列、格式随版本漂） |
| 父进程被杀，**curl 变孤儿继续下完** | 子进程没有"父死子死"机制 | `fork` 后 `execvp` 前 `prctl(PR_SET_PDEATHSIG, SIGKILL)`；`.part` 原地保留当续传点 |
| `.part` 一旦被污染就**永久 `E_HASH`** | `-C -` 只按**偏移**续，不校验"这 N 字节是不是同一个版本"；校验失败**不删** `.part` → 毒化自持（每次重试都拿同一个毒文件续） | 「下载 + 校验」最多**两轮**：失败删包 + 删 `.part` 整包重下（只允许一次） |
| 远端不支持 Range → **永久 `E_NET`** | curl 报 33，而重试不改变"文件还在"这个前提 | `FetchHttpOnce` 遇 **33** 删 `.part`、递归一次全量下载（开关 `allow_range_restart` 防无限递归）；`MapCurlExit` 补 `case 33` 文案 |

实测：`percent 0 5 10 … 99` 每 200 ms 一条且 0 只发一次；预置 40% 的毒 `.part` → 首条进度 `percent:39` →丢弃重下 → 通过；
`kill -9` 后 `pgrep curl` 归零；Range 不支持场景 **rc=2 → rc=0**（§5.58）。

## 7. 幂等与判重：同一份二进制不许"每次都是新版本"

| 层次 | 机制 | 踩过的坑 |
| --- | --- | --- |
| 组件版本 | `.versions` 一组件一行（`media=1.00.00`，**不带构建戳**）→ `manifest.component_version` → `<comp>/abi.json.version`（**不进戳哈希**） | 带了构建戳就永远"有新版本"（`BUG_CASES` §2.38） |
| 整包版本 | 构建戳由**编译**生成（`.build_stamp`，只有产物 mtime 变新才刷新） | `$(shell date)` 在 make 解析时求值 = 每次打包一个新版本 → 下载 8.4 MB、切链、重启，跑起来字节完全一样 |
| 设备侧判定 | `CheckManifest` **在整包 `cmp` 之前**先比组件版本：`==` → `E_DOWNGRADE` + "组件版本未变" → **幂等收尾**（不下载不切链）；`<` → 拒绝；读不到（老包）→ 跳过判重 | 实测命中后 `duration_ms=18`、零下载、不切链（§5.60） |
| 增量写回 | `make package ONLY=… COMP_VERSIONS="media=1.00.01"` 用 **awk 合并**写回 | 曾用 `>` 全量覆盖 → 另两个组件版本**静默消失**、判重退化成"每次都重下"（§2.37） |

## 8. 远程命令通道：四条命令 + 终态语义

`evs_upgrade` 常驻时自己订阅 `evs/v1/upgrade/cmd/#`（**不依赖** `evs_comm`），所以远程升级 = 往 broker 发一条 JSON。

| 命令 | 语义 | 结束后的 phase |
| --- | --- | --- |
| `check` | 只读：拉清单 + 验签 + 比版本/hw/abi（组件包还做 ABI 预检） | **IDLE**（并补发 `evt/done`） |
| `download` | 只下载 + 校验，不切换（预取） | **IDLE** |
| `apply` | 下载 → 校验 → 解包 → 晋升 → 门禁 → 停起 → 健康检查 | COMMITTED / FAILED（回滚后） |
| `rollback` | 切回 `previous` | FAILED（`rolled_back=true`） |

**两条用事故换来的规则**：

1. **"动作完成"有两个观测面**：`Log()` 是本进程视角（journal），`PublishDone/Failed` 才是协议视角（云端唯一返回通道）。
   只做前者 → 云端卡满超时（`BUG_CASES` §2.34）。
2. **`check`/`download` 收尾必须回 `IDLE`**：否则 `Busy()` 把"停在 CHECKING"当成"升级在跑"，
   后续每条命令（含 `apply`）全被 `E_BUSY` 拒（§2.32）。

## 9. 实测

| 项 | 数值 | 证据 |
| --- | --- | --- |
| T7 断言 | **264 项全 PASS**（单元 + CLI，含假 `systemctl` 验停起顺序与失败反补） | §5.52 / §5.58 |
| 组件闭包体积 | media 8 个 .so / comm 2 / upgrade 3 = **59 MB**；三二进制在"只有闭包 + 平台库"下 `ldd` 无 `not found` | §5.51 |
| 沙箱演练 | `full` / `single <组件>` / `check` / `rollback` / `status` 全跑通；`layout` 三组件各出 `abi.json` | §5.51 / §5.52 |
| 判重 | 组件版本不变 → `duration_ms=18`、零下载、不切链；+1 → 正常下载切链 | §5.60 |
| 下载自愈 | 毒化 `.part` / `kill -9` / 不支持 Range 三场景全过 | §5.58 |
| 远程命令 | `check`→`download`→`apply` 端到端（MQTT）`rc=0`，终态事件齐全 | §5.53 |

## 10. 边界（已在 `ACCEPTANCE.md` §4 立项）

| 项 | 现状 | 影响 |
| --- | --- | --- |
| 配置外置到 `data_root/config` | 未做：`install.sh install` 只建目录，unit 仍读仓库 `config/*.json` | 现场改配置要动发布目录；列产品化项 |
| 真实 `/opt/edgevision` 安装 | 未跑（需 root；本轮只在 `--install-root /tmp/...` 验证布局） | 属交付实施动作，脚本已就绪 |
| 掉电轮转恢复 | 未做：`state` 停在 `ACTIVATING` / `HEALTH_CHECKING` 时需人工判定 | `evs-rollback.service` + `--status` 可手工回滚 |
| 崩溃归因 | `crash_handler` 无 `dladdr` 与 `/proc/self/maps` 快照 | 共享 `.so` 崩溃定位不到模块（`docs/ops/CRASH_DUMP.md`） |
| 跨机 ABI 戳 | 只在 aarch64 上算过 | x86 发布机算戳 / 板端验戳未实测 |
| `abi.require_stamp=true` | 存量布局无 `abi.json` 会被一律拒 | 上线前先重新 `layout` 一次 |
| 协议语义兼容 | 不判：`proto_ver` 只是被哈希的整数 | 依赖发布纪律（改协议必改它） |

## 11. 汇报口径（可直接照读）

**30 秒**："升级做成了应用层 A/B：产物按组件闭包装进 `releases/<版本>`，切一个 `current` 符号链接就完成换版，
`previous` 出厂就指向当前版本，所以第一次升级就有回滚点。激活是六步固定顺序 ——
逆序停、一次 rename 切链、正序起、健康检查真算帧率、清旧版、最后重启自己；
任何一步失败都回滚，停服失败就干脆不切链，绝不留下'链是新版、进程是旧版'的半死状态。"

**3 分钟**：补三块 —— ① **单组件升级**：只 rename 本组件，其余组件从上一版**硬链接**克隆（同 inode 省空间、删旧版不悬空），
并用 ABI 戳 + 依赖闭包三道门禁拦住"只换一半"；② **下载自愈**：进度靠 200 ms 轮询 `.part`（不解析 curl 进度条）、
子进程带父死子死、毒化的 `.part` 会整包重下、不支持 Range 会自动退全量；
③ **幂等**：组件版本不带构建戳、构建戳由编译生成（产物不变戳就不变），同版本判重在 18 ms 内零下载收尾。

**会被追问的 4 个问题**：

| 问题 | 回答落点 |
| --- | --- |
| 断电会不会变砖？ | 应用层升级：切链是单次 `rename`，落盘是 `.tmp` + `fsync` + `rename`，断电最多丢"正在写的那一个文件和分片"，`current` 要么指旧要么指新。**掉电轮转恢复（停在 ACTIVATING 的自愈）还没做**，需人工 `--rollback` |
| 为什么不用 rsync / 直接覆盖？ | 覆盖没有原子性，也没有回滚点；A/B 目录 + 相对指针是行业通行的最小实现，且不依赖额外服务 |
| ABI 戳为什么自己解析 ELF？ | 板端不一定有 binutils；`nm -D` 的输出格式会漂移而它是哈希输入；也不能 `dlopen`（验证手段不能污染正在升级的进程） |
| 怎么保证"升级成功"不是假成功？ | 三件事：健康检查用 `ffprobe -count_frames` **真算帧率**（不是只看端口通）；失败自动回滚并上报 `evt/failed`；`--status` 落盘可查 `phase` / `current` / `previous` |

[返回交付文档索引](README.md) · 现场问题 → [`FIELD_DEBUG.md`](FIELD_DEBUG.md)

