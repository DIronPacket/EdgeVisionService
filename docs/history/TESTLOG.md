# TESTLOG — 测试与验证记录

> **用途**：每次改代码 / 改配置 / 修 P0 / 加功能之后，把「跑了什么命令、输出什么、结论是什么」留痕。
> 目的只有一个：**任何"已修复 / 已通过"都能被复现**（对应 HANDOFF §2.1 红线 6：没实际执行不许声称通过）。
> 记录规则见下方「分级」；验证顺序见 HANDOFF §2.2。

## 1. 记录粒度（分级，防止记录成本超过测试成本）

| 级别 | 什么时候写 | 篇幅 | 估算成本 | 举例 |
| --- | --- | --- | --- | --- |
| **L1 冒烟** | 每次改完代码，跑了构建 / 跑了一个二进制 | **表格 1 行** | ~30 token | 「`cmake --build` 通过，`run.sh EdgeVisionService` 输出 start」 |
| **L2 任务** | 完成一个任务（T1/T2/…）或修掉一个 P0/P1 | **5–15 行小节** | ~200–400 token | 「T1：P0-6 修复，启停 ×10 后 map 为空」 |
| **L3 版本** | 一个里程碑收尾（M1/M2）或一次长时间压测 | **独立一节**（必要时拆 `docs/report/M1.md`） | ~600–1000 token | 「M1：4 路 30 分钟、4 个 URL 出帧、CPU/RSS/温度实测」 |

**关于 token 成本的结论（评估过，值得写）**：

1. 记录本身很便宜：L1 ≈ 30 token、L2 ≈ 200–400 token。而**一次真实测试**读取构建输出 / 日志 / `git diff` 通常是 2k–10k token — 记录只占 5% 以内。
2. 真正会失控的不是"写记录"，而是**把日志全文贴进文档**（一次贴 300 行日志 ≈ 3k token，且每次后续会话读文档都要再付一次）。
   → 所以规定：**只贴命令 + 结果摘要（≤5 行）+ 结论**，原始日志留在 `/tmp` 或 `build/`，需要时用命令重跑。
3. 因此采用**分级记录**：小改动只写 L1 一行，任务完成写 L2 小节，里程碑写 L3。**不做"每次运行都写长报告"**——那是浪费。
4. 只有一种情况必须立刻写、不能攒：**修复类改动（P0/P1）在提交前**必须有一条 L2 —— 否则事后无法证明"修好了"。

## 2. 记录模板

**L1（直接追加到第 4 节表格）**

```
| 2026-11-09 | T1 | `cmake --build build -j8` 通过；`run.sh testnode` 启动日志正常 | ✅ |
```

**L2 / L3**

```markdown
### L2 · <任务ID> <一句话目标>（YYYY-MM-DD）
- 代码基线：`rk3588 @ <commit>`（未提交写「工作树」）
- 命令：
  ```bash
  ...
  ```
- 结果摘要：（关键输出 1–5 行，长日志不贴）
- 结论：✅ 通过 / ⚠️ 部分通过（遗留 XX，转任务 Tn）/ ❌ 失败（原因 + 下一步）
- 未做 / 受限：例如「板端无 `/dev/video0`，运行验证未做」
```

## 3. 记录里必须出现的信息（缺一即无效）

| 必填 | 说明 |
| --- | --- |
| 日期 + 基线 | commit 或「工作树」；基线不写，结论就不可回溯 |
| 实际执行的命令 | 能复制粘贴直接重跑；不允许写"已测试"了事 |
| 结果摘要 | 关键数字（帧数、耗时、CPU、错误码、文件是否存在） |
| 结论 | 通过 / 部分通过 / 失败，**部分通过必须写清遗留** |
| 未做项 | 因设备、依赖、环境没做的验证要显式声明 |

## 4. 快速索引（L1 冒烟汇总，一行一条）

| 日期 | 任务 | 命令与结果 | 结论 |
| --- | --- | --- | --- |
| 2026-11-05 | 基线 | `cmake -S . -B build && cmake --build build -j8` 全量通过；`./build/run.sh EdgeVisionService` → `EdgeVisionService start` | ✅（来源 HANDOFF §0/§1.5，本次未重跑） |
| 2026-11-08 | VpssNode 新增 | `cmake --build build -j8` 通过；临时测试程序全部用例通过（见 5.2） | ✅ |
| 2026-11-08 | config/node.json 新增 | `python3 -m json.tool config/node.json` → exit=0，236 行 | ✅ |
| 2026-11-08 | 提交前构建（preprocess + VpssNode + 文档） | `cmake -S . -B build && cmake --build build -j8` → `EXIT=0`，10 个 target 全部 built；configure 打印 `preprocess OSD: FreeType disabled`（新开关生效） | ✅ 编译通过（`preprocess` 像素实现仍为 `ERR_NOT_IMPL`，无功能验证） |
| 2026-11-08 | 提交入库 | `e82e39e`（代码 22 文件）+ `d9f5ca2`（文档 6 文件）；提交后 `git status --short` 为空 | ✅ 工作树干净 |
| 2026-11-08 | 内存池归属方案（纯文档 + `node.json` 增补字段） | `python3 -m json.tool config/node.json` → `JSON_OK`（239 行）；`git diff --stat` 仅 `config/node.json`(+5/-1) 与 `docs/design/DESIGN_MULTI_PIPELINE.md`(+102)；**未改 C++ 源码，未重新编译** | ✅ 文档/配置一致（`quota_per_channel` 尚未被二进制读取，随 T10a 生效） |
| 2026-11-08 | 池方案决策 **D9 = A**（纯文档） | `python3 -m json.tool config/node.json` → `JSON_OK`；`D9` 已出现在 DESIGN §1.4 决策表 / §9 第 6 项 / §11.6.2 / §11.6.4 / §11.6.6 / §11.6.7 / §12 变更记录（口径一致：共享池 + 每路配额，A+ 不实施）；**未改 C++，未重新编译** | ✅ 决策沉淀完成（T10a 范围与人日同步为 1.5；`node.json` 注释标注 D9） |
| 2026-11-08 | **T1** 修 P0-6 / P0-7 | `cmake --build build --target rtsp -j8` → `EXIT=0`；`cmake --build build -j8` 全量 → `EXIT=0`（含 `testnode`）；`./build/run.sh EdgeVisionService` → `EdgeVisionService start`；`./scripts/tests/run_t1_zlm_rtsp_key.sh` → `ALL PASS (fails=0)`，18 项断言（见 5.5） | ✅ 代码 + 冒烟 + 验收断言全通过 |
| 2026-11-08 | **T2** `NodeConfigManager`（v1 解析/校验/v0 适配） | `cmake -S . -B build && cmake --build build -j8` → `EXIT=0`；`./build/run.sh EdgeVisionService` → `EdgeVisionService start`；`./scripts/tests/run_t2_node_config.sh` → `ALL PASS (fails=0)`，53 项断言（见 5.6） | ✅ 代码 + 冒烟 + 验收断言全通过 |
| 2026-11-08 | **T3** `config/node.json` 定稿（4 路） | `./scripts/tests/run_t3_node_json.sh` → `passes=104 fails=0 skips=0`，`EXIT=0`；素材缺失分支 `passes=95 skips=1`；`./build/run.sh EdgeVisionService` → `EdgeVisionService start`（见 5.7） | ✅ 配置层通过（端到端待 T6/T7b） |
| 2026-11-08 | **T5** `NodeFactory` + `PipelineBuilder` | `./scripts/tests/run_t5_builder.sh` → `passes=64 fails=0 skips=2`，`EXIT=0`；真实 `node.json` 建成 4 条链；T3 `passes=104`、T2 `ALL PASS` 回归通过；全量 `cmake --build` 通过 + `run.sh EdgeVisionService` → start（见 5.8） | ✅ 装配层通过（`start_all` 顺序待 T6/T7 板端验） |
| 2026-11-08 | **T6** `main_node.cpp` 改为 builder 驱动 + SIGINT 优雅退出 | `cmake --build build -j8` → `EXIT=0`；`timeout --preserve-status -s INT 12 ./build/run.sh testnode config/push.json` → `EXIT=0`（`vi0 → rtsp0 → print0` 正序停止、`FreeMem 完成`、无残留进程）；同命令跑 `config/node.json` → 4 条链建成/启动/正序停止、`EXIT=0`；T5 `passes=64`、T3 `passes=104`、T2 `ALL PASS`；冒烟 `run.sh EdgeVisionService` → start（见 5.9） | ✅ 进程编排层通过（4 路**出帧**待 T7/T7b：`ViNode` 仍硬编码同一 `/dev/video0`） |
| 2026-11-09 | README 重写（文档 + 命令实测） | `./build/run.sh testnode`（无参）→ `[builder] 汇总: 建成 4 条, 失败 0 条, 跳过 0 条`，`V1_EXIT=0`（证实无参时命中 `../config/node.json`）；`./build/run.sh testnode ../config/push.json` → `建成 1 条`，`V0_EXIT=0`；README 代码围栏 16 个（成对闭合）、8 个相对链接目标全部存在；改 `config/node.json` 注释后 `python3 -m json.tool` → `JSON_OK`、`run_t3_node_json.sh` → `passes=104 fails=0 skips=0` | ✅ 文档里写出的运行命令与输出均实测；无残留进程 |
| 2026-11-09 | **T7** `ViNode` 解析 `vi.src` 前缀选采集后端 + 修 P0-2 | `cmake --build build -j8` → `BUILD_EXIT=0`；`testnode config/push.json` → 源仍是 `/dev/video0:640:480:NV12:30`（v0 不变）、`EXIT=0`；`testnode config/node.json` → `dev:`→V4L2、3 路 `file:`→FFmpeg 全部 open 成功，四路 29.96 / 23.96 / 23.93 / 23.94fps，`EXIT=0`；设备/文件不存在的失败场景 → `[vi0] open failed` + 有序停止 + `EXIT=0`（无段错误）；T5/T3/T2 回归全通过 + 冒烟 start（见 5.10） | ✅ 通过（**四路同时出帧成立**；mp4 不 loop 待 T7b） |




| 2026-11-09 | **P0-13** NV12 UV 平面错位（mp4 路 Y 正常、UV 绿斑/花屏） | `cmake --build build -j8` → `BUILD_EXIT=0`；四路 `testnode ../config/node.json` → `EXIT=0`、`hal_h265e_v580_ret_task` 报错 **0** 次、29.82 / 23.94 / 23.93 / 23.96fps；拉流解码统计 `U=128.1±10.9 / V=128.0±1.6`（修复前 `105.4±41.1 / 105.5±41.2`，源文件 `126.6±11.0 / 128.2±1.7`）；ch0（1920×1080）`U=70.5±66.1 / V=68.7±64.3` 与修复前一致（无回归）；T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS`（见 5.11） | ✅ 通过（UV 与源吻合，1080p 路零回归） |
| 2026-11-09 | **P0-14** 池块 `FrameBuffer` 视图被跨链路改写（四路下 1080p 路下半屏全绿） | `cmake --build build -j8` → `BUILD_EXIT=0`；四路 `testnode ../config/node.json` → 四路照常出帧；拉流解码统计 ch0（1920×1080）**坏帧 0/166**（修复前四路 51/64、两路 63/129）、ch1（1024×576）**坏帧 0/73**；T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS`；冒烟 `run.sh EdgeVisionService` → `EdgeVisionService start`（见 5.12） | ✅ 通过（下半屏绿关闭，1080p/576p 两路均无坏帧） |
| 2026-11-10 | **P0-9** `MemInit()`/`FreeMem()` 泄漏（`FrameBuffer` 堆内存从不释放） | `cmake --build build -j"$(nproc)"` → `BUILD_RC=0`；仓库外探针 `/tmp/mem_probe` 连跑 6 轮 `MemInit(2)+FreeMem()`：修复前每轮净增 12,443,648 B 且永不归还，修复后 init 12.52 MB → free 回落 82 kB、6 轮零累积（当时残余 128 B/轮 `MemSlot`，已由 P0-11 收口）；四路 `testnode` SIGINT → `FreeMem 完成` + `exit_code=0`（见 5.13） | ✅ 通过（帧内存逐轮完整回收） |
| 2026-11-10 | **P0-11** `MemMeta` 槽位从不销毁 + `vpss_out` 槽位漏收 | `cmake --build build -j8` → `BUILD_RC=0`；仓库外探针 `/tmp/meta_probe` → 2 槽位 12.52 MB、覆盖同名不多留帧、`clear() released=2` 回落 78 kB、同一指针重复登记不双删；`/tmp/mem_probe 2 6` → `after free` 6 轮**恒定 82,080 B**（修复前每轮 +128 B）；四路 `testnode` SIGINT → `FreeMem: 释放 50 块 / 100 个槽位` + `exit_code=0`（见 5.14） | ✅ 通过（槽位结构与节点自建帧均随 `FreeMem()` 回收） |
| 2026-11-10 | 新增 `docs/ops/COMMANDS.md`（命令手册）+ 5 处入口同步 | 文档里每条命令逐条复跑：`g++ -fsanitize=address -I src/common /tmp/fb_real_probe.cpp` → `CC_RC=0`、`RUN_RC=0`（ASAN 无报错）；`-L build/lib -lcommon_api` 版 `mem_probe 2 3` → 每轮 `after free` 恒定 82,080 B；`meta_probe`（`-O1`）→ `clear() released=2` 回落 78,112 B；禁拷贝反证 `CC_RC=1`（2 处 `use of deleted function`）；反例探针（只加析构不禁拷贝，ASAN）→ `RUN_RC=1` + `attempting double-free`；`timeout --preserve-status -s INT 10 ./build/run.sh testnode $PWD/config/push.json` → `EXIT=0` + `ss -ltnp` 见 `*:8550` + `VmRSS=172708 kB`/`Threads=11` + 无残留；`git check-ignore -v build/bin/testnode` → `.gitignore:2:build/`；`3rdparty/rk3588/ffmpeg/bin/ffprobe -version` → 5.0.3；**未改 C++ / CMake / config，未重新编译**（构建结论仍对 `15cf975` 有效） | ✅ 文档内命令均可复现；另记环境事实：`ffplay`、`valgrind` 未安装 |
| 2026-11-10 | **P0-10 收口**：`FrameBuffer` 改 RAII（`~FrameBuffer(){Release();}` + 删拷贝/赋值）+ 删 `slot_free<FrameBuffer*>` 特化 | `cmake --build build -j8` → `BUILD_RC=0`；`/tmp/fb_real_probe`（真实头文件 + ASAN）→ `delete` 即归还、零错误零泄漏 `REAL_RC=0`，栈视图 no-op；`/tmp/fb_copy_forbidden.cpp` → 2 处 `use of deleted function`（`CC_RC=1`，符合预期）；`/tmp/fb_raii_copy_probe`（只加析构不禁拷贝的反例，ASAN）→ `attempting double-free`；`/tmp/meta_probe` → `clear() released=2` 回落 78,112 B；`/tmp/mem_probe 2 6` → 6 轮恒定 82,080 B；四路 `testnode` SIGINT → `释放 50 块 / 100 个槽位`、无残留进程、`SMOKE3_RC=0`（见 5.15） | ✅ 通过（P0-10 的 ①② 关闭，仅剩 `capacity` 语义） |
| 2026-11-11 | 新增 `docs/interview/INTERVIEW.md`（面试问答手册）+ 5 处入口同步 | 文档自检脚本：`lines=581`、代码围栏 `4`（成对闭合）、TOC `17` 条锚点全部可解析（`bad=[]`）、`58` 处 `文件:行` 引用全部落在真实文件行号范围内（`bad=[]`）、相对链接 `BUG_CASES.md` / `TESTLOG.md` 均存在；**未改 C++ / CMake / config，未重新编译**（构建结论仍对 `15cf975` 有效） | ✅ 纯文档（无代码变更） |
| 2026-11-11 | 帧内存分配切到 MPP DRM 缓冲（`FrameBuffer::Allocate()` 不再 `new[]`） | `cmake -S . -B build && cmake --build build -j"$(nproc)"` → `CONFIG_RC=0` / `BUILD_RC=0`、warning 0、configure 打印 `frame mem: MPP DRM buffer (...)`；仓库外探针 `/tmp/mpp_pool_probe 2 2` → `[FrameMem] backend: MPP DRM buffer group`、组内记账 `12441600 B`（=2×6220800）、`data[1]-data[0]=2073600`（=`stride*h`）、写满 3,110,400 B 首/末字节回读正确、`FreeMem` 后记账归零、`fds 11→11`（两轮 delta 0）；`/tmp/mpp_rss_probe 50` → 记账 296 MB → `FreeMem` 后归零、`mallinfo2.uordblks=241 kB`；四路 `testnode` 拉流解码统计 ch1 `U=128.1±10.9 / V=128.0±1.6`（源 `126.6±10.9 / 128.2±1.7`，与 §5.11 基线一致）、ch0 `U=127.3±7.1 / V=129.8±6.7`、`hal_h265e` 报错 **0** 次、29.18 / 23.94 / 23.94 / 23.78fps、`FreeMem: 释放 50 块 / 100 个槽位`、`EXIT=0`；T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS`（见 5.16） | ✅ 通过（帧内存改走 DMA 缓冲，画面与 fps 零回归；编码前 `memcpy` 未动） |
| 2026-11-11 | 探针实测：池块 MPP DRM 缓冲能否直传 RGA（缩放 / 格式转换 / 裁剪 / 粘贴 / 叠字） | 5 个仓库外探针（`/tmp/rga_probe{,2,3,4,5}.cpp`）`g++ -std=c++14 -O2 -I 3rdparty/rk3588/librga-1.9.1/include ... -lrockchip_mpp -lrga` → 全部 `EXIT=0`；`mpp_buffer_get_fd` + `importbuffer_fd` 通；`imcopy` 两帧 3,110,400 B **不一致数 0**；`imcvtcolor` NV12→RGB888 首/末像素 `(55,55,56)`（BT.601 limited）；`imresize` 1080p→720p 后 Y `min=max=64`；`imcrop`(100,50,640,480) 首/末点 `150/150`、`244/244`；crop+scale 640×360→320×180 通过；paste 64×32 **被拒**，阈值扫描：宽 `64`/`66` 失败、`68` 起成功（高度无下限，16 高可过）；`imblend`/`improcess` 混合可提交但像素语义不符（`Y(0,0)=205` 期望 ~70、`UV=(110,25)` 期望 ~(109,184)）；每轮 `group usage after put` 记账与申请字节一致 + `group cleared` + 无 fd 泄漏（见 5.17） | ⚠️ 部分通过：cvt / resize / crop / crop+scale / paste（宽 ≥ 68）可用；blend 需标定，叠字暂走 CPU |
| 2026-11-12 | 顶层 `Makefile` + 默认构建目录 `build/` → `out/`（并修 P1-2） | `make` → `[100%] Built target EdgeVisionService`、`grep -cE 'error:|Error [0-9]'` = **0**；`out/lib` 6 个 `.so`（含 `librtsp.so`）+ `out/bin/EdgeVisionService`；`make help` / `make info` `RC=0`；`make distclean`（无 `FORCE=1`）`RC=1` 拒绝执行；`make run` → 4 条链路启动、3 路 mp4 出帧 23.7–24.0fps、`*:8550` 监听（见 5.18） | ✅ 构建 + 运行通过（`testnode` 未参与构建，属用户有意关闭） |

| 2026-11-14 | 崩溃现场采集（报告 + core + 诊断脚本） | `make reconfigure && make` → 0 error；探针 `/tmp/evs_crash_probe` → `probe_rc=139` + 报告 + `core.<pid>`（589,824 B），gdb 读到 `chain_id=7` / `p=0x0` / `f={1920,1080,"vi0"}`；`timeout --preserve-status -s QUIT 6 ./bin/EdgeVisionService ../config/node.json` → `RUN_RC=131` + `out/crash/…_sig3.log` + `out/core.75879`（353,808,384 B）、`analyze_core.sh` 24 线程全解析、`.so` missing=0（见 5.19） | ✅ 通过（`enable_coredump.sh` / `gcore_now.sh` 未实跑） |
| 2026-11-14 | **docs/ 与 scripts/ 目录分类 + README**（纯文档/脚本搬迁，无 C++ 改动） | `docs/` 分子目录：`design/`（ROADMAP·DESIGN_MULTI_PIPELINE·DESIGN_PROCESS_SPLIT）、`ops/`（COMMANDS·CRASH_DUMP）、`history/`（TESTLOG·BUG_CASES）、`interview/`（INTERVIEW），根保留 `HANDOFF`/`ARCHITECTURE`/`STATUS`；`scripts/`：`diag/`→`coredump/`、`evs-edgevision.service`→`deploy/`。新增 `docs/README.md`、`scripts/README.md`（+4 个子目录 README）、`scripts/tests/README.md`、`cmake/README.md`、`config/README.md`、`src/README.md`。验证：`bash -n` 12 个脚本全过（无输出）；markdown 相对链接体检 **missing=0**；`grep -rn 'docs/<旧名>\\.md'`、`grep -rn 'scripts/diag'` 均无残留；38 个文件（md/sh/cpp/h/cmake/service/Makefile）引用路径批量修正 | ✅ 通过（路径与文档变更，代码语义未变） |
| 2026-11-14 | 目录分类后构建复验 | `make` → `[100%] Built target EdgeVisionService`；`grep -cE 'error:\|Error [0-9]'` = 0（`out/` 增量构建，无源码改动） | ✅ 通过（分类未影响构建） |
| 2026-11-14 | 目录分类后冒烟运行（4 路真实出帧） | `timeout --preserve-status -s INT 8 scripts/run/out/start.sh` → `rc=0`；日志：`[main] 配置来源: …/config/node.json（v1 node.json） / 链路 4 条`、`[main] global: rtsp 端口 8550 / app "live" / pool.blocks 64 / queue_depth 8`、4 条链 `vi0→vpss0→rtsp0→print0` / `vi1→rtsp1→print1` …；实测 **30.44/23.98/23.96/23.96fps**、`[MemManager] FreeMem: 释放 50 块 / 100 个槽位`、`[main] FreeMem 完成，进程正常退出` | ✅ 通过（与 `config/README.md` §8 记录的日志逐行一致） |
| 2026-11-14 | 入库并推送（`f0b7899` 崩溃采集 · `c6d040c` 目录分类+README） | `git push origin rk3588` → `547ab3a..c6d040c rk3588 -> rk3588`、`rc=0`；两个 commit 分别 18 文件 / 40 文件；`git status` 提交后仅剩 `?? config/2.mp4`、`?? config/test.nv12`（本机素材，有意不入库） | ✅ 通过 |
| 2026-11-14 | **T6 通信层**（`src/comm/` → `libcomm_api.so`） | `make` → 0 error，新增 `out/lib/libcomm_api.so` + `out/bin/test_comm`；`run_t6_comm.sh` → **43 项 PASS / fail=0**（MQTT 分支临时起 broker 真跑 pub/sub）；`timeout 12 make run` → 4 路 23.9~29.9fps、`FreeMem: 释放 50 块`、正常退出（见 5.21） | ✅ 通过（未接主链路） |
| 2026-11-14 | **两进程拆分 + 进程可选编译**（`evs_media` / `evs_comm` + 兼容壳 `EdgeVisionService`） | `make` → 0 error（`out/bin/{evs_media,evs_comm,EdgeVisionService}`）；`-DEVS_PROCESS=media` / `comm` 两棵独立构建树产物正确，未选中的 target 仍可 `--target` 构建；`make media` / `comm` / `proc PROC=comm` / `proc PROC=all` 全 rc=0；`make run-media` → 4 路 `实测=23.82fps` + `FreeMem: 释放 50 块` + 正常退出；`make run-comm` → 有 broker `cmd → running` 且收到 `evs/v1/media/evt/heartbeat size=17`，无 broker `Connection refused` 后正常退出（见 5.22） | ✅ 通过 |
| 2026-11-15 | 内核中断实测（面试材料取证：4 路 12s 跑前 / 跑后取 `/proc/interrupts` 差值） | `timeout --preserve-status -s INT 12 ./bin/evs_media ../config/node.json` → `rc=0`、4 路 23.95~29.84fps、`FreeMem: 释放 50 块`；`rkvenc-core` 两核合计 **+1224**（≈1 次/帧），`vepu` / `rkvdec-core` / `rga2` / `rga3` 均 **0**；`dmesg` 确认 `mpp_rkvenc2 rkvenc-ccu`、`rockchip-mipi-csi2-hw ... v4l2_dev:mipi0-csi2-hw` probe 成功；`uname -r` = `6.1.99-rockchip-rk3588`、GICv3、8 核 | ✅ 通过（数据回填 `docs/interview/INTERVIEW.md` §5.8；纯文档改动，无代码变更） |
| 2026-11-15 | **升级骨架落地**（`src/upgrade/` → `libupgrade_api.so` + `evs_upgrade`） | `make` → `[100%] Built target EdgeVisionService`，新增 `out/lib/libupgrade_api.so` + `out/bin/evs_upgrade` + `out/bin/test_upgrade`；`-DEVS_PROCESS=upgrade` 独立构建树 → 只出 `evs_upgrade`（media/comm 不编）；`run_t7_upgrade.sh` → 单元 **146 项 PASS** + CLI **13 项 PASS**（见 5.25） | ✅ 通过（解包 / systemctl / 帧率仍是桩，`--apply` 必以 `E_NOTIMPL` 收尾） |
| 2026-11-15 | 升级进程真实配置冒烟 + T6 回归 | `make run-upgrade ARGS="--status"` → `rc=0`：`../config/upgrade.json` 解析成功；`/opt/edgevision` 无写权限 → 打 `目录布局不完整 … 状态将不持久化` 后继续；打印 `OpenSSL 编译期/运行期 = 3.5.4`（头库一致）+ 槽位/状态/水位全字段；`run_t6_comm.sh` 复跑仍 43 项 PASS | ✅ 通过（非 root 降级路径符合预期） |
| 2026-11-15 | **三进程开机自启**（`scripts/deploy/` 5 个 unit + `install.sh`）+ 通信协议设计稿 `DESIGN_IPC.md` | `bash -n install.sh` rc=0；`install.sh install --dry-run` → 5/5 unit 渲染成功、`systemd-analyze verify` **0 条项目相关告警**（systemd 249，1 行系统 unit 权限噪音被过滤）；修正 `StartLimit*` 必须在 `[Unit]`（放 `[Service]` 实测告警 `Unknown key`）；**未执行真实安装**（需 sudo，属运维动作）；设计稿明确「未落代码」（见 5.26） | ✅ 通过（产物就绪，未实装） |
| 2026-11-15 | **`make run-all`：三进程一键起停**（`scripts/run/run-all.sh` + `make run-all` / `make logs`） | `bash -n` rc=0；`make -n run-all` 展开为 `bash scripts/run/run-all.sh out`；`make run-all` → media 出帧 29.7/23.9 fps、comm/upgrade 报 broker 未起但继续 → `pkill -INT` → 三个 rc=0、`pgrep` 无残留、`MAKE_RC=0`；`kill -KILL` media → 捕获 rc=137 → `exit=1` 无残留；`make logs` 输出三份日志（见 5.27） | ✅ 通过（开发态入口；生产仍用 systemd） |
| 2026-11-30 | **`make delete-record`**（清 `out/recordings` 录像产物） | `make -n delete-record` / `make help` / `make info` 展开符合预期（`REC_DIR = out/recordings`）；真实录 1 段 `ch0_20261130_154523.mp4`（2.4 MB，SIGINT 收口）→ `make delete-record` 打印「共 1 个文件 / 2.4M」+ 目录消失 + `RC=0`；重复执行「没有 out/recordings，无需删除」+ `RC=0`；`REC_DIR=/` → 拒绝执行 `RC=2`（见 5.32） | ✅ 通过 |
| 2026-12-02 | **OSD 配置外置 `config/osd.json` + 通用 `include` 机制** | `cmake --build out -j8` RC=0；`run_t3_node_json.sh` **116 项 PASS / fail=0**（新增 B2 段 8 项：include 已展开 + 内容正确 + 元素数证明未合并）；`run_t9_osd.sh` **172 项 PASS**；`run_t8_deps.sh` 13/13；`run_t2_node_config.sh` ALL PASS；`evs_media` 日志两行 `[configmgr] … ← channels["0"]` / `← general`；`.nv12` 帧级采样：general 三元素全中、`channels["0"]` 的 general box 命中 **0/116**（替换而非合并）（见 5.38） | ✅ 通过 |
| 2026-12-02 | **文档全量对齐 S6（根目录 + 索引 + 计数）**：根 `README.md`（新增「叠加（OSD）」行、自检补 T9、索引补 `module_osd/`、`config/` 行补 `osd.json`/`upgrade.json`/`mosquitto.conf`、末尾基线改 2026-12-02）、`AGENTS.md` / `.clinerules/00-handoff.md`（S0–S5 → **S0–S6**、191 → **256**、T8 12 条 → **13 条**）、`docs/README.md` + `docs/design/DESIGN_OSD.md` + `docs/design/README.md`（S0–S6）、`docs/ARCHITECTURE.md`（目录树补 `module_osd/`、T8 12→13 条）、`docs/STATUS.md`（新增叠加节点行、T1–T9 共 **722** 项、T3 104→116、T8 12→13）、`docs/ops/COMMANDS.md`（T3 期望 116、补 T9、八套）、`docs/interview/INTERVIEW.md` / `README.md`（深入 22 → **28** 题、基线改 `14c00ab` + OSD 工作树）、`scripts/tests/README.md`（T3 105→116、T9 172→256 + M 段覆盖）、`src/README.md`（节点列表六个） | 复跑取证：`run_t9_osd.sh` → `T9 OSD: ALL PASS`，`[PASS]` 行 **256 / FAIL 0**；`run_t3_node_json.sh` → `passes=116 fails=0 skips=0`；`run_t8_deps.sh` → `PASS=13 FAIL=0 SKIP=0` + `T8 DEPS: ALL PASS`。残留扫描：`grep -rn 'S0–S5\|453\|七套\|passes=104\|12 条 readelf'`（排除 `3rdparty/` 与 TESTLOG 历史小节）**0 命中** | ✅ 通过（纯文档，无 C++ / CMake / 配置改动，未重新编译） |
| 2026-12-03 | **指令协议（按组件分文件）**：新增 `src/comm/protocol/{cmd_protocol.{h,cpp},media_protocol.{h,cpp},comm_protocol.h,upgrade_protocol.h,README.md}`（comm / upgrade 为空骨架） | 按本轮约定**未接总线、未进 CMake**；仓库外验收程序 `/tmp/t_cmd_protocol.cpp`：`g++ -std=c++14 -Wall -Wextra -Wswitch -I src/common -I src/comm/protocol -o /tmp/t_cmd …` → **BUILD_RC=0**（0 warning）；`/tmp/t_cmd` → **RESULT: PASS (fail=0)**：8 条正向（五条命令 + 预留，逐条打印 `selector` 与 patch 形状）、10 条负向（`v=2` / 跨段 `target` / 未知助记符 / `0x0400` / `size=5000` / 类型不符 / `osd.enable` 带 selector / `osd.element.color` 缺 selector / `query` 带值 / `0x0100`）+ 回执编码 + `Encode→Decode` 往返（见 5.42） | ✅ 通过（协议层自洽；patch 形状已按 `osd_params.cpp:975`（顶层 `enable`）与 `:1052`（`elements[].select` + 字段合并）核对，**未真跑 OSD 节点**） |
| 2026-12-03 | **文档止损 + 义务分级**（用户选 4+1+2）：新建 `docs/history/WORKLOG.md`（收编 `.clinerules` / `AGENTS.md` 里全部「工作树追加 / 已入库追加」段落，9 条 + 1 补记，**逐字未删**）；两份入口文件改为「指针 + 跳读表 + 硬约束 12 条 + 收尾」；`docs/HANDOFF.md` 新增 **§2.10 文档义务分级（L-A / L-B / L-C）** + §2.9 自检项 + R5 表登记 `WORKLOG.md` + R6 第 2 条改为按级回写；`docs/README.md` 索引表 / 目录树 / 维护规则同步 | 体量：`AGENTS.md` 36 行 20,604 B → **35 行 2,415 B**（-88%）、`.clinerules/00-handoff.md` 88 行 25,371 B → **63 行 5,764 B**（-77%）、`WORKLOG.md` 新建 61 行 19,564 B（两份合计 45,975 B → 27,743 B，-40%，且由"两份近似拷贝"变为"一份真源 + 两份入口"）；协议层复验：`g++ -std=c++14 -Wall -Wextra -Wswitch -I src/common -I src/comm/protocol -o /tmp/t_cmd2 /tmp/t_cmd_protocol.cpp src/comm/protocol/{cmd_protocol,media_protocol}.cpp` → **BUILD_RC=0**（0 warning）、`/tmp/t_cmd2` → **RESULT: PASS (fail=0)** / `RUN_RC=0`（8 正向 + 10 负向 + 回执 + `Encode→Decode` 往返，与 §5.42 记录一致） | ✅ 通过（纯文档，未改 C++ / CMake / config，未重新编译工程；本轮自身按 §2.10 判 = **L-A**，仅该级要求的一行） |
| 2026-12-04 | **文档全量对齐「构建戳跟编译走」（根目录 + 索引 + 计数）**：根 `README.md`（进程形态「骨架」→ 已落地、升级行补 264 项 + 每进程版本号 + `.build_stamp`、主要缺口去掉「解包/systemctl 未实现」、`make package` 用法与版本语义、自检 264/17、索引 722 → **831**、末尾基线 2026-12-04）、`src/README.md`（`evs_upgrade` 桩 → 已落地、`libupgrade_api` 补 6 个模块、T7 247 → **264**）、`docs/STATUS.md`（814 → **831**、T7 247 → **264**、§1 升级行补「版本与判重」段）、`docs/ops/COMMANDS.md`（新增 **§1.2 打包发版**+目录项）、`src/upgrade/toolkit/README.md`（`<ver>` 来源 + 原地覆盖）、`scripts/README.md` / `scripts/tests/README.md`（T7 264、rollback 已真实现）、`scripts/deploy/README.md`（`OnFailure` 现状措辞）、`docs/README.md`（两篇设计去掉「骨架/桩」）、`docs/design/README.md` + `docs/design/ROADMAP.md` + `docs/design/DESIGN_UPGRADE.md` + `docs/design/DESIGN_PROCESS_SPLIT.md`（状态行/现状列去「骨架·仍是桩」、T7 247 → **264**）、`src/upgrade/README.md`（§7.11 补 B38 引用）、`docs/HANDOFF.md` §0（工作树 干净 → **54 项未提交**）、**新增** `BUG_CASES` §2.38（B38）+ §1 索引行 + `INTERVIEW` §4.44 + 速查表 3 行 | 残留扫描：`grep -rn '\b146\b\|\b247\b\|\b814\b\|\b722\b' --include='*.md' .`（排除 `3rdparty/` 与 TESTLOG/BUG_CASES 历史记录）→ 仅剩历史记录本身的原始口径，当前口径全部 264 / 831；`grep -rn 'E_NOTIMPL' --include='*.cpp' --include='*.h' src/upgrade src/main/upgrade` → 只剩 `upgrade_types.h/.cpp` 的枚举定义与字符串表（无桩调用），据此把「解包/systemctl 仍是桩」全部改写；`git diff --check` → 0 空白错误 | ✅ 通过（纯文档，未改 C++ / CMake / config / Makefile，未重新编译；本轮按 §2.10 判 = **L-A**） |
| 2026-12-05 | 规则增补：终端用完即删 / 优先复用空闲终端 | 文档改动：`.clinerules/01-terminal.md` §1 加 2 条规则、`docs/ops/COMMANDS.md` 新增 §13.5（判据 + 命令）；`git diff --check` 通过；**未改代码 / 配置，未编译** | ✅ 文档一致（规则类改动，无运行验证需求） |
| 2026-12-05 | **AI 检测节点选型（`DESIGN_AI.md` 初稿）** | 仓库外探针（不进 CMake）：`/tmp/rga_bench`（`pool::FrameMemAlloc` 的 MPP DRM fd → RGA，N=300）→ `NV12 1920x1080→RGB888 640x640 avg=1.734 ms`、`1280x720→640 avg=1.008 ms`、`1080p→320 avg=1.712 ms`；`/tmp/nms_bench{,_2}` → 后处理 `int8 直读 + class_filter = 0.095 ms`（fp32 80 类全扫 1.489 ms，**15.7×**）、`memcpy 1.17MB = 0.146 ms`；环境复核 `librknnrt version: 2.3.0`、`rknn_api.h` 确认缺失、`rga 1.9.1_[4]`、`FrameMemIsMpp=1`。三个探针 `rc=0` | ✅ 通过（纯文档 + 探针，**未改代码 / CMake / 配置，未重新编译工程**；按 §2.10 判 **L-B**，证据明细见 §5.63） |
| 2026-12-05 | **30 fps 硬指标基线（4 路并发实测 + RGA 分核确认）** | `cd out/bin && timeout --preserve-status -s INT 20 ./evs_media <绝对路径>/config/node.json` → 建成 4 条、`rc=0`、`FreeMem 完成`、无残留；ch0（1080p@30）主链合计 **18.621 / 18.759 / 40.466 / 19.231 ms**（帧间隔 33.33 → **余量 14.1–14.7 ms**）、实测 `29.34/29.74/29.92/30.55fps`；ch1~3 `23.79–24.07fps`（23.976fps 源上限）；**发现既有毛刺**：`rtsp0` 7.08 → **26.51 ms**、`vi3` → **24.38 ms**（与 AI 无关）；RGA 分核 API 确认（`im2d_type.h` `IM_SCHEDULER_RGA3_CORE0/CORE1/RGA2_CORE0` + `IM_CONFIG_PRIORITY`） | ✅ 通过（**未改代码 / 配置**；结论 = 30 fps 指标可保，核算见 DESIGN_AI §5.6，明细 §5.64） |
| 2026-12-05 | **P0 取证落地：RKNN 2.3.0 真实推理（首次拿到模型与头文件）** | 头文件 `rknn_api.h` 取 **tag v2.3.0**（35,551 B/803 行；master 版 `rknn_init_extend` 已变 → 不能用）；模型 `Qengineering/YoloV8-NPU@rk3588/yolov8n.rknn` **5,683,348 B**（`raw.githubusercontent` 卡死 64 KB → 改 `cdn.jsdelivr.net` 成功）；`/tmp/rknn_p0/rknn_probe` → `sdk api=2.3.0 drv=0.9.8`、输入 `[1,640,640,3] NHWC int8 zp=-128 s=1/255`、**输出 9 路**（3 尺度 × box64/cls80/sum1）、`rknn_run` **avg 18.031 ms / p99 26.810**、`rknn_inputs_set(UINT8)` **0.332 ms**；core_mask 1/3/7/0 = 20.56/22.62/18.49/20.43 ms；3 进程各绑一核 150 帧 → 墙钟 3.087 s = **145.8 fps**；`rga_probe` → `create_mem fd=7` + `set_io_mem ret=0` + `improcess` 直写 rknn fd `status=1`、NPU 输出随输入变化；但 **`imquantize` status=0（RGA3 不支持 nn）**、`improcess+nn` 静默忽略 offset（详见 §5.65） | ✅ 通过（探针全在 `/tmp/rknn_p0/`，**未改仓库代码/CMake/配置**；依赖副本落 `install/rk3588/{include/rknn,lib}`，`.gitignore` 内不进 git；按 §2.10 属 **L-B**） |
| 2026-12-05 | **文档「易变值写死」清理 + 推送状态订正**（3 提交） | 纯文档，三笔 `39d7fc5`（AI P0 取证 16 文件）/ `a9f6d3a`（校准点回写 7 文件）/ `32af2b4`（推送后订正 3 文件），已全部推 `origin/rk3588`。改动：① 代码校准点 `43383a2` → **`3cd5f4b`**（§0 事实卡 / §1.2 ×2 / 根 README / STATUS 头）；② 12 处「工作树未入库」→「已入库 `3cd5f4b`」；③ 6 处「1 笔纯文档未推」→「已全部推送、领先 0 笔（实时以 `git log --oneline origin/rk3588..HEAD` 为准）」；④ §0 里写死的 `HEAD = <hash>` **全部移除**，改为「以 `git log -1 --oneline` 为准」（自指字段：提交后必然指向旧值）；⑤ 附录 B 补 2026-12-05 一行并按 3 列表头对齐。校验：`git diff --check` clean · 全仓 `未推` / `a9f6d3a` 残留 **0** · README md 自检 **0 告警** · STATUS 仅剩 2 处旧行（单元格内含未转义 `\|`，非本轮引入）· `git ls-files install/` 为空（依赖副本不入库）· 无残留业务进程。中途踩坑 2 次并已修：两条 `git` 命令并行跑导致两笔合并成一笔（`--amend` 补 message）；`python3 -c "…"` 的反引号被 shell 命令替换吃掉，静默把 `` `3cd5f4b` `` 写成空（改用 `<<'PY'` heredoc + `chr(96)` 修回）。原理 → `INTERVIEW.md` §4.46 | 判级 **L-C**（改了校准点 + §0 表述规范），§0 / §1.2 / 附录 B / STATUS 已回写 |
| 2026-12-06 | **AI 检测节点 P2：推理打通**（RGA → `rknn_run` → DFL 解码 → `"ai"` 槽位） | 模型回落 `install/rk3588/model/yolov8n_rk3588.rknn`（5,683,348 B，md5 `83a34f14…`）；探针 bus.jpg → `4×person + 1×bus`（解码公式成立）；RGA 1080p→640 **1.789 ms**；`init` 首测通过（`api 2.3.0 / drv 0.9.8`）；RGA 分核实测**否决**（不设核 5873 job/s vs 强制单核 653 / 9×，`imconfig` 是线程级）；120 s soak：`infer=14.5~17.3 ms`、`det=1~3`、`out=get/release` **840/840**、`rga_fail=0 run_fail=0 dropped=0`；主链 `ai0=3~12 μs`；ch0 29.3~32.4 fps / ch1~3 23.82~24.09；线程 29；`FreeMem 50 块 / 150 槽位`；回归 T3 116 / T8 17 / T9 256 / T5 65 全绿；OFF+ON 两种构建 0 warning | ✅ 通过（判 **L-B**；一条有原理含量的排查另记 `BUG_CASES` §2.40 = RGA `wstride` 单位） |
| 2026-12-06 | **AI 多路压测 + 故障隔离**（B41 修复；熔断 / 看门狗 / 异常兜底） | 四路配置副本 `/tmp/ai4cfg`（ch1~3 也接 `ai`，`enable=true`，`class_filter=[]`）：**首轮抓到 B41**（1024×576 三路每帧 `参数越界`，`run=880 rga_fail=2846`，视频正常）→ 修闸门后 120 s：`run=3760`（31.3/s）、每路 `infer=15.3~18.5 ms`、`dropped=0`、`out=3760/3760`、`rga_fail=0`、fps 不掉、线程 32、RSS 169.4 MB；`EVS_AI_FAULT=run|rga` → 第 50 帧熔断 + 四路各一条"已熔断"；`hang:8000` → 看门狗 3007 ms 触发、`deinit` 打"有意泄漏 ctx"、进程正常退出；回归 T3 116 / T8 17 / T9 256 / T5 65；OFF+ON 构建 0 warning；默认配置 15 s 冒烟零 `[ai]` 行 | ✅ 通过（判 **L-C**：改了基线行为（`ai_preprocess` 闸门）+ 修 P1 级 bug；档案 `BUG_CASES` §2.41 / `INTERVIEW` §4.49·§4.50，明细 §5.68） |
| 2026-12-06 | **AI 检测节点 P3：画框（Y 平面）+ `report.detect` 上报** | OFF/ON 构建 0 warning + 协议 codegen `--check` 绿；像素探针 **17/17 PASS**；四路 16 s：`[ai0] draw=439 帧 上报入队=13 条（丢弃 0）`、`mosquitto_sub -t evs/v1/media/report/detect` 收 **36 条**（结构断言 0 失败）、`ai0=0.042 ms`、fps 29.63 / 23.83~23.99、`FreeMem 50 块/150 槽位`；RTSP 抓帧在上报框坐标处见 **20 行连亮块**（x≈338 长 955 / x=1273 长 397）；回归 T2 ALL PASS / T3 116 / T5 65 / T6（**带 broker**）/ T8 17 / T9 ALL PASS；默认配置冒烟只有 3 行 `[ai0]`（见 5.69） | ✅ 通过（判 **L-B**：新能力（画框 + 上报 + `CommBase::SendTo` + 协议表一行）+ 文档口径订正；未改基线行为，`enable=false` 与 P1 等价） |
| 2026-12-06 | **"配好了却没框"三层静默降级：定位 + 修复** | 复现：默认 `make` 产物 → `[ai0] 本构建未启用 RKNN` → 全程透传（`out/` 是 `BUILD_AI_RKNN=OFF`，且 `make CMAKE_FLAGS=...ON` 对已 configure 目录**不生效**）；改 ON 后 → `model=/opt/edgevision/models/…` **文件不存在** → 仍降级；再修路径 → `AiEngine 就绪 api 2.3.0 drv 0.9.8` + `infer=16.0ms rga_fail=0` 但 `det=0` → 画面无人。修复：`make info` 打印 `BUILD_AI_RKNN`、`config/ai.json`（model 指真实副本 / thickness 2→4 / 注释写死 reconfigure 与"只有 ch0 有 ai 节点"）、`module_ai/README §5.1` 四步排查表、`config/README §5.7` 加"`_comment` 也会展开"规则；期间自引入 B43（`_comment` 里 `${REPO}` 让整份配置被拒）已修。闭环验证：`record(nv12)` 原帧落盘扫 Y 平面 → 3 帧命中 `bbox x=0..319 y=141..493`、**上下各 4 行 / 左右各 4 列**（= `thickness=4`） | ✅ 通过（判 **L-B**：改默认配置值 + 构建辅助输出 + 排查文档；画框逻辑本身未动。档案 `BUG_CASES` §2.43 / `INTERVIEW` §4.52，明细 §5.70） |
| 2026-12-06 | **AI P4：抽帧 deadline 累加（7.5→8.0 fps）+ `run_t11_ai.sh` 落地** | 旧判据 `now - last >= 0.9*interval` + `last = now` 在 30 fps 栅格上把 125 ms 量化成 133 ms → 稳定 7.5 fps（§5.67 当时记为"接受"）。改 `AiNode::ShouldSubmit()`（纯函数，`next_due += interval`，落后 >1 间隔时重新对齐、不补跑）；新增 `scripts/tests/t11_ai.cpp`（76 项：配置 36 / 亮度 6 / 画框 15 / 调度 11 / 节点 8）+ `run_t11_ai.sh`（5 步：编译 → 离线断言 → 构建开关 → 配置自检 → `--run` 实跑）；T8 加 3 条 RKNN 边界断言（17/18/19）。证据：模拟 600 帧栅格 **新 160 / 旧 150**；实跑 `[ai] run=80 / 10 s = 8.0 fps` + `[ai0] draw=3`；`run_t11_ai.sh --run 10` **93 PASS / 0 FAIL / 0 SKIP**；T8 **20 PASS**；构建 0 warning | ✅ 通过（判 **L-C**：改抽帧基线行为 + 新构建 target；档案 `INTERVIEW` §4.53，明细 §5.71） |
| 2026-12-07 | **全项审计后的批量修复**：① T3 断言漂移（`elements.size()==3` 而 `config/osd.json` 的 ch0 段自 `b683b69` 起是 4 个元素）② T5 根本没有 target（`src/main/test` 被注释掉，`test_builder` 不在构建图里）③ `config/node.json` ch1~3 与 `config/ai.json` 写死本机绝对路径 ④ `run_t1/t5` 写死 `build/` 与 `make` 的 `out/` 分叉 | `make` RC=0 / 0 warning；**`make test` RC=0 全绿**（T11 101+19 / T1 / T2 / **T3 116-0-0** / **T5 65-0-2** / T6 / T7 / T8 20-0 / T9 ALL PASS）；相对路径生效证据 `[configmgr] pipelines[1].nodes[0].config.src: 相对路径按配置目录解析 "file:2.mp4" -> "config/2.mp4"`；`ffprobe config/2.mp4` = `h264 1920x1080 @30`；4 路冒烟 fps/内存见 §5.76 | ✅ 通过（判 **L-C**：改配置基线（素材源 + 三路宽高 fps）+ 构建开关 + 测试构建树；档案 `BUG_CASES` §2.45·§2.46 / `INTERVIEW` §4.55·§4.56，明细 §5.76） |
| 2026-12-07 | **交付文档集 `docs/delivery/`（纯文档）**：总览 `DELIVERY_OVERVIEW.md` + 三个技术专题 `TOPIC_PIPELINE.md` / `TOPIC_AI.md` / `TOPIC_UPGRADE.md` + 外场手册 `FIELD_DEBUG.md` + 验收边界 `ACCEPTANCE.md` + 索引 `README.md`（7 文件 / 1194 行）；同步 `docs/README.md`（§1 导航 / §2 目录树 + 分区判据 / §3 阅读顺序）、`docs/HANDOFF.md` §1.9 一行、`WORKLOG` 一条 | 文档自检：相对链接体检 **31 条 / 0 broken**（`python3` 正则扫 `](…)` 并 `os.path.exists`）；行尾空白 **0**；全文数字均取自已入库实测（§5.40 / §5.51–§5.76 / §5.63–§5.73），未实测项显式标"未实测"；`grep -rn '/mnt/nvme' docs/delivery/` 只剩 1 处（是"该 bug 的复验命令"原文），**无本机路径被当作可执行前提**。**未改代码 / 配置 / CMake，未重新编译、未重跑 `make test`** | ✅ 文档一致（判 **L-B**：新能力文档集，无运行验证需求） |
| 2026-12-08 | **RGA 电子变倍探针**（评估「VpssNode 直接调 RGA 做电子变倍」，用户提出的方向） | 仓库外探针 `/tmp/probe/zoom_bench.cpp`（`g++ -std=c++14`，链 `out/lib` 的 `libframe_pool_api` + `librga_api`，帧内存走**真实后端** `FrameMemIsMpp=1` / dma-buf `fd=8,9`，N=20）：一条 `blit(srect=ROI, drect=1920×1080)` 实测 **1.21 / 1.94 / 1.69 / 1.67 / 1.72 / 1.71 / 1.72 / 1.74 ms**（倍率 1.0 / 1.5 / 2 / 3 / 4 / 5 / 6 / 7），**8 倍 = `IM_STATUS_FAILED(EIO)`**（ROI 240×134→1080p，`rga_task_submit` 拒单）；对照 same-size blit **1.24 ms**、`crop_to_origin(960×540)` **0.37 ms** ⇒ 缩放本身几乎免费，成本主要是写满 1080p。正确性：1.0× 采样点 **0/4 失配**（纯拷贝通路无误）、UV 交织填充（U=100/V=150）在 1.0~7× **全部 OK**（不交换）；1.5~7× 的 3/4 "失配" 是双线性插值 ±1~3 的正常差（探针图案是 8 px 斜条纹），非错误 | ✅ 通过（**未改仓库代码 / 配置 / CMake**，探针与日志在 `/tmp/probe`、`/tmp/zoombench*.log`；按 §2.10 判 **L-A**）。结论：`plat::RgaInterface` **不需要新增"变倍"函数** —— `blit()` 的 `srect.w/h ≠ drect.w/h` 就是变倍；代价 ≈ **1.7 ms/帧 @1080p**；单次放大**上限 7×** |
| 2026-12-14 | **rockit SDK VI 实测（`3rdparty/rk3588/rockit-sdk/`，未入库试验）** | 探针 `3rdparty/rk3588/vi_probe.cpp`（`g++ -std=c++14 -Wall -I 3rdparty/rk3588/rockit-sdk/mpi/sdk/include -I …/lib/lib64 … -L …/lib/lib64 -lrockit` → 0 warning）；`LD_LIBRARY_PATH=3rdparty/rk3588/rockit-sdk/lib/lib64:install/rk3588/lib /tmp/vi_probe -d 0 -c 0 -w 640 -h 480 -t 1 -l 30 -n /dev/video0` → `SYS_Init/SetDevAttr/EnableDev/SetDevBindPipe/SetChnAttr/EnableChn` 全 **0**、`GetChnFrame` 30/30（640×480 NV12 460800 B，1293 ms ≈ 23.2 fps）、`ReleaseChnFrame`/`DisableChn`/`DisableDev` 全 0；1920×1080 3 帧 3110400 B 同样全 0；Y 平面统计 `mean=61.8 std=32.7`（真实场景，非灰帧）。**三个前提**：① `-n /dev/videoN` 必填（本板 `/dev/video0/1` 是 uvcvideo，不填时 `EnableChn=0xa0088010` / `failed to open camera`）；② `-t 1` MMAP（UVC 不支持 DMABUF：`VIDIOC_REQBUFS` → `Invalid argument`）；③ 库 `dlopen("libv4l2.so")`，系统只有 `libv4l2.so.0` → 需 `install/rk3588/lib/libv4l2.so` 软链（已建）；`libgraphic_lsf.so` / `librkAlgoDis.so` 缺失只是告警，不影响取流。库自报 `rockit version: git-65fc50e18 Thu Dec 12 15:08:21 2024` | ✅ 通过（判 **L-A**：未进 CMake / 未接总线，仅 TESTLOG L1 一行；**rkisp/MIPI sensor 路径未测**，本内核未暴露 rkisp 节点） |
















## 5. 详细记录（时间正序，新的追加在末尾）

### 5.1 L3 · 基线冒烟（2026-11-05）

- 代码基线：`rk3588 @ d158eca`
- 命令：
  ```bash
  cmake -S . -B build && cmake --build build -j"$(nproc)"
  ./build/run.sh EdgeVisionService
  ```
- 结果摘要：全量编译通过（含 `rtsp` 目标，因为 `build/CMakeCache.txt` 缓存了 `BUILD_RTSP_MODULE=ON`）；输出 `EdgeVisionService start`。
- 结论：✅ **可构建、可启动**。
- 未做 / 受限：`testnode` 需真实 `/dev/video0`，无设备时按 P0-2 崩溃属已知；x86 构建必然失败（P0-1）。
- 备注：本条为 HANDOFF §0/§1.5 既有事实的归档，**本轮未重跑**。

### 5.2 L2 · VpssNode 样板节点验证（2026-11-08）

- 代码基线：`rk3588 @ 7a2055b + 工作树`（`src/pipeline/module_vpss/` 未提交）
- 命令：
  ```bash
  cmake -S . -B build && cmake --build build -j"$(nproc)"
  # 临时测试程序：/tmp/vpss_test.cpp（未入库，随后已清理，命令不可复现）
  /tmp/vpss_test
  ```
- 结果摘要：透传模式 **78/78** 帧通过；转码模式 **78/78** 帧通过（每块都产出独立的输出帧）；非法配置（空指针 / 缺 `vpss` 段 / `dst_fmt` 乱填 / `align<=0`）**均不崩溃**且回退默认值；符号已导出。
- 结论：✅ 样板代码可用；`process_frame()` 仍是 `return true` 占位（等价透传），待 `pre::ImagePreprocessor` 像素实现后填。
- 未做 / 受限：测试程序是临时的 `/tmp/vpss_test.cpp`，**未入库**（结论留档，无法直接重跑）；未接入 `main_node.cpp`，未做多路/长跑验证。

### 5.3 L1 · `config/node.json` 语法与结构校验（2026-11-08）

- 代码基线：工作树（文件未提交）
- 命令：
  ```bash
  python3 -m json.tool config/node.json > /dev/null   # exit=0
  ```
- 结果摘要：语法合法；文件 236 行；4 条链路 `channel` 0/1/2/3，`stream` `ch0..ch3`，`vi` 与 `push` 宽高逐路一致。
- 结论：✅ 配置语法正确。
- 未做 / 受限：**程序尚未读取该文件**（`NodeConfigManager` 属 M1 的 T2，未实现），故"能被正确解析并生效"尚未验证 → 由 T2/T3 验收。

### 5.4 L1 · 建立测试记录机制本身（2026-11-08）

- 代码基线：工作树（**纯文档改动**，未触碰 `src/`、`CMakeLists.txt`）
- 命令：
  ```bash
  # 无构建/运行；仅文档改动
  git --no-pager status --short    # 确认改动范围：docs/ · AGENTS.md · .clinerules/ · config/node.json
  ```
- 结果摘要：新增本文；HANDOFF §1.4/§1.9/§2.2 第 9 条/R5/附录 B 同步；`.clinerules/00-handoff.md` 与 `AGENTS.md` 入口各加一条指向本文。
- 结论：✅ 机制生效（本文即自用示例）。
- 未做 / 受限：**本轮没有代码改动，因此没有构建/运行验证**；首次真正用它记录的是下一个任务（T1）。

### 5.5 L2 · T1 修 P0-6 / P0-7（RTSP 服务 key、ref_cnt 与入参校验）（2026-11-08）

- 代码基线：工作树（`rk3588`，基于 `d9f5ca2`）；改动 `src/platform/rtsp/zlm_push_server.{cpp,h}` + 新增 `scripts/tests/`
- 命令：
  ```bash
  cmake --build build --target rtsp -j"$(nproc)"   # EXIT=0
  cmake --build build -j"$(nproc)"                 # 全量 EXIT=0（含 testnode）
  ./build/run.sh EdgeVisionService                 # → EdgeVisionService start
  ./scripts/tests/run_t1_zlm_rtsp_key.sh           # 18 项断言，默认端口 18550
  ```
- 结果摘要：
  - `ALL PASS (fails=0)`；`out_code=nullptr` 不崩溃；空 `stream` / 0×0 / `fps=0` 均返回 `ZLM_ERR_INVALID_PARAM`
  - stop 之后同名流可重新注册（**旧实现此处永为 `ZLM_ERR_STREAM_EXIST`**）
  - 全部 stop 后 `streams=0 servers=0`，端口监听=0；重复 stop 幂等；已停句柄送帧回 `ZLM_ERR_NOT_FOUND`（不崩溃）
  - start/stop ×10：每轮 `streams/servers` 起 1 落 0
- 结论：✅ 通过。同一文件三处缺陷（同源）：
  1. **P0-6-a**：`zlm_rtsp_stop()` 用 `bind_ip + port` 拼流 key，而 `bind_ip` 从未被赋值 → key 为 `":8550"`，与注册时的 `"8550"` 不等，停止路径静默失效。改为 `RtspServerCtx`/`OneKeyStreamCtx` 自带 `key`，`ServerKey(port)` / `StreamKey(port,app,stream)` 成为唯一生成入口。
  2. **P0-6-b（本次新发现）**：重复注册分支在 `ref_cnt++` **之后**直接 `return`，每重复注册一次就漏一个服务引用 → 最后一个流 stop 时 `ref_cnt` 归不到 0、`mk_stop_all_server()` 永不执行、server 永久滞留（实测先出现 `streams=0 / servers=1`）。抽出 `ReleaseServerRef()` 作为唯一释放点（正常 stop / 重复注册回滚 / `mk_media_create` 失败三路共用）。
  3. **P0-7**：`!out_code` 判断移到最前并直接返回，不再"先判空、后解引用"。
  - 同因附带修复：`zlm_rtsp_stop()` 与 `zlm_rtsp_input_encodeData()` 原先直接 `static_cast` 解引用句柄；stop 真正生效后，对已停句柄再 stop / 再送帧即 UAF。改为先按指针在表内定位，命中才访问成员。
  - 新增只读自检接口 `zlm_rtsp_stream_count()` / `zlm_rtsp_server_count()`（`zlm_push_server.h`）：两张表是文件内 `static`，不暴露就无法断言 T1 验收条件"stop 后两表为空"。
- 未做 / 受限：
  - 只验证同进程内单/双路起停，**未做 4 路并发与长稳**（属 M1 T8）；
  - `mk_stop_all_server()` 是进程级"停所有服务"，多端口会误伤 → **T4 `MediaServer` 必须收敛**（已在代码注释标注）；
  - 端口释放是**异步**的（监听 socket 由 ZLM 的 `TcpServer` 析构在 poller 线程关闭）：同一端口 stop 后立刻 restart 会 `bind: address already in use`，脚本做了 ≤3s 退避重试（10 轮共重试 8 次）。4 路共用 8550 时 server 只起一次，不受影响；但 T4 若按端口重建服务需考虑此约束。
  - `scripts/tests/` 依赖 `ss`（观察端口）与 `install/rk3588`（ZLMediaKit 头/库），x86 未验证。

### 5.6 L2 · T2 新增 `NodeConfigManager`（v1 解析 / 校验 / v0 适配 / 引用展开）（2026-11-08）

- 代码基线：工作树（`rk3588`，基于 `e9a620c`）；新增 `src/common/configmgr/{node_config.h,node_config_manager.h,node_config_manager.cpp}`，`src/common/CMakeLists.txt` 注册源文件与头路径；新增 `scripts/tests/{run_t2_node_config.sh,t2_node_config.cpp,fixtures/*.json}`（7 份样例配置）
- 命令：
  ```bash
  cmake -S . -B build && cmake --build build -j"$(nproc)"   # 全量 EXIT=0（含 testnode）
  ./build/run.sh EdgeVisionService                          # → EdgeVisionService start
  ./scripts/tests/run_t2_node_config.sh                     # 53 项断言
  ```
- 结果摘要：`ALL PASS (fails=0)`，`EXIT=0`：
  - **v1 正常样例**：2 条链路，`name` 缺省 = `type`、节点继承链路 `channel`、`enable:false` 生效、`NodeDesc.path` 记录字段路径（供 T5/T6 报错定位）
  - **引用展开**：整值 `${global.media.rtsp.port}` 展开为 **数字** `18500`（不是字符串 `"18500"`）；`global.media.rtsp.{port,app}` 在节点未写时自动注入
  - **拒绝路径 7 条，错误信息均带字段路径**：缺 `type`（`pipelines[0].nodes[0].type`）、`channel` 重复（`pipelines[1].channel`）、节点 `port` 与 global 冲突（`pipelines[0].nodes[1].config.port`）、`fps=0`（`...config.fps`）、同链路内节点重名导致队列名撞车（`pipelines[0].nodes[1].name`，"队列名 = name + channel"）、JSON 语法错误（带行列）、文件不存在
  - **快照语义**：连续 7 次加载失败后仍保留上一次成功的快照（2 条链路 / 端口 18500），失败不污染已生效配置
  - **v0 适配**：`config/push.json` → 1 条链路 3 节点（`vi` → `push(name=rtsp)` → `print`，与今天 `main_node.cpp` 装配一致）；池参数 50 / 20（与现状代码默认值一致）
  - **`load_with_fallback()`**：`node.json` 与 `push.json` 同时存在时优先 `node.json` 并打印"已忽略 push.json"；显式传路径时只认它、不回退
  - **真实 `config/node.json`**：4 条链路，`blocks=64`、`queue_depth=8`、`quota=10`、端口 8550、images 1 项
- 结论：✅ 通过。T2 验收条件（"v1 正常 / 缺 type / 重名 / 端口冲突 4 份样例正确接受与拒绝、错误信息带字段路径"）已全部覆盖并扩大为 7 条拒绝路径 + 3 组正向用例。
- 未做 / 受限：
  - **尚未接入 `main_node.cpp`**（按计划 T6 才替换装配），故"配置真的驱动起链路"未经运行验证 → 由 T5/T6/T7 验收；
  - 未知 `type` 本层**只记录不报错**（`vi/vpss/push/print` 之外一律放行），合法性由 T5 `NodeFactory` 负责（职责分离）；
  - 端口只校验"节点 `port` 必须等于 `global.media.rtsp.port`"；`app/stream` 重复、两路抢同一设备属 T15；
  - 数值上限（宽高 ≤8192 且偶数、`bitrate ≤200000`、`gop ≤10000`、`interval ≤100000`）经代码走查确认，未逐项构造用例（`fps` 上下界已有用例）；
  - `v0` 适配只覆盖当前 `push.json` 的字段集合；若 `push.json` 增加新字段，需同步 `ParseV0`。

### 5.7 L2 · T3 `config/node.json` 定稿（4 路：1 摄像头 + 3 路 mp4）（2026-11-08）

- 代码基线：工作树（`rk3588`，基于 `e0ce88f`，T2 的 `NodeConfigManager` 可用）；本任务**只改配置与测试脚本，未改 C++ 源码**
- 命令：
  ```bash
  python3 -m json.tool config/node.json > /dev/null   # JSON 语法
  ./scripts/tests/run_t3_node_json.sh                 # 104 项断言（含 ffprobe 交叉校验）
  ./build/run.sh EdgeVisionService                    # 冒烟
  ```
- 结果摘要：
  - **素材实测**（`3rdparty/rk3588/ffmpeg/bin/ffprobe`）：`build/file/test1~3.mp4` = hevc **1024×576 @23.976fps**，8888s / 213098 帧；脚本四舍五入取 24 作为交叉校验期望值
  - **配置按实测改定**：ch1~ch3 的 `vi`/`push` 宽高 `1280×720 → 1024×576`（`FfmpegCapture::transfer_frame` 不缩放，尺寸不符必花屏）、`fps 30 → 24`（`PushNode` 用 `1000000/fps` 推算流时间戳，配 30 会使时间戳比真实采集节奏快 20%，播放端表现加速/抖动）；`vi.src` 补 `file:` 前缀（原为本地改的无前缀绝对路径，不符 DESIGN §5.4 前缀规则）；ch0 保持 `dev:/dev/video0` + 1920×1080@30 与码率 4096 不变
  - **脚本结果**：`==== T3 node.json 自检结果: passes=104 fails=0 skips=0 ====`，`SCRIPT_EXIT=0`。六组断言：A 加载/global 段（4 链、port 8550、app live、blocks 64、queue_depth 8、quota 10、images 1×nv12 1920×1080）；B 链路结构（ch0 4 节点含 vpss 且 `enable=false`、ch1~3 各 3 节点、name/channel/enable）；C `vi.src` 前缀与 `loop`（ch0 `dev:` 不写 loop、ch1~3 `file:` 且 `loop=true`）；D vi↔push 参数一致 + push 段 `port`/`app` 等于 global（原文里 push 不写 port/app）+ 队列名全局唯一（13 个）；E 与 ffprobe 实测比对；F 与 v0 `config/push.json` 逐字段等价
  - **素材缺失分支**：把 3 个 `src` 指向不存在文件后再跑 → `passes=95 fails=0 skips=1`，`EXIT=0`（E 段打印 SKIP，其余断言照常）
  - **与 v0 等价**：ch0 的 `push` / `print` 段 14 个字段与 `config/push.json` 完全一致（`port` / `app` 由 `global` 注入后也相等），即「v1 的 ch0 = 今天的单链路」
  - 冒烟：`./build/run.sh EdgeVisionService` → `EdgeVisionService start`
- 结论：✅ 通过（**配置层**）。T3 验收条件「4 路结构正确 + 用 v1 跑起来与 v0 单路现象一致」中，结构部分已全量断言，等价性以字段级断言替代，运行部分受限见下。
- 未做 / 受限：
  - **"真的跑起来"未验证**：`main_node.cpp` 仍只装配 v0 单链路（T6 才换 `PipelineBuilder`），`ViNode::run()` 仍硬编码 `CAPTURE_V4L2` + `/dev/video0:640:480:NV12:30`（T7 才解析 `vi.src`），`FfmpegCapture` 仍不 loop（T7b）→ 「4 路同时出流 + `rtsp://<ip>:8550/live/ch0..ch3`」的端到端验证必须等 T6/T7b 之后
  - `global.pool.{blocks,queue_depth,quota_per_channel}` 仍是"配置里写了但无人读"（T10a）
  - `vi.loop: true` 当前无实现（T7b）；ch1~ch3 要播到 8888s 末尾才会暴露问题
  - 素材是**本机绝对路径**（`/mnt/nvme/workspace/EdgeVisionService/build/file/testN.mp4`），`build/` 不入库 → 换机器 / 重 clone 需自备同名文件或改路径（已写入配置 `_comment`）
  - 三路素材是同一文件的副本，画面无差异，肉眼无法区分通道 → 排查串流问题只能靠 `stream` 名与日志

### 5.8 L2 · T5 `NodeFactory` + `PipelineBuilder`（配置驱动的装配与拓扑校验）（2026-11-08）

- 代码基线：工作树（`rk3588`，基于 `0635ad1`；本次提交为 `b461ece`，其后的纯 `docs:` 提交不改变本记录）
- 改动：新增 `src/pipeline/node_factory.{h,cpp}`（type→节点单例注册表，内置 vi/vpss/push/print）与 `src/pipeline/pipeline_builder.{h,cpp}`（拓扑校验 + 装配 + 连线 + 批量启停 + 计数/错误），`src/pipeline/CMakeLists.txt` 加 2 个源文件并 `PUBLIC` 链 `common_api`（builder 读 `NodeConfigManager`，需符号 + `configmgr` 头路径）；`src/main/test/CMakeLists.txt` 新增 `test_builder` target；新增 `scripts/tests/t5_builder.cpp`（64 断言）与 `scripts/tests/run_t5_builder.sh`
- 命令：
  ```bash
  ./scripts/tests/run_t5_builder.sh      # generate + 编译 test_builder + 运行
  ./scripts/tests/run_t3_node_json.sh    # 回归
  ./scripts/tests/run_t2_node_config.sh  # 回归
  cmake --build build -j"$(nproc)"       # 全量
  ./build/run.sh EdgeVisionService       # 冒烟
  ```
- 结果摘要：
  - `==== T5 builder 自检结果: passes=64 fails=0 skips=2 ====`，`EXIT=0`。八组：A `NodeFactory` 14 项（未知 type 返回 `nullptr` 并报出已注册类型、重复注册被拒且不覆盖内置、空 type / 空 creator 被拒）；B `check_order` 拓扑规则 10 项（R1 空链 / 单节点、R2 首节点非 vi、R3 末节点非 push|print、R4 vi 非首位、R5 print 非末位，错误均带 `pipelines[i].nodes[j]` 字段路径）；C `build_one` 装配 13 项（节点数 / 全名 / channel 透传 / 正反向连线 / 失败不留半条链）；D 调用顺序与配置透传 6 项（`create` → `set_data` 各一次，收到 T2 包装后的配置原文）；E 真实 `config/node.json` `build_all` 10 项；F 单链失败隔离（N3）8 项；G 启停边界 3 项 + 2 SKIP；H 同配置重复 build 2 项
  - **真实配置装配**：`ch0[0] vi0 -> vpss0 -> rtsp0 -> print0`、`ch1[1] vi1 -> rtsp1 -> print1`、`ch2` / `ch3` 各 3 节点，`[builder] 汇总: 建成 4 条, 失败 0 条, 跳过 0 条`；连线数 = Σ(节点数−1)
  - **N3 部分失败**：1 条合法 + 1 条未知 type（`vpsss`）+ 1 条无末端节点 → `建成 1 条, 失败 2 条, 跳过 0 条`，两条失败各留一条带字段路径的错误，合法链路照常建成
  - 回归：T3 `passes=104 fails=0 skips=0`、T2 `ALL PASS (fails=0)`，两者 `EXIT=0`；全量 `cmake --build` 通过，`run.sh EdgeVisionService` → `EdgeVisionService start`
- 结论：✅ 通过（**装配层**）。`config/node.json` 现在能直接驱动出 4 条已连线的链路对象；拓扑错误在 build 阶段拦截，单链失败不牵连其它链。
- 未做 / 受限：
  - **只 build，不 start**：`start_all` / `stop_all` 的顺序（终点先起、源头先停）会真拉 `/dev/video0` 并占 RTSP 端口，属端到端，留 T6/T7 板端验（G2 / G3 两个 SKIP 即此项）
  - `main_node.cpp` 仍是 v0 手写单链路，**未接入 builder**（T6）
  - `ViNode` 仍硬编码 `CAPTURE_V4L2` + `/dev/video0:640:480:NV12:30`，不解析 `vi.src`（T7）；`FfmpegCapture` 不 loop（T7b）
  - `global.pool.{blocks,queue_depth,quota_per_channel}` 仍无人读（T10a）

### 5.9 L2 · T6 `main_node.cpp` 改为「配置 → 进程资源 → builder → SIGINT 优雅退出」（2026-11-08）

- 代码基线：工作树（`rk3588`，基于 `b461ece`）
- 改动：`src/main/test/main_node.cpp` 重写（116 行）。删除 v0 手写装配（3 个 `make_shared` + 2 次 `link_to` + `load_push_config()` 候选路径逻辑）、`while(1)` 死循环与**永不执行**的 `stop()`；改为 `NodeConfigManager::load_with_fallback(argv[1])` → `MemManager::MemInit()` → `PipelineBuilder::build_all()`（单链失败只告警）→ `std::signal(SIGINT/SIGTERM)` → `start_all()` → `while (g_run) sleep 200ms` → `stop_all()` → `sets.clear()` → `FreeMem()` → `return 0`。信号处理只写 `volatile sig_atomic_t g_run`（异步信号安全）。入口不再出现任何节点名/设备路径（M1 验收第 7 条）
- 命令：
  ```bash
  cmake --build build -j"$(nproc)"                                   # 全量编译
  timeout --preserve-status -s INT 12 ./build/run.sh testnode /abs/config/push.json   # v0 单链路 + 优雅退出
  timeout --preserve-status -s INT 14 ./build/run.sh testnode /abs/config/node.json   # v1 四路 + 优雅退出
  ./scripts/tests/run_t5_builder.sh ; ./scripts/tests/run_t3_node_json.sh ; ./scripts/tests/run_t2_node_config.sh
  ./build/run.sh EdgeVisionService                                   # 冒烟
  pgrep -af testnode                                                 # 残留检查
  ```
- 结果摘要：
  - **v0 单链路（真拉 `/dev/video0` 12 秒）**：`[builder] 汇总: 建成 1 条, 失败 0 条, 跳过 0 条` → `successfully open stream:/dev/video0:640:480:NV12:30, output=1920x1080` → `[print0] frame#330 … 实测=29.85fps`（全程稳定 29.8–29.95fps）→ SIGINT → `[main] 收到退出信号，开始有序退出` → `[vi0] VI Node Stopped.` → ZLM 媒体注销（`fmp4/rtmp/rtsp/ts` 四条 schema）+ `Close tcp server [::]: 8550` → `[rtsp0] Push Node Stopped.` → `[print0] Print Node Stopped.` → `[main] FreeMem 完成，进程正常退出` → **`EXIT=0`**，`pgrep` 无残留
  - **停止顺序证据**：`vi0 → rtsp0 → print0`（正序，源头先停），与启动日志的逆序 `print0 → rtsp0 → vi0` 相反 —— T5 的 `start_all`/`stop_all` 顺序在真实节点上成立（**关闭了 T5 的 G2/G3 两个 SKIP 的一半：顺序已实测，`MediaServer::shutdown` 那一跳等 T4**）
  - **v1 四路**：`建成 4 条, 失败 0 条, 跳过 0 条` → 4 条链全部 `start_all` 成功（`[main] 4 条链路已启动`）→ SIGINT → 逐链正序停止（ch0：`vi0 → vpss0 → rtsp0 → print0`，ch1/2/3：`viN → rtspN → printN`）→ `FreeMem 完成` → `EXIT=0`，无残留
  - **已知限制按预期暴露**：ch1~ch3 三路 `open file failed:/dev/video0:640:480:NV12:30`（4 条 `vi` 都硬编码同一设备）→ 属 P0-2 / T7 范围，**不是 T6 引入的回归**（旧 main 同样硬编码，只是旧 main 只有一路）
  - 回归：T5 `passes=64 fails=0 skips=2`、T3 `passes=104 fails=0 skips=0`、T2 `ALL PASS (fails=0)`，三者 `EXIT=0`；全量 `cmake --build` 通过；`run.sh EdgeVisionService` → `EdgeVisionService start`；`git status --short` 仅 `M src/main/test/main_node.cpp`
- 结论：✅ 通过（**进程编排层**）。T6 验收三条全部实测：Ctrl+C（等效 `SIGINT`）后 ① `stop_all` 执行（有逐节点 `Stopped` 日志）② `FreeMem` 执行（有 `[main] FreeMem 完成`）③ 进程 `EXIT=0`。`config/node.json` 现在**单独**决定跑几条链路，加一路只改配置。
- 未做 / 受限：
  - **4 路同时出帧未验证**：`ViNode::run()` 仍硬编码 `CAPTURE_V4L2` + `/dev/video0:640:480:NV12:30`（P0-2 / T7），ch1~ch3 必然打不开设备；同时 `ViNode` 只读 v0 的 `push` 段，`vi.width/height` 未生效（日志恒为 `1920x1080 fps=30`）
  - **`MediaServer::shutdown()` 那一跳不存在**：T4（媒体服务上提）未做，ZLM 仍由 `PushNode::stop()` 内部 `zlm_rtsp_stop()` 关闭，效果等价但归属未变；T4 完成后退出序列要补 `MediaServer::shutdown()`（DESIGN §5.5 第 5 步）
  - `MemInit()` 仍用默认 50 块（`global.pool.*` 未接线，T10a）；本次日志里 `[main] 注意: pool.blocks … 尚未接线（T10a）` 即为此提示
  - 真终端 Ctrl+C 与 `timeout -s INT` 等效（`run.sh` 末行是 `exec`，SIGINT 直达二进制），未另做终端手工验证

### 5.10 L2 · T7 `ViNode` 按 `vi.src` 前缀选采集实现 + 修 P0-2（2026-11-09）

- 代码基线：工作树（`rk3588`，基于 `33d6690`；T6 代码校准点 `29ab58b`）
- 改动：`src/pipeline/module_vi/module_vi.{h,cpp}`
  - 新增匿名命名空间 `ResolveSrc()`：按**前缀**判采集实现（`dev:`→V4L2；`file:` / `rtsp://` / `rtmp://` / `http://` / `udp://`→FFmpeg；无前缀按老规则兜底：`/dev/video*` 当 V4L2，其余当本地文件）。`dev:` 只写设备路径时补成 V4L2 契约的 5 段 `设备:宽:高:格式:fps`（默认 `:640:480:NV12:<vi.fps>`）；写了一半（如 `dev:/dev/video0:640`）直接报错，不猜
  - `set_data()`：优先读 `vi` 段、回落到 `push` 段，支持对象或单元素数组；`src` 解析失败只告警，**不静默降级**到默认源
  - `run()`：改用 `CreateCapture(m_capture_type)`；`m_capture == nullptr` 时报错并退出本节点线程（**P0-2**：不再空指针解引用）；`open()` 失败分支补 `m_queue.release(block)`（§2.4 取块必有归还）
  - 兼容性：`vi.src` 缺省（v0 `push.json` 合成的 vi 段没有 src）→ 仍走 `/dev/video0:640:480:NV12:30`，行为与 T7 之前一致
- 命令：
  ```bash
  cmake --build build -j"$(nproc)"
  timeout --preserve-status -s INT 12 ./build/run.sh testnode /abs/config/push.json           # v0 不变性
  timeout --preserve-status -s INT 14 ./build/run.sh testnode /abs/config/node.json            # v1 四路（1 V4L2 + 3 FFmpeg）
  timeout -k 5 --preserve-status -s INT 8 stdbuf -oL ./build/run.sh testnode /tmp/t7_fail_dev.json   # 设备不存在
  timeout -k 5 --preserve-status -s INT 8 stdbuf -oL ./build/run.sh testnode /tmp/t7_fail_file.json  # 文件不存在
  ./scripts/tests/run_t5_builder.sh ; ./scripts/tests/run_t3_node_json.sh ; ./scripts/tests/run_t2_node_config.sh
  ./build/run.sh EdgeVisionService ; pgrep -af testnode ; ss -lntp | grep 8550
  ```
  （失败场景配置由 `config/node.json` 的 ch0 派生：只保留 `pipelines[0]`，把 `nodes[0].config.src` 分别换成 `dev:/dev/no_such_video:640:480:NV12:30` 与 `file:/tmp/no_such_clip.mp4`，生成到 `/tmp/t7_fail_{dev,file}.json`）
- 结果摘要：
  - **v0 不变性**：`successfully open stream:/dev/video0:640:480:NV12:30, output=1920x1080`，`实测=29.63~29.98fps`，SIGINT → `vi0 → rtsp0 → print0` 正序停止 → `FreeMem 完成` → `EXIT=0`
  - **v1 四路出帧（T7 主验收）**：`[ViNode] 采集源: dev:/dev/video0 -> CAPTURE_V4L2 (/dev/video0:640:480:NV12:30)`；ch1~ch3 `file:.../test{1,2,3}.mp4 -> CAPTURE_FFMPEG`；`[builder] 汇总: 建成 4 条, 失败 0 条, 跳过 0 条`；四路 `successfully open stream` 全成功（`vi1/vi2/vi3` 文件源 1024x576、`vi0` 设备源 1920x1080）；报表 `print0=29.96fps`、`print1=23.96fps`、`print2=23.93fps`、`print3=23.94fps`（与 ch1~ch3 配置 24fps 一致）；SIGINT → 四链正序停止 → `FreeMem 完成` → `EXIT=0`，`pgrep` 无残留、8550 已释放
  - **P0-2 同类路径（设备 / 文件打不开）**：`open v4l2 failed: No such file or directory` → `[vi0] open failed: /dev/no_such_video:640:480:NV12:30` → 节点线程退出（**无段错误**）→ SIGINT → `vi0 → vpss0 → rtsp0 → print0` 全部 `Stopped` → `FreeMem 完成` → `A_EXIT=0`；文件源同形（`[FfmpegCapture] Opening Local File: /tmp/no_such_clip.mp4` → `[vi0] open failed` → `B_EXIT=0`）
  - 回归：T5 `passes=64 fails=0 skips=2`、T3 `passes=104 fails=0 skips=0`、T2 `ALL PASS (fails=0)`，三者 `EXIT=0`；全量 `cmake --build` → `BUILD_EXIT=0`；`run.sh EdgeVisionService` → `EdgeVisionService start`；`git status --short` 仅 `M src/pipeline/module_vi/module_vi.cpp` + `M ...h`
- 结论：✅ 通过。T7 验收（`vi.src` 前缀 → 采集实现选择）与 **P0-2**（`nullptr` 采集的必现崩溃）均实测关闭；**四路同时出帧首次成立**（M1 验收第 1 条）。
- 未做 / 受限：
  - `FfmpegCapture` **不 loop**（T7b）：mp4 播完即断流，四路「30 分钟不 EOF 重播」未验证；文件源 `vi.width/height` 必须与文件实际分辨率一致（采集层不缩放）
  - `!m_capture` 分支（工厂返回 `nullptr`）在 RK 平台**不可达**（V4L2 后端已编入），本次以代码审查 + 上述 `open()` 失败路径动态覆盖；x86 侧复测需等 P0-1
  - `[vi0] open failed` 后该链路静默空转（下游无帧、RTSP 无输出），是否要「失败重试 / 拉黑该路」未定 → 归入 T10a 之后的稳定性任务
- 复测（2026-11-09，T7 提交 `eac4bb0` + 两次纯文档提交之后的 HEAD 复验）：
  ```bash
  cmake --build build -j"$(nproc)"                                                    # 增量：100% Built target（无编译错误/警告）
  timeout --preserve-status -s INT 14 ./build/run.sh testnode ../config/node.json      # 必须 ../config：run.sh 会切到 build/，显式路径不回退
  ./build/run.sh EdgeVisionService
  ```
  - `RUN_EXIT=0`；四路 `successfully open stream` 全成功（`vi0` 设备 1920x1080、`vi1~vi3` 文件 1024x576）；`[ViNode] 采集源:` 四行与配置一致
  - 报表：`print0=29.65~29.97fps`、`print1=23.90~23.96fps`、`print2=23.93~23.95fps`、`print3=23.90~23.97fps`
  - SIGINT → 逐链正序停止（`vi0 → vpss0 → rtsp0 → print0` → `vi1 → rtsp1 → print1` → …）→ `[main] FreeMem 完成，进程正常退出`
  - `pgrep -af testnode` → 无残留；`ss -lntp | grep 8550` → 空（端口已释放）；冒烟 `EdgeVisionService start`
  - 备注（用法坑，非缺陷）：`./build/run.sh testnode config/node.json` 少了 `../` 会得到 `[configmgr] 配置被拒绝 -> 找不到配置：config/node.json 不存在或内容为空（显式路径不回退）` 且 `EXIT=1` —— `run.sh` 切到 `build/` 后显式路径不回退是 T6 的有意设计

---

### 5.11 L2 · 修 P0-13：`MppEncoder` 按平面拷贝 NV12（mp4 路 UV 绿斑/花屏）（2026-11-09）

- 代码基线：工作树（`rk3588`，基于 `75eea5b`；代码校准点 `eac4bb0`）
- 现象：T7 打通四路（ch0 = `dev:` 1920×1080，ch1~ch3 = `file:` 1024×576）后，**每路推流画面的 Y 正常、UV 出现大块绿斑 / 花屏**
- 定位（实测数据，非推断）：临时在 `MppEncoder::encode()` 打印每帧尺寸，得到
  - ch1（1024×576）：`w=1024 h=576 st0=1024 st1=1024 dsz=884736 cap=6220800 d1off=2073600`，即 **`data[1]` 相对 `data[0]` 偏移 = 2073600 = 1920×1080（池块分辨率）**，而不是本帧的 1024×576 = 589824
  - ch0（1920×1080）：`d1off=2073600`，恰好等于 `1920×1080`，所以连续拷贝正确 —— 这解释了「为什么只有 mp4 路花屏」
- 根因（**P0-13**，既有缺陷，被 T7 暴露）：`MppEncoder::encode()` 用
  `memcpy(dst, fb->data[0], fb->data_size)` 一次性把 `data_size` 字节拷进 MPP buffer，
  而 `FrameBuffer::BindDataPointers()` 里 `data[1] = base + stride[0] * 池块高`，
  **UV 平面并不紧跟在「本帧 Y 平面」之后**。当本帧比池块小时，被当作 UV 拷进去的是
  本帧 Y 之后的内存残影（上一帧 / 其它链路留下的亮度数据）→ 播放端 Y 正常、UV 花屏
- 改动（`src/platform/encoder/rk_mpp_encoder.cpp`，+26/−1）：
  - Y、UV **分别拷贝**：`const size_t y_size = frame_size / 3 * 2;`
    `memcpy(dst_ptr, fb->data[0], y_size);`
    `memcpy((uint8_t*)dst_ptr + y_size, fb->data[1], frame_size - y_size);`
    （NV12 中 Y 占 2/3、UV 占 1/3，UV 在 MPP buffer 里紧跟 Y，偏移 = `hor_stride * ver_stride`）
  - `frame_size == 0` 时按 `stride * height * 3 / 2` 兜底；`data[0] / data[1]` 空指针时归还 buffer 并返回 false
  - 其余保持原写法（`mpp_frame_set_hor_stride(frame, fb->stride[0])`、`mpp_buffer_get(size = fb->data_size)`）
- 命令：
  ```bash
  cmake --build build -j"$(nproc)"                                     # BUILD_EXIT=0
  timeout --preserve-status -s INT 45 ./build/run.sh testnode ../config/node.json
  ./3rdparty/rk3588/ffmpeg/bin/ffmpeg -rtsp_transport tcp -i rtsp://127.0.0.1:8550/live/ch1 \
      -frames:v 5 -f rawvideo -pix_fmt yuv420p /tmp/fin_ch1.yuv -y      # ch0/ch2/ch3 同
  ./scripts/tests/run_t5_builder.sh ; ./scripts/tests/run_t3_node_json.sh ; ./scripts/tests/run_t2_node_config.sh
  ```
  UV 判据：拉流解码成 yuv420p 后统计 U/V 均值与标准差，与**源 mp4 同分辨率解码帧**对比（UV 正确时两者应接近）
- 结果摘要：
  - **修复前**（`U/V` 均值±标准差，1024×576）：RTSP ch1 `U=105.4±41.1 / V=105.5±41.2`；源 `test1.mp4` `U=126.6±11.0 / V=128.2±1.7` → 均值偏离 + 方差 4 倍，典型 UV 花屏
  - **修复后**：ch1/ch2/ch3 `U=128.1±10.9 / V=128.0±1.6` —— 与源吻合；ch0（1920×1080）`U=70.5±66.1 / V=68.7±64.3`，与修复前（`69.7±65.3 / 69.0±64.8`）一致，**无回归**
  - 四路 fps：`print0=29.82`、`print1=23.94`、`print2=23.93`、`print3=23.96`（与配置 30/24 一致）；`hal_h265e_v580_ret_task` 编码错误 **0** 次；SIGINT → 正序停止 → `FreeMem 完成` → `EXIT=0`
  - 隔离对照（用的配置副本放 `/tmp`，不动仓库）：
    - 单路 ch1（1024×576）→ 0 错误、23.93fps；单路 ch0（1920×1080）→ 0 错误、29.84fps
    - 基线代码（未修 P0-13）四路 → 0 错误、ch0 29.87fps（说明本次改动**不增加** 1080p 路负载）
  - 回归：T5 `passes=64 fails=0 skips=2`、T3 `passes=104 fails=0 skips=0`、T2 `ALL PASS (fails=0)`
- 结论：✅ 通过。P0-13（UV 平面错位）实测关闭，四路画面 UV 与源一致，1080p 路零回归
- 排障坑（与缺陷无关，但会误导判断，记下来省下次的时间）：
  1. **不要用 `pkill -9` 强杀 `testnode`**：rkvenc 硬件来不及释放，`dmesg` 会出现
     `mpp_rkvenc2 ... found error status 00000100` / `soft reset timeout, use cru reset`，
     之后的运行可能持续报 `hal_h265e_v580_ret_task enc not done`
  2. **不要同时跑两个 `testnode`**：8550 端口与 MPP 硬件都会冲突，第二个实例可能直接 `EXIT=135`（SIGBUS）
  3. 判断「是否回归」必须先跑一次基线对照（同一环境、同一轮次），否则容易把环境污染当成代码缺陷
- 未做 / 受限：
  - 未在播放器里逐帧目视（本环境无 GUI），以 yuv420p 的 U/V 统计作为客观判据；建议后续在带显示的机器上抽检一次
  - `FfmpegCapture` 仍不缩放、不 loop（T7b）；`vi.width/height` 必须与素材实际分辨率一致，否则画面会被拉伸/裁切（与本次 UV 问题无关）
  - 池块按最大分辨率（1920×1080）统一分配，720p 以下链路仍浪费约 56% 内存（T10a）

### 5.12 L2 · 修 P0-14：池块 `FrameBuffer` 视图被跨链路改写（四路下 1080p 路下半屏全绿）（2026-11-09）

- 代码基线：工作树（`rk3588`，基于 `c557d89` = P0-13 校准点）
- 现象：T7 打通四路后，**ch0（`dev:` 1920×1080）画面下半屏约 47% 以下全绿、上半屏正常**；ch1~ch3（`file:` 1024×576）正常。该现象**间歇出现**（同一路时好时坏），单路跑 ch0 → 176 帧全好
- 定位（全部为实测数据，逐层排除，不是推断）：
  1. **不是 USB 丢帧**：V4L2 `DQBUF` 后探针统计 `bytesused` 与期望（640×480×2 = 614400）是否一致 → 450 帧 `short=0`；摄像头原始 YUYV（`/tmp/cam45.yuyv`）零行分析全干净
  2. **不是采集侧 sws 源数据**：在 `sws_scale` 之后同时打印输出 Y 十段均值与**UVC 源**十段均值 → 坏帧时源 `srcY` 十段全部正常（169.9 152.7 … 109.1），输出 `Ybands` 却是 `190.6 147.3 105.6 105.0 111.5 | 37.2 | 0 0 0 0`（band5 部分、band6~9 全 0）
  3. **不是 MPP 输入拷贝**：`MppEncoder::encode()` 里对刚 `memcpy` 完的 MPP buffer 做同样的十段统计 → 与采集侧**完全一致**（坏帧后半同样为 0），说明 `memcpy` 忠实地把坏数据搬了过去
  4. **不是编码/传输/解码**：MPP 码流 dump 后本地解码同样下半屏 0；720p（1280×720）也坏（排除垂直 stride 对齐）
  5. **关键证据**：同一探针打印 `frame->stride[0] / width / height` →
     - 第 0 帧：`st0=1920 st1=1920 w=1920 h=1080`（正常）
     - 第 30 帧起：`st0=1024 st1=1024 w=1024 h=576`，甚至出现 `w=1920 h=1080` 但 `st0=1024` 的混合态
     → 数字自洽：若 `stride=1024` 而写 1080 行，则只写入 `1024×1080 = 1105920` 字节，按 1920 宽折算恰为 **576 行**（band0~4 = 540 行全有数据、band5 前 36 行有数据 → 均值 36/108×112 ≈ 37.2，与观测的 37.1 吻合）
- 根因（**P0-14**）：`MemMeta` 里的 `FrameBuffer` 是**块级共享视图**（`data[0]/data[1]/width/height/stride` 都存在块上），4 条链路从同一个全进程池取块。`FfmpegCapture::transfer_frame()` 写完自己那帧会把视图改成自己的分辨率（1024×576、`hw_stride=1024`）再随块释放回池子；`V4l2Capture::read_frame()` 取到这种块后**直接沿用** `frame->stride[0]` 让 `sws_scale` 输出 → 视图过期时行宽错、`data[1]`（UV）偏移也错，Y 平面只覆盖 576 行，`1080×1920` 缓冲的剩余部分保持旧数据/0 → 编码后下半屏绿。单路时没有别的链路改写视图，所以全好
- 改动（2 个文件，+32/−1）：
  - `src/platform/capture/v4l2_source/v4l2_capture.cpp::read_frame`（+24/−1）：`DQBUF` 之后、`sws_scale` 之前
    `frame->BindMemory(frame->data[0], m_dst_width, m_dst_height, PixelFormat::FMT_NV12)`
    （`data[0]` 恒为块首地址，可安全复用；布局固定 NV12 —— `sws_getContext` 输出就是 `AV_PIX_FMT_NV12`，`src` 里的 fmt 段不参与输出）
  - 同函数补 `sws_scale` 返回行数校验：`ret_h != m_dst_height` → 归还 V4L2 buffer（`VIDIOC_QBUF`）并返回 false，不再静默产出半帧
  - `src/platform/capture/ffmpeg_source/ffmpeg_capture.cpp::transfer_frame`（+9）：`sws_scale` 之前同样
    `out_frame->BindMemory(out_frame->data[0], w, h, PixelFormat::FMT_NV12, 128)`
    （`align=128` 与原 `hw_stride = ((w+127)/128)*128` 完全一致，`y_ptr/uv_ptr` 都改从重绑后的 `data[0]/data[1]` 取）
- 命令：
  ```bash
  cmake --build build -j"$(nproc)"                                            # BUILD_EXIT=0
  timeout --preserve-status -s INT 24 ./build/run.sh testnode ../config/node.json   # 四路
  ffmpeg -rtsp_transport tcp -i rtsp://127.0.0.1:8550/live/ch0 \
      -t 8 -pix_fmt yuv420p -f rawvideo -y /tmp/dec_fix_ch0.yuv             # 再做 ch1（1024×576）
  python3 /tmp/badframe_fast.py /tmp/dec_fix_ch0.yuv 1920 1080 10            # Y/UV 各切 10 段，任一段均值 < 8 记坏帧
  ./scripts/tests/run_t5_builder.sh ; ./scripts/tests/run_t3_node_json.sh ; ./scripts/tests/run_t2_node_config.sh
  ./build/run.sh EdgeVisionService                                          # 冒烟
  ```
- 结果摘要：
  - **ch0（1920×1080，四路并发）坏帧 0/166**（修复前：四路 51/64、两路 63/129）
  - **ch1（1024×576，四路并发）坏帧 0/73**（ffmpeg 侧改动无回归）
  - 四路帧率照常（`print0≈29.9`、`print1~3≈23.9`），SIGINT 后正序停止、无残留进程
  - 回归：T5 `passes=64 fails=0 skips=2`、T3 `passes=104 fails=0 skips=0`、T2 `ALL PASS (fails=0)`；冒烟 `EdgeVisionService start`
- 结论：✅ 通过。P0-14 实测关闭；四路混合分辨率下 1080p 路画面完整
- 排障要点（省下次时间）：
  1. 「帧的一半坏」先看**写入者的行宽**，不要先怀疑 USB/驱动：本例 `stride=1024` 与 `1920` 的差异仅靠画面无法分辨，必须打印 `stride/width/height`
  2. 探针要**成对打印「源」和「目标」**（同一个循环里 srcY 与 Ybands），才能一刀切开「源坏」还是「转换/拷贝坏」
  3. 内存池是**块级共享**的：任何"视图"字段（宽高/stride/平面指针）都必须在**使用前重绑**，不能假设初始化时的值还在
- 未做 / 受限：
  - `FrameBuffer::BindMemory()` 会把 `capacity` 重算为 `w*h*3`，掩盖了 `Allocate()` 时的真实分配大小；当前池块按 1920×1080 分配、所有链路 ≤1080p，故无越界，但把链路分辨率配到 1080p 以上时会失去保护（属 P0-10 那类 `FrameBuffer` 生命周期问题，未在本次范围）
  - `vi.src` 里写 `YUV420P` 时 `frame->fmt` 仍写 `m_fmt`，而 `sws` 恒输出 NV12 → `MppEncoder` 会以「fmt 非 NV12」拒帧（既有缺陷，与本次无关；配置里实际都写 NV12）

---

### 5.13 L2 · 修 P0-9：`MemInit()`/`FreeMem()` 泄漏（`FrameBuffer` 堆内存从不释放）（2026-11-10）

- 代码基线：工作树（`rk3588`，基于 `114c94d` = P0-14 校准点）
- 现象：`MemInit()` 里每个池块 `new FrameBuffer` + `Allocate()` 会 `new uint8_t[capacity]`（1920×1080×3 = 6.22 MB/块），但 `FreeMem()` 只 `delete _memData`（`MemMeta`）——**既不删 `FrameBuffer`、也不释放它的数组**。进程"正常退出、退出码 0、日志全绿"，内存却整块沉淀
- 定位（先造一个**能失败**的量化口径，再动代码）：
  1. `VmRSS` 看不出：`new[]` 的页没被写过就不计入 RSS → 首版探针 6 轮全平 2364 kB，像是"没漏"
  2. 换 `mallinfo2().hblkhd`（mmap 在用字节）后立刻看到每轮 +12,443,648 B —— 但**第二轮又"归零"**：glibc 在 free 掉大 mmap 块后把 `mmap_threshold` 抬到该块尺寸，后续同尺寸分配改走 brk 主堆
  3. 正确口径 = `hblkhd + uordblks`（在用堆总量）。未修时每轮 `MemInit(2)` 净增 12.44 MB、`FreeMem()` 后一分不还（5 轮累计 60,760 kB）
- 根因（**P0-9**）：`FrameBuffer` 顶部注释写着「仅作为 MediaBlock 的视图，**不拥有内存，不负责释放**」，而 `Allocate()` 的实现是 `new (std::nothrow) uint8_t[capacity]` —— 所有权声明与实现相反，于是 `FreeMem()` 按注释办事、谁都不敢删除那块 6.22 MB。同函数里还有 `new MemBlock` 后未使用（`MemPool::addBuffer()` 内部自己 new）
- 改动（3 个文件）：
  - `src/common/frame_buffer.h`：新增 `uint8_t *owned_mem`（`Allocate()` 记基址、`BindMemory()` 不写）、`void *native`（平台句柄占位，仅视图）、`Release()`（`delete[] owned_mem` + 清 `data[0..2]`/`native`）；文件头注释改写成"所有权归谁由 `owned_mem` 决定"。`capacity` 仍为 `w*h*3`（按你的要求**本次不改**）
  - `src/common/MemManager/MemManager.cpp::MemInit`：只调 `Allocate()`，**删掉**紧跟其后的 `BindMemory(frame->data[0], ...)`（用"绑外部内存"的接口绑自己的堆块 = 所有权说两遍，将来谁给 `BindMemory` 加个清 `owned_mem`，`Release()` 立刻变空操作）；补 `Allocate()` 失败分支（`delete frame` + `continue` + 一行错误日志）
  - `MemManager.cpp::FreeMem`：按 `imgMap` 逐槽 `frame->Release()` → `delete frame`，再删 `NodeProfiler` / `MemMeta` / `MemBlock`
  - `src/common/type_registry.h`：**删除**（已无人 `#include`；唯一引用方 `main_testpool.cpp` 是使用旧 `GlobalMemManager`/`TypeRegistry` 的死代码，见 STATUS §4.2 第 17 条）
- 命令：
  ```bash
  cmake --build build -j"$(nproc)"                                   # BUILD_RC=0
  g++ -O2 -std=c++14 /tmp/mem_probe.cpp -I src/common -I src/common/MemManager \
      -I src/common/profiler -L build/lib -lcommon_api -Wl,-rpath,$PWD/build/lib -o /tmp/mem_probe
  /tmp/mem_probe 2 6                                                 # 2 块/轮 × 6 轮
  ./build/run.sh testnode > /tmp/evs_tn2.log 2>&1 & sleep 12; kill -INT $!; wait $!
  ```
- 结果摘要：
  - 修复前：`in_use` 每轮 +12,443,648 B，free 后不归还（`hblkhd` 12152 → 60760 kB）
  - 修复后：init 12,524,000 B → free 回落 82,080 B，**6 轮零累积**（82208/82336/82464/82592/82720 → 每轮 +128 B，即 2 块 × 2 个 `MemSlot<T>` ≈ 32 B/个，属 P0-11）
  - 四路 `testnode`：`[builder] 汇总: 建成 4 条, 失败 0 条`、`print1 frame#480 … 23.93fps`、SIGINT → `[main] FreeMem 完成，进程正常退出`、`exit_code=0`、无残留进程
- 结论：✅ 通过。P0-9 的帧内存泄漏实测关闭；`MemBlock` / `MemMeta` / `NodeProfiler` 一并释放
- 排障要点（省下次时间）：
  1. **RSS 不是泄漏度量**：`malloc` 的大块要写过才进 RSS；测泄漏用 `mallinfo2()` 的 `uordblks + hblkhd`
  2. 只看 `hblkhd` 会被 glibc **动态 mmap 阈值**骗（第二轮假性归零），两个指标必须相加
  3. **先让探针在旧代码上稳定复现增长**，再改代码看曲线归零；否则"改完是平的"证明不了任何事
- 未做 / 受限：
  - `capacity` 仍是 `w*h*3`（1080p NV12 实需 2.97 MB、实分 6.22 MB，2× 浪费），`BindMemory()` 还会把它重算成 `w*h*3` 掩盖真实分配大小 → 归 STATUS §4.1 第 10 条残余
  - `VpssNode::ensure_dst_frame()`（`module_vpss.cpp:338-382`）会**按块懒创建**自己的输出帧挂在 `out_slot_`（默认 `vpss_out`）上，而 `FreeMem()` 只遍历 `imgMap` 登记的槽位（`nv12`）→ 该帧不随 `FreeMem()` 释放。当时 `config/node.json` 的 vpss 是 `enable: false`，实测路径不触发 —— **已由 P0-11 收口（§5.14：`FreeMem()` 统一 `MemMeta::clear()`）**
  - `FrameBuffer` 仍可拷贝、无析构（靠调用方记得 `Release()`）；`MppDecoder::decode()` 往栈上 `FrameBuffer` 里 `memcpy`（P0-8）与 MPP DMA-HEAP 零拷贝（`owned_mem`→`native`）按你的要求**本次不动**（其中「可拷贝 / 无析构」两条已于同日晚收口：`~FrameBuffer(){Release();}` + 删拷贝，见 §5.15）

---

### 5.14 L2 · 修 P0-11：`MemMeta` 槽位从不销毁 + 节点自建槽位漏收（2026-11-10）

- 目标：反复 `MemInit`/`FreeMem` 以及节点自己往块上挂的槽位（`VpssNode` 的 `vpss_out`）都能零残留
- 现象：`MemInit(2)+FreeMem()` 每轮残留 128 B（2 块 × 2 个 `MemSlot`）；`FreeMem()` 只认 `imgMap` 里的 `nv12`，`VpssNode::ensure_dst_frame()` 懒创建后挂在 `vpss_out` 上的帧（6.22 MB/块）永远不会被回收
- 根因（原理层面）：
  1. `MemMeta::data_map_` 存 `void*`。`void*` 既不能安全 `delete`（UB，且**不调用析构函数**），也调不到 `MemSlot<T>::freeObj()` —— 类型擦除把「访问」擦通了，顺手把「销毁」也擦掉了
  2. 于是 `set_ptr()` 只能纯覆盖（旧槽位连同里面的对象一起丢），`MemMeta` 没有析构也没有 `clear()`，`FreeMem()` 只好按名字点名遍历 `imgMap`
  3. 点名遍历 ⇒ 节点后来挂上去的槽位天然不在名单里（`vpss_out` 整帧漏收）；容器不持有所有权，却拿走了唯一能回收它的指针
- 改动：
  - `common/MemManager/MemMeta.h`
    - `MemSlot<T>` 继承 `MemSlotBase`（虚析构）+ `~MemSlot(){ freeObj(); }`：**槽位死 = 对象一起还回去**（`setObj/freeObj/getObj/getObjPtr` 语义不变）
    - `data_map_` 改 `unordered_map<string, MemSlotBase*>`；`set_ptr()` 覆盖前先 `delete` 旧槽位；同一指针重复登记则保留在用对象、只丢弃新建槽位（避免双删）
    - 新增 `clear()`（先 `swap` 出 map，再在锁外逐个 `delete`，返回回收个数）、`~MemMeta()` 兜底调 `clear()`、删拷贝/赋值
    - 新增 `slot_free<T>()`：默认 `delete`；`slot_free<FrameBuffer*>` 先 `Release()` 再 `delete`（否则 `owned_mem` 的几 MB 又漏回 P0-9）
    - `data<T>()` 改 `dynamic_cast<MemSlot<T>*>`，类型不符返回空 + 一行日志（同修 P1-10）
    - `MemSlot()` 默认构造补 `t(T())`：加了析构之后，默认构造的槽位若 `t` 未初始化，析构就会 `delete` 一个野指针
  - `common/MemManager/MemManager.cpp::FreeMem()`：逐块 `_memData->clear()`，删掉按 `imgMap` 点名的遍历；块取空即 `continue`；退出打印 `释放 N 块 / M 个槽位`
  - `pipeline/module_vpss/module_vpss.cpp`：两处注释同步（内存归属 / 同名槽位规矩）
- 命令与结果：
  - `cmake -S . -B build && cmake --build build -j8` → `BUILD_RC=0`（10 个 target 全 built）
  - 仓库外探针 `/tmp/meta_probe`（`MemMeta.h`+`frame_buffer.h` 纯头文件，`g++ -std=c++14 -I src/common`）：

    ```
    baseline                  in_use=    73,376 B
    2 slots (nv12+vpss_out)   in_use=12,521,632 B
    overwrite vpss_out        in_use=12,521,760 B   # 只 +128 B 记账，没有多留一帧
    same-ptr re-set kept alive: yes                 # 重复登记不双删
    clear() released=2        → in_use=78,112 B
    after MemMeta dtor        in_use=78,112 B       # 无二次释放、无增长
    ```

  - `/tmp/mem_probe 2 6`（链 `libcommon_api`）：6 轮 `after free` **恒定 82,080 B**（修复前 82208 → 82336 → 82464 …，每轮 +128 B）
  - 四路 `testnode config/node.json`：`[builder] 汇总: 建成 4 条`、`29.63~29.89fps / 23.91 / 23.89 / 23.92fps`、SIGINT → `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` → `[main] FreeMem 完成，进程正常退出`、`exit_code=0`、无残留进程
  - 泛化确认（仓库外探针 `/tmp/meta_probe_generic`，`g++ -std=c++14 -fsanitize=address` + `detect_leaks=1`）：同一套 `clear()` 对三种 `T` 都成立，ASAN 零报错、零泄漏
    - `MyTask*`（普通未知结构体，`new` 出来、析构自带 `delete[]`）：主模板 `slot_free` 直接 `delete` → 覆盖时 `dtor=1`，`clear()` 后 `dtor=2`，`~MemMeta` 后再 `+1` → `ctor==dtor==3`
    - `FrameBuffer*`：走特化（`Release()` + `delete`），6.22 MB `owned_mem` 一并还回（该特化在 §5.15 随 RAII 删除，现走主模板 `delete`，`~FrameBuffer()` 负责 `Release()`）
    - `CBox*`（`malloc` 出来）：在类型旁边特化 `slot_free<CBox*>` 即可，`MemMeta`/`MemSlot` 一行不改，`free=1`
    - `/tmp/meta_probe_dtor_only`：**故意不调 `clear()`**、只 `delete memMeta` → `~MemMeta(){clear();}` 兜底把两个槽位对象全还回去（`ctor==dtor==2`、ASAN 零泄漏、`RC=0`）。说明 `FreeMem()` 里显式 `clear()` 是**为了计数 + 固定顺序**，不是"不写就漏"
    - 反例 `/tmp/meta_probe_bad`（`malloc` 结构体不给特化）：ASAN 直接打出整条析构链 ——
      `MemMeta::clear() MemMeta.h:172 → ~MemSlot<CBox*>() :54/:53 → freeObj() :61 → slot_free<CBox*>() :25 → operator delete`，`ERROR: alloc-dealloc-mismatch (malloc vs operator delete)`
      → 既证明 `delete item.second` 确实经虚析构自动分发到 `~MemSlot<T>()`，也说明"分配器不匹配必须特化"
- 结论：✅ 通过。槽位结构（128 B/轮）与节点自建槽位的整帧（6.22 MB/块）都随 `FreeMem()` 回收；「只有 `imgMap` 里登记过的名字才会被回收」这条限制消失
- 未做 / 受限：
  - `config/node.json` 的 vpss 仍是 `enable:false`，`vpss_out` 路径只有 `MemMeta` 探针覆盖（真机未启转码链路）
  - 新约束：**一个裸指针只能登记在一个槽位名下**，`clear()` 时若同一个指针挂在两个名字上会双删（当前代码无此用法；同名重复登记已有保护）
  - `FrameBuffer` 仍可拷贝、无析构（P0-10 残余，**同日晚已收口，见 §5.15**）；`MppDecoder` 写栈（P0-8）本次不动
  - `MemBlock::~MemBlock()` 仍不 `delete _memMeta`（所有权约定归 `MemManager::FreeMem()`）—— 绕过 `FreeMem()` 直接删块仍会漏 `MemMeta`，本次不动
  - 删 `type_registry.h` 不影响构建（`BUILD_RC=0` 已验证：无 target 引用它）。唯一的文本引用在 `src/main/test/main_testpool.cpp:134`（`TypeRegistry::instance()`），该文件**未进 `src/main/test/CMakeLists.txt`**，且它 include 的 `global_pool_manager.h` 早已不存在 —— 属存量僵尸文件，是否清理另开一笔 `chore:`，本批不动

---

### 5.15 L2 · 收口 P0-10：`FrameBuffer` 改 RAII（析构调 `Release()`）+ 禁拷贝（2026-11-10）

- 目标：`Allocate()` 的堆内存**不需要人记得释放**；把「可拷贝 → 双释放」从语言层面关掉；顺带让 `MemMeta` 不再认识 `FrameBuffer`
- 起点问题：
  1. P0-9 加的 `Release()` 只解决"有地方能释放"，实际靠 `MemManager::FreeMem()` 记得调；
  2. `FrameBuffer` 可隐式拷贝：`FrameBuffer b = *a;` 得到两份 `owned_mem` 指向同一块，谁先析构谁 `delete[]` → 必然双释放（P0-10 ①）；
  3. `MemMeta` 为它单留一个 `slot_free<FrameBuffer*>` 特化 —— 槽位层被迫知道每个类型的释放细节
- 改动（2 个文件）：
  ```cpp
  // common/frame_buffer.h
  struct FrameBuffer {
    FrameBuffer() = default;
    FrameBuffer(const FrameBuffer &) = delete;
    FrameBuffer &operator=(const FrameBuffer &) = delete;
    ~FrameBuffer() { Release(); }   // RAII：Allocate() 的 new[] 随对象归还；BindMemory() 视图 owned_mem 为空 → no-op
  };
  ```
  - `common/MemManager/MemMeta.h`：删 `slot_free<FrameBuffer*>` 特化，主模板 `template <typename T> slot_free(T t){ delete t; }` 一句即归还（`~FrameBuffer()` 负责 `delete[]`）；注释改为"能自己写析构就写析构（首选），槽位侧零知识"
  - 保留 `MemMeta.h` 的 `#include "frame_buffer.h"`：`module_push.cpp` 等经 `module_push.h → MemPool.h → MemMeta.h` 拿 `FrameBuffer` 完整定义（`data<FrameBuffer*>` 需要完整类型），删了会编译失败；原因写进注释
- 前置核查（为什么这样改是安全的）：
  - 全仓 `new FrameBuffer` 只有 2 处（`MemManager.cpp:25`、`module_vpss.cpp:352`），分别由 `MemInit()` 失败分支 `delete` 与 `MemMeta::clear()` 收口
  - 栈上 `FrameBuffer` 3 处（`ffmpeg_decoder.cpp:62`、`main_encode.cpp:74`、`main_pushStream.cpp:202`）全部走 `BindMemory()`，`owned_mem == nullptr` → 析构 no-op
  - 无按值传参 / 返回 / 放入容器；`Release()` 本身幂等（`owned_mem` 用完置空），重复调用安全
- 验证：
  - `cmake --build build -j8` → `BUILD_RC=0`（无新增告警）
  - `/tmp/fb_real_probe`（**直接用仓库头文件** + ASAN）：`new FrameBuffer` + `Allocate(1920,1080,NV12)` → `delete`（**全程未显式 `Release()`**）→ 堆内存由 `~FrameBuffer()` 归还，ASAN 零错误零泄漏 `REAL_RC=0`；栈视图 `BindMemory()` 出作用域后外部缓冲仍可写（写入 `0x5A` 读回 `0x5A`）
  - `/tmp/fb_copy_forbidden.cpp`（编译期反证）：`FrameBuffer copy = *src;` → `error: use of deleted function 'FrameBuffer::FrameBuffer(const FrameBuffer&)'`，`copy2 = *src;` → `error: use of deleted function 'FrameBuffer& FrameBuffer::operator=(const FrameBuffer&)'`，`CC_RC=1`（**预期的失败**）
  - `/tmp/fb_raii_copy_probe`（反例探针：**只加析构、不禁拷贝**，ASAN）→ `ERROR: AddressSanitizer: attempting double-free`，栈里两次 `FrameBuffer::Release()` → 证明"加析构必须连拷贝一起禁"，否则泄漏升级成必崩
  - `/tmp/meta_probe`（重编，`-O1`）：2 槽位 12.52 MB → 覆盖同名不增帧 → 同一指针重复登记保留在用对象 → `clear() released=2` 回落 78,112 B、`META_RC=0`
  - `/tmp/mem_probe 2 6`：`MemInit(2)+FreeMem()` 6 轮 `after free` 恒定 82,080 B（与 P0-11 基线一致，无回归）
  - 四路 `testnode` + SIGINT（`timeout --preserve-status -s INT 15 ./build/run.sh testnode <绝对路径>/config/node.json`）：29.92 / 23.93 / 23.90 / 23.91 fps → `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` → `[main] FreeMem 完成，进程正常退出`，**退出码 0**，`pgrep testnode` 无残留（同命令不带 `--preserve-status` 时 `timeout` 自身返回 124，属 timeout 语义，不代表进程异常）
  - 回归：`bash scripts/tests/run_t5_builder.sh` → `passes=64 fails=0 skips=2`；`run_t3_node_json.sh` → `passes=104 fails=0 skips=0`；`run_t2_node_config.sh` → `ALL PASS (fails=0)`；冒烟 `./build/run.sh EdgeVisionService` → `EdgeVisionService start`
- 结论：✅ 通过。P0-10 的 ① 可拷贝、② 无析构两条关闭；`delete frame` 成为归还内存的唯一入口，`MemMeta` 不再需要按类型特化
- 未做 / 受限：
  - ③ `capacity` 仍是 `w*h*3`（1080p NV12 实需 2.97 MB、实分 6.22 MB），`BindMemory()` 仍会把它重算成 `w*h*3` 掩盖真实分配大小 → 归 STATUS §4.1 第 10 条残余
  - **新增约束**：不能按值拷贝 `FrameBuffer`（编译期拦截）；将来要共享一帧只能传 `FrameBuffer*`，或另加显式 `Clone()` 语义
  - `~FrameBuffer()` 只 `Release()`，不重置 `width/height/stride/fmt/data_size`（对象已销毁，无意义）；视图字段的重置仍由 `Allocate()`/`BindMemory()` 负责
  - `Allocate()` 对同一对象**重复调用未加保护**（第二次会直接覆盖 `owned_mem`，旧块漏掉）。当前两个调用点都只调一次（`MemManager.cpp:29` 是全新对象、`module_vpss.cpp:344-356` 槽位为空才建），所以没有活路径；将来若支持"分辨率变化重分配"，应在 `Allocate()` 开头补一句 `Release()`
  - P0-8（`MppDecoder` 往栈上 `FrameBuffer` 里 `memcpy`）与本改动正交，本次不动 —— 栈视图加分片拷贝，本就要在解码侧补分配，不因 RAII 而变

### 5.16 L2 · 帧内存改由 MPP DRM 缓冲提供（`FrameBuffer::Allocate()` 不再 `new[]`）（2026-11-11）

- 目标：把「池块像素内存从哪来」从 `new uint8_t[]` 换成 **MPP 的 DMA 缓冲**（`mpp_buffer_get` + `mpp_buffer_get_ptr`），`FrameBuffer` 的 API、字段语义、节点侧写法**一律不动**；非 rk3588 平台继续走堆
- 起点问题：
  1. 池块内存是普通堆内存，VPU / RGA 拿不到物理地址 → 编码前必须 `memcpy` 整帧进 `mpp_buffer`（1080p NV12 每帧 3 MB 拷贝，四路 30fps ≈ 360 MB/s 纯 CPU 搬运）
  2. 分配点散落在 `frame_buffer.h` 里（`new[]/delete[]` 直接写在 `Allocate()`），将来要换后端就得改所有 include 它的层
  3. 直接让 `frame_buffer.h` 去 include MPP 头不可行：`platform` / `pipeline` / `main` / 测试都 include 它，**x86 构建与离线探针会立刻编不过**
- 改动（**4 个文件改动 + 2 个新文件，其余零改动**）：
  - 新增 `src/common/frame_mem.{h,cpp}`：`namespace pool` 的**唯一分配边界**
    - `FrameMemAlloc(bytes, &native)`：懒建一个 `MppBufferGroup`（`mpp_buffer_group_get_internal(&g, MPP_BUFFER_TYPE_DRM)`）→ `mpp_buffer_get(group, &buf, bytes)` → `mpp_buffer_get_ptr(buf)` 拿 CPU 可写 VA；返回 VA，并把 `MppBuffer` 写进 `native`
    - `FrameMemFree(cpu_ptr, native)`：MPP 模式 `mpp_buffer_put(native)`；堆模式 `delete[] cpu_ptr`
    - `FrameMemIsMpp()` / `FrameMemUsage()`（组内记账字节数）/ `FrameMemDeinit()`（`mpp_buffer_group_clear` + `mpp_buffer_group_put`）
    - MPP 头**只出现在 `frame_mem.cpp`**，由 `EVS_FRAME_MEM_MPP` 宏隔离；`std::mutex` 串起「懒建组 + get/put」（`VpssNode` 运行期会懒建输出帧，与 `FreeMem()` 收尾可能并行）
  - `src/common/frame_buffer.h`：加一个字段 `void *native = nullptr`（平台句柄，与 `owned_mem` 同生共死）；`Allocate()` 的 `new[]` → `pool::FrameMemAlloc(capacity, &native)`；`Release()` 的 `delete[]` → `pool::FrameMemFree(owned_mem, native)`（`owned_mem || native` 任一非空才动手）。**其余结构、字段、`BindMemory()`、RAII 析构、禁拷贝全部保持原样**
  - `src/common/MemManager/MemManager.cpp`：`FreeMem()` 末尾加一行 `pool::FrameMemDeinit();`（原因见「坑 1」）。`FreeMem()` 原有的遍历 / 打印 / 释放顺序**未动**
  - `src/common/CMakeLists.txt`：源文件列表加 `frame_mem.cpp`；`TARGET_PLATFORM STREQUAL "rk3588"` 分支 `find_package(MPP REQUIRED)` + `target_compile_definitions(common_api PRIVATE EVS_FRAME_MEM_MPP=1)` + `target_link_libraries(common_api PUBLIC ${MPP_LIBRARIES})`，configure 打印 `frame mem: MPP DRM buffer (...)`（非 rk3588 打印 `frame mem: heap new[]/delete[]`）
  - 依赖面变化：**`libcommon_api.so` 从此 `NEEDED librockchip_mpp.so`**（链接写成 `PUBLIC`：`common_api` 的 `frame_mem.cpp` 自己调 MPP，`pipeline` / `main` 经它间接依赖，不再靠可执行文件层补链）；MPP 头不进任何 `INTERFACE_INCLUDE_DIRECTORIES`，只在 `common_api` 内部用
- 坑（都是实测踩到的）
  1. **`mpp_buffer_put` 不还系统**：它只把缓冲挂回组的 `unused` 链表（MPP 的池化语义），DMA 内存仍被组占着。所以必须有 `FrameMemDeinit()`（`group_clear` + `group_put`），否则进程退出前账面上一直占着 311 MB；`FreeMem()` 是唯一「池里已无块」的时点，就放在那里
  2. **组默认 80 MB 上限**：`BUFFER_GROUP_SIZE_DEFAULT` 是 80 MB，50 块 1080p NV12 ≈ 311 MB，不显式 `mpp_buffer_group_limit_config(group, 0, 0)` 会从第 13 块起 `mpp_buffer_get` 失败
  3. **DRM 缓冲非 cacheable**：`mpp_buffer_get_ptr` 的映射不走 page cache（实测写满 311 MB 后 `VmRSS` 仍 4 MB，属 `VM_PFNMAP`），CPU 写完 VPU 直接可见，不需要 `cache flush`；代价是 CPU 读写这段内存比堆内存慢（本改动不碰编码路径，先吃这个成本）
  4. `mpp[xxxx]: mpp_platform: client 12 driver is not ready!` 是 MPP 探测无关平台客户端时打的噪音（只在探针首行出现），不代表分配失败
- 验证：
  - `cmake -S . -B build` → `CONFIG_RC=0`（打印 `frame mem: MPP DRM buffer (...)`）；`cmake --build build -j"$(nproc)"` → `BUILD_RC=0`、`warning` **0** 条
  - `/tmp/mpp_pool_probe`（仓库外，`-I src/common -I src/common/MemManager` + `-L build/lib -lcommon_api`，脚本 `MemInit(2) + 取块 + FreeMem` × 2 轮）：
    - `FrameMemIsMpp=1`、`[FrameMem] backend: MPP DRM buffer group (mpp_buffer_get + mmap)`
    - 记账 `12,441,600 B` = 2 × 6,220,800（与堆版 `capacity` 完全等价）；`native != nullptr`
    - `data[1] - data[0] = 2,073,600 = 1920×1080`（NV12 平面布局不变）；写满 3,110,400 B 后首字节 `0x40` / 末字节 `0x80` 回读一致
    - `FreeMem` 后记账 **0 B**；`/proc/self/fd` `11 → 11`（两轮 `delta=0`，无 DMA-buf fd 泄漏）；第二轮重新建组、重新分配全部成功
  - `/tmp/mpp_rss_probe 50`（按真实池规模 50 块）：记账 `296 MB` → 50 块全部写满后 `VmRSS` 仍 4 MB（印证坑 3）→ `FreeMem` 后记账 `0 MB`、`mallinfo2.uordblks = 241 kB`（堆侧无残留）
  - 四路 `testnode ../config/node.json` + 拉流解码统计（判据同 §5.11）：ch1 `U=128.1±10.9 / V=128.0±1.6`（源 `126.6±10.9 / 128.2±1.7` —— 与 P0-13 修复后基线逐位一致）、ch0 `U=127.3±7.1 / V=129.8±6.7`（摄像头静态画面，方差低即无花屏）；`hal_h265e` 报错 **0** 次；fps `29.18 / 23.94 / 23.94 / 23.78`；SIGINT → `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` → `[main] FreeMem 完成，进程正常退出` → `EXIT=0`，`pgrep testnode` 无残留
  - 回归：`run_t5_builder.sh` → `passes=64 fails=0 skips=2`；`run_t3_node_json.sh` → `passes=104 fails=0 skips=0`；`run_t2_node_config.sh` → `ALL PASS (fails=0)`
- 结论：✅ 通过。帧内存改为设备 DMA 缓冲，`FrameBuffer` 对外行为未变（四路画面 / fps / 优雅退出全等价），非 rk3588 仍走 `new[]`
- 未做 / 受限（**明确不在本次范围**）：
  - **编码前的整帧 `memcpy` 仍在**（`rk_mpp_encoder.cpp` 拷贝进 encoder 自己的 `mpp_buffer`）：池内存已是 DMA 缓冲，下一步可以 `mpp_buffer_import` 直接交给编码器（或让编码器直接用池块的 `native` 句柄），那属于编码器改造，本次不动
  - 采集侧仍是 CPU 写（V4L2/FFmpeg 解码后 `sws_scale`/`memcpy` 进 DMA 缓冲），未做零拷贝 DMA-BUF 导入
  - 与本改动无关的既有遗留一律不动：`capacity = w*h*3` 的 P0-10 残余、`VpssNode::process_frame()` 仍为透传、mp4 不 loop（T7b）
  - 非 rk3588 平台路径**只做了代码分支，未在 x86 上实际编译**（本机是板端；分支里只有 `new[] / delete[]`，与改造前的代码逐字相同）

### 5.17 L2 · 探针实测：MPP DRM 缓冲直传 RGA（缩放 / 格式转换 / 裁剪 / 粘贴 / 叠字）（2026-11-11）

- 目标：为后续 `src/platform` RGA 封装做可行性判定，回答五问：
  1. 池块内存（`FrameMem` 分配的 MPP DRM 缓冲）能否**不经 CPU 拷贝**直接交给 RGA？
  2. 预处理要用的**缩放**（1080p→720p）与**格式转换**（NV12→RGB888）能否做？
  3. **裁剪**（crop）能否做？裁剪 + 缩放能否一步完成？
  4. **粘贴**（把小块贴到帧的任意位置）能否做？有没有尺寸下限？
  5. **叠字**（ARGB 小块按 alpha 混合进 NV12 帧）能否做？
- 基线：`12f5480`（工作树干净）；设备：RK3588，`/usr/local/lib/librga.so` 1.9.1（运行期打印 `rga_api version 1.9.1_[4]`）
- 关键环境事实：**RGA 头必须用仓库内 `3rdparty/rk3588/librga-1.9.1/include`** —— `/usr/local/include/rockchip/` 下 17 个 RGA 头全是 **0 字节空壳**（`rga.h` / `im2d*.h` / `Rga*.h`），只有 MPP 头正常；`cmake/FindRGA.cmake` 的 `find_path` 会命中空壳从而误判 `RGA_FOUND`（坑见 COMMANDS §9）
- 探针（全部在仓库外，均 `EXIT=0`）：
  - `/tmp/rga_probe.cpp` —— `imcopy` / `imcvtcolor`
  - `/tmp/rga_probe2.cpp` —— `imresize` + 混合
  - `/tmp/rga_probe3.cpp` —— 混合失败因素拆解（A 组 RGB 目标 / B 组全屏 NV12 目标）
  - `/tmp/rga_probe4.cpp` —— `imcrop` / paste / crop+scale
  - `/tmp/rga_probe5.cpp` —— 小矩形阈值扫描
- 统一编译与运行命令：
  ```bash
  g++ -std=c++14 -O2 -I/usr/local/include \
      -I/mnt/nvme/workspace/EdgeVisionService/3rdparty/rk3588/librga-1.9.1/include \
      /tmp/rga_probeN.cpp -o /tmp/rga_probeN \
      -L/usr/local/lib -lrockchip_mpp -lrga -lpthread
  LD_LIBRARY_PATH=/usr/local/lib:/usr/lib timeout 30 /tmp/rga_probeN; echo "EXIT=$?"
  ```
- 结论矩阵（每项都有 CPU 侧数值校验，不靠肉眼看图）：

| 能力 | API | 结果 | 实测校验 |
| --- | --- | --- | --- |
| 同格式整帧拷贝 NV12→NV12 | `imcopy` | ✅ | 两帧 3,110,400 B 逐字节比对，**不一致数 0** |
| 格式转换 NV12→RGB888 | `imcvtcolor` | ✅ | 首/末像素均 `(55,55,56)`（纯 Y=64 经 BT.601 limited，**不是 64**，符合色彩学预期） |
| 缩放 1080p→720p | `imresize` | ✅ | 纯色输入缩放后 Y 平面 `min=max=64`（stride/尺寸处理正确） |
| 裁剪 640×480 @ (100,50) | `imcrop` | ✅ | `dst[0]=150` = `src(100,50)`、`dst(639,479)=244` = `src(739,529)`，位置精确 |
| 裁剪 + 缩放 640×360→320×180 | `improcess`（`src_rect`+`dst_rect`） | ✅ | 首/末点 `1` / `229` 对源 `0` / `230`（双线性插值 ±1） |
| 粘贴 128×64 → dst (600,400) | `improcess`（无 blend，`IM_SYNC`） | ✅ | 落点像素变为源色 `200`，区外保持 `10`（偏移位置生效） |
| 粘贴 64×32 / 64×64 | 同上 | ❌ | `RGA_BLIT fail: Invalid argument` |
| alpha 混合 ARGB→NV12（全屏 1280×720） | `improcess` + `IM_ALPHA_BLEND_SRC_OVER` | ⚠️ 提交成功但值不符 | `Y(0,0)=205`（期望 ~70）、`UV(0,0)=(110,25)`（期望 ~(109,184)）；透明区 `Y(64,0)=64`、`Y(640,360)=64` 正确 |
| alpha 混合 ARGB→RGB888 64×32 | 同上 | ❌ | `Invalid argument`（与贴图同因：矩形过小，非格式问题） |

- 尺寸阈值扫描（src / dst 同为 1280×720 NV12，只改 rect 尺寸做同尺寸拷贝，**排除缓冲大小因素**）：

| 矩形尺寸 | 结果 |
| --- | --- |
| 16×16 / 32×32 / 32×64 / 64×32 / 64×64 | ❌ 失败 |
| 64×96 / 64×128 / 64×256 | ❌ 失败（宽仍是 64，加高无效） |
| 66×64 | ❌ 失败 |
| **68×64** / 70×64 / 96×64 / 104×64 | ✅ 成功 |
| 128×16 / 128×32 / 128×48 / 160×32 / 256×16 | ✅ 成功（高 16 也能过） |
| 127×64 | ❌ 但错误不同：`src, Error yuv not aligned`（奇数宽） |

→ 判据：**矩形宽度 ≥ 68 且偶数对齐，高度无此下限**；**面积不是判据**（`256×16` 面积 4096 成功，`64×64` 面积同为 4096 却失败）。

- 记账与资源（每轮末尾）：
  - `group usage after put` 恒等于本轮申请字节总量（`4,500,992` / `5,043,072` / `5,083,136`），`group cleared` 正常返回
  - fd 不泄漏：RGA 侧只 import 不 close（fd 归 MPP），`mpp_buffer_put` 后随缓冲回收；RGA 句柄必须 `releasebuffer_handle`
  - 前提是所有 RGA 调用同步完成（`imresize` / `imcopy` 默认 `sync=1`；`improcess` 传 `IM_SYNC`），因此 `mpp_buffer_put` / `FrameMemDeinit()` 之前 job 一定已结束
- 结论：
  - ✅ **MPP DRM 缓冲可直传 RGA**，路径固定为 `mpp_buffer_get_fd(native)` → `importbuffer_fd()` → `wrapbuffer_handle()`，**不需要物理地址、不需要 CPU VA、不需要 cache flush**（DRM 映射非 cacheable，CPU 写完硬件立即可见）
  - ✅ 可落到 `src/platform` 的能力：格式转换、缩放、裁剪、裁剪 + 缩放、纯拷贝粘贴（宽 ≥ 68 且偶数）
  - ⚠️ **叠字暂不走 RGA**：混合能提交但输出值不符 alpha 语义（上表），未标定不能上产品；现有 CPU 叠字（`OsdRenderer` → `FrameDrawer::blit` 直接写 `data[]`，即 DRM 映射的 VA）**零改动可用**
  - 封装必须内置回退：矩形宽 < 68 就走 CPU。否则驱动只回一句笼统的 `Invalid argument`，极易被误判成"内存 / cache 问题"而白查半天
  - 同一块缓冲可串行复用（CPU 叠字 → RGA 缩放 → VPU 编码），每步同步返回后再交接
- 未做 / 受限（明确不在本次范围）：
  - 混合的通道顺序与 alpha 语义**未标定**（需系统写单通道纯色再回读）；`imosd()` / `imcolorkey()` 未测
  - 未测性能：单次耗时、带宽占用、与 VPU/CPU 的争用
  - 非 rk3588 未验证（`FrameMem` 在那条分支仍走 `new[]`，RGA 无从 import）
  - 编码器零拷贝（`mpp_frame_set_buffer`，去掉 `rk_mpp_encoder.cpp` 的两段 `memcpy`）属后续任务，本次**未改一行仓库代码**
  - 探针文件留在 `/tmp`，不进 git

---

### 5.18 L2 · 顶层 `Makefile` 薄包装 + 默认构建目录 `build/` → `out/`（2026-11-12）

- 代码基线：`rk3588 @ 12f5480` + 工作树（`Makefile` / `.gitignore` / `src/platform/CMakeLists.txt` 未提交；`src/main/*` 另有用户改动，未纳入本次提交）
- 目标：给 CMake 加一层薄包装（**规则仍全在 CMake**，Makefile 只转发），默认构建目录从 `build/` 换成 `out/`
- 命令：
  ```bash
  make help          # 列出 target 与可覆盖变量
  make info          # BUILD/JOBS/CMAKE/PLATFORM + 是否已 configure + out/{bin,lib} 内容
  make distclean     # 未加 FORCE=1 → 期望拒绝
  make reconfigure && make
  make run
  ```
- 结果摘要：
  - `make` 首次全量 → `[100%] Built target EdgeVisionService`，`grep -cE 'error:|Error [0-9]'` = **0**
  - `out/lib`：`libcapture.so` `libcommon_api.so` `libdecoder.so` `libencoder.so` `libpipeline_api.so` **`librtsp.so`**；`out/bin/EdgeVisionService`
  - `make help` / `make info` → `RC=0`；`make distclean`（无 `FORCE=1`）→ `RC=1` 拒绝，`out/` 未被创建
  - `make run` → 加载 `../config/node.json`（4 条链）、`*:8550` 监听、3 路 mp4 实测 23.72–24.04fps；`vi0`（`/dev/video0`）打不开但**其余链照常出帧**（P0-2 已修的既有行为），进程需 `SIGINT` 退出
- **踩坑（P1-2 被换目录当场触发）**：
  - 现象：`out/` 首次编译在 `src/pipeline/module_push/module_push.cpp` 报 `zlm_push_server.h: No such file or directory`，`module_vi.h` 报 `libavformat/avformat.h: No such file or directory`；而同一份源码在 `build/` 下一直编得过
  - 定位：比较新旧 `src/pipeline/CMakeFiles/pipeline_api.dir/flags.make` 的 `-I` 列表 → 旧 `build/` 多 `-Iinstall/rk3588/include` 与 `-Isrc/platform/rtsp`；再比 `CMakeCache.txt` → 旧缓存有 `BUILD_RTSP_MODULE:BOOL=ON`，新目录**完全没有这个键**
  - 根因：`BUILD_RTSP_MODULE` 只在 `src/platform/CMakeLists.txt:34` 被读，**从未 `option()` 声明**（同文件另外三个开关都声明了，属遗漏）→ 新目录里它是空值 → `rtsp` target 不加入 → `platform_api` 少 `INTERFACE` 链 `rtsp` → pipeline 丢掉 `rtsp` 的 `PUBLIC ${ZLM_INCLUDE_DIRS}`（= `install/rk3588/include`，而它同时是 FFmpeg 与 ZLM 头的唯一来源）
  - 修复：`src/platform/CMakeLists.txt` 补 `option(BUILD_RTSP_MODULE "..." ON)`；HANDOFF §1.4 第 3 条与 STATUS §4.2 P1-2 同步标已修
  - 为什么难发现：旧 `build/CMakeCache.txt` 里那条手工缓存值把缺陷掩盖了；文档甚至把"新目录不编 rtsp"写成旁注，没当成**必现故障**
- 操作注意（非交互验证）：
  - `make run` 内部是 `sh -c 'cd out && ...'`，外部用 `pkill -INT -f bin/EdgeVisionService` 只命中 `sh`，**不会转发给子进程**；要给真实 PID 发 `kill -INT <pid>`（交互式终端按 `Ctrl+C` 是发给整个前台进程组，没有这个问题）
  - 清理后核对 `pgrep -af bin/EdgeVisionService` 为空 + `ss -ltnp | grep 8550` 为空
- 未做 / 受限：
  - `testnode` / `test_builder` 未构建：`src/main/CMakeLists.txt:20` 的 `# add_subdirectory(test)` 当前为注释（用户有意关闭）；`make run-node` 会给出提示并退出 1
  - **验收脚本路径未统一**：`scripts/tests/run_t{1,2,3,5}*.sh` 内写死 `build/`（`-B build` / `--build build` / `-L build/lib` / `./build/bin/test_builder`），与默认 `out/` 不一致；本次**未改脚本**（超出本任务范围，且 `test/` 目录已按用户要求注释），`make test` / `make test-t5` 只打印提醒。统一路径待后续任务
  - x86 未验证（P0-1 既有失败）

---

### 5.19 L2 · 崩溃现场采集：可读报告 + core（gdb 看变量）+ 诊断脚本（2026-11-14）
- 代码基线：工作树（未提交）；构建目录 `out/`，`CMAKE_BUILD_TYPE=RelWithDebInfo`
- 做了什么：
  - 新增 `src/common/crash/crash_handler.{h,cpp}`：`sigaction(SA_SIGINFO|SA_RESETHAND|SA_ONSTACK)` 抓 SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT（+SIGQUIT），写完报告后**先解除信号屏蔽再 `tgkill` 重抛**，让内核按 `core_pattern` 落 core；`std::set_terminate` 抓未捕获异常（demangle 类型 + `what()`）；handler 全程 async-signal-safe（无 `snprintf`/`malloc`/`cerr`）
  - 构建：顶层 `CMakeLists.txt` 未指定时默认 `RelWithDebInfo`（`-g`）+ `-fno-omit-frame-pointer`；`src/main/CMakeLists.txt` 加 `-rdynamic`（否则 `backtrace_symbols` 只有裸偏移）；`main.cpp` 最前面安装 handler + `SetCrashTag("config", ...)`
  - 脚本：`scripts/coredump/{enable_coredump,symbolize_report,analyze_core,gcore_now}.sh` + `evs-edgevision.service`
- 命令与结果：
  ```bash
  make reconfigure && make        # 0 error；crash_handler.cpp 编进 libcommon_api.so
  # 仓库外探针 /tmp/evs_crash_probe.cpp（-O0 -g -rdynamic）
  ulimit -c unlimited; cd /tmp/evs_crash && /tmp/evs_crash_probe
  ```
  - `probe_rc=139`；生成 `crash_evs_crash_probe_<pid>_<epoch>_sig11.log` + `core.<pid>`（589,824 B）
  - gdb：`#3 crash_in_worker (chain_id=7, frame=0x…)`、`p = 0x0`、`#4 main … f = {width = 1920, height = 1080, tag = "vi0"}` → **core 里能读到局部变量**
  - `symbolize_report.sh` → `crash_in_worker(int, Frame*) /tmp/evs_crash_probe.cpp:17`、`main …:38`
  - 真实程序：`cd out && timeout --preserve-status -s QUIT 6 ./bin/EdgeVisionService ../config/node.json` → `RUN_RC=131`（128+3）；报告 `out/crash/crash_EdgeVisionService_75879_1794659287_sig3.log` 含 `config=../config/node.json` tag、栈顶 `clock_nanosleep ← main+0x574`；core `out/core.75879` = 353,808,384 B
  - `analyze_core.sh out/core.75879 out/bin/EdgeVisionService` → gdb 退出码 0、24 个线程全列、`libpipeline_api.so`/`libcommon_api.so` 等 14 个 `.so` 全部 `Yes`（修 solib 顺序后 `Could not load shared library symbols` = 0）
- 结论：✅ 通过（报告 / core / 符号化 / 活进程快照四环打通；修掉两处坑：handler 内信号屏蔽导致无 core、`backtrace_symbols` 偏移语义导致 `?? ??:0`，见 BUG_CASES B12/B13）
- 未做 / 受限：`enable_coredump.sh` 未执行（需 root；本机 `core_pattern` 仍为 `core`，core 落在进程 cwd）；`gcore_now.sh` 未实跑（会 attach 活进程）；systemd 单元未部署

### 5.20 崩溃采集补齐：体检 / 归档改名 / 两个 start.sh / 流程文档（2026-11-14，L2）

- 任务：补上"为什么抓不到"的可执行体检、让 core 名字自动带函数名/文件/行号、给 `out` 与 `build` 各一个 `start.sh`、写全链路文档
- 改动：新增 `docs/ops/CRASH_DUMP.md`、`scripts/coredump/check_coredump_env.sh`、`scripts/coredump/collect_core.sh`、`scripts/run/out/start.sh`、`scripts/run/build/start.sh`；`enable_coredump.sh` 的 pattern 改为 `%e.%p.%t.sig%s`；`evs-edgevision.service` 改 `ExecStart=…/scripts/run/out/start.sh`；`COMMANDS.md` 加 §2.5 / §11.7 / §11.8 / §12
- 命令与结果：
  ```bash
  bash -n scripts/coredump/*.sh scripts/run/*/start.sh     # 8 个脚本全 syntax_ok
  scripts/coredump/check_coredump_env.sh                   # PASS=5 WARN=9 FAIL=0，rc=0
  scripts/coredump/collect_core.sh /tmp/evs_crash/core.75255 /tmp/evs_crash_probe -o /tmp/evs_arch
  scripts/coredump/collect_core.sh out/core.75879 out/bin/EdgeVisionService
  timeout --preserve-status -s INT 5 scripts/run/out/start.sh; echo RC=$?
  timeout --preserve-status -s INT 4 scripts/run/build/start.sh; echo RC=$?
  ```
  - 体检输出：`core_pattern='core'`（相对路径 + 无 %p/%t/%e）4 条 WARN、`ulimit -c 0/unlimited`、`/var/lib/evs/coredump` 不存在、`coredump_filter=0x33` 不含代码段、无 `sysctl.d`/`limits.d`/unit；`PASS=5 WARN=9 FAIL=0`
  - 探针 core 归档名：`core.evs_crash_probe.75255.1794659161.sig11.crash_in_worker@evs_crash_probe.cpp:17`，内含 `core`（inode 相同）/`meta.txt`/`crash_thread_bt.txt`/`backtrace_all_threads.txt`/`sharedlibs.txt`/`report.log`（按 pid 自动配对）
  - 真实 core 归档名：`core.EdgeVisionService.75879.1794659287.sig3.std::this_thread::sleep_for_…@this_thread_sleep.h:82`，`meta.txt` 含 `exe_build_id=5f74f0ea…`、`core_pattern=core`、`ulimit_c=0/unlimited`；`backtrace_all_threads.txt` 20,855 B
  - `out` 版 `start.sh`：打印 6 行环境（`ulimit -c=unlimited`、`EVS_CRASH_DIR=<root>/crash`、`core_pattern=core`）→ 4 路出帧（`实测=23.9~29.9fps`）→ `[crash] 崩溃处理已安装 … rlimit_core=enabled` → `RC=0`
  - `build` 版 `start.sh`：同样 4 路出帧并 `RC=0`；日志**无 `[crash]` 行**（`build/` 是 11-12 旧产物，不含崩溃采集）
- 结论：✅ 通过。core 名字现在可自动带「程序 + pid + 时间 + 信号 + 函数@文件:行号」，且两个构建目录都能一键启动；体检脚本能在复现前就判出"抓不到"
- 未做 / 受限：`enable_coredump.sh` 需 root 未执行（`core_pattern` 仍为 `core`）；`gcore_now.sh` 未实跑；systemd 单元未部署（§12 只给说明与命令）

### 5.21 L2 · T6 通信层：`CommBase` + `UdpComm` / `MqttComm` + 全局 `CommManager`（2026-11-14）

- 代码基线：`rk3588 @ c6d040c` + 工作树（`src/comm/` 未提交）
- 目标：给服务加通信层 —— 抽象基类 + 两种后端（UDP / MQTT）+ server/client 角色在初始化时可选 + 一个全局单例工厂，落在 `src/comm/`
- 改动（新增 12 文件，改 1 文件）：
  - `cmake/FindMosquitto.cmake`：`NO_DEFAULT_PATH` 只认 `install/<平台>`，找 `mosquitto/mosquitto.h` + `libmosquitto.so`，缺失 `FATAL_ERROR`（`install/rk3588` 已有 2.0.22，未新增任何第三方）
  - `src/comm/comm_types.{h,cpp}`：`CommType{kUdp,kMqtt}` / `CommRole{kServer,kClient}` / `CommState` / `CommConfig`（两后端字段并集）/ `CommFrame`（`data` 仅回调期间有效）/ 回调 + `ToString` / `ParseCommType` / `ParseCommRole`
  - `src/comm/comm_base.{h,cpp}`：模板方法 `Init/Start/Stop/Send/SendText` + 内部接收线程 + 状态机 + `last_error()`；纯虚 `DoInit/DoStart/DoStop/DoSend/ReceiveLoop`；`Stop()` 顺序 = `running_=false` → `DoStop()` → `join()`
  - `src/comm/udp_comm.{h,cpp}`：POSIX `socket` + `poll`；server = `bind` + 记住最近对端回包，client = `connect`；`DoStop()` 用 `shutdown` 唤醒 `poll`（使 `Start` 可重复）；pimpl 隐藏 `<netinet/in.h>`
  - `src/comm/mqtt_comm.{h,cpp}`：libmosquitto **C API** + pimpl（头文件只前向声明 `struct mosquitto;`）；`mosquitto_lib_init/cleanup` 进程级引用计数；`NO_CONN`/`CONN_LOST` 按 `reconnect_delay_ms` 重连并重订阅；通配订阅时发布主题自动落 `evs/v1/comm/evt/{server,client}`（带 `#` 的主题不能作为发布主题）
  - `src/comm/comm_manager.{h,cpp}`：`getInstance()` 单例 + `recursive_mutex`；`Create(CommConfig)` / `Create(type,role,host,port)` 工厂 + `<type>-<role>-<n>` 自动命名；`Find/Destroy/Start/Stop/StartAll/StopAll/Clear/names/size`；统一回调注入通道名
  - `src/comm/CMakeLists.txt`（`add_library(comm_api SHARED ...)` + `test_comm` 可执行）、`src/comm/README.md`、`src/CMakeLists.txt`（启用 `add_subdirectory(comm)`）、`scripts/tests/t6_comm.cpp`、`scripts/tests/run_t6_comm.sh`
- 命令与结果：
  ```bash
  cmake -S . -B out && cmake --build out --target test_comm -j8   # configure 打印 Found Mosquitto: install/rk3588/include；build rc=0
  make                                                            # rc=0；out/lib 多出 libcomm_api.so，out/bin 多出 test_comm
  ./scripts/tests/run_t6_comm.sh                                   # 无 broker：管理器 12 项 + UDP 17 项 PASS，MQTT 段 [SKIP]
  ./install/rk3588/sbin/mosquitto -c /tmp/evs_mosq_test.conf -d    # listener 1883 + allow_anonymous true
  LD_LIBRARY_PATH="out/lib:install/rk3588/lib" ./out/bin/test_comm # 43 项全 PASS、fail=0
  timeout 12 make run                                              # 4 路出帧 23.9~29.9fps、FreeMem: 释放 50 块、正常退出
  ```
  - 管理器段：`Clear()` 后为空 / `Create(udp,server)` OK / Init 后未 Start 时 `state=stopped` / 未 Start 就 `Send` 失败 / `Find` 返回同一对象 / 同名创建被拒且 `last_error="通道名已存在: probe-udp"` / `Destroy` 后 `Find=nullptr` / 空 name 自动命名 `udp-server-1` / `port=0` 与 UDP client 缺 host 均创建失败
  - UDP 段：39210 起找空闲端口 → client `ping` → server 收到且 `peer="127.0.0.1:<client 端口>"` → server `pong` 回给最近对端 → client 收到；重复 `Start` 幂等返回 true；`Stop` 两次后 `state=stopped`；`Destroy` 后注册表清空
  - MQTT 段：server 订阅 `evs/v1/#`、client 订阅 `evs/v1/comm/cmd/#` 并上报到 `evs/v1/media/evt/heartbeat`；client 发布 → server 收到且 `frame.topic="evs/v1/media/evt/heartbeat"`；server 发布 `evs/v1/comm/cmd/pong` → client 收到；`Stop` 后两端 `stopped`；broker 日志：两个客户端 `evs-comm-<pid>-1/2` 真实连上（p2, c1, k30）
- 断言分布：管理器 **12** 项 + UDP **17** 项 + MQTT **14** 项 = **43** 项；无 broker 时前 29 项 PASS、MQTT 段 SKIP（不计失败）
- 过程中修正的一处测试缺陷：最初让 client 发布到 `evs/v1/comm/cmd/ping`（落在自己订阅的 `evs/v1/comm/cmd/#` 内）→ MQTT 会把发布者的消息回灌给发布者，client 首帧是自收的 `hello-from-client`，断言「client 内容 = hello-from-server」FAIL。**这不是实现 bug**（MQTT 正常语义），改为上报/命令主题分离后全 PASS，并把这条例外写进 `src/comm/README.md` §3.1
- 结论：✅ 通过。通信层可独立使用（`libcomm_api.so`），UDP 回环与 MQTT pub/sub 回环均实测；主程序与 4 路链路的构建、出帧、`FreeMem` 零回归
- 未做 / 受限：**未接进主链路**（`main.cpp` 未创建通道）；未做 TLS、消息协议/分帧、UDP 多对端会话表、`epoll` 多路复用；MQTT 只测了 v3.1.1 + QoS 0（未测 QoS 1/2 与断线重连的真实 brokers 掉线场景）；`test_comm` 的 MQTT 段依赖本机 broker（无则 SKIP，不计失败）

### 5.22 L2 · 进程拆分：`evs_media` / `evs_comm` + `EVS_PROCESS` 进程可选编译（2026-11-14）

- 目标：媒体处理与通信处理拆成两个独立可执行；`cmake` 与 `make` 都能**只编其中一个进程**，不指定则都编。
- 代码改动：
  - `src/main/media/media_service.{h,cpp}`：把原 `main.cpp` 的编排（崩溃 handler → 配置 → `MemInit` → `build_all` → 信号 → `start_all` → 有序停止 → `FreeMem`）抽成 `evs::media::Run()`；日志前缀保持 `[main]`（既有 TESTLOG 期望逐行不变）。
  - `src/main/media/main_media.cpp`：`evs_media` 入口（argv → app_name `evs_media` → `Run()`）。
  - `src/main/comm/main_comm.cpp`：`evs_comm` 入口 —— 读 `config/comm.json` / `../config/comm.json`（或 `argv[1]`）→ `CommManager::Create` → `SetReceiveCallback` / `SetStateCallback` → `StartAll` → 等信号 → `StopAll` + `Clear`。**配置语法/取值错误退出码 1**；配置缺失 / 无通道 / 单通道启动失败**不退出**。
  - `src/main/CMakeLists.txt`：新增 `EVS_PROCESS`（CACHE STRING，默认 `all`；取 `media | comm | media,comm`）→ `EVS_WITH_MEDIA` / `EVS_WITH_COMM`；未选中的可执行设 `EXCLUDE_FROM_ALL`；非法值 `FATAL_ERROR`。
  - `src/main/main.cpp`：降为兼容壳（`EdgeVisionService` → `evs::media::Run()`）。
  - 顶层 `Makefile`：`media` / `comm`（单 target）、`proc PROC=...`（改默认集 + reconfigure + 构建）、`run-media` / `run-comm`、`info` 打印 `EVS_PROCESS`、`help` 增「进程」段。
  - `config/comm.json`：示例通道 `cmd`（`mqtt` / `server` / `127.0.0.1:1883` / `evs/v1/#`）。
- 构建验证：
  | 命令 | 结果 |
  | --- | --- |
  | `make`（默认 all） | rc=0；`out/bin` 四个可执行：`evs_media` / `evs_comm` / `EdgeVisionService` / `test_comm` |
  | `cmake -S . -B /tmp/evs-pm -DEVS_PROCESS=media` + build | rc=0；`bin` 只有 `evs_media` + `EdgeVisionService`；打印 `主进程选择: EVS_PROCESS=media -> media=TRUE comm=FALSE` |
  | `cmake -S . -B /tmp/evs-pc -DEVS_PROCESS=comm` + build | rc=0；`bin` 只有 `evs_comm`（+ `test_comm`） |
  | 在 `-DEVS_PROCESS=media` 的树里 `cmake --build <树> --target evs_comm` | rc=0 —— 未选中 ≠ 不存在，单 target 随时可编 |
  | `make media` / `make comm` | rc=0（不重新 configure，只编对应 target） |
  | `make proc PROC=comm` → `make info` → `make proc PROC=all` | 全 rc=0；中间 `EVS_PROCESS = comm`，恢复后 `= all` |
  | `cmake -S . -B /tmp/evs-bad -DEVS_PROCESS=foo` | rc=1；报 `EVS_PROCESS 不认识 'foo'；可选值：all \| media \| comm \| media,comm` |
- 运行验证：
  - `timeout --preserve-status -s INT 14 make run-media` → 4 条链建成（`ch0: vi0→vpss0→rtsp0→print0` …）、`[print3] 实测=23.82fps`、`[MemManager] FreeMem: 释放 50 块 / 100 个槽位`、`[main] FreeMem 完成，进程正常退出`；ZLM 日志前缀 `[evs_media]`（app_name 生效）。
  - `timeout --preserve-status -s INT 14 make run`（兼容壳）→ 同样 4 路 + 释放 50 块 + 正常退出；ZLM 前缀 `[EdgeVisionService]`。**与拆分前输出一致 ⇒ 薄壳回归通过**。
  - `make run-comm`（无 broker）→ `[comm] 配置来源: ../config/comm.json`、`通道 1 个`、`通道就绪 cmd（mqtt / server / 127.0.0.1:1883）`、`状态 → error`、`启动通道 cmd 失败: … Connection refused（broker 起了吗？…）`、`运行中（Ctrl+C 退出）`；SIGINT 后 `StopAll` + `Clear` → `通道已清理，进程正常退出`（直接跑二进制 **rc=0**）。
  - `make run-comm`（临时 broker：`./install/rk3588/sbin/mosquitto -c /tmp/evs_mosq_test.conf -d`）→ `通道=cmd → running`、`1 个通道已启动`；同时跑 `out/bin/test_comm` → `evs_comm` 打出 `[comm] 收包 通道=cmd topic=evs/v1/media/evt/heartbeat peer=127.0.0.1:1883 size=17 body="hello-from-client"` 与 `topic=evs/v1/comm/cmd/pong … body="hello-from-server"`；`test_comm` 仍 43 项 PASS、`fail=0`。
- 结论：✅ 通过。媒体行为与拆分前逐行一致（薄壳回归）；通信进程可独立启停，收包路径端到端可用（broker → `evs_comm` → 回调打印）。
- 未做 / 受限：`evs_media` **尚未**接入 `comm_api`（不建通道、不发 `media/evt/*`）；`evs_comm` 不拉起/守护 broker；无进程间消息编解码与命令路由、无心跳超时判定；`src/main/test/` 仍未接入构建；`evs_upgrade` 未创建。
- 收尾回归（同日）：`make` rc=0（`out/bin` = `EdgeVisionService` / `evs_comm` / `evs_media` / `test_comm`）；`bash scripts/tests/run_t6_comm.sh` rc=0（UDP 段全 `[PASS]`、MQTT 段因本机无 broker `[SKIP]`，`fail=0`）。

### 5.23 L2 · `make run-*` 按下 Ctrl+C 后的收尾：去掉误导性的 `*** Interrupt`（2026-11-14）

- 现象：关闭程序（Ctrl+C）后，日志在程序自己的「进程正常退出」之后多出一行 `make: *** [Makefile:131: run-media] Interrupt`；`timeout --preserve-status -s INT … make run-media` 退出码 **130**。看起来像崩溃，实际程序已 `return 0`。
- 根因（三层，缺一层都不成立）：
  1. 运行目标的配方是 `@cd $(BUILD) && $(RUN_ENV) ./bin/…` —— 有 `&&` 就必须有 shell；
  2. Ctrl+C 把 SIGINT 发给**整个前台进程组**：make、外层 shell、程序三者都收到；
  3. 程序自己 `signal(SIGINT, OnSignal)` → 有序停止 → `return 0`；但外层 shell 被 SIGINT 打死 → make 判定该命令「被中断」→ 打印 `Interrupt`；make 自身也被 SIGINT 打断 → `timeout --preserve-status` 原样转出 130。
- 修复：`run` / `run-app` / `run-media` / `run-comm` / `run-node` 配方末尾加 `exec` —— shell 被程序**替换**，make 的直接子进程就是程序本身（正常退出 0），不再有 shell 被打死 → `Interrupt` 行消失。原因写在 `Makefile` 的 `RUN_ENV` 注释里（防后人删 `exec`）。
- 验证（两种等价 Ctrl+C：`os.killpg(pgid, SIGINT)`、`timeout --preserve-status -s INT`；2026-11-14）：
  | 命令 | `Interrupt` 行 | make / 程序退出码 |
  | --- | --- | --- |
  | `make run-media`（改前） | 1 行 | 130 |
  | `make run-media`（改后） | 0 行 | 130（make 被打断）/ 程序 0 |
  | `make run-comm`（改后，无 broker） | 0 行 | 130 / 程序 0 |
  | `make run`（改后，兼容壳） | 0 行 | 130 / 程序 0 |
  | `scripts/run/out/start.sh`（脚本本身 `exec`） | — | **0** |
  | 直跑 `out/bin/evs_comm ../config/comm.json` | — | **0** |
  三次 `make run-*` 的尾部都仍是 `[main] FreeMem 完成，进程正常退出` / `[comm] 通道已清理，进程正常退出`；`grep -c 'Interrupt'` = 0。
- 顺带纠正文档旧结论：`timeout --preserve-status -s INT … make run-*` **不可能**是 0（SIGINT 打在 make 上），`docs/ops/COMMANDS.md` §2.1 / §2.3 / §10 已改为「make 形式 130、程序自身 0、要看程序 rc 用 `start.sh` 或直跑二进制」，§9 踩坑表加了三行（Interrupt / 130 / `make run` 与 `run-media` 输出相同）。
- 用户提问澄清：`make run` 与 `make run-media` 输出逐行相同，是因为两者调用**同一个** `evs::media::Run()`（`EdgeVisionService` 只是历史兼容名），差异只有崩溃报告里的 `app_name`（`EdgeVisionService` / `evs_media`）与 ZLM 日志前缀；`evs_comm` 是另一个进程，打 `[comm]` 前缀。
- 改动范围：只改 `Makefile`（4 个配方 + 注释）与文档，**未动 `src/`**，所以本机最后一次代码构建仍是 `0117907`，无需重编。
- 入库与推送（用户批准「全部一起提交推送」）：本批（`Makefile` + `docs/HANDOFF.md` + `docs/history/TESTLOG.md` + `docs/ops/COMMANDS.md`，4 文件 +60/−11）提交为 **`c61dc21`**；连同 `0117907`（40 文件）与 `809c5e7`（2 文件）执行 `git push origin rk3588` → `eb46940..c61dc21  rk3588 -> rk3588`、`push_rc=0`；推送后 `origin/rk3588 = c61dc21`。
- 追问澄清（2026-11-15）：有人怀疑「程序退出时报错是 core 采集（`crash_handler`）在退出时出错」——**不成立**：`crash_handler` 只装 `SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT/SIGQUIT` + `set_terminate`，无 `atexit` / 析构钩子，完全不碰 `SIGINT/SIGTERM`（后者由 `media_service.cpp:129` 的 `OnSignal` 接管）；直跑 `out/bin/evs_media` + `killpg(SIGINT)` 实测 **rc=0**，`out/crash/` 无新报告、`out/core.*` 无新 core（现存的 `out/core.75879` 338 MB 与 `crash_EdgeVisionService_75879_…_sig3.log` 是 §5.19 里 `timeout -s QUIT` 的验收产物，报告头写着 `signal = SIGQUIT`、栈顶 `clock_nanosleep ← main+0x574`）。
- 文档同步（2026-11-15）：根 `README.md` §2 快速开始把 `make run-media` 注释改为「程序自身退出码 0」，并新增两条 bullet（`make run` 与 `make run-media` 是同一个程序；退出码 130 ≠ 崩溃 + `exec` 后不再出现 `*** Interrupt`）；页脚代码校准点由 `f0b7899` 更正为 `0117907`、状态改为已推送。`HANDOFF.md` §2 第 8 条「长跑验证」同步纠正（原写 `timeout … make run-media` 得 `EXIT=0`，实测 make 自身 130；要看程序 rc 用 `start.sh` 或直跑二进制）。链接体检 `links=25 missing=0`、代码围栏成对。
- 结论：✅ 通过。

### 5.24 L2 · ZLM 日志级别：默认只留 error（2026-11-15）

- 问题：`make run-media` 的控制台被 ZLM 的 info 日志占满 —— 4 路跑 20s 共 **58 行** `I`（`EventPoller created`、每路的建流 / 心跳…），自己的 `[main] / [printN]` 反而难找。
- 现状（改前）：`src/platform/rtsp/zlm_push_server.cpp` 首次起流时 `mk_env_init2(4, 2, LOG_CONSOLE, NULL, 0, 0, NULL, 0, NULL, NULL)` —— 第 2 个参数 `2` = info。级别含义：`0=trace 1=debug 2=info 3=warn 4=error`；**C API 头文件只写「支持 0~4」**，枚举在 ZLM C++ 侧 `Util/logger.h`，`install/rk3588/include` 里没有该头。
- 修法：抽出 `static const int kZlmLogLevelDefault = 4` + `static int ResolveZlmLogLevel()`，读环境变量 `EVS_ZLM_LOG_LEVEL`（0~4；非法值打一行 `[zlm] 忽略非法 EVS_ZLM_LOG_LEVEL="9"（应为 0~4），使用默认 4` 后按默认走），`mk_env_init2` 第 2 个参数改成它。**只改级别**：线程数仍 4、输出通道仍 `LOG_CONSOLE`、仍不落文件日志。
- 先做仓外探针（`/tmp/zlm_log_probe.cpp`，链 `install/rk3588/lib/libmk_api.so`；先自己占住 `127.0.0.1:18551`，再让 ZLM 监听同端口以触发 W 级）：

  | `log_level` | 看到 `I` | 看到 `W` |
  | --- | --- | --- |
  | 2 | 有（`EventPoller created size: 1` …） | 有（`Bind socket failed: address already in use`） |
  | 3 | 无 | 有 |
  | 4 | 无 | 无 |

  ⇒ 过滤是「`level >= 设定值` 才输出」的单调关系，所以 4 只剩 error（探针里没造出 error，靠单调性推得；warn 在 4 级被压下、在 3 级保留即证）。
- 整机实测（`timeout --preserve-status -s INT 15~20 ./bin/evs_media ../config/node.json`，本机 4 路）：

  | 场景 | `I` 行 | 总行数 | rc | 结束状态 |
  | --- | --- | --- | --- | --- |
  | 改前（硬编码 2） | 58 | 239 | 0 | — |
  | 改后默认（4） | **14**（全部是 pre-main 的 `Load codec: …`） | 178 | 0 | `[print1]/[print2] 实测=23.77fps`、`FreeMem: 释放 50 块`、`[main] FreeMem 完成，进程正常退出` |
  | 改后 `EVS_ZLM_LOG_LEVEL=2` | 58（与改前一致） | 210 | 0 | 正常退出（环境变量覆盖生效） |
  | 改后 `EVS_ZLM_LOG_LEVEL=9` | 14 | — | 0 | 先打 `[zlm] 忽略非法 …`，按默认 4 |
  | `make`（重编本次改动） | — | — | 0 | `evs_media` / `EdgeVisionService` 重新链接，无告警 |

- 已知限制（实测，不是猜）：
  1. `Factory.cpp:40 registerPlugin | Load codec: VP8/VP9/H264/H265/AV1/JPEG/mpeg4-generic/opus/PCMA/PCMU/L16/MP3/MPV/MPA` 这 **14 行 info** 由 `libmk_api.so` 的**静态初始化阶段**打出（早于 `main`，更早于 `mk_env_init2`），级别那时还没设过 → **任何 `log_level` 都压不掉**（4 级实测仍在）。
  2. ZLM `ConsoleChannel` 写 **stdout**（探针 `2>/dev/null` 后 stderr 0 行、stdout 18 行）→ 用 `2>` 重定向压不掉，只能用终端侧 `grep -v registerPlugin`。
  3. C API 无运行期改级别接口 → 改 `EVS_ZLM_LOG_LEVEL` 后必须**重启进程**。
- 文档：`docs/ops/COMMANDS.md` 新增 **§2.6**（级别表 + 实测表 + 三条限制）、§9 踩坑表加 3 行；`docs/design/DESIGN_MULTI_PIPELINE.md` §2 第 1 行里「硬编码 `mk_env_init2(4, 2, …)`」改为指向新默认。
- 结论：✅ 通过（默认只留 error；`EVS_ZLM_LOG_LEVEL` 覆盖与非法值回退均实测；4 路功能不受影响）。

### 5.25 L2 · 升级骨架：`upgrade_api` + `evs_upgrade`（2026-11-15）

- 目标：把 [DESIGN_UPGRADE.md](../design/DESIGN_UPGRADE.md) 的方案落成**能编译、能跑、关键链路真实**的骨架；重活（解包 / systemctl / ffprobe）留明确桩，**桩必须失败且报 `E_NOTIMPL`，不许假装成功**。
- 新增库 `src/upgrade/` → `out/lib/libupgrade_api.so`：
  `upgrade_types.{h,cpp}`（Phase 11 / ErrorCode 16+1 ↔ 字符串）、`manifest.{h,cpp}`（清单解析 + semver + §5.5 判定 + 路径穿越拦截）、`verifier.{h,cpp}`（SHA-256 + Ed25519 + OpenSSL 版本自检）、`fetcher.{h,cpp}`（file/http 取数，`fork/execvp` 调 curl，`.part` + 重试退避）、`slot_manager.{h,cpp}`（releases/current/previous + 原子写 + 水位）、`health_check.{h,cpp}`（RTSP URL + TCP 探活）。
- 新增进程 `src/main/upgrade/` → `out/bin/evs_upgrade`：`main_upgrade.cpp` 只做 argv/崩溃 handler；`upgrade_service.{h,cpp}` 是状态机真源（CHECKING→DOWNLOADING→VERIFYING→STAGING→ACTIVATING→HEALTH_CHECKING→COMMITTED，失败 `Fail()` 落盘 + 上报，切换后不健康走 `DoRollback`）。命令分发遵守 comm_api 的硬约束：**收包线程只入队**，状态机只在主线程跑。
- 集成（与既有 `EVS_PROCESS` 机制同一套写法，未造新机制）：`src/CMakeLists.txt` 加 `add_subdirectory(upgrade)`；`src/main/CMakeLists.txt` 把原来对 `upgrade` 抛 `FATAL_ERROR` 的分支换成 `set(EVS_WITH_UPGRADE TRUE)`，并补 `all`/错误提示/`STATUS`/`add_subdirectory(upgrade)`；`Makefile` 加 `UPGRADE`/`UPGRADE_CFG` 变量、`upgrade`/`run-upgrade` 目标、`.PHONY`、`help`/`info`。配置 `config/upgrade.json`（§10.2 全字段 + `target`/`protocol`/`curl_bin`）。
- 头号风险（§11.2 OpenSSL 3.5.4 vs 系统 3.0.2）在 configure 阶段解决并**打出来**：
  `-- Found OpenSSL: …/install/rk3588/lib/libcrypto.so (found version "3.5.4")`、
  `-- upgrade_api: OpenSSL 3.5.4 (include=…/install/rk3588/include, crypto=…libcrypto.so)`；
  进程启动与 `--status` 再打 `OpenSSL 编译期/运行期`，两者不一致即头库错配。
- 验收（`bash scripts/tests/run_t7_upgrade.sh`，全本机、不碰 `/opt`、不需要 root）：

  | 组 | 断言 | 结果 |
  | --- | --- | --- |
  | 1 状态码映射（含枚举值冻结 0..10、16 个正式码逐字比对） | 11 | 全 PASS |
  | 2 semver（`1.4.10 > 1.4.9`、非法版本返回 2） | 8 | 全 PASS |
  | 3 / 3b 清单解析（正常 + schema/version/git_commit/target.abi/sha256/size_bytes/`..`/绝对路径/files 类型/rollback 类型/非 JSON/根非对象/越界回落） | 22 | 全 PASS |
  | 4 兼容性（hw/abi/同版本/降级/allow_downgrade/min_from/首装/abi 空） | 9 | 全 PASS |
  | 5 SHA-256（`"abc"` / `""` 已知向量、文件摘要、HexEqual 三种） | 8 | 全 PASS |
  | 6 Ed25519（**脚本现生成密钥对**：PEM 正例、32 字节裸公钥正例、改一字节/改签名/32 字节截断/签名文件缺失/公钥缺失反例） | 8（+1 SKIP 分支） | 全 PASS |
  | 7 槽位（布局、首装空指针、两次换链的 current/previous、切不存在的版本失败且不留坏指针、状态往返、原子写、`DirName` 边界、四个桩返回 `E_NOTIMPL`/false） | 30 | 全 PASS |
  | 8 取数（Resolve 拼接与绝对路径、ToString/ToFile、无 `.part` 残留、缺文件 `E_NET`、base_url 空被拒） | 11 | 全 PASS |
  | 9 RTSP（URL 解析三种、真起 listen socket 探活→可达、关掉后→不可达、`CheckFps` 桩不假装通过） | 11 | 全 PASS |

  CLI 用例（同一个 `evs_upgrade` 二进制 + 临时配置 `protocol=none`）：

  | 用例 | 期望 | 实测 |
  | --- | --- | --- |
  | `--help` | 0 | 0 |
  | `--status`（空槽位） | 0 | 0（打印全字段） |
  | `--check`（首装，签名正确） | 0 + `发现新版本 1.4.2` | 0 ✅ |
  | `--on-media-started`（无状态） | 0 + `忽略` | 0 ✅ |
  | `--rollback`（无 previous） | 2 + `没有 previous` | 2 ✅ |
  | `--verify`（正确签名 / 签名文件缺失） | 0 + `签名 OK` / 2 + `验签失败` | 0 / 2 ✅ |
  | `--apply --dry-run`（走到解包桩） | 2 + `E_NOTIMPL` | 2 ✅ |
  | 未知选项 | 1 + `不认识的选项` | 1 ✅ |
  | 清单 `target.hw=rk3566`（**用私钥重签**后再跑） | 2 + `E_HW` | 2 ✅ |
  | 清单改内容不重签 | 2 + `E_SIG` | 2 ✅ |
  | 源站缺清单 | 2 + `E_NET` | 2 ✅ |
  | 配置文件不存在 | 1（不静默用默认值） | 1 ✅ |

  落盘痕迹：`data/state/upgrade.json` 生成且含 `phase`；`opt/releases`、`opt/.staging` 建出。
- 构建回归：
  - `make` → `[100%] Built target EdgeVisionService`，`EXIT=0`；`out/bin` 三个进程 + 两个测试；
  - `cmake -S . -B /tmp/out_upg -DEVS_PROCESS=upgrade` → `主进程选择: EVS_PROCESS=upgrade -> media=FALSE comm=FALSE upgrade=TRUE`，构建 `EXIT=0`，`/tmp/out_upg/bin` 只有 `evs_upgrade`（+ 两个 `test_*`，它们不受 `EVS_PROCESS` 管，与 `test_comm` 既有行为一致）；
  - `make run-upgrade ARGS="--status"` → `rc=0`（真实配置，非 root：`/opt/edgevision` 创建失败 → `持久化=关` 降级继续）；
  - `run_t6_comm.sh` 复跑 → 43 项 PASS / fail=0（未回归）。
- 已知限制（写进 `src/upgrade/README.md` §5）：
  1. `--apply` 必在 STAGING 停住（`E_NOTIMPL`），`--rollback` 在切链前因「控制不了服务」中止 —— 这是**有意的安全行为**，不是 bug；
  2. 下载无进度百分比（`percent` 只有 0/100），需要 `curl -w` 解析或自研下载器；
  3. evt 三个子主题各占一条 MQTT 发布通道（`MqttComm` 的发布主题是通道级配置）；
  4. 掉电后的轮转恢复（读 `state/upgrade.json` 续做）未接，§6.4 矩阵已写明动作。
- 结论：✅ 通过（骨架可编译可运行可验收；桩的失败语义如实；未改既有媒体/通信路径）。

### 5.26 L2 · 三进程开机自启（systemd target + 一键安装脚本）+ 通信协议设计稿（2026-11-15）

- 目标：把「三个进程怎么开机自启」落成可执行产物（此前只有单进程 `evs-edgevision.service`），并把「UDP / MQTT / 共享内存怎么选、协议长什么样」写成设计稿。
- 新增文件：
  - `scripts/deploy/evs.target`（聚合，`WantedBy=multi-user.target`）
  - `scripts/deploy/evs-media.service` / `evs-comm.service` / `evs-upgrade.service` / `evs-rollback.service`
  - `scripts/deploy/install.sh`（`install` / `status` / `uninstall`；`--dry-run` 只渲染 + `systemd-analyze verify`）
  - `docs/design/DESIGN_IPC.md`（设计稿，明确「未落代码」）
- 验证（实测命令与结果）：

  | 检查 | 命令 | 期望 | 实测 |
  | --- | --- | --- | --- |
  | 脚本语法 | `bash -n scripts/deploy/install.sh` | rc=0 | 0 ✅ |
  | 占位符渲染 | `scripts/deploy/install.sh install --dry-run` | 5 个 unit 全部渲染到 `/tmp/evs-units.*`，`@@` 无残留 | 5/5 ✅ |
  | unit 语法 | 同上（内部 `SYSTEMD_UNIT_PATH=<dir>: systemd-analyze verify ...`） | 0 条项目相关告警 | 0 ✅（systemd 249；1 行系统 unit 权限噪音被过滤并计数） |
  | `StartLimit*` 段位 | verify | 不出现 `Unknown key` | 初版放 `[Service]` → 告警；**移到 `[Unit]` 后清零** ✅ |
  | 冲突提示 | install 时检测 `evs-edgevision` enabled | 打印告警 | 逻辑已写（本机未装旧 unit，未触发） |
  | 实装 | `sudo scripts/deploy/install.sh install` | — | **未执行**（需 sudo 改系统；属部署动作，不是本机测试项） |

- 关键事实（写进 `scripts/deploy/README.md` §3）：
  1. `StartLimitIntervalSec` / `StartLimitBurst` 属于 `[Unit]`；放 `[Service]` 会被 systemd 静默忽略（249 实测）；
  2. `Environment=LD_LIBRARY_PATH=$ROOT/out/lib` 不展开 `$ROOT` → `install.sh` 直接渲染成绝对路径；
  3. `ProtectHome=yes` 在部署根位于 `/home`、`/root` 下会挡住二进制 → 脚本自动注释该行；
  4. `evs-upgrade.service` 首期 `ProtectSystem=full` 而非 `strict`（`strict` + `systemctl` 的 D-Bus 风险见 `DESIGN_UPGRADE` §11.4 的告警）；
  5. `OnFailure=evs-rollback.service` 首期**注释**：骨架期 `--rollback` 会因 `E_NOTIMPL` 明确失败，P4 再打开。
- 文档同步：`docs/ops/COMMANDS.md` §12 重写为三进程版（§12.1 安装 / §12.2 状态 / §12.3 日志与 core / §12.4 历史单进程壳 / §12.5 替代方案）、`scripts/README.md` §1 登记 7 行、`scripts/deploy/README.md` 重写、`docs/design/README.md`「四篇→五篇」、`docs/README.md` 树与导览行、`docs/HANDOFF.md` §1.4/§1.9 两行。
- 通信设计稿要点（`DESIGN_IPC.md`）：控制面 MQTT（沿用 `evs/v1/<域>/<方向>/<动作>`，cmd QoS1 不 retain、heartbeat retain=1 + LWT）；同机高频用 shm 环（4 MB = 1024×4 KB，`write_seq` + 每槽 `seq` 防撕裂，慢读者 `drop_count`）；UDP 32 B 头（magic/ver/type/src/flags/len/seq/ts_us/crc16/topic_id/frag_idx/frag_cnt/reserved）+ 单包 payload ≤ 1200 B；大块数据走 DMA-BUF fd（`SCM_RIGHTS`，**跨进程 import 待实测**，未实测前返回 `E_NOTIMPL`）。
- 构建回归：`make` → `RC=0`（增量，`[100%] Built target EdgeVisionService`，四个库 + 三进程 + 两个测试全绿）；本次改动只涉及 `scripts/` + `docs/`，未触碰 C++ 与 CMake。
- 链接体检：全仓 md 相对链接 `checked=226 / missing=2`，两条均为历史误报（`src/comm/README.md` 里把函数签名写成链接语法 `（const std::string &name, …）` 的形式被正则当成路径），本次新增/修改的文档 **0 条失效链接**。
- 结论：✅ 部署产物与设计稿就绪；**未在本机实装 unit**（需 sudo，属运维动作），设计稿零代码。



### 5.27 L2 · `make run-all`：三进程一起跑（开发态一键入口）（2026-11-15）

- 目标：回答「`make run` 为什么只起一个进程 / 三个进程怎么一起跑」，在**不装 systemd、不需要 root**的前提下给一个一键入口，同时保留 `run-media` / `run-comm` / `run-upgrade` 单独调试。
- 新增 / 改动：
  - `scripts/run/run-all.sh`（新，bash）
  - 顶层 `Makefile`：`run-all`（`build` 依赖 + `bash scripts/run/run-all.sh $(BUILD)`）、`logs`（`tail -f $(BUILD)/logs/*.log`）、`.PHONY` / 头部注释 / `help` 同步
  - 文档：`scripts/README.md`（树 + §1 表格 + §3）、`scripts/run/README.md`（新 §2.1）、`docs/ops/COMMANDS.md` §2.2/§2.3、`docs/HANDOFF.md` §0/§1.2/§1.9、`.clinerules/00-handoff.md` §0
- 行为约定（与 systemd 对齐）：

  | 项 | 实现 |
  | --- | --- |
  | 启动顺序 | media 先起，轮询日志出现「条链路已启动」（上限 8 s）→ comm / upgrade（对应 `After=evs-media`） |
  | 日志 | `<build>/logs/{media,comm,upgrade}.log`，每次启动截断 |
  | 停机顺序 | SIGINT → media 先（等 25 s 走 `stop_all` → `FreeMem`，超时 SIGKILL）→ comm / upgrade（各 5 s） |
  | 异常 | 任一进程自己退出 → `wait` 取 rc → 打印 → 收尾其余 → 退出码 1 |
  | 缺进程 | 二进制不存在（`EVS_PROCESS` 没编）→ 跳过 + 告警；全缺 → `exit 1` |

- 实测：

  | 场景 | 命令 | 结果 |
  | --- | --- | --- |
  | 语法 | `bash -n scripts/run/run-all.sh` | rc=0 ✅ |
  | 目标展开 | `make -n run-all` / `make -n logs` | `bash scripts/run/run-all.sh out` / `tail -f out/logs/*.log` ✅ |
  | 三进程起 + Ctrl+C | `timeout -s INT 20 bash scripts/run/run-all.sh out` | 3 个 pid 全起；media 出帧 29.74 / 23.78 / 23.91 / 23.94 fps；收尾 rc 全 0；`pgrep` 无残留；脚本 `exit=0`（`timeout` 自身 124） ✅ |
  | media 日志尾部 | `tail out/logs/media.log` | `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` + `[main] FreeMem 完成，进程正常退出` ✅ |
  | comm 无 broker | `out/logs/comm.log` | `Connection refused` 后仍 `运行中`；SIGINT 后 `通道已清理，进程正常退出` ✅ |
  | upgrade 常驻 | `out/logs/upgrade.log` | `常驻模式：等待 evs/v1/upgrade/cmd/#`；SIGINT 后 `有序退出完成` ✅ |
  | 走 make 全链路 | `make run-all` + `pkill -INT -f 'scripts/run/run-all.sh'` | `MAKE_RC=0`，三进程 rc 全 0，无残留 ✅ |
  | 崩溃分支 | 起三个后 `kill -KILL <media pid>` | 脚本捕获 `rc=137` → 收尾 comm/upgrade → `exit=1`，无残留 ✅ |
  | `make logs` | `timeout 2 make logs` | 输出三份日志尾部（`RC=124` 是 timeout 到期） ✅ |
  | 缺进程分支 | `cmake -S . -B /tmp/evs-comm-only -DEVS_PROCESS=comm` + `timeout -s INT 6 bash scripts/run/run-all.sh /tmp/evs-comm-only` | 树里只有 `evs_comm` → 跳过 media/upgrade、起 comm；SIGINT 后 `comm 已停止（rc=0）` + `全部结束（exit=0）`、无残留 ✅ |
  | 缺构建目录 | `bash scripts/run/run-all.sh /tmp/no-such-build` / `... no-such-build` | 分别提示 `/tmp/no-such-build` 与 `<root>/no-such-build`，`rc=1` ✅ |
  | 修 B14 后回归 | `timeout -s INT 16 bash scripts/run/run-all.sh out` | 三进程全起、media `实测=23.94fps` + `FreeMem: 释放 50 块`、三个 rc=0、无残留 ✅ |

- 过程中踩到并修掉的 bug（**`docs/history/BUG_CASES.md` B14**）：`PIDS` 用 `0` 当「未启动」哨兵，而 `kill(2)` 里 `pid==0` 表示**当前进程组** → 缺进程时 `kill -0 0` 永远成功（空等 25 s）、`kill -KILL 0` 把脚本自己和外层 `timeout` 一起杀掉（表现为 `RC=137`）。修复：`wait_exit()` 先判 `pid <= 0` 直接返回。同一轮还修了「配置路径相对构建目录」的坑（`../config/*.json` → `$ROOT/config/*.json`），否则临时构建树里 comm 会被误判「配置不存在」跳过。
- 已知限制：
  1. `run-all.sh` 是**开发态**入口：无重启策略（进程崩了就整体收尾）、日志不轮转；生产用 systemd（`evs.target`）。
  2. 不拉起 mosquitto broker：`comm` / `upgrade` 报 `Connection refused` 后继续（与 `evs-comm.service` 的 `Restart=always` 语义相同，但这里不重启）。
  3. `EVS_PROCESS` 只编了部分进程时，`run-all` 只起已编的那几个（跳过 + 告警）。
- 顺带澄清（用户提问「是不是所有进程跑的都是同一个」）：不是。四个二进制 md5 / 大小都不同 —— `evs_media` `b76675a5…` / 798 560 B、`evs_comm` `5f22a9ad…` / 2 434 952 B、`evs_upgrade` `f8d6af20…` / 3 753 824 B、`EdgeVisionService` `7684c174…` / 798 576 B。但 **`make run` 与 `make run-media` 确实是同一个程序**（`src/main/main.cpp` 只有 `return evs::media::Run();`，只差崩溃报告的 `app=` 与 ZLM 日志前缀），且 `make run` 本身**只起一个进程**；此前仓库里没有「一键起三个」的目标（`grep -nE 'run-all' Makefile` 为空）。
- 结论：✅ 通过（三进程一键起停可用、异常路径有判据；**未改动 `src/` 与 CMake**，代码校准点不变）。
- 收尾：本笔与升级骨架、部署产物合并提交 `017b19d`（`upgrade: 升级骨架 + 三进程 systemd 部署 + make run-all 一键起停`，49 文件 +6800/−111），并与先前 2 笔 `docs:` + `422b2c4` 一起推送到 `origin/rk3588`（`7d5d222..017b19d`）；推送后 `git log origin/rk3588..HEAD` 为空、`git ls-remote origin refs/heads/rk3588` = 本地 HEAD；提交后复跑 `make` → `MAKE_RC=0`（14 个 target）。

### 5.28 L2 · 录像节点 `record`（fMP4 按关键帧分段 + 保留策略 + 磁盘/内存水位）（2026-11-30）

- 目标：在**不二次编码**的前提下把 push 的编码码流落成分段 MP4 —— `vi → push → record → print`，record 消费 `MemBlock` 上 `encoded` 槽位的 `EncodedPacket`，块照常 `push_input_pipe` + `release`，因此既可做中间节点也可做终点。
- 代码现状（**工作树，未提交**）：
  - 新增 `src/pipeline/encoded_packet.h`（`EncodedPacket` + `AnnexBHasIdr()`）、`src/pipeline/module_record/{module_record,mp4_muxer}.{h,cpp}`；节点源码与目录同名（`module_record.{h,cpp}`，头保护宏 `MODULE_RECORD_H`），`mp4_muxer.{h,cpp}` 作为非节点辅助封装留在同目录（2026-11-30 全仓 `moudle_*` → `module_*` 改名时统一）。
  - `PushNode`：`start()` 扫下游 `wants_encoded_packet()` → `publish_encoded_`；`sendFrame()` 先攒本帧 Annex-B（`pending_encoded_`）再推流；`run()` 每帧 `publish_encoded_packet()` 把 `new EncodedPacket` 挂到 `MemMeta` 的 `"encoded"` 槽位（同名覆盖由槽位析构释放；无录制下游时零拷贝）。
  - `PipelineNode` 增虚函数 `wants_encoded_packet()`（默认 false）；`NodeFactory` 注册 `record`；`PipelineBuilder::is_sink_type()` 增 `record`（可做中间/终点）；`pipeline/CMakeLists.txt` 加 2 个源文件 + `find_package(FFMPEG REQUIRED)` + **PRIVATE** 链 `avformat/avcodec/avutil`。
  - 配置：`config/node.json` ch0 加 `record` 节点（`dir=recordings`、`stream=ch0`、`segment_seconds=300`、`retention_days=7`、`min_free_mb=512`、`min_free_mem_percent=20`）。
- **构建阻塞已修**：`mp4_muxer.cpp` 直接 `#include <libavformat/...>` → 本仓库 `install/rk3588/include` 的 FFmpeg 头**没有 `extern "C"` 包裹**（`grep -c extern avformat.h` = 0），C++ 编译出 `_Z21avformat_free_context…` 等 C++ mangle 符号 → `libpipeline_api.so` 未定义符号、`evs_media` 链接失败（`undefined reference to avformat_alloc_output_context2` 等 17 条）。修法：按 `ffmpeg_capture.h` / `ffmpeg_decoder.h` / `ffmpeg_encoder.h` 的既有写法，把三个 av 头包进 `extern "C" { … }`。详见 BUG_CASES B15。
- 实测（板端本机，`out/bin/evs_media` 增量重建 `Built target evs_media`，0 warning）：

  | 检查 | 命令 / 配置 | 实测 |
  | --- | --- | --- |
  | 构建 | `make media` | 先复现链接失败（17 条 undefined）→ 加 `extern "C"` 后 `[100%] Built target evs_media` rc=0 ✅ |
  | 分段落盘 | 临时配置 `vi(file:test1.mp4,1024x576@24) → push(enable=false) → record(segment=2s) → print`，`timeout -s INT 25 ./bin/evs_media /tmp/evs_record_test.json` | `[rec0] 开始录像` / `录像分段完成 (120 帧, …)` 交替 5 次；每段 **5.0 s / 120 帧**（`gop=120` → 段长 = 不小于 `segment_seconds` 的整数个 GOP，符合注释） ✅ |
  | 有序停止 | 同上 SIGINT | `[vi0]`→`[rtsp0]`→`[rec0] 录像分段完成 (114 帧)`→`[rec0] 停止`→`[print0]`→`FreeMem 释放 50 块`；`timeout` 自身 rc=124，日志有「进程正常退出」 ✅ |
  | 无残留 | `ls /tmp/evs_record_test` | 末段由 `.tmp` 原子 rename 成 `.mp4`，**无 `.tmp` 残留** ✅ |
  | 可播性 | `ffprobe -show_entries stream=codec_name,width,height,duration` | 5 个文件全为 `hevc 1024x576`，duration 4.77 / 5.00 / 5.01 / 5.02 / 5.03 s ✅ |
  | 时间戳 | `ffprobe -show_entries packet=pts,dts,duration` | 120 包 DTS 严格递增（3750 tick @1/90000 = 24fps），首包 `K_`、其余 `__`（`AV_PKT_FLAG_KEY` 未串帧） ✅ |
  | 解码 | `ffmpeg -v error -i <mp4> -f null -` | 无解码错误；仅有 null muxer 的 `non monotonically increasing dts`（解码帧重采样到 1/1000 时的取整，MP4 本身 DTS 单调，见上一条） ✅ |
  | 保留策略 | 同上但 `max_files=2` | 第 3 段完成即打印 `超出文件数上限，删除: …_135031.mp4`，目录始终 ≤ 2 个成品段 ✅ |
  | 内存池 | 上述两轮运行 | `FreeMem: 释放 50 块 / 150 个槽位`（record 也释放块）；`rec0` 单帧耗时 0.03–0.11 ms ✅ |

- 默认配置实跑（含硬件摄像头，2026-11-30 复验）：`cd out && LD_LIBRARY_PATH="lib:../install/rk3588/lib" timeout --preserve-status -s INT 10 ./bin/evs_media ../config/node.json` → 4 条链路同时起（ch0 = `dev:/dev/video0` 640x480 NV12@30 → 1920x1080，ch1~3 = 文件 1024x576@24）。`[rec0] 开始录像: recordings/ch0_….mp4 (1920x1080, h265, 30fps)`；`rec0` 0.027~0.035 ms/帧，ch0 `实测=29.0~30.5fps`；SIGINT 后 `[rec0] 录像分段完成 (282 帧, 162 KB)` → `Record Node Stopped（累计写入 1 段）` → `[main] FreeMem 完成，进程正常退出` → `pgm_rc=0`（`--preserve-status` 取程序自身退出码）。`ffprobe`：`hevc,1920,1080`、duration 9.47 s；落点 `out/recordings/`（`dir=recordings` 相对进程 cwd）。`segment_seconds=300` 未到，只验证了「退出时收口」路径。
- 未测 / 已知限制：
  1. **4 路并发录像**未跑（默认配置只给 ch0 接 `record`；摄像头单路 1080p 已实测）；`segment_seconds=300` 的长段（跨多个 gop / 多段滚动）与 `retention_days=7` / `min_free_mb=512` 的场景未构造。
  2. `min_free_mem_percent` 暂停/恢复、`retention_days` 按天删除、`min_free_mb` 水位删旧段这三条分支**未构造场景**（只验证了 `max_files`）。
  3. `segment_seconds` 只是下限：MPP 编码器 `gop` 仍未接线（`module_push` 里标注「预留未生效」，实际 gop=120），所以 2 s 配置落成 5 s 段；要精确段长必须先让 `Mp4Encoder` 接受 `gop`。
  4. 录像目录是相对路径（`recordings` → 进程 cwd，`make run-media` 下即 `out/recordings`）；systemd 下按 `WorkingDirectory` 落点。
- 结论：✅ 录像节点可构建、可落盘、可播、按时长/关键帧切段、退出时收口最后一段、`max_files` 清理生效。本次修改 `src/pipeline/module_record/mp4_muxer.cpp`（include 包裹）+ 文档；录像节点本身仍属工作树未提交内容。
- 复验（2026-11-30，提交前编译检查）：`make`（全量 `all`：`evs_media` + `evs_comm` + `evs_upgrade` + `test_comm` + `test_upgrade` + 8 个 `.so`）→ **0 warning / 0 error**、`[100%] Built target evs_media`；另起**全新构建目录** `/tmp/evs_fresh` 从零 `cmake -S . -B /tmp/evs_fresh && cmake --build /tmp/evs_fresh -j8` → `RC=0`（0 warning；`module_record/{mp4_muxer,module_record}.cpp.o` 均出现在编译日志里，证明新源文件已进 CMake 且无缓存掩盖）。符号：`nm -D out/lib/libpipeline_api.so` → `U av*@LIBAV*` **16 条 / `_Z…av` 0 条**、`ldd -r out/bin/evs_media` 未定义符号 **0**。回归：`BUILD=out ./scripts/tests/run_t6_comm.sh` → `fail=0`（无 broker 时 MQTT 段自动 SKIP，与 §5.21 一致）、`BUILD=out ./scripts/tests/run_t7_upgrade.sh` → 全 PASS。`git diff --check` 干净。

### 5.29 L2 · 全仓命名统一：`moudle_*` → `module_*`（2026-11-30）

- 目的：节点目录/源文件统一成 `pipeline/module_<type>/module_<type>.{h,cpp}`；`moudle` 是 `module` 的错拼，历史上有 4 个目录沿用，本次一次改干净，避免新代码继续复制。
- 范围（纯改名，无逻辑改动）：
  - 目录 + 同名源文件（`git mv`）：`moudle_vi` → `module_vi`、`moudle_vpss` → `module_vpss`、`moudle_push` → `module_push`、`moudle_print` → `module_print`；新增录像节点 `module_record/record.{h,cpp}` → `module_record/module_record.{h,cpp}`（`mp4_muxer.{h,cpp}` 是非节点辅助封装，不改名）。
  - 头保护宏 `MOUDLE_VI_H` / `MOUDLE_VPSS_H` / `MOUDLE_PUSH_H` / `MOUDLE_PRINT_H` → `MODULE_*_H`（录像节点原本就是 `MODULE_RECORD_H`）。
  - `#include "module_*.h"`（`node_factory.cpp` + 各节点 `.cpp`）、`src/pipeline/CMakeLists.txt`（`target_sources` 2 处 + `target_include_directories` 5 处）。
  - 注释/配置：`config/node.json`、`src/platform/CMakeLists.txt`、`common/MemManager/MemMeta.h`、`common/frame_mem.cpp`、`common/preprocess/image_preprocessor.cpp`。
  - 文档：`docs/HANDOFF.md`（§1.4 目录树 / §1.9 任务索引 / §2.2 / §2.7 / 附录 B）、`.clinerules/00-handoff.md`、`docs/STATUS.md`、`docs/design/DESIGN_PROCESS_SPLIT.md`、`docs/history/BUG_CASES.md` B15、`README.md`、`src/README.md`。
  - **不变**：节点 type 字符串仍是 `record`（`config/node.json` 的 `"type": "record"`、`NodeFactory` 注册名、`PipelineBuilder::is_sink_type("record")`），配置语义零变化。
- 验证（本机 aarch64 板端）：
  - `make`（全量 `all`）→ **0 warning / 0 error**，`RC=0`，`[100%] Built target evs_media`。
  - 全新构建目录：`cmake -S . -B /tmp/evs_cfg3` → `RC=0`；`cmake --build /tmp/evs_cfg3 -j8` → `RC=0`、**0 warning**，日志里是新路径 `src/pipeline/module_{push,vi,print,vpss}/module_*.cpp.o` + `module_record/{mp4_muxer,module_record}.cpp.o`（证明改名已进 CMake、无旧缓存掩盖）。
  - 符号：`nm -D out/lib/libpipeline_api.so` → `U av*@LIBAV*` **16 条**、`_Z…av` **0 条**；`LD_LIBRARY_PATH=out/lib:install/rk3588/lib ldd -r out/lib/libpipeline_api.so` → 未定义符号 **0**。
  - 残留扫描：`git grep -n 'moudle'` → **0 处**；`grep -rn 'moudle'`（排除 `out/ build/ install/ 3rdparty/ .git`）→ 仅本文与 HANDOFF 里描述「历史错拼」的 3 处叙述（HANDOFF §2.2 第 1 条、附录 B 本节、TESTLOG 本节），代码与配置 0 处。
  - 冒烟：`timeout 15 make run-media`（默认 `config/node.json`，摄像头 `dev:/dev/video0` 1080p@30 + 3 路文件）→ 4 条链路建成、`[rec0] 开始录像: recordings/ch0_20261130_141854.mp4 (1920x1080, h265, 30fps)`、`rec0` 0.02–0.22 ms·帧⁻¹、`[builder] 汇总: 建成 4 条, 失败 0 条`；SIGTERM → 逐链正序停止 → `[MemManager] FreeMem: 释放 50 块 / 150 个槽位` + `[main] FreeMem 完成，进程正常退出`，`RC=124`（`timeout` 预期）。
  - 落盘复核：`3rdparty/rk3588/ffmpeg/bin/ffprobe`（`LD_LIBRARY_PATH=install/rk3588/lib`）→ `codec_name=hevc` / `1920x1080` / `format_name=mov,mp4,…` / `duration=13.695333`，495 KB，说明改名未影响录像链路。
- 未测 / 已知限制：
  1. 仅验证了默认配置的单路录像冒烟；`max_files` / 水位 / 多段滚动分支沿用 §5.28 的结论，本次未重跑。
  2. `T6`（通信）/`T7`（升级）与 pipeline 无耦合，本次未重跑；如需全量回归仍用 `BUILD=out ./scripts/tests/run_t6_comm.sh` / `run_t7_upgrade.sh`。
  3. 本地 `.vscode/c_cpp_properties.json` 里有一条早已失效的 `src/pipeline/moudleRtsp/**`（该目录根本不存在，文件被 `.gitignore` 忽略），本次不动。
- 结论：✅ 改名彻底且可构建可运行；工作树仍未提交（HEAD `45466ae`，分支 `rk3588`）。

### 5.30 L2 · 录像节点新增 `format`：`fmp4` / `es` / `nv12` 三种落盘（2026-11-30）

- 目的：录像原来只会封装 fMP4，需求是要能按场景选落盘形态 —— 长期归档用 fmp4、抓原始码流/省 CPU 用 es、给算法回灌/短时留存用 nv12。三种格式共用同一套分段、保留、水位与原子收口逻辑，配置项只加一个 `format`。
- 改动（`src/pipeline/module_record/{module_record.h,module_record.cpp}`、`config/node.json`）：
  1. `RecordNode::Format{FMP4,ES,NV12}` + `ParseFormat`（大小写不敏感，别名 `mp4`/`raw`/`annexb`/`bitstream`/`yuv`/`rawvideo`；非法值 `format 取值非法: xyz（只认 fmp4 / es / nv12），保留 fmp4` 后沿用原值）+ `FormatName`（日志/配置回显）。
  2. `wants_encoded_packet()`：`nv12` 返回 false → `PushNode` 不再把每帧 Annex-B 挂到 `MemMeta`（零额外拷贝）；`run()` 按格式走 `"nv12"` 槽位（`handle_frame`）或 `"encoded"` 槽位（`handle_packet`）。
  3. es：`open_segment` 按 `pkt.codec` 选 `.h264/.h265`；`write_es` 在段首用 `HasNalType` 检查本帧是否已带参数集，缺则补 `00 00 00 01 + VPS/SPS/PPS`，然后整包 append（零封装）。
  4. nv12：`handle_frame` 直接写帧，`segment_seconds` 到点按帧边界切段；`write_nv12` 在 `stride[0]==width && stride[1]==width` 时直写，否则逐行剥 padding 落紧凑 NV12；`write_sidecar` 写同名 `.json`（`format`/`pixel_format`/`width`/`height`/`frames`/`bytes`/`duration_seconds`/`fps_estimated`/`segment_seconds`/`start_epoch`/`file`/`play`，其中 fps 用单调毫秒算，`play` 是可直接粘贴的 `ffplay -f rawvideo -pixel_format nv12 -video_size WxH [-framerate N]`）。
  5. `close_segment` 改为三格式共有：fmp4 走 `Mp4Muxer::close_and_commit`；es/nv12 走 `fsync → close →（nv12 先写 sidecar）→ rename → FsyncDir`，任一步失败则删 `.tmp` 与 `.json`（视频与元数据要么都留要么都不留）；`abort`（内存/磁盘/写失败）只删 `.tmp`。
  6. 保留与磁盘水位从「只认 `.mp4`」改成 `IsRecordingName`（`.mp4/.h264/.h265/.nv12`）+ `RemoveRecording`（删 `.nv12` 时连带删 `.json`），换格式后旧格式留下的文件也会被 `max_files` / `retention_days` 正常收掉；`make_final_path(ext)` 支持三种后缀，同秒冲突仍追加 `_001`。
  7. `config/node.json` 的 `record` 段新增 `"format": "fmp4"`，并把 `_comment` 改写成三种格式的取舍与限制。
- 验证（aarch64 板端，2026-11-30）：
  - `make`（全量 `all`）→ **RC=0、0 warning**（`module_record.cpp.o` 重新编译，其余 target 未受影响）。
  - 冒烟配置：`config/node.json` 只保留 ch1（文件源 `/mnt/nvme/workspace/EdgeVisionService/build/file/test1.mp4`，1024x576@24），在 `push` 与 `print` 之间插 `record`，`segment_seconds=2`、`min_free_mb=64`、内存水位关；`cd out && timeout -s INT 7~9 ./bin/evs_media /tmp/rec_<fmt>.json`。
  - **fmp4**：2 段 → `[rec1] 录像分段完成: … (92 帧, 376 KB, fmp4)`；`ffprobe` → `codec_name=hevc` / `1024x576` / `duration=3.838667`；`ffmpeg -i … -f null -` → `FMP4_DECODE_OK`。
  - **es**：2 段 `.h265`（82 KB / 386 KB，首段 `nb_read_frames=120`）；段首 `xxd` → `00 00 00 01 40 01 …`（VPS）`00 00 00 01 42 01 …`（SPS）`00 00 00 01 44 01 …`（PPS）再接 IDR；两段各自 `ffmpeg -f hevc -i … -f null -` → `ES_DECODE_OK`（证明段首补参数集生效，第二段不靠第一段也能解）。
  - **nv12**：4 段，日志 `开始录像: … (1024x576, nv12 裸帧, 单帧 864 KB)`、每段 47~49 帧 / 2.02~2.03 s（末段 20 帧 / 0.796 s 为 SIGINT 收口）；文件字节数 = 帧数 × 884736 精确相符；`ffmpeg -f rawvideo -pixel_format nv12 -video_size 1024x576 -framerate 24 -i … -f null -` → `NV12B_OK`；sidecar 内容正确（`frames=49`/`duration_seconds=2.027`/`fps_estimated=24`/`play=ffplay -f rawvideo … -framerate 24 …`）；`max_files=2` 生效且被删段的 `.json` 一并消失（目录里只剩 2 个 `.nv12` + 2 个 `.json`，无孤儿）。
  - 配置兜底：`"format": "mp4"` → 启动日志 `format=fmp4`，落 `.mp4`（2 段，120 帧 / 44 帧）；`"format": "xyz"` → `[RecordNode] format 取值非法: xyz（只认 fmp4 / es / nv12），保留 fmp4`，随后照常落 `.mp4`。
- 未测 / 已知限制：
  1. `stride != width` 的剥 padding 分支只做了代码走查：本机 1024x576 / 1920x1080 的 stride 都等于宽度，没有真实触发数据。
  2. nv12 接在 `vpss` 之后、`push.enable=false` 下三种格式、4 路并发录像、`retention_days` / `min_free_mb` / 内存水位暂停分支仍未构造场景（沿用 §5.28 的结论）。
  3. es 无时间戳/索引，播放器只能顺序解码、不能拖进度（这是格式本身的取舍，不是 bug）；fmp4/es 的实际段长仍受 MPP `gop=120` 限制（24fps → 5 s），`nv12` 才是严格按 `segment_seconds` 切。
  4. `ffplay` 命令依赖播放端有 nv12 rawvideo 支持（ffmpeg 系默认有）；sidecar 里的 `fps_estimated` 是「帧数 ÷ 实测时长」，不是编码器标称值。
- 结论：✅ 三种格式都能构建、能落盘、能被 `ffprobe`/`ffmpeg` 正确解码；切段、保留、原子收口与配置兜底行为一致。改动仍在工作树（HEAD `45466ae`，分支 `rk3588`）。

### 5.31 L2 · `format` 改造后的代码检查与边界补测（2026-11-30）

- 目的：§5.30 只验了「三种格式能录能解」。本次是**检查分析**：把代码按数据来源、所有权、失败分支走一遍，再用实测去证伪/证实，发现的问题当批修掉。
- 代码检查（读代码得到的结论，不是猜）：
  1. **nv12 的帧在异步线程里是安全的**：`MemQueue::push` → `MemPool::pushBlock` 给下游队列 `addUser(name)`，只有 `userCnt()==0` 才 `reset()` 回 `free_list_`（`MemPool.cpp:109-121` / `199-213`）。`RecordNode::run()` 持有块引用，`ViNode` 提前 `release` 也不会让 MPP DRM 缓冲被下一帧覆盖 —— 这条是 nv12 敢零拷贝的前提。
  2. **不存在「运行中改 format」的风险**：`set_data()` 只在 `PipelineBuilder::build()` 里调用（`pipeline_builder.cpp:153`），契约写死在 `pipeline_builder.h:19`「必须在 `start()` 之前」；`close_segment()` 里用 `format_` 判分支因此不会和已打开的段错配。
  3. **`push.enable=false` 仍会编码**：`PushNode::run()` 的 `encoder_ready` 只取决于 `enc.open()`，`enable_` 只影响 `init_zlm_push()` 是否起 RTSP 服务（`module_push.cpp:231-236` / `279-300`）。所以 §5.28「enable=false 也能录」成立，`publish_encoded_packet()` 也照样挂包。
- 发现并修掉的问题（`module_record.{h,cpp}`）：
  1. **磁盘不足时 nv12 每帧刷日志 + 每帧 `statvfs`/`opendir`**（实测 4 s 内 93 行 `磁盘剩余空间低于 min_free_mb=…`）：`handle_frame` 逐帧尝试开段 → `prepare_segment` 每次都 `EnsureDir` + `disk_has_room`（内部还 `ListRecordings`）。修法：新增 `io_retry_after_ms_`，目录/磁盘检查失败后 **5 s 内直接返回 false**（`kIoRetryMs`），日志带「5s 内不再重试」。修后同样场景只有 **1 行**。
  2. **es 会落下「看起来成功、其实不可独立解码」的段**：`open_segment` 从不校验参数集，若首个 IDR 既没带参数集、之前也没收到参数集包，段首就没有 VPS/SPS/PPS。修法：es 分支先查 `sps_/pps_`（h265 还要 `vps_`），不齐就 `return false` 等下一帧，并只告警一次（`warned_no_param_sets_`）。fmp4 不需要（`Mp4Muxer::open` 自己校验 extradata）。
  3. **0 帧段会留空文件**：`stop()` 前刚开盘就收到 SIGINT 时，es/nv12 会留下 0 字节 `.h265/.nv12` + `frames=0` 的 sidecar，fmp4 会留下空 mp4。修法：`close_segment(commit=true)` 时若 `frames_==0` 按 `abort` 处理（删 `.tmp`，不计段数、不写 sidecar）。
  4. **同秒多段的删除顺序不确定**：`ByMtimeAsc` 只比 `mtime`，`std::sort` 不稳定，`max_files` 可能删到「不是最旧」的那一段。修法：mtime 相同用 `path` 兜底（`ch0_YYYYmmdd_HHMMSS_001` 天然按时间有序）。
  5. **sidecar 的 `play` 在本机不可执行**（`3rdparty/rk3588/ffmpeg/bin` 只有 `ffmpeg`/`ffprobe`，无 `ffplay`）：保留 `play`，新增 `"decode"` = `ffmpeg -f rawvideo -pixel_format nv12 -video_size WxH [-framerate N] -i <file> -f null -`。
  6. 日志口径：内存水位告警现在打印实际阈值（`低于阈值 N MB（总内存 M MB，min_free_mem_percent=…%，min_free_mem_mb=…）`），不再只提百分比（只配 `min_free_mem_mb` 时原来读起来像「阈值为 0%」）；暂停文案改成「恢复后继续；fmp4/es 从下一个关键帧起新段」（nv12 无关键帧概念）。
- 补测（aarch64 板端，`cd out && timeout --preserve-status -s INT N env LD_LIBRARY_PATH="lib:../install/rk3588/lib" ./bin/evs_media <cfg>`，文件源 `build/file/test1.mp4` 1024x576@24）：

  | # | 配置 | 结果 |
  | --- | --- | --- |
  | T1 | `vi → record(nv12) → print`（**无 push**） | `RC=0`；`rec0` 3.4 ms·帧⁻¹；5 段，48/48/… 帧、字节数 = 帧数×884736；sidecar 含新 `decode` 字段，原样执行 → `48 帧 / 2.00 s / -f null` 全解 ✅（证明 nv12 不依赖 push） |
  | T2 | `vi → push(enable=false) → record(fmp4)` | `RC=0`；`[PushNode] enable=false，跳过推流初始化` 但 `encoder opened: 1024x576 h265`；3 段 `.mp4`（120 帧/段，受 `gop=120`）✅ |
  | T3 | nv12，`segment_seconds=1`、`max_files=2`，12 s | `RC=0`；12 段，删除顺序严格「最旧先删」（`150113 → 150114 → 150115 …`），`.json` 一并删，无孤儿 ✅ |
  | T4 | nv12，`min_free_mb=99999999`（必然不足） | `RC=0`；**告警 1 行**（修复前 93 行/4 s），无文件产生、无崩溃 ✅ |
  | T5 | nv12，`min_free_mem_percent=99` | `RC=0`；`内存不足，暂停录制…` 只 1 行，目录根本没创建（首帧即暂停）✅ |
  | T6 | `vi → record(es)`（**无 push**） | `RC=0`；`块上没有编码包（enc 槽位为空）…本段不录像` 只告警一次，不崩、不产文件 ✅（es/fmp4 必须接 push 的负向验证） |
  | T7 | `vi → push(enable=false) → record(es)`，9 s | `RC=0`；2 段 `.h265`（120 帧 / 92 帧），两段 `xxd` 均以 `00 00 00 01 40 01`（VPS）开头，各自 `ffmpeg -f hevc -i … -f null -` 独立解码 120 / 92 帧 ✅（新增的参数集门槛没有误伤正常链路） |

  另外：`make` → `RC=0`、0 warning；默认配置冒烟 `timeout -s INT 7 ./bin/evs_media ../config/node.json` → `RC=0`、4 条链路建成、`rec0` 格式 fmp4、正常收尾；`git diff --check` → `RC=0`。
- 未测 / 已知限制（相对 §5.30 更新）：
  1. `stride != width` 的剥 padding 分支仍只走代码（本机 1024x576 / 1920x1080 的 stride 都等于宽度）。
  2. 「0 帧段丢弃」这条改动没有构造出真实时序（需要「开段瞬间收到 SIGINT」），只做了代码走查；T5 走的是「还没开段就暂停」的分支。
  3. 崩溃残留的 `*.tmp` / `*.json.tmp` 目前**不会**被自动清理（`IsRecordingName` 只认最终后缀）。要清得靠运维脚本或后续加「启动时清理本 stream 的陈旧 `.tmp`」。
  4. 4 路并发 nv12、`retention_days` 分支、nv12 接在 `vpss` 之后仍未构造场景。
  5. `ffplay` 不在本机依赖里：`play` 字段需要装了 ffplay 的环境，本机用 `decode`。
- 结论：✅ 检查发现的 6 项问题已修，7 个补测场景全 PASS；工作树仍未提交（HEAD `45466ae`，分支 `rk3588`）。
- 归档：面试问法（原因 + 解决措施）已写进 `docs/interview/INTERVIEW.md` §4.13–§4.19；原理档案 `docs/history/BUG_CASES.md` §2.16（B16：提交判据缺失）/ §2.17（B17：帧驱动重试）/ §2.18（B18：比较器非全序），方法论补 M11–M13。

### 5.32 L2 · `make delete-record`：一键清 `out/recordings`（2026-11-30）
- 代码基线：`rk3588 @ 2ac9cd7` + 工作树（录像节点本身仍未提交）
- 目的：录像跑完留在 `out/recordings` 的分段会一直堆着（默认 `max_files=0` = 不按段数回收，只靠 `retention_days=7`），开发期需要一条命令清干净，不用记路径。
- 落盘目录的真相（改目标前先确认）：`RecordNode` 写到「**进程 cwd** / config 的 `record.dir`」，`make run-media` / `make run-all` 都在 `out/` 里起进程 → `out/recordings`；从仓库根直接跑 `./out/bin/evs_media config/node.json` 则落 `./recordings`。
- 命令：
  ```bash
  make help | grep -A3 录像        # 目标已进 help
  make info | grep REC_DIR         # REC_DIR = out/recordings（不存在）
  make -n delete-record            # 展开的 shell（确认只删 REC_DIR）
  # —— 真实数据：默认配置跑 14 s 后 SIGINT 收口一段 ——
  ./bin/evs_media ../config/node.json    # cwd=out，16 s 后 kill -INT
  make delete-record ; make delete-record ; make delete-record REC_DIR=/
  ```
- 结果摘要：
  ```text
  delete-record: out/recordings 共 1 个文件 / 2.4M，例如：
      out/recordings/ch0_20261130_154523.mp4
  delete-record: 已删除目录（下次开录时 RecordNode 自动重建）   RC=0，目录已消失
  delete-record: 没有 out/recordings，无需删除                  RC=0（幂等）
  delete-record: REC_DIR='/' 非法，拒绝执行                     RC=2（守卫生效）
  ```
  另用伪造数据验过：`ch0_….mp4` + 残留 `ch0_….part.tmp` → 计数 2 个文件 / 12K，前 3 个文件名逐条列出；仓库根有 `recordings/` 时只打印提示、**不**代删。
- 结论：✅ 通过（`Makefile` 仅新增目标/变量/help/info 文案，`src/` 与 CMake 未动；`make` 行为不变）。
- 未做 / 限制：① 只清 `REC_DIR`（`rm -rf` 整个目录），不区分保留哪些段——要按 `retention_days` 精细清得靠节点自己的保留策略；② 没做 `--dry-run`（要预览用 `make info | grep REC_DIR` 或 `ls out/recordings`）；③ 删除前不二次确认（这是本目标的目的；误删风险由「只认 `REC_DIR`」+ 非法值守卫控制）；④ 若同时有 `evs_media` 在录，删目录会让当前段写失败（`prepare_segment` 会 `EnsureDir` 重建，但正在写的 fd 指向已 unlink 的 inode）——**先停进程再清**。

### 5.33 L2 · 设备侧 MQTT 服务端（broker）纳入项目 + `evs_comm` 启动期退避重试（2026-11-30）
- 代码基线：`rk3588 @ 4842da3`（`feat(record)`）+ 本轮工作树。
- 起因（用户的真实故障）：MQTTX 从另一台主机连板子 `1883` 连不上；查下去发现两件事 —— ① **没有 broker 在跑**（`evs_comm` 是 MQTT **客户端**，`config/comm.json` 的 `role: server` 只是业务角色：订阅 `evs/v1/#`）；② 反向实测「先起 `evs_comm`、后起 broker」时，通道永久停在 `error`，进程却一直打印「运行中」——**静默永久故障**（原理档案见 BUG_CASES §2.19）。
- 结论（工业界口径）：MQTT 的服务端就是 broker；设备侧用仓库自带的 `install/rk3588/sbin/mosquitto`（2.0.22，实测常驻 RSS **636 KB / VSZ 8.6 MB**，支持 3.1/3.1.1/5.0 + TLS + bridge + `$SYS`），由**独立 unit** 托管，`evs_comm` 永远只当客户端；EMQX 那类重型 broker 放平台侧（BSL 许可 + Erlang 运行时 150–300 MB，且不在 `install/` 内，违反红线 2）。
- 改动清单：
  | 文件 | 内容 |
  | --- | --- |
  | `config/mosquitto.conf`（新） | `listener 1883 0.0.0.0` / `allow_anonymous true`（首期）/ `persistence false` / `log_dest stderr` / `sys_interval 10` / `max_packet_size 1 MiB` / 注释掉的 bridge 模板 |
  | `scripts/deploy/evs-broker.service`（新） | `ExecStart=install/<平台>/sbin/mosquitto -c config/mosquitto.conf`、`Restart=always`、**`Before=evs-media/comm/upgrade.service`**、`WantedBy=evs.target` |
  | `scripts/deploy/evs.target` | `Wants=/After=` 增加 `evs-broker.service`（`Before=` 只有在同一事务里才生效） |
  | `scripts/deploy/evs-comm.service` | `After=/Wants=evs-broker.service`（软依赖：broker 停掉不连坐）；删掉「broker 未起只告警并继续，所以不需要依赖」的错误注释 |
  | `scripts/deploy/install.sh` | 第 6 个 unit 的渲染/安装/`verify`/`--only broker`；`check_artifacts` 校验 broker 二进制与配置；`status` 增加端口 1883 实听检查；`uninstall`/`restart` 顺序 broker 最先起、最后停 |
  | `Makefile` | `run-broker`（前台，`BROKER_BIN`/`BROKER_CONF` 可覆盖）+ `info` 的 `BROKER` 行 + help/头部注释 |
  | `scripts/run/run-all.sh` | broker 成为**第一步**（端口就绪轮询 ≤5 s，已有 broker 则复用不接管，`EVS_BROKER=0` 可跳过）；收尾逆序 broker 最后停；broker 中途挂了只告警不收尾；`stdbuf -oL -eL` 让 `broker.log` 实时 |
  | `src/main/comm/main_comm.cpp` | 主循环对 `state()==kError && !running()` 的通道做**指数退避重试**（`reconnect_delay_ms` 起步 1→2→4→…→30 s 封顶，成功即删记录），库契约不变 |
  | `src/comm/mqtt_comm.cpp` | **运行期**掉线重连由「固定 `reconnect_delay_ms`」改成**指数退避**（×2 增长，封顶 `min(max(base×8, 5 s), 30 s)`，成功后重订阅并 `ClearLastError()`）；失败时把「X ms 后重试 / 退避上限」写进 `last_error()`。原因：`mosquitto_reconnect_delay_set()` 只对 libmosquitto 自己的 `loop_forever/loop_start` 生效，这里是手写 `mosquitto_reconnect()` |
  | `src/comm/comm_types.h` | `reconnect_delay_ms` 注释改为「**起始**间隔（指数退避）」 |
- 实测（全部本机 aarch64）：
  1. **探针确认可行性**：`mosquitto_connect()` 在「上次连接失败」后可以再次调用（实测 `phase A rc=14 Connection refused` → 起 broker 后同一句柄 `rc=0`），所以调用方重试沿用 `Start()` 即可，**不用改库**。
  2. **场景 A（broker 后到）**：t=0 起 `evs_comm`（无 broker）→ 日志
     `1 个通道尚未连上（多半是 broker 没起）→ … 最长 30 s` / `仍连不上（第 1 次，2000 ms 后重试）` / `（第 2 次，4000 ms）` / `（第 3 次，8000 ms）`；t=9 起 broker → t≈15 `状态 通道=cmd → running` + `通道 cmd 重连成功（第 4 次尝试）`；SIGINT → `通道已清理，进程正常退出`、`rc=0`、无残留。
  3. **场景 B（broker 先起）**：`状态 → running` → `1 个通道已启动` → 另一连接发 `evs/v1/comm/hello` + 16 B 负载 → `收包 通道=cmd topic=evs/v1/comm/hello peer=127.0.0.1:1883 size=16 body="hello-from-board"`；SIGINT `rc=0`。
  4. **T6 回归（有 broker，MQTT 真跑）**：`./scripts/tests/run_t6_comm.sh` → CommManager 12 + UDP 17 + MQTT 14 = **43 项全 PASS（fail=0）**，`T6_RC=0`。
  5. **`make run-all`**：`broker pid=… 端口=1883 已就绪` → `media` → `comm`（日志已出现 `running`）→ `upgrade`；SIGTERM 后 `media rc=0 / comm rc=0 / upgrade rc=0 / broker rc=0`、`exit=0`、`1883 已释放`、无残留进程。
  6. **`make run-broker`**：打印启动命令行、`0.0.0.0:1883` 实听、`RC=0`。
  7. **部署**：`scripts/deploy/install.sh install --dry-run` → 渲染 **6 个 unit**（broker/media/comm/upgrade/rollback/target）、`systemd-analyze verify` 无硬错误（过滤 1 行与本项目无关噪音）、`RC=0`；`bash -n` 两个脚本均 OK。**未实装**（需 sudo + 会真正启停服务）。
  8. **运行期掉线（指数退避）**：t=1 起 `evs_comm` 并连上 → t=4 `pkill mosquitto`（模拟 broker 崩）→ t=9 重新起 broker → `ReceiveLoop` 按 1 s → 2 s → 4 s 退避重试 → t=15 从外部发 20 B 负载 → `收包 … size=20 body="after-broker-restart"`，`COMM_RC=0`、无残留；broker 日志 `New client connected` 共 4 次（首发 + 重连 + 探针）。
- 过程中修掉的三个实测/设计问题：
  1. `message_size_limit` 在 2.0.22 上会打 `Note: It is recommended to replace …with max_packet_size` → 改用 `max_packet_size 1048576`。
  2. **`broker.log` 长时间是空的**：mosquitto 的 stderr 在**非终端**上是全缓冲，直接 `> file` 实测「运行中 0 字节 → 退出才冲出 114 字节」；`run-all.sh` 改 `stdbuf -oL -eL` 后运行中即有 829 字节可 tail。
  3. **运行期重连原本是固定间隔**（`mqtt_comm.cpp` 里 `SleepInterruptible(self, cfg().reconnect_delay_ms)`，默认每 1 s 一次，且完全静默）：broker 长时间不可用时会持续无谓 connect（设备一多就是重连风暴）；改为**指数退避** ×2 封顶 5~30 s，并把原因写进 `last_error()`。
- 结论：✅ 通过（`broker 先起 + comm 后起`、`comm 先起 + broker 后起`、`broker 中途重启` 三条时序都有兜底；systemd 侧靠 `Wants=`+`Before=` 表达顺序，代码侧靠退避重试）。
- 未做 / 限制：① systemd 未实装（`--dry-run` 只验证渲染与语法）；② broker 首期**允许匿名**且监听 `0.0.0.0`，对外部署前必须换 `password_file`/`acl_file`/TLS（`persistence false` 也已按 eMMC 取舍）；③ 上行 bridge 只写了注释模板，没有平台地址/证书，未验证；④ `evs_comm` 仍**只收不发**（`Send` 未接命令路由，见 `src/comm/README.md` §9）；⑤ 测试宿主里「后台任务的 SIGINT 被 bash 设为 ignore」导致 `trap INT` 不触发（改 SIGTERM 验证，属**测试伪影**，交互式 `make run-all` 的 Ctrl+C 早在 §5.27 验过）。

### 5.34 L2 · 拆出 `frame_pool_api`：把 MPP 从 `common_api` 剥离 + T8 依赖守卫（2026-11-30）
- 代码基线：`rk3588 @ 55b7627`（broker 集成）+ 本轮工作树。
- 起因：broker 联调时看 `evs_comm` 的日志，第一行是
  `mpp[NNN]: mpp_platform: client 12 driver is not ready!` —— 一个**纯 MQTT 客户端**在碰 MPP。
  用「空程序只链 MPP」复现同一行，确认它来自 `librockchip_mpp.so` 的 `INIT_ARRAY`（在 `main()` 之前跑、走 stderr），
  真源是 `libcommon_api.so` 的 `DT_NEEDED librockchip_mpp.so.1`：`frame_mem.cpp` 编在 common_api 里，
  且 `target_link_libraries(common_api PUBLIC ${MPP_LIBRARIES})`。`evs_upgrade` 同样中招。
  （把 `PUBLIC` 改 `PRIVATE` **无效**：`NEEDED` 是链接期事实，与传递性无关。`client 12` 是 MPP 内部平台表下标，不是错误码。）
- 方案（按「谁真的分配帧」划库，而不是按目录划）：
  | 文件 | 内容 |
  | --- | --- |
  | `src/common/CMakeLists.txt` | 新增 `frame_pool_api`（`MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`），MPP 改 **PRIVATE** + `EVS_FRAME_MEM_MPP` 只给它；`common_api` 移除这三个源文件（只剩 crash / configmgr / preprocess） |
  | `src/pipeline/CMakeLists.txt` | `pipeline_api` PUBLIC 链 `frame_pool_api`（节点热路径 `MemQueue::getBlock/pushFrame`、`FrameBuffer::Allocate`） |
  | `src/main/media/CMakeLists.txt` | `evs_media` 显式链 `frame_pool_api`（`media_service` 直接调 `MemManager::MemInit/FreeMem`） |
  | `src/platform/decoder/CMakeLists.txt` | `decoder` 链 `frame_pool_api`（`ffmpeg_decoder.cpp:62` / `rk_mpp_decoder.cpp:104` 栈上 `FrameBuffer`，析构要 `FrameMemFree`） |
  | `scripts/tests/run_t8_deps.sh`（新） | 12 条静态断言：`libcommon_api.so` 无 `librockchip_mpp` 的 `NEEDED`、无未定义 `mpp_*`、不定义 `FrameMemAlloc`；`libframe_pool_api.so` 导出 5 个 `FrameMem*` 且（rk3588）带 MPP；`libcomm_api.so` 不链 `frame_pool_api`；`libpipeline_api.so` 必须链；`evs_comm`/`evs_upgrade` 的 `ldd` 递归不含 MPP/FFmpeg/ZLM/frame_pool；`evs_media` 必须含 frame_pool + mpp；顺带检 `ldd` 的 `not found` |
  | `scripts/tests/README.md` | 清单加 T8（`make test` 按 `run_t*.sh` glob 自动纳入，无需改 Makefile） |
- 关键验证（不是"看 CMakeLists 觉得对"）：
  1. **根因证据**：`nm -D --undefined-only libcommon_api.so` 拆前有 `mpp_*`、拆后为空；`readelf -d libcommon_api.so | grep NEEDED` 拆后只剩 `libstdc++/libgcc_s/libc/ld-linux`。
  2. **`PUBLIC`→`PRIVATE` 无效的实测**：改后 `readelf -d libcommon_api.so` 仍有 `librockchip_mpp.so.1` —— 所以只能搬文件，不能改可见性。
  3. **拆后归属**：`readelf -d libframe_pool_api.so | grep NEEDED` → `librockchip_mpp.so.1`；`nm -D --defined-only` → `FrameMemAlloc/Free/IsMpp/Usage/Deinit` 5 个 `T`。
  4. **进程面**：`ldd out/bin/evs_comm | grep -iE 'mpp|frame_pool|avcodec|avformat|mk_api'` → 空；`evs_upgrade` 同；`evs_media` 有 `libframe_pool_api.so` + `librockchip_mpp.so.1`。
  5. **行为面**：`evs_comm`（`timeout 6`）日志首行直接是 `[crash] 崩溃处理已安装…`，**不再有 mpp 行**，正常 `running` → SIGINT → `通道已清理`；`evs_upgrade --status` 无 mpp 行、`exit=0`。
  6. **T8**：`bash scripts/tests/run_t8_deps.sh` → `PASS=12 FAIL=0 SKIP=0`、`T8_RC=0`、末行 `T8 DEPS: ALL PASS`。
  7. **T8 灵敏度（负向实验）**：把 `libframe_pool_api.so` 复制成 `libcommon_api.so` 后重跑 → 断言 1/2/3/9/10/11 共 **6 条 FAIL**、`PASS=6 FAIL=6`；还原（`md5sum` 与备份一致）后复跑 12/12 PASS。**证实守卫能抓回退**，不是摆设。
  8. **回归**：`bash scripts/tests/run_t6_comm.sh`（有 broker，MQTT 真跑）→ 43 项全 PASS、`T6_RC=0`。
  9. **media 冒烟**（链接面改动的功能验证）：`make run-media` → `[FrameMem] backend: MPP DRM buffer group (mpp_buffer_get + mmap)`、4 链路持续出帧（跑到 frame#2880）、SIGINT → 各节点 `Stopped` → `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` → `[main] FreeMem 完成，进程正常退出`、无残留。**说明帧内存池搬到新库后 MPP 分配/回收路径一切照旧。**
  10. `cmake -S . -B out` → `frame mem: MPP DRM buffer (...) → frame_pool_api(PRIVATE)`；`cmake --build out -j8` → `MAKE_RC=0`。
- 结论：✅ 通过。`common_api` 恢复成「与硬件无关的公共设施」，MPP 只剩 `libframe_pool_api.so` 一处；依赖意图由 T8 固化成可执行断言。
- 未做 / 限制：① `evs_media` 启动仍会打印那行 mpp（它**真的**用 MPP，属正常信息，可按需过滤日志，不为它重构）；② 未加 `EVS_WITH_MPP=OFF` 的桩后端（x86 构建已天然走堆分配，板端不需要）；③ 未引入 `dlopen` 延迟加载（会把链接期错误推到运行期，板端不值得）；④ T8 是静态断言，不覆盖运行期 `dlopen` 场景（当前没有）。

### 5.35 L2 · 叠加节点 `module_osd`：RGA 能力探针 + 声明式骨架（S0/S1，2026-12-02）

**一句话**：先花一轮把 RGA 在本板**到底能干什么**测清楚（结论：只有 1:1 `imcrop` 可用），
再照着结论写节点骨架 —— 五类元素的 JSON 解析 / 校验 / 生命周期 / 工厂注册全部落地，
**绘制本身还没接（S2–S5）**，`config/node.json` 里 `enable=false`，链路跑起来是零开销透传。

#### S0 · 板端能力探针（一次性程序，`/tmp` 下，不入库）

环境：`RGA_API_VERSION 1.9.1_[4]`、`imcheckHeader()=1`、HW `RGA_2_Enhance RGA_3`；
buffer = 内存池 MPP DRM 池块（`wrapbuffer_fd` + `mpp_buffer_get` 的 dma-buf fd），NV12。

| 调用 | 结果 | 30 次平均（两次独立实测） |
| --- | --- | --- |
| `imcrop` 1:1 320×180 | 成功，像素逐行一致 | 0.073 / 0.103 ms |
| `imcrop` 1:1 640×360 | 成功，像素一致 | 0.124 / 0.210 ms |
| `imcrop` 1:1 1280×720 | 成功，像素一致 | 0.368 / 0.567 ms |
| `imcrop` 1:1 1920×1080 | 成功，像素一致 | 0.775 / 1.269 ms |
| `imfill` / `imfillArray` / `imrectangle(thk=-1)` / `imrectangle(thk=2)` / `imrectangleArray` | **EIO ×6** | — |
| `imblend` RGBA→RGBA | 成功（对 NV12 帧无意义） | — |
| `imblend` RGBA→NV12 / `imcvtcolor` NV12↔RGBA | **EIO** | — |
| `wrapbuffer_virtualaddr` + `imfill` | **libRGA 内 SIGSEGV** | — |

- 根因证据（`dmesg`）：`rga: Failed to map attachment, ret[-5]` + `rga_mm_map_dma_buffer core[4]`
  → **dma-buf attachment 映射失败**，不是参数错（参数错是 `-EINVAL`）。完整剖析见 BUG_CASES §2.21。
- 结论落成约束：**PiP 走 RGA（两段式），文字 / 框 / 十字 / 半透明混合走 CPU**；
  `engine.blend` 的 `auto/cpu/rga` 当前语义等价。`DESIGN_OSD.md` §2 收录整张矩阵。

#### S1 · 骨架（`src/pipeline/module_osd/`）

| 文件 | 内容 |
| --- | --- |
| `module_osd.h`（新） | `OsdElement` / `OsdConfig` / `OsdNode` / `static ParseConfig()`；顶部成本表注释 = S0 结论（带实测数字与 dmesg 依据） |
| `module_osd.cpp`（新） | 严格解析 + 校验（错误串带 `elements[2].rect:` 定位前缀）、颜色 sRGB→BT.601 YUV 配置期换算、五类元素、生命周期、`run()` 主循环、profiler 钩子、`draw_frame()`（**诚实桩**：只校验帧可写 + 打一行提示，不写像素） |
| `README.md`（新） | 字段全集 + 默认值 + 失败语义 + S0 结论表 |
| `src/pipeline/CMakeLists.txt` | 加源文件 + `test_osd`；`librga` 由 `pipeline_api` **PRIVATE** 链（`FindRGA.cmake` 改用 `install/<平台>` 且加 0 字节头文件守卫） |
| `node_factory.cpp` | 注册 `"osd"` |
| `config/node.json` | ch0 链路插 `osd`（下标 2：`vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`），`enable=false` |
| `scripts/tests/t9_osd.cpp` + `run_t9_osd.sh`（新） | T9 验收（A 段级校验 / B 字体与 engine / C 通用字段 / D 颜色 / E~H 五类元素 / I 节点行为与工厂） |
| `scripts/tests/t5_builder.cpp` | E10 期望从「ch0 = 4 节点」改为 6 节点；新增 **E11** 断言 `osd` 位于 `vpss` 之后、`push` 之前（下标 2） |
| `scripts/tests/t3_node_json.cpp` | 6 节点 / 15 个队列名 |

#### 实测（全部本机 aarch64 板端）

1. **构建**：`cmake -S . -B out && cmake --build out -j8` → `BUILD_RC=0`。
2. **T9**：`bash scripts/tests/run_t9_osd.sh` → **104 项 PASS / 0 FAIL**、末行 `T9 OSD: ALL PASS`、`T9_RC=0`。
   覆盖：空串 / 坏 JSON / 缺 `osd` 段 / 类型错被拒；默认 `enable=false`、`src_slot=nv12`、元素空；
   `color` 三种写法（`#RRGGBB`、`[r,g,b]`、`[r,g,b,a]`）与越界 / 非十六进制被拒；`thickness=0` 合法但空心框 / 十字要求 ≥1、
   `filled=true` 时才允许 0；元素数 > 64 被拒；PiP `src_rect.w/h != dst_rect.w/h` 被拒；
   非法配置 → 节点关闭且帧透传；`create(3,"osd")` → 节点名 `osd3`。
3. **T8 依赖守卫**：`PASS=13 FAIL=0 SKIP=0`、`T8 DEPS: ALL PASS` —— 新增第 13 条：
   `libcommon_api.so` / `evs_comm` / `evs_upgrade` 的 `ldd` 递归**不含 `librga`**，
   `evs_media` 必须含（`librga` 只随 `pipeline_api` 走）。
4. **T3 node.json**：`passes=105 fails=0 skips=0`（6 节点 / 15 队列名 / `osd` 位置正确）。
5. **T5 builder**：`passes=65 fails=0 skips=2`、`T5_RC=0`（新增 E11）。★ **注意**：
   `run_t5_builder.sh` 本身仍按历史约定走 `build/`，而 `test_builder` 目标所在的
   `src/main/test/` 在 `src/main/CMakeLists.txt:103` 被**有意注释关闭** → 脚本直接 `--target test_builder` 报
   `No rule to make target`（`T5_RC=2`）。这是**既有问题（`scripts/tests/README.md` §3 已登记），非本次改动引入**；
   本次用同一份 `t5_builder.cpp` 手工 `g++` 编译到 `/tmp` 并显式 `-rpath out/lib` 后跑出上述结果。
6. **media 冒烟**（30 s，`timeout 30 make run-media`）：链路打印
   `ch0[0] vi0 -> vpss0 -> osd0 -> rtsp0 -> rec0 -> print0`，`[osd0] Osd Node 透传（enable=false）` →
   `[osd0] Osd Node Started.`，4 路持续出帧；`SIGTERM` 后各节点 `Stopped` →
   `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` → `[main] FreeMem 完成，进程正常退出`，**无残留**。
   `MEDIA_RC=124`（`timeout` 到期，属预期）。
7. **profiler / 队列**：`osd0` 队列类型 `USER`（与 vpss / push / print / record 一致），队列名计入 T3 的 15 个。

#### 结论 / 未做

- ✅ 通过（S0 + S1 的验收项全部达成）。
- ❌ **不承诺"能画"**：`draw_frame()` 是诚实桩，一个像素都不写；节点默认 `enable=false`。
  故意不写"画了一半"的中间实现 —— 宁可在 README / DESIGN 里写明"未接"，也不让配置看起来生效却没有输出。
- 下一步（`DESIGN_OSD.md` §6）：S2 `FrameDrawer` 像素基元 → S3 `OsdRenderer` 文字排版 →
  S4 元素绘制（抓 `.nv12` 转 PNG 肉眼验收）→ S5 PiP 两段式 RGA（与 CPU 路径像素级比对）。
- 遗留不一致（未深挖）：2026-11-11 探针（§5.17）曾观察到 colorfill 到达驱动，本次 DRM 池块路径下 `imfill` 全 EIO；
  两次实验有两处变量不同（buffer/句柄类型、库来源），**未做二分**，所以不宣称"RGA 一定不能填充"。

### 5.36 L2 · `pre::FrameDrawer` 像素基元（OSD S2，2026-12-02）

**一句话**：把 S2 的三个绘制原语从 `ERR_NOT_IMPL` 桩换成真实现（`draw_box` / `blit` /
`fill_span`），T9 新增 J 段 **47 项像素级断言**（校验具体数值，不是只比返回码），
过程中抓到一个真缺陷：**4:2:0 共享色度被逐像素混合导致 alpha 复合**（详见 BUG_CASES §2.22）。

#### 改了什么

| 位置 | 内容 |
| --- | --- |
| `src/common/preprocess/preprocess_define.h` | `BoxStyle` 新增 `uint8_t alpha = 255`（255 = 覆盖，<255 = 与底色线性混合） |
| `src/common/preprocess/frame_drawer.h` | 私有新增 `put_pixel`（逐像素：Y / BGR888 三通道）、`put_chroma`（逐色度单元：UV） |
| `src/common/preprocess/frame_drawer.cpp` | 匿名命名空间新增 `BlendU8`（整数 `(fg*a+bg*(255-a)+127)/255`）、`Clampi`、`YuvToBgr`（BT.601 有限范围逆变换，仅 BGR888 用）；实现 `draw_box` / `blit` / `fill_span`；`put_pixel` / `put_chroma` |
| `scripts/tests/t9_osd.cpp` | 新增 `TestFrame` 助手（vector 支撑 + `FrameBuffer::BindMemory`，`Y/U/V/Bgr` 取值器）与 **J 段** J1–J14、J7b |

实现口径（改代码时别破坏）：

1. **一律裁剪不报错**：与帧无交集直接返回 `OK`（贴边字幕是常态）；空帧 / 缺源指针才 `ERR_INVALID_ARG`。
2. **写 YUV 必须同时写色度**，否则框只有亮度变化、看着发灰 —— J1 / J12 显式断言。
3. **线宽归一**：`thickness<=0` → 1；`2*thickness >= w或h` 或 `filled=true` → 退化为实心。
4. **blit 只用整数最近邻**（反向映射 `sx=(x-dx)*src_w/dw`），保证每个目标像素都落在源图内，不插值。
5. **BGR888 不走 `locate_pixel`**：单独 3 字节/像素 + YUV→BGR 分支（J11 断言 B=0/G=1/R=255）。
6. **半透明走「色度单元优先遍历」**：外层 `cy/cx`（对齐偶数），内层单元内 2x2 像素；
   亮度逐点混合、色度每单元只混一次（原因见下）。

#### 实测（本机 aarch64 板端）

1. **构建**：`cmake --build out -j8 --target test_osd` → `BUILD_RC=0`，0 warning；全量 `cmake --build out -j8` → `FULL_BUILD_RC=0`。
2. **T9**：`bash scripts/tests/run_t9_osd.sh` → **151 项 PASS / 0 FAIL**、`T9 OSD: ALL PASS`、`T9_RC=0`
   （S1 的 104 项 + 新增 J 段 47 项）。
3. **T8 依赖守卫**：`PASS=13 FAIL=0 SKIP=0`、`T8 DEPS: ALL PASS`（未动依赖图，回归确认）。
4. **T3 node.json**：`passes=105 fails=0 skips=0`、`T3_RC=0`。
5. **T5 builder**：`T5_RC=2`（`No rule to make target 'test_builder'`）—— 既有问题，与本次改动无关：
   目标所在的 `src/main/test/` 在 `src/main/CMakeLists.txt:103` 被有意注释关闭。**本轮未复跑 T5 断言**
   （S1 轮是手工 `g++` 编到 `/tmp` 跑的，本次节点侧代码未改，判定无回归风险）。
6. **media 冒烟**（`timeout 25`）：`[FrameMem] backend: MPP DRM buffer group` →
   `ch0[0] vi0 -> vpss0 -> osd0 -> rtsp0 -> rec0 -> print0` →
   `[osd0] Osd Node 透传（enable=false）` → `[osd0] Osd Node Started.`，4 路持续出帧
   （`print0` 实测 29.74 fps / `print1~3` 23.8~24.0 fps），`MEDIA_RC=124`（`timeout` 到期，预期）。

#### J 段断言覆盖（`scripts/tests/t9_osd.cpp`）

| 组 | 断言点（关键数值） |
| --- | --- |
| J1 实心框 | 对角像素 Y 已写；**对应色度单元同步写入**（不是灰框）；框外未动 |
| J2 空心框 | 上/下边两角 + 左右竖边着色；**内部像素不被填充** |
| J3 粗边框 | `thickness*2 >= h` → 内部被填满（退化为实心） |
| J4/J5 裁剪 | 负坐标只画帧内部分、不越界串行；完全在帧外 → 内容不变且返回 `OK` |
| J6 `alpha=0` | 像素与色度都不变，返回 `OK` |
| J7 `alpha=128` | Y = 126 `(235*128+16*127+127)/255`；U = 109、V = 184；**4 个色度单元 U 全为 109**（无 alpha 复合） |
| J7b 半透明空心框 | 内部单元保持 128；边框所在单元 109 |
| J8 MASK8 2× | 源 `(1,0)=255` → 目标 `(2,0)` 画上；源 `(0,0)=0` → 目标 `(0,0)` 不变（最近邻映射正确） |
| J9 blit 裁剪 | 负坐标目标只画可见部分，区域外像素不变 |
| J10 RGBA 源 | 源 `alpha=0` 跳过；源 `alpha=255` 目标 == `rgb_to_yuv(255,0,0)`（RGB→YUV 生效） |
| J11 BGR888 | 通道顺序 B=0/G=1/R=255；框外保持 0 |
| J12 YUV420P | Y/U/V 三个独立平面都被写入 |
| J13 非法参数 | 空帧 `draw_box` → `ERR_INVALID_ARG`；`blit` 缺 `src` → `ERR_INVALID_ARG` |
| J14 性能冒烟 | 320×180 整帧填充 `0.13 ms/帧`（阈值 20 ms） |

#### 结论 / 未做

- ✅ S2 完成：`draw_box` / `blit` / `fill_span` 三个原语有真实现且被数值断言锁住。
- ⚠️ **`draw_frame()` 仍是诚实桩**：S2 只交付"原语"，节点还没调用它们；`enable=false` 不变。
- ⚠️ **半透明色度是逐单元近似**：同一单元内不同 alpha/颜色的像素（如抗锯齿字形边）共用一次 UV 混合，
  取「本单元第一个被画到的像素」的颜色与 alpha（blit）或统一颜色（box）。要精确到逐像素需先转 RGBA 合成，
  而 S0 已实测本板 RGA 的 NV12↔RGBA 转换 EIO（§5.35）。
- 下一步：S3 `OsdRenderer` 文字排版 → S4 接 `draw_frame()` 并抓 `.nv12` 转 PNG 肉眼验收 → S5 PiP 两段式。



### 5.37 L2 · OSD S3+S4：FreeType 文字 + 五类元素接线 + 帧级目视验收（2026-12-02）

**一句话**：`OsdNode::draw_frame()` 从诚实桩改成真绘制（text / box / crosshair / track / pip 全部
走 S2 的 `pre::FrameDrawer`），`config/node.json` 的 osd 从 `enable=false` 打开；验收不再只看返回码，
而是**录一段 `.nv12` 逐像素采样**（五类元素的颜色是否真上屏 + PiP 是否逐像素拷贝），并用
`enable=false` 做**负向对照**，证明判据不是"视频本来就长这样"。

#### 改了什么

| 位置 | 内容 |
| --- | --- |
| `src/pipeline/module_osd/module_osd.h` | 新增公开入口 `draw_once(FrameBuffer&)`（run() 与 T9 K 段共用）；私有 `draw_element` / `draw_text_element` / `draw_pip`；成员 `pre::FrameDrawer drawer_`、`std::vector<uint8_t> pip_scratch_`、5 个"每种失败只打一次"的标志 |
| `src/pipeline/module_osd/module_osd.cpp` | `draw_once()` = `enable_ && !elements_.empty()` 判断 + `draw_frame()`（把"该不该画"从 run() 里提出来，便于断言）；`draw_frame()` 逐元素累加，`drawn==0` 时告警一次；`draw_element()` 只做"配置 → `pre::` 结构体"的翻译（**不写第二套 YUV 循环**，否则裁剪/色度口径必然与 `FrameDrawer` 漂移）；`draw_text_element()` 走 `pre::OsdRenderer`；`draw_pip()` 帧内 1:1 拷贝（源/目标坐标偶数对齐、整块先落 `pip_scratch_` 再回写、源越界整块跳过） |
| `src/common/preprocess/preprocess_define.h` | `TextStyle` 新增 `uint8_t bg_alpha = 255`（底条不透明度，128 ≈ 半透明黑） |
| `src/common/preprocess/osd_renderer.cpp` | 逐字形底块改用 `style.bg_alpha`；`draw_banner()` 底条宽度按 `text_width() * scale + pad*2`（漏乘 scale → 底条比字窄，见 BUG_CASES §2.23） |
| `config/node.json` | osd `enable: true`；ch0 = `vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`，元素 = 1 text（CAM0）+ 1 crosshair |
| `scripts/tests/t9_osd.cpp` | 新增 **K 段 21 项**断言（`draw_once` 接线，见下表）；文件头覆盖清单补第 8 条 |

实现口径（改代码别破坏）：

1. **元素分发只做翻译**：`draw_element()` 里不许出现 YUV 循环，全部落到 `pre::FrameDrawer`。
2. **PiP 三件事**：偶数对齐（4:2:0 的 UV 由 2×2 共享，奇坐标会串色 —— BUG_CASES §2.22）、
   源区域**必须整块在帧内**否则整块跳过（宁可少画，不许读越界）、目标区域可裁剪。
   整块先进 `pip_scratch_` 再回写，因为同帧内 src/dst 可能重叠。
3. **缺字体是正常分支**：没编 FreeType / 字体路径不对 → 文字类元素跳过 + 告警一次，
   **同帧的框、十字、PiP 照画**（K7/K8 锁住）。
4. **逐帧路径不打日志**：每种失败只允许打一次（`warned_*` 标志），否则 30 fps 会把日志刷爆。
5. **`draw_once()` 是唯一入口**：run() 不再自己判 `enable_`，判断与绘制同处一地。

#### K 段断言（`scripts/tests/t9_osd.cpp`）

| 组 | 断言点 |
| --- | --- |
| K1 | 空心红框：`draw_once` 返回 true；框角 `(2,2)` 的 Y/U/V == `rgb_to_yuv(255,0,0)`；框内 `(4,4)` 仍为原值 |
| K2 | `enable=false`：返回 false 且 **`memcmp` 全帧 0 差异**（透传是"一个字节都不动"） |
| K3 | 十字 `(8,8) size=3`：中心与两臂端点 `(11,8)`/`(8,11)` 都是绿色；臂外 `(4,4)` 不变 |
| K4 | PiP `src[0,0,8,8] → dst[16,8,8,8]`：目标 64 像素与源区域**逐像素一致**；目标外不变 |
| K5 | PiP 源越界（`src[24,8,16,16]` 于 32×16 帧）：返回 false、帧 `memcmp` 0 差异、不崩 |
| K6 | BGR888 帧：返回 false（叠加只支持 NV12），帧不被改 |
| K7 | 缺字体：text 元素跳过但同帧 box 仍被画（返回 true） |
| K8 | track 无字体：边框照画、label 跳过（边框颜色 == 指定色） |





#### 实测（本机 aarch64 板端）

1. **构建（FreeType）**：`cmake -S . -B out -DBUILD_FREETYPE_OSD=ON && cmake --build out -j8` →
   `RC=0`、0 warning；FreeType 取自 `install/rk3588`（CMake 自带 `FindFreetype` 找不到：
   板端只有 `libfreetype.so.6`，没有头文件）。
2. **构建（默认，不带 FreeType）**：`cmake -S . -B /tmp/cline/build_noft && cmake --build /tmp/cline/build_noft -j8`
   → `NOFT_RC=0`、0 warning；该构建目录下的 `test_osd` 直接跑也 **172 项 PASS**
   （K7/K8 正是"缺字体只跳文字"的分支，两种构建下都成立）。文字降级为"跳过"，框/十字照画。
3. **T9**：`bash scripts/tests/run_t9_osd.sh` → **172 项 PASS**（S1 104 + S2 47 + S4 的 K 段 21）、
   `T9 OSD: ALL PASS`、`T9_RC=0`。
4. **T8 依赖守卫**：`PASS=13 FAIL=0 SKIP=0`、`T8 DEPS: ALL PASS`。
5. **T3 node.json 自检**：`passes=105 fails=0 skips=0`、`T3_RC=0`（`enable: true` 后仍通过）。
6. **帧级目视验收**：临时配置（单链路 `file:test1.mp4` 1024×576 → osd（五类元素）→ `record{nv12}`），
   `timeout -s INT 10` → 237 帧 `ch1_*.nv12`；取第 60 帧逐像素采样（BT.601 有限范围 YUV→RGB，
   按颜色分类统计命中数与 bounding box）：

   | 元素 | 期望位置 | 命中像素 | 实测 bbox |
   | --- | --- | --- | --- |
   | box `#FF0000` rect[200,150,320,180] | 200..520 / 150..330 | 976 | (200,150)-(518,328) |
   | crosshair `#00FF00` (512,288) size 40 | 471..551 / 247..327 | 156 | (472,248)-(550,326) |
   | track `#FFFF00` rect[600,300,200,120] | 600..800 / 300..420 | 471 | (600,300)-(798,418) |
   | pip 边框 `#00FFFF` dst[740,20,256,144] | 740..996 / 20..164 | 396 | (740,20)-(994,162) |
   | text "CAM1 OSD"（DejaVu Sans 24，白字） | 左上 (16,12) 起 | 149 | (18,18)-(142,34) |
   | PiP 1:1 拷贝（dst 内部 ring=4 vs src） | 逐像素相等 | 33728 像素 **0 差异** | — |
   | 文字底条（`bg_alpha=128`） | 区域整体变暗 | 4312 中 3655 像素 Y<100 | — |

   全部 PASS（`OSD VISUAL: ALL PASS`）。
7. **负向对照**：同配置 `enable=false` → 上表前五行命中**全为 0**、PiP 区域差异 14.7%、
   日志 `[osd1] Osd Node 透传（enable=false）`。说明判据不是"视频里本来就有这些颜色"。
   ⚠️ 最后一行"文字底条变暗"在负向对照里也成立（素材偏暗），它是**辅助**观察项，不作为主判据。
8. **真实配置 1080p**（`config/node.json`，ch0 摄像头 1920×1080@30，2 个元素，`timeout -s INT 18`）：
   `[osd0] 字体: FreeType ...` → `osd0` 单帧 **0.94~1.54 ms**（`print0` frame#30~#300 采样），
   链路 **29.2~30.4 fps**（另三路 23.8~24.1 fps），无 osd 告警，`MEDIA_RC=124`（`timeout` 到期，预期）。

#### 结论 / 未做

- ✅ **S3（FreeType 文字）与 S4（五类元素接线）完成**：`enable=true` 下五类元素都能真的画到画面上，
  且被 21 项 K 段断言 + 帧级像素采样双锁。
- ⚠️ **PiP 仍是 CPU 1:1 拷贝**（`engine.rga_pip=true` 时只告警一次"RGA 两段式属 S5"）：
  S0 探针实测本板只有 `imcrop` 可用，且要一次私有中转缓冲，属 S5。
- ⚠️ **半透明色度是逐单元近似**（§5.36 遗留）：同一单元内不同 alpha 的字形边缘共用一次 UV 混合。
- ⚠️ **文字依赖 `BUILD_FREETYPE_OSD=ON`**：默认构建下 text 元素被跳过（`node.json` 里 CAM0 那行不会出现）。
- 本轮顺带修掉 `draw_banner()` 底条宽度漏乘 `scale`（BUG_CASES §2.23）。
- 下一步：S5（RGA `imcrop` 两段式 + CPU 兜底）。


### 5.38 L2 · OSD 配置外置到 `config/osd.json` + 通用 `include` 机制（2026-12-02）

**需求**：OSD 的 `elements` 长在 `node.json` 里，把主配置撑得很长；而多路共用一份参数时又要整段复制
（元素坐标是绝对像素，1080p 的准星套不到 576p 上）。要求：**抽成 `config/osd.json`，含 `general`
（通用通道参数）+ `channels["<id>"]`（通道专属覆盖），命中的通道整段替换 general**，
并由配置管理器提供**通用**的 `include` 能力（不限 osd 节点）。

**改动**（`git status`：`M config/node.json`、`A config/osd.json`、`M src/common/configmgr/node_config_manager.cpp`、
`M scripts/tests/{t3_node_json.cpp,run_t3_node_json.sh,run_t2_node_config.sh,README.md}`）：

| 文件 | 改动 |
| --- | --- |
| `src/common/configmgr/node_config_manager.cpp` | 新增 `DirOf()` / `JoinPath()`：include 路径**相对主配置文件所在目录**解析（不是 cwd，`out/` 里跑 `../config/node.json` 与仓库根等价）；新增 `ExpandInclude(json&, channel, base_dir, where, err, used)`；`ParseV1` 增 `base_dir` 形参，`Load()` 用 `DirOf(origin)` 传入；节点循环里先 `ExpandInclude`，**仅内联配置**再 `ExpandRefs`（外部文件已按自身根展开过，`from_include` 标志） |
| `config/osd.json`（新） | `general` = ch1~ch3（1024x576）：text "EVS" + crosshair(512,288) + box；`channels["0"]` = ch0（1920x1080）：text "CAM0 1920x1080" + crosshair(960,540)（**无 box**，用于证明"替换不合并"）；顶层 `_comment` 写清用法 |
| `config/node.json` | ch0 的 osd 配置改为 `{"include": "osd.json"}`；ch1 **新增** osd 节点（`vi → osd → push`，走 `general`），两处都带 `_comment` 说明为什么在 `push` 之前 |
| `scripts/tests/t3_node_json.cpp` | 新增 B2 段 8 项断言 + 节点数（ch1 3→4）；`run_t3_node_json.sh` / `run_t2_node_config.sh` 的链接目录 `build/lib` → `BUILD="${BUILD:-out}"`（见下"假绿灯"） |

**`include` 规则**（写进 `config/README.md` §5.7）：独占（`include` 只能是该段唯一键，`_comment` 除外，
与其它键混写直接拒）；外部文件两种形态（普通对象 = 内联等价；`{general, channels}` = 按节点 `channel` 选）；
不递归；外部文件里的 `${...}` 按该文件根展开；加载时打印
`[configmgr] 节点 <where> 的配置来自外部文件 <path> ← <general|channels["N"]>`。

#### 验收证据

1. **编译**：`cmake --build out -j8` → `BUILD_RC=0`、0 warning（`tail -5` 末行为 `[100%] Built target test_osd`）。
2. **T3**（`bash scripts/tests/run_t3_node_json.sh`）→ `passes=116 fails=0 skips=0`、`T3_RC=0`；
   B2 段逐项：`ch0 osd 的 include 已展开` / `ch0 osd.enable = true（channels["0"]）` /
   `ch0 用通道专属配置（首个元素文本 = CAM0 1920x1080）` / `ch0 osd 元素数 = 2` /
   `ch1 osd.enable = true（走 general）` / `ch1 用通用配置（首个元素文本 = EVS）` / `ch1 osd 元素数 = 3`。
3. **T9** `run_t9_osd.sh` → `172 [PASS]`、`T9 OSD: ALL PASS`（节点侧解析/绘制未被配置来源改动影响）。
4. **T8** `run_t8_deps.sh` → `PASS=13 FAIL=0`（`librga` 仍只在 `evs_media` 依赖闭包里）。
5. **T2** `run_t2_node_config.sh` → `ALL PASS (fails=0)`（`ParseV1` 增参未破坏 v0/v1 回退语义）。
6. **真实配置**（`out/bin/evs_media ../config/node.json`，`timeout -s INT 4`）：
   `[configmgr] 节点 pipelines[0].nodes[2].config 的配置来自外部文件 ../config/osd.json ← channels["0"]`、
   `[configmgr] 节点 pipelines[1].nodes[1].config 的配置来自外部文件 ../config/osd.json ← general`，
   链路 `ch0[0] vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0` / `ch1[1] vi1 → osd1 → rtsp1 → print1`，
   `[osd0]`/`[osd1]` 都加载到 FreeType 字体、无配置告警。
7. **帧级采样（general 路径）**：临时配置 `/tmp/osdchk/{node.json,osd.json}`（ch1 + `record{format=nv12}`），
   取第 20 帧（1024×576）：
   | 项 | 期望 | 实测 |
   | --- | --- | --- |
   | crosshair 竖臂 x=512, y∈[250,326]（避中心 ±2） | 绿色 chroma | **71/71 命中**，meanY=145.0（绿 luma≈150），对照 x=540 meanY=17.0 |
   | box 上边 y=40, x∈[18,134] | 黄（Cb<60, Cr>120） | **116/116 命中** |
   | 文字区域 x∈[12,200], y∈[8,46] | 白字 + 黑底条 | 亮像素 454 / 暗像素 6552（视频本身在窗口内比对无此特征） |
8. **帧级采样（`channels["0"]` 路径，证明"替换不合并"）**：同法录 ch0（1920×1080，`max_files=1`），
   取 14 帧文件中的第 5 帧：
   | 项 | 期望 | 实测 |
   | --- | --- | --- |
   | crosshair 竖臂 x=960, y∈[502,578] | 绿色 chroma | **71/71 命中**，meanY=145.0，对照 x=1080 meanY=103.6 |
   | **general 的 box 上边 y=40**（ch0 专属段没有 box） | **不应出现** | **黄像素 0/116** ✅（合并的话这里必然命中） |
   | 文字区域 | 白字 | 亮像素 927（背景偏亮 → 暗像素 0，仅作辅助观察） |

#### 本轮踩到的坑：验收脚本链接旧构建目录 → **假绿灯**

先跑 T3 时新增的 8 项 include 断言**全 FAIL**，而 `out/bin/evs_media` 的真实日志显示展开完全正常。
原因：`run_t3_node_json.sh` 硬编码 `-L build/lib -Wl,-rpath,$ROOT/build/lib`，而 `build/` 是 11-12 之前的历史
构建树 —— 链接到的是**几周前的 `libcommon_api.so`**，源码改了而自检跑的是旧行为。改成
`LIB_DIR="${LIB_DIR:-$ROOT/out/lib}"`（T2 同法）后 116 项全 PASS。细节见 BUG_CASES §2.24 / INTERVIEW §4.25，
`scripts/tests/README.md` §3 已改成本条警示。

#### 遗留

- `run_t1_zlm_rtsp_key.sh` / `run_t5_*.sh` 仍写死 `build/`（未在本任务范围内改，已在 `scripts/tests/README.md` §3 标为待办）。
- `include` 只做了"独占 + 替换 + 不递归"；**深合并 / 多层 include / 通配通道（`"default"`）均未做**（无需求）。
- 配置仍不支持热更：改 `osd.json` 后要重启进程（与 `node.json` 一致）。

### 5.39 L2 · OSD S5：PiP 换 RGA 两段式（`imcrop` → 中转缓冲 → `improcess`）+ 三条实测下限（2026-12-02）

**需求**：S4 的 PiP 是 CPU 1:1 拷贝（`pip_copy_cpu`）。1080p 下搬一块 480×270 是 0.39 MB/帧、
纯 `memcpy` 量级但全占一个核；既然 S0 已证明 `imcrop` 在池块上可用，就把 PiP 切到硬件，
**配置与接口不变**，只换实现，且必须有可验证的 CPU 兜底。

**先纠正一个 S0 时的理解（本轮探针第一件事）**

S0 记录的是「`imcrop` 1:1 可用」，但没说清 `imcrop(src, dst, rect)` 里的 `rect` 约束谁。
探针 `/tmp/rga_s5_probe.cpp`（640×360 池块、`rect = {100,50,256,144}`）实测：

| 调用 | 结果 | 结论 |
| --- | --- | --- |
| `imcrop(src, dst_small, {100,50,256,144})`（dst 只有 256×144） | **SUCCESS** | `rect` **只约束源**，图像永远落到 dst 的 **(0,0)** |
| `imcrop(src, dst_same_size, {100,50,256,144})` | SUCCESS，像素**落在 (100,50)** | 上一条的错觉来源：dst 与 src 同尺寸时"落点"看起来等于裁剪偏移 |
| `improcess(src, dst, {}, {100,50,…}, {300,120,…}, …, IM_SYNC)` 两段式 | SUCCESS，Y/UV **0 不一致** | `srect` / `drect` 可以各自独立 → 真正的 PiP 落位 |
| 1080p：`{640,320,480,270}` → 中转 → `{1200,700,480,270}` | SUCCESS，0 不一致 | 真实 PiP 尺寸可用 |

所以 PiP 必然是**两段**：① `imcrop` 把源框裁到中转缓冲原点；② `improcess` 把中转缓冲贴到目标偏移。
中转缓冲同时解决"源与目标在同一帧里重叠"的自我覆盖（CPU 路径本来也靠 `pip_scratch_`）。

**本轮新发现的两条硬下限（都是探针逼出来的，不写进代码就会每帧撞一次 EIO）**

第一版实现直接拿 T9 的 128×64 测试帧跑，`imcrop` 返回 `IM_STATUS_FAILED`，日志刷出
`RGA_BLIT fail: Invalid argument` + dmesg `RGA_MMU unsupported memory larger than 4G!` /
`job buffer map failed`。为定位变量做了 4 个探针（全部一次性脚本，不入库）：

| 探针 | 变量 | 结果 |
| --- | --- | --- |
| probe2 + probe3 | src/dst **缓冲**尺寸（32×32 … 640×360）、stride 显式 vs 默认 | 全 FAILED；**换个新缓冲也一样** → 不是"某块缓冲地址落到 4G 以上"的偶发问题 |
| probe4 | rect **尺寸**扫描（宽 16/32/48/64/80/96/128/160/192 × 高 16…108，src/dst 都是 640×360） | **宽 ≤ 64 全 FAILED；宽 ≥ 80 全 SUCCESS**（与 rect 高无关） |
| probe5 | 宽 66 / 68 / 70 / 72 / 76 / 80；dst stride 320 / 640 / 1280 | **66 FAILED、68 SUCCESS**；与 stride、与 rect 高都无关 → 绝对下限 **rect 宽 ≥ 68** |
| probe6 | 中转缓冲 stride：68（不 padding）vs 80（补齐到 16 的倍数，逻辑宽仍报 68） | **stride=68 FAILED**（`IM_STATUS_OTHER`）；**stride=80 SUCCESS 且 Y/UV 0 不一致**，第二段 `improcess` 到 (400,200) 也是 0 不一致 |

两条结论直接落进代码（`module_osd.cpp` 顶部的命名常量）：

```cpp
const int kRgaMinRectWidth = 68;      // rect 宽 < 68 → 一律 CPU，不往驱动塞必失败的 job
const int kPipBufStrideAlign = 16;    // 中转缓冲 stride 必须 16 对齐（Allocate 的 align 参数）
```

> 与历史记录的呼应：`DESIGN_OSD §2.3` 早记录过 2026-11-11 的「矩形宽度 < 68 被驱动拒、68 起通过」，
> 当时是 `imrectangle`（colorfill）路径，本轮在 `imcrop` 上测出同一个 68 边界 —— 两条路径的
> 参数检查里都有这个下限。据此把它当成**驱动约束**写死，而不是再猜。



**改动**

| 文件 | 改动 |
| --- | --- |
| `src/pipeline/module_osd/osd_rga.{h,cpp}`（新） | RGA 的 pimpl 封装：头文件不出现任何 im2d 类型（与 MPP 只在 `frame_mem.cpp` 里一个政策）；`EVS_ENABLE_RGA` 宏切换 CPU/RGA 两套编译结果；构造时 `imcheckHeader()` 查「编译期头版本 vs 运行期 .so 版本」，不匹配直接 `backend()="cpu(version-mismatch)"` 并给出原因；`crop_to_origin()`（`imcrop`）/ `paste_from_origin()`（`improcess`，`srect`/`drect` 独立）各带参数自检（偶数宽高、stride ≥ 宽、源/目标在缓冲内） |
| `src/pipeline/module_osd/module_osd.cpp` | `draw_pip()` 改为 RGA 优先：`engine.rga_pip && fb.fd()>=0 && rga_.ready() && w>=68 && dst 整体在帧内 && ensure_pip_buf()` → 两段式；任一段失败 → `++pip_fallback_count_` + 告警一次（带 `rga_.last_error()`）→ 落回 CPU；原 S4 的搬移体抽成 `pip_copy_cpu()`（逻辑一字未改）；新增 `ensure_pip_buf()`（`FrameBuffer::Allocate(w,h,NV12,16)` 懒分配、尺寸变化才重分配）、`pip_stats()`、`pip_backend()`；配置加载时若含 pip 元素打印 `[osd0] PiP 后端: rga（…）` |
| `src/pipeline/module_osd/module_osd.h` | 新增 `PipStats{cpu,rga,fallback}`、`pip_stats()`、`pip_backend()`、`ensure_pip_buf()`、`pip_copy_cpu()`、成员 `OsdRga rga_` / `FrameBuffer pip_buf_` / 三个计数器 / `warned_pip_rga_fail_`、`warned_pip_buf_` |
| `src/pipeline/CMakeLists.txt` | `osd_rga.cpp` 加入 `pipeline_api` 源；`TARGET_PLATFORM==rk3588 AND BUILD_RGA_OSD` 时 `find_package(RGA)` + `PRIVATE` 链接 + `target_compile_definitions(EVS_ENABLE_RGA=1)`；否则打印 `OSD: RGA disabled … 走 CPU 路径` |
| `scripts/tests/t9_osd.cpp` | 新增 L 段 19 项（见下）；顺带新增 DRM 测试帧工具 `AllocDrmFrame()` / `FillPattern()`（整块填充含 stride 填充字节，L5 要整块 `memcmp`） |

**为什么统计要暴露给测试**（B24 的教训直接套用）：K4「PiP 目标区与源区一致」在两条后端上都成立 ——
只有 `pip_stats()` 能证明**这次是硬件画的**；否则 CPU 兜底照样让断言全绿，回归时看不出硬件路径已经死了。

**验收证据**

1. **编译**：`cmake --build out -j8` → `BUILD_RC=0`、`grep -c 'warning:\|error:'` = **0**；
   configure 打印 `-- OSD: RGA enabled (/…/install/rk3588/lib/librga.so) —— pipeline_api PRIVATE 链接`；
   `readelf -d out/lib/libpipeline_api.so | grep -i needed` 里出现 `librga.so`（且只在它这里，见 T8）。
   ★ **另一条构建也验了**：`cmake -S . -B /tmp/evs_s5cpu -DBUILD_RGA_OSD=OFF` → configure 打印
   `-- OSD: RGA disabled（platform=rk3588 BUILD_RGA_OSD=OFF）—— 走 CPU 路径`，`--target test_osd`
   编译 `RC=0` / 0 warning；跑该目录下的 `test_osd` 也 **191 项 PASS**（`L1 pip_backend() = cpu(no-rga)`，
   L5/L6 走"如实走 CPU"分支）—— 证明 `EVS_ENABLE_RGA` 两套编译结果都能过验收。
2. **T9** `bash scripts/tests/run_t9_osd.sh` → **191 项 PASS / 0 FAIL**（原 172 + L 段 19）、`T9 OSD: ALL PASS`。
   L 段逐项（本机这次都是硬路径真实跑过）：

   | 项 | 断言 | 实测 |
   | --- | --- | --- |
   | L1 | `pip_backend()` ∈ {`rga`,`cpu(no-rga)`,`cpu(version-mismatch)`} | `rga` |
   | L2 | `BindMemory` 视图（`fd<0`）→ `cpu=1 / rga=0 / fallback=0`，目标区 256 像素与源区一致 | PASS |
   | L3 | `engine.rga_pip=false` + DRM 帧 → 仍 CPU | PASS |
   | L3b | 框宽 64 < 68 + DRM 帧 → **直接 CPU**（`fallback=0`，没塞必失败 job） | PASS |
   | L4 | dst 越界（560+160 > 640）→ 直接 CPU，可见区 7200 像素与源区一致、左侧一列未写 | PASS |
   | L5 | 同输入下 **RGA 结果与 CPU 结果整块 `memcmp` 相同**（640×360 全帧，src/dst 相交） | PASS（`rga=1/cpu=0/fallback=0`） |
   | L6 | 逻辑宽 68（中转 stride 补到 80）→ 仍走硬件，3264 像素一致 | PASS |

3. **T3** `run_t3_node_json.sh` → `passes=116 fails=0`；**T8** `run_t8_deps.sh` → `PASS=13 FAIL=0`
   （`librga` 仍只在 `evs_media` 的依赖闭包里，`evs_comm`/`evs_upgrade` 不受影响）。
4. **真实链路**（`out/bin/evs_media`，临时配置 `/tmp/s5run/`：`file(ch1 1024×576@24) → osd(pip 320×180，
   src(0,0) → dst(320,180)，2px 绿框) → record{format=nv12} → print`，`timeout -s INT 6`）：
   - 日志 `[OsdNode] PiP 后端: rga（engine.rga_pip=true）…`、`[osd0]`/`[rec0]` 都在，
     **没有**任何 `PiP 的 RGA 两段式失败` 告警；3 段录像（48/51/42 帧）收口正常，
     `[MemManager] FreeMem: 释放 50 块 / 100 个槽位`、`MEDIA_RC=0`。
   - 节点耗时：`osd0 = 1.201 / 1.055 / 1.004 / 0.759 / 1.037 / 1.081 / 0.954 / 1.012 / 0.989 ms`
     （S4 的 1080p 基线是 0.94~1.54 ms，这里是 576p + 一块 320×180 PiP），链路 `实测=23.90~24.01fps`
     不掉帧（源 24fps）。
   - **像素校验**（`/tmp/s5run/check_pip.py`，第 10 帧，避开 2px 边框往内缩 4 像素）：
     `frame=10  Y 不一致=0  UV 不一致=0（比较区 312x172）` —— 目标区与源区逐像素相同。
5. **双后端等价性**：T9 L5/L6 已经是"同一帧内容、同一份配置，RGA 与 CPU 各画一次再整块比字节"，
   比"各自录一段视频肉眼比"更严格（不引入帧序、编码差异）。

**遗留 / 已知限制**

- RGA 只做 **1:1**：PiP 保持「宽高必须相等」的配置约束（缩放留给 VPSS/RGA 预处理）。
- 框宽 < 68 走 CPU（驱动约束，不是可调参数）；中转缓冲 stride 按 16 对齐，内存按 `ceil(w/16)*16*h*1.5` 计。
- `engine.blend`（`auto`/`cpu`/`rga`）仍三者等价于 CPU：本板 `imblend`→NV12 依旧 EIO（§5.35 / B21）。
- `pip_stats()` 是**同线程**口径（`run()` 线程累加、测试同线程读）；跨线程读要调用方自己同步。
- 探针脚本 `/tmp/rga_s5_probe{,2..6}.cpp` 未入库（编译命令写在各自文件头）。


### 5.40 L2 · 把 PiP 接进正式配置（`config/osd.json` ch0）+ RGA / 强制 CPU / 无 PiP 三方实测（2026-12-02）

**需求**：S5 的证据全是临时配置跑出来的（`/tmp/s5run/`、`/tmp/pipcmp/`），正式配置 `config/osd.json` 里一条 pip 都没有 ——
等于"能力做完但线上看不到"。本轮把一条 pip 写进 ch0 专属段，并在真实 4 路链路上量一次（RGA vs 强制 CPU vs 没有 PiP）。

**配置改动**（`config/osd.json` → `channels["0"].elements` 追加第 3 个元素）

| 字段 | 值 | 说明 |
| --- | --- | --- |
| `type` | `pip` | |
| `src_rect` | `[0, 0, 640, 360]` | 帧左上角（1080p 绝对像素） |
| `dst_rect` | `[1280, 720, 640, 360]` | 右下角；宽高与 `src` 相等（1:1 硬约束，缩放属 VPSS） |
| `border_thickness` / `border_color` | `2` / `#FFFFFF` | 白边框 2px |

★ 语义提醒（同时写进配置里的 `_comment`）：这是**同帧自搬运**，且元素按数组顺序绘制 —— pip 排在 text / crosshair 之后，
所以搬到右下角的那份**带着左上角的 "CAM0 1920x1080" 文字**，目视最省事（右下出现第二份文字即生效）。
src（左上）与 dst（右下）不重叠；即使改成重叠坐标也不会自覆盖（先经 `pip_buf_` 中转）。
★ 只加 ch0、**不加 `general`**：general 服务 ch1~ch3（1024×576），`dst_rect` 的 x=1280 超出宽 1024 会整条回落 CPU，
反而不利于分辨"哪条路在走硬件"。

**T3 断言跟着改（本轮唯一改到的测试代码，项数不变）**

`scripts/tests/t3_node_json.cpp` 原断言是 `ch0 osd 元素数 == 2（text + crosshair）`，加 pip 后必须变 3：

```cpp
// ch0 专属段当前 = text + crosshair + pip（pip 是 S5 的画中画，坐标按 1080p 写）
const bool elems_ok = seg["elements"].size() == 3 &&
                      seg["elements"][2].value("type", std::string()) == "pip";
check(elems_ok, "ch0 osd 元素数 = 3（text + crosshair + pip，不与 general 合并）");
```

顺手把"第 3 个元素确实是 pip"塞进同一项断言 → **仍是 116 项**，不牵动文档里的计数。

**实测证据**

1. 配置本身：`python3 -m json.tool config/osd.json` OK；元素里的 `_comment`（数组）被当未知字段忽略
   （`ParseElement` 只按 `type` 认字段），启动无告警。
2. **T3** `run_t3_node_json.sh` → `passes=116 fails=0`
   （`ch0 osd 元素数 = 3（text + crosshair + pip…）` 与 `ch1 osd 元素数 = 3（general 的 text + crosshair + box）` 均 ok）。
3. **真实链路三方对比**（`out/bin/evs_media ../config/node.json`；ch0 = `/dev/video0` 1080p30，ch1~ch3 文件源同时跑；
   `timeout -s INT` 收尾；统计 `[print0] … osd0=` 采样）：

   | 配置 | n | min | **中位数** | mean | max |
   | --- | --- | --- | --- | --- | --- |
   | 无 pip（text + crosshair） | 17 | 2.52 | **3.30** | 3.22 | 4.01 |
   | pip 走 **RGA**（正式配置） | 21 | 2.96 | **4.02** | 3.90 | 6.29 |
   | pip 强制 **CPU**（`engine.rga_pip=false`） | 19 | 2.90 | **6.10** | 5.33 | 7.76 |

   → PiP 增量：**RGA ≈ 0.7 ms/帧**（中位数 4.02 − 3.30）、**CPU ≈ 2.8 ms/帧**；RGA 比 CPU 少约 **2.1 ms/帧**
   （约为 CPU 增量的 1/4），且分布更紧（max 6.29 vs 7.76）。
4. 三组都 `实测=29.1~30.7fps` 不掉帧（源 30fps），收尾均为
   `[MemManager] FreeMem: 释放 50 块 / 100 个槽位` + `[main] FreeMem 完成，进程正常退出`。
5. 启动日志：`[OsdNode] 叠加配置已加载: enable=true … 元素=3（text=1 box=0 crosshair=1 track=0 pip=1）` +
   `[OsdNode] PiP 后端: rga（engine.rga_pip=true）…`；强制 CPU 那次打印 `（engine.rga_pip=false，强制 CPU）`。
   三次运行**都没有** `PiP 的 RGA 两段式失败` 告警 → 没发生过回落。
6. **正式配置的端到端像素证据**（不是只看日志）：临时 `/tmp/pipchk/node.json` = 正式 `config/node.json` 只把 ch0 `record`
   改成 `{enable:true, format:nv12, dir:/tmp/pipchk/rec}`，`osd.json` **符号链接到正式 `config/osd.json`**（验的就是线上那份），
   跑 10 s → 录到 `ch0_*.nv12`（283 帧 1080p，880 MB，验完即删）。取第 100 帧、避开 2px 边框内缩：

   | 平面 | 比较区 | 不一致 |
   | --- | --- | --- |
   | Y | src `(2,2)-(638,358)` vs dst `(1282,722)-(1918,1078)` = 636×356 | **0 / 226416** |
   | UV | 同样内缩，636×178 | **0 / 113208** |

   即右下角那块**逐像素等于**左上角（含此前叠加的 "CAM0 1920x1080" 文字与十字），本次运行日志同样 `PiP 后端: rga`、
   `PiP 的 RGA 两段式失败` 出现 **0** 次、收尾 `FreeMem 完成，进程正常退出`。
7. **关闭 PiP 的口径也实测过**（回答"怎么关"用，只改 `/tmp/pipoff/` 的副本，不动正式配置）：给那条 `pip` 元素加
   `"enable": false` → 启动日志变 `元素=2（text=1 box=0 crosshair=1 track=0 pip=0）`、**不再打印** `[OsdNode] PiP 后端: …`、
   `[print0] osd0` 中位数 **3.40 ms**（与"没有 pip 元素"的 3.30 ms 同档，差在噪声内）→ 确认元素级 `enable=false` 是
   **根本不画**（不是画成透明），且配置项保留在文件里、改回 `true` 即恢复。段级 `enable:false` 则整节点透传
   （日志 `Osd Node 透传（enable=false）`，一个像素都不碰，见 `module_osd/README.md` §5）。

**数字怎么读（别和 §5.37 / §5.39 的绝对值直接比）**

§5.37 的 1080p `osd0 = 0.94~1.54 ms`、§5.39 的 576p `0.76~1.20 ms` 是**不同负载**下取的；
本轮三组同机、同时刻、同样 4 路负载，**只有 pip 一个是变量**，可比的是组间差值，而不是与旧记录的绝对值。

**遗留**：正式配置里的 PiP 仍是"同帧自搬运"（右下来自本帧左上），只用于目视与性能验证；
跨路取帧（真正搬另一路的画面）需要 IPC / shm 通路，未做。

### 5.41 L2 · OSD S6：把叠加参数抽成「参数对象」（热更 + 关机回写 `config/osd.json`）（2026-12-02）

**改动**（本次入库）：

| 文件 | 内容 |
| --- | --- |
| `src/pipeline/module_osd/osd_params.h`（新） | `OsdElement` / `OsdFontCfg` / `OsdEngineCfg` / `OsdConfig` 从 `module_osd.h` 搬来 + 新增 `id` / `id_explicit`；`ParseOsdSegment()` / `ParseOsdConfigString()`；**`OsdParams`**（`Load` / `snapshot` / `ApplyPatch` / `SetEnabled` / `SetElementEnabled` / `SetElementColor` / `Dump` / `dirty` / `Persist`）；`WriteFileAtomic` / `ReadWholeFile` |
| `src/pipeline/module_osd/osd_params.cpp`（新） | 解析/校验（从 `module_osd.cpp` 原样搬）+ patch 合并（select 命中 / 追加 / 删除延后）+ COW 提交 + 原子回写（`.tmp`+fsync+rename+fsync dir，写前自检） |
| `src/pipeline/module_osd/module_osd.{h,cpp}` | 节点改用 `OsdParams`：`set_data` = `params_.Load()`；`run()`/`draw_once()` 每帧取快照；`draw_frame/draw_element/draw_pip` 传入 `const OsdConfig&`；`open_font(const OsdFontCfg&)` + `maybe_reload_font()`；`stop()` 里 `Persist()`（dirty 才写）；新增 `hot_*` 七个入口 |
| `src/common/configmgr/node_config_manager.cpp` | `ExpandInclude()` 展开成功后注入 `_include_file`（能 `realpath` 就绝对路径）+ `_include_key`（`channels/<ch>` / `general` / 空）→ 节点才知道"写回哪个文件的哪一段" |
| `src/pipeline/CMakeLists.txt` | 加 `osd_params.cpp` |
| `scripts/tests/t9_osd.cpp` | 新增 **M 段 65 项** |

**验收**（本机实测，命令与结果）：

| 项 | 命令 | 结果 |
| --- | --- | --- |
| 构建 | `cmake --build out -j8` | **RC=0**，0 error / 0 warning |
| T9（含新 M 段） | `./scripts/tests/run_t9_osd.sh` | **256 项 PASS / 0 FAIL**，`T9 OSD: ALL PASS`（原 191 + 新增 65） |
| T3（配置/自检） | `./scripts/tests/run_t3_node_json.sh` | `passes=116 fails=0 skips=0` |
| T8（依赖守卫） | `./scripts/tests/run_t8_deps.sh` | `PASS=13 FAIL=0` |
| T2 / T6 / T7 | 三个脚本 | RC=0（未受影响） |
| T5 | `run_t5_builder.sh` | **RC=2**：`No rule to make target 'test_builder'` —— `src/main/CMakeLists.txt:103` 早已注释掉 `add_subdirectory(test)`，**非本次引入**（历史脚本待修，已记在此） |
| 真实链路 | `cd out && LD_LIBRARY_PATH="lib:../install/rk3588/lib" ./bin/evs_media ../config/node.json`（14 s，SIGINT） | 新增两行日志：`[configmgr] … （回写目标 channels/0）` 与 `[OsdNode] 参数回写目标: …/config/osd.json ← channels/0（热更过的参数在 stop() 时自动写回）`；ch0 `元素=1（text=1 …）`、ch1 `元素=3`；`FreeMem: 释放 50 块 / 100 个槽位`、正常退出（`timeout` 报 124 属预期） |

**M 段覆盖的判据**（每条都是"能红"的断言，不是走过场）：

1. `hot_dump()` 不带 `_include_*`、`dirty=false`；显式 id 与自动 id（`crosshair#1`）都进快照；
2. `hot_set_enabled(false)` 后 `draw_once` 返回 false 且整帧 `memcmp` **0 差异**，再打开像素回到原值；
3. 三种 selector（类型名 / 显式 id / 自动 id）都能开关元素，且元素**留在数组里**（`active_count` 减少而非删除）；
4. `hot_set_element_color` 后目标像素 `Y/U/V` 与 `rgb_to_yuv` **逐分量一致**，回执里是 `"#FF0000"` 而不是 YUV；
5. 非法颜色 / 未知 patch 键 / 第 2 条 select 越界 → **整条 patch 拒绝且 `hot_dump()` 一字未变**（原子回滚）；
6. 追加（无 `select`）与 `"remove": true` 删除；删掉的 id 再寻址被拒；
7. 回写临时文件：段内 `enable:false` 生效、段内 `_comment` 与顶层 `_comment` 保留、`general` 段一字未动、元信息未落盘、**无 `.tmp` 残留**、重新装载后参数与内存里一致（往返）；
8. `stop()` 自己回写（不显式调 `hot_save_now()`，模拟真实退出路径），回写后 `dirty` 清零；
9. 内联配置 `hot_save_now()` 明确失败（`err` 含"无法回写"）；
10. 绘制线程与热更线程并发 300 次：全部成功、元素数不撕裂。

**踩到的两个点**（已写进 README §11.4 / INTERVIEW §4.28）：① 回写时旧段的 `_comment` 会带进新段，所以"往返比较"要先剔掉注释字段；② `nlohmann::json` 对象按 key 排序，回写会把整份文件重排（值不变、格式变）→ 只在 `dirty()` 时写。



### 5.42 L2 · 指令协议层：按进程分文件（`src/comm/protocol/`）（2026-12-03）

**目标**：通信层要用一条链路驱动三个进程的参数（第一件事是 `evs_media` 里 OSD 的开关 / 颜色 /
十字尺寸）。定信封 + 分发规则，**本轮只落协议文件，不接总线、不进 CMake**。

**新增文件**

| 文件 | 内容 |
| --- | --- |
| `cmd_protocol.{h,cpp}` | 信封：`TargetProcess`（media/comm/upgrade）、`kChannelAll=0xFFFF`、`ValueType`、`CmdValue`、`CmdMessage`、`CmdResult`、`CmdError`、`TargetOfCmd()`、`ValidateEnvelope()`、`ParseHexColor/FormatHexColor`、`DecodeJson/EncodeJson/EncodeResultJson`、`ResolveCmdName()` |
| `media_protocol.{h,cpp}` | 媒体进程参数枚举 `MediaParam`（`0x0101` osd.enable / `0x0102` osd.color / `0x0103` crosshair.enable / `0x0104` crosshair.color / `0x0105` crosshair.size + 预留 `0x0110..`）+ `DecodeMediaCommand()`（类型 / 范围 / selector 归一化）+ `MediaParamToPatch()`（出 `hot_apply_patch` 的 patch JSON） |
| `comm_protocol.h` / `upgrade_protocol.h` | 空骨架，占住 `0x02xx` / `0x03xx` 段 |
| `README.md` | 分文件规则、三层寻址、五条命令表、MQTT 报文样例、§5 下一轮接线链、§6 已知限制、§7 CMake 步骤、§8 加命令步骤 |

**为什么 `cmd` 高字节编进程**：一个 UDP 端口 / 一个 broker 上要能寻址三个进程，
`0x01xx` / `0x02xx` / `0x03xx` 让"收包方一眼知道该转给谁"；`ValidateEnvelope()`
发现 `target` 与 `cmd` 段不符直接回 `kBadTarget`（防止 `evs_comm` 把 OSD 命令当自己的）。

**验收**（仓库外程序，产物不进仓库）

| 项 | 命令 | 结果 |
| --- | --- | --- |
| 编译 | `g++ -std=c++14 -Wall -Wextra -Wswitch -I src/common -I src/comm/protocol -o /tmp/t_cmd /tmp/t_cmd_protocol.cpp src/comm/protocol/*.cpp` | **BUILD_RC=0**，0 warning |
| 正向 | `/tmp/t_cmd` | 五条命令 + 预留命令：`selector` 归一化（空 → `text` / `crosshair`）、patch 形状、`color` 两种写法（`"#FF0000"` / `[255,0,0]`）全部符合 `osd_params.cpp` 的 `ApplyPatch` 入口 |
| 负向 | 同上 | 10 条全被拒且 `code` 精确：`v=2`→`kBadVersion`、`target=media`+`0x0301`→`kBadTarget`、未知助记符 / `0x0400`（不属于任何段）/ `0x0100`→`kUnknownCmd`、`size=5000`→`kBadValue`（`err` 前缀 `value:`）、`enable` 收到颜色→`kBadValue`（`value:`）、`osd.enable` 带 selector→`kBadValue`（`selector:`）、`osd.element.color` 缺 selector→`kBadValue`（`selector:`）、`osd.query` 带值→`kBadValue`（`value:`） |
| 回执 / 往返 | 同上 | `EncodeResultJson`（含 `ok/code/gen/dirty/err`）可被 `DecodeJson` 解回同值；`FormatHexColor(ParseHexColor(s)) == s` |

**结论**：协议层自洽，`RESULT: PASS (fail=0)`。下游 `hot_*` 的形状以 `osd_params.cpp:975`
（顶层 `enable`）与 `:1052`（`elements[].select` + 字段合并 + 重校验）为准核对过，
**但没有真跑 OSD 节点**——真接线时要按 `README.md` §5 的链路实测落地像素。

**两条被纠正的判断**（写进 `README.md` §6 与 `INTERVIEW.md` §4.29）：
① `FindElements` 不接受"空 select"，所以 `osd.color` 默认作用域是 `text` 而不是"全部"，
且该通道必须真有 `text` 元素；② `gen` 字段暂时只能填 0 —— `generation()` 在
`OsdParams` 上，`OsdNode` 没转发。

**复验（同轮收尾，2026-12-03）**：改完注释再跑一遍
`g++ -std=c++14 -Wall -Wextra -Wswitch -I src/common -I src/comm/protocol -o /tmp/t_cmd2
/tmp/t_cmd_protocol.cpp src/comm/protocol/{cmd_protocol,media_protocol}.cpp`
→ **BUILD_RC=0 / 0 warning**，`/tmp/t_cmd2` → **`RESULT: PASS (fail=0)` / RUN_RC=0**；
另用 `g++ -c` 出两个 `.o` 做 `nm` 核对：17 个 `evs::cmd::*` 符号全部有定义，
未定义符号只剩 libc（`strtoll` / `strtod` / `strcmp` / `memmove` / `memset` / `localeconv` /
`tolower`）与 `std::`/`nlohmann` 模板实例（`cmd_protocol.o` 反向引用 `media_protocol.o` 的
`ParseMediaParam` / `ValidateEnvelope` / `FormatHexColor`，两者一起进 `comm_api` 才闭合）。

**同轮修掉的 4 处文档口径错**（都只是注释 / 文档，不改行为）：
① `README §7` 原写 `comm_api` 用 `PUBLIC` 带 `src/common` → 改 `PRIVATE`（`json.hpp` 只出现在两个
`.cpp`，头文件只有 `<cstdint>`/`<string>`，不该把这条头路径传染给 `evs_comm` / `evs_upgrade`）；
② `README §3` 的 `osd.query` 原写"回执带 `hot_dump()`" 与 §6.7"不进回执（4 KB 上限）"自相矛盾 → 统一成
"分发器读 `hot_dump()`，超 4 KB 不进回执"（`media_protocol.h` 注释同步）；
③ `README §9` 写"7 个 `hot_*`" → 实为 **9 个**（协议层只用到 4 个：`hot_apply_patch` / `hot_dump` /
`hot_dirty` / `hot_save_now`）；④ `media_protocol.h` 文件头指向 `README §4`（那是报文样例）→ 改 `§5`（接线链）。
上表负向行的 `code` 名也按 `CmdError` 枚举实际值改了 —— 协议层**没有** `kOutOfRange` / `kBadType` /
`kBadSelector`，范围 / 类型 / selector 三类错误统一是 `kBadValue`，细分靠 `err` 的前缀
（`value:` / `selector:` / `cmd:`）。

---

### 5.43 L2 · 协议层表驱动 + 三入口（Json/Hex/Bin）+ codegen（2026-12-03）

**动机（先有账再动手）**：`media_protocol.cpp` 第一版 484 行，其中 **69%** 是把同一条命令的规则写
5 遍 —— `ToString` 30 + `ParseMediaParam` 19 + `IsPatchParam` 18 + `DecodeMediaCommand` **176** +
`MediaParamToPatch` 91。11 条命令 × 5 处 × ~6 行 ≈ 330 行，所以"才几条命令就快 500 行"是结构问题，
不是命令多。

**改法**：`src/comm/protocol/media.json`（唯一真源）→ `scripts/protocol/gen_protocol.py` → `media_protocol_gen.{h,cpp}`
（枚举 + `kMediaSpecs[]` + 映射）；引擎（`protocol_spec.*` + `media_protocol.cpp`）只按
`SelPolicy`（4）/ `ValueType`（5）/ `PatchShape`（3）分派，**与命令数量无关**。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 编译（4 个 TU） | `g++ -std=c++14 -Wall -Wextra -Wswitch -Wshadow -I src/common -I src/comm/protocol -c` | **RC=0 / 0 warning**（改前一版有 1 个 `-Wunused-function`，已删本地 `ToLower`） |
| 2 | 新测试 | `/tmp/t_protocol_v2.cpp`（表自检 / 枚举↔助记符↔编号 / JSON 正负向 / patch 生成 / 二进制 14 项 / JSON↔hex 逐字段等价） | **PASS=145 FAIL=0，RC=0** |
| 3 | 旧测试零回归 | `/tmp/t_cmd_protocol.cpp`（上一轮 8 正向 + 10 负向 + 回执 + 往返） | **RESULT: PASS (fail=0)**；patch 输出与错误文案**逐字未变** |
| 4 | 漂移守卫 | `gen_protocol.py --check` | 首次 **RC=1**（真的抓到"改了生成器转义但没重生成"）→ 重新生成后 **RC=0** |
| 5 | 表自检（替 `-Wswitch`） | `ValidateMediaParamTable()` | 通过；故意改生成物里表项数 → 报"与枚举声明不一致（生成物被手改过？）" |
| 6 | 命令表同源 | `gen_protocol.py --emit-md` | 输出 11 行 markdown，与 `README.md` §3 表一致（以后贴表不用手抄） |

**边界（不许当成已实现）**：未进 CMake、未订阅 topic、**UDP 帧头与分片重组未实现**
（`BinWire` 只是编解码；`DESIGN_IPC.md` §6.1 的 32 B 头、`frag_idx/frag_cnt` 仍是设计稿）。
`--check` 未接入 `make`/CI（只在提交前手动跑）。

**记录位置**：`docs/history/WORKLOG.md` 2026-12-03 第 2 条；说明与线格式 → `src/comm/protocol/README.md` §10。

### 5.44 L2 · topic 与事件表进真源：`transport` + `events[]` → 生成 topic 常量 / `MediaEvent` 表 / 跨表撞号自检（2026-12-03）

**触发**：用户问「media 协议里怎么没有 topic」。查证：`media.json` 里 **零个 topic**，而三处文档
写着 `evs/v1/media/cmd/{start,stop,set_osd}` —— 这三个动作名在协议里**一个都不存在**
（真实动作是 `osd.enable` / `osd.crosshair.size` / `osd.query`）。同时发现 `target` 是**死键**
（只在生成器校验列表里，`target→component` 改名后无人消费）。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 编译（4 个库 TU + 测试） | `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol`（`cmd_protocol` / `media_protocol` / `protocol_spec` / `media_protocol_gen` + 临时测试） | **RC=0 / 0 warning** |
| 2 | topic + 事件表测试 | `/tmp/evs_topic_test.cpp`（topic 常量 / `ParseTopic` 正负向 / `CheckTopicComponent` / 事件表查询 / `MediaEventTopic` / `ParseMediaEvent` / `FindEventBySuffix` / `ToString(MediaEvent)` / 两表自检 / 方向边界） | **41 passed, 0 failed** |
| 3 | 生成物稳定 | `gen_protocol.py --check` | **RC=0**（"生成物已是最新（11 条命令）"） |
| 4 | 负向配置（生成器能否抓手写错误） | 4 个 `/tmp/neg_*.json`：① 事件与命令撞号 ② suffix 含 `/` ③ transport 两方向重名 ④ 事件编号出段 | **全部 exit=2**，且**一次列全**所有问题（不是遇错即退） |
| 5 | 方向边界（有意行为，非 bug） | `Envelope{component=media, action=0x01A3}` → `ValidateEnvelope` 通过；`FindMediaParam(0x01A3) == NULL` | 证明事件**共用编号空间但不在命令表** —— cmd 入口解不了 evt，属设计如此 |

**新增/改动**：`media.json`（`transport` + `events[]` 6 条 `0x01A0`–`0x01A5` +
`event_segment`/`event_enum`/`event_array`，删 `target`）；`gen_protocol.py`（`TOPIC_SEG_RE`、
`validate_transport()`、`validate_events()`（含与 commands 跨表撞号）、生成 topic 常量与事件表）；
`protocol_spec.h/.cpp`（`EventSpec` + `FindEvent`/`FindEventByName`/`FindEventBySuffix`/`ValidateEventTable`）；
`cmd_protocol.h/.cpp`（`TopicDir` + `ToString(TopicDir)` + `ParseTopic()` + `CheckTopicComponent()`）。

**边界**：仍未进 CMake、仍不订阅 topic；`evt` **方向只有表没有收发器**（无发布函数、
无 `suffix→EventSpec` 反查），见 `README.md` §6.9。

**补充（同日，用户追问「`transport` 的 `cmd`/`report`/`evt` 与 `commands`/`events` 是否一一对应」）**：
**不是**。`events` ↔ `evt` 一对一；`commands` ↔ `cmd` **+ `report`** 一对二 —— `report` 的 `action` 由
`EncodeResultJson` 原样回带请求编号、体是固定结构 `ReportBody`，没有独立编号空间，所以没有 `reports[]` 表。
（本段原写 `ack`；同日晚些时候该方向段改名为 `report`，见 §5.45。）
已补 `README.md` §4.1「三个方向、两张表」对照表。同批修正 `§10.7` 两处**错映射**：
① `component_id` 这个 json 键**不存在**（`TargetProcess` 的 `kMedia = 1` 手写在 `cmd_protocol.h`）；
② `notes` 并非 `--emit-md` 输出（`grep -n notes gen_protocol.py` 零命中，生成器**不消费**它）
—— 属 `target` 同类死键，已记入 `§6` 第 10 条。复跑：`--check` RC=0、测试 **41 passed** 不变（本补充只改文档）。

**记录位置**：`WORKLOG.md` 2026-12-03 第 3 条；说明 → `src/comm/protocol/README.md` §4/§6.8-10/§8/§10.7；
原理 → `INTERVIEW.md` §4.31 / `BUG_CASES.md` §2.26。

### 5.45 L2 · `ack` → `report`：方向段改名（全链路一致，不留别名）（2026-12-03）

**触发**：用户要求「ack 修改为 report」。语义理由：该方向承载的是**执行结果**（`code` / `err` / `gen` /
`dirty`），不是"确认收到"；`ack` 还容易与 MQTT 自身的 PUBACK（QoS1 传输层确认）混为一谈。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 生成物重生成 | `gen_protocol.py --in src/comm/protocol/media.json` | 写出 2 个文件；`kMediaTopicReport = "evs/v1/media/report"` |
| 2 | 编译（4 TU + 测试） | `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol` | **RC=0 / 0 warning** |
| 3 | topic + 事件表测试 | `/tmp/evs_topic_test.cpp` | **43 passed, 0 failed**（比 §5.44 多 2 条断言） |
| 4 | **旧名必须被拒**（新增） | `ParseTopic("evs/v1/media/ack", 17, …)` | **false**；`*err` = `topic: 方向段只能是 cmd / report / evt，实际：ack` |
| 5 | 生成物稳定 | `gen_protocol.py --check` | **RC=0** |
| 6 | 全仓残留扫描 | `grep -rn '\<ack\>' src/comm/protocol/ scripts/protocol/` | 只剩**注释里的历史说明**（"2026-12-03 由 ack 改名"），无可执行引用 |

**新增/改动**：`media.json`（`transport.report` + notes）；`gen_protocol.py`（方向键列表 / 常量名映射 / 两条文案）；
`cmd_protocol.h`（`TopicDir::kReport`、`struct ReportBody`）；`cmd_protocol.cpp`（`ToString` / `ParseTopic` / 文案）；
生成物 2 个；文档 8 个（清单见 `WORKLOG.md` 同日第 4 条）。

**边界**：**不做别名兼容** —— 旧主题 `evs/v1/media/ack` 现在会被 `ParseTopic` 拒绝，这是有意为之
（两套写法并存 = 两个可写位置，正是 B26 那个 bug 的形态）。未入库、未进 CMake、未接总线；
`DESIGN_IPC` §6.1 的 UDP 帧头 `type=3` 注释同步改了，但**该帧头本身仍未实现**（与改名前的状态相同）。

**记录位置**：`WORKLOG.md` 2026-12-03 第 4 条；说明 → `src/comm/protocol/README.md` §4.1 / §6.8；
现状 → `HANDOFF.md` §1.2；`BUG_CASES.md` §2.26 与 `INTERVIEW.md` §4.31 同步措辞。
**未新增 bug 案例**：本项是**主动改名**，不是缺陷（细节按 §2.10 的 L-B 处理）。

### 5.46 L2 · 方向 → 表映射进真源：`transport.directions.{segment,table}` → `kMediaDirections[]`（2026-12-03）

**触发**：用户指出「`commands` 属于 `transport.cmd`，你却没有对应的映射或字段，别人一看只能靠猜」。
查证成立：`transport.cmd` 是裸字符串，与顶层 `commands[]` 之间**没有任何机器可校验的链接** ——
写成 `"command"`（少个 `s`）`--check` 照样是绿的；`report` 方向干脆没有表，只能靠 README 散文解释。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 生成物重生成 | `gen_protocol.py --in src/comm/protocol/media.json` | 更新 `media_protocol_gen.cpp`（`.h` 未变）；新增 `kMediaDirections[]` 3 项 |
| 2 | 编译（4 TU + 测试） | `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol` | **RC=0 / 0 warning** |
| 3 | topic + 事件表 + 方向表测试 | `/tmp/evs_topic_test.cpp` | **53 passed, 0 failed**（比 §5.45 多 10 条断言） |
| 4 | **运行时链路闭环**（新增） | `ParseTopic("evs/v1/media/report")` → `ToString(kReport)` → `FindMediaDirection()` → `->table` | `"commands"` —— 分发器可照此选表，不必 `switch` 硬编码 |
| 5 | 三个方向各自的表（新增） | `FindMediaDirection("cmd" / "report" / "evt")` | `commands` / `commands` / `events`；`kMediaDirectionsCount == 3` |
| 6 | 旧名与大小写（新增） | `FindMediaDirection("ack")` / `("CMD")` / `(NULL)` | 全部 `NULL`（改名不留别名；方向段大小写敏感） |
| 7 | 无死表（新增） | 遍历 `kMediaDirections[]` 收集 `table` | `commands` 与 `events` **都出现** |
| 8 | 生成物稳定 | `gen_protocol.py --check` | **RC=0**（"生成物已是最新（11 条命令）"） |
| 9 | **负向配置（新增 6 个）** | ① 缺 `evt` 方向 ② `table` 写 `command` ③ 两方向 `segment` 相同 ④ `events` 无方向引用（死表）⑤ 多一个 `stream` 方向 ⑥ `segment` 含 `/` | **全部 exit=2**，报错**精确到 json 路径**且一次列全 |

**新增/改动**：`media.json`（`transport` 改为 `directions{cmd,report,evt}.{segment,table}` +
`notes` 增一段说明）；`gen_protocol.py`（`DIRECTION_KEYS` / `MESSAGE_TABLES` 常量、
`validate_transport()` 重写、`gen_header` / `gen_source` / `gen_markdown` 三处输出方向表、
5 处 `tr[方向]` 改走 `tr["directions"][方向]["segment"]`）；生成物 2 个；测试 +10 条。

**为什么映射放方向侧**（README §4.1 / INTERVIEW §4.32）：同一条命令既走 `cmd`（请求）又出现在
`report`（结果回带），**标在消息上无法表达**；AsyncAPI 3.x 的 `operations.messages.$ref`、
OpenAPI 的 `requestBody`/`responses.$ref`、gRPC 的 `rpc` 都在**通道侧**引用消息类型。

**边界**：`MESSAGE_TABLES` 是生成器里的硬编码常量（加第三张表要人工确认，见 README §6 第 11 条）；
仍未入库、未进 CMake、未接总线。

**断言数口径说明**：§5.44 的 41 项、§5.45 的 43 项、本次 53 项都是**各自当时**的断言数
（`/tmp/evs_topic_test.cpp` 是持续追加的临时文件）。按本文末第 4 条，**旧记录不回头改**。

**记录位置**：`WORKLOG.md` 2026-12-03 第 5 条；说明 → `src/comm/protocol/README.md`
§4.1 / §6.8 + §6.11 / §10.7；现状 → `HANDOFF.md` §1.2；原理 → `INTERVIEW.md` §4.32。
**未新增 bug 案例**：本项是**主动补设计缺口**（用户指出的映射缺失），不是缺陷（按 §2.10 的 L-B 处理）。

### 5.47 L2 · 四方向四表：`reply`(/rpy) 与 `report`(/report) 拆分 + `replies[]` / `reports[]` 空表占位（2026-12-03）

**触发**：用户要求「`report` 的 table 要另建一张表」并「再加一张 `reply` 表（命令结果）」，同时为 `reply` 定 topic 段名。

**定案**（方向键 = 语义名，段名 = wire 上那一段，**两者分开**）：

| 方向键 | 段名 | 表 | 语义 |
| --- | --- | --- | --- |
| `cmd` | `cmd` | `commands` | 下行请求（一类消息一个编号） |
| `reply` | `rpy` | `replies`（空） | 命令结果：回带请求 `action`，体统一 `ReportBody`，不占独立编号 |
| `report` | `report` | `reports`（空） | 周期状态上报（heartbeat / stats 一类，成员未定） |
| `evt` | `evt` | `events` | 离散事件（跃变） |

**段名为什么是 `rpy` 而不是 `reply`**：`/reply` 与 `/report` 前缀几乎相同（日志/抓包会认错）；
`rpy` 与 `cmd` / `evt` 同为 3 字母。否掉的候选：`res`（视频项目里会读成 **resolution**）、
`rep` / `rpl` / `rsp`（与 `rpt` 只差一位，等于没区分）、`ack`（语义是"确认收到"）。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 生成物重生成 | `gen_protocol.py --in src/comm/protocol/media.json` | 更新 `.h` + `.cpp`；新增 `kMediaTopicReply = "evs/v1/media/rpy"`；`kMediaDirections[]` 3 → **4 项** |
| 2 | 编译（4 TU + 测试） | `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol` | **RC=0 / 0 warning**（`-Wswitch` 覆盖新增的 `TopicDir::kReply`） |
| 3 | topic + 事件 + 方向表测试 | `/tmp/evs_topic_test.cpp` | **62 passed, 0 failed**（比 §5.46 多 9 条） |
| 4 | 新方向常量与段名 | `kMediaTopicReply` / `ToString(kReply)` | `"evs/v1/media/rpy"` / `"rpy"` |
| 5 | **键 ≠ 段名**（新增） | `ParseTopic("evs/v1/media/reply")` / `FindMediaDirection("reply")` / `("rpy")` | 前两者**被拒 / NULL**，`rpy` 命中 —— 不允许两套写法并存 |
| 6 | 四表映射（改） | `FindMediaDirection("cmd"/"rpy"/"report"/"evt")` | `commands` / `replies` / `reports` / `events`；`kMediaDirectionsCount == 4` |
| 7 | 运行时链路闭环（改） | `ParseTopic("evs/v1/media/rpy")` → `ToString(kReply)` → `FindMediaDirection` → `->table` | `"replies"`；report 同理 → `"reports"` |
| 8 | 无死表（改） | 遍历 `kMediaDirections[]` 收集 `table` | **四张表都出现**（含两张空表） |
| 9 | 段名互不相同（新增） | 两两比较 `kMediaDirections[i].segment` | 无重复 |
| 10 | 生成物稳定 | `gen_protocol.py --check` | **RC=0**（"生成物已是最新（11 条命令）"） |
| 11 | **负向配置（新增 7 个）** | ① 缺 `reply` 方向 ② 多一个 `bogus` ③ `report.table` 写 `reportz` ④ `reply.segment` 与 `report` 撞 ⑤ `report` 改指 `commands`（`reports` 变死表）⑥ 删 `reports` 键但方向仍引用 ⑦ `replies` 写成对象而非数组 | **全部 exit=2**，报错**精确到 json 路径** |

**新增/改动**：`media.json`（`directions` 增 `reply`、`report.table` 改 `reports`、新增 `replies: []` / `reports: []`、
`notes` 增「四方向分工」与「与 events 的边界」）；`gen_protocol.py`（`DIRECTIONS` 元组把方向键与 topic 常量后缀**绑死在同一个元组**、
`DIRECTION_KEYS` / `DIRECTION_TOPIC_NAME` 由它派生、新增 `DIRECTION_NOTES` + 同步自检、`MESSAGE_TABLES` 扩到 4、
段重复的报错文案改从 `len(DIRECTION_KEYS)` 派生）；`cmd_protocol.h`（`TopicDir::kReply = 3` **追加在末尾**不重排旧值、
`ToString` 注释改为"返回段名"、`ReportBody` 注释说明它走 reply 方向）；`cmd_protocol.cpp`（`ToString` 加 `kReply` → `"rpy"`、
`ParseTopic` 加 `rpy` 分支、报错文案列**段名**而非方向键）；README §2 / §4.1 / §6.11 / §10.7；
`docs/design/DESIGN_IPC.md` §5.1；生成物 2 个；测试 +9 条。

**空表为什么合法**：`replies` 空是因为结果体**统一**（没有"每条命令一个结果定义"可登记）；`reports` 空是因为成员**未定**。
生成期把 `[]` 当"表存在"（在 `MESSAGE_TABLES` 里），所以「还没内容」与「表不存在」走两条不同路径 —— 后者报死表/指向不存在的表。
**故意不提前双写心跳**：让 `heartbeat` 同时留在 `events[]` 又进 `reports[]`，会造成同一秒往两个主题发同一条心跳（两份真源）。

**边界**：`evt.heartbeat`(0x01A3) / `evt.stats`(0x01A4) **仍在 `events` 表**，未迁进 `reports`
（用户「这个还没想好」）；判据（**跃变 → events / 周期快照 → reports**）已写进 `media.json` 的 `notes` 与
`DESIGN_IPC.md` §5.1，将来迁移按它执行、不靠记忆。仍未入库、未进 CMake、未接总线。

**记录位置**：`WORKLOG.md` 2026-12-03 第 6 条；说明 → `src/comm/protocol/README.md` §4.1 / §6.11 / §10.7；
设计 → `docs/design/DESIGN_IPC.md` §5.1。
**未新增 bug 案例**：主动扩展协议结构（L-C 设计变更），无"曾被误判方向"的成分，不满足 §2.10 的档案条件。

### 5.48 L2 · 删掉 `evt` / `events`：上行只留 `report` 一条通道（方向 4 → 3、表 4 → 3）（2026-12-03）

**触发**：用户「把 `evt` 和 `events` 去掉」，并在选项中选定「6 条成员**搬进 `reports[]`**，
保留编号 / qos / retain，topic 从 `/evt/<suffix>` 改成 `/report/<suffix>`」。

**定案**（三方向 ↔ 三表，严格 1:1）：

| 方向键 | 段名 | 表 | 语义 |
| --- | --- | --- | --- |
| `cmd` | `cmd` | `commands` | 下行请求（一类消息一个编号） |
| `reply` | `rpy` | `replies`（空） | 命令结果：回带请求 `action`，体统一 `ReportBody` |
| `report` | `report` | `reports`（**6 条**） | 上行**一条通道装全部上报**（事件 + 周期状态），每类带 `suffix` |

搬到 `reports[]` 的 6 条（编号 / `suffix` / `qos` / `retain` **全部不变**，只换主题段与助记符前缀）：

| 编号 | 旧 | 新 | topic 后缀 | QoS | retain |
| --- | --- | --- | --- | --- | --- |
| `0x01A0` | `evt.started` | `report.started` | `started` | 1 | 否 |
| `0x01A1` | `evt.stopped` | `report.stopped` | `stopped` | 1 | 否 |
| `0x01A2` | `evt.error` | `report.error` | `error` | 1 | 否 |
| `0x01A3` | `evt.heartbeat` | `report.heartbeat` | `heartbeat` | 0 | **是** |
| `0x01A4` | `evt.stats` | `report.stats` | `stats` | 0 | 否 |
| `0x01A5` | `evt.offline` | `report.offline` | `offline` | 1 | **是**（LWT） |

**为什么不是只摘掉方向、把 `events[]` 留着**：那样会出现「表叫 `reports`、类型叫 `EventSpec`、
枚举叫 `MediaEvent`」的两套写法并存 —— 正是本协议层反复修掉的那类漂移。所以**类型名一起改**：
`EventSpec`→`ReportSpec`（字段 `evt`→`id`）、`MediaEvent`→`MediaReport`、`kMediaEvents[]`→`kMediaReports[]`、
`kEvt*`→`kReport*`、`MediaEventTopic()`→`MediaReportTopic()`、`FindMediaEvent`/`ParseMediaEvent`/
`ValidateMediaEventTable`→`…Report…`、`FindEvent{,ByName,BySuffix}`/`ValidateEventTable`→`FindReport{,ByName,BySuffix}`/`ValidateReportTable`、
`kMediaTopicEvt` **删除**、`kMediaTopicEvtWildcard`→`kMediaTopicReportWildcard`、json 键
`event_segment`/`event_enum`/`event_array`→`report_segment`/`report_enum`/`report_array`。

**`TopicDir` 重排**（`kEvt` 删除）：`kCmd=0` / `kReply=1` / `kReport=2`。上一轮把 `kReply` 追加在末尾
是为了不扰动旧值，但删掉 `kEvt` 后中间会留一个空洞（`2` 没人用）—— 空洞比重新编号更难读。
`TopicDir` 不落 wire（topic 是字符串），重排安全。

**为什么合并**：原「跃变 vs 周期」的边界是**假设**而非契约（同一个 `started` 既是"变了一次"也是"当前状态"），
代价却是订阅方要订两条主题、分发器两套表结构 —— 而两套解析字段完全一样（`suffix`/`qos`/`retain`）。
合并后"按 suffix 过滤"能力一点没丢（`/report/error`、`/report/heartbeat` 照样能单独订阅）。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 生成物重生成 | `gen_protocol.py --in src/comm/protocol/media.json` | 更新 `.h` + `.cpp`；`kMediaTopicEvt` 消失、`kMediaTopicReportWildcard = "evs/v1/media/report/#"`；`kMediaDirections[]` 4 → **3 项** |
| 2 | 编译（4 TU + 测试） | `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol` | **RC=0 / 0 warning**（`-Wswitch` 覆盖删掉 `kEvt` 后的枚举） |
| 3 | topic + 上报表 + 方向表测试 | `/tmp/evs_topic_test.cpp` | **66 passed, 0 failed**（比 §5.47 多 4 条） |
| 4 | 上报表内容 | `FindMediaReport(0x01A3)` | `suffix="heartbeat"` / `retain=true` / `qos=0` |
| 5 | **topic 迁移**（新增） | `MediaReportTopic(0x01A3)` | `"evs/v1/media/report/heartbeat"`；未知编号 → `NULL` |
| 6 | **全表无 `/evt/` 残留**（新增） | 遍历 `kMediaReports[]` 取 `MediaReportTopic()` | 6 条全部含 `/report/`、无一条含 `/evt/` |
| 7 | **旧助记符被拒**（新增） | `ParseMediaReport("evt.stats")` | `false`（不留别名） |
| 8 | **旧方向段被拒**（新增） | `ParseTopic("evs/v1/media/evt/heartbeat")` / `FindMediaDirection("evt")` | 前者 `false`（报错列出 `cmd / rpy / report`），后者 `NULL` |
| 9 | 三表映射（改） | `FindMediaDirection("cmd"/"rpy"/"report")` | `commands` / `replies` / `reports`；`kMediaDirectionsCount == 3` |
| 10 | 运行时链路闭环 | `ParseTopic("evs/v1/media/report/heartbeat")` → `kReport` → `FindMediaDirection` → `reports`；末段 `heartbeat` → `FindReportBySuffix` → `0x01A3(retain=1)` | 全通 |
| 11 | 无死表 | 遍历 `kMediaDirections[]` 收集 `table` | 三张表都出现 |
| 12 | 上报表自检 | `ValidateMediaReportTable()` / `ValidateReportTable()` 5 个负例（qos=3 / 后缀含 `/` / 后缀重复 / 编号重复 / 编号 0） | 正例通过、5 负例**全部被拒** |
| 13 | 生成物稳定 | `gen_protocol.py --check` | **RC=0**（"生成物已是最新（11 条命令）"） |
| 14 | **负向配置（11 个）** | ① 缺 `report` 方向 ② 加 `evt` 方向 ③ `reports[0].id=0x0101`（撞命令） ④ 后缀含 `/` ⑤ `qos=3` ⑥ 删 `report_enum` ⑦ `report_segment.min>max` ⑧ **把 `events` 键加回** ⑨ **残留 `event_enum`** ⑩ **顶层塞一张未登记的 `extra_table`** | **全部 exit=2**，报错精确到 json 路径 |

**⚠ 本轮踩到的真坑（⑧）**：把 `events` 键加回 json 后，生成器**既不报错也不生成** ——
它只认 `MESSAGE_TABLES` 白名单里的表，白名单外的表被**静默忽略**，文件看着还有这张表、实际没接线。
这是"两套写法并存"最危险的一种（连报错都没有）。已补两条生成期检查：
顶层残留 `events` / `event_segment` / `event_enum` / `event_array` → 报错并给出新键名；
顶层出现"像消息表"的键（非空数组、成员是带 `id` 的对象）却没登记进 `MESSAGE_TABLES` → 报错。

**改动清单**：`media.json`（删 `evt` 方向与 `events[]`、`reports[]` 收 6 条、`event_*`→`report_*`、
`notes` 重写为「为什么把 evt 并进 report」）；`protocol_spec.h`（`EventSpec`→`ReportSpec` 等 6 个符号）；
`protocol_spec.cpp`（4 个函数实现 + 报错文言改"上报"）；`gen_protocol.py`（`DIRECTIONS`/`MESSAGE_TABLES`/
`DIRECTION_NOTES` 各减一项、`validate_events`→`validate_reports`、`gen_header`/`gen_source`/`gen_markdown`
三处模板、**新增两条旧键残留检查**）；`cmd_protocol.h`（`TopicDir` 删 `kEvt` 并重排、注释）；
`cmd_protocol.cpp`（`ToString` 删分支、`ParseTopic` 删 `evt` 分支、两处报错文案）；
`README.md` §2/§4.1/§4.3/§6.9/§6.10/§6.11/§8/§9/§10；`DESIGN_IPC.md` §5.1/§5.3/§5.4/§9；
`DESIGN_PROCESS_SPLIT.md` §0/§5.1/§2；`HANDOFF.md` §0；生成物 2 个；测试 +4 条、负例 +4 个。

**范围说明**：只改 **media** 段。`upgrade` / `comm` 的 `evt` 是各自组件 json 里的事（且都还没落
`transport` 段），本次**未动**；`DESIGN_IPC.md` §5.1 已注明"其它域仍按设计保留 evt、尚未实现"。
`upgrade_service.cpp` 里的局部变量 `kEvtTail` 与协议方向无关，按「不做范围外顺手改」保留。

**记录位置**：`WORKLOG.md` 2026-12-03 第 7 条；说明 → `src/comm/protocol/README.md` §4.1 / §4.3；
设计 → `docs/design/DESIGN_IPC.md` §5.1。
**bug 档案**：⑧ 的"静默忽略"有原理含量（生成器白名单 + 旧键残留 = 无声失效，曾被误判为"会报死表"），
已进 `BUG_CASES.md` B27（§2.27）与 `INTERVIEW.md` §4.33。

### 5.49 L2 · `evs_media` 接上命令通道：全局 CommManager + MQTT 订阅 `/media/cmd/#` → OsdNode 热更 → 回执 `/media/rpy`（2026-12-03）

**代码基线**：`rk3588` 工作树（本节测的就是后来那笔 `43383a2`（`feat(comm)`）的内容，2026-12-03 已入库并推送）。

**触发**：用户「在 media 启用一个全局 comm 对象，把 mqtt 的服务端启动，让 media 去订阅 cmd 里面的 topic」。
= 落地 `src/comm/protocol/README.md` §5 那条链路 + §7 的接线三步（此前一直是"下一轮不做"）。

**做了什么**（四件事，缺一件链路就不通）：

1. **协议层进构建**：`comm_api` 加 `protocol/{cmd_protocol,media_protocol,protocol_spec,media_protocol_gen}.cpp`
   + `PUBLIC` 暴露 `src/comm/protocol/`（上层写 `#include "cmd_protocol.h"`）
   + `PRIVATE` 加 `../common`（`json.hpp` 只在 .cpp 里用）。
2. **新模块 `src/main/media/media_command_bridge.{h,cpp}`**：建通道 / 收包入队 / 主循环解码分发 / 回执。
3. **`media_service.cpp` 接线**：`start_all()` 之后建 bridge（节点必须在跑）→ 主循环 `drain()`
   → 退出时 **先 `stop()` 再 `stop_all()`**（bridge 会碰 `OsdNode`，节点停了不能再用）。
4. **配置**：不新增配置文件（不动 `NodeConfigManager`），只用三个环境变量 ——
   `EVS_MQTT_HOST`（默认 `127.0.0.1`）/ `EVS_MQTT_PORT`（默认 `1883`）/ `EVS_MEDIA_COMM=0`（整体关闭）。

**链路的每个决定**：

| 环节 | 做法 | 为什么 |
| --- | --- | --- |
| 收包回调 | **只拷 payload 入队**（上限 64 条，满了丢最旧的并计数） | 回调跑在接收线程、每对象只有一条；在里面解 JSON + 改 OSD 会同时拖慢收包和热更（`README` §5 第 1 条） |
| 解码位置 | 主循环 `drain()` | 脱离接收线程；队列天然是背压边界，broker 灌爆不会无界吃内存 |
| `role` | `CommRole::kServer` | 对 MQTT 它**不是 broker**（broker 是独立进程），只是"被动接收命令的一端"。两个 topic 都显式给，所以 kServer/kClient 运行行为一致，选它是为了日志读起来符合拓扑 |
| 订阅主题 | `cmd::kMediaTopicCmdWildcard` | 取生成常量，不手写字符串（topic 的组件段与 `component` 同源，手写必漂） |
| 回执主题 | `cfg.topic_pub = cmd::kMediaTopicReply` | `SendText` 发的是 `pub_topic`；顺带避开"通配符不能当发布主题" |
| QoS | 发布 `1` / 订阅固定 `0` | 回执要 at-least-once；订阅 QoS0 是库的既有约定（避免 broker 不支持时失败） |
| 校验顺序 | `ParseTopic` → `Decode(JsonWire)` → **`CheckTopicComponent`** → `DecodeMediaCommand` | 交叉自检放在参数校验**之前**：否则"主题 media、头 comm"的信封会被当合法命令执行（跨进程越权） |
| 节点查找 | `channel` 精确匹配 + `dynamic_cast<OsdNode*>`，`0xFFFF` = 全部 | 按类型而不是节点名：命名是配置里的事，改名不该让分发失效 |
| 动作型命令 | `IsPatchParam()==false` → `hot_dump()`（**只进日志**）/ `hot_save_now()` | dump 很容易超 4 KB 单条上限（protocol/README §6 第 7 条），塞进回执就是埋雷 |
| 重连 | `drain()` 里做启动期退避（1→2→4→…→30 s 封顶） | **`Start()` 失败 = 接收线程没起 = 库内 `ReceiveLoop` 的重连永远跑不到**（`BUG_CASES` B19 的教训，这次直接按它写） |

**验证**（板端实跑，broker = `install/rk3588/sbin/mosquitto -c config/mosquitto.conf`）：

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 构建 | `cmake --build out --target evs_media -j8` | **RC=0**，0 warning（协议层 4 TU + bridge 一并编进 `libcomm_api.so`） |
| 2 | 协议符号进库 | `nm -D out/lib/libcomm_api.so \| grep -c …` | 4 个命中（`DecodeMediaCommand` / `FindMediaParam` / `EncodeResultJson` / `ValidateMediaReportTable`） |
| 3 | **库边界未被破** | `readelf -d out/lib/libcomm_api.so \| grep NEEDED` | 只有 `libmosquitto / libstdc++ / libgcc_s / libc / ld` —— **无 MPP / FFmpeg / ZLM / rga / pipeline**（T8 断言的口径没变） |
| 4 | 启动 | `./bin/evs_media ../config/node.json` | `[media/comm] 命令通道已启动: 订阅 evs/v1/media/cmd/# → 回执发 evs/v1/media/rpy（broker 127.0.0.1:1883）` |
| 5 | 端到端（改颜色） | pub `osd.color` ch0 `#FF0000` seq=7 | `[osd0] 热更: patch {"elements":[{"color":"#FF0000","select":{"type":"text"}}]}` → `1/1 个 osd 节点，ok`；回执 `{"action":258,…,"code":"ok","dirty":true,"seq":7}` |
| 6 | 值校验 | pub `osd.enable` **不带 value** | `bad_value`，原文 `value: osd.enable 必须是 true / false，当前类型是 none`；**有回执**（信封解出来了） |
| 7 | `channel=all` 展开 | pub `osd.enable` `value:true`（channel 缺省） | `osd.enable ch=all → 2/2 个 osd 节点，ok` —— 当前配置只有 ch0/ch1 有 osd，ch2/ch3 没有，**没有多算** |
| 8 | 不存在的通道 | pub `osd.enable` `channel:7` | `no_channel`，原文 `没有 channel=7 的 osd 节点` |
| 9 | **跨进程越权** | pub topic `…/media/cmd` + 头 `component:"comm"` + `action:0x0101` | `丢弃（信封解码失败: bad_target）: action: 0x0101 属于 media，而 component=comm`，**不回执**（信封都没解出来，没有 `seq` 可关联） |
| 10 | 主题与头不一致 | 同上（等价路径） | `CheckTopicComponent` 拦下并打印 `topic: … 的组件段是 …，而信封头 component=…` |
| 11 | 动作型命令 | pub `osd.query` ch0 seq=13 | `[media/comm] osd0 当前参数: {…}` 进日志；回执**只有** `code=ok`，**不含 dump** |
| 12 | cmd 方向带多余后缀 | pub 到 `evs/v1/media/cmd/whatever` | 照常处理（cmd 方向没有 suffix 语义，第 5 段被忽略）—— 与 `ParseTopic` 只取第 3/4 段一致 |
| 13 | **运行期掉线**（库内重连） | `kill` broker → 6 s 后重启 → pub seq=21 ch1 | 进程不退出，命令恢复：`osd.color ch=1 → 1/1，ok`，回执 `seq=21` 收到 |
| 14 | **启动期 broker 不在**（进程层退避） | 先起 media、后起 broker | 日志 `通道已建但连不上 broker（… Connection refused …）→ 主循环按 reconnect_delay_ms 指数退避重试；视频链路不受影响`；退避实测 **2000 → 4000 → 8000 → 16000 → 30000 ms**；broker 起来后 `[media/comm] 重连成功，命令通道恢复（订阅 evs/v1/media/cmd/#）` → pub seq=31 `osd.crosshair.size` 成功 |
| 15 | 有序退出 | `kill -INT` | `[main] 收到退出信号` → `[media/comm] 命令通道已停止（media-cmd）` → `[main] FreeMem 完成，进程正常退出`（退出码 0） |
| 16 | 关闭开关 | `EVS_MEDIA_COMM=0` | `命令通道已按 EVS_MEDIA_COMM=0 关闭（视频链路不受影响）`，不建通道 |
| 17 | 热更回写没被破坏 | 测试后 `git status config/osd.json` | 会 `M`（dirty → `stop()` 自动回写，S6 的既有行为）；**测试完已从备份恢复**，工作树干净 |

**改动清单**：`src/comm/CMakeLists.txt`（+4 源文件、+2 include 路径）；新增
`src/main/media/media_command_bridge.{h,cpp}`（约 420 行）；`src/main/media/media_service.cpp`（include + §4.1 建通道 + 主循环 `drain()` + 退出先 `stop()`）；`src/main/media/CMakeLists.txt`（+1 源文件、注释改成已接线）；文档 `src/comm/README.md` §1/§9、`src/comm/protocol/README.md` §5/§7。

**范围说明**：这一轮只做 **media 收 cmd**。`report` 上报（心跳 / 统计）**仍未实现** —— `MediaReportTopic` 等表齐全但没有发布路径；
`evs_comm` 仍是"收包只打印"，没有转发/分发；`evs_upgrade` 未动。三者的缺口见 `src/comm/protocol/README.md` §6 第 9 条。

**一个必须说明的取舍**：bridge 的配置走**环境变量**而不是 `config/node.json`。
理由是加 `global.comm` 段要改 `NodeConfigManager` + `GlobalDesc` + 其单测，属于另一个任务（T2 的范围），
而 media 只需要知道 broker 地址和"要不要开"。坏处是 systemd 里要写 `Environment=`（`docs/ops/COMMANDS.md` §12 已有 unit 样板）。


### 5.50 2026-12-03 `seq=0` = 不要求回执（代码对齐已声明的语义）

**代码基线**：`rk3588` 工作树 → 已入库 `43383a2`（`feat(comm)`，与 §5.49 同一笔）。

**背景**：`Envelope::seq` 的注释（`src/comm/protocol/cmd_protocol.h:108`）与 `src/comm/protocol/README.md:230`
都写"`seq` 可选（0 = 不要求关联回执）"，但 `media_command_bridge.cpp` 的 `send_result` **无条件**发回执 ——
语义没落地。后果：不带 `seq` 的命令也会回一条**不含 `seq` 字段**的回执（`EncodeResultJson` 里的
`if (res.hdr.seq != 0)`），订阅方拿到无法关联，纯噪声。

**改动**（1 个文件，`src/main/media/media_command_bridge.cpp`）：`send_result` 开头加短路 +
一行跳过日志。回执唯一出口就是 `send_result`（3 个调用点：解码失败 / `no_channel` / 正常结果），改一处全覆盖。

**验证**（板端实跑：`install/rk3588/sbin/mosquitto -c config/mosquitto.conf` + `out/bin/evs_media ../config/node.json`
+ `mosquitto_sub -t evs/v1/media/rpy -v`）：

| # | 项 | 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 构建 | `make media` | **RC=0**，0 warning（只重编 bridge 1 TU + link） |
| 2 | 带 `seq` | pub `osd.color` ch0 `#00FF00` **seq=77** | 收到 1 条回执 `{"action":258,"component":"media","msg":{"channel":0,"code":"ok","dirty":true,"ok":true},"seq":77,"v":1}`；日志 `回执 → evs/v1/media/rpy  code=ok seq=77` |
| 3 | 不带 `seq` | pub `osd.color` ch0 `#0000FF`（**无 seq**） | **命令照常生效**：`[osd0] 热更: patch {"elements":[{"color":"#0000FF",…}]} → 生效元素=1/3`；**回执 0 条**；日志 `seq=0（不要求回执）→ 不回执，code=ok` |
| 4 | 回执总条数 | `grep -c 'evs/v1/media/rpy' /tmp/v_rpy.log` | **1**（只有带 seq 的那条） |
| 5 | 测试副作用 | `git status config/osd.json` | 热更在 `stop()` 时自动回写导致 `M`（S6 既有行为）；**已 `git checkout -- config/osd.json` 恢复**，工作树 clean |
| 6 | 收尾 | `pgrep -f 'out/bin/evs_media\|mosquitto -c config'` | `none`（无残留） |

**行为变化（对调用方，重要）**：想收回执**必须**带 `seq >= 1`。之前"不带 seq 也能收到一条无关联号回执"的用法不再成立。

**文档**：本条不需要改任何协议文档 —— `protocol/README.md:230` 与 `Envelope` 注释本来就写的这个语义，本轮是**代码追上文档**。

**★ 2026-12-03 更正（同一工作树，第九条）**：上面这句判断错了一半 —— 代码确实追上了声明，
但**调用方契约变了**（"发出去总能收到一条回执"不再成立），这必须写到读文档的人看得见的地方。已补：
`src/comm/protocol/README.md` 新增 **§5.1 回执与 seq** + §6 第 12 条（"别用有没有回执判断送达"）、
`src/comm/README.md` §9 第 1 / 9 条、`config/README.md` §13（环境变量 + 手工 `mosquitto_pub` 样例）、
`HANDOFF.md` §0 / §1.8 / §1.9 / 附录 B、`STATUS.md` §1 / §3、根 `README.md`、`BUG_CASES.md` B28、
`INTERVIEW.md` §4.34。教训与 B28「为什么难发现」一致：**语义写在注释里 ≠ 契约被实现 ≠ 契约被别人知道**，
三段要各自落地。另：`send_result` 是 `on_payload` 里的**局部 lambda**（`media_command_bridge.cpp:268`，
短路在 `:273`），不是成员函数 —— 早期文档写成 `CommandBridge::send_result()` 的说法已在本轮修正。





### 5.51 L2 · 升级运行时 M0–M2（组件闭包布局 + 解包/校验/晋升/清理 + 多服务事务 + FreeType 剥离）（2026-12-04）

**代码基线**：`rk3588` 工作树（未入库；起点 = 校准点 `7ec5320`）。

**范围**：`scripts/deploy/install.sh`（新增 `layout` 动作 + `@@EVS_APP@@`）、
三个业务 unit + `evs-rollback.service` 的 `ExecStart`/`LD_LIBRARY_PATH`、
`src/upgrade/{proc_util,service_control,slot_manager,health_check}`、
`src/main/upgrade/upgrade_service.cpp`、`config/upgrade.json` 的 `services` 段、
`src/common/CMakeLists.txt`（拆 `osd_api`）、`src/pipeline/CMakeLists.txt`、
`scripts/tests/{t7_upgrade.cpp,run_t7_upgrade.sh,run_t8_deps.sh}`。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 全量构建 | `cmake --build out -j8` | **RC=0**，无 error / 无 warning；新增 `out/lib/libosd_api.so` |
| 2 | T7 单元+CLI | `./scripts/tests/run_t7_upgrade.sh` | **171 项 [PASS]，0 FAIL**（`rc=0`） |
| 3 | T8 依赖守卫 | `./scripts/tests/run_t8_deps.sh` | **17 项 PASS / 0 FAIL / 0 SKIP**（新增 13b/14/15/16） |
| 4 | T9 OSD | `./scripts/tests/run_t9_osd.sh` | **ALL PASS**（`test_osd` 重链到 `osd_api` 后无回归） |
| 5 | 闭包布局 | `scripts/deploy/install.sh layout --install-root /tmp/evs_layout --version 1.0.0` | media 26M（8 .so）/ comm 12M（2）/ upgrade 21M（3）= **59M**；`current`、`previous` 均 → `releases/1.0.0` |
| 6 | 闭包自洽 | `LD_LIBRARY_PATH=<闭包>/lib:install/rk3588/lib ldd …/bin/evs_{media,comm,upgrade}` | 三者 **均无 `not found`**；`…/evs_upgrade --help` 正常打印用法 |
| 7 | 渲染 + verify | `scripts/deploy/install.sh install --dry-run --install-root /tmp/evs_layout --data-dir /tmp/evs_data` | 6 个 unit 渲染成功；`ExecStart=/tmp/evs_layout/current/{media,comm,upgrade}/bin/evs_*`；`systemd-analyze verify` 无 `[verify]` 错误行（仅 1 行与本项目无关噪音） |
| 8 | FreeType 剥离 | `readelf -d out/lib/libcommon_api.so \| grep NEEDED` | 只剩 `libstdc++ / libgcc_s / libc / ld-linux`（**无 libfreetype**）；`libosd_api.so` 有 `libfreetype.so.6` |
| 9 | 进程级 | `ldd out/bin/evs_comm \| grep -c freetype` / 同 upgrade | **0 / 0**（拆分前为 1 / 1） |
| 10 | 停起顺序与反补 | T7 的 7c（**假 systemctl 脚本**记录 argv，不碰真实 unit） | 停服逆序（comm→media）、起服正序（media→comm）、`StopAll` 中途失败自动起回已停的、`StartAll` 中途失败自动停回 |
| 11 | 解包/校验 | T7 的 7b（真打两层 `tar.gz`：外层 manifest + 内层 `payload.tar.gz`） | 两跳解包成功且内层包被删；版本号非三段 / 包缺失 → `E_APPLY`；sha 不符 → `E_HASH`；清单外文件 → `E_SCHEMA`；`mode 0755` 被纠正 |
| 12 | 清理 | T7 的 7b（`1.4.1/1.4.2/1.4.3` + `keep_versions=2`） | 最老版本被删，`current`/`previous` 保留 |
| 13 | dry-run 诚实性 | `run_t7_upgrade.sh` 的 CLI 段 | `--apply --dry-run` **exit=0** 且输出 `[dry-run] 计划` + `均未执行`（旧断言"必须停在解包桩 E_NOTIMPL"已随实现补齐而改写） |
| 14 | 收尾 | `pgrep -f 'out/bin/evs_'` | 空（本轮**未启动**任何业务进程，`/tmp/evs_layout`、`/tmp/evs_data` 为临时目录） |

**未验证（明确不做声称）**：
- 真实 `/opt/edgevision` 安装（`sudo` 需密码，`/opt` 属 root）：只用 `--install-root /tmp/...` 验证布局与渲染。
- 真机整包升级的 ACTIVATING 全流程（需要停真实 `evs_media`/`evs_comm`，会打断用户正在跑的进程；
  停起逻辑用假 `systemctl` 覆盖，顺序与反补已断言）。
- `ffprobe` 帧率判据（本机无 ffprobe 在 PATH，且没有可拉的 RTSP 源；`CheckFps` 的失败路径已断言，
  成功路径待板端接真实流验证）。
- 单组件升级（M3）与 `abi_stamp` 门禁：本轮**尚未实现**，由 §5.52 补齐。

---

### 5.52 L2 · 升级运行时 M3：单组件升级（硬链接组合 release）+ `abi_stamp` ABI 门禁 + `E_DEPS` 闭包检查（2026-12-04）

**代码基线**：`rk3588` 工作树（未入库；起点 = 校准点 `43383a2`）。

**范围**：新增 `src/upgrade/{elf_abi,abi_stamp}.{h,cpp}`；`slot_manager` 新增
`PromoteComponentStaged` / `CheckClosure` / `CheckAbiRequirements` / `CheckOwnAbiStamp` / `HardLinkTree`；
`manifest` 新增 `kind` / `component` / `proto_ver` / `abi_stamp` / `requires[]`；
`upgrade_service.cpp` 新增 `--gen-abi-stamp=<dir>` 一次性动作与 activing 前的两道门禁；
`config/upgrade.json` 新增 `components` / `own_lib_prefixes` / `platform_lib_dirs` / `abi.require_stamp`；
`scripts/deploy/install.sh` 的 `layout` 现在给每个组件写 `abi.json`；
`scripts/tests/t7_upgrade.cpp` 新增第 10–13 段。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 构建 | `cmake --build out --target test_upgrade evs_upgrade -j8` | **RC=0**，无 error / 无 warning |
| 2 | T7 单元+CLI | `./scripts/tests/run_t7_upgrade.sh` | **247 项 [PASS]，0 FAIL**（`rc=0`；M0–M2 为 171 项，+76 = 第 10–13 段） |
| 3 | T8 依赖守卫 | `./scripts/tests/run_t8_deps.sh` | **17 项 PASS / 0 FAIL / 0 SKIP**（新增库不改变既有边界） |
| 4 | T9 OSD | `./scripts/tests/run_t9_osd.sh` | **ALL PASS**（零回归） |
| 5 | ELF 只读解析 | T7 第 10 段（真 `out/lib/libdecoder.so`） | `DT_NEEDED` 同时读到自研库 `libframe_pool_api.so` 与系统库；导出 **293** 个符号，两次读取完全一致（顺序稳定 → 戳可复现）；文本冒充 `.so` → `false` + 说明（不静默返回空依赖） |
| 6 | ABI 戳 | T7 第 11 段 | 同内容两次同戳；`proto_ver` 变 → 戳变；改一个公开头字段（符号不变）→ **戳仍变**（只比符号会漏的那类破坏）；假 `.so` 计入 `non_elf=1` 且戳变；`abi.json` 往返一致，缺 `stamp` / 语法错 / 组件名为空 → 拒 |
| 7 | 组合式 release | T7 第 12 段（`1.0.0` → 只有 comm 的 `1.0.1` 组件包） | 组件名不在 `components` 列表 → `E_SCHEMA`；晋升后 `comm` 来自包、`media` 从 `1.0.0` **硬链接**（`stat` 同 `st_ino`/`st_dev`，`lstat` 是普通文件不是符号链接）；**删掉 `1.0.0` 后 `1.0.1` 里的 `media` 内容仍完整可读**（符号链接实现会悬空）；`version.json` 记到每组件来源（`package` / `hardlink`） |
| 8 | `E_DEPS` 闭包 | T7 第 13 段（media 提供 `libframe_pool_api.so`，comm 的 `libdecoder.so` 依赖它） | 完整 → 通过；删掉提供方 → `E_DEPS` 且 `err` 指名缺的库；库放进 `platform_lib_dirs` → 通过（第三方/基线库不由组件闭包提供）；release 不存在 → 明确报错（不是"闭包完整"）；两个非 ELF 脚本被跳过（不算检查失败） |
| 9 | `E_ABI` 门禁 | T7 第 13 段 | `requires` 戳与设备一致 → 通过；戳不符 → `E_ABI`；缺 `abi.json` + `require_stamp=false` → 放行（没法比就明说）；+`require_stamp=true` → `E_ABI`；包内组件戳与清单声明不一致 → `E_ABI`；整包（无 `component`）→ 自身戳检查直接跳过；**没有 previous 时多组件包被拒（`E_APPLY`，提示"首装必须整包"），单组件系统首装放行** |
| 10 | 发布侧生成 `abi.json` | `./out/bin/evs_upgrade --gen-abi-stamp=/tmp/m3_gen --component=comm --proto-ver=2 --headers=src/comm/protocol` | `rc=0`；`stamp=1b9211…b605`；同参数再跑 → **同戳**；`--proto-ver=3` → `2220fe…d6b2`（变）；目录不存在 → **`rc=2`** + `写 abi.json 失败: … No such file or directory`（不假成功） |
| 11 | 布局落 `abi.json` | `scripts/deploy/install.sh layout --install-root /tmp/evs_layout --version 9.9.9` | 三个组件各出 `abi.json`（media `77e91a…` / comm `4d8cd7…` / upgrade `cea732…`，`libs` = 8/2/3、`non_elf=0`）；dry-run 也会打印"将写 `abi.json`（ABI 戳：<headers> <proto_ver>）"；总计 **61 MB**（M0–M2 记录为 59 MB，差异来自本轮重编） |
| 12 | 收尾 | `pgrep -f 'out/bin/evs_'` | 空（本轮**未启动**任何业务进程；`/tmp/evs_layout`、`/tmp/m3_gen` 为临时目录） |

**本轮修掉的一个真问题**（详见 BUG_CASES §2.31）：`PromoteComponentStaged` 先 `rename` 掉
`.staging/<ver>`（同名消耗），**之后**才校验 previous 里其余组件是否齐全 —— 失败回退时暂存内容
已经找不回来，现场表现是"同一个包重试一次反而报暂存目录不存在"。已把全部前置条件前移到动盘之前，
T7 第 13 段第 9 项（单组件系统首装放行）就是这个 bug 的回归断言。

**未验证（明确不做声称）**：
- 板端真机单组件升级全流程（要停真实 `evs_media`/`evs_comm` 并换真实 release 目录，会打断用户进程；
  逻辑用临时目录 + 假 `systemctl` 覆盖）。
- `require_stamp=true` 在**存量布局**（还没有 `abi.json` 的出厂版本）上的迁移：需要重新 `layout` 一次，
  线上设备何时打开开关是发布策略问题，未实测。
- 跨机戳一致性（发布机 x86 算戳、板端 aarch64 验戳）：本机只有 aarch64，两个平台都没同时跑过。

### 5.53 L2 · 升级运行时：远程 MQTT 命令通道实测 + 修 B32（`check` 后卡在 `CHECKING` / 云端收不到终态）（2026-12-04）

**代码基线**：`rk3588` 工作树（未入库；承接 5.52 的 M3）。

**起因**：要回答"从远程通信怎么升级"，于是用**真命令**跑了一遍命令通道（不是 CLI），
撞出 B32：`check` 之后设备永久 `CHECKING`，后续命令（含 `apply`）全被 `E_BUSY` 拒，
且云端只收到 `progress(checking)`、没有终态事件。

**改动**：`src/main/upgrade/upgrade_service.cpp::Session::HandleCommand()`
① `check` 成功后补发 `evt/done`（只在"发现新版本"分支，避免与 `DoCheck` 内部的 up-to-date `done` 重复）
+ 审计 `check/found`；② `check` / `download` 结束后把 `phase` 收回 `kIdle` 并落盘。
`DoCheck` / `DoApply` 语义未改。

**复现 / 验证脚本**（临时目录，不入库）：`/tmp/demo_remote_full.sh`
—— `/tmp/m3_remote_demo2` 自建 `install_root`（`current`/`previous` → `1.0.0`）、
自签 Ed25519 清单、真打一个 `evs-app-1.4.2-rk3588.tar.gz`、
`install/rk3588/sbin/mosquitto -p 1885` 起独立 broker、`services.systemctl_bin=/bin/true`
（不碰真实 systemd 单元）、`health.rtsp_url=rtsp://127.0.0.1:1/ch0`（故意让健康检查失败）。

| # | 项 | 命令 / 方式 | 结果 |
| --- | --- | --- | --- |
| 1 | 构建 | `cmake --build out --target evs_upgrade test_upgrade -j8` | **RC=0**，**0 warning / 0 error** |
| 2 | T7 回归 | `./scripts/tests/run_t7_upgrade.sh` | **247 项 [PASS]，0 FAIL**（`rc=0`，与 5.52 持平，无回归） |
| 3 | 远程 `check` | `mosquitto_pub -t evs/v1/upgrade/cmd/check -m '{"action":"check"}'` | 进程侧：`阶段 IDLE → CHECKING` → `清单验签通过` → `发现新版本 1.4.2`；云端 `evt/#` 收到 `progress(checking)` **+ `done {"to":"1.4.2"}`**（修复前只有 progress） |
| 4 | 连发第二条 `check` | 同上，隔 2 s | **被接受**（修复前：`已有升级在进行（CHECKING），拒绝 check` + `evt/failed {"code":"E_BUSY"}`）；本次 `E_BUSY` 计数 = **0** |
| 5 | 远程 `apply` 全链 | `mosquitto_pub -t evs/v1/upgrade/cmd/apply -m '{"action":"apply"}'` | `CHECKING → DOWNLOADING → VERIFYING → STAGING → ACTIVATING → HEALTH_CHECKING`；`包体校验通过（192 字节, sha256=51133348…）`；`暂存区已晋升到 …/releases/1.4.2`；`门禁通过：ABI 戳一致、依赖闭包完整`；`已停服务: 2 个（逆序）`；`current → 1.4.2（previous 保留 1.0.0）` |
| 6 | 健康检查失败 → 自动回滚 | 同上（`rtsp://127.0.0.1:1` 故意不可达） | `健康检查: TCP 127.0.0.1:1 不可达` → `HEALTH_CHECKING → ROLLING_BACK` → `回滚完成：current → 1.0.0（原因 unhealthy）`；云端收到 `evt/failed {"code":"E_HEALTH","rolled_back":true}`；现场 `current → releases/1.0.0`、`previous → releases/1.0.0`，`releases/` 留 `1.0.0` + `1.4.2` |
| 7 | 主题兜底路由 | `-t evs/v1/upgrade/cmd/check -m '{}'`（payload 无 `action`） | 按主题最后一段路由成 `check`（DESIGN §9.1 的主题语义可用） |
| 8 | 非法命令 | `-t evs/v1/upgrade/cmd/reboot -m '{}'` | `丢弃未知命令 'reboot'（topic=evs/v1/upgrade/cmd/reboot）`，不进队列、不影响状态机 |
| 9 | 收尾 | `kill` + `pgrep` | `evs_upgrade: none` / `broker: none` / 子进程 `none`；临时目录 `/tmp/m3_remote_demo*` 未入库 |

**未验证（明确不做声称）**：
- 真实 systemd 单元 + 真实 `evs_media`/`evs_comm` 的停起（本轮用 `/bin/true` 替身，避免打断用户进程）；
- 健康检查**成功**并走到 `COMMITTED` 的远程全链（要有真 RTSP 流且 ≥`min_fps`；本轮只验证到
  "不健康 → 自动回滚"这条分支，COMMITTED 分支由 T7 覆盖）；
- 公网/跨机 broker（本轮 broker 与客户端都在本机回环）。

### 5.54 L2 · 升级包样例 + 一键演练脚本（`src/upgrade/examples/`：造包 / 沙箱全量 / 沙箱单进程 / MQTT 远程）（2026-12-04）

**代码基线**：`rk3588` 工作树（未入库；承接 5.52 / 5.53）。**目标**：让"造包 → 升级"
这件事换台机器也能复现，而不是靠临时脚本口述。

**新增**：`src/upgrade/examples/{build_packages.sh,run_upgrade.sh,README.md,.gitignore}` +
`examples/tools/{manifest.py,requires.py,render_config.py}` +
`examples/payloads/README.md`（生成物全部 `git` 忽略）。

| # | 项目 | 命令 | 结果 |
| --- | --- | --- | --- |
| 1 | 造包 | `examples/build_packages.sh --version 1.0.0` | rc=0；`full` 22 文件 / 19,841,326 B，`media` 11 / 8,793,880，`comm` 5 / 3,603,748，`upgrade` 6 / 7,446,327；四份包各自 `manifest.json` + `manifest.sig`，签名用公钥自检全过；`abi_stamp`/`requires` 从 `layout` 生成的 `abi.json` 取 |
| 2 | 清单结构 | `head/tail payloads/dist/1.0.0/*/manifest.json` | `schema=1`、`target{hw,abi,min_from=0.0.0}`、`files[]` 逐文件 `sha256`+`mode`（`0755`/`0644`）、`payload_sha256`/`size_bytes` 指 tar.gz；`comm` 包 `kind=component`、`component=comm`、`abi_stamp=4d8cd78c…`、`requires=[media,upgrade]` 两条真实戳 |
| 3 | 沙箱初始化 + status | `examples/run_upgrade.sh status` | rc=0；自动 `install.sh layout --version 0.9.0` 铺基线，`current/previous → 0.9.0`；渲染配置后 `base_url=file://…/dist/1.0.0/full/`、`systemctl=/bin/true`、`protocol=none` |
| 4 | 全量升级（沙箱） | `examples/run_upgrade.sh full` | rc=0；`IDLE→CHECKING→DOWNLOADING→VERIFYING→STAGING→ACTIVATING→HEALTH_CHECKING→ROLLING_BACK`；`包体校验通过（19841326 字节）`、`门禁通过：ABI 戳一致、依赖闭包完整`、`current → 1.0.0（previous 保留 0.9.0）`、`回滚完成：current → 0.9.0` |
| 5 | 单进程升级（沙箱） | `rm -rf payloads/sandbox && examples/run_upgrade.sh single comm` | rc=0；`形态=component 组件=comm proto_ver=0 requires=2`、`ABI 预检通过：2 条依赖与 current(0.9.0) 一致`、`组件 'comm' 已晋升到 releases/1.0.0（其余组件从 0.9.0 硬链接组合）`、`requires 2 条已比对`、切链后健康失败 → 自动回滚 |
| 6 | `check` / `rollback` | `run_upgrade.sh check` / `run_upgrade.sh rollback` | `check` rc=0（`发现新版本 1.0.0：0.9.0 → 1.0.0，22 个文件`）；`rollback` rc=0（`回滚完成：current → 0.9.0（原因 examples）`） |
| 7 | MQTT 远程（脚本模式） | broker `install/rk3588/sbin/mosquitto -c /tmp/ex_mq.conf`（127.0.0.1:18830）+ 沙箱 daemon（`base_url=http://127.0.0.1:8099/1.0.0/full/`）→ `run_upgrade.sh full --mode mqtt --mqtt 127.0.0.1:18830 --serve-port 8099` | 收到全阶段 `evt/progress` + 终态 `evt/failed {"code":"E_HEALTH","rolled_back":true}`；脚本正确判定失败（rc=2）并打印设备事件；`http` 发布端 `curl` 自检 200 |
| 8 | 收尾 | `pgrep -af 'evs_upgrade …/sandbox' / 'mosquitto -c /tmp/ex_mq.conf' / 'http.server 8099'` | 三者均 `no … left`（脚本 `trap` + 测试脚本显式 kill 生效） |

**顺手修的工具坑（非产品代码）**：板端 `mosquitto_pub/sub` 在 `install/<平台>/bin`，`libmosquitto.so.1`
在 `../lib` 且不在系统 ld 缓存 → 脚本自动补 `LD_LIBRARY_PATH`，否则报
`libmosquitto.so.1: cannot open shared object file`（本轮实测）。

**未验证（明确不做声称）**：
- 沙箱走到 `COMMITTED`（需要真 RTSP 流 + `ffprobe` 抓到 ≥`min_fps`；本轮只到"不健康 → 自动回滚"，
  `COMMITTED` 分支仍由 T7 覆盖）；
- 真实 systemd 停起 + 真实 `evs_media`/`evs_comm`（沙箱用 `/bin/true` 替身）；
- 跨机（发布机 ↔ 板端）与跨架构升级；`--mode real` 未在真机执行。

### 5.55 L2 · examples 两个脚本「缺产物自动补编」（补 5.54 的第一屏环境门槛）（2026-12-04）

**触发**：用户实跑 `run_upgrade.sh full` → `[run][FAIL] 缺 …/out/bin/evs_upgrade`。
根因不是脚本写错，而是 `out/` 在 `.gitignore` 里（构建产物），新克隆/新机器上必然为空；
`build_packages.sh` 同理（`install.sh layout` 从 `out/bin` 拷二进制 + 算库闭包）。
**示例脚本把成本丢给使用者**，这一层要自己接。

**改动**：两个脚本各加一个前置函数 + `--no-build` 开关：

| 脚本 | 缺什么 | 自动执行 | 日志 |
| --- | --- | --- | --- |
| `run_upgrade.sh`（`ensure_upgrade_bin`） | `out/bin/evs_upgrade` | `make -C <root> upgrade` | `examples/payloads/build.log` |
| `build_packages.sh`（`ensure_bins`） | `out/bin/evs_{media,comm,upgrade}` | `make -C <root> media comm upgrade` | 同上 |

两处都**只编 CMake target、不改 `EVS_PROCESS`**（不用 `make proc`，否则会把用户
`make proc PROC=media` 的选择改回 `all`，属于"顺手改了别人的设置"）。

| # | 用例 | 命令 | 结果 |
| --- | --- | --- | --- |
| 1 | 语法 | `bash -n run_upgrade.sh build_packages.sh` | OK |
| 2 | 缺 `evs_upgrade` → 自动编 | `mv out/bin/evs_upgrade /tmp/evs_upgrade.bak` → `run_upgrade.sh status` | `status_rc=0`；`[run][WARN] 缺 …/evs_upgrade（out/ 是构建目录，不入库）→ 现在编一次` → `构建完成` → 正常打出沙箱 `current=0.9.0` |
| 3 | 缺 media/comm → 自动编 + 造包 | `mv out/bin/evs_{media,comm} /tmp/` → `build_packages.sh --version 1.0.0 --skip-layout` | `pkg_rc=0`，耗时 **10.5 s**；`缺编译产物： evs_media evs_comm` → `自动构建` → `构建完成` → 四份包 `19,841,326 / 8,793,880 / 3,603,748 / 7,446,327` B，与 5.54 完全一致 |
| 4 | 重编是否改变产物 | `sha256sum /tmp/*.bak out/bin/evs_*` | `evs_media aabb7b45…`、`evs_comm 2966ecce…`、`evs_upgrade 1e17205f…` **新旧逐字节一致**（构建确定性没问题，不是"编出个不一样的来凑数"） |
| 5 | `--no-build` 分支 | 藏 `evs_upgrade` → `run_upgrade.sh status --no-build` | `rc=1`；`[run][FAIL] 缺 …/out/bin/evs_upgrade（out/ 不入库，新机器要先编一次：make -C … upgrade）`，不碰构建 |
| 6 | `--no-build` 正常路径不误报 | 产物齐全时 `build_packages.sh --no-build --skip-layout` | rc=0，无 `缺编译产物` 告警（只在真缺时才拦） |
| 7 | 收尾 | 删 `/tmp/*.bak*`、`pgrep -af 'evs_upgrade|mosquitto|http.server'` | 无残留；重编后 `evs_upgrade` sha256 仍为 `1e17205f…`（与原产物一致） |

**未验证**：全新 `out/` 空目录下的**首次全量构建**耗时未测（本轮都是增量，`out/` 已有 `.o`）。

---

### 5.56 L2 · 推翻 5.55 的默认：examples 脚本「默认不编、`--build` 才编」（2026-12-04）

**推翻 5.55 的默认行为**（5.55 的用例 2/3 = 缺产物自动编，现在是缺产物只报错）。

**为什么翻**：自动编看着贴心，实际有三个副作用 ——
① 用户敲 `run_upgrade.sh status`（只看状态）也会触发一次构建，命令语义被偷偷放大；
② `--mode mqtt` 根本用不到本机二进制（命令发给设备、由设备 `evs_upgrade` 执行），却仍被拦；
③ "脚本悄悄花 10 s 编东西"和"脚本只做它名字说的事"之间，后者才是可预测的。

**改动**：`NO_BUILD` 默认 `1`；`--no-build`（默认，显式表达）/ `--build`（显式补编）。

| 脚本 | 缺产物时的默认行为 | `--build` 时 |
| --- | --- | --- |
| `run_upgrade.sh`（`ensure_upgrade_bin`） | `die` + 打印 `make -C <root> upgrade` | `make` → 日志 `payloads/build.log` |
| `build_packages.sh`（`ensure_bins`） | `die` + 打印 `make -C <root> media comm upgrade` | 同上 |

- 调用点改成 `[ "$MODE" = "mqtt" ] || ensure_upgrade_bin`：**`--mode mqtt` 不再查本机二进制**。
- 仍然只编 CMake target，不动 `EVS_PROCESS`。

| # | 用例 | 命令 | 结果 |
| --- | --- | --- | --- |
| 1 | 语法 | `bash -n run_upgrade.sh build_packages.sh` | OK |
| 2 | 缺 `evs_upgrade` → 默认报错 | 藏 `out/bin/evs_upgrade` → `run_upgrade.sh status` | `rc=1`，打印 `缺 …/out/bin/evs_upgrade —— 先编一次：make -C <root> upgrade（增量约 10 s，首次几分钟）；不想手动编就加 --build`，不碰构建 |
| 3 | 同上 + `--build` | `run_upgrade.sh status --build` | `[run] 构建完成` → 沙箱 `current → 0.9.0`，`rc=0`，编出的 `evs_upgrade` 4,086,000 B |
| 4 | 缺 media/comm → 默认报错 | 藏 `out/bin/evs_{media,comm}` → `build_packages.sh --version 1.0.0 --skip-layout` | `rc=2`（`build_packages.sh` 的 `die` 约定是 2，`run_upgrade.sh` 是 1），打印 `缺编译产物：evs_media, evs_comm —— … 先编一次：make -C <root> media comm upgrade；不想手动编就加 --build` |
| 5 | 同上 + `--build` | 加 `--build` | `rc=0`，耗时 **10.529 s**（`[pkg] 构建完成`）→ 四份包 `19,841,326 / 8,793,880 / 3,603,748 / 7,446,327` B，与 5.54 逐字节同体积 |
| 6 | `--mode mqtt` 不要求本机二进制 | 藏 `out/bin/evs_upgrade` → `run_upgrade.sh check --mode mqtt --mqtt 127.0.0.1:1` | 无"缺 evs_upgrade"，直接进 `发布 evs/v1/upgrade/cmd/check → 127.0.0.1:1`，`Error: Connection refused` → `[run][FAIL] 发布命令失败`，`rc=1`（说明 `[ "$MODE" = "mqtt" ] || ensure_upgrade_bin` 生效） |
| 7 | 回归：门禁改动不伤主路径 | 产物齐全 → `run_upgrade.sh full` | `rc=0`，阶段 `CHECKING → DOWNLOADING → VERIFYING → STAGING → ACTIVATING → HEALTH_CHECKING → ROLLING_BACK`，`current → 0.9.0`，与 5.54 行为一致 |

---

### 5.57 L2 · 新增 `examples/mqtt_upgrade.sh`：一个只当 MQTT 客户端的远程升级脚本（2026-12-04）

**需求**：用户要的是"一个脚本，直接当 MQTT 客户端用，给设备发升级数据"——不造包、不沙箱、
不要求本机有 `evs_upgrade`。`run_upgrade.sh --mode mqtt` 虽然能做，但它把造包/沙箱/真机
三种模式塞在一个入口里，前置和语义都太重。

**形态**：`mqtt_upgrade.sh --broker HOST:PORT [--action …] [--url …] [--serve DIR] [--wait N]`

- 连 broker → 先 `mosquitto_sub -t evs/v1/upgrade/evt/#` → 再 `mosquitto_pub -t evs/v1/upgrade/cmd/<action>`
  `{"action","url","reason","force"}` → 逐行打 `phase`/`progress`/`done`/`failed` → 收终态退出。
- 退出码：`0` done（含 up-to-date / 主动 rollback 成功）、`2` failed、`3` 超时、`1` 用法/环境错。
- `--serve DIR` 顺手 `python3 -m http.server` 把包目录发出去（可选），否则用设备 `source.base_url`。
- 自带 `LD_LIBRARY_PATH=$ROOT/install/<平台>/lib`（板端 `mosquitto_*` 不在 ld 缓存里，见 5.54）。

**实测（broker=18830 + 沙箱 daemon + `--serve payloads/dist`）**：

| # | 用例 | 命令 | 结果 |
| --- | --- | --- | --- |
| 1 | 语法 / 帮助 | `bash -n` / `--help` | OK |
| 2 | check | `--action check --serve …` | `[ota] checking 0.9.0` → `✅ 有新版本可升：1.0.0`，`rc=0` |
| 3 | apply | `--action apply --serve …` | `checking → downloading 0% → verifying → staging 100% → activating → health_checking → rolling_back` → `❌ 失败 code=E_HEALTH rolled_back=true`，`rc=2`（沙箱无真流，按预期拦截） |
| 4 | rollback | `--action rollback --reason cli-test` | `[ota] ↩ 已回滚 —— 已回滚到 0.9.0（原因：cli-test）`，`rc=0` |
| 5 | 缺 `--broker` | 无参 | 打 usage，`rc=1` |
| 6 | 非法 action | `--action oops` | `[ota][FAIL] --action 只支持 check / download / apply / rollback`，`rc=1` |
| 7 | broker 不可达 | `--broker 127.0.0.1:1` | `[ota][FAIL] 订阅失败：连不上 …`，`rc=1` |
| 8 | broker 在、设备不在 | 起 broker 不建设备，`--wait 4` | `[ota][WARN] 超时 4s 没等到 evt/done · evt/failed`，`rc=3` |
| 9 | 收尾 | `pgrep -af 'evs_upgrade|mosquitto|http.server'` | 无残留（trap 收 sub + http） |

**过程中修的两个问题（都是"脚本自己错、却表现为成功"）**：

1. **整段"发命令/等事件"被 `if` 吞掉 → 静默 `rc=0`**：`insert` 落点差一行，serve 分支的收尾 `fi`
   跑到了第 3 段之后，于是不带 `--serve` 时 `if [ -n "$SERVE_DIR" ]` 为假 → 直接跳到文件末尾 `fi`
   → 脚本什么都不发、`rc=0`。`check`/`rollback` 两次"成功"其实是空跑。
   定位靠 `bash -x`（xtrace 里 `trap` 之后直接 `cleanup`，第 3 段一行没执行）。
2. **事件叶片解析被 payload 里的 URL 打断**：`leaf="${line##*/}"` 取的是**最后一个 `/`** 之后，
   而 `"message":"…http://127.0.0.1:8099/1.0.0/full/manifest.json（已尝试 3 次）"` 里也有 `/`
   → `leaf` 变成 `manifest.json（已尝试`，`case` 全不匹配 → 事件被当原文打印、终态识别不到
   → 本该 `rc=2` 的失败被拖到超时 `rc=3`。改成 `topic="${line%% *}"; leaf="${topic##*/}"`。



### 5.58 L2 · 下载层四处硬化：真实进度 / 不留孤儿 curl / `.part` 毒化与 Range 不支持自愈（2026-12-04）

**起因**：用户问「fork/exec curl 这套下载设计靠谱吗」，逐条核下来发现传输层机制齐（`.part`+`rename` 原子、
`-C -` 续传、size+sha256 独立校验、curl 退出码分类），但有**三处短板**，且都不是"再加一层防护"能解决的：

| # | 现象 | 根因（原理） |
| --- | --- | --- |
| 1 | `evt/progress` 的 `percent` **永远是 0**（云端只能看到"下载中"，看不到进展；4G 下一次 19 MB 要几分钟） | `curl -sS` 把输出全关了，而父进程 `waitpid(pid, &st, 0)` **阻塞到子进程退出** —— 中间没有任何观测点。进度信息其实一直存在（`.part` 在长个儿），只是没人读 |
| 2 | `systemctl stop evs-upgrade`（或 OOM/`kill`）后 **curl 变孤儿继续把 19 MB 下完**，还攥着 `.part` | `fork` 出来的子进程只在父进程 `waitpid` 时被回收；父进程死了它被 `init` 收养，**没有任何机制通知它"爹没了"** |
| 3 | `.part` 被污染（上次下到一半远端换了包 / 别的版本残留）后**永久失败**：每次都是 `E_HASH`，重试多少次都一样 | `curl -C -` 是**按字节偏移**续传：只看"本地多长"，不看"本地是什么"。拼出来的是"前一半旧包 + 后一半新包"，长度可能恰好对、sha256 一定不对。而代码校验失败后**不删 `.part`** → 下一次仍然接着这个毒文件写 |
| 3b | 远端不支持 Range（老 nginx/精简 httpd/`python -m http.server`）时，只要盘上有 `.part` 就**永久失败**：`E_NET` + `curl 退出码 33` | curl 33 = "server doesn't seem to support byte ranges. Cannot resume."；同理代码不删 `.part`，每条命令、每次重启都带着 `-C -` 再撞一次 |

**改法（全部在 `src/upgrade/` + 状态机，零新增依赖、不碰第三方库）**：

1. `fetcher.h` 新增 `typedef std::function<void(long long done_bytes)> ProgressFn`；`FetchToFile` /
   `FetchLocationToFile` 加**默认空**的 progress 参数（老调用点一字不改）。
2. `fetcher.cpp::RunCurl` 加 `watch_path` + `progress`：两者都给时 `waitpid(WNOHANG)` + `nanosleep(200ms)`
   轮询 `stat(.part).st_size` 回调；退出成功后再补报一次最终大小（19 MB 本地下载几十毫秒，200 ms 采样抓不到中间态）。
   **不解析 curl 的 `--progress-bar`**：那是终端控制序列（`\r` 刷新 + 终端宽自适应），格式随版本漂；盘上大小才是事实。
3. `RunCurl` 子进程 `fork` 后、`execvp` 前 `prctl(PR_SET_PDEATHSIG, SIGKILL)` —— 父进程死，内核直接收尸。
4. `upgrade_service.cpp::DoDownload` 传 `on_progress` lambda：`percent = done*100/size_bytes`，
   **两级节流**（Fetcher 200 ms 采样 + 这里只在百分比真变时发）、**上限卡 99**（100 留给校验通过之后），
   重下时 `last_percent` 归 0（0 由 `EnterPhase(kDownloading, 0)` 发）。
5. 同处把"下载 + 校验"包进**最多两轮**的循环：size 不符 / sha256 不符 → `drop_poisoned_part()`
   （删包 + 删 `.part`，**只允许一次**）→ 回到 `DOWNLOADING` 整包重下 → 仍失败才 `E_HASH`。
6. `fetcher.cpp::FetchHttpOnce` 增 `allow_range_restart`：curl **33** 且 `.part` 在 → 打印
   「远端不支持断点续传（curl 33），丢弃 .part 从头下载」→ 删 `.part` → 递归一次（`false` 防无限递归）。
   `MapCurlExit` 补 `case 33` 文案（只在"删了还 33"时出现）。

**验收（本机 aarch64 板端，沙箱 `src/upgrade/examples/payloads/sandbox`，`services.systemctl_bin=/bin/true`）**：

| # | 场景 | 命令 / 做法 | 结果 |
| --- | --- | --- | --- |
| 1 | 构建 | `make upgrade` | rc=0，`[100%] Built target evs_upgrade`，**0 warning** |
| 2 | file:// 回归（进度不该有） | `run_upgrade.sh full` | rc=0，阶段 `CHECKING→DOWNLOADING→VERIFYING→STAGING→ACTIVATING→HEALTH_CHECKING→ROLLING_BACK`；`percent` 序列只有 `0 100`（本地拷贝不回调，符合设计） |
| 3 | http + Range + 限速（256 KB/50 ms） | 自建 `/tmp/range_srv.py`（**`python -m http.server` 不支持 Range**）+ 改 `source.base_url` → `evs_upgrade --apply` | rc=0；`percent` 序列 `0 5 10 15 21 26 31 35 40 46 51 56 62 67 72 77 83 88 93 99 100` —— **每 200 ms 一条、单调递增、0 只发一次**；`99` 后进 `VERIFYING`，`STAGING` 时才 100 |
| 4 | `.part` 毒化自愈 | 预置 `head -c 40% /dev/zero > …tar.gz.part` 再 `--apply` | 首条进度 `percent:39`（证明 `-C -` 真的在续传）→ `包体校验失败（payload_sha256 不符：… 实际 61e45f…）→ 丢弃 …part 后整包重下一次` → `阶段 VERIFYING → DOWNLOADING` → 第二轮 0→99 → `包体校验通过`，rc=0 |
| 5 | 孤儿 curl | 限速 64 KB/400 ms，`--apply` 跑 5 s 后 `kill -9` 主进程 | `kill` 前 `pgrep -af 'curl.*18083'` = 1 条、`.part` 851,968 B；`kill` 后 3 s / 5 s 两次查：**curl 0 条**、`.part` **仍是 851,968 B 不再增长**（断点保住，下次 `-C -` 能续）；`pgrep evs_upgrade` / `range_srv` 均无残留 |
| 6 | Range 不支持自愈 | `head -c 4096 /dev/zero > .part` + `python3 -m http.server`（**无 Range**）再 `--apply` | 改前（同一场景先跑过一次）：`取数失败，第 2/3 次重试（curl 退出码 33）` → `失败于 DOWNLOADING：E_NET`，**rc=2 永久失败**；改后：`远端不支持断点续传（curl 33），丢弃 .part 从头下载` → 下载 → `包体校验通过` → 走完链路，**rc=0** |
| 7 | 单测全量回归 | `bash scripts/tests/run_t7_upgrade.sh` | **247 项全 PASS / 失败 0**、`==== T7：全部 PASS ====`（fetcher 签名变更对既有 `TestFetcher` 零影响 —— 默认参数） |

> **计数口径**：`bash scripts/tests/run_t7_upgrade.sh | grep -c '\[PASS\]'` = **247**（另有 2 条 `==== … ====` 结论行不带 `[PASS]` 前缀；若直接 `grep -c PASS` 会得到 249，本文早期草稿里的 249 就是这条误算，已统一改为 247 项）。

**边界 / 未做**：① 进度**只覆盖 http(s)**，file:// 是内存 64 KB 循环拷贝，不回调（注释已写明"不要让同一份代码两种时序"）；
② 只报"已落盘字节数"，没有速率 / 剩余时间估算；③ **没有中途取消**接口（`-m timeout_sec` 是唯一的中断手段，且只能靠外部 `kill`）；
④ 证书策略不变（系统 CA、**无 pinning / mTLS**，见 DESIGN_UPGRADE §5.6 方案 B）；⑤ Range 不支持时会多花**一次全量流量**（换的是"能自愈"）；
⑥ 两轮自愈的上界是一次全量重下，若远端持续被换包仍会 `E_HASH` 退出（不做无限重试，避免给流量计费挖坑）。

### 5.59 L2 · MQTT 远程链路端到端实测：修 `download` 动作「只打日志、不发终态」（2026-12-04）

**起因**：用户要的是「远程机跑脚本 → 板子上的 broker + `evs_upgrade` → 检查 / 校验 / 升级 / 实时进度 / 成功反馈」。
以前的验证全走 CLI（`--apply`），这次按**真实 MQTT 通道**端到端跑一遍，立刻暴露出一个只在
MQTT 上才出现的缺陷：`download` 动作设备侧打「命令 download 完成」，云端却永远收不到终态。

**环境**：板端 aarch64（`uname -m` = `aarch64`，可直跑 `install/rk3588/sbin/mosquitto`）。

| 角色 | 起法 |
| --- | --- |
| 板子 broker | `LD_LIBRARY_PATH=install/rk3588/lib install/rk3588/sbin/mosquitto -c config/mosquitto.conf` → `LISTEN 0.0.0.0:1883`（必须带 `-c`，mosquitto 2.x 否则只听回环） |
| 板子 `evs_upgrade` | `out/bin/evs_upgrade /tmp/evs_mq/upgrade.json`（不带动作 = 常驻，订阅 `evs/v1/upgrade/cmd/#`） |
| 远程机脚本 | `src/upgrade/examples/mqtt_upgrade.sh --broker 127.0.0.1:1883 --action <check\|download\|apply> --serve src/upgrade/examples/payloads/dist --serve-host 127.0.0.1 --serve-port 8080` |

设备侧配置在沙箱配置上改 4 处：`comm.protocol` `none → mqtt`；`source.base_url`
`file://… → http://127.0.0.1:8080/1.0.0/full/`（**`--serve` 的 python3 http.server 不支持 Range**，
恰好压在 §5.58 修的自愈路径上）；`install_root` / `data_root` → `/tmp/evs_mq/{root,data}`
（基线 0.9.0 从沙箱 root 复制，`services.systemctl_bin=/bin/true`）。

**结果（修前 vs 修后）**：

| # | 动作 | 修前 | 修后 |
| --- | --- | --- | --- |
| 1 | `--action check` | `rc=0`、`[ota] checking 0.9.0` → `✅ 有新版本可升：1.0.0`（本来就是好的） | 同左，无变化 |
| 2 | `--action download` | `checking → downloading 0% → 99% → verifying` 后**卡死**，等满 900 s → **`rc=3` 超时**；设备日志却有「命令 download 完成」 | **`rc=0`**、`✅ 已下载并校验（to=1.0.0，未切换）` |
| 3 | `--action apply` | 未跑到 | `checking → downloading 0% → 99% → verifying → staging 100% → activating → health_checking → rolling_back`；`❌ 失败 code=E_HEALTH rolled_back=true`、`rc=2`（沙箱没有真视频流，**按设计拦截并自动回滚**，不是缺陷） |
| 4 | 收尾 | — | `pgrep` 无 `mosquitto` / `evs_upgrade` / `http.server` 残留 |

**修法**：`upgrade_service.cpp::OnFrame` 的 `download` 分支，`DoDownload(cmd.url)` 成功后补
`PublishDone(false, up::NowMs() - action_start_ms_)` + `AppendAudit("download","done")`。
三条边界（失败由 `Fail()` 发 / 已是最新由 `DoCheck` 发 / `apply` 不走这里）见 `BUG_CASES.md` §2.34。

**构建 / 回归**：`make upgrade` → rc=0，`[100%] Built target evs_upgrade`，0 warning；
`bash scripts/tests/run_t7_upgrade.sh` → **247 PASS / 0 FAIL**、`==== T7：全部 PASS ====`
（口径同 §5.58：`grep -c '\[PASS\]'`）。

**测试盲区（记录，本轮未补）**：`run_t7_upgrade.sh` **全程只走 CLI 动作**，对 MQTT 命令通道零覆盖
（脚本里 `mqtt` 仅命中配置模板的 topic 字面量）。B32（`check` 无终态）、B33（进度恒 0）、
B34（`download` 无终态）三个缺陷全都在 T7 全绿的条件下存在 → 这类问题只能靠人工
`mqtt_upgrade.sh` 复现。后续若要补自动化，需要一个起 broker + 常驻进程 + 三个动作断言终态的独立脚本。





### 5.60 L2 · 每个进程一个版本号：组件版本 + 设备侧判重（2026-12-04）

**为什么做**：整包版本带构建戳（`1.00.00.20261204.201616`），天生「总是比设备上那个大」，
所以**判不出「media 根本没改」**。只改一个组件的包每次重发，设备都要白下一次 8.4 MB、
白停一次服务、白切一次链。组件版本（`media=1.00.00`，**不带戳**）才回答得了「这个进程装过没有」。

**落地（四处载体）**

| 载体 | 内容 |
| --- | --- |
| `.versions`（新文件，入库） | 一组件一行 `media=1.00.00`，人工维护；`make package COMP_VERSIONS="…"` 可覆盖并写回 |
| `<comp>/abi.json` | 新增 `version` 字段，**不进 stamp 哈希**（改版本号 ≠ 改契约，否则 ABI 门禁会误报） |
| `<comp>/version.json` | `version` 改成**组件自己的**版本，新增 `release` = 它所属的整包版本 |
| 组件 `manifest.json` | 新增 `component_version`（3~5 段纯数字，非法即 `E_SCHEMA`）；`full` 包带 `components{}` |

**设备侧判定**（`manifest.cpp::CheckManifest`）：单组件包先比**组件版本**，位置**在整包
`cmp` 之前**（单组件包的整包版本永远更大，放后面就永远轮不到它）：
`==` → `E_DOWNGRADE` +「组件版本未变」→ 上层幂等收尾（`done / up-to-date`），**不下载不切链**；
`<` → 拒绝组件降级。设备侧读不到组件版本（2026-12-04 之前的老包）→ **跳过判重**，退化成
只看整包版本。`slot_manager.cpp::ReadComponentVersion` **刻意不回退读 `version.json`**：
那里存的是整包版本（带戳），拿来比会把正常升级误判成「组件降级」而拒装。

**验证（全部真实执行，非推断）**

| 步骤 | 结果 |
| --- | --- |
| `make upgrade` | rc=0 |
| `bash scripts/tests/run_t7_upgrade.sh` | **264 PASS / 0 FAIL**（§5.59 记 247 → 现 264；本轮新增 9 条 = 8 条组件版本判定 + 1 条「版本号不进 ABI 戳」，其余差额属 §5.59 之后同批未单独记录的补充断言） |
| `make package ONLY=media`（组件版本 1.00.00） | rc=0；清单 `component_version=1.00.00`；三个组件 `abi.json.version` 都是 1.00.00；`version.json` 带 `release` |
| `run_upgrade.sh single media`（设备 201001 / 包 201616：**整包版本更大、组件版本相同**） | **判重命中**：`设备已装组件 media = 1.00.00` → `组件 media 已是 1.00.00（整包 201616），按重复下发处理` → `evt/done result=up-to-date`、`duration_ms=18`、`phase=idle`、rc=0。**没下载**（18 ms 拉不动 8.4 MB）、没切链 |
| `make package ONLY=media COMP_VERSIONS="media=1.00.01,…"` → `single media` | **不判重**（`设备已装 media = 1.00.00 / 清单声明 1.00.01`）→ `发现新版本` → 下载 8 793 573 字节 → 切链 → `E_HEALTH` 自动回滚回 201001，rc=0 |
| `run_upgrade.sh status` | 新行 `component_versions: media=1.00.00 comm=1.00.00 upgrade=1.00.01（release …）`；老包（0.9.0）显示 `unknown`（不是报错） |
| `bash -n` × 3 脚本 / `py_compile manifest.py` | 全 OK |

**顺带修掉的上报瑕疵**（BUG_CASES §2.36 / INTERVIEW §4.42）：判重收尾时 `evt/done` 曾报
`from=0.9.0, to=0.9.0`，而设备实际在 201001 —— `state_.from/to` 是**从磁盘恢复的上一轮遗留值**。
改成进 `CHECKING` 前校正成真实 `current`、并清空 `to`（解析清单前未知）：现在
`evt/progress {from:201001, to:""}` → `evt/done {from:201001, to:201001}`。

**口径**：`grep -c '\[PASS\]'` = 264、`grep -c '\[FAIL\]'` = 0（日志 `/tmp/t7b.log`）；
判重与真升级日志 `/tmp/s3.log`、`/tmp/s4.log`。

### 5.61 L2 · 单组件打包：`.versions` 写回必须合并、`--component-versions` 必须补齐（2026-12-04）

**为什么记**：§5.60 的组件版本功能有两个「静默失效」缺口，都只在**只打包一个组件**这条最常用的
路径上出现，包体上看不出来、T7 也测不到（T7 直接调 C++，不走 `make` / 打包脚本）。

| 缺口 | 复现（改前） | 现象 |
| --- | --- | --- |
| Makefile 写回 `.versions` 用 `>` | `make package ONLY=media COMP_VERSIONS="media=1.00.02"` | `.versions` 被**整份覆盖成只剩 `media=1.00.02`**，`comm` / `upgrade` 两行消失；下一次不传 `COMP_VERSIONS` 的打包 → 另两个组件的 `component_version` 静默缺失 → 设备侧判重失效（退化成每次重下） |
| `build_packages.sh --component-versions` 把「未提到」当「没版本」 | `--only media --component-versions media=1.00.02` | `component_version_of comm/upgrade` 返回空 → `manifest.py` 跳过写字段 → 同一个失效；`full` 包的 `components{}` 也只写一项 |

**修法**

| 位置 | 改动 |
| --- | --- |
| `Makefile::package` | 写回改为 **awk 合并**：已在文件里的键就地改值、未提到的键原样保留、新键追加到末尾（临时文件 + `mv`，不留半截文件） |
| `build_packages.sh` | `--component-versions` 只给部分组件时，其余**按 `.versions` 补齐**（命令行优先），并打一行 `组件版本：命令行未提到的按 .versions 补齐（…）` |
| `Makefile` 注释 / `make help` / `build_packages.sh --help` | 都改成「只写要改的那一个；写回是合并」 |

**验证（真实执行）**

| 步骤 | 结果 |
| --- | --- |
| `bash -n src/upgrade/toolkit/build_packages.sh` | OK |
| `cp .versions /tmp/versions.bak` 后 `make package ONLY=media COMP_VERSIONS="media=1.00.02"` | rc=0；日志 `组件版本 = media=1.00.02,comm=1.00.00,upgrade=1.00.01（来源 --component-versions）` ← **补齐生效** |
| 同上之后的 `.versions` | `media=1.00.02` / `comm=1.00.00` / `upgrade=1.00.01` —— **三行齐全**，两行保留 ← **合并生效**（改前会只剩一行） |
| 包内 `manifest.json` | `kind=component`、`component=media`、**`component_version=1.00.02`**、`abi_stamp=77e91a1b…`、`requires=[{comm,4d8cd78c…},{upgrade,f81f7c93…}]` |
| 包内 `version.json` | `{"component":"media","version":"1.00.02","release":"1.00.00.20261204.205018","git_commit":"7ec5320","installed_at":"…"}` |
| `make package ONLY=media`（不传 `COMP_VERSIONS`） | `组件版本 = media=1.00.00,comm=1.00.00,upgrade=1.00.01（来自 .versions）`，rc=0 |
| 复原 `.versions` | 已 `cp /tmp/versions.bak .versions` → 回到 `media=1.00.00`（测试值未污染工作树） |
| `git diff --check` | OK |

**口径**：日志 `/tmp/pkg_merge.log`（合并+补齐的那次打包）、`/tmp/fix2.log`（`.versions` 前后对照）、
`/tmp/fix3.log`（包内 manifest / version.json）。**T7 未覆盖此路径**（它不跑 Makefile / 打包脚本），
所以这一节的证据是打包产物 + 文件内容对照，不是单测计数。

---

### 5.62 L2 · 构建戳改由**编译**生成：同一份二进制反复打包，版本号必须不变（2026-12-04）

**为什么改**：`BUILD_STAMP` 原先在 `make package` 那一刻 `date` 现算。于是同一份二进制（一个字节都没重编）
每打包一次就换一个版本号 —— 「稳定版本反复打包」（重跑演练、换 base_url、补发签名）会造出 N 个
`1.00.00.<不同戳>`，设备侧判重全部失效，每次都当新版本重装 8.4 MB。用户诉求：**戳跟着编译走**。

**改动**

| 位置 | 改动 |
| --- | --- |
| `Makefile` | 新增 `STAMP_FILE ?= .build_stamp`；`BUILD_STAMP ?= $(shell cat $(STAMP_FILE))`（**递归展开**，recipe 执行时才读，拿到的是本轮 build 之后的戳；用 `:=` 会读到上一轮的旧值） |
| `Makefile::stamp`（新 target） | 取 `out/bin/evs_*` + `out/lib/lib*.so` 中 mtime 最新者：**比戳新或戳不存在 → 写当前时间**；否则保持原值并打印「产物未变，构建戳保持」 |
| `build` / `media` / `comm` / `upgrade` / `proc` | 编译完各自调一次 `stamp`（单进程编译也必须刷，否则「只编 media + 打包」会出现二进制变了但版本号没变 → 设备误判重） |
| `package` | 改成 `package: build`（增量编译）；recipe 开头戳为空直接报错（正常路径由 `stamp` 补齐） |
| `make info` / `make help` | 各加 `BUILD_STAMP` 一行 + 语义说明 |
| `.gitignore` | 加 `/.build_stamp`（本机状态，跨机器复制反而错配） |

**验证（真实执行，日志在 `/tmp`）**

| 场景 | 命令 | 结果 |
| --- | --- | --- |
| 无戳 → 首编刷新 | `rm -f .build_stamp && make` | `stamp: 构建戳已刷新 → 20261204.210618（依据 out/bin/evs_upgrade）` |
| 空跑 make 不刷新 | 紧接着再 `make` | `stamp: 产物未变，构建戳保持 20261204.210618` |
| **同一二进制打两次包** | `make package ONLY=media` ×2（隔 3 s） | **两次都是 `1.00.00.20261204.210618`**，`dist/` 只多出一个同名目录（第二次原地覆盖） |
| 真编译 → 戳变 | `touch src/main/media/media_service.cpp && make` | 重编 `evs_media` → `stamp: 构建戳已刷新 → 20261204.210908（依据 out/bin/evs_media）` |
| 再打包 → 用新戳 | `make package ONLY=media` | `1.00.00.20261204.210908` |
| `make info` / `make help` | — | `BUILD_STAMP = 20261204.210908（来自 .build_stamp：编译时生成，纯打包不刷新）`；help 里三条说明正确渲染 |
| `git diff --check` / `.build_stamp` 是否入库 | — | OK / 未出现在 `git status`（已忽略） |

**语义与边界（记清楚，避免以后把它改回去）**

- 戳 = 「这一批二进制」的身份 → 编译变则变，纯打包不变。
- 想让「只改配置 / 只重发」也出新版本：显式升语义版本 `make package VERSION=1.00.01`（不靠戳）。
- `make package` 现在会先跑一次增量编译（无改动约 2–4 s）：这是保证「包里的二进制 = 戳对应的二进制」的唯一办法。
- `--skip-layout` 复用旧 stage 时，`version.json` 里的 `release` 仍来自 `--version`（即当前戳），不会串版本。

**副作用检查**：`run_t7_upgrade.sh` / `run_upgrade.sh` 都不引用 `BUILD_STAMP` 或写死 `dist/` 目录名（grep 为空），
T7 不受影响（本轮未重跑，因为改的是 Makefile 薄包装，不涉及 C++/脚本逻辑）。

---

### 5.63 L2 · AI 检测节点选型：耗时实测探针（RGA 预处理 + YOLOv8 后处理）（2026-12-05）

**目的**：给 `docs/design/DESIGN_AI.md` 的「耗时预算表」取本机数据，回答「AI 接进链路后耗时能不能接受、怎么优化」。本轮**未改任何代码 / 配置 / CMake**，探针全部在仓库外 `/tmp`。

**探针与命令**

| 探针 | 命令 |
| --- | --- |
| RGA 预处理 | `g++ -std=c++14 -O2 -I src/common -I install/rk3588/include -o /tmp/rga_bench /tmp/rga_bench.cpp -L out/lib -lframe_pool_api -L install/rk3588/lib -lrga` → `LD_LIBRARY_PATH=out/lib:install/rk3588/lib /tmp/rga_bench` |
| 后处理基线 | `g++ -std=c++14 -O2 -o /tmp/nms_bench /tmp/nms_bench.cpp && /tmp/nms_bench` |
| 后处理优化对比 | `g++ -std=c++14 -O2 -o /tmp/nms_bench2 /tmp/nms_bench2.cpp && /tmp/nms_bench2` |

RGA 探针用 `pool::FrameMemAlloc` 拿 **MPP DRM 缓冲**（`FrameMemIsMpp=1`）并以 `wrapbuffer_fd` 两端做 `improcess(..., IM_SYNC)`，与生产路径一致；先 20 次预热再 300 次取均值。

**结果**（原始输出）

```
[rga_bench] header rga_api version 1.9.1_[4]
[rga_bench] imcheckHeader = Run successfully
[rga_bench] FrameMemIsMpp = 1 (1 = DRM 缓冲，与生产路径一致)
[rga_bench] fds: src=8 dst640=9 dst320=10
[rga_bench] NV12 1920x1080 -> RGB888 640x640 : avg= 1.734 ms  min= 1.564 ms (N=300)
[rga_bench] NV12 1920x1080 -> RGB888 320x320 : avg= 1.712 ms  min= 1.488 ms (N=300)
[rga_bench] NV12 1280x720  -> RGB888 640x640 : avg= 1.008 ms  min= 0.895 ms (N=300)
[nms_bench] N=8400 C=80 conf=0.35 nms=0.45 max_det=20
[nms_bench] avg=1.776 ms  min=1.706 ms  keep_avg=20.0  (steps=200)
[nms_bench] [memcpy] 640x640x3 (1.17 MB) avg=0.146 ms
[nms_bench2] [1] fp32  80类全扫                avg= 1.489 ms min= 1.476 ms  cand=8400
[nms_bench2] [2] fp32  只扫1类(class_filter)    avg= 0.139 ms min= 0.134 ms  cand=1783
[nms_bench2] [3] int8 直读 80类全扫            avg= 1.106 ms min= 1.100 ms  cand=8400
[nms_bench2] [4] int8 直读 + 只扫1类（推荐）    avg= 0.095 ms min= 0.092 ms  cand=1822
```

**结论**

1. RGA 预处理（1080p NV12 → 640 RGB888，DRM fd 直通）**1.73 ms**，不是瓶颈；换 720p 源降到 **1.01 ms**（读带宽主导——320 目标 1.71 ms 与 640 持平可证）。
2. 后处理最坏 1.49 ms；`int8 直读 + class_filter`（只扫关心类）**0.095 ms，收益 15.7×** → 定为默认配置。
3. 单次检测 ≈ **20–27 ms**（含待实测的 NPU 18–25 ms），其中 **92% 在推理** → 方案定为「链内异步 + 抽帧」，主链增量 ≤0.5 ms（DESIGN_AI §3.2 / §5.4）。
4. **NPU 推理本身未实测**（缺 `rknn_api.h` 与 `.rknn` 模型）→ DESIGN_AI 已把该项标为「待 P0 实测」，不写死数字。

**环境复核**：`librknnrt version: 2.3.0 (c949ad889d@2024-11-07T11:35:33)`；`/usr/include/rknn*.h` **不存在**；NPU 驱动 `RKNPU fdab0000.npu` + IOMMU enabled。

**结论**：✅ 三个探针 `rc=0`；本轮为「设计文档 + 探针」（按 §2.10 判 **L-B**），**未改代码 / CMake / 配置，未重新编译工程**。

---

### 5.64 L2 · 30 fps 硬指标基线：4 路并发实测 + RGA 分核能力确认（2026-12-05）

**目的**：用户把验收指标明确为「AI 接进链路后**输出帧率不得跌破 30 fps**」。此前只有单路历史数（30 fps → 节点合计 14.9 ms），**4 路并发的主链余量没有存档**；另需确认「AI 的 RGA 会不会把 OSD 的 RGA 堵在同一个队列里」这一硬件事实。

**命令**

```
cd out/bin && timeout --preserve-status -s INT 20 ./evs_media /mnt/nvme/workspace/EdgeVisionService/config/node.json
```

**结果**（4 路并发：ch0 = `/dev/video0` 1920×1080@30 + OSD 三元素含 PiP；ch1~3 = `build/file/test{1,2,3}.mp4` 1024×576@23.976）

```
[builder] 汇总: 建成 4 条, 失败 0 条, 跳过 0 条
[print0] frame#30 耗时(ms): vi0=8.136 osd0=3.409 rtsp0=7.076 rec0=0.000 | 节点合计=18.621 首尾跨度=44.036 | 实测=29.74fps
[print0] frame#60 耗时(ms): vi0=8.159 osd0=3.337 rtsp0=7.262 rec0=0.001 | 节点合计=18.759 首尾跨度=44.169 | 实测=29.92fps
[print0] frame#90 耗时(ms): vi0=9.806 osd0=4.149 rtsp0=26.511 rec0=0.000 | 节点合计=40.466 首尾跨度=64.491 | 实测=29.34fps
[print0] frame#120 耗时(ms): vi0=8.791 osd0=3.353 rtsp0=7.086 rec0=0.001 | 节点合计=19.231 首尾跨度=44.002 | 实测=30.55fps
[print1] frame#60 耗时(ms): vi1=4.052 osd1=0.749 rtsp1=8.952 | 节点合计=13.753 首尾跨度=51.557 | 实测=23.96fps
[print1] frame#90 耗时(ms): vi1=12.243 osd1=0.714 rtsp1=9.118 | 节点合计=22.075 首尾跨度=51.662 | 实测=23.95fps
[print2] frame#90 耗时(ms): vi2=12.169 rtsp2=2.635 | 节点合计=14.804 首尾跨度=44.378 | 实测=24.07fps
[print3] frame#90 耗时(ms): vi3=24.377 rtsp3=8.957 | 节点合计=33.334 首尾跨度=50.747 | 实测=23.92fps
[main] FreeMem 完成，进程正常退出  rc=0
```

帧率全量：ch0 = `29.34 / 29.74 / 29.92 / 30.55`；ch1~3 = `23.79 / 23.80 / 23.84 / 23.92 / 23.95(×3) / 23.96 / 24.07`（与 23.976 fps 源一致）。

**结论**

1. **ch0 正常帧主链合计 18.6–19.2 ms / 帧间隔 33.33 ms → 余量 14.1–14.7 ms（42–44%）**。AI 硬化版（RGA 在 AI 线程）只加 ~0.15 ms、简单版加 0.46 平均 / 1.73 毛刺 → **30 fps 指标可保**（设计核算见 DESIGN_AI §5.6）。
2. **主链已有偶发毛刺**：`rtsp0` 7.08 → **26.51 ms**（+19 ms）、`vi3` → **24.38 ms**；`#90` 该帧合计 40.5 ms、实测 29.34 fps（掉一拍）。**与 AI 无关的既有现象**，但必须先有这份基线，否则 P2 改完分不清责任归属。
3. ch1~ch3 受 **23.976 fps 源**限制物理上到不了 30 fps → 「总帧率 ≥ 30 Hz」只对 ch0 成立；若要求 4 路都 30，需换素材且换 1080p30 后软解成本 ×3.5，反而保不住。
4. **RGA 可物理分核**：`install/rk3588/include/rockchip/im2d_type.h` 有 `IM_SCHEDULER_RGA3_CORE0 / CORE1 / RGA2_CORE0`（99–106 行）与 `IM_CONFIG_SCHEDULER_CORE`、`IM_CONFIG_PRIORITY`（167–169 行），`librga.so` 内含 `rga_core` 合法性校验串 → AI 可指定 `RGA3_CORE1`、OSD 保持 `CORE0`，不与主链抢同一队列。**`imconfig` 是进程级还是线程级未验证 → 列为 P0 项**。

**副作用检查**：只读运行，`config/` 未改、`crash/` 无新增、`pgrep evs_media` 无残留、`rc=0`（SIGINT 有序退出后 `FreeMem` 完成）。

**结论**：✅ 通过（4 路建成 + 帧率与历史基线一致，无回归；本轮仍**未改代码**，按 §2.10 属 **L-B** 文档/取证）。

### 5.65 L2 · P0 取证落地：RKNN 2.3.0 真实推理 + 模型 IO/量化 + 零拷贝与 RGA 边界（2026-12-05）

**目的**：`DESIGN_AI.md` §7 的 P0 全部验收项一次做完，把"待 P0 实测"的空格全部填成真实数字（此前 §5.63 只有 RGA/后处理/NPU 缺失）。

**环境（逐条实测，纠正了 §2.1 的三处旧描述）**

| 项 | 实测 | 与旧描述差异 |
| --- | --- | --- |
| `librknnrt.so` | `/usr/lib/librknnrt.so` + `/lib`，`strings` → `librknnrt version: 2.3.0` / `2.3.0 (c949ad889d@2024-11-07T11:35:33)` | 与旧一致 ✅ |
| 驱动版本 | **`drv_version=0.9.8`**（`rknn_query(RKNN_QUERY_SDK_VERSION)` 返回） | 新增事实 |
| `install/rk3588/lib/librknn*` | **不存在**（`ls` 无匹配） | ⚠️ 旧文里有"放在 install" 的暗示 → 实际直接用系统库，CMake 不需要 `-L install/.../lib -lrknnrt` 之外的额外布置 |
| `rknn_api.h` | 板端原本 **没有**（`find / -name rknn_api.h` 空） | 与旧一致 ✅ |
| 头文件取回 | 从 `raw.githubusercontent.com/airockchip/rknn-toolkit2/**v2.3.0**/rknpu2/runtime/Linux/librknn_api/include/rknn_api.h` → **35,551 B / 803 行**（md5 `f5593a2f…`） | 已可离线复用 |
| master 头 vs v2.3.0 头 | `rknn_input`/`rknn_output` **完全一致**；**`rknn_init_extend` 被改过**（master 新增 `rknn_decrypt_key_mem` + `user_key`） | 新增坑：**必须用 tag 版**，不能用 master |
| `librga` | `rga_api version 1.9.1_[4]`，`imcheckHeader=1`，`install/rk3588/lib/librga.so`（216,816 B） | 与旧一致 ✅ |
| NPU debugfs | `/sys/kernel/debug/rknpu/{version,load}` **Permission denied**（非 root） | 新增：核占用只能靠自测，不能靠 debugfs |

**模型获取（两条都验证过，最终用的是第 2 条）**

1. 官方 `rknn_model_zoo/examples/yolov8/model/download_model.sh` 只下 **onnx**：
   `https://ftrg.zbox.filez.com/v2/delivery/data/95f00b0f…/examples/yolov8/yolov8n.onnx` → **http=200 / 12,650,184 B**（可用，zbox 网盘直连有效）。
   同目录试 `yolov8n.rknn` / `yolov8s.rknn` / `yolov8n_fp16.rknn` / `yolov8n_i8.rknn` → **全部 404**（网盘不放预转模型）。
2. `github.com/Qengineering/YoloV8-NPU` 有 `rk3588/yolov8n.rknn`（**5,683,348 B**，正好 RK3588 target）。
   ⚠️ `raw.githubusercontent.com` 对 >64 KB 文件**卡死在 65,536 B**（两次 180 s 超时），改 **`cdn.jsdelivr.net/gh/…`** 后 **316 KB/s 下载成功** → 记入取模型的操作坑。
3. 板端**不能**自己转：`rknn-toolkit2` 官方 wheel 只有 `linux_x86_64`（`csukuangfj/rknn-toolkit2` 镜像里 1.6.2/2.3.0 全是 x86），`python3 -m pip` / `ensurepip` 本机都不可用 → 转换必须在 x86，板端只做推理。

**探针（仓库外，未入库）**

```bash
g++ -std=c++14 -O2 -I/tmp/rknn_p0 -o /tmp/rknn_p0/rknn_probe /tmp/rknn_p0/rknn_probe.cpp -lrknnrt
./rknn_probe /tmp/rknn_p0/yolov8n_rk3588.rknn 100 [core_mask]
```

**① SDK 与 IO 属性（原始输出）**

```
[probe] model=/tmp/rknn_p0/yolov8n_rk3588.rknn bytes=5683348
[probe] rknn_init OK
[probe] sdk: api_version=2.3.0 (c949ad889d@2024-11-07T11:35:33) drv_version=0.9.8
[probe] n_input=1 n_output=9
[in] idx=0 name="images" n_dims=4 dims=[1,640,640,3] elems=1228800 size=1228800 fmt=NHWC type=int8 qnt=affine_asym zp=-128 scale=0.00392157
[out] idx=0 name="318"                  dims=[1,64,80,80] elems=409600 size=409600 fmt=NCHW type=int8 zp=-58  scale=0.117659
[out] idx=1 name="onnx::ReduceSum_326"  dims=[1,80,80,80] elems=512000 size=512000 fmt=NCHW type=int8 zp=-128 scale=0.00310353
[out] idx=2 name="331"                  dims=[1,1,80,80]  elems=6400   size=6400   fmt=NCHW type=int8 zp=-128 scale=0.00317275  size_with_stride=102400
[out] idx=3 name="338"                  dims=[1,64,40,40] elems=102400 size=102400 fmt=NCHW type=int8 zp=-45  scale=0.0937474
[out] idx=4 name="onnx::ReduceSum_346"  dims=[1,80,40,40] elems=128000 size=128000 fmt=NCHW type=int8 zp=-128 scale=0.00359438
[out] idx=5 name="350"                  dims=[1,1,40,40]  elems=1600   size=1600   fmt=NCHW type=int8 zp=-128 scale=0.00362673  size_with_stride=30720
[out] idx=6 name="357"                  dims=[1,64,20,20] elems=25600  size=25600  fmt=NCHW type=int8 zp=-34  scale=0.0830356
[out] idx=7 name="onnx::ReduceSum_365"  dims=[1,80,20,20] elems=32000  size=32000  fmt=NCHW type=int8 zp=-128 scale=0.00387418
[out] idx=8 name="369"                  dims=[1,1,20,20]  elems=400    size=400    fmt=NCHW type=int8 zp=-128 scale=0.00392157  size_with_stride=10240
```

> 同一份 onnx（用 `/tmp/rknn_p0/onnx_io.py` 自写 protobuf 解析，不装 `onnx` 库）读出 9 个 graph output，**与 rknn 完全同构**：`[1,64,80,80]/[1,80,80,80]/[1,1,80,80]` × 3 尺度。ONNX 侧信息：`nodes=228 initializers=126`，op 直方图 `Conv 63 / Sigmoid 60 / Mul 57 / Concat 13 / Split 8 / ReduceSum 3 / Clip 3`，末尾 `…Conv → Sigmoid → ReduceSum → Constant → Clip`。

**② 单帧耗时（YOLOv8n @640 int8，N=100，warmup 10）**

| core_mask | avg | min | p50 | p99 | 备注 |
| --- | --- | --- | --- | --- | --- |
| `1`(=CORE_0) | 20.563 | 15.065 | 20.852 | 23.877 | 单核 |
| `3`(=CORE_0_1) | 22.624 | 15.719 | 22.558 | 27.133 | **比单核更慢** |
| `7`(=CORE_0_1_2) | 18.485 | 14.855 | 17.051 | 24.439 | 三核切分单帧 |
| `0`(=AUTO) | 20.425 | 15.253 | 19.975 | 31.020 | 默认 |
| 首次（默认） | 19.908 | 14.275 | 20.409 | 30.875 | — |

**分段拆分（mask=1，N=100）**：
```
[probe] 拆分: rknn_inputs_set(UINT8)=0.332 ms/次  rknn_run(NPU)=18.031 ms/次
[probe] rknn_run N=100 avg=17.882 ms  min=15.151  p50=17.058  p99=26.810  max=26.810
```

**③ 三核并发吞吐（3 个进程各绑一核，各 150 帧）**

```
[probe] rknn_run N=150 avg=16.600 ms  min=14.385  p50=16.203  p99=21.431  max=22.459
[probe] rknn_run N=150 avg=17.167 ms  min=14.795  p50=16.619  p99=22.361  max=22.686
[probe] rknn_run N=150 avg=18.262 ms  min=15.168  p50=18.111  p99=24.621  max=25.014
wall_ms=3087        → 450 帧 / 3.087 s = 145.8 fps
```
→ 三核**真并行**：并发时各自延迟不退化（反而略降），说明 NPU 三核之间无共享瓶颈；**单核 50 fps 已远超 AI 需要的 8 fps**。

**④ 零拷贝：`rknn_create_mem` + `rknn_set_io_mem`**

```
[probe] create_mem: fd=7 phys=0xff540000 virt=0x7f8239f000 size=1228800 offset=0
[probe] create_mem writable: first=0x5A last=0xA5
[probe] rknn_set_io_mem(ret=0) OK（输入零拷贝可用）
[native_in] dims=[1,640,640,3] fmt=NHWC type=int8 zp=-128 scale=0.00392157   ← native attr 与 attr 一致
```
→ `rknn_create_mem` 给出可用的 dma-buf fd / phys / virt；**输入零拷贝在 API 层成立**。

**⑤ RGA 直写 rknn 输入 dma-buf（`/tmp/rknn_p0/rga_probe.cpp`）**

```bash
g++ -std=c++14 -O2 -I install/rk3588/include -I/tmp/rknn_p0 -o rga_probe rga_probe.cpp -lrknnrt -L install/rk3588/lib -lrga
LD_LIBRARY_PATH=install/rk3588/lib ./rga_probe /tmp/rknn_p0/yolov8n_rk3588.rknn
```

```
[probe] in_mem fd=7 size=1228800 | src_mem fd=8 size=1638400
[probe] set_io_mem ret=0
[gray114]   out[0]head=09 E7 D6 D2 CE CD CC C9 C8 CA  out[1]head=81 81 81 81 …
[probe] imcheckHeader=1
rga_api version 1.9.1_[4]
[probe] improcess(RGBA->RGB888 into rknn fd) status=1 OK
[probe] in_mem after RGA: FF 00 00 FF  (输入 FF 00 00 = 纯红)
[rga_red]   out[0]head=06 E5 D8 D2 C9 C8 CB C9 C7 C8  out[1]head=81 81 81 81 …
```
→ **RGA 能直接写 rknn 的 dma-buf**（`status=1`，无 `ERROR_VERSION`），且 NPU 输出随输入变化（`09 E7…` → `06 E5…`）⇒ **RGA→NPU 零拷贝链路真实可用**。

**⑥ 但 RGA 做不了 `-128` 偏移（这决定预处理方案）**

模型输入是 **int8 / zp=-128 / scale=1/255**，而 RGA 输出是 **uint8(0..255)**，两者差 128。两条"让 RGA 顺手减 128"的路都试了：

```
[probe] A imquantize status=0 -> head=77 77 77 (期望 7F 80 80)
  RgaBlit(1483) RGA_BLIT fail: Invalid argument
  opt version[0x0]: set_core[0x0], priority[0]
  nn: scale[r,g,b] = [1, 1, 1], offset[r,g,b] = [0xffffff80, 0xffffff80, 0xffffff80]

[probe] B improcess+nn status=1 -> head=00 00 FF (期望 80 80 7F)
```
- **A `imquantize()` 直接 `status=0`（FAILED）**：它走 `RGA_BLIT`（**RGA2 时代的路径**），RK3588 只有 RGA3 → `Invalid argument`。**不支持**。
- **B `improcess()` + `rga_buffer_t.nn`**：`status=1` 成功，但输出 `00 00 FF` 是**纯 CSC 结果**（源 RGBA(0,0,255) → RGB `00 00 FF`），**`nn` 的 offset 被静默忽略**，不报错。
- 代码位置佐证：`im2d_type.h:275-282`（`im_nn_t{scale_r/g/b, offset_r/g/b}`）、`:303`（`rga_buffer_t` 里的 `nn` 字段）、`im2d_single.h:264`（`imquantize` 声明）——API 在，**RK3588 硬件不支持**。

→ **结论：零拷贝输入的最后一公里不能靠 RGA**。三条路里选第 3 条：

| 路 | 成本 | 判断 |
| --- | --- | --- |
| ① RGA 出 uint8 → CPU NEON 减 128 | 手工 NEON，~1.2 MB 读写 | 引入新代码路径，收益无 |
| ② 改模型（onnx 前插 `Sub(128)`，输入声明 uint8） | 需 x86 重转一次模型 | 理论最优（NPU 内部免费做），但**当前不值得**（见下） |
| ③ **直接 `rknn_inputs_set(type=UINT8, fmt=NHWC)`，让 runtime 转** | **实测 0.332 ms/次** | ✅ **选这条**（§5.63 旧估算 `memcpy 1.17MB = 0.146 ms`，实测转换+拷贝 0.332 ms，量级一致） |

**⑦ cacheable 陷阱（`rknn_create_mem` 的内存必须手工 flush）**

`rknn_api.h:85` 原文：
> *"Users cannot directly access `output_mem->virt_addr`, which will cause **cache consistency problems**. If you want to use `output_mem->virt_addr`, you must use `rknn_mem_sync(ctx, mem, RKNN_MEMORY_SYNC_FROM_DEVICE)` to flush the cache."*

实测踩到：不 sync 时 CPU 通过 `virt_addr` 读 RGA 刚写入的内容会读到**陈旧值**（同一份代码两次运行分别读到 `FF 00 00 FF` 与 `00 00 00 00`）。加上 `SYNC_TO_DEVICE`（CPU 写后）/ `SYNC_FROM_DEVICE`（设备写后）后，`00 00 FF` 稳定可复现。

→ **生产影响**：AI 输入由 RGA 写、NPU 读（都是 DMA 设备）**不需要 CPU sync**；但**后处理要 CPU 读 9 路输出** → 走 `rknn_outputs_get()`（runtime 内部管理）而不是自己 `set_io_mem` 绑输出，可绕开手工 flush。

**⑧ 三个必须先知道的布局坑**

1. **输出是 9 路、不是 `[1,84,8400]`**：3 尺度 × (box 64ch raw / cls 80ch / sum 1ch)。**DFL 不在图里**（box 是 4×16 的 raw 分布）→ CPU 要做 `softmax(16)×arange(16)` 求和；**sigmoid 已在图里**（cls 输出直接是 0..1，`zp=-128 scale≈0.0031`）。
2. **`sum` 单通道是"快速筛"开关**：官方 `postprocess.cc:246-253` 先判 `score_sum < thres → continue`，**跳过 80 类遍历与 DFL**。这是官方省 CPU 的核心手法，本项目后处理照抄（§5.5 的 0.095 ms 估算因此仍成立）。
3. **`size_with_stride` 远大于 `size`**：`[1,1,80,80]` 是 `size=6400 / size_with_stride=102400`（**16×**），`[1,1,40,40]` 是 `1600 / 30720`。**若自己按 `size` 分配输出缓冲会踩内存**；用 `rknn_outputs_get` 则不用管。

**关键发现（5 条，全部推翻或修正了 P0 之前的假设）**

1. **单帧 NPU 18–20 ms（最坏 p99 31 ms），不是原假设的"22–29 ms"偏悲观，但也不是"10–15 ms"的乐观**；对 33.33 ms 帧间隔而言 **AI 绝不可能进主链同步路径**（否则 19+18=37 ms 必掉帧）→ 印证 C1。
2. **多核切分对单帧无收益**（1 核 20.6 / 3 核 18.5 ms，2 核反而 22.6 ms），但**多实例并发真并行**（3 核 145.8 fps）→ AI 节点用 **1 个 ctx + 单核掩码**足够（8 fps 只需 5.5% 的核能力）。
3. **零拷贝可以做，但不该为它改模型**：`rknn_inputs_set(UINT8)` 只花 **0.332 ms**（占单帧 1.8%），8 fps 下等于 **0.26% 单核占用**；为省这 0.332 ms 去维护一份改过图的模型不划算。
4. **RGA3 无 `nn` 量化能力**（`imquantize=FAILED`、`improcess+nn` 静默忽略）→ 任何"RGA 顺手出 int8"的设计都不成立，记入 BUG_CASES 候选。
5. **`rknn_create_mem` 是 cacheable**，跨设备/跨 CPU 访问必须 `rknn_mem_sync` → 调试时"数据没写进去"很可能只是没 flush，不是 RGA 失败（本轮就误判过一次）。

**⑨ 依赖落位验证（P1 可直接用）**

```bash
mkdir -p install/rk3588/include/rknn
cp /tmp/rknn_p0/rknn_api.h            install/rk3588/include/rknn/   # 35,551 B
cp /usr/lib/librknnrt.so              install/rk3588/lib/            # 7,259,064 B
g++ -std=c++14 -Wall -Wextra -O2 -I install/rk3588/include/rknn \
    -o /tmp/p0_final_check /tmp/rknn_p0/rknn_probe.cpp -L install/rk3588/lib -lrknnrt
LD_LIBRARY_PATH=install/rk3588/lib /tmp/p0_final_check /tmp/rknn_p0/yolov8n_rk3588.rknn 20 1
```
```
compile_rc=0                        ← -Wall -Wextra 下 0 warning
[probe] sdk: api_version=2.3.0 (c949ad889d@2024-11-07T11:35:33) drv_version=0.9.8
[probe] n_input=1 n_output=9
[probe] create_mem: fd=7 phys=0xff540000 virt=0x7f8010f000 size=1228800 offset=0
[probe] rknn_set_io_mem(ret=0) OK（输入零拷贝可用）
[probe] 拆分: rknn_inputs_set(UINT8)=0.323 ms/次  rknn_run(NPU)=15.208 ms/次
[probe] rknn_run N=20 avg=16.090 ms  min=14.505  p50=15.934  p99=19.185  max=19.185
```
→ `install/rk3588/{include/rknn,lib/librknnrt.so}` 这套路径**可直接给 P1 的 `FindRKNN.cmake` 用**（与 `FindRGA.cmake` 的 `NO_DEFAULT_PATH` 风格一致）。N=20 那次 16.09 ms 比 N=100 的 18.03 ms 偏低，属样本/系统状态差异，**取 N=100 的 18.03 ms 为准**。

**副作用检查**：探针全部在仓库外（`/tmp/rknn_p0/`），`config/` 未改、`crash/` 无新增、`pgrep evs_media` 无残留；仓库工作树**只新增 `install/rk3588/include/rknn/rknn_api.h` 与 `install/rk3588/lib/librknnrt.so`**（`install/` 在 `.gitignore` 内，不入版本控制），C++ / CMake / config **零改动**；探针 `rc=0`。

**结论**：✅ 通过（P0 五项验收全部达成；**未改仓库代码 / CMake / 配置**，按 §2.10 属 **L-B** 文档+取证）。落地结论已回写 `DESIGN_AI.md` §0 C1/C3/C7、§2.1、§5.5、§5.6、§7、§8。

---

### 5.66 L2 · AI 检测节点 P1 骨架落地（`module_ai` 纯透传 + `BUILD_AI_RKNN` 可开可关）（2026-12-06）

**判级**：L-B（新增节点 / 构建目标 / 配置项；默认 OFF，不改基线行为）。
**做了什么**：见 `src/pipeline/module_ai/README.md` §3 与 WORKLOG 2026-12-06 条；这里只记证据。

**1. 默认构建（`BUILD_AI_RKNN=OFF`）**

```bash
python3 -m json.tool config/node.json && python3 -m json.tool config/ai.json   # 两个 JSON 语法 OK
cmake -S . -B out && cmake --build out -j8
# → -- AI: RKNN disabled（platform=rk3588 BUILD_AI_RKNN=OFF）—— AiNode 只有骨架透传
# → BUILD_RC=0；grep -nE 'error|warning' 全量日志：0 条
readelf -d out/lib/libpipeline_api.so | grep NEEDED | grep -c rknn
# → 0（OFF 构建不链 librknnrt，产物与"没有 AI 节点"等价）
```

```bash
./scripts/tests/run_t3_node_json.sh   # ==== T3 node.json 自检结果: passes=116 fails=0 skips=0 ====
./scripts/tests/run_t8_deps.sh        # PASS=17  FAIL=0  SKIP=0 → T8 DEPS: ALL PASS
./scripts/tests/run_t9_osd.sh         # [PASS] 计 256 条 → T9 OSD: ALL PASS
```

T5 的 `test_builder` 不在默认构建里（`src/main/CMakeLists.txt` 的 `add_subdirectory(test)` 是注释）。
为了验这条链，**临时**取消注释 → configure 到 `/tmp/evs-t5` → build `test_builder` → 立刻把
`src/main/CMakeLists.txt` 恢复（`git status --short` 确认该文件无改动）：

```bash
# → ==== T5 builder 自检结果: passes=65 fails=0 skips=2 ====（skips 是既有的两类"跳过"断言）
```

> 首轮跑出 `FAIL: E10 ch0 是 7 节点…`：不是本轮改坏的 —— E10 写死「ch1~ch3 各 3 节点」，
> 而 ch1 自 2026-12-02 起就有 `osd`（4 节点）。**断言随基线漂移而腐烂，但目标不在默认构建里，
> 两周没人跑到**。本轮一并修正（ch0=7 含 ai / ch1=4 含 osd，E11 扩成 `vpss0→ai0→osd0→rtsp0`）。

**2. 4 路冒烟（ch0 摄像头 1080p30 + ch1~ch3 mp4 1024x576@24，ai 节点 `enable=false`）**

```bash
LD_LIBRARY_PATH=out/lib:install/rk3588/lib timeout -s INT 32 out/bin/evs_media config/node.json
```
```
[AiNode] 配置已加载: enable=false src_slot=nv12 model=/opt/edgevision/models/yolov8n.rknn
        input=640x640/rgb888/letterbox target_fps=8 conf=0.35 nms=0.45 max_det=20
        class_filter=1 类 draw=on/2px(0,255,0) report=on/1000ms/only_change
[ai0] enable=false，本节点纯透传（零开销：不装载模型、不碰 NPU）
[ai0] Ai Node Started.
[print0] frame#840 节点合计=18.743 实测=29.86fps     ← 基线（TESTLOG §5.64）18.6–19.2 / 29.3–30.5
[print0] frame#930 节点合计=32.708 实测=29.91fps     ← 与基线的毛刺帧（#90 达 40.47）同类
[print1] frame#750 节点合计=16.843 实测=23.94fps     ← 基线 23.8–24.1
[print2] frame#750 节点合计=7.015  实测=24.07fps
[print3] frame#750 节点合计=16.355 实测=23.82fps
[MemManager] FreeMem: 释放 50 块 / 100 个槽位
[main] FreeMem 完成，进程正常退出
```

| 指标 | 有 ai 节点（`enable=false`） | 同一二进制、配置里删掉 ai 节点 | 结论 |
| --- | --- | --- | --- |
| 线程数 | 28 | 27 | +1 = `AiNode::run()`（预期） |
| VmRSS（运行 9 s 采样） | 116 736 kB | 121 524 kB | 差 4.8 MB < 测量噪声（两次采样时刻不同），**不是泄漏** |
| ch0 fps | 29.70–29.91 | 29.7 量级 | 一致 |

> `ai0` **不出现在** `[print0]` 的耗时表里 = 预期：P1 不接 `NodeProfiler`（透传零开销），P2 才接。
> 退出码 124 是 `timeout` 到点发 SIGINT 的正常返回，进程自身打印的是"FreeMem 完成，进程正常退出"。

**3. `BUILD_AI_RKNN=ON`（在 `/tmp/evs-ai-build` 构建，不入库）**

```bash
cmake -S . -B /tmp/evs-ai-build -DBUILD_AI_RKNN=ON
# → -- Found RKNN: install/rk3588/include/rknn
# → -- AI: RKNN enabled (install/rk3588/lib/librknnrt.so) —— pipeline_api PRIVATE 链接
cmake --build /tmp/evs-ai-build --target evs_media -j8      # MEDIA_BUILD_RC=0
readelf -d /tmp/evs-ai-build/lib/libpipeline_api.so | grep NEEDED
# → NEEDED librknnrt.so（只在 pipeline_api 里；evs_comm / evs_upgrade 不受影响）
```

引擎生命周期探针（`/tmp/p1_ai_probe.cpp`，不入库）三种输入都走"失败降级"、无崩溃：

```
模型 = /usr/share/rknn_demo/mobilenet_ssd.rknn（旧 toolkit 转的）
  init=0 ready=0 err="rknn_init failed(ret=-6) → passthrough"      ← RKNN 自己打 Invalid RKNN format
模型 = /tmp/nonexistent.rknn
  init=0 ready=0 err="模型文件读不到或为空: \"/tmp/nonexistent.rknn\""
模型 = ""（空路径）
  init=0 ready=0 err="模型文件读不到或为空: \"\""
三种情况：submit=0 err="引擎未就绪（init 未成功）" / latest(0)=null / init2=0 / deinit 两次不崩
```

节点级降级（把 `config/ai.json` 的 `enable` 改 true、model 指向上面那份，配置复制到 `/tmp/p1_cfg_on/`）：

```
[AiNode] 配置已加载: enable=true …
[ai0] 预处理后端: rga                                    ← imcheckHeader 通过（im2d 1.9.1_[4]）
[ai0] AiEngine 初始化失败: rknn_init failed(ret=-6) → passthrough（本节点降级为纯透传，不影响上下游）
[ai0] 引擎未就绪，本节点全程透传（原因见上面的启动日志）
[print0] frame#330 节点合计=15.067 实测=29.77fps          ← 视频照常
[print1] frame#270 节点合计=21.863 实测=24.06fps
[MemManager] FreeMem: 释放 50 块 / 100 个槽位 / [main] FreeMem 完成，进程正常退出
```

**未验证（写清楚，别当成通过）**

1. `AiEngine::init` **成功路径**：板端没有 v2.3.0 转出的模型（P0 的 `yolov8n.rknn` 在 `/tmp`，已被清理；
   `rknn_demo` 那份是旧格式 → `Invalid RKNN format`）。P2 第一步必须放回模型再验 `init` + SDK 版本打印。
2. 引用计数（`ready_after_1_deinit` 应为 1）—— 只有 init 成功才走得到，同上。
3. 多通道同时开 AI、`report.detect` 上报、画框 —— P2/P3。

**副作用检查**：`config/ai.json` 与 `/tmp/p1_cfg_on/`、`/tmp/evs-t5`、`/tmp/evs-ai-build`、探针全在 `/tmp`；
仓库 `git status --short` 只有本轮该动的 7 个改动 + 3 个新路径；`src/main/CMakeLists.txt` 已恢复；
`pgrep -x evs_media` 无残留；`crash/` 无新增。

**结论**：✅ P1 通过（`BUILD_AI_RKNN=OFF` 产物等价 + 四项回归全绿 + 4 路 fps/RSS 与基线一致 +
ON 构建可编译可链接可降级）。
### 5.67 L2 · AI 检测节点 P2：推理打通（RGA → rknn_run → DFL 解码 → `"ai"` 槽位）（2026-12-06）

**判级**：L-B（新能力：推理链路首次落地；默认 `enable=false`，不改基线行为）+ 一条有原理含量的
排查（RGA `wstride` 单位）→ 另记 `BUG_CASES` §2.40 / `INTERVIEW` §4.48。

**目的**：把 `DESIGN_AI.md` §7 的 P2 一次做完并留下证据：RGA 预处理（硬化版：RGA 在推理线程）+
`rknn_run` + DFL 解码/NMS + `"ai"` 槽位 + `NodeProfiler`；顺带回答 R2「RGA 分核」这个 P0 未覆盖的悬案。

**1. 模型就位（P1 遗留的"init 成功路径未实测"在这里补）**

```bash
mkdir -p install/rk3588/model
curl -sSL -o install/rk3588/model/yolov8n_rk3588.rknn \
  'https://cdn.jsdelivr.net/gh/Qengineering/YoloV8-NPU@main/rk3588/yolov8n.rknn'
# http=200 size=5683348 time=10.3s   md5=83a34f14f91062f6c9433aadc32a9f9d
```

> 板端 `/opt/edgevision` 与 `/data/edgevision` **都是 root 所有、当前用户不可写**，
> 所以验收用 `install/rk3588/model/`（`.gitignore` 内、不进 git），`config/ai.json` 的 `model`
> 临时指过去；交付仍写 `/opt/edgevision/models/yolov8n.rknn`（与 `data_root` 一致，DESIGN_AI §11 Q1）。

**2. 仓库外全链路探针（`/tmp/p2_ai/ai_pipe_probe.cpp`，不入库）**

素材：`ultralytics/assets@main/im/bus.jpg` → `ffmpeg -vf scale=1920:1080 -pix_fmt nv12`（3,110,400 B）。
探针流程 = 生产流程（NV12(mpp fd) → RGA → `rknn_create_mem` 的 fd → `mem_sync` → `inputs_set(UINT8)`
→ `run` → `outputs_get(want_float=0)` → DFL 解码 + 按类 NMS）。

```
[probe] sdk api=2.3.0 (c949ad889d@2024-11-07T11:35:33) drv=0.9.8
[in] dims=[1,640,640,3] fmt=1 type=2 zp=-128 scale=0.003922
[out] idx=0 dims=[1,64,80,80] ... idx=8 dims=[1,1,20,20]          ← 9 路，通道数与 P0 一致
[probe] RGA 1920x1080(NV12) -> 640x640(RGB888) status=1 avg=1.789 ms
[probe] rknn_mem_sync(FROM_DEVICE) ret=0 首字节=AC 93 77
[probe] inputs_set(UINT8)=0.633 ms/次  rknn_run=23.666 ms/次 (N=50)
[probe] 解码: grids=3 cand=8400 sum_pass=60 raw=45 kept=5 post=8.454 ms(首轮含page-fault)
  [0] cls=0 score=0.887 box=(529,231,111x287) src=(1586,390 334x485)
  [1] cls=5 score=0.860 box=(6,135,629x308)  src=(17,229 1886x520)
  [2] cls=0 score=0.860 ... [3] cls=0 score=0.852 ... [4] cls=0 score=0.604
```

bus.jpg 的真实内容是 **4 个人 + 1 辆公交**，探针给出的正是 `4×cls0 + 1×cls5`，且 bus 的框横跨整幅
（`17,229 1886x520`）→ **解码公式（sum 快速筛 → 类别取最大 → DFL 4×16 → 反 letterbox）成立**。

**3. 顺带修掉的一个真 bug：RGA `wstride` 单位（详见 BUG_CASES §2.40）**

一开始所有「NV12(mpp fd) → RGB888(dst fd)」的 `improcess` 都返回 `0 (FAILED)`，
`RGA_BLIT fail: Invalid argument` 看不出原因；`dmesg` 里才有真相：

```
rga: Only get buffer 1228800 byte from dma_buf_ptr = …, but current image required 3686400 byte
rga: memory param: w = 1920, h = 640, f = RGB888(0x2), size = 0
```

`wstride` 传的是**字节**（640×3=1920），驱动把它当**像素/行**再乘 3 → 要求 3.6 MB。
改成按像素传（640）后一次通过。`ai_preprocess.h/.cpp` 的语义与闸门已同步改正。

**4. RGA 分核（DESIGN_AI §5.6 R2，P0 未覆盖项）—— 结论：不做**

`/tmp/p2_ai/rga_core_probe.cpp`：4 线程 × 300 次 1080p NV12 → 640 RGB888，四种核配置。

```
mode=default  threads=4 throughput=5873.38 job/s  per-thread avg=0.501 ms
mode=core0    threads=4 throughput= 652.85 job/s  per-thread avg=6.025 ms
mode=core1    threads=4 throughput= 617.65 job/s  per-thread avg=6.374 ms
mode=split    threads=4 throughput=1239.55 job/s  per-thread avg=3.171 ms
mode=default  threads=1 throughput= 587.32 job/s  per-thread avg=1.672 ms   ← 单线程三种设置一样
```

- `split`（2 线程 CORE0 + 2 线程 CORE1）**正好是单核的 2 倍**、不设核的 1/4.7 →
  `imconfig(IM_CONFIG_SCHEDULER_CORE, …)` **是线程级**（若是进程级全局，split 会退化成 1 倍）；
- 但**强制单核代价 9 倍**：默认调度已经让驱动把两块 RGA3 并行用满；
- AI 侧占空比 1.4%（8 fps × 1.79 ms）→ **没有任何隔离必要**，`ai_preprocess` 不调 `imconfig`。

**5. 默认构建（OFF）回归 + ON 构建**

```
cmake --build out -j8                    → RC=0，0 warning / 0 error
./scripts/tests/run_t3_node_json.sh      → passes=116 fails=0 skips=0
./scripts/tests/run_t8_deps.sh           → PASS=17 FAIL=0 SKIP=0
./scripts/tests/run_t9_osd.sh            → T9 OSD: ALL PASS
# T5：临时取消 src/main/CMakeLists.txt 的 add_subdirectory(test) 注释 → /tmp/evs-t5
#     ==== T5 builder 自检结果: passes=65 fails=0 skips=2 ====（随后还原，该文件 git status 无改动）
cmake -S . -B /tmp/evs-ai-build -DBUILD_AI_RKNN=ON && cmake --build … --target evs_media -j8
                                         → BUILD_RC=0，0 warning / 0 error
```

**6. 4 路冒烟 + 120 s soak（`ai enable=true`、`class_filter=[]` 全类、模型指向 install 副本）**

```bash
LD_LIBRARY_PATH=/tmp/evs-ai-build/lib:install/rk3588/lib timeout -s INT 120 \
  /tmp/evs-ai-build/bin/evs_media config/node.json
```

```
[ai0] 预处理后端: rga
[ai0] AiEngine 就绪: api_version: 2.3.0 (c949ad889d@2024-11-07T11:35:33), drv_version: 0.9.8，模型 …/yolov8n_rk3588.rknn
[ai] ch0 infer=15.9ms det=2 dropped=0 run=40  out=40/40   rga_fail=0 run_fail=0
[ai] ch0 infer=17.3ms det=2 dropped=0 run=840 out=840/840 rga_fail=0 run_fail=0     ← 120 s 末行
[print0] frame#1560 耗时(ms): vi0=8.220 ai0=0.007 osd0=0.002 rtsp0=8.734 rec0=0.001 | 实测=29.71fps
[MemManager] FreeMem: 释放 50 块 / 150 个槽位
[main] FreeMem 完成，进程正常退出
```

| 指标 | P2（`enable=true`） | P1 基线（`enable=false`，§5.66） | 判定 |
| --- | --- | --- | --- |
| `ai0` 段（主链增量） | **3~12 μs**（780 帧采样，min 0.003 / max 0.012） | 不出现（未接 profiler） | ✅ ≤0.5 ms |
| ch0 fps | 29.34~32.35（多数 30.5+） | 29.70–29.91 | ✅ 不掉 |
| ch1~3 fps | 23.82~24.09 | 23.82–24.09 | ✅ 不变 |
| 线程数 | **29** | 28 | ✅ +1 = 推理线程 |
| `outputs_get`/`release` | **840 / 840**，`rga_fail=0 run_fail=0 dropped=0` | — | ✅ 无泄漏、无降级 |
| 退出账 | `FreeMem 释放 50 块 / 150 槽位` | 50 块 / 100 槽位 | ✅ +50 = 每块的 `"ai"` 槽位 |
| RSS（20 s 内两次采样） | 162 204 → 164 824 kB | 116 736 kB | 差值 = NPU ctx + 模型 + 输入 dma-buf；12 s 内 +2.6 MB 属启动期预热，非逐帧增长（`out` 计数配平可交叉印证） |
| 推理耗时 | 14.5~17.3 ms（P50≈15.9） | — | ✅ ≤25 ms |

**7. 通道级阳性对照（证明"这条链真的在出框"，而不是恒 0）**

- ch0 是摄像头，画面里**没有人**：`class_filter=[0]` 时 200 次推理全 `det=0`（**不是 bug**）；
- 改 `class_filter=[]`（全 80 类）后 20 s 内 `det=1~3` 稳定出现 → 与探针在同一帧素材上
  （`ffmpeg -f v4l2` 抓 `/dev/video0` → 探针）给出的 `cls=62(tv) score=0.488` 对得上；
- 结论：**解码 + 槽位在真实链路里是通的**，`det=0` 是场景里没 person。

**8. 抽帧频率的一个实测偏差（写清口径）**

`target_fps=8` → 间隔 125 ms，但判据只能在**帧到达时**做，30 fps 的 33.3 ms 栅格把 125 ms 落成
133 ms：**无容差实测 7.0 fps（120 s / 840 次）**；加 10% 容差（`interval - interval/10`）后
25 s 内 160 次 ≈ **7.5 fps**（理论值 133 ms → 7.5）。§5.6 验收口径「8 fps × 20 s ≈ 160 ± 10%」
应读作 **≈150**；要精确 8 fps 得按"下一帧应到时刻"调度（P4）。

**副作用检查**：探针与 3 个构建目录都在 `/tmp`；`config/ai.json` 已还原（`enable=false` +
`/opt/edgevision/models/yolov8n.rknn` + `class_filter=[0]`）；`src/main/CMakeLists.txt` 已还原；
`pgrep -af evs_media` 无残留；`crash/` 无新增；`git status --short` 只有本轮该动的路径。

**结论**：✅ P2 通过（推理打通 + 五项验收判据全达成 + 回归全绿 + 退出账干净）。
遗留（已写进模块 README §6）：多路 AI 未压测、crash 隔离未验证、模型是社区转换版。



### 5.68 L2 · AI 检测节点：四路压测（抓到 B41）+ 故障隔离（熔断 / 看门狗 / 异常兜底）（2026-12-06）

**判级**：**L-C**（改了基线行为：`ai_preprocess.cpp` 的参数闸门 + `ai_engine` 新增熔断/看门狗；
并修掉一个 P1 级 bug）→ 另记 `BUG_CASES` §2.41 / `INTERVIEW` §4.49（bug）与 §4.50（隔离设计）。

**目的**：把 P2 留下的两项（模块 README §6 限制 2 / 3）做完并留证据 —— **多路 AI 压测**、
**推理线程 crash 隔离**。

**1. 压测配置（不动仓库 `config/`）**

```bash
cp config/*.json /tmp/ai4cfg/          # 副本
# 用 python 就地改：ai.json → enable=true / model=install/rk3588/model/yolov8n_rk3588.rknn /
#                   class_filter=[]；node.json → ch1~3 的 nodes[] 在 vi 之后插 ai（include ai.json）
# 结果：ch0 vi→vpss→ai→osd→push→record→print；ch1 vi→ai→osd→push→print；
#       ch2/ch3 vi→ai→push→print
LD_LIBRARY_PATH=/tmp/evs-ai-build/lib:install/rk3588/lib \
  timeout -s INT 120 /tmp/evs-ai-build/bin/evs_media /tmp/ai4cfg/node.json
```

> `include` 的路径解析基准是**主配置文件所在目录**（`node_config_manager.cpp` `ExpandInclude`），
> 所以整份 `config/` 一起拷贝就能跑，不必改仓库文件。仓库 `config/node.json` 保持
> ch0 单路 + `enable=false` 不变。

**2. 首轮（未修复前）：三路每帧失败，视频却完全正常**

```
[ai] ch0 infer=15.7ms det=2 dropped=0 run=800  out=800/800  rga_fail=2588 run_fail=0
[ai] ch3 RGA 预处理失败（nv12_to_rgb888: 参数越界（fd 28→75，src 1024x576 stride 1024，
         dst 640x640 stride 640，rect (0,140) 640x360)），本帧跳过（累计 2600）
[print0] … 实测=30.26fps   [print1..3] … 实测=23.83~23.84fps
[MemManager] FreeMem: 释放 50 块 / 150 个槽位
```

`run` 是全局计数，120 s 只到 880（≈ 单路 7.3 fps），`rga_fail=2846`。根因 = 闸门用
`dst_h > src_h` 拿 **画布**（640×640）比 **源**（576 高），而 letterbox 真正落笔的是 640×360。
详见 `BUG_CASES` §2.41。**这段留在这里的意义**：`fps` 全绿、退出账干净、日志只打 3 行，
只看"视频好不好"永远发现不了它 —— 判据只能是 `run` 增速与 `rga_fail`。

**3. 修复后四路 120 s（终值）**

| 指标 | 单路（§5.67） | **四路（本轮）** | 判定 |
| --- | --- | --- | --- |
| 全局推理次数 | 840 / 120 s | **3 760 / 120 s = 31.3/s（≈4×7.8）** | ✅ 四路都在推理 |
| 每路 `infer` | 15.9~17.3 ms | **15.3~18.5 ms** | ✅ 单 worker 串行、≤25 ms |
| `dropped` / `rga_fail` / `run_fail` | 0 / 0 / 0 | **0 / 0 / 0** | ✅ 无背压、无降级 |
| `out` 取放配平 | 840 / 840 | **3760 / 3760** | ✅ 无 NPU 输出泄漏 |
| fps | ch0 29.7~30.6；ch1~3 23.8~24.1 | **ch0 29.48~30.60；ch1 23.96 / ch2 24.09 / ch3 23.82** | ✅ 不掉 |
| 线程数 | 29 | **32** | ✅ +3 = 新增三条链路的节点线程 |
| RSS | 162~165 MB | **169.4 MB**（`VmRSS 173 464 kB`） | 增量 = 3 个 FFmpeg 解码上下文 |
| AI 线程 | — | **nice=10；CPU 12.5 s / 120 s ≈ 10% 单核** | ✅ `setpriority` 让 CPU 生效 |
| 退出账 | 50 块 / 150 槽位 | **50 块 / 150 槽位** + `[main] FreeMem 完成，进程正常退出` | ✅ 无残留 |

**4. 故障隔离（`ai_engine.{h,cpp}` 新增三层）**

| 层 | 机制 | 复现命令 | 实测日志 |
| --- | --- | --- | --- |
| ① 异常兜底 | `WorkerMain()` 里 `try/catch(...)`（C++ 异常跨线程 = `terminate`），本帧丢弃 + `fail_exc`；池块靠**幂等** `Release()` 归还 | 代码路径 | — |
| ② 熔断 | **连续** 50 帧失败（RGA/run/get/异常）→ `degraded`、清 pending（还块）与 latest、`submit()` 恒 false；发布点 `if (!degraded)` 挡住"晚到成功" | `EVS_AI_FAULT=run` / `=rga` | `[ai] 熔断：连续 50 帧推不出结果（… 累计 rga=50 run=0 get=0 exc=0）→ 本进程关闭 AI，视频继续透传` |
| ③ 看门狗 | `submit()` 检查 `busy_since_us`：单帧 >3 s 判卡死 → `TripHang()`：`detach` + 熔断 + **ctx 有意不销毁** | `EVS_AI_FAULT=hang:8000` | `[ai] 看门狗：推理线程单帧已 3006/3007 ms 未返回（阈值 3000 ms）→ 判卡死…` |

三种注入的共同结果：**视频 fps 不掉**（四路照常 30/24 fps）、四路各打一条
`[aiX] 引擎拒绝提交（已熔断：连续失败或卡死，本进程转纯透传，重启才会重试）`、
退出账 `FreeMem 释放 50 块 / 100 槽位`（从未发布结果 ⇒ 没有 `"ai"` 槽位）、
`[main] FreeMem 完成，进程正常退出`；`hang` 那轮 `deinit` 额外打
`[ai] 注意：因看门狗放弃过推理线程，本次不销毁 rknn ctx（有意泄漏，避免 UAF；重启进程回收）`。

> **第一版实现的两个瑕疵（已修，留档）**：① 被放弃的线程 8 s 后跑完仍把结果写回 `latest`
> （下游会用冻结的框一直画）→ `FreeMem` 从 `100 槽位` 变 `150 槽位` 暴露，已在发布点加
> `if (!impl->degraded)`；② 故障注入的 RGA 失败日志是空括号 `（ ）` → 补成
> `（故障注入 EVS_AI_FAULT=rga）`。

**5. 回归**

```
cmake --build /tmp/evs-ai-build --target evs_media -j8   # ON：0 warning
cmake --build out -j8                                   # OFF：0 warning
./scripts/tests/run_t3_node_json.sh   # passes=116 fails=0
./scripts/tests/run_t8_deps.sh        # PASS=17 FAIL=0
./scripts/tests/run_t9_osd.sh         # T9 OSD: ALL PASS
# T5（目标不在默认构建）：临时打开 src/main/CMakeLists.txt:103 → /tmp/evs-t5b 构建 test_builder
#   ==== T5 builder 自检结果: passes=65 fails=0 skips=2 ====（跑完 git checkout 还原，git status 为空）
# 默认配置（enable=false）15 s 冒烟：
#   [ai] 行数 = 0；实测 29.82 / 23.81 / 23.70 / 23.67 fps；FreeMem 50 块 / 100 槽位
```

即：`enable=false` 时行为与 P1 基线一致（零 `[ai]` 日志、账目相同），`enable=true` 四路推理不掉帧。

**副作用检查**：压测配置在 `/tmp/ai4cfg/`（未入库）、构建在 `/tmp/evs-ai-build` 与 `/tmp/evs-t5b`；
仓库 `config/node.json` / `config/ai.json` 未改；`src/main/CMakeLists.txt` 已还原（`git status` 为空）；
`pgrep -af evs_media` 无残留；`git status --short` 只有本轮该动的路径。

**结论**：✅ 多路压测 + 故障隔离两项达成，并顺带修掉 B41（P1：多路下"只有一路出框"）。
遗留：>4 路 / 30 min 长稳未做；`SIGSEGV` 类**进程级**崩溃同进程内无法隔离
（靠 `crash_handler` 抓 core + systemd 重启；要"一秒不断"只能按 DESIGN_AI §3.5 形态 D 拆进程）。

### 5.69 L2 · AI 检测节点 P3：画框（Y 平面）+ `report.detect` 上报（2026-12-06）

**1. 改了什么**

| 文件 | 改动 |
| --- | --- |
| `src/comm/protocol/media.json` | `reports[]` 加 `0x01A6 kReportDetect`（suffix `detect`、qos 0、retain 0） |
| `src/comm/protocol/media_protocol_gen.{h,cpp}` | codegen 重生成（`--check` 绿） |
| `src/comm/comm_base.{h,cpp}` | 新增 `SendTo` / `SendTextTo` + 可选钩子 `DoSendTo`（基类默认"不支持"） |
| `src/comm/mqtt_comm.{h,cpp}` | 实现 `DoSendTo`；`DoSend` 改为委托它（两条路校验/QoS 一致）；发布主题禁 `#`/`+` |
| `src/pipeline/module_ai/ai_types.h` | 新增 `AiReport`（ch / w·h / ts / infer_ms / dropped / boxes） |
| `src/pipeline/module_ai/module_ai.{h,cpp}` | `DrawBoxes` + `RgbToY`；上报队列（32 条有界）+ 节流；`drain_reports()`；诊断行 |
| `src/main/media/media_command_bridge.{h,cpp}` | `collect_ai` + `publish_reports()`；`drain()` 里先发上报；`NowEpochMs()` |
| `config/ai.json` / `config/README.md` | 注释从"P3 待做"改为"P3 已接线" |

**2. 构建（OFF / ON 各一遍，0 warning）**

```
cmake --build out -j8                   # OFF → rc=0，warning 0
cmake -S . -B /tmp/evs-ai-build -DBUILD_AI_RKNN=ON && cmake --build /tmp/evs-ai-build -j8   # rc=0，warning 0
python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json --check   # OK（11 条命令 + 7 条上报）
```

**3. 画框：像素探针（仓库外 `/tmp/p3_draw_probe.cpp`，链 `pipeline_api` 直接调静态函数）**

```
g++ -std=c++14 -O2 -I src/pipeline/module_ai -I src/pipeline -I src/common -I src/common/MemManager \
    /tmp/p3_draw_probe.cpp -o /tmp/p3_draw_probe -L /tmp/evs-ai-build/lib -lpipeline_api -lframe_pool_api
LD_LIBRARY_PATH=/tmp/evs-ai-build/lib:install/rk3588/lib /tmp/p3_draw_probe
```

结果：**17/17 PASS** —— `RgbToY(0,255,0)=149`；四角、上下边各 2 行、左右边各 2 列；
框内 20 保持原值（只画边框）；框外不碰；越界框按帧边界裁剪；帧外框写入 **0 像素**；
8×8 小框 + `thickness=20` 写入 **64 px**（线宽被夹到 4，不糊成实心）；
非 NV12 帧 / 空框列表返回 0。

**4. 端到端（四路配置 `/tmp/ai4cfg`，AI ON 构建，broker + `mosquitto_sub`）**

| 项 | 结果 |
| --- | --- |
| 上报条数 | 16 s 收 **36 条**（23 条带框）；字段/结构断言脚本 `/tmp/p3_rep_assert.py` → **0 失败** |
| 报文 | `{"v":1,"component":"media","action":422,"ts":1796551769700,"msg":{"ch":0,"w":1920,"h":1080,"frame_ts":1796551769628,"infer_ms":15.4,"dropped":0,"boxes":[…]}}` |
| 时间基准 | `ts` 与 `frame_ts` **同为 epoch ms**（差 72 ms ≈ 1~3 帧；第一版 `ts` 用了 `steady_clock`=6.6e6，已修 —— 档案 `BUG_CASES` §2.42 / `INTERVIEW` §4.51） |
| 画框计数 | `[ai0] draw=439 帧 上报入队=13 条（丢弃 0，待发 0）`；`draw.enable=false` 的 A/B 组 `draw=0 帧` |
| 主链成本 | `[print0] ai0=0.042`（含画框；P2 时 4~26 μs） |
| fps | ch0 **29.63** / ch1~3 **23.83~23.99**（与 §5.68 四路基线一致，不掉） |
| 退出账 | `FreeMem 释放 50 块 / 150 个槽位` + `[main] FreeMem 完成，进程正常退出` |

**5. 画框真的进画面了（编码后抓帧）**：把 `draw` 临时改成 `thickness=20 / color="255,255,255"`
（Y=255），ffmpeg 抓 `rtsp://127.0.0.1:8550/live/ch0` 一帧 gray，统计「连续 ≥100 像素且 ≥240」的行：

```
帧 1：亮行 73，连续块 4
   y=342..361（20 行） x=338 起 长度=955      ← 上报框 x=323,y=276,w=972,h=791 的上边
   y=713..732（20 行） x=1273 起 长度=397     ← 第二个框 x=1252,y=704,w=421,h=367 的上边
   y=1039..1063（25 行） x=338 起 长度=975    ← 第一个框的下边
```

20 行连续 = `thickness=20`，起止与上报坐标吻合 ⇒ 框确实经 `push` 编码进了 RTSP/录像。

**6. 回归**

```
./scripts/tests/run_t2_node_config.sh   # ALL PASS (fails=0)
./scripts/tests/run_t3_node_json.sh     # passes=116 fails=0 skips=0
./scripts/tests/run_t5_builder.sh       # passes=65 fails=0 skips=2（临时打开 add_subdirectory(test)，跑完还原）
./scripts/tests/run_t6_comm.sh          # 全部通过（fail=0）—— 本次**带 broker** 跑，MQTT 收发全走通
./scripts/tests/run_t8_deps.sh          # PASS=17 FAIL=0 SKIP=0
./scripts/tests/run_t9_osd.sh           # T9 OSD: ALL PASS
# 默认配置（enable=false）+ OFF 构建 16 s 冒烟：只有 3 行 [ai0]（started/透传/stopped），无运行期 AI 行
```

**副作用检查**：`src/main/CMakeLists.txt` 跑完 T5 已还原（`git diff` 为空）；压测/验证配置全在
`/tmp/ai4cfg`、`/tmp/p3cfg_nodraw`、`/tmp/p3cfg_thick`（未入库）；broker / `mosquitto_sub` / `evs_media`
全部已收（`pgrep` 无残留）；顺手把上一轮误落在文件末尾的 3 行「记录规矩」编号列表归位成 §6。

**结论**：✅ P3 两项（画框 + `report.detect`）达成；离线 6 套回归全绿；默认配置行为不变。
遗留：P4 剩余（抽帧抖动 / 320 输入 / `run_t11_ai.sh`）、框上文字（M2）、`report` 方向只发不收。

---

### 5.70 L2 · 「配好了却没框」三层静默降级：定位 + 修复（2026-12-06）

用户报"按 `config/ai.json`（`enable=true` / `draw.enable=true`）跑了，画面没有框"。**实跑复现 + 逐层取证**：

| # | 复现动作 | 观察 | 判定 |
| --- | --- | --- | --- |
| 1 | `out/bin/evs_media config/node.json`（默认 `make` 产物） | `[ai0] AiEngine 初始化失败: 本构建未启用 RKNN（EVS_ENABLE_RKNN 未定义…）` → `[ai0] 引擎未就绪，本节点全程透传` | **`out/CMakeCache.txt` 是 `BUILD_AI_RKNN=OFF`**；`make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON"` 对已 configure 的目录**静默不生效**（`build` 目标只在 `$(BUILD)/Makefile` 缺失时才 configure） |
| 2 | 查依赖 | `/opt/edgevision/models/` **不存在**；真实模型在 `install/rk3588/model/yolov8n_rk3588.rknn` | `config/ai.json` 的 `model` 默认值在本机读不到 → 同样降级（P3 验收用的是 `/tmp/ai4cfg` 临时配置，掩盖了这一条） |
| 3 | `make ... reconfigure` 后跑默认配置（ch0 = `/dev/video0`） | `[ai0] AiEngine 就绪: api_version 2.3.0 … drv 0.9.8`、`[ai] ch0 infer=16.0ms det=0 run=120 rga_fail=0`、`[ai0] draw=0 帧` | 引擎正常，**画面里没有人**（`class_filter=[0]` 只算 person）→ 无框可画 |
| 4 | 期间我改注释写了 `${REPO}` | `[main] 配置加载失败: … _comment[19]: 无法解析引用 ${REPO}（路径不存在）`，进程 `rc=1` | 新 bug（B43）：`_comment` 也做变量展开，整份配置被拒 |

**修复**：`make info` 打印 `BUILD_AI_RKNN`（静默开关变可观察）；`config/ai.json` 的 `model` 指向本机真实副本、
`thickness` 2→4、注释写死"必须 `reconfigure`"与"只有 ch0 插了 ai 节点"；`module_ai/README.md` 新增 **§5.1 四步排查表**；
`config/README.md` §5.7 增加"`_comment` 也会被展开"规则行；注释里的 `${REPO}` 改 `<仓库根>`
（档案：BUG_CASES §2.43 / INTERVIEW §4.52）。

**画框闭环验证（确定性，不依赖抓帧时机）**

```bash
# /tmp/fixcfg2：vi(file:test1.mp4, 1024x576) → ai(默认 config/ai.json) → record(nv12) → push
out/bin/evs_media /tmp/fixcfg2/node.json     # 8 s
[ai0] draw=3 帧 上报入队=0 条（丢弃 0，待发 0）        # ← 本次只有 3 帧检测到人
# 扫 /tmp/fixrec/*.nv12 的 Y 平面（判据：Y=149±2 且水平段>=60px、垂直段>=60px）
命中 ch0_20261206_183336.nv12 帧#10 bbox x=0..319 y=141..493 长段行数=8 垂直段列数=8
命中 ch0_20261206_183336.nv12 帧#11 同上
命中 ch0_20261206_183336.nv12 帧#12 同上
总计命中 4 帧（另一帧 1 行 12 px 是画面自然同灰度噪声，判据放宽所致）
```

8 行 / 8 列 = **上下各 4 行 + 左右各 4 列**，与 `thickness=4` 精确吻合 ⇒ 框真写在 NV12 的 Y 平面上，
且经 `record` 原帧落盘可见（不需要 RTSP 编码、不依赖抓帧时刻）。

**构建/回归**：`make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON" reconfigure && make media` → `rc=0`、
`grep -c warning` = **0**；`make info | grep BUILD_AI_RKNN` → `ON`；`config/ai.json`/`fixcfg2/node.json` 均可 `json.load`。

**副作用**：`out/` 现在是 **ON** 构建（原来是 OFF）——这是本轮为了让用户直接看到框而做的环境变更，不影响仓库。
验证配置全在 `/tmp/fixcfg`、`/tmp/fixcfg2`、`/tmp/fixrec`（未入库）；无残留进程。

**结论**：画框功能本身正确（P3 逻辑无损），"看不到框"全部来自**前置条件**。遗留：把 §5.1 的四步排查做成
`run_t11_ai.sh` 的 self-check（P4）。

### 5.71 L2 · AI P4：抽帧 deadline 累加 + `run_t11_ai.sh` 落地（2026-12-06）

**① 抽帧漂移：一个被"容差"掩盖的调度错误**

旧判据（`module_ai.cpp` 原 543 行附近）：

```cpp
if (now_us - last_submit_us_ >= due_us) {   // due_us = interval - interval/10
  /* submit */
  last_submit_us_ = now_us;                  // ★ 每次把"这次晚了多少"丢掉
}
```

我们只能在**帧到达时**判断，提交时刻被帧栅格量化。30 fps 源（33.3 ms 栅格）下 `target_fps=8`
（125 ms）永远落在第 4 格（133.3 ms）：`125/33.3 = 3.75 → 取 4`。`last = now` 让这个 8.3 ms
误差**每一拍都重新吃一遍**，于是稳态 7.5 fps；加 10% 容差只是把它从 7.0 抬到 7.5，抬不回 8.0。

改法：`AiNode::ShouldSubmit(now_us, interval_us, &next_due_us)`（纯函数，`module_ai.cpp` 顶部）：

| 情形 | 行为 |
| --- | --- |
| `next_due_us == 0` | 首帧立即提交，`next_due = now + interval` |
| `now < next_due` | 跳过（不提交） |
| 到点 | 提交，`next_due += interval`（**不是** `now + interval`，误差不再累积） |
| `next_due` 落后超过一个间隔 | 提交 + `next_due = now + interval`（长时间没帧 / 引擎连续拒绝 → **重新对齐，不补跑**） |
| `interval == 0` / 空指针 | `false`（防每帧提交 / 除零） |

**② 模拟证据（`test_ai` D7/D8，同一段 600 帧栅格跑新旧两套算法）**

```
D7 [PASS] deadline 累加：20 s 提交 160 次（8.0 fps，长期无漂移）
D8 [PASS] 旧算法 last=now：同一栅格只有 150 次（7.5 fps）—— 漂移可复现
```

**③ 实跑证据（`run_t11_ai.sh --run 10`，ch0 自动换成 `build/file/test1.mp4` 1024x576@24）**

```
[ai0] AiEngine 就绪: api_version: 2.3.0 …, drv_version: 0.9.8
[ai]  ch0 infer=21.7ms det=0 dropped=0 run=80 out=80/80 rga_fail=0 run_fail=0     ← 80 次 / 10 s = 8.0 fps
[ai0] draw=3 帧 上报入队=0 条（丢弃 0，待发 0）                                    ← 真的画到了像素
```

> `det=` 是**该次**推理（第 40/80 次）的框数、不是窗口累计 —— `det=0` 只代表那一帧没目标；
> 整段有没有目标看 `draw=`（只有 `DrawBoxes() > 0` 才 `++`）。脚本第 17/18 条按这个语义断言。

**④ 新增验收脚本 `scripts/tests/run_t11_ai.sh`（5 步）**

| 步 | 断言 | 结果 |
| --- | --- | --- |
| 1 | `cmake --build out --target test_ai` | RC=0，0 warning |
| 2 | `test_ai` 76 项（A 配置 36 / B 亮度 6 / C 画框 15 / D 调度 11 / E 节点 8） | **76 PASS / 0 FAIL** |
| 3 | 构建开关 ↔ `libpipeline_api.so` 的 `librknnrt`；`common_api` / `evs_comm` 不许带 | 4 PASS（ON 构建） |
| 4 | `config/ai.json` / `node.json` 自检（JSON / 32 倍数 / 只有 ch0 有 ai / 走 include） | 7 PASS |
| 5 | `--run 10` 实跑：`AiEngine 就绪` + 8.0 fps + `draw>0` | 4 PASS |
| 合计 | | **93 PASS / 0 FAIL / 0 SKIP** |

**⑤ T8 加 RKNN 边界断言（`run_t8_deps.sh` 17~19）**

`BUILD_AI_RKNN=ON` 必须 `DT_NEEDED librknnrt`、OFF 必须没有；`libcommon_api.so` 与 `evs_comm`
都不许带 `librknnrt`（与 MPP / RGA / FreeType 同一条纪律）。T8 现在 **20 项 PASS / 0 FAIL**。

**⑥ 320 输入：通路就绪、缺模型（诚实结论）**

`ai_engine.cpp:491` 是 `impl_->cfg.input.width = in_w;`（注释「以模型为准」），stride 也按
`in_w / grid_w` 自适应。所以配置写 320 不会错（A12 断言），但也**不会变快** —— RGA 仍按模型的
640 出图。要真正省一半 NPU 时间必须换 320 转出的 `.rknn`；本机 `install/rk3588/model/` 只有
640 模型，板上没有 rknn-toolkit2 → 保持"通路就绪 / 缺模型"，不虚报。

**副作用 / 现场**：`out/` 仍是 `BUILD_AI_RKNN=ON`；临时配置在 `/tmp/t11_cfg`（未入库）；
`record` 已 disabled → 无录像残留；`pgrep evs_media` 空（无残留进程）。

### 5.72 L2 · AI M2-1：跟踪补帧（8 fps 检测 → 30 fps 画框）（2026-12-06）

**① 问题：不是精度，是观感**

抽帧 8 fps（125 ms 一拍）+ 画面 30 fps（33 ms 一帧）。P3 的画法是"每帧把**上一次**的检测框原样画上去"：

| 时刻（ms） | 0 | 33 | 66 | 99 | 125 |
| --- | --- | --- | --- | --- | --- |
| 检测结果 | 人在 x=100 | — | — | — | 人在 x=125 |
| P3 画出的框 | x=100 | x=100 | x=100 | x=100 | x=125（**突然跳 25 px**） |

中间三帧框完全不动 → 录像里"一顿一顿"。这是 DESIGN_AI §6.1 M1 明确留下的尾巴（"M2 上跟踪补帧"）。

**② 做法：`ai_track.{h,cpp}`（纯 CPU / 零新库 / 可单测）**

`TrackManager` = **SORT 最简形态**，两条路径分开：

| 入口 | 频率 | 做什么 |
| --- | --- | --- |
| `Update(dets, ts_ms)` | 8 fps（**只在 `fresh` 结果上**） | 同类别 + IOU ≥ `iou_threshold` 的检测↔轨迹按 IOU 降序**贪心**配对（NMS 输出顺序不稳定，靠排序不靠下标）→ 更新位置/尺寸/命中数，速度 `v = 0.6×v_old + 0.4×v_new`（`v_new = Δ中心 / 真实帧时间差`）；配不上的检测建新轨迹（受 `max_tracks`）；配不上的轨迹 `misses++`，静默 > `lost_ms` 才删 |
| `Predict(now_ms)` | 30 fps（每帧） | 每条轨迹按 `now_ms − last_seen` 匀速外推，位移上限 `max_predict_ms`（目标离场后框停在 `last + v×cap`，不飞出画面） |

节点侧（`module_ai.cpp`）新增 `SelectDrawBoxes(raw, track_on, tracker, now_ms, out)`：
`track_on` 时用外推轨迹、**上报仍发 `latest->boxes`（检测原框）**；轨迹表为空（第一拍 / 刚 stop）
退回 raw（否则首次检测会丢一帧）。`Update` 的 `ts_ms` 传**帧采集时间**（`FrameBuffer::timestamp_ms`），
不传 `now_us`（处理延迟会污染速度）。

**③ 为什么不叫 ByteTrack（诚实记录）**

ByteTrack 两大件都用不上：① 卡尔曼（8 维 + 协方差）—— `max_det=20` ⇒ 一次关联 ≤ 20×64 次 IOU，
贪心是 μs 级，比矩阵运算还便宜，且**不必引入 Eigen**（硬约束 2 不许加 `install/` 外的库）；
② 低分框二次关联 —— 它的价值是"遮挡后接上轨迹 ID"，而我们只在**画框**上用轨迹（上报发检测原框），
接不上最坏丢一帧框。所以代码 / 文档 / 日志一律写"跟踪补帧"，不写 ByteTrack。

**④ 断言与实跑**

| 项 | 结果 |
| --- | --- |
| `test_ai` 离线断言 | **101 项全过**（原 76 + A37~A40 配置 4 + **F1~F21 跟踪 21**：IOU 数值 1/0/1⁄3/零面积、建轨迹与 ID 稳定、外推数值（vx=0.12 px/ms → 62 ms 后 x=132）、上限截断（→ x=185）、类别不关联、不相交新建、`lost_ms` 400 保留/600 删、漏检一拍仍外推（→ x=134）、`min_hits=2`、`max_tracks` 截断、检测顺序颠倒 ID 跟目标走、`SelectDrawBoxes` 三条路径、`Reset`/`SetCfg`） |
| `run_t11_ai.sh` 新增 | 12t（track 六字段齐全）、12u（数值区间），共 **120 PASS / 0 FAIL / 0 SKIP** |
| 实跑（`--run 20`，ch0=`test1.mp4` 1024×576@24） | `[AiNode] 配置已加载 … track=on/iou0.3/lost500ms/predict500ms/hits1`；`[ai] ch0 infer=22.6ms det=0 dropped=0 **run=160 out=160/160**`（20 s ⇒ **8.0 fps**）；`[ai0] draw=12 帧(**轨迹 12**) 上报入队=0 条 轨迹=0`；收尾 `FreeMem 50 块 / 150 槽位` + `进程正常退出`，`pgrep evs_media` 空 |

**⑤ 一次自查纠错（留档，避免下次重复）**

F16（"检测顺序颠倒 ID 不变"）第一版把第二个目标写成 `x=402`（目标在 `x=500`，位移 98 px），
两框交集只剩 2 px ⇒ IOU≈0.01 < 0.3 ⇒ 判成"新目标"、断言失败。说明**断言的输入也要算 IOU**，
不是"看起来在附近就行"；改成 `x=498`（移 2 px，IOU≈0.96）后通过。测试失败先怀疑测试输入，
但**必须先算出预期值再改**（否则就是把断言改成迁就实现）。

**⑥ 边界（不虚报）**

* 只有**画框**吃上了补帧；上报/协议**没加** `track_id` 字段（加字段要动 `media.json` 协议表 + codegen，
  属独立任务）；
* 框上文字（ID 标签）没做：需要 freetype 字模，`module_ai` 目前不链 FreeType（属 M2-2 OSD 动态元素）；
* 匀速外推对**突然变向**的目标会短暂过冲（最多 `max_predict_ms`），`ious` 关联本身不做轨迹平滑
  （平滑会加重滞后，与目标相反）；
* 本次 `infer=22.6 ms` 高于 P4 的 15~17 ms（同一素材、机器上同时有别的构建/测试），抽帧仍稳定 8.0 fps。

档案：`docs/design/DESIGN_AI.md` §3.3 第 4 项 + §7 M2 表 + §12 · 模块 `README` §6.5 · `WORKLOG` 2026-12-06。

### 5.73 L2 · OSD `ai` 元素（M2-2）：AI 检测框 + 标签文字落到 OSD 侧（2026-12-06）

**① 为什么不是"改 `OsdParams` 三条链"（纠正 M2 表里的原判断）**

DESIGN_AI §7 的 M2 表原来写"要改 `OsdParams` 参数模型 + 校验 + 回写三条链"。动手后确认：
`raw_` → `ParseOsdSegment` → 快照 → `ApplyPatch` → `Persist` 这四条路径**全是类型无关**的
（元素类型本来就是数据驱动的）。所以正确做法是**加一个元素类型** `type: "ai"`——
三条链一行都不用改，热更寻址（`selector:"ai"`）/ 关机回写 `config/osd.json` 那段
**自动**就有。绘制期唯一新增的动作是"从块的 `kAiResultSlot` 槽位读 `AiResult`"。

**② 数据怎么流**

| 环节 | 谁做 | 频率 | 关键点 |
| --- | --- | --- | --- |
| 挂结果 | `AiNode`：`set_ptr<AiResult*>(kAiResultSlot, new AiResult(*latest))` | **每帧**（不只推理那帧） | 槽位即所有权，同名覆盖由 `MemMeta` 释放 |
| 读结果 | `OsdNode::run()`：`data<AiResult*>(kAiResultSlot)` | 每帧，**仅当 `cfg->needs_ai()`** | 不配 `ai` 元素 → 连哈希查找都不做（零额外开销） |
| 画 | `osd_ai_draw.cpp::OsdAiDraw`（纯函数） | 每帧 | 框 → `pre::FrameDrawer::draw_box`；标签 → `pre::OsdRenderer`（**不写第二套 YUV 循环**） |

槽位名两侧共用 `ai_types.h` 的 `kAiResultSlot`：一边写 `"ai"`、一边读 `"ai "` 这种拼写
错误在运行期只表现成"画不出框"，很难查。

**③ 改动**

| 文件 | 改了什么 |
| --- | --- |
| `src/pipeline/module_osd/osd_ai_draw.{h,cpp}` | **新增**：COCO 80 类名表 + `OsdAiLabelText`（4 种标签模式）+ `OsdAiDraw`（遍历 boxes 画框 + 标签，返回画上的框数） |
| `osd_params.{h,cpp}` | `OsdElementType::AI` + 字段 `label_mode`/`max_labels` + `OsdConfig::needs_ai()`；解析/校验/`OsdElementTypeName`/选择器类型表（5→6） |
| `module_osd.{h,cpp}` | `draw_once(fb, const AiResult*)` 重载、`draw_frame/draw_element` 多一个 `ai` 参数、`run()` 取槽位 + `ai_box_total()` 计数 + 连续 60 帧无槽位才告警一次（冷启动不误报） |
| `module_ai/ai_types.h` + `module_ai.cpp` | `constexpr const char *kAiResultSlot = "ai"`，AiNode 挂槽位时改用它 |
| `config/osd.json` | ch0 加 `id:"ai"` 元素，**默认 `enable:false`**（注释写明与 `ai.json` 的 `draw.enable` 二选一） |
| `src/pipeline/CMakeLists.txt` | `osd_ai_draw.cpp` 进 `pipeline_api` |
| `scripts/tests/t9_osd.cpp` | **O 段 51 项**（解析 / 纯函数 / 像素 / 计数 / 越界 / enable 语义） |

**④ 验收**

| 项 | 结果 |
| --- | --- |
| `test_osd` | **307 PASS / 0 FAIL**（原 256 + O 段 51）；`make` 全量 **0 warning** |
| O 段覆盖 | O1 默认值（`label_mode=2`/`max_labels=10`/`thickness=2`/`needs_ai()=true`）· O2 `label` 四取值 → mode 0/1/2/3 · O3 非法 `label`（写静态文本）被拒且错误串带可用取值 · O4 `max_labels` 0/101 拒、1 收 · O5 空心框 `thickness=0` 拒 / `filled=true` 收 · O6 热更 `selector:"ai"` 命中 + 关掉后 `needs_ai()=false` · O7 `needs_ai()` 只看生效元素 · O8 COCO 名（person/car/toothbrush/越界 `cls80`/`cls-1`）· O9 四种标签字符串（`person 0.87`）· O10 无结果 → **帧 0 字节改动** · O11 空 boxes → 同上且不误报告警 · O12 框角=颜色（Y+UV）、框内原样、右下角几何对齐 `DetBox` · O13 三框都画 + 计数 3 → 6 · O14 越界框裁剪不崩 · O15 `enable=false` 喂结果也不动像素 |
| 实跑 ①（`test1.mp4` 1024×576@24，`conf=0.35` `class_filter=[0]`，`ai.json` `draw.enable=false` + `osd.json` ai 元素 `enable=true`） | 启动 `[OsdNode] … 元素=2（text=1 … ai=1）` + `ai 元素: 从块上 "ai" 槽位读检测结果`；`[ai] det=0`（这段素材在 8 s 内没检出 person）但 `[osd0] ai 元素累计画框=**3** 个（已处理 300 帧）`；`FreeMem 释放 50 块 / 150 槽位`、`RC=0` |
| 实跑 ②（同素材，`conf=0.15` + `class_filter=[]` 全类） | `[ai] det=1 / det=2` → `[osd0] ai 元素累计画框=**176** 个（300 帧）`，`RC=0`；**这是"OSD 真的从槽位读到框"的证据**（数量随检测阈值变化，不是常量） |
| 实跑 ③ 负对照（`osd.json` ai 元素 `enable=false`） | 启动 `元素=1（text=1 … ai=0）`，**没有**"ai 元素"提示、**没有**"累计画框"行，`RC=0` —— 证明 `needs_ai()` 真的省掉了槽位查找 |
| 回归 | `test_ai` 101 项 PASS；`run_t11_ai.sh` 120 PASS（未受 `kAiResultSlot` 改动影响） |

**⑤ 一次自查纠错（留档）**

第一次实跑（conf 0.35 + 只 person）整段 `[ai] det=0`，`ai 元素累计画框=3`——如果只看
"累计画框 > 0"就收工，等于**用一个几乎没数据的场景给链路背书**。把阈值降到 0.15、
放开 80 类后重跑得到 176 个框，才真正验证了"框随检测结果变化"。
教训：**验收实跑要先用配置把"被测行为"放大到可观测**（与 T11 用 `test1.mp4` 而不是
摄像头是同一个道理）——否则 det=0 和"链路断了"在日志里长得一模一样。

顺带修掉一个真实小瑕疵：`ai` 元素在**冷启动头几百毫秒**（AI 引擎 init + 首帧推理）
时块上还没有槽位，原实现第一帧就 `warned_no_ai_` 打告警，看起来像配置错了。
改成**连续 60 帧（≈2 s）都没有**才告警（`kAiMissWarnFrames`）；实跑 ②③ 里该告警均未出现。

**⑥ 边界（不虚报）**

* **没有 track id 标签**：`AiResult` 不带轨迹 id（M2-1 的 `TrackManager` 只在 AI 节点内部用）；
  给框编号要先扩 `report.detect` 协议（`media.json` codegen），属独立任务；
* **画的是检测原框（8 fps 位置）**，不是 M2-1 的外推框 —— 两者二选一，见 `module_osd/README.md` §12.4；
* **坐标必须同帧同尺度**：现在 `ai` 与 `osd` 在同一块（同一帧）所以直接用；将来 OSD 放到
  另一缩放分支（子码流 M2-3）必须按比例换算；
* 窗口标题行/底条等**动态文本**（时间戳、fps）仍未做 —— 那是"可变文本"而不是"检测框"，
  另属一个元素类型（未立项）。

档案：`src/pipeline/module_osd/README.md` §12 · `DESIGN_AI.md` §6.1 注 + §7 M2-2 行 + §12 · `WORKLOG` 2026-12-06。

### 5.74 L1 · `src/` 各组件 / 节点 / 进程目录 README 补全（2026-12-06）

**做了什么**：`src/` 下有源码但**缺 README** 的 25 个目录，各补一份"功能 / 构成 / 实现要点 /
配置 / 已知限制"的简介；`src/README.md` 追加 §9 索引表（目录 → README → 一句话），
让"要改的东西在哪个目录"一眼可达。已有 README 的 9 个目录（`src/` · `comm/` ·
`comm/protocol/` · `upgrade/` · `upgrade/toolkit{,/payloads}/` · `common/preprocess/` ·
`pipeline/module_{ai,osd}/`）内容未动。

**新增 25 份**：

```text
common/{README,configmgr,crash,MemManager,profiler}/README.md
main/{README,comm,media,test,upgrade}/README.md
pipeline/README.md + pipeline/module_{vi,vpss,push,record,print}/README.md
platform/{README,include,capture,decoder,encoder,rtsp}/README.md
platform/capture/{ffmpeg_source,v4l2_source}/README.md
upgrade/toolkit/tools/README.md      ← 复审时补：3 个 Python 脚本是发布侧组件，不能只在父 README 里一行带过
```

**四个没写的目录（都是空目录或生成物，写在其父 README 里）**：

* `src/algorithm/` —— 空目录，`src/CMakeLists.txt` 里 `add_subdirectory(algorithm)` 是注释；
* `src/platform/capture/desktop_source/` —— 空目录（预留，无实现、无 CMake 引用）；
* `src/upgrade/toolkit/crash/` —— 空目录（运行时崩溃报告落点，有文件说明升级时崩过）；
* `src/upgrade/toolkit/payloads/{dist,stage,keys,sandbox}/…` 与 `tools/__pycache__/` —— 生成物
  （前者已有 `payloads/README.md`，后者是 Python 字节码缓存）。

**同时纠正的 4 处「文档与代码不符」**（写文档时逐文件对代码核出来的，不是新发现 bug）：

1. **`EdgeVisionService` 已经不是构建产物**：`src/main/CMakeLists.txt` 里 `add_executable(EdgeVisionService …)`
   处于注释状态，`Makefile` **没有 `make run`**（按进程的入口是 `run-media` / `run-comm` / `run-upgrade` /
   `run-all`，另有 `run-node` / `run-broker` / `run-sh` 辅助目标）。
   原 `src/README.md` §1 表仍把它列为产物、并写了 `make run` —— 已改；`main/README.md` 同步说明
   「3 个进程可执行 + 1 个历史壳」。**与 §5.18（2026-11-12）不矛盾**：当时确实是单进程
   `Built target EdgeVisionService` + `make run`，进程拆分后才变成三个 target。
2. **`create_decoder()` 只有声明、没有实现**：`decoder_interface.h` 里声明了工厂函数，但
   `src/platform/decoder/` 下没有任何 `.cpp` 定义它 → `platform/decoder/README.md` 明确标
   「声明存在 / 无实现，别照它写代码」。
3. **`start_all()` 是逆序启动、`stop_all()` 是正序停止**（不是都按配置顺序）：`pipeline/README.md`
   写清方向与原因（下游先起、上游先停）。
4. **`module_push` 的真实数据流**：`pending_encoded_` 累积发生在 `zlm_rtsp_input_encodeData()` **之前**，
   且 `m_handle == nullptr`（ZLM 起不来）时**仍然**把帧交给 `record` 节点 →
   按代码重画时序，而不是照「先推 ZLM、失败就丢」的直觉写。

**自检**：

```bash
# ① 全量相对链接校验
#    （python，src/**/README.md 的 markdown 链接逐个 normpath 检查）
broken links: 0
# ② 覆盖面（目录 → 是否有 README，逐目录遍历）
find src -name README.md | wc -l    # 34（原 9 + 新增 25）
# ③ 复审：src 下每个有源码的目录都有 README，剩下的 MISS 全是空目录 / 生成物（见上四条）
for d in $(find src -type d); do [ -f "$d/README.md" ] || echo "MISS $d"; done
```

**边界**：本轮**只写文档**，未改任何 `.cpp` / `.h` / `CMakeLists.txt` / `config/*.json` → 按
`HANDOFF.md` §2.10 判 **L-A**，只记本行；`§0` 事实卡 / `STATUS.md` / 构建产物说明均不动
（新增 README 不影响任何构建 target 与运行行为）。

### 5.75 L1 · 提交入库 `b683b69` + 推送 + 交接文档状态订正（2026-12-06）

- **提交 / 推送**：一笔提交 84 文件（+9537 / −126）→ `git push origin rk3588` = `4f4073f..b683b69`，rc=0；推送后 `git status -sb` = `## rk3588...origin/rk3588`（无 ahead/behind），`git log origin/rk3588 -1` = `b683b69`。
- **推送后 L-C 状态订正**（入库使代码校准点 `3cd5f4b` → `b683b69`）：`docs/HANDOFF.md` 头部元信息（`最后更新` + 校准点 → `b683b69`，并注明 HEAD 以 `git log -1` 为准）、§0 事实卡（`module_ai` 由「工作树未入库」→「已入库 `b683b69`」；「最新进展（2026-11-12，构建入口）」→「构建入口」并注明 `make run` 已在 2026-11-15 进程拆分时移除）、§1.2（本地分支 / 代码校准点 / 最近提交 三处的校准点与远端 ref）、附录 B 新增提交级一行；`docs/STATUS.md` 第 5 行（校准点 + 「AI 改动与 `src/` 目录 README 已入库并推送」）。
- **自检**：`grep -c '工作树未入库' docs/HANDOFF.md docs/STATUS.md` → `0` / `0`；`git status --short` 只剩本轮文档改动；无残留后台进程。
- **未做（保留为缺口）**：`BUILD_AI_RKNN` 默认仍 OFF（`module_ai` 未进默认构建）、`create_decoder()` 仍只有声明无实现、`desktop_source/` 后端未实现、`global.pool.quota_per_channel` 无人读取（T10a）。


### 5.76 L2 · 全项审计后的批量修复：T3 断言 / T5 target / 配置绝对路径 / 测试构建树（2026-12-07）

**背景**：对 HEAD `570992c` 做了一次全量审计（构建 / `make test` / 逐脚本 / 静态扫描 / 冒烟），
四条 P1 全部是本轮修掉的；审计同时确认**大量"疑似问题"其实健康**（C++14 合规、7 处取放全配平、
零 `strcpy/sprintf`、`AiNode::active_` 非竞态），不列在此。

**① T3 断言漂移 + `make test` 级联中止**（`BUG_CASES` §2.45）

- `t3_node_json.cpp` 期望值 3 → 4，并加断言 `elements[2]=="pip"` / `elements[3]=="ai"`。
- 修完先验：`passes=116 fails=0 skips=0`（与文档基线 116 对齐）。★ 期间发现 **E 段被 SKIP**：
  `run_t3_node_json.sh` 用 ffprobe 探 `vi.src` 指向的素材，改相对路径后探不到 → `skip()`（总数 108 仍 `fails=0`）。
  已把探测逻辑也按"配置文件目录"解析 → E 段 9 条真实执行。
- `BUILD_LEGACY_TEST`（默认 OFF）恢复 `test_builder`；`testnode` 另加 `BUILD_TESTNODE`（默认 OFF）。

**② T5 真的跑起来了**：`passes=65 fails=0 skips=2`（与 TESTLOG §5.66 基线一致），
`build 4 条 / 失败 0 / 跳过 0`。

**③ 配置去绝对路径**（`BUG_CASES` §2.46，`config/README.md` §5.9）

- 新规则：`vi.src` 的 `file:` 部分与 `ai.model` 的相对路径 = 相对**主配置文件目录**（`ResolveAssetPath()`）；
  `record.dir` 不动。实测日志：`[configmgr] pipelines[1].nodes[0].config.src: 相对路径按配置目录解析 "file:2.mp4" -> "../config/2.mp4"`。
- `config/node.json` ch1~ch3 → `"file:2.mp4"` + `1920x1080@30`（vi/push 四点同步）；`config/ai.json` `model` → `../install/rk3588/…`。
- `grep -rn '/mnt/nvme' config/` → 0 命中。

**④ 测试构建树统一**：`run_t1` / `run_t5` 去掉写死的 `build/`，改 `BUILD="${BUILD:-out}"`（与 `make` 同一棵树）；
`Makefile` 的 `test` / `test-t5` 注释同步。现在 9 个脚本 + `make` 全部只看 `out/`。

**验收（本轮全部实测）**

| 命令 | 结果 |
| --- | --- |
| `make -j8`（含 reconfigure） | RC=0；`touch` 两个改动文件后重编 **0 warning** |
| `make test` | **RC=0**：T11 101+19 PASS / T1 ALL PASS / T2 ALL PASS / **T3 116-0-0** / **T5 65-0-2** / T6 / T7 / T8 20-0 / T9 ALL PASS |
| 25 s 冒烟（`out/`，`../config/node.json`） | 4 路全部 `successfully open stream ../config/2.mp4`（output 1920x1080）；fps ch0 **29.5~30.5** / ch1~3 **29.1~30.7**；`[ai] ch0 infer=14.6~17.4ms det=0~1 run=160 out=160/160 rga_fail=0 run_fail=0`、`[ai0] draw=341 帧`；`FreeMem: 释放 50 块 / 150 个槽位`；`RC=0` |
| `python3 -m json.tool` × 2 | `config/node.json` / `config/ai.json` OK |

**未做 / 保留为缺口**（审计已列，本轮**不**顺手改）：`VpssNode` 仍是桩（`return true` + TODO）、
18 处 `ERR_NOT_IMPL` 预处理路径无生产调用方、`pool.blocks / quota_per_channel` 未接线（T10a）、
`src/algorithm/` 与 `platform/capture/desktop_source/` 空目录、`src/main/test/main_testpool.cpp` 等旧文件与当前头文件不同步
（本轮只给这些 target 加了开关，没删代码）、混合 `printf/cout/cerr` 无日志级别。

### 5.77 L2 · 三光三路参考配置 `config/node.3ch.json`（可见光 + 中波 + 短波，三路都跑 AI）（2026-12-07）

**需求口径**（用户 2026-12-07）：① 可见光 = ch0 现状（`dev:/dev/video0` 1080p30）；② ch1/ch2 用 `file:2.mp4`
模拟中波 / 短波，**规格按现状**（1920×1080@30）；③ **ch3 去掉**；④ **不拼屏**（各路出各自画面）；⑤ **三路都跑 AI**。

**做了什么**：新增 `config/node.3ch.json` —— 一份**独立参考配置**，`config/node.json` 基线**一字未动**
（T3 / T5 / T9 / T11 / 冒烟全部按 `node.json` 跑，不受影响）。三条链路均为
`vi → ai → osd → push → print`；`ai` 只写 `{"include":"ai.json"}`（三路共享一份参数），`osd` 用 `include`
（ch0 命中 `channels["0"]`，ch1/ch2 走 `general`）；**不插 `vpss`**（不拼屏就不需要缩放，且 `VpssNode` 仍是桩）。

**实测（本轮全部真跑）**

| 项 | 结果 |
| --- | --- |
| `python3 -m json.tool config/node.3ch.json` | OK；`pipelines=3`，节点序列均为 `['vi','ai','osd','push','print']` |
| 32 s 冒烟 `cd out && EVS_MEDIA_COMM=0 timeout -s INT 32 ./bin/evs_media ../config/node.3ch.json` | `[builder] 汇总: 建成 3 条, 失败 0 条, 跳过 0 条`；`[main] 配置来源: ../config/node.3ch.json（v1 node.json） / 链路 3 条` |
| 帧率（末次 `[printN]`，第 930~960 帧） | ch0 **29.81** / ch1 **29.92** / ch2 **30.69** fps |
| 三路 AI | `[ai] ch0/ch1/ch2 infer=15.2~18.1ms dropped=0 rga_fail=0 run_fail=0`；末行 `run=760` ⇒ **31 s ≈ 24.5 次/s ≈ 3×`target_fps=8`**；`[ai0] draw=693` / `[ai1] draw=937` / `[ai2] draw=929` 帧 |
| 单帧开销（末次同帧） | ch0 `vi0=16.7 ai0=0.02 osd0=3.85 rtsp0=7.82` · ch1 `vi1=7.55 ai1=0.08 osd1=0.76 rtsp1=8.42` · ch2 `vi2=7.75 ai2=0.05 osd2=0.84 rtsp2=7.25`（ms） |
| 退出 | `[MemManager] FreeMem: 释放 50 块 / 150 个槽位` + `[main] FreeMem 完成，进程正常退出`；`pgrep evs_media` → none（无残留） |

**两个观测（配置注释里写的就是这两条）**

- `[ai] … run=` 是 **全局 `run_cnt`**（`ai_engine.cpp:861` / `:870`：每 40 次推理打一行，`ch%d` 只是那一帧所属通道），
  **不是单通道计数** —— 三路共享一个 NPU context 时只有按"全局次数"算才和 `target_fps` 对得上（24.5 ≈ 3×8）。
- 三路同时跑时 **ch0 的 `vi0` 从基线 8.1 ms 抬到 13~23 ms**（`rtsp0` 还出现过 25~33 ms 尖峰），ch0 仍稳在
  29.7~30.5 fps；`vi1/vi2` 保持 5.9~9.0 ms。判为"三路软解 + 三路 H.265 编码争 CPU/带宽"的抖动而非丢帧
  （`FreeMem` 仍是 50 块，与 4 路基线一致）。

**未做**：未改任何代码，未改 `config/node.json` / `ai.json` / `osd.json`，故**未重跑** `make` / `make test`
（`git status` 只有本配置一个新增文件）；`target_fps=15`（三路 45 次/s）与真实红外机芯
（MIPI/UVC/RTSP，分辨率不一定是 1080p）下的表现**未实测**。

### 5.78 L2 · 采集侧帧率归因探针：1080p 那 8 ms 到底是什么（2026-12-07）

**起因**：用户问「想提高帧率是不是得改 FFmpeg 的转码」。答"不是"之前先量：把 `vi0 = 8.1 ms` 拆成
**缩放**和**色彩转换**两部分，并拿到相机真实能力表 —— 否则"该改哪一层"仍是猜的。

**相机能力（`v4l2-ctl --list-formats-ext -d /dev/video0`，决定性证据）**

| 格式 | 1080p | 1280×720 | 640×480 | 640×360 |
| --- | --- | --- | --- | --- |
| YUYV | **5 fps** | 10 fps | 30 fps | 30 fps |
| MJPG | **30 fps** | 30 fps | 30 fps | 30 fps |
| **NV12** | **5 fps** | 15 fps | 30 fps | — |

⇒ 这块 UVC 相机**只有 MJPG 能 1080p@30**（YUYV/NV12 的 1080p 被 USB2 带宽限到 5 fps），
**且没有任何 60 fps 模式**。也就是说"可见光 1080p30"在 YUYV 下**只能靠放大得到**。

**探针（纯改 `vi`/`push` 的宽高，零代码；单链路 `vi → push → print`，各 20 s，配置放在 `/tmp` 不入库）**

| 探针 | 采集（`module_vi.cpp:47` 缺省补 5 段） | 输出 | `vi0` | `rtsp0` | 节点合计 | 实测 fps |
| --- | --- | --- | --- | --- | --- | --- |
| A | `/dev/video0` 640×480 YUYV@30 | **640×480** NV12 | **2.45 ms** | 1.42~2.21 ms | 3.87~4.66 ms | 29.81~29.89 |
| B | 同上（= 基线采集口径） | **1920×1080** NV12 | 8.12~9.47 ms | 6.99~9.27 ms（一次 30.3 尖峰） | 15.1~18.7 ms | 29.16~30.56 |

两者都 `FreeMem: 释放 50 块 / 100 个槽位` + `进程正常退出`，`pgrep evs_media` → none。

**结论（这才是"提速改哪一层"的答案）**

1. `vi0` 的 8.1 ms = **≈5.7 ms 放大**（`sws_scale` 640×480 → 1920×1080，`SWS_BILINEAR`）
   + **≈2.45 ms 色彩转换**（YUYV422 → NV12）。代码位置：`v4l2_capture.cpp:86`（硬写 `V4L2_PIX_FMT_YUYV`）、
   `:149-152`（`sws_getContext` 定死 YUYV422→NV12 + 缩放）、`:218`（逐帧 `sws_scale`）。
2. **不是 FFmpeg 转码问题**：采集路根本没解码；文件/网流路才有解码（`ffmpeg_capture.cpp:111-112`，
   1080p H.265 软解 ≈6~8 ms，那才是 FFmpeg 的部分），编码侧已在 MPP 硬件上（`rtsp0` 7.1 ms 里只剩编码前
   整帧 memcpy 的 1~2 ms）。
3. 相机原生支持 **NV12 640×480@30**，但 `:86` 硬写 YUYV，所以那 2.45 ms 转换是**白付的**；同时 `src` 第 3 段
   `dev:...:NV12:FPS` 只决定输出标签（`frame->fmt = m_fmt`，`:228`），**并不改变采集格式** —— 配 `NV12`/`YUV420P`
   都不影响实际协商结果（`YUV420P` 更会与 sws 写出的 NV12 标错，潜在坑）。
4. 真实可选路径（按性价比）：**RGA 做 640×480 YUYV→1920×1080 NV12**（硬件，≈1.5~2 ms，省 6 ms）>
   **降输出分辨率**（VGA 整链 4.7 ms）> 真 1080p 免放大（只能 MJPG@30 → 需 MPP 硬解 MJPEG，工程暂无硬解封装）。
5. 交付口径必须说清：**当前"可见光 1080p"是 640×480 放大出来的**，不是相机原生 1080p。

**连带修正（我上一版文档写错了）**：`config/node.3ch.json` 的 `_comment` 原写「ch0 = 硬件摄像头
1920x1080@30」、`config/README.md` §6 表同口径 —— 已按实测改为「640×480@30 YUYV 采集 → 软件放大输出
1920×1080」，并补相机能力表与三条提速路径。

**未做**：未改代码（探针只改 `/tmp` 下的宽高配置），故未重编 / 未重跑 `make test`；RGA 替 `sws_scale`
的实际收益未实测（1.5~2 ms 是 RGA 1080p 缩放的既有实测量级，见 TESTLOG §5.64 的 vpss 项）。

### 5.79 L2 · RGA 收敛成 platform 层子库 `rga_api`：像素级验收 + 依赖边界断言（2026-12-07）

**判级 L-C**（改依赖闭包与构建方式：新增 `rga_api` 子库、`pipeline_api` 新增 PRIVATE 依赖、
删除两个节点的私有 pimpl、开关 `BUILD_RGA_OSD` → `BUILD_RGA`）。

**改了什么**（细节见 WORKLOG 2026-12-07 第二条）
`src/platform/{include/rga_interface.h, rga/{rockchip_rga.cpp,null_rga.cpp,CMakeLists.txt,README.md}}` 新增；
`module_osd/osd_rga.{h,cpp}`、`module_ai/ai_preprocess.{h,cpp}` 删除；`OsdNode` / `AiEngine` 改调
`plat::RgaInterface`（`crop_to_origin` + `blit` / `blit`）。

**新增验收 `scripts/tests/run_t12_rga.sh`（`make test` 自动纳入，源码 `scripts/tests/t12_rga.cpp`）**

| # | 断言 | 结果 |
| --- | --- | --- |
| 1 | `out/lib/librga_api.so` 存在 | PASS |
| 2 | `SONAME = librga_api.so`（未与厂商 `librga.so` 撞名，B47 回归守卫） | PASS |
| 3 | `libpipeline_api.so` **DT_NEEDED `librga_api`** | PASS |
| 4 | `evs_comm` / `evs_upgrade` **无 librga**（§2.5-8 边界） | PASS ×2 |
| 5 | 像素级探针（下面四例） | PASS |
| 6 | 汇总 `PASS=6 FAIL=0 SKIP=0` | PASS |

**像素级探针**（`test_rga`，MPP DRM 帧 + `plat::CreateRga()`；`rga_api version 1.9.1_[4]`）

| 用例 | 结果 |
| --- | --- |
| `ready()==true` / `backend()=="rga"` | PASS |
| `crop_to_origin`：640×360 NV12 裁 (64,64,128,64) → 128×64 | PASS，**8192/8192** 像素与源一致 |
| `blit` NV12→NV12 贴到 256,192 | PASS，框内 = 源（Y=100）、**框外 (0,0) 未被写** |
| `blit` NV12→RGB888 整幅缩到 320×180 | PASS，中心像素 **(97,97,97)**（Y=100 → 灰，三通道相等） |
| `blit` NV12→BGR888 同参数 | PASS（信息性；早期失败是本探针 stride 传错，见下） |
| 越界矩形（128×64 放到 64,32 的 128×64 里） | PASS（**拒绝**：`blit: 参数越界（src(0,0 640x360) 取自 640x360，dst(64,32 128x64) 放进 128x64）`） |

★ 探针第一版把 3 字节格式的 `FrameBuffer::stride[0]`（**字节**）当像素传 → `RGA_BLIT fail: Invalid argument`；
`/3` 之后全过 —— 与 DESIGN_AI §8 坑 9 同一条，已在 `rga/README.md` §5-1 与探针注释里钉死。

**构建 / 回归**

| 项 | 结果 |
| --- | --- |
| `make` | **RC=0 / 0 warning**（`-- rga: Rockchip RGA (im2d) 后端已启用 —— install/rk3588/lib/librga.so`） |
| `make test` | **RC=0**：T12 6/6、T8 **20/20**（库边界未破）、T9 ALL PASS、T11 115 PASS、T3 116、T5 65 |
| 三路冒烟（`config/node.3ch.json`，24 s） | `建成 3 条, 失败 0 条`；三路 `预处理后端: rga`；`[ai] … dropped=0 rga_fail=0 run_fail=0`（`run=80`）；fps **29.5~30.8**；`FreeMem: 释放 50 块 / 150 个槽位`；进程正常退出，`pgrep evs_media` 无残留 |
| PiP 硬件路径（`/tmp/pipcfg`，pip 元素 `enable=true`） | `[OsdNode] PiP 后端: rga（engine.rga_pip=true）`，全程 **0 条**"两段式失败"告警，30 fps 不掉 |

**未做**：`YUV420P` 输入用例未进探针（当前无调用方）；`hisi_rga.cpp` 只是预留（无硬件）；
PiP 的像素级校验仍依赖 T9 L 段的 CPU/RGA 对比（本次只加了"无失败告警"这一层证据）。

### 5.80 L2 · 「外层只调用」收口：编码器工厂化 + 解码器死代码变活（T13，2026-12-07）

**判级 L-C**（新增平台层对外工厂 `CreateEncoder()`；`module_push` 不再依赖 RK 实现头 → 改 pipeline 的
编译期依赖方向；修一条「从来没被执行过」的解码路径里的 3 个必崩 bug）。

**改了什么**（细节见 WORKLOG 2026-12-07 第三条）
`platform/include/encoder_interface.h`（+`CreateEncoder()`）、`encoder/{rk_mpp_encoder.cpp,null_encoder.cpp,CMakeLists.txt}`、
`decoder/{rk_mpp_decoder.{h,cpp},null_decoder.cpp,CMakeLists.txt}`、`pipeline/module_push/module_push.{h,cpp}`、
`pipeline/module_vi/module_vi.h`（删死 include）。

**新增验收 `scripts/tests/run_t13_adapters.sh`（`make test` 自动纳入，源码 `scripts/tests/t13_adapters.cpp`）**

| # | 断言 | 结果 |
| --- | --- | --- |
| 1 | `src/pipeline` 下**无** RK 实现头 include（`rk_mpp_*.h` / `im2d.h` / `rockchip/*`） | PASS |
| 2 | `libencoder.so` 导出 `CreateEncoder` | PASS |
| 3 | `libdecoder.so` 导出 `create_decoder`（孤儿声明闭环） | PASS |
| 4 | `evs_comm` / `evs_upgrade` **无** `libencoder`/`libdecoder` 依赖 | PASS ×2 |
| 5 | 探针 `test_adapters`（下面 10 条） | PASS |
| 6 | 汇总 `PASS=6 FAIL=0 SKIP=0` | PASS |

**探针 `test_adapters`**（rk3588 真硬件：MPP 编码 → Annex-B → MPP 解码回环）

| 用例 | 结果 |
| --- | --- |
| `CreateEncoder()` / `create_decoder()` 非空 | PASS（`libencoder.so` / `libdecoder.so` 各一份实现） |
| 未 `open()` 前 `is_opened()==false` | PASS ×2 |
| 送 3 帧 640×480 NV12 → 回调收到码流 | PASS（`MPP Encoder Info: open success w=640 h=480`） |
| 码流长度 > 1 KB / 带 Annex-B 起始码 | PASS |
| 把码流喂 `create_decoder()` → 吐出帧 | PASS（`run=…`，`MppDecoder` 这条路径**首次被执行**） |
| 解码尺寸 = 编码尺寸 | PASS（640×480） |
| 解码画面 Y 抽样非一色 | PASS（亮度跨度 > 16） |

★ 修前这条解码路径一调必崩（`MppCtx*` 类型错 / 漏 `mpp_init` / `memcpy` 写到 `fb.data` 数组自身），
原理见 BUG_CASES §2.48 —— **本轮才第一次真跑**。

**构建 / 回归**

| 项 | 结果 |
| --- | --- |
| `make` | **RC=0 / 0 warning** |
| `make test` | **RC=0，11 个脚本全过**：T13 6/6、T12 6/6、T8 **20/20**、T9 ALL PASS、T11 115 PASS、T3 116、T5 65、T1/T2/T6/T7 ALL PASS（T7 264 项内） |
| 单路冒烟（`/tmp/t13_node.json`：mp4 源 + 8650 端口 + `pool.blocks=12`，**不占用用户当时在跑的 8550/摄像头**） | `[rtsp1] encoder opened: 1920x1080 h265 fps=30 bitrate=4096kbps`（走工厂 `CreateEncoder()`）；`实测=29.88~30.63fps`；`rtsp1 ≈ 7.1~9.7 ms`（偶发 29.7 ms 抖动）；`FreeMem: 释放 50 块` → `[main] 进程正常退出` |

**未做**：RKNN 搬进 `platform/ai`（档 3，要改 `librknnrt` 的 DT_NEEDED 归属 + T8/T11 断言，独立立项）；
`zlm_push_server.h` 仍是 `module_push` 的实现头（推流侧接口化待办）；x86 软编/软解未复活
（`ffmpeg_encoder.cpp` / `ffmpeg_decoder.cpp` 都还是旧 `FrameBuffer` 字段口径）。

### 5.81 L2 · V4L2 采集的「YUYV→NV12 + 缩放」改由 RGA 一次做完（1.65 ms vs sws 8.1 ms，2026-12-07）

**判级 L-C**（改依赖闭包：`libcapture.so` 新增 `DT_NEEDED librga_api.so`；改采集默认转换后端）。

**起因**：§5.78 的归因探针把可见光那一路的 **8.1~9.5 ms/帧** 拆开 —— ≈5.7 ms 是 `sws_scale`
双线性放大（640×480 → 1920×1080）、≈2.45 ms 是 YUYV→NV12 色转，**全在 CPU**。RGA 的适配层
（`platform/rga`，`dc8c89f`）已经在了，缺的只是「YUYV 输入格式 + 一条采集侧调用」。

**改了什么**（细节见 WORKLOG 2026-12-07 第四条）

| 文件 | 改动 |
| --- | --- |
| `platform/include/rga_interface.h` | `RgaFormat` 追加 `YUYV422`（打包 4:2:2，UVC 原生格式；**追加在末尾**，不动已有取值的数值） |
| `platform/rga/rockchip_rga.cpp` | 映射 `RK_FORMAT_YUYV_422`；新增 `Is422Packed()` —— 4:2:2 只有水平 2:1，只约束**宽度与水平偏移**为偶数（与 4:2:0 的 `Is420` 分开，混用会拒掉合法奇数高画面） |
| `platform/capture/v4l2_source/v4l2_capture.{h,cpp}` | 每块 MMAP 缓冲 `VIDIOC_EXPBUF` 导出 dma-buf（`V4L2Buffer::dma_fd`）→ `SelectConvertBackend()` 一次性二选一 → `read_frame()` 硬件路径一条 `blit`（源 = V4L2 dma-buf，目标 = 池块 dma-buf，CPU 不碰像素）；失败**一次即永久回落** sws；`EnsureSws()` 懒建；`close()` 先拆 RGA 再关 fd；新增 `convert_backend()`；`open()` 打一行后端日志 |
| `platform/CMakeLists.txt` | `capture` **PRIVATE** 链 `rga_api`（写在 `add_subdirectory(rga)` 之后）。`platform_api` 仍不挂 rga，且 `evs_comm`/`evs_upgrade` 不链 `platform_api` → §2.5-8 的边界不破 |

回落判据三条（任一不成立即走 sws，行为与改前**完全一致**）：`CreateRga().ready()` 为真 /
每块缓冲 EXPBUF 成功 / 源宽高为偶数。

**验收（T12 6 → 7 断言；探针新增第 ⑥ 段）**

| 断言 / 用例 | 结果 |
| --- | --- |
| 6（新增）`libcapture.so` DT_NEEDED `librga_api` | PASS |
| ⑥ `blit` YUYV422 640×480 → NV12 1920×1080（**色转 + 3 倍放大一步**） | PASS（返回 true） |
| ⑥ 放大后 4 点抽样 (8,8)/(640,300)/(1280,700)/(1911,1071) | PASS，全 `Y=100 / UV=128`（= 源；双线性插值无错半格） |
| ⑥ 计时（50 次均值） | **1.65 ms/帧** vs `sws_scale` ≈8 ms/帧（§5.78）→ 单路省 ≈6.4 ms/帧 |

**构建 / 回归**

| 项 | 结果 |
| --- | --- |
| `make` | RC=0；`v4l2_capture.cpp` 单独重编**无编译告警** |
| `make test` | RC=0，11 个脚本全过（T12 **7/7**、T13 6/6、T8 20/20、T9/T11 ALL PASS、T3 116、T5 65） |
| `readelf -d out/lib/libcapture.so` | 新增 `NEEDED librga_api.so`（其余仍是 av×3 + swscale，未多出别的依赖） |

**未验证（必须写明）**：**真实摄像头端到端没跑** —— 全程 `/dev/video0` 被用户自己的
`evs_media`（pid 97854）占着，既没停也没抢。上面拿到的是 ① RGA 原语级真 dma-buf 真像素证据、
② 采集侧代码与链接正确性；只剩「UVC 的 vb2 dma-buf 能否被 RGA3 import」这一条真机实测。
回落设计保证最坏情况 = 与改前一致（走 sws），不会更差。


### 5.82 L2 · 「mp4 那 2.5 ms 色转要不要交给 RGA？」——实测只要 0.53 ms，且驱动根本做不了：定案不做（2026-12-07）

**判级 L-A**（只动测试与文档，没改生产代码、不改基线）；**例外条款触发**（纠正了一条有原理含量的
错误判断 + 查清一个跨层根因）→ 按硬约束 11 补 `BUG_CASES §2.49` + `INTERVIEW §4.60`。

**起因**：性能待办第 ② 项 =「FFmpeg 采集（mp4 三路）的 `yuv420p→NV12` 交给 RGA」。`STATUS.md` §5.2
当时写「仍占 ≈2~2.5 ms/帧」，来源其实是 §5.78/§5.81 里**V4L2 那一路**的色转数字（8.1 ms =
5.7 缩放 + 2.45 色转），被顺手搬到了 mp4 路。动手前先做两件事：**量准** + **确认硬件能做**。

#### 探针 A：硬件能不能做（T12 第 ⑦ 段，真 dma-buf、真像素）

| 组合（1920×1080，含 YUV420P 的每一侧/每种缓冲） | 结果 |
| --- | --- |
| MPP DRM `420P` → MPP DRM `NV12`（生产同款缓冲） | **EIO** |
| MPP DRM `420P` → dma-heap `system` NV12 | EIO |
| dma-heap `system` 420P → MPP DRM NV12 | EIO |
| dma-heap `system` 420P → dma-heap `system` NV12 | EIO |
| dma-heap **`system-uncached`** 420P → 同堆 NV12 | EIO |
| MPP DRM NV12 → MPP DRM **`420P`**（只在目标侧用 420P） | EIO |
| MPP DRM NV12 → MPP DRM NV12（对照） | 成功 |

librga 侧只回一句 `improcess: IM_STATUS_FAILED(EIO/驱动失败)`，**唯一有用的线索在 dmesg**：

```text
rga: rga_mm_map_dma_buffer core[4] map dma buffer error!
rga: Failed to map attachment, ret[-5]
```

⇒ 三平面格式只有 RGA2E 支持 → 任务被调度到 **core[4]**；而本板 RGA2E **映射不了任何 dma-buf**
（三种缓冲一样）。**"参数错"这条错误方向由此彻底排除** —— 也顺带解释了 2026-11-11 那批
`imfill / imblend→NV12 / imcvtcolor NV12↔RGBA` 的 EIO：同一根因（那些操作同样只能走 core 4）。

#### 探针 B：就算能做，值不值得（`/tmp/probe_sws.cpp`，一次性、未入库）

同机、1920×1080、I420→NV12、`sws_scale` 50 次均值（warmup 5）：

| 源 → 目标 | 平均 |
| --- | --- |
| 池块 dma-buf → 池块 dma-buf | **2.92 ms/帧** |
| 池块 dma-buf → malloc | 2.95 ms/帧 |
| **malloc → 池块 dma-buf（= `transfer_frame()` 的真实情形）** | **0.53 ms/帧** |
| malloc → malloc | 0.30 ms/帧 |

⇒ 慢的是**读** dma-buf（≈2.4 ms / 3.1 MB ≈ 1.3 GB/s，明显不是 cacheable 读），**写很快**
（≈11 GB/s，memset 3.1 MB 只要 0.28 ms）。`FfmpegCapture::transfer_frame()` 的源是解码器自己
`malloc` 的 `AVFrame`、目标是池块 → 本来就落在 **0.53 ms/帧** 那一行。
三路满帧 3 × 30 × 0.53 ms ≈ **0.05 核（≈0.6%）**。

#### 探针 C：绕开 dma-buf、改用 CPU 指针（va）行不行（`/tmp/probe_va.cpp`，一次性、未入库）

「dma-buf 映射不了」≠「RGA 处理不了 420P」，所以补上唯一没覆盖的喂缓冲方式：
`wrapbuffer_virtualaddr`（im2d 另一种入口，直接给 CPU 指针）。三个用例各自 fork 子进程（B/C 会段错误）：

| 用例 | 缓冲 | 结果 |
| --- | --- | --- |
| A 对照 `NV12(va) → NV12(va)` | `calloc`，va `0x7fbe…`（>4G） | **成功**；4 点抽样 60/100/140/180、UV=128 与源一致；**2.4~2.8 ms/帧**（走 RGA3：有 IOMMU，>4G 无所谓） |
| B 关键 `I420(va) → NV12(va)` | `calloc`，va >4G | dmesg `RGA_MMU unsupported memory larger than 4G!` + `scheduler core[4] unsupported mm_flag[0x8]!` → 映射失败，**随后 librga 段错误（SIGSEGV，exit 139）** |
| C 关键 `I420(va) → NV12(va)` | 显式 `mmap` 到 `0x10000000`/`0x20000000`（va 明确 <4G） | **一样失败、一样段错误** |

⇒ RGA2E 要的是**物理地址**，匿名页的物理页可能在 4G 以上（本机 16 GB）——把 **va** 压到 4G 以下不管用。
理论上只有物理连续且低地址的 CMA 缓冲（本板 `/dev/dma_heap/reserved`：128 MB、空闲 52 MB、**root only**）
才可能成，但那要求每帧先把解码结果拷进 CMA 再让 RGA 转，比 0.53 ms 的 `sws_scale` **更慢** → 结论不变。

★ 附带发现（比结论更该记住）：**librga 在这条失败路径上直接把进程打成 SIGSEGV**（B/C 两次 exit 139，
不是返回错误码）。所以生产代码**绝不能**"试着把 420P 递给 RGA"——连"失败就优雅回落"都做不到。
T12 第 ⑦ 段只用 `blit()`（fd 路径）做翻红告警，也正是这个原因。

**结论（定案）**：② **不做**。① 硬件做不了；② 就算能做也只省 0.05 核。mp4 路真正的开销是
**软解本身**和**编码前那次整帧 `memcpy`**；前者只能靠 MPP 硬解（出口即 NV12，色转"连存在都不存在"）。

#### 落地了什么（都是"防下一个人再走一遍"）

| 文件 | 改动 |
| --- | --- |
| `scripts/tests/t12_rga.cpp` 第 ⑦ 段 | 从"像素断言"改成**期望失败**的断言：本板被拒 → PASS；若哪天开始成功 → **FAIL + 一句怎么办**（翻红告警） |
| `scripts/tests/run_t12_rga.sh` | 断言 5 文案补「YUV420P 按预期被驱动拒」 |
| `src/platform/rga/README.md` §4 / §5 | 实测表加 420P 行；硬约束 4 补根因、新增第 6 条（"`YUV420P` 不可用，别再试"） |
| `src/platform/rga/rockchip_rga.cpp` 顶部实测表 | 加 420P 行；把两条 EIO 归到同一根因（core 4 / RGA2E 映射不了 dma-buf） |
| `src/platform/include/rga_interface.h` | `YUV420P` 枚举注释写明「RK3588 实测不可用」——枚举值是合法值，不注明就会被当可用 |
| `src/platform/capture/ffmpeg_source/README.md` §3 | 新增第 6 条「色转留 CPU（已定案，别再改）」 |
| `docs/STATUS.md` §5.2 | ② 从"仍待办"改成"已定案不做"，附两组数字并纠正 2.4 ms 的来源 |

#### 验收

| 项 | 结果 |
| --- | --- |
| `make` | RC=0（`test_rga` 重编无告警） |
| `./scripts/tests/run_t12_rga.sh` | **PASS=7 FAIL=0 SKIP=0**；⑦ 行输出 `返回=0（本板期望 0）` + `err=improcess: IM_STATUS_FAILED(EIO/驱动失败)` |
| 探针 A/B/C | A、B 见上面两张表；C（va 路径）见「探针 C」小节 —— 原始输出 `/tmp/pr420.log`、`/tmp/sws.log`、`/tmp/va20.log`+`/tmp/va22.log`，源码 `/tmp/probe420.cpp`、`/tmp/probe_sws.cpp`、`/tmp/probe_va.cpp`（都不入库） |

**未做（写明）**：生产代码一个字节没改（`FfmpegCapture` 仍是 `sws_scale`）；没有去追"能不能让
RGA2E 映射 dma-buf"（要改驱动/固件，超出范围，而收益只有 0.05 核）；MPP 硬解（真正该做的）另立任务。


### 5.83 L2 · mp4 采集直通硬解：只 demux 的编码包通路 + `MppDecoder` 逐包喂通（T14，2026-12-07）

**判级 L-B**（新增对外接口 `encoded_packet_source.h`、新增构建 target `test_demux_mpp`、新增验收脚本
T14）+ **触发硬约束 9/11**（本轮修了两个有原理含量的 bug）→ 补 `BUG_CASES §2.50` + `INTERVIEW §4.61`。

**起因**：`STATUS.md` 里 mp4 三路的 CPU 大头是「FFmpeg 软解 + `sws_scale`」；同日 §5.82 已把色转那条
（0.53 ms）定案不做，剩下的真大头就是**软解本身**。要接 MPP 硬解，缺的只有「编码包」这一条通路。

#### 改了什么

| 文件 | 改动 |
| --- | --- |
| `src/platform/include/encoded_packet_source.h`（新） | `EncodedPacketView`（Annex-B 视图 + `pts_ms`/`dts_ms`/`key`）+ `EncodedPacketSource`（`open_demux` / `set_annexb_output` / `read_packet` / `extradata(size_t*)` / `close` / `is_opened`）+ 工厂 `CreatePacketSource()`；包视图只在下一次 `read_packet()` / `close()` 前有效 |
| `src/platform/capture/ffmpeg_source/ffmpeg_capture.{h,cpp}` | 同一个类实现两条**正交**通路：旧 `open()`+`read_frame()`（软解，行为不变）与新 `open_demux()`+`read_packet()`（直通）。AVCC→Annex-B 走 `av_bsf`（`h264_mp4toannexb` / `hevc_mp4toannexb`），BSF 建失败只试一次（`m_bsf_failed`）之后透传；`extradata()` 在流本身是 Annex-B 或已读到带参数集的包时给 Annex-B 参数集；`close()` 释放 `m_bsf_ctx` / `m_pkt_out` 并复位每流状态 |
| `src/platform/capture/capture_factory.cpp` | `CreatePacketSource()`（目前统一返回 `FfmpegCapture`，全平台可用） |
| `src/platform/include/decoder_interface.h` | 两个**带默认实现**的可选虚函数：`set_extradata()`（Annex-B 参数集预热）、`needs_annexb()`（该后端是否要求起始码） |
| `src/platform/decoder/rk_mpp_decoder.{h,cpp}` | `needs_annexb() → true`；`set_extradata()` 缓存并只在第一次 `decode()` 时拼在包前；**`SendPacket()` 对 `MPP_ERR_BUFFER_FULL` 有界重试**（`kPutRetryMs=200`，每轮重 `mpp_packet_init` + `DrainFrames(0)` + `usleep(1000)`，超时打丢包字节数）；**`DrainFrames()` 第一帧等 deadline、取到过帧后非阻塞排空** + deinit 后清 `frame`；`open()` 日志按格式打 H264/HEVC |
| `src/platform/CMakeLists.txt` | 新增 `test_demux_mpp` target（`if(BUILD_SOURCE_MODULE AND BUILD_DECODER_MODULE)`，同 `test_adapters` 手法） |
| `scripts/tests/{t14_demux_mpp.cpp,run_t14_demux_mpp.sh}`（新） | 静态 3 条 + 动态 12 条（见下） |

#### 两个 bug（T14 逐包喂才暴露，T13 整块喂掩盖）

| # | 现象 | 根因 |
| --- | --- | --- |
| ① | `decode()` 每次 true、回调 0 次，日志刷 `decode_put_packet ret:-1012`；40 包只有前 4~5 包进得去 | `mpp_init(MPP_CTX_DEC)` 的输入 port 是**有界**的（`mInputTaskCount=4` + `MPP_POLL_NON_BLOCK`，见 `mpp.c`）→ `mpp_put_packet` 抢不到 task 立刻回 `MPP_ERR_BUFFER_FULL(-1012)`，这是**背压不是错误**；原实现 `return false` |
| ② | 就算包进去了也「一帧都不等」：`wait_ms` 形同虚设 | 输出 port 也是 `MPP_POLL_NON_BLOCK`，队列空时 `mpp_get_frame` 返回 **`MPP_OK` + `*frame = NULL`**（不是 `MPP_ERR_TIMEOUT`）；原 `if (!frame) return;` 第一次就退出，而 put→get 之间帧还在解码线程里 |

为什么 T13 绿：3 包 < 4 个 task（永不 `BUFFER_FULL`），且送完之后调用方还在继续喂，总有一次 get 撞上
帧已就绪。原理与面试说法 → `BUG_CASES §2.50` / `INTERVIEW §4.61`。

#### 验收

| 项 | 命令 / 结果 |
| --- | --- |
| 构建 | `make -j8` → **RC=0** |
| T14 静态 3 条 | `libcapture.so` 导出 `CreatePacketSource` ✅ / `MppDecoder::set_extradata` 是真 override（不是吃接口默认空实现）✅ / `src/pipeline`+`src/comm` 不 include `ffmpeg_capture.h` ✅ |
| T14 动态 12 条（`t14_demux_mpp` 内 `[PASS] 1..12`） | 12/12 PASS：① `CreatePacketSource()` 有实现 ② 未 open 前 `read_packet()==false` ③ 旧路径 `open()+read_frame()` 仍可用 ④ 软解出 1920×1080 NV12（原行为不变）⑤ `read_packet()` 取到编码包 ⑥ 包以 `00 00 00 01` 开头 ⑦ `extradata()` 给出 SPS/PPS ⑧ `needs_annexb()==true` ⑨ **逐包喂硬解出帧** ⑩ 尺寸 = 1920×1080 ⑪ Y 抽样非一色 ⑫ **`set_extradata()` 预热生效（剥掉内联 SPS/PPS 仍能解出帧）** |
| T14 汇总 | `run_t14_demux_mpp.sh` → `PASS=4 FAIL=0 SKIP=0`，末行 `T14 采集直通: ALL PASS`，RC=0 |
| T13 回归 | `run_t13_adapters.sh` → `PASS=6 FAIL=0 SKIP=0`（改 `SendPacket`/`DrainFrames` 没弄坏编→解回环） |
| 全量回归 | `make test` → **RC=0**，**12 个脚本**全绿（T11/T12/T13/T14/T8/T9 均 `ALL PASS`，日志内 **0 条 `[FAIL]`**） |

**未做（写明）**：① 没有节点用这条通路 —— `module_vi` 仍是 `CaptureInterface` 软解，接进流水线还要定
帧内存归属（MPP 出口是 `FrameBuffer` 自有内存，不是池块）；② 只验 H.264 mp4（`config/2.mp4`），
H.265 mp4 未测；③ RTSP / MPEG-TS 源未测（`set_annexb_output` 对它们理论上是透传）；④ 无 EOS flush /
动态分辨率重配；⑤ 没有做「软解 vs 硬解」的 CPU 占用对比（要等接进节点才能量同一条链路的差值）。


### 5.84 L2 · ch0「底部横条纹闪烁」逐级排除 + 推流时间轴/编码器对齐三处修复（2026-12-08）

**起因**：用户报 P0 —— 「0 通道镜头移动，会出现底部横条纹闪烁」。先取证再动手，一级一级排除，
最终在本轮**修掉三处实证缺陷**（都与"底部"同源：帧边界/时间轴/越界读），并把"哪一级是干净的"钉成数据。

**逐级排除（都在板上真跑，不是估算）**

| 级 | 方法（一次性探针，未入库） | 结果 |
| --- | --- | --- |
| V4L2 采集 640×480 YUYV@30 | 连抓 90 帧打 `bytesused/flags/sequence` | `bytesused=614400` 满帧、**ERROR 帧 0**、短帧 0、跳号 0；`bytesperline=1280`（无填充）、4 块 `length=614400` |
| RGA 色转+缩放 640×480→1920×1080 | 目标帧预填 0xAA 哨兵 → `read_frame()` → 逐行统计残留 | **Y 1080 行 + UV 540 行全写满**，底部/顶部"未写行"均为 0（`首个未写行=-1`） |
| 同上（时域，60 帧） | 每行帧间 `|Y(t)-Y(t-1)|` + 行内梳状 `|Y[r]-Y[r+1]|` | 底部 `temporal≈0.47`（不是 0 → **没有残留上一帧**）；RGA 梳状 2.76 vs 同源 sws 2.48、行均值剖面与自相关**逐项一致** |
| 同源对比（选 1 帧） | 同一帧分别走 RGA / `sws_scale`，逐行 MAE | 整体 4.25、底部 7~10（缩放滤波相位差），**无重复行/无折返**；Y 行均值 `66.9 vs 67.9` |
| 编码器（生产参数 H.265/FIXQP33/4096k） | 造「Y 全 128 + 底部 16 行 60」，编 8 帧再解码 | 底部 16 行仍是 **60**（1 行 61 在 QP33 容差内），UV 128 → 1080 非 16 对齐**没有**把底部编坏 |
| 编码器 + 真实运动 | 喂 `config/2.mp4` 40 帧 1080p 编码→解码，逐 64 行比对 | 最大误差 **2.35**（最高在**顶部**）、均值 1.06；40 图 = 40 包 = 1 slice/帧 |
| MPP 缓冲生命周期 | 3 线程不停 `mpp_buffer_get` 抢同尺寸块并涂 0xA5，主线程编 30 帧 | 解码回来**零异常** → `mpp_buffer_put` 早于 `encode_put_frame` 是安全的（帧持引用），不动它 |
| 生产输出流 | 真跑 4 路、`-c copy` 录 ch0 → 解码 | 1024 行（CTU 边界）无突变、底部无折返、行均值平滑；**无任何 slice/参考帧/截断错误** |
| 相机控制项 | `v4l2-ctl --list-ctrls` | 只有 亮度/对比度/饱和度/色调/白平衡自动 —— **没有 `power_line_frequency`**（50 Hz 灯光横带无从软件规避，属机芯限制） |

**本轮修掉的三处（有实测证据）**

| # | 缺陷 | 证据 |
| --- | --- | --- |
| ① | 推流时间戳**单位错**：`frame_index_ * frame_interval_us_`（微秒）直接传给 ZLM `mk_media_input_h264/h265`（**毫秒**） | 修前录下的 ch0 流：相邻帧只差 **90 tick = 1 ms**（应 2970 tick = 33 ms），并出现重复 dts（`31>=31`、`92>=92`…） |
| ② | `frame_index_` 在 `sendFrame` 里**按 packet** 自增、每包当一帧推（同函数注释已写"一帧可能由多个 MPP packet 组成"） | 当前 1080p30 实测 1 包/帧（潜伏）；一帧多包时下半幅会单独成帧 → 形态正是"底部横条纹" |
| ③ | `prep:ver_stride` / `mpp_frame_set_ver_stride` 用 **1080**（未 16 对齐，CTU 行需 1088），`mpp_buffer_get` 也只按 `stride*1080*3/2` 分配 | 编码器最后一行 CTU 越界读 **8 行 Y + 4 行 UV = 23040 字节**（实测未污染画面，属隐患） |

改法：`push_frame_to_rtsp()`（每帧一次，`pending_encoded_` 累积整帧，时间戳 `帧号×1000/fps` 毫秒）；
编码器 `m_hor_stride/m_ver_stride` 一处算、两处用（cfg + frame），缓冲按对齐尺寸分配、**逐行逐平面**拷，
padding 填「标准黑」（Y=16/UV=128）。原理 → `BUG_CASES §2.51` / `INTERVIEW §4.62`。

**验收**

| 项 | 命令 / 结果 |
| --- | --- |
| 构建 | `make -j$(nproc)` → **RC=0**，`error:` 0 条 |
| 编码器保真（新对齐） | 40 帧真实运动：`101380` 字节、逐 64 行**最大 2.35**、均值 1.06 —— 与修前逐字节同尺寸、误差同量级 |
| 底部标记（新对齐） | 8 帧解码后底部 16 行仍为 `60`（同 `1176` 字节） |
| 推流时间轴 | 真跑 4 路录 ch0 6 s：181 包、步长分布 `2970×119 / 3060×60 / 720×1`、**非正步长 0**、声明时长 6.01 s ≈ 30 fps |
| 解码告警 | `ffmpeg -loglevel verbose` → **无** `non monotonically increasing dts`、无 error/corrupt/conceal |
| 全量回归 | `make test` → **RC=0**，**12 个脚本**，日志内 **0 条 `[FAIL]`**；T3 `passes=116`、T5 `passes=65 skips=2`、T8 `20`、T11 `115/SKIP2`、T12 `7`、T13 `6`、T14 `4`，T1/T2/T6/T7/T9 全 PASS |

**未做（写明）**：① 静态场景下"底部横条纹"本身**没有复现出来**（相机不能由我移动），上述三修是基于
"帧边界/时间轴/越界读"的实证缺陷 —— 若用户侧仍能看到，下一步按"录 20 s + 摇镜头"的时域数据判定
是采集侧还是推流/播放侧；② 相机无 `power_line_frequency`，50 Hz 工频横带不在软件可解范围；③ 没有把
"一帧多包"做成可复现用例（当前编码配置恒 1 包/帧），只做了代码层面的帧边界收口。



### 5.85 L2 · 「延迟好几秒」= 起播落后：`push.gop` 从未接线（IDR 5 s → 1 s）+ 延迟测量方法自身作废两轮（2026-12-08）

**起因**：§2.51 修完推流时间戳后，用户报「延迟非常高，几乎好几秒钟」。先要分清「本来就有的落后」
和「这次引入的退化」，所以第一步不是改代码，而是**建立可信的延迟量法**。

**量法（三轮，前两轮自我作废）**

| 量法 | 读数 | 判定 |
| --- | --- | --- |
| `ffprobe format=duration` | +3.00 s / +2.57 s | **作废**：两次实例日志都有 `rtsp server create fail code:-99`（8550 被残留 `evs_media` 占着）→ 拉到的是**别人进程的流**（690 帧 / 22.99 s 媒体只用 20.04 s 墙钟 = 34.4 fps，配置写的是 30） |
| `ffmpeg -progress pipe:1` 采样 | +0.6 ~ 1.8 s | **作废**：管道采样有缓冲，采样点与真实进度不同步 |
| `ffmpeg -t 5 -c copy -f null -` + 墙钟 | 见下表 | **采用**（但要限定能得出什么结论） |

**4 分钟长跑（干净实例，`gop=30`，每 ~1 min 一次 `-t 5` 拉流）**

| 进程已跑 | 收 5 s 媒体用时 | 落后量 |
| --- | --- | --- |
| ~0.3 min | 5.139 s | −0.139 s |
| ~1 min | 4.357 s | +0.643 s |
| ~2 min | 4.596 s | +0.404 s |
| ~3 min | 4.234 s | +0.766 s |
| ~4 min | 4.447 s | +0.553 s |

**不随运行时长增长** ⇒ 证伪"媒体时钟越来越快"。同期 `[print0]`：`vi0=1.9~3.6 ms`、`rtsp0=7.3~8.1 ms`、
节点合计 12.2~15.1 ms、`实测=29.81~29.85 fps`、`首尾跨度≈44~45 ms`（≈1.4 帧，管线内无积压）。

**干净 A/B（`gop=150` vs `gop=30`，各用独立端口 8560 / 8570，起服务前 `ss -lnt` 自证端口空闲，
起服务后 `grep 'server create fail'` 自证没被占坑）**

| 腿 | #1 | #2 | #3 | #4 | I 帧间隔直方图 |
| --- | --- | --- | --- | --- | --- |
| gop=150 | +0.788 s | +0.012 s | −0.023 s | −0.048 s | `150 ×3`（+ 半截 GOP `30 ×1`） |
| gop=30 | +0.662 s | +0.011 s | −0.050 s | −0.003 s | `30 ×14`（+ 首段 `26 ×1`） |

两条腿**几乎一样** ⇒ `-t 5` 这个量算的是**媒体时钟斜率**，不是"接上那一刻落后多少"
（`-t N` 从客户端收到的第一帧起算，而第一帧是流里的第几秒它不知道）。第一条的 ~0.7 s 是
「服务端补缓存 + TCP 建链」的一次性开销，与 gop 无关。`-copyts` 也救不回来：实测首包 `pts=0.023`
（ffmpeg 仍重定基到 0）。

**同时拿到的两条正面证据**（`-copyts` 抓 20 s → `/tmp/ts.mkv`）

- **首包就是关键帧**（`0.023,K_`）⇒ 服务端确实是"从 IDR 起发"，起播偏移 = 自该 IDR 起的时长 ≤ 一个 GOP；
- 关键帧 `pts` = `0.023 / 1.023 / 2.023` ⇒ **间隔精确 1.000 s**，配置 `gop=30` 真的生效了。

**代码改动（4 处 + 1 个测试）**

| 文件 | 改动 |
| --- | --- |
| `src/platform/include/encoder_interface.h` | `open()` 增第 6 参 `gop`（帧，`<=0` → `fps` 兜底）；注释写明"GOP 界是直播起播落后的上界" |
| `src/platform/encoder/rk_mpp_encoder.{h,cpp}` | 新增 `m_gop`；`rc:gop` 由写死 `fps*5` 改为 `m_gop`；`open success` 日志加 `gop=%d(帧, %.1fs)` |
| `src/platform/encoder/{ffmpeg_encoder,null_encoder}` | 同步签名；`gop_size = gop>0?gop:fps` |
| `src/pipeline/module_push/module_push.{h,cpp}` | `gop_`（缺省 30）真正传进 `open()`；`encoder opened` 日志加 `gop=30(1000ms)`；删"预留未生效"注释 |
| `scripts/tests/t13_adapters.cpp` | 6 参调用 |
| 文档 | `config/README.md`（gop 行 + segment_seconds 行 + 排障行）、`config/push.json` 注释、`module_push/README.md` ×2、`platform/encoder/README.md` |

**验收**

| 项 | 命令 / 结果 |
| --- | --- |
| 构建 | `make -j$(nproc)` → **RC=0** |
| 配置 → 编码器生效 | 两腿日志分别为 `gop=150(帧, 5.0s)` / `gop=30(帧, 1.0s)`、`[rtsp*] encoder opened: … gop=150(5000ms)` / `gop=30(1000ms)` |
| 码流侧生效 | I 帧间隔直方图 **150 ×3 → 30 ×14**；客户端视角关键帧间隔 **1.000 s** 精确、首包即 IDR |
| 长跑稳定性 | 4 分钟 `29.81~29.85 fps`、节点合计 12~15 ms、无堆积；落后量不随时间增长（斜率 1.01×） |
| 进程收尾 | 每腿结束 `pgrep -af bin/evs_media` → 无残留；临时配置 `config/.tmp_*` 已删 |
| 全量回归 | `make test` → **RC=0**，跑了 **12 个脚本**（T1/T2/T3/T5/T6/T7/T8/T9/T11/T12/T13/T14），
日志内 **0 条 `[FAIL]`**；末尾 `T9 OSD: ALL PASS`，`T8/T11/T12/T13/T14` 汇总行均 `ALL PASS` |

**未做 / 未证（写明）**

- **客户端"绝对晚几秒"没量出来**：本链路画面里没有时间基准，`-t N`/`-copyts` 两种办法都被 ffmpeg 重定基挡住。
  要量请把**手机秒表放进镜头**，截图对比"秒表读数 vs 系统时间"，改 gop 前后各一次 —— 这一步同时包含播放器
  jitter buffer（VLC / 网页 / ZLM 自带播放页），不在本仓库范围。
- A/B 显示服务端补缓存两种 gop 下都是 ~0.7 s（一次性）⇒ **服务端侧没有"好几秒"的来源**；
  若用户侧仍看到好几秒，嫌疑应转向播放器缓存 / 网络，而不是编码参数（这是本轮最重要的一个"方向纠正"）。
- gop 只接到 1 s（30 帧）就停，没继续压到 0.5 s（码率会上升，需按带宽预算单独定）。
- `rec.mp4`（用户提供的现象素材）本轮只做了抽帧确认，未据此复现延迟。

原理 → `BUG_CASES §2.52` / `INTERVIEW §4.63`。

### 5.86 L2 · 「运动时才有横条纹」：编码器输入缓冲是 MPP 默认组（可能 cached）且从不 sync → 改 DRM 组 + `sync_end`（2026-12-08）

**起因**：§5.85 把延迟修好后，用户报「**只要镜头移动、场景变的地方就有横条纹**」，并猜「硬解没对齐」。

**第一步：证伪「解码没对齐」（三条独立证据，都不需要改代码）**

| 证据 | 做法 | 结果 |
| --- | --- | --- |
| 编码器输出干净 | `config/2.mp4`（1080p30 含运动）→ 同一编码器（h265/gop30/qp33）→ `record` 落 fmp4 → **软解**抽帧 | 运动的手部/瓶身边缘**无横条** ⇒ 编码/封装这一层没问题 |
| 池块不会读到旧行 | 查 `src/common/frame_mem.cpp:32`：池块显式 `MPP_BUFFER_TYPE_DRM`（**非** cacheable） | 编码器从 CPU 读池块不存在缓存陈旧 |
| 采集不会边写边读 | 查 `v4l2_capture.cpp`：RGA 走 `improcess(..., IM_SYNC)`，`VIDIOC_QBUF` 在转换**之后**（`:299`/`:352`） | 相机不会覆盖正在转换的缓冲 |

补充判据（物理上）：pitch/stride 错是整幅斜切或固定位置错行，**与"画面动没动"无关**。

**第二步：复现（必须先有运动，静态场景拍不出来）**

| 采集 | 段大小（2 s/段） | 观察 |
| --- | --- | --- |
| 静态场景 20 s | 59~79 KB（P 帧仅 100~250 B，帧间差分≈0） | 什么都看不出 |
| 用户平移镜头 15 s | **719~805 KB**（涨 10 倍，`/tmp/recB`） | 抽出 1~2 px 高、几十 px 宽的**暗色横条**；平坦墙面/天花板最明显 |
| 同上，抽 **I 帧**（第 30 帧，帧内编码） | — | **I 帧也有横条** ⇒ 与运动补偿/参考帧/解码器 DPB 无关 |

**第三步：客观指标 A/B（`crop=700:400:1150:150` 固定墙面，逐帧 `signalstats` 的 `YMIN`）**

| 采集 | 墙面 `YMIN`（连续 20 帧） | 判定 |
| --- | --- | --- |
| 改前 `/tmp/recB` | `82 82 90 90 89 89 89 94 99 99 96 99 98 94 85 86 84 85 83 78` / 另一段 `77 71 71 59 55 54 56 72 …` | 抖动 **17 级**（凭空冒出暗像素） |
| 改后 `/tmp/recD` | `84 84 84 … 84` / 另一段 `83 83 … 83` | **一帧都不抖** |

**根因**：`rk_mpp_encoder.cpp::encode()` 用 `mpp_buffer_get(NULL, …)`，MPP 按内核默认优先级自建组
（`mpp_buffer.h`：kernel ≥5.10 = `DMA_HEAP > DRM > ION`）→ dma-heap 可能 cached；CPU `memcpy` 的 3 MB
还在 D-cache 里标脏，VPU 走 DMA 读到**上一帧的旧行** ⇒ 码流里「旧行+新行」= 横条。
静态画面里新旧相同所以看不出来。改前**从未调用** `mpp_buffer_sync_end()`。

**代码改动（2 文件）**

| 文件 | 改动 |
| --- | --- |
| `src/platform/encoder/rk_mpp_encoder.h` | 新增 `MppBufferGroup m_frm_grp`（+ `#include "rockchip/mpp_buffer.h"`），注释写清为何必须显式 DRM |
| `src/platform/encoder/rk_mpp_encoder.cpp` | `open()` 建 DRM 组（失败回退默认组并告警）；`encode()` 从该组取块 + 拷完 `mpp_buffer_sync_end(buf)`；`close()` 与 `open()` 两条失败分支 `mpp_buffer_group_put()` |

**验收**

| 项 | 结果 |
| --- | --- |
| 构建 | `make -j$(nproc)` → **RC=0** |
| 主证据 | 同工况 A/B 墙面 `YMIN` 抖动 17 级 → **恒定**（见上表） |
| 采集健康度 | 29.81 fps、`vi8≈1.8 ms`、`rtsp8≈7.1~7.9 ms`（与改前同量级） |
| 全量回归 | `make test` → **RC=0**，12 脚本，日志 `/tmp/mt_after_fix2.log` 内 **0 条 `[FAIL]`**（T1/T2/T3/T5/T11/T12/T13/T14 汇总 `ALL PASS`，T9 OSD `ALL PASS`） |
| 进程收尾 | 每腿 `pgrep -af bin/evs_media` → 无残留；临时配置只在 `/tmp/{camA,camB}`，**未动 `config/node.json`**（`git status` 确认） |

**未做 / 未证（写明）**

- **未单独归因**「换 DRM 组」与「加 `sync_end`」各自的作用量（两处一起上，均为 MPP 官方 `mpi_enc_test` 写法）。
- `test_osd` 里的 `mpp_buffer: mpp_buffer_service_deinit cleaning leaked group` 是**改前就有**的噪音
  （改前全量日志 4 处、改后 1 处），与本轮改动无关，未处理。
- 快速平移 + 高细节内容（笔记本屏幕里的电影画面）仍有横向拖影 = FIXQP `qp=33` 的运动补偿/量化损失，
  **不是** cache 陈旧：判据是看**平坦区**（cache 陈旧在纯色墙面造暗条，量化损失只在纹理/边缘）。
- 顺带发现但**未改**（避免顺手修）：① ch0 实际 `YUYV 640x480` 采集 + RGA 放大 3 倍到 1080p
  （`dev:/dev/video0` 单段 → `ViNode::ResolveSrc()` 补默认 `:640:480:30`；该机 `YUYV 1080p` 仅 5 fps、
  `MJPG` 才 1080p30，而采集层硬编码 YUYV）；② `prep:split_sps_pps` 键在当前 MPP 版本不存在，
  每次 `open()` 都报 `failed ret -1`，从未生效。

原理 → `BUG_CASES §2.53` / `INTERVIEW §4.64`。

### 5.87 L2 · 「残影」不是编码器：真 1080p30 = MJPG 采集 + 软解，附「相机 16% 重复帧」与「libswscale 无 NEON」（2026-12-08）

**需求口径**（用户 2026-12-08）：横条纹修完后**首要解决残影**（镜头移动时画面拖影/糊）。

**取证顺序（先证伪，再定量）**

| 步 | 做法 | 结论 |
| --- | --- | --- |
| 1 | 取 `/tmp/recD`（修好横条后录的平移段）n=29 P 帧 vs n=30 IDR | 两帧画面**完全同款**（差 `YAVG=2.3`）⇒ 没有「帧混了/混入别的帧」 |
| 2 | 全段 `tblend` 帧间差 | 8 段 `avg 0.17~0.61`、**无 near-zero 重复帧**；且整轮录制其实没怎么动（没有可用平移素材） |
| 3 | 文件源 `config/2.mp4`（h264 1080p30 真值）→ 同一条编码链 → 录 fmp4 → 逐帧比 | **PSNR Y 36.2 dB / SSIM 0.972**（qp=33）⇒ **编码器不是残影主因**，不必先动 QP |
| 4 | `ffprobe` 段内 pts 间隔 | 33/34 ms 二值分布（无抖动）⇒ 不是时间戳导致播放器重复帧 |
| 5 | 相机直接抓帧（绕过全部代码）`ffmpeg -f v4l2 YUYV 640x480@30` 6 s | **178 帧里 29 帧与前一帧逐字节相同（16%，每 ~7 帧一次）** ⇒ UVC 在弱光下用重复帧凑帧率 |
| 6 | 同上换 `MJPG 1920x1080`（`-c copy` 不转码） | 同样 1/7 重复 ⇒ 与格式/分辨率无关，是相机/驱动行为 |
| 7 | `v4l2-ctl --list-formats-ext` | `YUYV 1080p` 只有 **5 fps**（USB2：1920*1080*2B*30 ≈ 124 MB/s 带不动）；`MJPG 1080p` = 30 fps；`NV12 1080p` = 5 fps |
| 8 | 现状采集参数 | ch0 实际是 **`YUYV 640x480` 采集 + RGA 放大 3 倍**（横向 3×、纵向 2.25×，4:3→16:9 画幅也变） |

**根因**（三条叠加，都被「静止场景」掩盖）

1. **假 1080p**：`v4l2_capture.cpp` 把 `S_FMT` 写死 `V4L2_PIX_FMT_YUYV`，配置只写 `dev:/dev/video0` → 默认 `640:480` ⇒ 整幅没有细节，只能靠放大，运动时糊成一片。
2. **16% 重复帧**：相同画面被编码两次 ⇒ 运动时「画面卡住一帧」，观感正是残影/拖影。
3. **转换链被拖慢**：本机 `libswscale.so`（`install/rk3588/lib` 与 `3rdparty/rk3588/ffmpeg/lib` **md5 相同**）**不含 NEON**（416 KB、0 个 neon 符号）⇒ 1080p 同尺寸 YUVJ420P→NV12 实测 **14.3 ms/帧**。

**改动**（`src/platform/capture/v4l2_source/v4l2_capture.{h,cpp}`）

- `src` 第 4 段新增 `MJPG`/`MJPEG` 令牌 → 请求 `V4L2_PIX_FMT_MJPEG`，并用 **libavcodec 软解**成 NV12（MPP 硬解不可用，见下）；
- **S_FMT 回读校验**：驱动静默改格式/尺寸一律判死（旧 README 已记的薄弱点，现在变成硬失败 + 明确日志）；
- **重复帧去重**：压缩帧逐字节比较（152 KB `memcmp` ≈ 15 µs），相同则 QBUF 后丢弃、不落池不编码；
- **手写 YUV420→NV12 快路径**（同尺寸 + 平面 420）：Y 走「full→limited」256 项 LUT、UV 交织，**2.35 ms**；缩放/其它格式才回 sws。

**客观数据（同机同相机）**

| 项 | 改前（YUYV 640x480 → RGA 放大） | 改后（MJPG 1920x1080 + 软解） |
| --- | --- | --- |
| 采集单帧耗时 `vi0` | 1.8 ms（放大本身便宜，但源只有 640x480） | **8.1~8.3 ms**（解码 ~7 ms + 转换 ~1.2 ms） |
| 输出分辨率 | 1920x1080（**内容仅 640x480**） | 1920x1080（**真 1080p**，画幅比例正确） |
| 逐字节重复帧 | 16% 直通到码流 | 丢掉（18 s 丢 61 帧） |
| 单帧总耗时 | 13.4 ms | **15.2 ms**（`vi0 8.1 + ai0 0.04 + osd0 3.0~3.6 + rtsp0 6.9`） |
| 出帧率 | 29.8 fps（其中 16% 是重复帧） | **24.9~25.5 fps**（= 相机真实唯一帧率） |

- 解码/转换分离测量（`/tmp/probe`，不进仓库）：纯解码 **7.0 ms**（`thread_count` 1/2/4/8 无差别）、sws→DRM 14.2 ms、sws→malloc 14.4 ms（⇒ **不是非 cacheable 写导致**，是 sws 本身）、手写 LUT 2.35 ms、纯拷 1.17 ms。
- MPP 硬解 MJPEG **不可用**：`mpp_init(MPP_VIDEO_CodingMJPEG)` 返回 0，但 `decode_get_frame` 2000 次轮询一帧不出，且 `mpp_platform: client 12 driver is not ready!`。
- 软解吞吐（ffmpeg CLI 同库）：纯解码 **299 fps** / 含转 NV12 **116 fps**。

**验收**

| 项 | 结果 |
| --- | --- |
| 构建 | `make -j4` → **RC=0** |
| 冒烟（MJPG 单路） | `[V4l2Capture] MJPG 1920x1080 → NV12 1920x1080 解码后端: avcodec(mjpeg)（不缩放）`；`vi8=8.08 ms`、`节点合计=15.16 ms`、`实测=24.90fps`；段 `ffprobe` = `1920x1080` |
| 冒烟（默认 `config/node.json` 4 路） | `[builder] 建成 4 条`；ch0 走 MJPG，`vi0=8.335 ai0=0.044 osd0=3.551 rtsp0=6.949`、`实测=25.54fps`；`[ai] infer=22.6ms dropped=0 rga_fail=0`；无残留进程 |
| 画面 | 抽帧对比：改前终端文字/窗框/盒子全糊（是 640x480 放大），改后**文字清晰、比例正确**（`/tmp/gt/new1080.jpg` vs `/tmp/gt/enc1080.jpg`） |
| 全量回归 | `make test` → **RC=0**，0 条 `[FAIL]`（T3 新增 2 条断言「ch0 必须显式五段 + MJPG」） |

**未做 / 未证（写明）**

- **相机侧运动模糊（曝光 ~1/30 s）无法消除**：该 UVC 相机只暴露 `brightness/contrast/saturation/hue/WB`，**没有曝光控件**；要再降拖影只能上更高帧率（实测 MJPG 1080p 可跑到 60 fps，但软解+编码 CPU 与码率都会翻倍，本轮未开）。
- 3 路都切 MJPG 1080p 的余量**没验**（单路 `vi=8 ms`；软解是 CPU 活，3 路约 24 ms 解码 + 编码 21 ms，超过 33 ms 预算的风险已写在 README §5）。
- 未做「重复帧检测」的单元测试：`memcmp` 判重只在真机冒烟里验证（需要在跑道上才有重复帧）。
- `prep:split_sps_pps` 每次 `open()` 仍报 `failed ret -1`（当前 MPP 版本没这个键），仍未处理。

原理 → `BUG_CASES §2.54` / `INTERVIEW §4.65`。

### 5.88 L2 · 电子变倍落进 `VpssNode`：`blit()` 就是变倍（RGA 探针 → 节点 E2E → T15，2026-12-08）

**背景**：用户问「RGA 里有变倍的函数吗？直接在 VpssNode 调用，评估」。
结论：**不需要新原语** —— `plat::RgaInterface::blit(src, srect, dst, drect)` 在
`srect` 与 `drect` 尺寸不同时即为缩放，一条 `improcess` 同时完成 裁 ROI + 放大 + 色转。

**① 探针（仓库外 `/tmp/probe/zoom_bench.cpp`，真实 MPP DRM dma-buf，N=20）**

| 倍率 | ROI | avg / min | Y 采样 | UV 交织 |
| --- | --- | --- | --- | --- |
| 1.0× | 1920×1080@(0,0) | 1.21 / 1.10 ms | **0/4 失配** | U=100 V=150 OK |
| 1.5× | 1280×720@(320,180) | 1.94 / 1.85 | 3/4（±3 插值） | OK |
| 2.0× | 960×540@(480,270) | 1.69 / 1.64 | 3/4 | OK |
| 3.0× | 640×360@(640,360) | 1.67 / 1.65 | 3/4 | OK |
| 4.0× | 480×270@(720,404) | 1.72 / 1.68 | 3/4 | OK |
| 5–7× | 384×216 … 274×154 | 1.71–1.74 | 3/4 | OK |
| **8.0×** | 240×134 | **`IM_STATUS_FAILED`** | — | — |
| 对照 | same-size blit 1080p | 1.24 | — | — |
| 对照 | `crop_to_origin` 960×540 | 0.37 | — | — |

读法：缩放动作几乎免费（2× 只比 same-size 多 0.45 ms），成本主要是写满 1080p 目标；
1.0× 的 0/4 证明通路与对齐正确；1.5~7× 的"失配"是双线性正常差（探针图案 8 px 斜条纹）；
**单次放大上限 = 7×**（8× 被驱动拒单）。→ `kMaxZoomRatio = 7.0`，>4× 告警画质。

**② 节点实现（`module_vpss`）**

- `zoom {ratio,cx,cy}` 解析（ratio 1.0~7.0、cx/cy 0~1，逐字段回退不整段作废）；
- `ZoomRoi()` 纯函数算 ROI（偶数对齐 + 帧内夹紧 + ≥2×2）；
- `process_frame()` = 一条 `rga_->blit(RgaImageOf(*src), roi, RgaImageOf(*dst), 整幅)`；
- 输出帧从「每块一份」改成 **节点自持 12 帧环**（`out_frames`，2~32）：
  老方案在池 64 块上会撑出 **190 MiB** 常驻，新方案 **35 MiB**；
- 环帧以 **`FrameRef` 借用视图**挂到 `out_slot`（槽位即所有权，直接挂会与
  `MemMeta::clear()` 双重 delete），`MemMeta::frame()` 新增为「两种挂法都认」的取帧入口；
- `PushNode` 新增可配 **`src_slot`**（默认 `nv12`，老配置零变化），取不到则该槽位
  回退 `nv12` + 告警一次（否则配错槽位 = 黑屏，比"没变倍"难查得多）。

**③ E2E（真机 UVC + MJPG 1080p，`/tmp/zon` 单通道配置，12 s）**

| 项 | 结果 |
| --- | --- |
| 启动 | `[vpss0] 电子变倍已就绪: ratio=2 中心=(0.5,0.5) 后端=rga 输出帧=12(环形，约 35 MiB@1080p)` |
| 环 | `[vpss0] 输出帧环: 12 x 1920x1080 nv12(stride=1920 stride1=1920) 槽位=vpss_out fd=78` |
| 首帧 | `[vpss0] 变倍首帧: 源 1920x1080 ROI=(480,270) 960x540 → 1920x1080 ratio=2` |
| 耗时 | `vpss0 = 1.776 ~ 1.981 ms`（与探针 1.69 ms 一致） |
| 链路 | `vi0=7.8~11.1 osd0=2.8~3.8 rtsp0=6.8~7.4`，`实测=24.87~25.68 fps`（与关变倍时同档） |
| 内存 | `VmHWM 43,744 kB`（开变倍）vs `43,832 kB`（关）—— MPP DRM 缓冲 CPU 不落笔，**不进 RSS** |
| 退出 | `media_rc=0`、无残留进程 |
| 像素判据 | 同一场景连拍两帧做 PSNR：**on≈off 中心 960×540 放大 2× = 24.0 dB** ＞ 未变倍 11.6 dB ＞ 3× 13.9 dB ⇒ 画面确实是"中心 2× 放大" |

**④ T15 单测（新）**：`scripts/tests/t15_vpss.cpp`（29 项：关闭档/几何/夹紧/奇数源/
极小源/幂等）+ `run_t15_vpss.sh`（+配置口径 4 项 +源码守卫 3 项）→ **39 PASS / 0 FAIL**。
源码守卫专治本项目最贵的两类错误：`need_process_` 漏算变倍（配了没反应）、
`run()` 透传判据只看 `pre_opened_`（只配变倍时预处理门面本来就不开）。

**⑤ 回归**：`make -j4` **RC=0 / 0 warning**；`make test` **RC=0**（13 个 `run_t*.sh` 全绿，
0 条 `[FAIL]`，含新增 T15）。

**未做 / 未证（写明）**

- **变倍后 OSD 不在流里**（按代码路径确定，未抓帧对比）：ch0 链序是
  `vi → vpss → ai → osd → push`，`osd` 就地画在 `nv12` 上，而 `push` 读的是
  `vpss` 阶段产出、更早的 `vpss_out` ⇒ 变倍流是"干净画面"，文字/十字线不跟随。
  要"带叠加的变倍流"就把 `vpss` 节点挪到 `osd` 之后（配置改一行，代价是叠加层被放大插值）。
  默认 `enable=false`，所以基线行为未受影响。
- AI 看的是全幅 `nv12`（不跟随变倍）；"变倍区域与检测框叠加"未做。
- 3 路并发 MJPG 1080p **+ 变倍** 的 CPU 余量未验（单路只多 1.8 ms）。
- `ZoomRoi` 有单测，但**像素级算法正确性只有真机 PSNR 判据**（RGA bilinear 与
  ffmpeg `flags=bilinear` 不同算法，24 dB 已属"同内容"量级）。
- 变倍与 `dst_fmt`/`preprocess` 组合：变倍路径恒输出 NV12 且不调 `pre_.convert_only`，
  叠加走 `overlay_only`（失败只告警不丢帧），未做组合实测。

原理 → `BUG_CASES §2.55` / `INTERVIEW §4.66`。

### 5.89 L2 · 媒体进程三类控制命令：OSD 开关 / 变倍 / 录像开关（2026-12-09）

**目标**：把「OSD 开关、变倍、录像开关」变成总线下发的命令（协议 `0x01xx` 段），
运行期生效、不重启进程。开工前先核对了现状：`osd.enable`（`0x0101`）**早就有**且已接线，
缺的是**变倍**与**录像开关**，以及分发器「所有命令都落到 OSD」这个隐含假设。

**改了什么**（4 层，一动全动）

| 层 | 文件 | 要点 |
| --- | --- | --- |
| 协议真源 | `src/comm/protocol/media.json` | 新增 `0x0120 zoom.ratio`（int **100…700** = 百分比倍数）、`0x0130 record.enable`（bool）；**每条命令加 `node`**（osd/vpss/record） |
| 表契约 | `protocol_spec.{h,cpp}` / `scripts/protocol/gen_protocol.py` | `NodeTarget` 枚举 + `PatchShape::kZoom`；生成器白名单校验 + `--emit-md` 多一列；生成物 11 → **13** 条 |
| 节点 | `module_vpss` / `module_record` / `module_push` | `VpssNode::hot_set_zoom` + run 线程 `reconcile_zoom()`；`RecordNode::hot_set_enabled` + `live_enable_` + **参数集探针**；`PushNode` 每帧重算下游是否要码流 |
| 分发器 | `src/main/media/media_command_bridge.cpp` | 按 `spec->node` 分流到 osd / vpss / record；`CollectNodes<>` / `ApplyPatchToNodes<>` 模板去重 |

**验收 ① 离线单测（新 T16）**：`scripts/tests/t16_cmd.cpp` + `run_t16_cmd.sh` →
**63 PASS / 0 FAIL**（其中 test_cmd 52 项：patch 形状、范围 99/700/800、类型错、selector 被拒、
二进制 TLV 与 JSON 编出同一个 patch、`node` 归属、0x0140 未知命令；守卫 11 条：分发器分流 /
push 每帧重算 / record 用 live 开关 + 探针 / vpss 帧边界落地 / media.json 全条有 node / `--check` 无漂移）。

**验收 ② 真机 E2E**（broker + `install/rk3588/bin/mosquitto_pub`，ch0 = `/dev/video0` MJPG 1080p，
vpss 配置 `enable=true ratio=2.0`、push `src_slot=vpss_out`，`record.enable=false` 起步）：

| seq | 命令 | 回执（`evs/v1/media/rpy` 原文节选） | 节点日志 |
| --- | --- | --- | --- |
| 11 | `osd.enable=false` | `{"code":"ok","dirty":true}`（257） | `[osd0] 热更: patch {"enable":false} → enable=false 生效元素=1/4` |
| 12 | `zoom.ratio=300` | `{"code":"ok","dirty":false}`（288） | `[vpss0] 热更: zoom ratio=3 … 已生效（后端=rga）` |
| 13 | `zoom.ratio=800` | `{"code":"bad_value","err":"value: zoom.ratio 必须在 100..700（当前 800）"}` | （控制面拦下，没到节点） |
| 14 | `zoom.ratio=200` ch=3 | `{"code":"no_channel","err":"没有 channel=3 的 vpss 节点"}` | — |
| 15 | `record.enable=true` | `{"code":"ok"}`（304） | `[rec0] 录制已按命令开始（下一个 IDR起开新段）` → `[rec0] 开始录像: recordings/ch0_20261208_145428.mp4 (1920x1080, h265, 30fps)` |
| 16 | `record.enable=false` | `{"code":"ok"}` | `[rec0] 录制已按命令停止（当前段已收口，累计 1 段）` |
| 17 | `osd.enable=true` | `{"code":"ok","dirty":true}` | `[osd0] 热更: … enable=true 生效元素=1/4` |
| 18 | `zoom.ratio=100` | `{"code":"ok"}` | `[vpss0] 热更: zoom.ratio=1 → 变倍已关闭（本节点不再产出 "vpss_out"…）` |

- 落盘文件实测可播：`ffprobe` → `hevc 1920x1080 duration=13.834 s size=137843`（运行期开录 → 13.8 s → 命令关闭 → 段收口成 `.mp4`）。
- 帧率与耗时不受影响：`实测=24.4~26.1 fps`、`vpss0≈1.7~2.0 ms`、`rec0=0.001 ms（未录）/ 0.008~0.046 ms（在录）`。
- 收尾干净：`pgrep -a evs_media` / `mosquitto` 均为空；`media_rc=0`。

**验收 ③ 构建**：`cmake --build out -j8` → **RC=0 / 0 warning**（含新 `test_cmd` target）。

**验收 ④ `make test`**：T16 绿；`T3` 出现 **1 FAIL**，原因是**工作树配置**（`config/node.json`
的 `vpss.enable=true` + `push.src_slot=vpss_out`，本会话之前就在的变倍实验改动）与 T3 断言的
「基线 `vpss.enable=false`」不一致，与本次代码改动无关 —— 用 `git show HEAD:config/node.json`
复跑 T3 得 `115 pass / 2 fail`（那两条是 MJPG 五段式断言，属上一轮未提交的采集改动）。
两条断言互相矛盾（一边要 vpss 开、一边要 vpss 关），**基线取哪种由用户定**，本轮不动配置。

**踩到的坑（本轮修掉，写进 INTERVIEW §4.67）**：第一次 E2E 里 `record.enable=true` 回执 `ok`，
但一段都没录到 —— `[Mp4Muxer] 参数集不完整（h265 需要 VPS+SPS+PPS）`。
根因是 **MPP 只在流启动后的头几个 IDR 里带参数集**，而默认 `record.enable=false` 时录制节点
根本不接触码流 → 参数集永远是空的。修法：`observe_packet()` 在**关闭期也攒参数集**
（只读、不写盘），并且 `wants_encoded_packet()` 在「参数集没齐」时仍然索取码流，
攒齐即停（回到零开销）+ 600 帧放弃兜底。

**未做 / 未证**

- 命令**不落盘**：`zoom.ratio` / `record.enable` 重启后回到 `config/node.json` 的值
  （要持久化得改 `NodeConfigManager`，另一个任务）。
- `zoom.center`（平移取景）没有命令：本轮只做了倍率；节点侧 `hot_apply_patch` 已支持
  `{"zoom":{"cx":…,"cy":…}}`，加命令只需在 `media.json` 加一条。
- 变倍倍率**平滑过渡**（ramp）未做：命令是阶跃，肉眼可见一次跳变。
- 3 路并发 + 变倍 + 录像的 CPU/磁盘余量未压测（单路实测：变倍 1.8 ms、录制 0.008~0.046 ms/帧）。
- 只验了 MQTT 通道；UDP 侧命令编解码有单测（T16 A12/A13），但传输层仍未实现（见 protocol/README §6）。

原理 → `INTERVIEW §4.67`。

**补记（同日）**：`src/comm/protocol/README.md` 新增 **§11 附录：全部命令的发送示例**（13 条命令
逐条 `mosquitto_pub` + 回执 + 9 种失败 `code` 对号入座 + 连发脚本 + 「不覆盖什么」）。
文档里的 24 个 payload 用一次性脚本对着 `media.json` 核过一遍（`action` 可解析 / `value` 类型与
范围 / `selector` 策略 / 13 条命令全覆盖），结果 `24 payload / 0 不符 / 全覆盖`；
脚本是 `/tmp/check_doc_examples.py`（**未入库**，要长期防漂移应并进 T16 守卫）。

**补记（同日 · 逐脚本复跑 + 文档全量同步后的最终回归）**

跑法：逐个 `bash scripts/tests/run_t*.sh`（等价 `make test` 的循环，差别只是不让 `set -e` 在前面红掉后面）：

| 脚本 | 结果 |
| --- | --- |
| T11 | `PASS=115 FAIL=0 SKIP=2`（离线 101 + `--run` 14） |
| T12 | `PASS=7 FAIL=0` |
| T13 | `PASS=6 FAIL=0` |
| T14 | `PASS=4 FAIL=0` |
| T15 | `39 PASS / 0 FAIL / 0 SKIP` |
| T16 | `63 PASS / 0 FAIL / 0 SKIP` |
| T1 | `ALL PASS (fails=0)`（18 项） |
| T2 | `ALL PASS (fails=0)`（53 项） |
| **T3** | **`passes=118 fails=0 skips=0`**（收口后重跑，见下方 §5.90） |
| T5 | `passes=65 fails=0 skips=2` |
| T6 | `全部通过（fail=0）`，**但 MQTT 段 14 条 SKIP**（本轮没起 broker → 29/43） |
| T7 | `全部 PASS`（264 项） |
| T8 | `PASS=20 FAIL=0` |
| T9 | `ALL PASS`（307 项） |

- **T3 那 1 条失败曾判为"基线冲突"**（`scripts/tests/t3_node_json.cpp:258` 断言 ch0 `vpss.enable == false`，
  而工作树为实测电子变倍已置 `true` + `zoom.ratio=2.0` + push `src_slot=vpss_out`）。**已收口**：
  默认基线取「`enable=true` + `zoom.ratio=2.0` + push `src_slot=vpss_out`」（= 真机 E2E 验证过的那个状态），
  断言从"钉死某个 bool"改成**校验两侧口径一致**（`push_src_slot == "vpss_out"` ⟺ `enable && ratio>1`），
  T3 **118 PASS / 0 FAIL**。取证与动机见 §5.90。
- 其余 13 套 RC=0（T3 收口后 **14 套全绿**，见 §5.90）；`gen_protocol.py --check` RC=0（13 条命令）；`git diff --check` CLEAN。
- 本轮**只改文档**（含 `config/node.json` 的 `_comment` 一处文字），未改 C++ / CMake，
  故未重新编译 —— 上面结果对当前工作树的源码有效。

---

### 5.90 L2 · T3 的"基线冲突"收口：断言不该钉死配置取值，只该钉死两侧不变式（2026-12-09）

**背景**：§5.89 补记里 T3 唯一的红项是 `FAIL : ch0 的 vpss 当前为 enable=false`
（`t3_node_json.cpp:258`）。它红的不是代码，而是**断言把"某个时刻的配置取值"当成了契约**：
`VpssNode` 刚出生时是桩，所以当年写下「断言 `enable=false`（不在链路上）」是对的；
2026-12-08 它变成能用的电子变倍节点、2026-12-09 真机 E2E 又把 ch0 打开 ⇒ 这条断言必然过期。

**改法**（`scripts/tests/t3_node_json.cpp`，B2 段之后）：删掉 `enable == false` 这一条，换成三条
**不变式**（任何基线都成立，换默认值不用再改测试）：

| 断言 | 守的是什么 |
| --- | --- |
| `zoom.ratio ∈ [1.0, 7.0]` | 8× 会被 RGA 驱动拒单（`kMaxZoomRatio` 的实测上限），写超了是**运行期**才炸 |
| `(push.src_slot == "vpss_out") == (vpss.enable && ratio > 1)` | 两边口径必须一致：`ratio>1` 却仍取 `nv12` ⇒ 变倍白配（画面没变，人眼分不清是配置错还是代码没生效）；`ratio=1` 却取 `vpss_out` ⇒ 每帧一次"取不到槽位"回退告警 |
| （保留）`ch0 第 2 个节点是 vpss` | 拓扑位置（v1 起就在这，没动） |

**为什么不是"把断言改成 `enable==true`"**：那只是把同一个坑换一个方向踩 —— 下次谁把变倍关掉
（比如排障）测试又红，而代码一行没错。**测试要钉的是"两侧关系"，不是"某一侧的取值"**；
这与 T15 第 3 步（配置口径：`ratio` 与 `push.src_slot` 必须一致）是同一条不变式，两处从不同角度守。

**结果**：

```
./scripts/tests/run_t3_node_json.sh
==== T3 node.json 自检结果: passes=118 fails=0 skips=0 ====
RC=0
```

（断言净变化：删 1 条、加 3 条 ⇒ 116 + 3 − 1 = **118**；`fails` 由 1 → **0**，14 套脚本自此全绿。）

**没变的部分**：`config/node.json` 的取值一个字没改（默认基线 = `enable=true` / `zoom.ratio=2.0` /
push `src_slot=vpss_out`，即真机 E2E 验证过的状态）；`config/node.json` 里 vpss 段的 `_comment`
只把"基线待定"改成"这就是基线 + 怎么关"。

**原理与面试说法** → `BUG_CASES §2.57`、`INTERVIEW §4.68`。

### 5.91 L2 · 「倍率发回 1.00× 画面卡死」：透传分支漏挂 `out_slot` → 下游读到池化块上的旧帧（2026-12-09）

**现象**（真机 E2E，ch0 基线 `vpss.enable=true` / `zoom.ratio=2.0` / push `src_slot="vpss_out"`）：
总线下发 `zoom.ratio=100` → RTSP 画面**停在最后一帧**，客户端不断流、服务端无异常日志、
`push` 的回退告警一次都没打；再发 `zoom.ratio=250` → 立刻恢复。

**取证顺序（先否掉"编码器/网络"再往上游走）**

| 步 | 手段 | 结果 |
| --- | --- | --- |
| 1 | 2.0× 下间隔 2 s 抓两张（`ffmpeg -frames:v 1 -c:v mjpeg`） | PSNR **47.07 dB**（场景静止的正常量级 ⇒ 通路会出帧） |
| 2 | 发 `zoom.ratio=100` 后同法抓两张 | PSNR **43.58 dB**、帧内容**完全相同**（`framemd5` 去重后只剩 1 条） ⇒ **冻结** |
| 3 | 相邻两帧（切变前 vs 切变后） | PSNR **13.49 dB** ⇒ 帧**确实换了**（修复后）；修复前同一对比是 46.6 dB（= 没换） |
| 4 | 再发 `zoom.ratio=250` | 与上一张 PSNR **12.42 dB** ⇒ 恢复运动 |
| 5 | 日志 | 只有 `[vpss0] 热更: zoom.ratio=1 → 变倍已关闭…`，**没有** `push` 的"块上没有 vpss_out 槽位" |

第 5 步是关键：下游**没报取不到帧**，说明它取到了帧 —— 只是取到了**同一张旧图**。

**根因**：`VpssNode::run()` 的透传分支（`!enable_ || !need_process_ || (!pre_opened_ && !zoom_enabled_)`）
只做 `push_input_pipe(block)`，**没有挂 `out_slot_`**；而 `MemPool::release()` 的 `block->reset()`
**不清槽位表**，块被 `ViNode` 重新 `set_ptr("nv12", …)` 后仍带着上一轮的 `FrameRef`（指向变倍
输出帧环里的某一帧）。`PushNode` 每帧 `frame("vpss_out")` 都拿到这个非空旧指针 ⇒ 编码器逐帧编
同一张图。属于"发布方停止发布 ≠ 下游取不到"（B58）。

**改了什么**

| 文件 | 改动 |
| --- | --- |
| `module_vpss.cpp` | 透传分支加 `mount_src_as_output(block)`：把本帧源帧以 `FrameRef` 借用挂到 `out_slot_`（零拷贝；`src_slot_==out_slot_` / `enable_=false` 时跳过）；`reconcile_zoom()` 的关闭日志改成"切回透传，`vpss_out` 每帧借用源帧" |
| `module_vpss.h` | 新增 `mount_src_as_output()` 声明 + 契约注释（只要 `enable_` 为真，`out_slot_` 每帧都指向本帧） |
| `run_t15_vpss.sh` | 新增 4d/4e 两条源码守卫；3e 配置口径放宽成三段（`!enable`→`nv12`；`ratio>1`→`vpss_out`；`ratio=1`→皆可） |
| `t3_node_json.cpp` | 同一条不变式同步放宽成三段（T3 项数不变） |
| 文档口径 | `module_vpss/README` §5、`comm/protocol/README` §3.1/§9/§11.11、`config/README` §5.2、`config/node.json` 的 `_comment`：从"会回退 nv12 并告警一次、别当 bug 报"改成"切回透传、槽位仍每帧挂着源帧、`push.src_slot` 不用改" |

**结果**

```
cmake --build out --target evs_media test_vpss   →  RC=0
./scripts/tests/run_t15_vpss.sh                  →  T15 VPSS: 41 PASS / 0 FAIL / 0 SKIP   RC=0
./scripts/tests/run_t3_node_json.sh              →  passes=118 fails=0 skips=0            RC=0
真机：2.0× → 100 → 250 全程画面连续；1.00× 抓图为**全幅实时画面**（OSD 文字 + 整幅桌面）
日志：[vpss0] 热更: zoom.ratio=1 → 变倍已关闭（本节点切回透传："vpss_out" 每帧借用源帧，下游照常取得到本帧的全幅画面）
```

T15 断言数 39 → **41**；全局 ~1122 → **~1124**（`STATUS` / `HANDOFF` §0 / `delivery/*` 已同步）。

**原理与面试说法** → `BUG_CASES §2.58`（索引 B58）、`INTERVIEW §4.69`。





1. 本文只写**测试证据**；方案写 `DESIGN_MULTI_PIPELINE.md`，现状写 `STATUS.md`，规矩写 `HANDOFF.md`，**已定案 bug 的原理剖析与面试要点写 `BUG_CASES.md`**（分工见 HANDOFF R5）。
2. 本文超过 ~400 行时，把最早的 L1 行折叠成一行汇总（"2026-11 共 N 次构建通过"），L2/L3 明细保留。
3. 若某条记录后来被推翻（例如复测失败），**不改旧记录**，追加新记录并注明「推翻 5.x」。