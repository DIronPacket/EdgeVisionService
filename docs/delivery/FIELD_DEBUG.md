# 外场调试与问题排查手册

> 交付视角：设备到了现场，**没有编译环境、没有调试器、可能没有网络回传**，怎么在 10 分钟内判断
> "是哪一层坏了"，并把证据带回来。
> 用法：先 §1 体检 → 按现象查 §2 判定树 → 要深度分析走 §3 → 想看别人踩过的坑看 §4。
> 详细命令 → `../ops/COMMANDS.md`；core 全流程 → `../ops/CRASH_DUMP.md`；
> 每个现象背后的原理 → `../history/BUG_CASES.md`。

## 0. 三条原则（比任何命令都重要）

1. **先证伪，再定位**：多数"AI 慢 / 叠加卡"的指控是错的。**先关能力复测**（`ai.enable=false`、
   `EVS_MEDIA_COMM=0`），5 秒内二分掉一半假设，不要带着假设去看代码。
2. **先保全证据，再动手修**：崩溃报告、core、`state/`、日志、配置，先打包（§6），再考虑重启/回滚。
   现场最常见的损失是"重启一次，现场没了"。
3. **先降级保业务，再定位根因**：视频连续性是第一位。AI 挂了关 AI、OSD 配置非法会自动整体拒（透传）、
   升级失败就回滚 —— 这些动作**都不需要重编、不需要长时间停机**。

## 1. 到现场先做的 8 步（10 分钟体检）

```bash
# ① 服务与自启
systemctl list-units 'evs*' --no-pager; systemctl status evs.target --no-pager
# ② 端口：8550 = RTSP，1883 = MQTT broker
ss -lntp | grep -E ':(8550|1883)\b'
# ③ 最近日志（先看时间戳是否连续、有没有反复 Started）
journalctl -u evs-media -n 120 --no-pager
# ④ 链路是否真起来了 + 节点耗时报表
grep -E '条链路已启动|\[print0\]' /data/edgevision/logs/media.log | tail -5
# ⑤ 资源：内存 / 线程 / fd
free -m; ps -o pid,rss,vsz,nlwp,etime,comm -C evs_media,evs_comm,evs_upgrade
# ⑥ 落盘：录像目录可写、剩余空间
df -h /data/edgevision; ls -l /data/edgevision/recordings | tail -3
# ⑦ 升级状态（phase / current / previous 三者必须自洽）
./evs_upgrade --status
# ⑧ 内核侧：RGA / MPP / NPU 的报错只在这里
dmesg | tail -40
```

| 步 | 判据 | 异常指向 |
| --- | --- | --- |
| ① | `evs.target` active，四个业务 unit 都 `active (running)` | 有 `activating`/`failed` → §2.8 |
| ② | 8550 与 1883 都在 LISTEN | 缺 8550 → §2.1；缺 1883 → §2.7（`evs-comm` 会指数退避重试，媒体不受影响） |
| ③ | 日志时间连续、无反复 `Started` | 反复 `Started` = 崩溃循环，看 `/data/edgevision/crash/` |
| ④ | 出现 `条链路已启动` 与周期 `[print0]` 报表 | 报表消失 = 链路卡死（§2.4） |
| ⑤ | `rss` 平稳（4 路约 170 MB 量级）、`nlwp` 约 30、`etime` 不重置 | RSS/线程单调涨 → 泄漏（§2.8） |
| ⑥ | `df` 有余量（录像水位默认 512 MB / 内存 20%） | 满 → 录像告警刷屏（§2.4） |
| ⑦ | `phase=IDLE/COMMITTED`，`current`/`previous` 都是有效目录 | 停在 `ACTIVATING` → §2.6 |
| ⑧ | 无 `Failed to map attachment` / `rga_mm_map_dma_buffer` | 有 → §2.3（RGA 映射失败） |

> **一条自证**：`make info` 打印当前 `EVS_PROCESS` 与 `BUILD_AI_RKNN`。现场怀疑"编出来的不是这个版本"时，
> 这条命令比任何猜测都快 —— "画面没有框"的头号原因就是构建根本没带 NPU 通路。

## 2. 九类高频故障判定树

