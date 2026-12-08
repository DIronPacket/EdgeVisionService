# 验收证据与交付边界

> 这篇回答两个问题：**凭什么说做完了**（§1–§3），**哪些没做完 / 有什么风险**（§4–§5）。
> 指标数字的完整对照表在 [`DELIVERY_OVERVIEW.md`](DELIVERY_OVERVIEW.md) §3，这里只写"怎么复验、怎么判读"。

## 1. 验收矩阵（`make test` 一条命令）

```bash
make -j8          # 构建：RC=0、0 warning
make test         # 14 套脚本串行；RC=0 表示全部通过
```

| 脚本 | 断言数 | 覆盖什么 | 需要真机/硬件？ |
| --- | --- | --- | --- |
| `run_t1_zlm_rtsp_key.sh` | 18 | RTSP 服务/流的 key 唯一性、引用计数归零、空指针防护 | 否 |
| `run_t2_node_config.sh` | 53 | `node.json` 解析 / 校验 / `${global.*}` 展开 / 错误路径可定位 | 否 |
| `run_t3_node_json.sh` | 118 | 4 路配置契约：拓扑顺序、节点数、OSD 元素（text/crosshair/pip/ai）与顺序、`vpss`↔`push.src_slot` 口径一致 | 否（`ffprobe` 探测素材，缺则 skip） |
| `run_t5_builder.sh` | 65（+2 skip） | `NodeFactory` / `PipelineBuilder`：拓扑校验 R1–R5、装配、连线、批量启停 | 否 |
| `run_t6_comm.sh` | 43 | UDP/MQTT 通道、pub/sub 回环、重连（真起 broker） | 否 |
| `run_t7_upgrade.sh` | 264 | 清单/验签/解包/校验/晋升/清理/停起顺序/ABI 门禁/下载自愈/CLI | 否（假 `systemctl`，不碰真实 unit） |
| `run_t8_deps.sh` | 20 | 库边界：`readelf -d` / `nm -D` / `ldd` 断言（谁不许带 MPP/freetype/RGA/RKNN） | 否 |
| `run_t9_osd.sh` | 307 | OSD 六类元素、严格校验、RGA PiP 后端与回退、参数对象/热更/回写、`ai` 元素 | 否（RGA 部分条件跳过） |
| `run_t11_ai.sh` | 101（`--run` 再加 19） | 后处理/抽帧/跟踪/上报结构、构建开关、配置自检、实跑 `draw>0` | 否 |
| `run_t12_rga.sh` | 7 | `librga_api` SONAME/依赖边界 + 像素级 `crop_to_origin` / `blit`（NV12→NV12、NV12→RGB888、越界拒绝）+ V4L2 采集色转后端 | 是（RGA） |
| `run_t13_adapters.sh` | 6 | 编解码工厂边界（pipeline 不含 RK 实现头）+ 编码→Annex-B→解码回环 | 是（MPP） |
| `run_t14_demux_mpp.sh` | 4 | mp4 只 demux 的编码包通路 + 逐包喂硬解（参数集预热 / 旧软解回归） | 是（MPP） |
| `run_t15_vpss.sh` | 41 | 电子变倍：`ZoomRoi` 纯函数（偶数对齐/帧内/≥2×2）+ 配置口径自洽 + 传输/所有权/透传挂载源码守卫 | 否（纯 CPU 断言） |
| `run_t16_cmd.sh` | 63 | 媒体命令：patch 形状、范围（`zoom.ratio` 99/700/800）、二进制 TLV 与 JSON 同 patch、`node` 归属、13 条命令与生成物一致 | 否 |

合计 **~1124 项断言**。约定：

- 全部脚本用 `BUILD="${BUILD:-out}"`，与 `make` 用**同一棵构建树**（曾经有脚本写死 `build/` 链到几周前的旧库，出现"源码改了、自检仍绿"的假绿灯）；
- `T5` 需要的 `test_builder` 由脚本自己传 `-DBUILD_LEGACY_TEST=ON`，正常构建默认 **OFF**（不污染交付构建）；
- `skip` 不是失败：条件不满足（缺素材/缺硬件/缺 320 模型）时跳过并打印原因，**判失败只看 `fail`**。
- **14 套当前全绿（2026-12-09）**：T3 原有的一条红项「ch0 的 vpss 当前为 enable=false」是**断言过期**而非回归
  —— 当年 `VpssNode` 是桩才断言"不在链路上"，现在它是能用的电子变倍节点、默认配置也确实开着
  （`enable=true` / `zoom.ratio=2.0` / push `src_slot=vpss_out`）。断言已改成校验**两侧口径一致**
  （三段：`!enable` → 只能 `nv12`；`ratio>1` → 必须 `vpss_out`；`ratio=1` → 两者皆可），T3 **118/0/0**；
  取证 TESTLOG §5.90、原理 BUG_CASES §2.57。
- `run_t6_comm.sh` 的 MQTT 段需要 broker 在跑（`make run-broker`），否则 14 条断言 skip（29/43）。

## 2. 怎么复验（现场/评审照做）

