# EdgeVisionService 常用命令手册（分类 · 作用 · 实测输出）

> 本文只回答一件事：**想干某件事，该敲哪条命令**。每条命令都写明「作用 + 为什么这么写 + 实测输出」。
> 分工：**规矩**在 [HANDOFF.md](../HANDOFF.md) §2 · **测试证据**在 [TESTLOG.md](../history/TESTLOG.md) · **bug 原理**在 [BUG_CASES.md](../history/BUG_CASES.md) · **命令**在本文。
>
> 适用：分支 `rk3588`、板端 aarch64 本机编译（cmake 3.22 / g++ 11.4 / 8 核）。
> **所有命令默认从仓库根执行**：`cd /mnt/nvme/workspace/EdgeVisionService`。
> 标注「✅ 实测」的条目于 **2026-11-10** 在本机真跑过，输出为当时原文摘录；其余为按仓库约定给出的等价写法。

## 目录

- [0. 三条通用套路（先读这段，后面的命令都靠它读结果）](#0-三条通用套路先读这段后面的命令都靠它读结果)
- [1. 构建](#1-构建)
- [1.2 打包发版（版本号 = 语义版本 + 编译戳）](#12-打包发版版本号--语义版本--编译戳)
- [2. 运行程序与优雅退出](#2-运行程序与优雅退出)
- [2.8 总线下发媒体控制命令（OSD / 变倍 / 录像开关）](#28-总线下发媒体控制命令osd--变倍--录像开关)
- [3. 看内存（进程级 / 堆级 / 泄漏）](#3-看内存进程级--堆级--泄漏)
- [4. 临时探针：写文件、编译、运行（不污染仓库）](#4-临时探针写文件编译运行不污染仓库)
- [5. 进程 / 端口 / 线程 / 设备](#5-进程--端口--线程--设备)
- [6. 自检脚本（无硬件依赖）](#6-自检脚本无硬件依赖)
- [7. Git（提交 / 校验 / 推送）](#7-git提交--校验--推送)
- [8. 文档一致性体检](#8-文档一致性体检)
- [9. 踩过的坑速查表](#9-踩过的坑速查表)
- [10. 一屏自检（复制粘贴）](#10-一屏自检复制粘贴)
- [11. 崩溃现场：报告 / core / 符号化](#11-崩溃现场报告--core--符号化)
- [12. 部署 / 开机自启（systemd）](#12-部署--开机自启systemd)
- [12.6 远程下发升级命令（MQTT）](#126-远程下发升级命令mqtt-命令通道)
- [13. 终端：单终端纪律 + 关掉多余的集成终端](#13-终端单终端纪律--关掉多余的集成终端)

## 0. 三条通用套路（先读这段，后面的命令都靠它读结果）

### 0.1 输出落盘再读（对付超时 / 输出被截断）

```bash
{ echo '=== 段1 ==='; cmd1; echo "RC1=$?"; echo '=== 段2 ==='; cmd2; echo "RC2=$?"; } > /tmp/out.txt 2>&1; cat /tmp/out.txt
```

**作用**：一次跑多条命令、把 stdout+stderr 一起写盘，避免终端只回显一半；`cat` 出来即完整证据。
**为什么**：构建/运行动辄几十秒到几分钟，直接看终端容易只看到尾部；落盘后可反复 `grep` 定位。
⚠️ 别写成 `{ ...; cat /tmp/out.txt; } > /tmp/out.txt` —— 会报 `cat: /tmp/out.txt: input file is output file`（今晚已踩）。

### 0.2 先拿行号，再定点读（不要整篇读）

```bash
grep -nE '^#{1,3} ' docs/HANDOFF.md            # 拿全部章节行号（~150 token）
grep -n 'P0-5' docs/STATUS.md | cut -c1-160    # 只打印命中行前 160 列，避免刷屏
sed -n '93,145p' docs/HANDOFF.md               # 读指定行区间
awk '/^### 4\.1/,/^### 4\.2/' docs/STATUS.md   # 抓两个标题之间的一整节
grep -c 'slot_free<FrameBuffer' src/common/MemManager/MemMeta.h   # 只数出现次数（0 = 已删干净）
```

**作用**：把「读文档」成本从全文 token 降到几百。
**为什么**：`core.handoff` 明确要求「不要全仓扫描」；`cut -c1-N` 是防刷屏的关键，中文一行能到 300+ 列。

### 0.3 每条命令后面立刻验退出码

```bash
cmd; echo "RC=$?"
```

**作用**：`RC=0` 才算通过，不靠「看起来没报错」判断。
**为什么**：管道最后一环决定退出码 —— `cmd | tail -2` 的 RC 是 `tail` 的，永远 0；要看真实结果用 `PIPESTATUS[0]` 或先落盘。

---

## 1. 构建

### 1.0 依赖放置（clone 后第一件事）

| 依赖 | 期望位置 | 仓库里有什么 |
| --- | --- | --- |
| FFmpeg 5.x（头文件 + `.so`） | `install/<platform>/{include,lib}` | **不入库**（在 `.gitignore` 里），需自备 |
| Rockchip MPP | 同上（`librockchip_mpp.so`） | 同上 |
| ZLMediaKit（`libmk_api.so`） | 同上 | 同上 |
| mosquitto 2.0.22 | 同上（`sbin/mosquitto` = broker，`lib/libmosquitto.so.1` = 客户端） | 已源码构建安装（`WITH_TLS=ON`）；**只有通信进程 `evs_comm` 用它** |
| OpenSSL 3.5.4 | 同上（`libssl.so.3` / `libcrypto.so.3` / `include/openssl/`） | 已就地构建；**无 `openssl.pc`**（集成只能用 `find_package(OpenSSL)` + `OPENSSL_ROOT_DIR`） |
| RGA | 同上 | 已安装，代码尚未使用 |
| FreeType（**可选**，OSD 矢量字体） | 系统库或 `install/<platform>` | 未提供；默认 `BUILD_FREETYPE_OSD=OFF`，OSD 用内置点阵字体 |

> ⚠️ `install/`、`3rdparty/`、`out/`、`build/` 全在 `.gitignore` 里且**从未提交过**。clone 下来是纯源码，必须自己把依赖树放到 `install/rk3588/`，否则 `cmake -S . -B out` 会在 `find_package(FFMPEG)` 处直接失败。查找策略见 [cmake/README.md](../../cmake/README.md) §2。

**交叉编译（可选，非当前路径）**

```bash
cmake -S . -B build-rk -DCMAKE_TOOLCHAIN_FILE=cmake/rk3588.toolchain.cmake
cmake --build build-rk -j"$(nproc)"
```

注意：工具链路径写死 `/usr/aarch64-linux-gnu/bin/aarch64-linux-gnu-g++`（需按实际改）、未设 `CMAKE_SYSROOT`、一旦传了 `CMAKE_TOOLCHAIN_FILE` 就把 `TARGET_PLATFORM` 钉成 `rk3588`（不看宿主架构）。

**x86_64 本机构建当前必然失败（P0-1）**：`cmake/FindFFMPEG.cmake` 用 `NO_DEFAULT_PATH` 只查 `install/x86_64`，而该目录为空 → configure 阶段就挂。要在开发机跑需先补 x86 依赖，或给 `FindFFMPEG.cmake` 加 `pkg-config` fallback（见 [../STATUS.md](../STATUS.md) P0-1）。

### 1.1 日常构建（板端 aarch64 本机）

```bash
make                                   # ✅ 首选：= cmake -S . -B out + cmake --build out -j"$(nproc)"
make -j8 2>&1 | tail -2                # 只看结果尾（✅ 实测 2026-11-12：[100%] Built target EdgeVisionService）
make configure                         # 只配置（首次 / 改了 CMakeLists 后）
make reconfigure                       # 强制重跑 configure（新增 option / 清了缓存后）
make rebuild                           # clean 后全量重编（保留手写 run.sh）
cmake --build out --target EdgeVisionService   # 只编某个目标（规则仍由 CMake 定义）
```

**作用**：`make` → configure（首次自动）→ 编译。
**为什么**：顶层 `Makefile` 是**薄包装**，源码/依赖规则全在 CMake；默认构建目录 **`out/`**（`BUILD=` 可覆盖）。等价手写 `cmake -S . -B out && cmake --build out -j"$(nproc)"`；产物在 `out/bin`、`out/lib`。

**清干净重建（慎用）**

```bash
make clean                             # 只清编译目标（CMake --target clean），保留手写 run.sh
make distclean FORCE=1                 # 删整个 out/（未加 FORCE=1 时直接拒绝，防误删）
```

⚠️ `clean` 之所以不 `rm -rf`：构建目录里的 `run.sh` 是手写、不入库的脚本（HANDOFF §1.5），`rm -rf` 会连它一起删。彻底重来才用 `distclean FORCE=1`。

**录像产物清理（`record` 节点）**

```bash
make delete-record                                # 删 out/recordings（分段 + nv12 的 .json + 残留 .tmp）
make delete-record REC_DIR=/abs/path/recordings   # 清别的位置（record.dir 配到绝对路径时）
make info | grep REC_DIR                          # 先看目标目录当前有几个文件 / 多大
```

**落盘位置**：`record` 节点写到「**进程 cwd** / config 里的 `record.dir`」，不是源码目录。`make run-media` / `make run-all` 都在 `out/` 里起进程 → 默认 `out/recordings`；若从仓库根直接跑 `./out/bin/evs_media config/node.json` 则不落 `out/`（本目标只在检测到仓库根 `recordings/` 时**提示**，不替你删）。

**为什么敢 `rm -rf`**：目录里全是产物（`.mp4` / `.h264` / `.h265` / `.nv12` + nv12 的 `.json` + 掉电/崩溃残留的 `.tmp`），删掉不影响构建与配置，下次开录时 `RecordNode` 自动重建目录。`REC_DIR="" | "/" | "." | ".."` 时直接拒绝执行（防误删）。

✅ 实测（2026-11-30，`out/bin/evs_media` 真实录 1 段 → 清理）：

```text
delete-record: out/recordings 共 1 个文件 / 2.4M，例如：
    out/recordings/ch0_20261130_154523.mp4
delete-record: 已删除目录（下次开录时 RecordNode 自动重建）     # RC=0，目录已消失
delete-record: 没有 out/recordings，无需删除                    # 再跑一次，幂等 RC=0
delete-record: REC_DIR='/' 非法，拒绝执行                       # 守卫 RC=2
```


**编译期反证（验证「该编不过的确实编不过」）**

```bash
g++ -std=c++14 -I src/common /tmp/fb_copy_forbidden.cpp -o /tmp/neg; echo "RC=$?"   # ✅ 实测 RC=1
```

✅ 实测输出（P0-10 禁拷贝的证据）：

```text
error: use of deleted function 'FrameBuffer::FrameBuffer(const FrameBuffer&)'
src/common/frame_buffer.h:27:3: note: declared here
error: use of deleted function 'FrameBuffer& FrameBuffer::operator=(const FrameBuffer&)'
```

---

### 1.2 打包发版（版本号 = 语义版本 + **编译戳**）

```bash
make info                                # 先看：当前 EVS_PROCESS / 语义版本 / 构建戳
rm -f .build_stamp && make               # 强制刷新构建戳（下次打包换新版本号）
make package ONLY=media                  # 只打 media 组件包（内部先做增量构建，再打包）
make package VERSION=1.00.01             # 只改配置也要「新版本」时用：手工抬语义版本
make package ONLY=comm COMP_VERSIONS="comm=1.00.02"   # 改单个组件的版本号（合并写回 .versions）
cat .build_stamp .versions               # 戳（YYYYMMDD.HHMMSS）/ 组件版本（每行一个）
```

**版本号怎么来的**：`<语义版本>` + `.` + `<构建戳>`，如 `1.00.00.20261204.210618`。
语义版本在 `.version`（人工），构建戳在 `.build_stamp`（**机器、编译时生成**）。

**构建戳的刷新规则（2026-12-04 起）**：`make` 的 `stamp` target 比较 `out/bin/evs_*` 与 `out/lib/lib*.so`
的 mtime 与 `.build_stamp` —— **只有产物比戳新（或戳文件不存在）才刷新**。
所以：

- 真重编过 → 戳变 → 版本号变（设备侧认得出是新包）；
- 一行代码没改、只是重新打包 → **戳不变 → 版本号不变** → 设备侧 `cmp==0` 判重命中，不重复下载/切链。

**为什么必须这样**：戳如果按「打包时刻」生成，那么同一份二进制每次打包都得到一个新版本号，
设备侧的「同版本就跳过」永远不可能命中 —— 重发一次包就白装一遍（每次 8.4 MB + 切链 + 重启三进程）。
见 `src/upgrade/README.md` §7.11、BUG_CASES §2.36、INTERVIEW §4.44。

**注意**：`make package` 现在 **先做一次增量构建**（`package: build`，无改动约 2–4 s），
目的就是保证「打进去的二进制」与「戳」是同一批产物；戳为空时直接报错，不会产出无法判重的包。

---

## 2. 运行程序与优雅退出

### 2.1 冒烟（最快的一条）

```bash
make run-media                                                              # ✅ 实测 2026-11-14：4 路出帧；Ctrl+C 后 [main] FreeMem 完成，进程正常退出
timeout --preserve-status -s INT 12 make run-media; echo "RC=$?"            # RC=130（见下，不是崩溃）
timeout --preserve-status -s INT 12 scripts/run/out/start.sh; echo "RC=$?"  # ✅ RC=0（start.sh 末尾是 exec）
```

**作用**：验证「能起来并且真的出帧」，会打开摄像头/视频文件并推 RTSP（不像旧版 `make run` 只打印一行就退出）。
**为什么**：`make run` 与 `make run-media` 跑的是**同一份编排**（`evs::media::Run()`，`EdgeVisionService` 只是旧可执行名），所以输出逐行一致，只有 ZLM 日志前缀 `[evs_media]` / `[EdgeVisionService]` 不同；通信进程是另一条链路，`make run-comm` 打的是 `[comm]` 前缀，两者互不替代。三者都会 `cd out/` + 导出 `LD_LIBRARY_PATH`（`out/lib` + `install/rk3588/lib`）+ 跑 `bin/<目标>`，不依赖未入库的 `run.sh`。

★ **退出码 130 ≠ 崩溃**：`make run-*` 的配方是 `cd out && … exec bin/xxx`，Ctrl+C（以及 `timeout -s INT`）会把 SIGINT 同时送给 **make 自己**，make 被打断 → `timeout --preserve-status` 原样转出 **130**（128+2）。程序自身的返回值仍是 **0**（尾部有 `进程正常退出`）；要看程序的 rc 就用 `scripts/run/out/start.sh` 或 `(cd out && ./bin/evs_media ../config/node.json)`。


### 2.2 真实主链路（媒体 / 通信 / 升级三个进程）

```bash
make run-media                                    # 媒体进程，4 路（CFG 默认 ../config/node.json）
make run-media CFG=/abs/path/config/push.json     # 单路（v0 push.json）
make run-comm                                     # 通信进程（COMM_CFG 默认 ../config/comm.json）
make run-comm COMM_CFG=/abs/path/config/comm.json # 换通信配置
make run-upgrade                                  # 升级进程，常驻等 MQTT 命令（UPGRADE_CFG 默认 ../config/upgrade.json）
make run-upgrade ARGS="--status"                  # 一次性动作（--check / --verify=/path/manifest.json 同理）
make run                                          # 历史兼容壳 EdgeVisionService（= evs_media 逻辑）
make run-all                                      # ★ 三个一起跑：日志 out/logs/{media,comm,upgrade}.log，Ctrl+C 一次全收
make logs                                         # 另开终端 tail -f out/logs/*.log（配合 run-all）
```

★ `make run-all` 是**开发态**的一键三进程（不用 sudo、不装 systemd，脚本 `scripts/run/run-all.sh`）：先起 media（等日志出现「条链路已启动」，最多 8 s）→ comm → upgrade；停机先给 media 发 SIGINT（有序 `stop_all` → `FreeMem`，最多等 25 s），再停 comm / upgrade。任一进程自己退出（崩了）→ 打印它的 rc 并整体收尾，退出码非 0；`EVS_PROCESS` 没编的进程自动跳过并告警。生产态仍用 systemd（§12）。
★ 单独调试某个进程照旧用 `make run-media` / `run-comm` / `run-upgrade`（只起一个，前台、日志在终端）。

★ 三个 `run-*` 都隐式依赖各自的构建 target（`run-media: media` 等），所以「改了代码直接 `make run-xxx`」也会先编再跑，不用先 `make`。
★ **是增量构建，不会每次重编**：源码/头文件没变时 `cmake --build ... --target evs_upgrade` 只打印 `[100%] Built target evs_upgrade`，实测整条 `make run-upgrade ARGS="--status"` **490 ms**（其中 0 个文件重新编译；直接跑 `out/bin/evs_upgrade` 是 **22 ms**）。改了 `.cpp` 只重编那一个文件（实测 `touch main_upgrade.cpp` → 只 `Building ... main_upgrade.cpp.o` + `Linking`），改公共头文件才按依赖重编受影响的对象。
★ `ARGS` 只有 `run-upgrade` 与 `run`（兼容壳）会转发；`run-media` / `run-comm` 传参请用 `CFG` / `COMM_CFG`。
✅ 实测 2026-11-15：`make run-all` → 三进程全起（media 出帧 29.9/23.9 fps、comm 报 broker 未起但继续等信号、upgrade 常驻等 MQTT 命令）→ `pkill -INT -f 'scripts/run/run-all.sh'` → media `FreeMem 完成` rc=0 / comm `通道已清理` rc=0 / upgrade `有序退出完成` rc=0，`pgrep` 无残留，`MAKE_RC=0`。另测「进程崩了」分支：`kill -KILL` 打 media → 脚本捕获 rc=137 → 收尾其余两个并 `exit=1`，无残留。

⚠️ `testnode` **当前未参与构建**（`src/main/CMakeLists.txt` 的 `# add_subdirectory(test)` 为注释）；`make run-node` 会提示这一点。需要时取消注释 → `make reconfigure && make`。

**为什么用绝对路径**：构建目录被设为 cwd（`out/`），相对路径会相对 `out/` 解析 —— 这是「配置读不到」的头号原因。

### 2.3 定时跑 + 模拟 Ctrl+C（自动化验证用这个）

```bash
timeout --preserve-status -s INT 12 scripts/run/out/start.sh; echo "EXIT=$?"   # ✅ 实测 EXIT=0
timeout --preserve-status -s INT 12 make run-media;           echo "EXIT=$?"   # 实测 EXIT=130（make 被打断，见 2.1）
timeout --preserve-status -s INT 5  make run-comm;            echo "EXIT=$?"   # 同上；无 broker 也照常停
timeout -s INT 20 bash scripts/run/run-all.sh out; echo "RC=$?"               # 实测 RC=124（timeout 到期）；脚本自身打印 exit=0
```

✅ 实测：走 `start.sh` → `EXIT=0`；走 `make run-*` → `EXIT=130`（SIGINT 打到了 make）。两种方式的日志尾部都是 `[main] FreeMem 完成，进程正常退出` / `[comm] 通道已清理，进程正常退出`，`pgrep evs_media` / `pgrep evs_comm` 无残留 —— 判「程序有没有正常退出」请看日志，不要只看 130。
⚠️ `run-all.sh` 的 SIGINT 由脚本自己 `trap` 收（三进程顺序停止），所以 `timeout` 返回的是它自己的 **124**（到期），脚本最后一行会打 `[run-all] 全部结束（exit=0）`；判据看这一行 + `pgrep` 无残留。
⚠️ 不加 `--preserve-status` 时 `timeout` 自身返回 **124**，别当成崩溃（TESTLOG §5.15 有此备注）。


### 2.4 不用 make 的等价写法（排「是不是 Makefile / 脚本的问题」）

```bash
export LD_LIBRARY_PATH="$PWD/out/lib:$PWD/install/rk3588/lib:$LD_LIBRARY_PATH"
(cd out && ./bin/evs_media   ../config/node.json)      # 媒体进程
(cd out && ./bin/evs_comm    ../config/comm.json)      # 通信进程
(cd out && ./bin/evs_upgrade ../config/upgrade.json --status)   # 升级进程（一次性动作）
(cd out && ./bin/evs_upgrade ../config/upgrade.json)   # 升级进程（常驻，等 MQTT 命令）
```

### 2.5 两个一键启动脚本（`out/` 与 `build/` 各一个，同名 `start.sh`）

```bash
scripts/run/out/start.sh                      # out/bin/EdgeVisionService + config/node.json
scripts/run/out/start.sh config/push.json     # 指定配置（相对仓库根或绝对路径）
scripts/run/build/start.sh                    # build/bin/EdgeVisionService（11-12 旧产物）

timeout --preserve-status -s INT 5 scripts/run/out/start.sh; echo "RC=$?"   # 自动化验证
```

脚本做的事（每次启动都可复查，已打印出来）：

| 项 | 值 | 为什么 |
| --- | --- | --- |
| `ulimit -c` | `unlimited`（失败只告警） | 本机 soft=0，不抬就没有 core |
| `LD_LIBRARY_PATH` | `<构建目录>/lib` + `install/rk3588/lib` | 与 `make run` 完全一致 |
| `EVS_CRASH_DIR` | 默认 `<仓库根>/crash` | 报告集中一处，不随 cwd 漂移 |
| cwd | `<构建目录>` | 与历史实测行为一致（相对资源路径按 `out/` 解析）；`core_pattern=core` 时 core 也落这里 |
| 前台 `exec` | — | `Ctrl+C` 直接送到程序；`kill -QUIT <pid>` 能命中 handler |

✅ 实测（2026-11-14）：`out` 版 4 路出帧、`ulimit -c=unlimited`、`[crash] 崩溃处理已安装 ... rlimit_core=enabled`，`timeout -s INT` 后 `RC=0`（优雅退出）。
⚠️ `build/` 是 11-12 的旧产物：能跑（实测 4 路），但**里面没有崩溃采集代码**（日志无 `[crash]` 行）。要抓现场请用 `out` 版。


### 2.6 ZLM（ZLMediaKit）日志：默认只留 error，怎么临时放开

```bash
make run-media                                  # 默认：只有 error（启动时还有 14 行 codec，见下方 ★）
EVS_ZLM_LOG_LEVEL=2 make run-media              # 临时回到 info（改前的行为），不用重编
EVS_ZLM_LOG_LEVEL=3 make run-media              # 只留 warn + error
EVS_ZLM_LOG_LEVEL=0 scripts/run/out/start.sh    # trace，最吵，只在线调试单路时用
```

| 值 | 级别 | 备注 |
| --- | --- | --- |
| 0 | trace | 最详细（单帧级），只在调试时开 |
| 1 | debug | |
| 2 | info | **改前的默认值**：建流 / 心跳这类「每路流都有」的日志 |
| 3 | warn | 端口占用、参数异常等 |
| 4 | error | **现在的默认值**：只留错误 |

**在哪改**：`src/platform/rtsp/zlm_push_server.cpp` 的 `kZlmLogLevelDefault`（默认 4）；真正生效点是首次起流时的 `mk_env_init2(4, ResolveZlmLogLevel(), LOG_CONSOLE, …)`。
**为什么只能写进初始化参数**：ZLM 的 C API **没有运行期改日志级别的接口**（`mk_set_log` 只管文件切片大小 / 个数，且我们没开文件日志），级别只在 `mk_env_init2` 里定 → 改 `EVS_ZLM_LOG_LEVEL` 后必须**重启进程**才生效。
**非法值**：不在 0~4 → 打一行 `[zlm] 忽略非法 EVS_ZLM_LOG_LEVEL="9"（应为 0~4），使用默认 4`，按默认走（不静默吞掉）。

✅ 实测（2026-11-15，本机 4 路，`timeout --preserve-status -s INT 15~20 ./bin/evs_media ../config/node.json`）：

| 场景 | ZLM `I` 行数 | 日志总行数 | 程序 rc | 出帧 / 收尾 |
| --- | --- | --- | --- | --- |
| 改前（硬编码 `2`） | 58 | 239 | 0 | `实测≈23.8fps` |
| 默认（`4`） | **14**（全是启动那 14 行 codec） | 178 | 0 | `实测=23.77fps`、`FreeMem: 释放 50 块` |
| `EVS_ZLM_LOG_LEVEL=2` | 58（与改前一致） | 210 | 0 | 正常退出 |
| `EVS_ZLM_LOG_LEVEL=9` | 14 | — | 0 | 先打非法值提示，按默认走 |

★ **压不掉的 14 行**：`… Factory.cpp:40 registerPlugin | Load codec: VP8 / VP9 / H264 / …` 是 `libmk_api.so` **静态初始化阶段**（`main` 之前）打的 info —— 那时 `mk_env_init2` 还没被调用、日志级别还没设过，所以**任何 `log_level` 都压不掉**（4 级实测仍在）。
- 它们走 **stdout**（实测 `2>/dev/null` 后 stderr 0 行、stdout 仍是全部），所以靠 `2>` 重定向无效；只想清掉这 14 行就在终端侧过滤：`make run-media 2>&1 | grep -v registerPlugin`。
- `mpp[N]: mpp_platform: client 12 driver is not ready!` 是 **MPP 驱动**打的，不归 ZLM 管。


### 2.7 设备侧 MQTT 服务端（broker）：起 / 停 / 验端口 / 收包自测

> 名词先说清：MQTT 的「服务端」就是 broker；`evs_comm` 是**客户端**（`config/comm.json` 里 `role: server`
> 只是业务角色 = 订阅 `evs/v1/#`）。broker = 仓库自带的 `install/<平台>/sbin/mosquitto`。

```bash
make run-broker                                  # ✅ 前台起（= install/rk3588/sbin/mosquitto -c config/mosquitto.conf）
make run-broker BROKER_CONF=/abs/other.conf      # 换配置
./install/rk3588/sbin/mosquitto -c config/mosquitto.conf -d   # 后台起（调试用，生产用 systemd）
pkill -x mosquitto                               # 停
ss -lntp | grep ':1883 '                         # ★ 必须是 0.0.0.0:1883；只有 127.0.0.1 = 外部连不上
make run-all                                     # broker + 三进程（broker 第一步；退出逆序，broker 最后停）
EVS_BROKER=0 make run-all                        # 用外部 broker 时跳过自带的
```

**作用 / 为什么**：
- 不带 `-c` 启动 mosquitto 2.x **只监听 127.0.0.1**，MQTTX 从另一台主机连必失败 —— 这就是 `config/mosquitto.conf` 存在的理由（`listener 1883 0.0.0.0`）。
- `make run-all` 会先起 broker 再 media/comm/upgrade，并**轮询 1883 可连**（≤5 s）；1883 已被占用则复用现有 broker（不接管、退出不停它）。
- 日志缓冲：mosquitto 的 stderr 在非终端上是全缓冲，`run-all.sh` 用 `stdbuf -oL -eL` 才能实时 `tail out/logs/broker.log`；自己手写重定向要加 stdbuf。

**收包自测**（不装 paho，纯 socket）：

```bash
python3 /tmp/mq_pub.py evs/v1/comm/hello "hello-from-board"   # 发一条（QoS0）
tail -f out/logs/comm.log                                     # 期望：收包 通道=cmd topic=evs/v1/comm/hello size=16 …
```

✅ 实测（2026-11-30）：`make run-broker` → `0.0.0.0:1883` 实听、`RC=0`；`make run-all` → `broker pid=… 端口=1883 已就绪` → `media` → `comm`（`状态 → running`）→ `upgrade`，SIGTERM 后逐个 `rc=0`、`1883 已释放`；broker 日志 `New client connected … evs-comm-<pid>-1`。

### 2.8 总线下发媒体控制命令（OSD / 变倍 / 录像开关）

> **完整清单不在这里**：13 条命令的逐条示例（topic / JSON 原文 / 回执 / 失败码）在
> [`src/comm/protocol/README.md`](../../src/comm/protocol/README.md) **§11**；本节只放最常用的三条，
> 用来确认"通道通不通"。

```bash
# 0) 前置：broker 与媒体进程都在跑
make run-broker &                 # 或用已有的 1883
make run-media                    # 另开一个终端；日志要出现「[media/comm] 命令通道已启动: 订阅 …」

PUB=./install/rk3588/bin/mosquitto_pub; SUB=$PUB
# 1) 订阅回执（另开一个终端，先订阅再发命令，否则 QoS1 也看不到）
$SUB -h 127.0.0.1 -t 'evs/v1/media/rpy' -q 1 -v
```

```bash
# 2) OSD 总开关（ch0）—— 回执 {"code":"ok","dirty":true}
$PUB -h 127.0.0.1 -t 'evs/v1/media/cmd' -q 1 -m \
'{"v":1,"component":"media","action":"osd.enable","seq":11,"msg":{"channel":0,"value":false}}'

# 3) 电子变倍（线上是百分比整数 100…700 = 1.00×…7.00×）—— dirty=false（不落盘）
$PUB -h 127.0.0.1 -t 'evs/v1/media/cmd' -q 1 -m \
'{"v":1,"component":"media","action":"zoom.ratio","seq":12,"msg":{"channel":0,"value":300}}'

# 4) 录像开关（运行期生效，不重启）
$PUB -h 127.0.0.1 -t 'evs/v1/media/cmd' -q 1 -m \
'{"v":1,"component":"media","action":"record.enable","seq":13,"msg":{"channel":0,"value":true}}'
```

**判读**：

- 命令**落没落地看节点日志**：`[osd0] 热更: …` / `[vpss0] 热更: zoom ratio=3 … 已生效（后端=rga）` /
  `[rec0] 热更: record.enable=true`；只有回执没有节点日志 = 命令被控制面拦下（回执里 `code` 是失败码）。
- **`dirty` 的含义**是"变了要不要落盘"：OSD 参数改了 → `true`（关机回写 `config/osd.json`）；
  `zoom.ratio` / `record.enable` **不落盘** → `false`，重启回到配置文件的值。
- 失败码 `bad_value` / `unknown_cmd` / `no_channel` / `rejected` 的判读表 → protocol README §11.14。
- 想用脚本批量发（含超时与回执关联）：protocol README §11.15 的 paho 小脚本。

---

## 3. 看内存（进程级 / 堆级 / 泄漏）

内存问题分三层看：**进程占多少** → **堆里是谁在占** → **有没有泄漏**。三层命令不通用，混用会得出错误结论。

### 3.1 进程级：`/proc/<pid>/status`（最准的单点快照）

```bash
PID=$(pgrep -n testnode) && grep -E 'VmPeak|VmSize|VmRSS|Threads' /proc/$PID/status
```

✅ 实测（`push.json` 单路跑 4 秒时）：

```text
VmPeak:	 1094768 kB      ← 历史峰值（含 MPP/ZLMediaKit 映射过的大虚拟区）
VmSize:	 1091728 kB      ← 当前虚拟地址空间
VmRSS:	  172708 kB      ← 实际驻留物理内存（判断"吃多少内存"看这个）
Threads:	11
```

**怎么读**：`VmRSS` 才是物理占用；`VmSize/VmPeak` 在多媒体程序里天然巨大（MPP 会 mmap 设备与 DMA 缓冲），**不能拿它判断泄漏**。

### 3.2 系统级：`free` / `top` / `ps`

```bash
free -m                                                 # 整机内存与 buff/cache
top -b -n1 | head -15                                   # 批处理取一屏
ps -o pid,rss,vsz,pcpu,comm -p "$(pgrep -n testnode)"   # 单进程 RSS(kB)/VSZ/CPU
```

**为什么必须 `-b -n1`**：`top` 默认全屏交互，脚本里不加参数会卡住。

### 3.3 堆级：`mallinfo2()` —— 区分 mmap 与主堆（池泄漏靠这个定位）

```cpp
struct mallinfo2 mi = mallinfo2();
// 在用总量 = hblkhd（仍在用的 mmap 块） + uordblks（主堆在用）
```

✅ 实测（`MemInit(2)` + `FreeMem()` 循环）：

```text
baseline             in_use=   73600 B (mmap=0        + heap=73600)
cycle 0 after init   in_use=12525728 B (mmap=12443648 + heap=82080)
[MemManager] FreeMem: 释放 2 块 / 4 个槽位
cycle 0 after free   in_use=   82080 B (mmap=0        + heap=82080)   ← 完全回落 = 无泄漏
```

**为什么不能只看 `hblkhd`**：glibc 对 ≥128 KB 的分配走 mmap，`free` 后同尺寸再分配可能改走 brk 主堆 ——「mmap 归零但主堆涨了」，只看一项会误判；必须看 `hblkhd + uordblks` 之和。
**为什么不用 RSS 判断堆**：没被写过的页不进 RSS，`new[]` 后不 memset 时 RSS 几乎不涨。

### 3.4 泄漏检测：ASAN 优先，valgrind 兜底

```bash
# ASAN：编进探针（或整个工程）
g++ -std=c++14 -g -fsanitize=address -I src/common /tmp/fb_real_probe.cpp -o /tmp/probe_fb
/tmp/probe_fb; echo "RC=$?"        # RC=0 且无 AddressSanitizer 输出 = 干净

# valgrind（本机未安装：需要时先 sudo apt install valgrind；被调程序要带 -g 编）
valgrind --leak-check=full --error-exitcode=1 ./out/bin/testnode "$PWD/config/push.json"
```

**为什么 ASAN 优先**：零配置，直接给「double-free / use-after-free / leak」的调用栈；板端也**不需要额外安装**（g++ 自带）。
⚠️ 本机实测 `command -v valgrind` → 未安装，走这条前先装。
⚠️ ASAN 下 `mallinfo2` 偏大（redzone + 隔离区）—— **ASAN 判「有没有错」，非 ASAN 版判「占多少内存」**，别混用。

### 3.5 池内视角：程序自己打的账

```text
[MemManager] FreeMem: 释放 50 块 / 100 个槽位
```

**作用**：`FreeMem()` 报「释放多少块 / 多少槽位」。数字与 `MemInit()` 建的数量不符 = 有块或槽位丢在别处（P0-9 / P0-11 就是靠这行 + `mallinfo2` 双向确认的）。

### 3.6 查某个地址是谁映射的

```bash
cat /proc/$PID/maps | grep -E 'mpp|dma|heap' | head
grep -A6 -E 'mpp|heap' /proc/$PID/smaps | head -40      # 带 Rss/Pss 的明细
```

## 4. 临时探针：写文件、编译、运行（不污染仓库）

**原则**：一次性验证代码放在 `/tmp`，**不进 `src/`、不进 `out/`、不进 git**。文件名要说明它证明什么，验证完把结论写进 `docs/history/TESTLOG.md` 并附探针路径。

### 4.1 写一个临时源文件（heredoc，防变量展开）

```bash
cat > /tmp/fb_real_probe.cpp <<'EOF'
#include "frame_buffer.h"
#include <cstdio>
int main() {
  FrameBuffer *f = new FrameBuffer;
  if (!f->Allocate(1920, 1080, PixelFormat::FMT_NV12, 16)) return 1;
  printf("owned_mem=%p\n", (void *)f->owned_mem);
  delete f;                       // ~FrameBuffer → Release() → delete[]
  return 0;
}
EOF
```

**为什么用 `<<'EOF'`（带引号）**：带引号才**不做** `$VAR` / 反引号展开，C++ 里的 `$` 和反引号不会被 shell 吃掉；不加引号是新手最常见的「明明复制对了却编不过」。
**其它写文件姿势**：

```bash
printf '%s\n' 'line1' 'line2' > /tmp/x.txt      # 少量行，不用 heredoc
echo something >> /tmp/x.txt                    # 追加
cat > /tmp/run_probe.sh <<'EOF'                 # 临时脚本
#!/bin/bash
set -e
EOF
bash /tmp/run_probe.sh                          # 用 bash 显式跑，别忘 chmod +x
```

### 4.2 纯头文件探针：`-I src/common` 就够，无需链接

```bash
g++ -std=c++14 -g -fsanitize=address -I src/common /tmp/fb_real_probe.cpp -o /tmp/probe_fb
echo "CC_RC=$?" ; /tmp/probe_fb; echo "RUN_RC=$?"
```

✅ 实测输出：

```text
CC_RC=0
heap: owned_mem=0x7fb1a10800 data1=0x7fb1c0ac00
heap: delete 完成（未显式 Release）
view: owned_mem=(nil) data0=0x7fb2107800     ← 栈视图 owned_mem 为空 → 析构 no-op
view 出作用域后外部缓冲仍可写: 0x5A
RUN_RC=0
```

**为什么这样能编**：`frame_buffer.h` 是纯头文件（只依赖 `<cstdint>/<iostream>/<cstddef>`）；`MemMeta.h` 也是纯头（额外 `-I src/common/MemManager`）。

### 4.3 需要实现文件的探针：`-L out/lib -l<库>`

```bash
# 内存池已拆到 frame_pool_api（2026-11-30）：探针只链它（MPP 由它 PRIVATE 带进来）
g++ -std=c++14 -g -I src/common -I src/common/MemManager \
    /tmp/mem_probe.cpp -o /tmp/probe_mem -L out/lib -lframe_pool_api
echo "CC_RC=$?"
LD_LIBRARY_PATH="$PWD/out/lib:$PWD/install/rk3588/lib" /tmp/probe_mem 2 3; echo "RUN_RC=$?"
```

✅ 实测输出（节选，证明 `MemInit/FreeMem` 无泄漏）：

```text
[MemManager] FreeMem: 释放 2 块 / 4 个槽位
cycle 2 after free       in_use=   82080 B (mmap=0 + heap=82080)  rss=3888 kB
RUN_RC=0
```

**三条要点**：
1. `-L out/lib -lframe_pool_api` 是**编译期**找库；`LD_LIBRARY_PATH` 是**运行期**找 `.so` —— 只做前者会 `error while loading shared libraries: libframe_pool_api.so`（`MemManager` 已不在 `libcommon_api.so` 里）。
2. 链接顺序：源文件在前、`-l` 在后（`--as-needed` 下反了会 `undefined reference`）。
3. 用 `$PWD` 拼绝对路径，避免 `LD_LIBRARY_PATH` 里的相对路径被解释成相对 `out/`。

### 4.4 反例探针（证明「不加某约束就会崩」）

```bash
g++ -std=c++14 -g -fsanitize=address -I /tmp /tmp/fb_raii_copy_probe.cpp -o /tmp/probe_bad
/tmp/probe_bad; echo "RC=$?"      # 期望 RC=1（ASAN 主动 abort），不是 0
```

✅ 实测输出（节选）：

```text
CC_RC=0
RUN_RC=1
==26317==ERROR: AddressSanitizer: attempting double-free on 0x007fa5800100 in thread T0:
    #1 ... in FrameBuffer::Release() /tmp/frame_buffer_raii.h:61
```

**作用**：P0-10 就是靠「只加析构、不禁拷贝」的反例探针，证明「加析构必须连拷贝一起禁」，否则泄漏升级成必崩（TESTLOG §5.15）。
**怎么判读**：这类探针**期望非 0 退出码**——`RC=1` + `double-free` 才是验证成功，`RC=0` 反而说明反例没生效。

### 4.5 收尾

```bash
ls -la /tmp/*probe*            # 看今晚留下了什么
rm -f /tmp/probe_* /tmp/doc_probe_*   # 删二进制，保留 .cpp 便于复现（.cpp 也可删）
```

### 4.6 RGA 探针（验证 DMA 缓冲直传硬件加速器）

```bash
g++ -std=c++14 -O2 -I/usr/local/include \
    -I/mnt/nvme/workspace/EdgeVisionService/3rdparty/rk3588/librga-1.9.1/include \
    /tmp/rga_probe.cpp -o /tmp/rga_probe \
    -L/usr/local/lib -lrockchip_mpp -lrga -lpthread
LD_LIBRARY_PATH=/usr/local/lib:/usr/lib timeout 30 /tmp/rga_probe; echo "EXIT=$?"
```

**作用**：验证 `mpp_buffer_get` 拿到的 DRM 缓冲能否**不经 CPU 拷贝**直接交给 RGA —— `mpp_buffer_get_fd(native)` → `importbuffer_fd()` → `wrapbuffer_handle()`，之后就能 `imcopy` / `imresize` / `imcvtcolor` / `imcrop` / `improcess`。
**为什么这么写**：

- **RGA 头必须显式用 `3rdparty/rk3588/librga-1.9.1/include`**：`/usr/local/include/rockchip/` 下 17 个 RGA 头全是 **0 字节空壳**（`rga.h` / `im2d*.h` / `Rga*.h`），只有 MPP 头正常。写 `#include "im2d.h"` 时命中的是 3rdparty 那份（空壳在 `rockchip/` 子目录里，不会被顶层 `im2d.h` 查找命中），但一旦写成 `#include "rockchip/im2d.h"` 就会命中空壳，报一堆看不到的符号。
- `-lrockchip_mpp -lrga` 放源文件之后（`--as-needed`）。
- 运行期要 `LD_LIBRARY_PATH=/usr/local/lib`，否则 `error while loading shared libraries: librga.so`。
**判读**：`imStrError()` 打印 `Run successfully` / `No errors during operation` 即成功。失败时先看 `rect[x,y,w,h]` 与格式，三种高频原因（都已实测）：
1. `RGA_BLIT fail: Invalid argument` + 矩形宽 < 68 → **RGA3 的宽度下限**，不是内存/cache 问题（宽 64、66 失败，68 起成功；高度无此下限）
2. `Unsupported to scaling more than 1/16 ~ 16 times` → 用了无 rect 参数的 `imblend`，它按**整块 dst** 算缩放比（64×32 → 1280×720 = 20 倍）；改用 `improcess(..., src_rect, dst_rect, ...)`
3. `src, Error yuv not aligned` → 矩形宽为奇数（NV12 要求偶数宽）

**注意**：`mpp_buffer_get_fd` 的 fd **不要 `close()`**（归 MPP 管），但 RGA 侧的 `releasebuffer_handle()` 必须调；`mpp_buffer_put` / `FrameMemDeinit()` 之前所有 RGA job 必须已完成（**`sync=1`，即 `IM_SYNC` 或不显式 `imasync`**），否则驱动的 job 会握着已 `munmap` 的缓冲。

---

## 5. 进程 / 端口 / 线程 / 设备

本机工具在位情况（✅ 实测 2026-11-10）：`ss` / `pgrep` / `v4l2-ctl` / `lsof` / `top` / `free` 都在 PATH；`ffmpeg`、`ffprobe` 只在 `3rdparty/rk3588/ffmpeg/bin/`；**`ffplay` 与 `valgrind` 未安装**（下文相应条目已注明替代方案）。

### 5.1 找进程、看有几个

```bash
pgrep -a testnode          # 列出 pid + 完整命令行（-a 必加，否则只有数字）
pgrep -n testnode          # 只取最新的一个（脚本里取 PID 最方便）
pgrep -c testnode          # 数个数：跑 4 路流水线时确认只有一个进程
```

✅ 实测：`PID=$(pgrep -n testnode)` → `25130`。

### 5.2 用信号退出（模拟 Ctrl+C，走优雅释放）

```bash
kill -INT "$PID"           # 等价 Ctrl+C → 触发 SIGINT 处理 → Pipeline 停 → MemManager::FreeMem
pkill -INT testnode        # 按名字发（有多个 testnode 时慎用）
```

⛔ **绝不 `kill -9`**：跳过 SIGINT 处理，`FreeMem()` 不执行，池块与其槽位全部留在操作系统里 —— 这时候再去「查泄漏」得到的是假象。
✅ 实测：`kill -INT` 后日志出现 `[main] FreeMem 完成，进程正常退出`，退出码 0。

### 5.3 端口：RTSP 是否真的起来了

```bash
ss -ltnp | grep 8550
```

✅ 实测：

```text
LISTEN 0  0  *:8550  *:*  users:(("testnode",pid=25130,fd=20))
```

**作用**：一眼看出「谁在监听、pid 多少、fd 多少」；端口没起来先查配置里的 `rtsp.port`，别急着怀疑 MPP。
`lsof -i :8550` 是等价手段（板端不一定装了 lsof，`ss` 一定在）。

### 5.4 线程数（判断线程泄漏 / 起没起工作线程）

```bash
ls /proc/$PID/task | wc -l          # 实测 11（与 status 里的 Threads 一致）
ls -l /proc/$PID/task | awk '{print $9}' | sort | head   # 线程 TID 列表
```

**用法**：跑一段时间后再数一次，线程数持续上涨 = 有线程没回收。

### 5.5 摄像头设备

```bash
ls -l /dev/video*                       # 有没有设备节点
v4l2-ctl --list-devices                 # 设备名与对应的 /dev/videoN
v4l2-ctl -d /dev/video0 --list-formats-ext   # 支持的分辨率/像素格式（NV12 是否可用）
```

**为什么先查这个**：无 `/dev/video0` 时按 P0-2 会直接失败，属已知，不要误判成新 bug。

### 5.6 拉流验证（端到端最后一环）

本机 ffmpeg 工具在 `3rdparty/rk3588/ffmpeg/bin/`（✅ 实测：只有 `ffmpeg` 与 `ffprobe`，**没有 `ffplay`**，且不在 PATH 上）：

```bash
FF=3rdparty/rk3588/ffmpeg/bin
"$FF/ffprobe" -version | head -1        # ✅ 实测：ffprobe version 5.0.3
"$FF/ffprobe" -v error -rtsp_transport tcp \
    -show_entries stream=codec_name,width,height,avg_frame_rate \
    rtsp://127.0.0.1:8550/live/ch0
"$FF/ffmpeg" -rtsp_transport tcp -i rtsp://127.0.0.1:8550/live/ch0 -t 5 -f null - 2>&1 | tail -5
```

**作用**：不看日志，直接确认「流能不能解出来、分辨率/帧率对不对」。
**为什么用 `-f null -`**：本机无 `ffplay`，`ffmpeg -f null` 只解码不显示，尾部会打印 `frame= N fps= ...`；有没有绿斑/花屏则拉到 PC 上用 VLC / `ffplay` 看（P0-13 就是这样肉眼确认的）。
**为什么加 `-rtsp_transport tcp`**：UDP 在板端本机回环上偶发丢包，会让「花屏」结论失真。

---

## 6. 自检脚本（无硬件依赖）

```bash
bash scripts/tests/run_t5_builder.sh     | tail -3   # 拓扑/装配校验，期望 passes=64 fails=0 skips=2
bash scripts/tests/run_t3_node_json.sh   | tail -3   # config/node.json 结构，期望 passes=118 fails=0 skips=0
bash scripts/tests/run_t2_node_config.sh | tail -3   # v1 解析 / v0 适配，期望 ALL PASS (fails=0)
bash scripts/tests/run_t6_comm.sh        | tail -3   # 通信层：CommManager / UDP 回环 / MQTT 回环，期望「全部通过（fail=0）」
bash scripts/tests/run_t7_upgrade.sh     | tail -3   # 升级库 + CLI 共 264 项，期望 ALL PASS
bash scripts/tests/run_t8_deps.sh        | tail -3   # 依赖守卫（库边界）：期望 PASS=17 FAIL=0、末行 T8 DEPS: ALL PASS
bash scripts/tests/run_t9_osd.sh         | tail -3   # 叠加节点 OSD：期望 256 项 PASS / 0 FAIL、末行 T9 OSD: ALL PASS
bash scripts/tests/run_t1_zlm_rtsp_key.sh | tail -3  # ZLM RTSP key 校验（涉及外部服务，按需跑）
```

**目录里实际有八套：t1 / t2 / t3 / t5 / t6 / t7 / t8 / t9**（`ls scripts/tests/`，无 `t4`，编号是历史跳号）。
**作用**：改完配置/构建器/通信层后**先跑这几套**——纯 CPU、不需要摄像头与 NPU，1 秒出结果，能在跑真链路前挡掉大部分回归。
**为什么看 `tail -3`**：脚本结尾固定打印 `passes=N fails=N skips=N`（T6 打印 `结果: 全部通过（fail=0）`，T8 打印 `PASS=N FAIL=N SKIP=N`），刷屏的中间行没有价值。
★ **T8 是「库边界」的执行器**：它断言 `libcommon_api.so` 不带 MPP、`libframe_pool_api.so` 才是唯一带 MPP 的公共库、
`evs_comm`/`evs_upgrade` 的 `ldd` 递归不含 MPP/FFmpeg/ZLM/frame_pool、`evs_media` 必须含 frame_pool + mpp。
改 CMake 的 `target_link_libraries` / 挪源文件之后**必须跑它**（原理见 BUG_CASES §2.20）。失败时先看第一个 `[FAIL]` 行里的库名。
⚠️ `run_t6_comm.sh` / `run_t7_upgrade.sh` / `run_t8_deps.sh` 用默认构建目录 `out/`；`run_t1/t2/t3/t5` 仍写死 `build/`（历史遗留，见 TESTLOG §5.18「未做/受限」）。

---

## 7. Git（提交 / 校验 / 推送）

今晚整套走下来就这几条，按顺序用：

### 7.1 看待办与分支同步状态

```bash
git status -sb                 # 第一行 ## rk3588...origin/rk3588（不带 [ahead/behind] 才算同步）
git --no-pager log --oneline -5
git --no-pager diff --stat     # 改了哪些文件、各几行
git --no-pager diff --cached --name-only   # 暂存区里到底有什么
```

**为什么 `--no-pager`**：默认会调 `less` 进交互分页，非交互环境里直接卡死。

### 7.2 暂存 + 提交（多行中文消息用文件）

```bash
git add README.md docs/ops/COMMANDS.md docs/HANDOFF.md
git commit -F /tmp/commit_msg.txt
```

**为什么 `-F <file>`**：多行中文消息 + 反引号/引号很多，写在文件里可逐条核对，避免 shell 转义破坏格式。
**踩过的坑**：文件已被 `git rm` 或本来就不存在时 `git add <path>` 会 `fatal: pathspec ... did not match any files` —— 只 add 真实存在的路径，删除另用 `git rm`。

提交消息文件长这样（本仓库约定：`type: 一句话` + 正文写「改了什么/为什么/验证」）：

```text
docs: 新增 docs/ops/COMMANDS.md 常用命令手册

- 归档今晚实测通过的命令：构建 / 运行 / 看内存 / 临时探针 / 进程端口 / git
- 每条给「作用 + 为什么这么写 + 实测输出」，标注 ✅ 实测项
- HANDOFF §0.1 跳读表、§1.4 文档清单、README 文档索引增加入口
```

### 7.3 推送 + 校验（远端到底有没有这笔）

> 📌 **用户说"推送"就是授权**（`docs/HANDOFF.md` §2.6 第 9 条 / §2.1 第 11 条 + `.clinerules/02-intent.md`；
> 2026-12-09 收紧）：说了就直接 `add` → `commit` → `push`，**不许先问、不许先补文档、不许先跑全量**；
> 没说就不要推。推完只报四件事（下面 §7.4 的校验命令用来出这四件事，不是征询意见）。
>
> ```bash
> git --no-pager log --oneline origin/rk3588..HEAD     # 要推哪几笔
> git --no-pager show --stat --oneline HEAD            # 最后一笔动了哪些文件
> ```

```bash
git push origin rk3588
git rev-list --left-right --count HEAD...origin/rk3588   # 期望输出 "0	0"
git --no-pager show --stat --oneline HEAD
git ls-remote --heads origin rk3588                      # 绕过本地缓存，看远端真实指针
git rev-parse --short HEAD
```

**为什么还要 `ls-remote`**：`origin/rk3588` 是本地缓存的远端引用，`git fetch` 不及时会给你过时结论；`ls-remote` 直接问服务器。
**踩过的坑**：`git rev-parse --short origin/rk3588` 偶尔报 `Needed a single revision` —— 用全名 `refs/remotes/origin/rk3588` 即可。

### 7.4 确认一笔提交「有没有动代码」

```bash
git --no-pager show --name-only --format='' HEAD | grep -E '^(src|cmake|config|scripts)/' || echo '纯文档提交'
```

**作用**：决定「要不要重新编译 / 要不要补 TESTLOG」。
**为什么重要**：纯 `docs:` 提交不需要重编，但**必须**在回复里说清「最后一次构建仍对应哪个代码提交」，否则「已通过」失去意义（HANDOFF 硬约束 6 / 8）。

### 7.5 红线（来自 HANDOFF §2.1，命令层面）

```bash
# ✗ git push --force   ✗ git reset --hard   ✗ 提交 out/ build/ install/ 3rdparty/ .vscode/
# ✗ 用户没说“推送”就 git push（说了就直接推，不许再问，HANDOFF §2.6 第 9 条）
git check-ignore -v out/bin/testnode     # 确认忽略规则生效
```

---

## 8. 文档一致性体检

改完文档/代码后，确认「全仓还有没有旧说法」：

```bash
# 1) 某条结论在哪些文件出现（限宽防刷屏）
grep -rn 'P0-5' README.md docs/*.md .clinerules/*.md AGENTS.md | cut -c1-165

# 2) 只数次数（0 = 已经清干净）
grep -rc '14 项' README.md docs/*.md | grep -v ':0'

# 3) 抓某一小节全文
awk '/^### 4\.1/,/^### 4\.2/' docs/STATUS.md

# 4) 找「旧校准点」残留（换基线后必查）
grep -rn '114c94d' README.md docs/*.md .clinerules/*.md AGENTS.md | cut -c1-165
```

**结论优先级（冲突时以左为真）**：代码 > `docs/STATUS.md` > `docs/ARCHITECTURE.md` > `docs/HANDOFF.md` > `README.md`。
**为什么重要**：今晚 P0-5 就是典型 —— 代码里引用计数链完整（`acquire→addUser` / `release→subUser`），README 却写着「未实现」，属于「文档落后于代码」，不改会让下一个人白干一天。

---

## 9. 踩过的坑速查表

| 现象 | 真正原因 | 正确做法 |
| --- | --- | --- |
| `cat: /tmp/x.txt: input file is output file` | 同一个文件既当 `>` 重定向目标又当 `cat` 参数 | 先 `{ ... } > /tmp/x.txt` 落盘，**另一条命令**再 `cat` |
| 命令退出码 1，但明明成功了 | 管道最后一环（`grep`/`tail`）的退出码 | 看 `${PIPESTATUS[0]}`，或先落盘再判 RC |
| `timeout` 返回 124 | 没加 `--preserve-status`，`timeout` 自己超时退出 | `timeout --preserve-status -s INT 10 ...`，看程序自身 RC |
| 配置文件读不到 | 构建目录被设为 cwd（`make run*` 与 `run.sh` 都是 `cd out/`） | 传**绝对路径**：`make run-media CFG="$PWD/config/node.json"` |
| `error while loading shared libraries` | 只有 `-L`（编译期），没设运行期搜索路径 | `LD_LIBRARY_PATH="$PWD/out/lib:$PWD/install/rk3588/lib"` |
| `undefined reference to ...` | `-l` 写在源文件前面（`--as-needed`） | 源文件在前、`-lcommon_api` 在后 |
| heredoc 里的 `$` 被吃掉 | `<<EOF` 没加引号 | 用 `<<'EOF'` |
| `git add` 报 `pathspec ... did not match` | 路径不存在 / 已删除 | 只 add 存在的路径；删除用 `git rm` |
| `git rev-parse origin/rk3588` 报 `Needed a single revision` | 短名歧义 | 用全名 `refs/remotes/origin/rk3588` |
| `top` 卡住不动 | 默认交互界面 | `top -b -n1` |
| ASAN 版内存数字比正常版大 | redzone / 隔离区开销 | ASAN 判错误，非 ASAN 判占用 |
| `use of deleted function` 编译失败 | 这是**预期**（P0-10 禁拷贝） | 反证成功，不是环境坏了 |
| 反例探针退出码 1 | ASAN 检测到 double-free 后主动 abort | 反例探针**就要**非 0；`RC=0` 说明反例没生效 |
| 查「泄漏」查到假象 | 之前用过 `kill -9`，`FreeMem()` 没跑 | 只用 `kill -INT` / `Ctrl+C` |
| 找不到 `t4` 测试 | 编号历史跳号，本就没有 | 实际四套：t1 / t2 / t3 / t5 |
| `/usr/local/include/rockchip/im2d.h` 存在，但 `cat` 出来是空的 | 该目录下 **17 个 RGA 头全是 0 字节空壳**（`rga.h` / `im2d*.h` / `Rga*.h`），只有 MPP 头正常；`find_path` 只要文件存在就成功，于是 `FindRGA.cmake` 误判 `RGA_FOUND` | 显式用 `-I 3rdparty/rk3588/librga-1.9.1/include`；CMake 里补内容校验（`file(SIZE)` > 0 或试编一个 `#include "im2d.h"`） |
| RGA 报 `Unsupported to scaling more than 1/16 ~ 16 times, src[w,h]=[64,32], dst[w,h]=[1280,720]` | `imblend()` **没有 rect 参数**，按整块 dst 算缩放比（64×32 → 1280×720 = 20 倍） | 改用 `improcess(src, dst, pat, srect, drect, prect, -1, nullptr, nullptr, IM_SYNC\|IM_ALPHA_BLEND_SRC_OVER)` 显式指定区域 |
| RGA 只回 `RGA_BLIT fail: Invalid argument`，dump 里参数看着都对 | RGA3 不接受**矩形宽 < 68**（实测宽 64 / 66 失败、68 成功；高度无此下限，16 高可过；面积无关） | 窄条 / 小图标走 CPU 实现；别去查 cache / 物理地址 / 格式，方向错了 |
| RGA 报 `src, Error yuv not aligned` | 矩形宽为奇数（实测 127×64），NV12 要求偶数宽 | 宽高取偶数（4 对齐更稳） |
| `imblend` / `improcess` 返回 success，但画面颜色明显不对 | 混合的通道顺序 / alpha 语义与"ARGB8888 = A<<24\|R<<16"的假设不一致（实测 `Y(0,0)=205` 期望 ~70、`UV=(110,25)` 期望 ~(109,184)） | 先用单通道纯色逐通道标定再上 blend；未标定就不要用，叠字走 CPU |
| Ctrl+C 后多出 `make: *** [Makefile:NNN: run-media] Interrupt` | 配方是 `cd out && …`，Ctrl+C 时**外层 shell** 被 SIGINT 打死，make 认为「这条命令被中断了」；程序其实已经打印过「进程正常退出」 | 2026-11-14 起配方末尾加 `exec`（shell 被程序替换）→ 该行消失；`make` 自身退出码仍是 130 |
| `timeout --preserve-status -s INT … make run-media` 得到 130 | SIGINT 打到了 **make**，不是程序（程序 rc=0，尾部有「进程正常退出」） | 判程序 rc：`scripts/run/out/start.sh`（末尾 `exec`）或直跑 `out/bin/evs_media`，都是 0 |
| `make run` 与 `make run-media` 输出一模一样 | 同一个 `evs::media::Run()`：兼容壳 `EdgeVisionService` 只是旧可执行名，只差崩溃报告里的 `app_name` 与 ZLM 日志前缀 | 想看通信进程用 `make run-comm`（`[comm]` 前缀）；两者的分工见 HANDOFF §1.4 |
| 设了 `log_level=4` 还是有 `I` 级日志 | `Load codec: …` 那 14 行是 `libmk_api.so` **静态初始化**（`main` 之前）打的，级别那时还没设 | 忽略这 14 行；真要清掉用终端侧 `grep -v registerPlugin`（见 §2.6） |
| `2>/dev/null` 没压掉 ZLM 日志 | ZLM `ConsoleChannel` 写 **stdout**，不是 stderr | 已默认只留 error（§2.6）；过滤用 `grep -v`，别用 `2>` |
| ZLM 日志还是很多 | 级别由 `mk_env_init2` 第 2 个参数决定，改环境变量后没重启进程 | `EVS_ZLM_LOG_LEVEL=4` 或去掉该变量后**重启**；级别值 0~4 = trace/debug/info/warn/error |

---

## 10. 一屏自检（复制粘贴）

```bash
cd /mnt/nvme/workspace/EdgeVisionService && \
  git status -sb && \
  make -j"$(nproc)" 2>&1 | tail -2 && \
  make run && \
  bash scripts/tests/run_t5_builder.sh | tail -1 && \
  echo "=== 全部自检结束 ==="
```

期望：分支行无 `[ahead/behind]`、`[100%] Built target ...`、`EdgeVisionService start`、`passes=64 fails=0`。

带硬件的主链路（有 `/dev/video0` 时；通信进程用 `make run-comm`；`testnode` 需先取消 `src/main/CMakeLists.txt` 的 `# add_subdirectory(test)`）：

```bash
timeout --preserve-status -s INT 20 make run-media CFG="$PWD/config/node.json"; echo "EXIT=$?"   # EXIT=130 = make 被打断（见 2.3）
timeout --preserve-status -s INT 20 scripts/run/out/start.sh;                    echo "EXIT=$?"   # EXIT=0 = 程序自身正常退出
pgrep evs_media || echo '无残留'
```


---

## 11. 崩溃现场：报告 / core / 符号化

> 代码：`src/common/crash/crash_handler.{h,cpp}`（信号 handler + `std::terminate` handler）
> 脚本：`scripts/coredump/`（体检 / 开 core / 符号化 / 解析 core / 归档改名 / 抓活进程 / systemd 单元）
> **完整流程、core 命名机制、抓不到的原因（按链路 7 段 27 条）见 [CRASH_DUMP.md](CRASH_DUMP.md)**；踩过的坑见 [BUG_CASES.md](../history/BUG_CASES.md) §2.12

### 11.1 一次性打开系统侧 core（root，两台机器都要做）

```bash
sudo scripts/coredump/enable_coredump.sh
cat /proc/sys/kernel/core_pattern      # 期望 /var/lib/evs/coredump/core.%e.%p.%t.sig%s
ulimit -c                              # 期望 unlimited
scripts/coredump/check_coredump_env.sh     # 逐项 PASS/WARN/FAIL 体检（只读，不需要 root）
```
- `core_pattern` 必须是**绝对路径**（或以 `|` 开头的管道），相对路径会落到进程 cwd —— 服务化后 cwd 常是 `/`，写不进去就等于没抓。
- **systemd 服务不读 `/etc/security/limits.d`**，必须 `LimitCORE=infinity`（见 `scripts/deploy/evs-edgevision.service`），否则 `RLIMIT_CORE=0`，`core_pattern` 设了也不落盘。
- 容器里改 `core_pattern` 无效：它是 host 级参数。

### 11.2 崩了先看什么

```bash
ls -lt out/crash | head                # 报告：crash_<app>_<pid>_<epoch>_sig<N>.log
ls -lt /var/lib/evs/coredump | head    # core：core.<app>.<pid>.<epoch>（本机未装该脚本时是 ./core.<pid>）
```
报告已经给的：程序 / exe / pid / tid / UTC 时间 / 信号+描述 / `si_code`+故障地址 / `pc sp lr fp` / 业务 tag / 调用栈。**先看 tag**（例如 `config=../config/node.json`）确认是哪份配置的现场。

### 11.3 报告地址 → 函数 + 文件:行号

```bash
scripts/coredump/symbolize_report.sh out/crash/crash_EdgeVisionService_75879_1794659287_sig3.log
# 报告里是运行时相对路径（./bin/xxx、./lib/xxx.so），不在同一 cwd 时给部署根：
EVS_MODROOT=/opt/EdgeVisionService scripts/coredump/symbolize_report.sh <报告>
```
输出形如：

```
./bin/EdgeVisionService(main+0x574)[0x558f2c2574]
    -> main /mnt/.../src/main/main.cpp:129
```
**语义要点**：`backtrace_symbols` 的「模块(符号+0x偏移)」里偏移是**符号内偏移**，脚本先用 `nm` 查符号 vaddr 再加；「模块(+0x偏移)」才是模块内偏移（PIE 下等于文件 vaddr）。搞错这两种会得到 `?? ??:0`。

### 11.4 上 core 看变量（**只有 `-g` 编译才有**）

```bash
scripts/coredump/analyze_core.sh out/core.75879 out/bin/EdgeVisionService
# → out/core.75879.gdb.txt：info threads + thread apply all bt full + 寄存器 + 已加载 .so
```
交互式：

```bash
gdb -q out/bin/EdgeVisionService out/core.75879
(gdb) info threads                 # 哪个线程崩的
(gdb) thread apply all bt          # 全线程栈（卡死类问题靠这个）
(gdb) frame 3                      # 切到崩溃帧（前 2 帧是 handler 与 sigreturn）
(gdb) info args                    # 函数入参
(gdb) info locals                  # 局部变量
(gdb) p *this                      # 对象成员
(gdb) p frame->width               # 具体字段
```
- `bt full` 能打印变量，靠的是 DWARF（`-g`），所以**没 `-g` 就只有 `??`**；本项目默认 `RelWithDebInfo` 已带 `-g`。
- 变量显示 `<optimized out>` = 被 `-O2` 优化掉：`make BUILD=out-dbg CMAKE_FLAGS="-DCMAKE_BUILD_TYPE=Debug"` 重编复现。
- core 必须配**当时那份二进制与 `.so`**；重编后地址错位，用 `readelf -n` 记 build-id 归档。

### 11.5 进程没崩但卡住 / 无输出 / CPU 100%

```bash
scripts/coredump/gcore_now.sh EdgeVisionService     # 按名字找 pid → /proc 快照 + gcore + 解析
scripts/coredump/gcore_now.sh 12345 crash           # 按 pid，输出到 crash/
kill -QUIT <pid>                                # 也走同一 handler（装了 SIGQUIT）
```
- `wchan` 判据：`futex` / `do_wait` = 卡锁；`poll` / `epoll` = 等 IO；`nanosleep` = 在自己的循环里。
- `gcore` 用 `ptrace` attach，**不杀进程**，但 attach 期间目标进程短暂暂停。

### 11.6 主动触发一次（自动化验证用）

```bash
cd out && LD_LIBRARY_PATH="lib:../install/rk3588/lib" \
  timeout --preserve-status -s QUIT 6 ./bin/EdgeVisionService ../config/node.json
echo "RC=$?"    # 131 = 128+3(SIGQUIT)：handler 生效 + core 落盘
```

### 11.7 先体检「这台机器现在能不能抓到 core」（只读，不需要 root）

```bash
scripts/coredump/check_coredump_env.sh
echo "RC=$?"      # 0 = 没有 FAIL；1 = 有 FAIL（当前一定抓不到）
```

覆盖 13 项：`core_pattern`（绝对/相对/管道、`%p`/`%t`/`%e`）、目录存在与可写、盘类型（tmpfs 会吃内存）、
`ulimit -c` 软/硬、`ulimit -f`、`suid_dumpable`、AppArmor/SELinux、`coredump_filter`、`coredumpctl` 接管、
容器、`sysctl.d`/`limits.d` 持久化、已装 unit 的 `LimitCORE`。每项都带「怎么修」。

✅ 实测（2026-11-14 本机）：`PASS=5 WARN=9 FAIL=0`，结论是"现在能抓，但 systemd 上线前要跑 `enable_coredump.sh`"。

### 11.8 把 core 归档成「名字里带函数名 / 文件 / 行号」的目录

内核只能给 core 起 `core.<app>.<pid>.<epoch>.sig<N>` 这类名字（它不认识用户态符号，
详见 [CRASH_DUMP.md §2](CRASH_DUMP.md)）。要看得到函数名的归档，用这条：

```bash
scripts/coredump/collect_core.sh out/core.75879 out/bin/EdgeVisionService
# 不给 exe 也行：脚本会按 core 名里的程序段（%e，≤16 字节）去 out/bin、build/bin 里找

scripts/coredump/collect_core.sh /var/lib/evs/coredump/core.* out/bin/EdgeVisionService -o /data/archive
```

产物（✅ 实测 2026-11-14）：

```
out/archive/core.EdgeVisionService.75879.1794659287.sig3.std::this_thread::sleep_for_...@this_thread_sleep.h:82/
    core                       硬链接（同 inode，不占双倍空间；Link count=2）
    meta.txt                   exe + build-id + pid/epoch/信号 + core_pattern + 内核 + ulimit
    crash_thread_bt.txt        崩溃线程栈（tgkill 保证是崩溃现场）
    backtrace_all_threads.txt  24 线程全栈（20 KB）
    sharedlibs.txt             .so 加载情况（排查 ?? 帧）
    report.log                 同 pid 的 crash_*.log（自动配对）
```

- 报告配对规则：按 `crash_*_<pid>_*_sig*.log` 找最新一份（pid 相同即同一次崩溃）。
- 信号号缺失时（`core_pattern=core` 的 `core.75255` 没 `sig` 段）从报告名 `_sigN.log` 反推。
- `-o` 指定归档根；默认 `<core 所在目录>/archive`。

## 12. 部署 / 开机自启（systemd）

> 结论：**只改 systemd unit 一处**。不要用 `rc.local` / `crontab @reboot`：
> 它们不设 `LimitCORE`（服务模式 hard=0 → core 永远抓不到）、cwd 不可控、没有重启策略、日志也不进 journal。

### 12.1 安装（全栈：broker + 三进程，一条命令，需要 root）

> **★ 两步走（2026-12-04 起）**：unit 的 `ExecStart` 指向
> `<install-root>/current/<组件>/bin/…`，所以**先 `layout` 再 `install`**。
> 只跑 `install` 会得到"能装但不能启动"的单元（上一节 `[deploy][WARN]` 会提示
> `current` 不存在）。`layout` 还会把 `previous` 预置成与 `current` 相同 ——
> 这是**第一次升级的回滚点**。

```bash
# ① 组件闭包布局（把 out/ 产物装成 releases/<ver>/{media,comm,upgrade}/{bin,lib}
#    + current/previous 指针）。不需要 root 也能先看计划：
scripts/deploy/install.sh layout --dry-run
sudo scripts/deploy/install.sh layout                       # 默认 /opt/edgevision
sudo scripts/deploy/install.sh layout --version 1.4.2       # 指定版本（默认取最近 git tag，退化为 0.1.0）
sudo scripts/deploy/install.sh layout --install-root /tmp/evs_layout   # 装到别处（不需要 root）

# ② 渲染 @@占位符@@ → 拷 6 个 unit → daemon-reload → enable → 启动（broker 最先）
sudo scripts/deploy/install.sh install

# 不碰系统、只看渲染结果与 unit 语法（不需要 root，适合 CI / 改完 unit 先自检）
scripts/deploy/install.sh install --dry-run

# 只装一部分（例如先只上 broker + 媒体进程）
sudo scripts/deploy/install.sh install --only broker,media,comm

# 只 enable 不启动（等维护窗口再起）
sudo scripts/deploy/install.sh install --no-start

# 换源码根 / 闭包根 / 运行用户 / 数据目录
sudo scripts/deploy/install.sh install --root /opt/evs --install-root /opt/edgevision --user evs --data-dir /data/edgevision
```

### 12.1.1 发布侧给组件算 ABI 戳（M3）

`layout` 会自动对每个组件调一次，结果是 `<release>/<组件>/abi.json`（单组件升级时设备侧
`E_ABI` 门禁比的就是它）。手工核对 / 只换一个组件时要单独跑：

```bash
# 算出戳并写 <组件目录>/abi.json；stdout 最后一行是戳（可直接塞进清单的 abi_stamp）
out/bin/evs_upgrade --gen-abi-stamp=/opt/edgevision/releases/1.4.2/comm \
    --component=comm --proto-ver=0 --headers=src/comm/protocol

# 看结果（非 ELF 文件会被计入 non_elf，>0 表示戳不可信）
cat /opt/edgevision/releases/1.4.2/comm/abi.json

# 同一份内容再算一次必须同戳（跨机复现的前提）
out/bin/evs_upgrade --gen-abi-stamp=/opt/edgevision/releases/1.4.2/comm \
    --component=comm --proto-ver=0 --headers=src/comm/protocol | tail -1

# 失败路径：目录不存在 → rc=2，不会假成功
out/bin/evs_upgrade --gen-abi-stamp=/tmp/nope --component=comm; echo "rc=$?"
```

> `--gen-abi-stamp` 是**唯一不读配置文件**的动作（发布机 / CI 也能跑）。
> 公开头目录故意由 `install.sh::component_abi_inputs()` 显式列出，**不要**图省事扫整个 `src/`
> —— 一次无关注释改动就会改掉戳，设备侧于是把一次正常升级判成 `E_ABI`。

装完是 **6 个单元**（`evs.target` 是聚合入口，开机只 enable 它）：

| 文件 | 作用 | 关键写法 |
| --- | --- | --- |
| `evs.target` | 聚合：`Wants=` broker + 三个服务 | `WantedBy=multi-user.target`（开机自启就靠这一行） |
| `evs-broker.service` | **MQTT 服务端**（mosquitto），`Restart=always` | `Before=evs-media/comm/upgrade`（同事务内才生效）· `ExecStart=…/sbin/mosquitto -c …/config/mosquitto.conf` |
| `evs-media.service` | `evs_media`，`Restart=on-failure` | `LimitCORE=infinity` · `TimeoutStopSec=20`（有序停止） |
| `evs-comm.service` | `evs_comm`，`Restart=always` | `After=/Wants=evs-broker.service`（**软依赖**：broker 挂了不连坐，靠指数退避重试自愈） |
| `evs-upgrade.service` | `evs_upgrade`，`After=evs-media.service` | `ProtectSystem=full`（首期不用 strict，见文件末尾说明） |
| `evs-rollback.service` | `Type=oneshot` 兜底回滚 | 无 `[Install]`，只由 `OnFailure=` 或手工 `start` 触发 |

`--dry-run` 会顺带跑 `systemd-analyze verify`（实测本机 systemd 249：**0 条项目相关告警**；非 root 读系统 unit 目录的 1 行噪音会被过滤并计数）。

单元里必须对的几行（其余见文件内注释）：

```ini
[Unit]
StartLimitIntervalSec=300                      # ★ 必须放 [Unit]；放 [Service] 会被 systemd 忽略（249 实测告警 Unknown key）
StartLimitBurst=3

[Service]
WorkingDirectory=<部署根>/out                   # 与 make run-* 一致：配置里的相对素材路径按 out/ 解析
ExecStart=<部署根>/out/bin/evs_media <部署根>/config/node.json
Environment=LD_LIBRARY_PATH=<部署根>/out/lib:<部署根>/install/rk3588/lib
Environment=EVS_CRASH_DIR=/var/lib/evs/crash
Restart=on-failure
RestartSec=3
LimitCORE=infinity                             # 不写这行 = 服务模式永远没有 core
```

- `LimitCORE=infinity` 是**唯一**能让服务模式抓到 core 的方式：`/etc/security/limits.d` 对 systemd 无效，
  PID1 的 hard limit 通常是 0，进程自己无权抬高（`setrlimit` 只能抬到 hard）。
- **不写 `Environment=LD_LIBRARY_PATH=$XXX/lib` 这种带 `$变量` 的写法**：systemd 的 `Environment=` 不做 shell 展开（只有 `${VAR}` 形式且仅限同类指令时有限展开），写错就是「命令行能跑、服务起不来」。`install.sh` 渲染时直接写成绝对路径。
- `ProtectHome=yes` 在部署根位于 `/home` 或 `/root` 下时会被 `install.sh` 自动注释掉（否则二进制不可读）。

### 12.2 开机自启 / 立即启动 / 状态（broker + 三进程）

```bash
systemctl status evs.target --no-pager          # 聚合状态
systemctl list-units 'evs-*' --no-pager         # broker / 三个进程各自 active/failed
scripts/deploy/install.sh status                # 一条命令看全：状态 + 1883 实听 + LimitCORE + WorkingDirectory + pgrep

systemctl is-enabled evs.target                 # 期望 enabled（开机自启）
systemctl is-enabled evs-broker evs-media evs-comm evs-upgrade   # 都被 install.sh enable 过
sudo systemctl restart evs.target               # 全重启（target 的 restart = 全停再全起）
sudo systemctl restart evs-comm                 # 只重启一个（调试常用，不影响其它）
sudo systemctl stop evs.target                  # 全停（按 KillSignal=SIGTERM 走有序退出）
ss -lntp | grep ':1883 '                        # 期望 0.0.0.0:1883 / 127.0.0.1:1883（看 listener 配法）
```

**启停顺序**（不是必须，但排障时要知道）：

```text
evs.target
 ├─ evs-broker.service    ← 最先起（Before= 其余三个）；Restart=always，崩了 2 s 后回来
 ├─ evs-media.service     ← 核心，失败 3 次/300 s 会触发 OnFailure（P4 打开）
 ├─ evs-comm.service      ← After=/Wants=evs-broker；broker 没起/挂了**不退出**，指数退避重试
 └─ evs-upgrade.service   ← After=evs-media.service（媒体先起，升级才有意义）
```

> 为什么 `Wants=` 而不是 `Requires=`：broker 重启/挂掉时**不能让通信进程连坐停掉** ——
> `evs_comm` 活着才会在 broker 回来时自动重连（实测：`pkill mosquitto` → 9 s 后重启 → 恢复收包）。

### 12.3 日志与「core 到底能不能落」

```bash
journalctl -u evs-broker -u evs-media -u evs-comm -u evs-upgrade -f   # 四路日志一起跟（推荐）
journalctl -u evs-broker -n 200 --no-pager                # broker：连上/断开/subscribe 都在这里
journalctl -u evs-media -n 200 --no-pager                 # 只看媒体
journalctl -u evs-rollback -n 50 --no-pager               # 兜底回滚有没有被触发过

# core 相关（三个业务进程都要能落；broker 是 C 进程，崩了一般看自己日志即可）
for u in evs-media evs-comm evs-upgrade; do
  PID=$(systemctl show -p MainPID --value $u)
  echo "$u pid=$PID $(grep -i 'core file' /proc/$PID/limits)"
done
cat /proc/sys/kernel/core_pattern               # 期望 /var/lib/evs/coredump/core.%e.%p.%t.sig%s
ls -lt /var/lib/evs/coredump | head             # core 产物
```

### 12.4 单进程兼容壳 `evs-edgevision.service`（只调试用）

`scripts/deploy/evs-edgevision.service` 仍然保留，它跑的是 `EdgeVisionService`（= `evs_media` 那份逻辑，走 `scripts/run/out/start.sh`）。

⚠️ **不要和 `evs.target` 同时 enable**：两个都起媒体链路会抢 RTSP 端口 8550。`install.sh` 检测到它 enabled 时会告警。

```bash
sudo systemctl disable --now evs-edgevision     # 切到三进程前先关掉
sudo cp scripts/deploy/evs-edgevision.service /etc/systemd/system/   # 老的单文件安装方式仍可用
```


### 12.5 替代方案（不推荐，只说明差别）

| 方式 | 缺点 |
| --- | --- |
| `rc.local` | 不设 `LimitCORE`（core 抓不到）、cwd=`/`、无重启、日志混进 syslog |
| `crontab @reboot` | 同上，且 crontab 环境极简（`PATH`/`HOME` 可能缺），失败无感 |
| `~/.bashrc` / `profile` | 只对登录 shell 生效，无人登录就不启动 |

临时手工调试用 `make run-media` / `make run-comm` / `make run-upgrade`（§2.2），要三进程服务化就按 §12.1。

### 12.6 远程下发升级命令（MQTT 命令通道）

`evs_upgrade` 常驻时**自己**建一条 MQTT 通道订阅 `evs/v1/upgrade/cmd/#`（不依赖 `evs_comm` 存活，
见 `DESIGN_UPGRADE.md` §9.4），所以"远程升级" = 往 broker 发一条 JSON 命令，**不用登板子敲 CLI**。

**前提（缺一条就失败，括号里是报出来的码）**：

| 前提 | 怎么查 |
| --- | --- |
| 已经 `layout` + `install`（`current`/`previous` 存在） | `readlink /opt/edgevision/current`（不存在 → `E_APPLY`） |
| broker 在听、外部主机连得上 | `ss -lntp \| grep ':1883 '` 必须是 `0.0.0.0:1883`（见 `config/mosquitto.conf`） |
| `source.base_url` 下有 `manifest.json` / `manifest.sig` / `evs-app-<ver>-<hw>.tar.gz` | `curl -I <base_url>/manifest.json`（不通 → `E_NET` / `E_HTTP`） |
| 公钥已就位且与发布私钥配对 | `config/upgrade.json` 的 `verify.public_key`（不配 → `E_SIG`） |
| 清单 `target.hw`/`abi` 与本机一致 | `config/upgrade.json` 的 `target`（不符 → `E_HW` / `E_ABI`） |

**发布侧三步**（签名口径照抄 `DESIGN_UPGRADE.md` §5.4，`-rawin` 直接签 `manifest.json` 原始字节，
**不要**自己再套一层 `sha256`，否则设备侧必然 `E_SIG`）：

```bash
cd /path/to/publish/rk3588                       # = config 里的 source.base_url
tar czf evs-app-1.4.2-rk3588.tar.gz -C <payload根> .   # 包体（bin/lib 或 <组件>/{bin,lib}）
SHA=$(sha256sum evs-app-1.4.2-rk3588.tar.gz | cut -d' ' -f1)
SIZE=$(stat -c %s evs-app-1.4.2-rk3588.tar.gz)   # ★ size_bytes/payload_sha256 算的是**这个下载到的文件**
# 写 manifest.json（schema/version/git_commit/built_at/target{}/payload_sha256/size_bytes/files[]）
openssl pkeyutl -sign -inkey ota_ed25519.pem -rawin -in manifest.json -out manifest.sig
```

**设备侧：订阅事件 + 发命令**（板上执行；远端主机把 `-h 127.0.0.1` 换成板子 IP 即可）：

```bash
# ① 盯事件（progress/done/failed 三条子主题，DESIGN §9.1）
./install/rk3588/bin/mosquitto_sub -h 127.0.0.1 -p 1883 -v -t 'evs/v1/upgrade/evt/#'

# ② 查新（只读：拉清单 + 验签 + 比版本/硬件/ABI，不下载不切链）；
#    结果看 evt/done：{"result":"done","from":"1.4.1","to":"1.4.2"}；已是最新则是 {"result":"up-to-date"}
./install/rk3588/bin/mosquitto_pub -h 127.0.0.1 -p 1883 -q 1 \
    -t 'evs/v1/upgrade/cmd/check' -m '{"v":1,"src":"cloud","action":"check"}'

# ③ 预取（只下载不切换，适合维护窗口前先占好带宽）
./install/rk3588/bin/mosquitto_pub -h 127.0.0.1 -p 1883 -q 1 \
    -t 'evs/v1/upgrade/cmd/download' -m '{"v":1,"src":"cloud","action":"download"}'

# ④ 一条龙：下载 → 验签/验哈希 → 解包 → 晋升 → 停服 → 切链 → 起服 → 健康检查 → (不健康则回滚)
./install/rk3588/bin/mosquitto_pub -h 127.0.0.1 -p 1883 -q 1 \
    -t 'evs/v1/upgrade/cmd/apply' -m '{"v":1,"src":"cloud","action":"apply"}'

# ⑤ 回滚（人工）
./install/rk3588/bin/mosquitto_pub -h 127.0.0.1 -p 1883 -q 1 \
    -t 'evs/v1/upgrade/cmd/rollback' -m '{"v":1,"src":"cloud","action":"rollback","reason":"manual"}'

# ⑥ 看不到事件时的兜底：直接问进程状态（含 phase/from/to/code/上次结果）
./out/bin/evs_upgrade config/upgrade.json --status
```

几条**实测**语义（2026-12-04，MQTT 真命令）：

- payload 里带 `"action"` 优先；不带就按**主题最后一段**路由（`…/cmd/apply` → `apply`），
  所以 `-m '{}'` 也能用。未知 action（如 `reboot`）被丢弃并记日志，不进队列。
- 同一时刻只允许一个动作在跑：`check`/`download` 结束后会自动回到 `IDLE`
  （**B32 修的**），所以「① check ② apply」连发是安全的；真撞上并发会收到
  `evt/failed {"code":"E_BUSY"}`，需要强制时在 payload 里加 `"force":true`。
- 云端**必须**以 `evt/done` / `evt/failed` 判定结果，`progress` 只表示阶段推进
  （`downloading` 的 `percent` 现在是**真实百分比**：http(s) 源 `0…99` 单调递增、约每 200 ms 一条，
  `100` 只在校验通过后才出现；`file://` 源仍是 `0/100` 两档。见 `src/upgrade/README.md` §7.9）。
- 命令是 QoS1、幂等：重复下发同版本会走「已是最新」幂等分支（回 `done`，不重复切换）。
- 健康检查失败会自动回滚并上报 `{"code":"E_HEALTH","rolled_back":true}`
  （判据 = 进程/端口 + RTSP 首帧帧率，`health.rtsp_url` 必须指到本机可拉的流）。

---

## 13. 终端：单终端纪律 + 关掉多余的集成终端

> 规矩本身在 **`.clinerules/01-terminal.md`**（单 agent 单终端 · 命令自证结束 · 收尾不留后台进程 · 存量清理 5 步）。
> 本节只放**手法**，不重复规矩。

### 13.1 为什么不能靠"看终端回显"判断命令结束

本机是 VS Code Remote：命令完成信号由 shell integration 上报，**经常丢**。丢了之后容易误判"还在跑"
→ 重开一个终端 → 再跑一遍 → 攒出一堆残留 shell。实测清理过 **570 个** 挂着 `ptyHost` 父进程的 `bash`
（每个都是一个"幽灵终端"）。

正确写法 —— 非交互、可自证、结果落文件：

```bash
{ echo '=== step ==='; 你的命令; } > /tmp/step.log 2>&1; echo done
```

再用 `read_files` 读 `/tmp/step.log`。**`echo done` 落在终端、结果落在文件**，两者互不依赖，
所以"没看到回显"不等于"没跑完"。

长任务不要占住前台（构建 / 抓包 / 起服务）：

```bash
setsid nohup cmake --build out -j8 > /tmp/build.log 2>&1 </dev/null &
echo $! > /tmp/build.pid        # 之后轮询 /tmp/build.log 判完成
```

### 13.2 认出"哪些 shell 才是我该管的"

```bash
pgrep -x ptyHost                                  # 1) VS Code 的终端宿主，拿 PID
ps -eo pid,ppid,etimes,cmd --sort=ppid | awk '$2==<ptyHost_pid>'   # 2) 它的子 bash = 集成终端 shell
pgrep -a -P <shell_pid>                           # 3) 每个 shell 还挂着什么
```

判据：**`ppid == ptyHost` 的 `bash` 才是集成终端**。别用 `pgrep -c bash` 一刀切 —— `make` / 构建脚本
的子 shell 也会被算进去，误杀会中断用户正在跑的东西。

### 13.3 清理（无子进程的直接杀；有子进程的先看后问）

```bash
cat > /tmp/clean_terminals.sh <<'EOF'
#!/bin/bash
HOST_PID=$(pgrep -x ptyHost | head -1)
[ -z "$HOST_PID" ] && { echo "没有 ptyHost，退出"; exit 0; }
killed=0; kept=0
for pid in $(ps -eo pid,ppid,comm | awk -v p="$HOST_PID" '$2==p && $3=="bash"{print $1}'); do
  if [ "$(pgrep -P "$pid" | wc -l)" -eq 0 ]; then
    kill -TERM "$pid" 2>/dev/null && killed=$((killed+1))
  else
    kept=$((kept+1)); echo "保留 pid=$pid（子进程: $(pgrep -a -P "$pid" | tr '\n' ' ')）"
  fi
done
echo "杀掉 $killed 个，保留 $kept 个"
EOF
setsid bash /tmp/clean_terminals.sh > /tmp/clean.log 2>&1 </dev/null &
sleep 3; cat /tmp/clean.log
```

**为什么必须 `setsid` 脱离会话**：清到自己所在的那个终端时，`kill -TERM` 会把脚本一起带走，
剩下的 shell 就永远清不到了（第一次实测就卡在这儿）。

### 13.4 收尾自检（每轮工作结束都做）

```bash
pgrep -a evs_media; pgrep -a evs_comm; pgrep -a mosquitto   # 自己起的业务进程要清干净
pgrep -a -f 'timeout .*evs_'                                # 不许残留后台 timeout
```

报告里写一行：「本轮用了 N 个终端、无残留后台进程」。

### 13.5 用完的终端直接关 / 优先复用空闲终端

> 规矩本身在 **`.clinerules/01-terminal.md` §1**（执行完即删无用终端 · 优先复用空闲终端）；这里只放怎么判、怎么敲。

**判「这个终端还能不能复用」三条**：`pgrep -P <pid>` 无子进程（没挂业务）· 提示符空闲（没挂 `&` 任务、没在等 stdin）· `pwd` 在仓库根。三条都满足 → 直接拿它跑下一条指令，**不新建**。

```bash
# ① 确认本终端空闲：先看自己 pid，再查有没有子进程（空输出 = 干净）
echo "my pid=$PPID shell=$$"; pgrep -a -P $PPID
pwd                                          # 应在 /mnt/nvme/workspace/EdgeVisionService

# ② 不再需要这个终端 → 直接退出，不留「备用」
exit
```

**多开的终端一次性收掉**用 §13.3 的脚本（只杀 `ppid == ptyHost` 且无子进程的）；**不留备用终端**：下一条指令要么复用空闲的，要么现开，开完用完即关。

---

## 维护规则

1. **只收验证过的命令**：新加一条，先在本机跑通，再连同输出一起写进来并标 ✅ 实测 + 日期。
2. **必须写「作用」和「为什么这么写」**：单纯贴命令，下次还是要查 man。
3. **本文只放操作手法**：结论放 `STATUS.md`，证据放 `TESTLOG.md`，规矩放 `HANDOFF.md`，原理放 `BUG_CASES.md`。
4. 命令的执行环境变了（换板子 / 换工具链），先改 [HANDOFF.md](../HANDOFF.md) §1.3，再回来更新本文的路径与版本相关部分。