### 2.1 完全不出图（播放器连不上）

```
现象：ffplay 报 Connection refused / 404
├─ ss 无 8550            → media 没起 / 已崩 → systemctl status + journalctl 前 80 行
├─ 有 8550 但无流        → 启动日志有没有 "N 条链路已启动"
│   ├─ "0 条"            → 配置解析失败（[configmgr] 报错带字段路径）→ node.json 语法/类型
│   └─ 某链启动失败      → [vi0] 打开失败 / 工厂返回 nullptr → §2.2
└─ 有流但拉不到          → 端口/app/stream 与实际不符（live/ch0 必须与配置一致）
```
**档案**：§2.5（工厂返回 nullptr 未判空）、§2.4（`atomic running_` 未初始化 → 线程根本不起）

### 2.2 某一路没流 / 黑屏

```
├─ 该路是 mp4 素材       → 播到文件尾不重播（已知限制，待 T7b）；换素材或重启该链
├─ 该路是相机           → [vi0] 打开失败：设备被占用 / 无权限 / 分辨率不支持
├─ 分辨率或 fps 与素材不符 → 播放端加速/抖动或花屏（BUG_CASES §2.9）
└─ 换机/换目录之后       → 看 [configmgr] 打印的 resolved 路径是否真实存在
```
> 相对路径规则：`vi.src` 的 `file:` 部分与 `ai.model` **按主配置文件目录解析**（与 `include` 同规则），
> 日志打印解析结果；`record.dir` **不解析**（保持相对 cwd，避免录像写进 `config/`）。

### 2.3 花屏 / 绿斑 / 色块

```
├─ 只有 1080p 那路、下半屏约一半绿 → 池块上的 FrameBuffer 视图被别的链路改写（沿用过期 stride）
├─ 所有路 UV 段脏（Y 正常）        → UV 偏移按池块分辨率算，拷到了内存残影
├─ dmesg 有 RGA 映射失败           → 参数/缓冲尺寸不匹配（wstride 单位错、目标超出落笔区）
└─ 降 fps 后缓解                   → 竞态类（采集与下游共用同一视图）
```
**档案**：§2.6（UV 偏移）、§2.7（视图被改写）、§2.40（`wstride` 是像素不是字节）、§2.41（画布 vs 落笔区）
**现场动作**：先用 `format=nv12` 录一段原始帧，确认"是编码后坏"还是"进编码前就坏"。

### 2.4 帧率掉 / 越跑越卡 / 报表消失

```
├─ 节点合计没涨、实测 fps 掉   → 采集侧（DQBUF 阻塞、素材帧率本来就低）
├─ 某节点耗时突增（rtsp0 7→26 ms）→ 该节点毛刺（MPP 重试 / 软解抢核）：先量基线再判归属
├─ 首尾跨度 ≫ 帧节拍 + 末端耗时 → 下游跟不上、队列丢帧（drop-oldest）
├─ 报表彻底不再出现             → 链路卡死：怀疑池块被抽干（失败分支漏 release）
└─ RSS / 线程数持续增长          → 泄漏：池块 / NPU 输出 / 槽位对象
```
**判据**：**只看"节点合计"** 对 33.33 ms 比；跨度含节流睡眠，天然更大（`TOPIC_PIPELINE.md` §5）。
**档案**：§2.3（漏 release → 池子抽干 → 静默停摆）、§2.17（磁盘不足时按帧重试刷屏）

### 2.5 有画面没检测框（AI 专项，按序查 4 步）

```
① 构建有没有 NPU 通路 → 日志 "[ai0] AiEngine 初始化失败: 本构建未启用 RKNN"
                        → make info | grep BUILD_AI_RKNN 必须 ON（且必须 reconfigure）
② 模型文件在不在       → "[ai0] AiEngine 初始化失败: 模型文件读不到或为空: <路径>"
③ 是不是在看 ch0       → 只有 ch0 插了 ai 节点；ch1~ch3 永远不会有框
④ 真的画了吗           → "[ai0] draw=N 帧"：N=0 且模型正常 = 画面里没人（class_filter=[0]）
```
**档案**：§2.40 / §2.41；`../../src/pipeline/module_ai/README.md` §5.1
**注意**：`ai` 节点任何前置条件缺失都**只降级、不报错**（刻意的：AI 挂了不能拖死视频），
所以"没框"永远先看 `[ai0]` 那几行，而不是去看画面。