| 想证明什么 | 命令 | 判读 |
| --- | --- | --- |
| 构建干净 | `make -j8 2>&1 \| grep -ci warning` | 输出 `0` |
| 全量回归 | `make test` | 每个脚本末行 `passes=N fails=0`，整体 RC=0 |
| 4 路真的出帧 | `make run-media`，另开终端 `ffplay rtsp://127.0.0.1:8550/live/ch0` | 画面连续；日志出现 `[print0]` 周期报表 |
| 主链开销 | `grep '\[print0\]' /data/edgevision/logs/media.log \| tail -3` | **只看"节点合计"**，对 33.33 ms 比；别看首尾跨度 |
| AI 真在跑 | 同上日志里 `grep '\[ai0\]'` | `infer=…ms`、`out=get/release` 计数相等、`draw>0`、`rga_fail=0` |
| 内存无泄漏 | 跑 2 分钟后 `ps -o rss= -C evs_media`；退出后看 `FreeMem` | RSS 平稳；退出打印 `释放 50 块 / 150 槽位` |
| 库边界没破 | `./scripts/tests/run_t8_deps.sh` | 20/20；负向实验（临时冒充 .so）应出现 FAIL |
| 升级可用 | `src/upgrade/toolkit/run_upgrade.sh --mode local full` | 沙箱里切链 → 健康检查 → `COMMITTED`；再 `rollback` 回到 previous |

## 3. 本轮交付修复（四条 P1，已入库 `4ffd3d1`，20 文件）

审计发现四条"不影响功能但会让交付不可复验/不可移植"的问题，逐条修掉：

| # | 问题 | 根因 | 修法 | 复验 |
| --- | --- | --- | --- | --- |
| 1 | T3 断言期望 `elements.size()==3`，实际配置已是 4 个元素 | 配置演进（加了 `pip`/`ai`）而断言未跟；**测试与真源各写一份** | 期望改 4，并断言 `[2]=="pip"` / `[3]=="ai"` 的顺序 | T3 **116/0/0** |
| 2 | `make test` 一红就再没跑后面的脚本 | `Makefile` 的 `set -e` + 字母序 glob ⇒ T3 失败即中止，T5~T11 **从未执行** | T3 修绿；`test_builder` 由 `option(BUILD_LEGACY_TEST OFF)` 单独把住，T5 脚本自己传 ON | `make test` RC=0，**9 个脚本全跑** |
| 3 | 配置里写死本机绝对路径（`/mnt/nvme/...`），换机/换目录即失效 | 素材路径直接进了 JSON，没有"相对谁解析"的规则 | 新增 `ResolveAssetPath()`：`vi.src` 的 `file:` 与 `ai.model` 按**主配置目录**解析（与 `include` 同规则），`record.dir` 不动；`config/ai.json` 与 `node.json` 改相对路径 | `grep -rn /mnt/nvme config/` = **0**；重 clone 即可四路出图 |
| 4 | 两棵构建树（脚本写死 `build/`，`make` 用 `out/`） | 历史遗留 | 9 个脚本统一 `BUILD="${BUILD:-out}"` | 全部脚本与 `make` 同树 |

**连带陷阱（值得单独记）**：路径改成相对后，T3 的 `ffprobe` 探测在错误目录下静默 `skip()` ——
断言数从 116 掉到 108 但 `fails=0`，看起来"更绿了"。已修：探测按配置目录解析；
`run_t11_ai.sh` 对 `/tmp` 临时配置把 `ai.model` 重写成仓库绝对路径。
**教训**：**skip 也会吃掉覆盖**，验收脚本报"全绿"时必须同时看 **passes 数是否变化**。

**验证记录**：`make -j8` RC=0 / 0 warning；`make test` RC=0 **连续两次**；25 s 冒烟四路
`29.1~30.7 fps`、`[ai] infer=14.6~17.4ms det=0~1 out=160/160 rga_fail=0`、`[ai0] draw=341`、
`FreeMem 50 块/150 槽位`、RC=0。细节 → `../history/TESTLOG.md` §5.76；原理 → `BUG_CASES` §2.45/§2.46。

## 4. 遗留风险与缺口（分级，逐条有应对）

### 4.1 影响交付验收的（必须在验收前双方确认口径）

| # | 缺口 | 为什么重要 | 建议口径 / 应对 |
| --- | --- | --- | --- |
| R1 | 单组件升级**真机全流程**未跑（仅沙箱 + 假 `systemctl`） | 单组件是现场最常用路径 | 验收时在**一台备用机**上做一次 `single comm` + `rollback` 演练 |
| R2 | 掉电轮转恢复未做（停在 `ACTIVATING`/`HEALTH_CHECKING` 需人工） | 升级中断电是现场现实 | 约定"断电后按 `--status` 判定 → `--rollback`"，写进运维手册（`FIELD_DEBUG.md` §2.6） |
| R3 | 4 路并发**录像**未实测（单路 + 三格式已实测） | 录像占 I/O 与内存水位 | 验收时按实际码率与保留天数确认磁盘余量 |
| R4 | `VpssNode` 只做电子变倍，"链内改分辨率 / 裁剪拼接"未做 | 非目标分辨率不缩放（变倍已可用：`zoom.ratio` 100…700） | 交付口径：分辨率由采集侧配置决定，变倍用 RGA 一条 `blit`；任意缩放列后续任务 |