### 2.6 升级失败 / 升级后异常

```
├─ evs_upgrade --status
│   ├─ phase 停在 ACTIVATING         → 停服失败（不切链，业务仍在旧版）→ systemctl is-active 各 unit
│   ├─ FAILED 且 rolled_back=true    → 已是旧版；取 evt/failed 的 code 定位
│   └─ current 变了但行为没变         → 进程没经过 current（ExecStart 指向仓库目录）或 LD_LIBRARY_PATH 混入 out/lib
├─ 错误码
│   ├─ E_SIGN / E_HASH     → 包被改过 / 下坏了（毒化 .part 会自动整包重下一次）
│   ├─ E_ABI / E_DEPS      → "只换一半"：ABI 戳或依赖闭包不匹配（先确认 previous 里组件齐全）
│   ├─ E_BUSY              → 上一条 check/download 没回 IDLE（旧版 bug）→ 重启升级进程
│   └─ E_DOWNGRADE         → 组件版本未变（幂等收尾，不是故障）
└─ 升级"成功"但不出图          → 典型"只换一半"：新 comm + 老 media（§2.29）
```
**档案**：§2.29（A/B 空转三根因）、§2.31（暂存区先消耗后校验）、§2.32（`check` 卡 CHECKING）、§2.34（终态没上报）

### 2.7 MQTT 命令不通 / 上报收不到

```
├─ 1883 没监听           → broker 没起（evs-comm 指数退避重试，媒体不受影响）
├─ 在听但外部连不上       → config/mosquitto.conf 少了 "listener 1883 0.0.0.0"（默认只听 127.0.0.1）
├─ 通道状态 error        → [comm] 日志看第 N 次重连；broker 起来后应自动恢复
├─ 命令发出无回执        → seq=0 = "不要求回执"（静默是设计），换 seq>=1 再试
└─ 有画面无上报          → report 只在"变化或超 min_interval"时发；先确认 AI 真的出了检测结果
```
**档案**：§2.19（重连写在接收线程里 → 启动期失败没有重连者）、§2.28（`seq=0` 仍回执）

### 2.8 进程反复重启 / 崩溃

```
├─ systemctl status 看 NRestarts 与最后一次退出码
├─ /data/edgevision/crash/crash_<app>_<pid>_<epoch>_sig<N>.log → 程序/signal/故障地址/pc sp lr fp/调用栈
├─ 有没有 core → 没有就按 §3 的 7 段链路逐段查（本机 RLIMIT_CORE 默认就是 0）
└─ RSS/线程单调涨之后崩 → 先按泄漏处理（池块 / NPU 输出配对 / 槽位对象）
```
**档案**：§2.12（handler 执行期信号被屏蔽 → 内核不落 core）、§2.13（符号内偏移 vs 模块内偏移）

### 2.9 录像文件不可播

```
├─ ffprobe 报"无参数集" → es 段缺 VPS/SPS/PPS（旧版 bug，现在段首强制补）
├─ 0 帧 / frames=0 段   → 收口未校验帧数（旧版）；现在会连 sidecar 一起删
├─ .tmp 残留            → 断电/异常退出；正常收口是 .tmp → fsync → rename
└─ 只有 .nv12 能播？     → 那是原始帧，用 ffmpeg -f rawvideo -pixel_format nv12 播放，参数看同名 .json
```
**档案**：§2.16（把"落盘成功"当"产物可用"）、§2.18（秒级 `mtime` + 不稳定排序 → 删错段）

## 3. 崩溃与卡死：先解决"为什么没有 core"

**两条产物**：`crash_*.log`（文本报告，一定有）+ `core*`（内存镜像，要内核配合）。

抓不到 core 时**按顺序**排除（完整流程 → `../ops/CRASH_DUMP.md` §3）：

| 段 | 检查 | 结论 |
| --- | --- | --- |
| ① | 这个信号会产生 core 吗（SIGTERM/SIGINT 不会） | 用 `SIGQUIT`/`SIGSEGV` 验证 |
| ② | handler 装上了吗（日志首行应有 `[crash] 崩溃处理已安装…`） | 没装 = 启动早期就崩了 |
| ③ | `ulimit -c` 是不是 0（**本机默认 0**） | unit 里必须 `LimitCORE=infinity` |
| ④ | `RLIMIT_FSIZE` 会不会把 core 截断 | 太小 → 半个 core，gdb 读不出栈 |
| ⑤ | 进程被标成"不可 dump"？ | `prctl(PR_SET_DUMPABLE)` |
| ⑥ | `core_pattern` 解析 / 落盘失败（最常见的静默丢失） | 路径不可写 / 管道程序不存在 |
| ⑦ | core 有了但"看起来什么都没有" | 解析问题（缺 `-g`、符号没加载、偏移口径错），不是没抓到 |

**本仓库的落地组合**：致命信号 → 写文本报告（程序/信号/故障地址/`pc sp lr fp`/业务 tag/调用栈）→
**解除该信号屏蔽后重抛**（`tgkill` 到崩溃线程）→ 内核按 `core_pattern` 落 core；
构建默认 `RelWithDebInfo` + `-fno-omit-frame-pointer` + `-rdynamic`；脚本在 `scripts/coredump/`
（体检 / 开 core / 符号化 / 解析 / gcore 在线抓）。

**卡死（不崩但不出帧）怎么抓**：

```bash
# 在线抓线程栈（不杀进程）
sudo scripts/coredump/gcore_now.sh <pid>          # → core（可 gdb 全线程 bt）
# 看线程在等什么
cat /proc/<pid>/task/*/stack | head                # 内核态栈（需 root）
ls /proc/<pid>/fd | wc -l                          # fd 泄漏
```

> 经验：**"不崩但不出帧"十有八九是池块漏还**（`acquire` 之后失败分支没 `release`）。
> 最快验证：把 `print.interval` 调小看报表是否恢复；或在 `MemQueue::getBlock` 超时分支加一行计数。

## 4. 五个真实案例复盘（现象 → 误判 → 根因 → 手法 → 规则）

> 这一节是给"接手的人"看的：**这五类问题在这个项目里真实发生过**，
> 复盘重点是"当时的判断错在哪"，因为现场最容易复现的是**误判路径**，不是代码。
> 完整原理与代码位置 → `../history/BUG_CASES.md`。

### 案例一：跑几十帧后整条链路静默停摆（不崩、不报错、报表还在跑）

- **现场现象**：起服务正常，十几秒后画面定格；进程活着、CPU 不高、日志没有 error。
- **当时的误判**："编码器挂了" / "RTSP 服务端限流" —— 因为最后动的就是编码。
- **真因**：采集失败分支 `continue` 前**没归还池块**。配置 fps 高于采集端实际帧率时，
  `read_frame()` 频繁返回 false，每失败一次抽走一块；50 块抽完 `acquire()` 永久阻塞，
  所有节点线程卡在取块上 —— 于是"还在跑"的只是最后那行报表之前的残留。
- **定位手法**：数池子。在 `MemPool` 打印 `free_list_` 长度，或在 `getBlock` 超时分支加计数；
  一秒内从 50 掉到 0 就是它。
- **沉淀规则**：**取块之后的每个失败出口都要 `release`**（项目红线第 5 条），
  且新节点必须写"失败分支"的单测。

### 案例二：崩溃报告有，core 一个都没有；符号化全是 `?? ??:0`

- **现场现象**：进程 SIGSEGV 退出，`crash/crash_*.log` 写得很完整，但 `core*` 找不到；
  另一个现场 core 有了，`addr2line` 全解析失败。
- **当时的误判**："内核没开 core dump"（`core_pattern`、`ulimit` 都查过，都是对的）。
- **真因 1**：信号 handler 执行期间，内核自动屏蔽当前信号 —— 在 handler 里 `tgkill` 只是把信号挂成
  pending，随后 `_exit()` 把 pending 一起丢掉 → 内核 `do_coredump()` **从未被调用**。
  解法：重抛前**先解除屏蔽**（`sigprocmask`）。