### 4.2 影响运维效率的（可交付，但要配套流程）

| # | 缺口 | 影响 | 应对 |
| --- | --- | --- | --- |
| R5 | 日志无级别、无 metrics 导出 | 排障靠 grep 关键字 | 关键路径已有固定指纹（`[print0]`/`[ai0]`/`[configmgr]`/`[crash]`），手册 §2 按指纹查 |
| R6 | 崩溃报告缺 `dladdr` / `/proc/self/maps` | 共享 `.so` 内崩溃定位不到模块 | 用 `scripts/coredump/` 的 gcore + gdb 全线程；产品化补齐 |
| R7 | 无 CI | 回归靠人跑 | 14 套脚本幂等、无需素材，可直接接流水线 |
| R8 | 配置未外置到 `data_root/config` | 现场改配置要动发布目录 | 改前备份；后续把 `config/` 纳入 release 的 `config/` 子目录 |

### 4.3 技术债（不影响本次交付）

| # | 项 | 说明 |
| --- | --- | --- |
| T1 | 扇出拓扑不可达 | builder 只连 `i→i+1`；AI 因此停在"链内异步"而非"零提交旁路" |
| T2 | 丢帧/背压无计数 | 只有 drop-oldest 行为，无指标；用 fps + 跨度间接判读 |
| T3 | `global.pool.blocks` 未接线 | 固定 50 块；路数变化需先做 T10a |
| T4 | x86 开发构建不可用 | 缺 `install/x86_64`；板端原生编译 |
| T5 | 跨机 ABI 戳未实测 | 只在 aarch64 上算/验过戳 |
| T6 | 320 输入缺模型 | 通路就绪（引擎按 `rknn INPUT_ATTR`），换模型即生效 |
| T7 | `main_testpool.cpp` 等旧测试与当前 API 脱节 | 默认不编；清理列技术债 |

## 5. 降级开关一览（现场应急只用这张表）

| 症状 | 开关 | 操作 | 代价 | 恢复 |
| --- | --- | --- | --- | --- |
| 怀疑 AI 拖慢主链 | `ai.enable` | 改 `config/ai.json` → `false`（或热更命令） | 没有检测框与上报 | 置回 `true` |
| 叠加画面异常 / 配置改坏了 | OSD `enable` / 整段删除 | 非法配置会**整体拒**并自动透传；也可显式去掉 `enable` | 无叠加 | 修好 JSON 再启 |
| 通信/上报影响业务 | `EVS_MEDIA_COMM=0` | 启动环境变量 | 无命令通道与上报 | 去掉变量 |
| 升级后异常 | `rollback` | `evs_upgrade --rollback` 或 MQTT `cmd/rollback` | 回到 previous | 修包重升 |
| 想彻底不用 NPU | 编译期 `BUILD_AI_RKNN=OFF` | 重新 `configure` 后编（**必须 reconfigure**） | 无 NPU 通路 | 开回 ON 重编 |
| 某个通道不需要 | `node.json` 的 `channels[]` | 删该通道或 `enable:false` | 少一路 | 加回 |

> **三档降级的关系**：运行期开关（配置）> 环境变量（进程）> 编译期开关（产物）。
> 现场优先用前两档；编译期开关只在"要发一版彻底不带某能力"时用。

## 6. 交付确认清单（可勾选）

- [ ] `make -j8` RC=0、0 warning
- [ ] `make test` RC=0，14 个脚本全跑、`fails=0`（并核对 `passes` 数与本文 §1 一致）
- [ ] `grep -rn /mnt/ config/` 为空（无本机绝对路径）
- [ ] 4 路冒烟 ≥25 s：`[print0]` fps ≥29，`[ai0] out` 取放相等、`rga_fail=0`
- [ ] 退出码 0、`FreeMem` 打印 `50 块 / 150 槽位`
- [ ] `install.sh --dry-run` 渲染 6 个 unit 且 `systemd-analyze verify` 无告警
- [ ] 沙箱升级演练：`full` → `COMMITTED`；`single <组件>` → `COMMITTED`；`rollback` → 回旧版
- [ ] `evs_upgrade --status` 的 `phase` / `current` / `previous` 三者自洽
- [ ] 交付文档四件齐：总览 / 三个专题 / 外场手册 / 本文（且 §4 缺口已向甲方书面确认）
- [ ] 现场运维按 `FIELD_DEBUG.md` §7 值守 checklist 建好周期任务

## 7. 一句话收尾

**证据链是完整的**：每个数字都能落到一次实跑（`TESTLOG`），每个坑都能落到一次复盘（`BUG_CASES`），
每项缺口都在 §4 明码标价。验收时不必相信文档 —— 跑 §2 的表即可。

[返回交付文档索引](README.md) · [现状事实卡](../HANDOFF.md)