- **真因 2**：`backtrace_symbols` 给的是 `模块(符号+0x偏移)` —— 那是**符号内偏移**，
  直接喂 `addr2line` 等于把"符号内"当"模块内"。只有 `模块(+0x偏移)` 才是模块内偏移。
- **定位手法**：`scripts/coredump/` 的体检 → 符号化 → 解析三步脚本，先跑体检确认链路，
  再解析；偏移口径在脚本里统一处理。
- **沉淀规则**：崩溃现场要"两条产物"，只看一条会得出相反结论；`core_pattern` 决定的**只是名字**，
  能不能落盘取决于 7 段链路（见 §3）。

### 案例三：broker 没起，通道永久 error，进程却一直打印"运行中"

- **现场现象**：现场先起业务后起 broker（或 broker 中途重启过），MQTT 命令全不通，
  但 `evs_comm` 状态一直是"运行中"，不会自己恢复。
- **当时的误判**："网络/防火墙问题"，反复查 1883 端口。
- **真因**：重连逻辑写在**接收线程**里，而接收线程只有 `DoStart` 成功后才创建 ——
  启动期失败 = 场上根本没有重连者；同时状态机把 `kError` 当终态，没有回 `kRunning` 的迁移，
  主循环又不看 state。
- **解法**：启动期失败由进程主循环**指数退避重试**（1→2→4→…→30 s），运行期断开由
  接收线程指数退避 `reconnect` 并重订阅。实测"comm 先起 / broker 后起"第 4 次尝试连上、
  "broker 中途 kill 再起"仍能收包。
- **沉淀规则**：**自愈必须在"失败发生的那一层之上"**；状态机的每个 `error` 都要能回到可用态，
  否则它就是个只会打印的进程。

### 案例四：升级"成功"了，但行为一点没变（A/B 空转）

- **现场现象**：远程升级返回成功、`current` 也指向了新版本目录，但重启后功能还是旧的；
  而且只停了 media，comm 带着旧代码继续跑。
- **当时的误判**："包没打进去" / "缓存没清"。
- **真因（三条叠加）**：① unit 的 `ExecStart` 渲染成了**仓库源码目录**，进程根本不经过 `current`；
  ② 数据根有两份（`/var/lib/evs` 与 `/data/edgevision`，且 `/data` 目录不存在）；
  ③ `services` 只声明了 media，升级编排也只读它 —— **comm 根本没有停起入口**。
- **定位手法**：`systemctl cat evs-media | grep ExecStart` 看进程到底从哪启动；
  再 `readlink -f current` 对比。两条命令就能拆穿。
- **沉淀规则**：**"切链"能生效的前提是"进程从链上启动"**；升级脚本与 unit 必须同源渲染
  （`@@EVS_APP@@` 占位符），且停服顺序要写进配置（`units[]` 逆序停 / 正序起）。

### 案例五：有画面没框 —— 两个完全不同的根因，症状一模一样

- **现场现象**：AI 使能了、日志没有 error，画面就是没有框。
- **误判路径**：先怀疑模型精度/阈值，再怀疑画框颜色太淡，最后怀疑 NPU 没跑。
- **真因 A（预处理参数）**：RGA `wrapbuffer_fd` 的 `wstride` 是**像素/行**，
  代码按 RGB888 的**字节/行**传（`640×3=1920`）→ 驱动当成 1920 像素/行 → 要求 3.6 MB 的 dma-buf，
  而缓冲只有 1.2 MB → `job_commit` 里 map 失败 → 用户态只看到 `Invalid argument`。
  **真凶在 `dmesg`**：`Only get buffer 1228800 byte …, but current image required 3686400 byte`。
- **真因 B（几何闸门）**：letterbox 的"画布"和"落笔区"不是一回事：目标矩形按 640 画布算，
  但实际落笔区只有缩放后的那块 → 4 路压测 `rga_fail=2846`，框全被拒；修法是**加门禁**：
  目标矩形必须整体在落笔区内，否则回退缩放版。
- **定位手法**：`[ai0]` 日志三行就够 —— `初始化失败原因` / `rga_fail` 计数 / `draw=N 帧`。
  `rga_fail` 在涨 = 预处理层；`rga_fail=0` 但 `draw=0` = 结果为空（画面没人或阈值）。
- **沉淀规则**：**库调用的报错信息不可信时，去看驱动层（`dmesg`）**；
  几何类参数一律写成"闸门 + 一次性告警 + 降级"，不允许静默失败。

## 5. 现场禁忌（会二次伤害的操作）

| 不要做 | 为什么 | 应该 |
| --- | --- | --- |
| 在板子上 `make` 全量重编 | eMMC 慢、编译占满 8 核会打断业务，且产物会覆盖 `out/` 的验收基线 | 只改 `config/*.json`；必须改代码时另建构建目录 |
| 直接 `rm -rf` 录像目录 / `state/` | `state/` 丢了就不知道上次升级停在哪一步；录像可能是证据 | 先打包（§6），按保留策略让程序自己清理 |
| 手改 `current` 指向后再 `systemctl start` | 绕过健康检查与 ABI 门禁，容易造成"半个版本" | 用 `evs_upgrade --rollback` 或重新 `layout` |
| `kill -9` media 进程 | 池块/DRM 缓冲不释放，残留 surface 可能影响下一次启动 | `systemctl stop`（优雅停，走 `FreeMem`） |
| 关掉日志直接跑 | 现场唯一能带走的就是日志 | 日志级别与输出目录保持默认 |
| 把 `EVS_MQTT_HOST` 指向外网 broker | 命令通道无 TLS，且现场网络不可控 | 走设备侧 broker + 转发/网关 |
| 反复重启"试试看" | 重启会清掉现场（core、临时文件、连接状态） | 先按 §1 体检 + §6 打包 |

## 6. 证据包（一条命令带走现场）

```bash
TS=$(date +%Y%m%d_%H%M%S); PKG=/tmp/evs_evidence_$TS; mkdir -p $PKG
cp -a /data/edgevision/crash          $PKG/ 2>/dev/null
cp -a /data/edgevision/state          $PKG/ 2>/dev/null
cp -a /data/edgevision/logs/*.log     $PKG/ 2>/dev/null
cp -a config                          $PKG/ 2>/dev/null
journalctl -u 'evs-*' --no-pager -n 2000 > $PKG/journal.txt
systemctl list-units 'evs*' --no-pager  > $PKG/units.txt
ss -lntp                              > $PKG/ports.txt 2>&1
free -m; ps -eo pid,rss,vsz,nlwp,etime,cmd | grep evs_ > $PKG/procs.txt
dmesg | tail -300                     > $PKG/dmesg.txt 2>&1
df -h /data                           > $PKG/disk.txt
tar czf /tmp/evs_evidence_$TS.tar.gz -C /tmp evs_evidence_$TS && echo "OK: /tmp/evs_evidence_$TS.tar.gz"
```

**打包纪律**：不含录像原文件（体积大）与任何账号口令；`core` 单列（可能几百 MB），
需要时单独取。回传前按 `README.md` §3 第 4 条做一次涉密检查。

## 7. 值守 checklist

| 周期 | 检查项 | 命令/阈值 |
| --- | --- | --- |
| 每日 | 四 unit 全 active；无重启计数增长 | `systemctl show -p NRestarts evs-media` |
| 每日 | 报表在刷、fps 达标、无异常节点耗时 | `grep '\[print0\]' media.log \| tail -3` |
| 每日 | `crash/` 无新文件 | `ls -lt /data/edgevision/crash \| head` |
| 每周 | 磁盘水位、录像保留是否生效 | `df -h /data`；`ls recordings \| wc -l` |
| 每周 | MQTT 端到端（发一条 `seq>=1` 的命令看回执） | `docs/ops/COMMANDS.md` §12.6 |
| 每次升级前 | 记录现状：`--status`、`current`、`previous` 三行截图 | `evs_upgrade --status` |
| 每次升级后 | 三条都要看：`phase=COMMITTED`、`ffprobe` 帧率、`[print0]` fps | 见 §2.6 |

[返回交付文档索引](README.md) · 验收与边界 → [`ACCEPTANCE.md`](ACCEPTANCE.md)


