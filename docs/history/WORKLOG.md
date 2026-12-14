# WORKLOG —— 实现细节流水（工作树 / 已入库追加）

> **定位**：只记「某次改动做了什么、边界在哪、验收怎么验」的实现细节，按**时间正序**追加。
> 其它事实有各自的唯一真源，本文不重复：
>
> | 想知道 | 看哪里 |
> | --- | --- |
> | 现状（分支 / 校准点 / 测试项数 / 能力缺口） | `docs/HANDOFF.md` §0 事实卡 + §1.2 关键坐标 |
> | 提交级变更（哪笔 commit 动了什么） | `docs/HANDOFF.md` 附录 B |
> | 测试证据（跑过什么、结果） | `docs/history/TESTLOG.md` |
> | bug 原理 + 面试说法 | `docs/history/BUG_CASES.md` / `docs/interview/INTERVIEW.md` §4 |
>
> **为什么有这个文件（2026-12-03 建）**：原先 `.clinerules/00-handoff.md` 与 `AGENTS.md` 各自维护一份
> 「工作树追加 / 已入库追加」段落，同一件事写两遍 —— 实测基线 `14c00ab` 被写进 11 个 md、
> `T9 256 项` 被写进 11 个 md，改一行代码要同步 6 处散文。现在那两处**只留一行指针**，
> 历史段落一字不删地收编到这里：一处一份，不再分裂。
> 新条目请**追加到文末**（保持时间正序），格式 `### YYYY-MM-DD · 主题`。
>
> **入库状态说明**：条目正文里的「工作树 / 未入库」记录的是**写下时**的状态，不回改（改了就看不出
> 当时边界）。2026-12-03 的一整串改动（指令协议层 → topic/事件表进真源 → 方向→表映射 →
> `evs_media` 接上命令通道 → `seq=0` 不回执）已随 `43383a2`（`feat(comm)`）入库；当前校准点与
> 远端状态只以 `docs/HANDOFF.md` §0 事实卡为准。

[返回文档索引](../README.md) · [接手入口](../HANDOFF.md)

### 2026-11-14 · 崩溃现场采集（`f0b7899`）

工作树追加（已入库 `f0b7899`）：崩溃现场采集 —— `src/common/crash/crash_handler.{h,cpp}`（信号 → 报告 → 解除屏蔽重抛 → core）+ `scripts/coredump/*.sh` + 构建默认 `RelWithDebInfo` / `-rdynamic`；`.gitignore` 例外放行 `scripts/run/{out,build}/`（否则 start.sh 被 `out/`、`build/` 规则整目录忽略）。`config/2.mp4`（已被 `45466ae` 提交入库、32.6 MB）、`config/test.nv12` 为本机素材，**不要 `git add -A`**。

### 2026-11-14 · 通信层 `src/comm/`（`libcomm_api.so`）

工作树追加（已入库，2026-11-14）：**通信层 `src/comm/` → `out/lib/libcomm_api.so`** —— `CommBase`（`Init/Start/Stop/Send` + 接收线程 + 状态机；纯虚 `DoInit/DoStart/DoStop/DoSend/ReceiveLoop`）+ `UdpComm`（POSIX socket/poll，**零第三方依赖**）+ `MqttComm`（libmosquitto C API + pimpl）+ 全局单例 `CommManager`（工厂 / 注册表 / 统一回调）；配套 `cmake/FindMosquitto.cmake`、`scripts/tests/{t6_comm.cpp,run_t6_comm.sh}`（43 项断言全 PASS）。★ **UDP 不需要也不要引 zltoolkit**：`install/` 里只有 `ZLMediaKit/*.h` C API 与 `libmk_api.so`/`libzlmediakit.a`，**没有 ZLToolKit 头文件**，引入既编不过也违反红线 2。★ MQTT 的「服务端」= 通配订阅 `evs/v1/#` 的订阅端角色（libmosquitto 只有客户端 API，broker 是独立进程）。详见 `src/comm/README.md`。

### 2026-11-14 · 进程拆分（`evs_media` / `evs_comm`）

工作树追加（已入库，2026-11-14，**进程拆分**）：`src/main/` 下拆出两个进程入口 —— **`src/main/media/`（`out/bin/evs_media`）**：`media_service.{h,cpp}` = 编排真源（崩溃 handler → 配置 → `MemInit` → `build_all` → 信号 → `stop_all` → `FreeMem`，日志前缀仍 `[main]`），`main_media.cpp` 只是入口；**`src/main/comm/`（`out/bin/evs_comm`）**：`main_comm.cpp` 读 `config/comm.json` → `CommManager` 建通道 → 收包/状态打印 → 信号 → `StopAll`+`Clear`（只链 `common_api`+`comm_api`）；`src/main/main.cpp` 降为**历史兼容壳** `EdgeVisionService`（调同一个 `evs::media::Run()`）。构建可只编一个进程：`cmake -DEVS_PROCESS=media|comm|media,comm`（不指定 = 全编）、`make media` / `make comm`、`make proc PROC=comm`（持久改默认集，`make info` 可查）、`make run-media` / `make run-comm`；规则见 `docs/HANDOFF.md` §2.5 第 7 条，实测见 TESTLOG §5.22。★ 注意 **`src/comm/` 是库（`comm_api`）、`src/main/comm/` 是进程**。★ 两进程**尚未互联**：媒体不建通道、`evs_comm` 不拉起 broker、`evs_upgrade` 未创建。

### 2026-11-15 · 升级骨架 + 三进程开机自启 + `make run-all`（`017b19d`）

工作树追加（已入库 `017b19d`，2026-11-15，**三进程开机自启 + 通信设计稿 + `make run-all`**）：`scripts/deploy/` 新增 **5 个 systemd unit** —— `evs.target`（聚合，`WantedBy=multi-user.target`）+ `evs-media.service`（`Restart=on-failure`、`LimitCORE=infinity`、`TimeoutStopSec=20`）+ `evs-comm.service`（`Restart=always`）+ `evs-upgrade.service`（`After=evs-media`、`ProtectSystem=full`）+ `evs-rollback.service`（oneshot，无 `[Install]`，由 `OnFailure` 触发，首期注释）；**`install.sh`**（渲染 `@@ROOT/DATA/USER/PLATFORM@@` → 装 unit → `enable evs.target` → 逐个 `restart`；子命令 `install`/`status`/`uninstall`，开关 `--dry-run`/`--only`/`--no-start`/`--root`/`--user`/`--data-dir`/`--platform`；内部跑 `systemd-analyze verify`）。★ **`StartLimitIntervalSec` / `StartLimitBurst` 必须放 `[Unit]`**（放 `[Service]` 在 systemd 249 上被静默忽略并告警）。★ 历史单元 `evs-edgevision.service` 与新三进程**抢 8550 端口**，装的时候要停掉。配套文档：`docs/ops/COMMANDS.md` §12 重写、`scripts/deploy/README.md` 重写、`docs/design/DESIGN_IPC.md`（设计稿，**零代码**：MQTT 控制面 + UDP 32 B 头 + shm 环 + DMA-BUF fd）。实测：`bash -n` rc=0、`install.sh install --dry-run` 5/5 渲染 + verify 0 告警；**未实装**（需 sudo）、设计稿未落代码。记录 TESTLOG §5.26；另新增 **`make run-all`**（`scripts/run/run-all.sh` + `Makefile` 的 `run-all` / `logs`）：三进程一键起停（media 先起、停时 media 先走 `FreeMem`），日志 `out/logs/*.log`，Ctrl+C 一次全收，任一进程崩了整体收尾返回非 0；实测三进程 rc 全 0 / 无残留 / `MAKE_RC=0`，`kill -KILL` media → `exit=1`（TESTLOG §5.27）。

### 2026-11-30 · 设备侧 MQTT broker 纳入项目 + `evs_comm` 退避重试

工作树追加（2026-11-30，**设备侧 MQTT 服务端（broker）纳入项目 + `evs_comm` 退避重试**）：① broker 配置与托管 —— `config/mosquitto.conf`（`listener 1883 0.0.0.0`；**不带 `-c` 时 mosquitto 2.x 只监听 127.0.0.1，外部 MQTTX 连不上**；首期匿名、`persistence false`、`log_dest stderr`、`sys_interval 10`、`max_packet_size 1 MiB`、注释版 bridge 模板）+ `scripts/deploy/evs-broker.service`（`Restart=always`、`Before=evs-media/comm/upgrade`、`WantedBy=evs.target`）；`evs.target` 增 `Wants=` 把 broker 拉进同一事务（否则 `Before=` 不生效）、`evs-comm.service` 增 `After=/Wants=evs-broker`（**软依赖，不连坐**），`install.sh` 6 个 unit + `status` 1883 实听检查；② 开发态 —— `make run-broker`、`run-all.sh` 把 broker 提速为第一步（端口就绪轮询、复用既有 broker、逆序收尾、`stdbuf -oL -eL` 防日志全缓冲）；③ 自愈 —— `main_comm.cpp` 主循环对 `state()==kError && !running()` 通道做**指数退避** `Start()`（1→2→4→…→30 s），`MqttComm::ReceiveLoop` 运行期重连从**固定 1 s** 改为**指数退避**（×2，封顶 `min(max(base×8,5 s),30 s)`，成功后重订阅 + `ClearLastError()`）。★ 术语：**MQTT 的「服务端」就是 broker**；`config/comm.json` 的 `role: server` 只是业务角色（订阅 `evs/v1/#`），`evs_comm` 始终是客户端。实测：T6 43 项全 PASS（MQTT 真跑）、「comm 先起 / broker 后起」第 4 次尝试连上、「broker 中途 kill 再起」仍能收包、`make run-all` 收尾全 `rc=0`、`install.sh --dry-run` 6/6 渲染 + verify 0 告警（TESTLOG §5.33 / BUG_CASES §2.19 / INTERVIEW §4.20）。

### 2026-11-30 · 帧内存池拆库 `frame_pool_api` + T8 依赖守卫（`14c00ab`）

已入库（2026-11-30 `14c00ab`，**帧内存池拆库 `frame_pool_api` + T8 依赖守卫**）：起因是 `evs_comm` / `evs_upgrade` 启动日志第一行就打印 `mpp[..]: mpp_platform: client 12 driver is not ready!` —— `frame_mem.cpp` 编在 `common_api` 里，让 `libcommon_api.so` 对 `librockchip_mpp.so.1` 产生 `DT_NEEDED`，而 MPP 的 `INIT_ARRAY` 在 `main()` 之前就执行（`client 12` 是 MPP 内部平台表下标，不是错误码；把 `PUBLIC` 改 `PRIVATE` 实测**无效** —— `NEEDED` 是链接期事实）。改动：`src/common/CMakeLists.txt` 新增 `frame_pool_api`（`MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`；MPP **PRIVATE**、`EVS_FRAME_MEM_MPP` 只给它），`common_api` 只剩 crash / configmgr / preprocess；头文件**不搬家**（`src/common/MemManager/`、`src/common/frame_mem.h` 仍在原地，两库都 PUBLIC 暴露同样搜索路径 → 所有 `#include` 零改动），依赖单向（`frame_pool_api` 不反向依赖 `common_api`，profiler 是 header-only）。链接：`pipeline_api` PUBLIC 链（节点 `MemQueue::getBlock/pushFrame`、`FrameBuffer::Allocate`）、`evs_media` PRIVATE（`MemManager::MemInit/FreeMem`）、`decoder` PRIVATE（`rk_mpp_decoder.cpp:104` / `ffmpeg_decoder.cpp:62` 栈上 `FrameBuffer`，**析构**就要 `FrameMemFree`）。新增 **`scripts/tests/run_t8_deps.sh`**（13 条 `readelf`/`nm -D`/`ldd` 断言：`libcommon_api.so` 不带 MPP 且不定义 `FrameMemAlloc`、`libframe_pool_api.so` 才是唯一带 MPP 的公共库、`libcomm_api.so` 不链 frame_pool、`libpipeline_api.so` 必须链、`evs_comm`/`evs_upgrade` 的 `ldd` 递归不含 MPP/FFmpeg/ZLM/frame_pool、`evs_media` 必须含 frame_pool + mpp），`make test` 按 `run_t*.sh` glob 自动纳入。实测：`libcommon_api.so` 的 `NEEDED` 仅剩 `libstdc++/libgcc_s/libc/ld-linux`；`evs_comm` 日志首行变 `[crash] 崩溃处理已安装…`；T8 12/12 PASS（负向实验：冒充 .so → 6 条 FAIL，还原后 13/13）、T6 43 项 PASS；`make run-media` 仍走 `[FrameMem] backend: MPP DRM buffer group` + `[MemManager] FreeMem: 释放 50 块 / 100 个槽位`；`cmake --build out -j8` RC=0。

### 2026-12-02 · OSD 节点 `module_osd`（S0–S6，`feat(osd)`）

已入库（2026-12-02，**OSD S0–S6**）：新增 `src/pipeline/module_osd/{module_osd.h,module_osd.cpp,osd_params.h,osd_params.cpp,osd_rga.h,osd_rga.cpp,README.md}` —— 声明式 NV12 叠加节点（`text`/`box`/`crosshair`/`track`/`pip` 五类元素，`set_data` 期校验 + 颜色 RGB→YUV 预算，运行期零解析、非法配置或 `enable=false` 纯透传零开销）；`node_factory` 注册 `"osd"`、`config/node.json` ch0 = `vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`（**S4 起 `enable=true`**：text "CAM0" + crosshair）、`pipeline_api` PRIVATE 链 `librga`（T8 第 13 条断言：librga 只在 `evs_media` 依赖闭包里）；验收 `scripts/tests/{t9_osd.cpp,run_t9_osd.sh}` **256 项 PASS**（S1 104 + S2 J 段 47 + S4 K 段 21 + S5 L 段 19 + **S6 M 段 65**）、T8 13/13、T3 **116**（含 B2 段 include 断言）。★ **2026-12-02 配置外置**：osd 的 `config` 只写 `{"include": "osd.json"}`，内容在 `config/osd.json`（`general` = ch1~ch3 1024×576，`channels["0"]` = ch0 1920×1080，**命中通道整段替换 general、不合并**）；`NodeConfigManager::ExpandInclude()` 通用机制（独占该段 / 不递归 / 路径相对主配置文件目录），`node.json` 另加 ch1 的 osd 走 `general`；T3 增 B2 段 8 项 → **116 项**（B24：脚本原写死 `build/lib` 假绿灯，已改 `${BUILD:-out}`）。★ **S3+S4 已完成**：`draw_once()`（run() 与 T9 共用入口）→ `draw_frame()` → `draw_element()` 只做"配置 → `pre::` 结构体"翻译，五类元素落到 `pre::FrameDrawer` / `pre::OsdRenderer`（文字需 `BUILD_FREETYPE_OSD=ON`，缺字体只跳文字）；★ **S5 已完成（2026-12-02）**：`draw_pip()` = **RGA 两段式**（`imcrop` → 私有 `pip_buf_`（`FrameBuffer` + dma-buf、stride 按 16 对齐）→ `improcess` 贴到目标偏移），封装在 `osd_rga.{h,cpp}`（pimpl，头文件不出现 im2d 类型；`EVS_ENABLE_RGA` 宏；`imcheckHeader()` 启动检查），门禁 `engine.rga_pip && fb.fd()>=0 && rga_.ready() && 框宽>=68 && 目标框整体在帧内`，失败只告警一次并回落 `pip_copy_cpu()`（= S4 原实现）；探针纠正 S0 的语义（**`imcrop` 的 rect 只约束源、图像固定落 dst 原点**）并测出两条驱动下限（rect 宽 < 68 一律 EIO、中转缓冲 stride 必须 16 对齐）；`pip_backend()` / `pip_stats(){cpu,rga,fallback}` 可查"是谁画的"。真实链路 `file → osd(pip 320×180) → record{nv12}`：`osd0` **0.76~1.20 ms/帧**、24fps 不掉帧、录像帧 312×172 区域 **Y/UV 0 差异**（TESTLOG §5.39）。★ **正式配置已接 PiP**（2026-12-02）：`config/osd.json` 的 `channels["0"].elements` 追加 `pip`（`src_rect [0,0,640,360]` → `dst_rect [1280,720,640,360]`，白框 2px；同帧自搬运、排在 text/crosshair 之后 → 右下那份带左上文字，目视即可确认），`general` 不动（1024 宽放不下 x=1280，会整条回落 CPU）；T3 断言随之 `元素数 2 → 3` + 断言第 3 个是 pip（**仍 116 项**，116/0 PASS）。同机三方实测（4 路负载，`[print0] osd0` 中位数）：无 pip **3.30** / RGA **4.02** / 强制 CPU **6.10** ms → PiP 增量 RGA ≈ **0.7 ms/帧**、CPU ≈ 2.8 ms/帧，三组 29.1~30.7 fps 不掉帧、无回落告警；端到端像素证据（`osd.json` 符号链接正式配置 + ch0 `record{nv12}` 录 10 s）：第 100 帧 dst 内部 vs src **0 差异**（Y 636×356、UV 636×178）（TESTLOG §5.40）。`enable=false` 一个像素都不读写（K2 `memcmp` 全帧 0 差异）。★ **帧级目视验收**（`file → osd → record{nv12}` 录 10 s，第 60 帧逐像素采样）：box 976 / crosshair 156 / track 471 / pip 边框 396 / 白字 149 命中，bbox 全落在配置坐标，PiP dst 内部与 src **33728 像素 0 差异**；`enable=false` 负向对照五项命中**全 0**。真实配置 1080p `osd0` **0.94~1.54 ms/帧**，链路 29.2~30.4 fps 不掉帧；默认构建（`BUILD_FREETYPE_OSD=OFF`）RC=0。★ **板端 RGA 能力矩阵**（S0，真实 DRM 池帧逐像素校验）：`imcrop` 1:1 可用（640×360 0.124/0.210 ms、1080p 0.775/1.269 ms），`imfill`/`imfillArray`/`imrectangle`/`imblend`→NV12/`imcvtcolor` NV12↔RGBA **全 EIO**（dmesg `Failed to map attachment, ret[-5]`）→ **只有 PiP 走硬件、其余全 CPU 直写 NV12**；与 2026-11-11 探针不一致处只写「本仓库当前路径下填充不可用」。★ 顺带修 `draw_banner()` 底条漏乘 `scale`（`scale=2` 时底条只有字宽一半，BUG_CASES §2.23 + M17）。文档：`docs/design/DESIGN_OSD.md`（§2.4 S5 探针 · §3–§8 状态已更新）、`docs/README.md`/`design/README.md` 索引、TESTLOG §5.35+§5.36+§5.37+§5.39+§5.40、BUG_CASES §2.21+§2.22+§2.23+§2.25（M19/M20）、INTERVIEW §4.22+§4.23+§4.24+§4.27、HANDOFF §0/§1.2/§1.4/§1.8/§1.9/附录 B、`.clinerules` 同步回写。

### 2026-12-02 · OSD S6：参数对象 + 运行期热更 + 关机回写

已入库追加（2026-12-02，**OSD S6：参数对象 + 运行期热更 + 关机回写**）：新增 `src/pipeline/module_osd/osd_params.{h,cpp}` —— 数据结构从 `module_osd.h` 搬来 + 元素 `id`/`id_explicit`（显式 id 优先，否则自动 `<type>#<下标>`）+ `ParseOsdSegment()`（与配置文件共用一套校验）+ **`OsdParams` 参数对象**（`raw_` = 文件段镜像 / `snapshot_` = 写时复制 `shared_ptr<const OsdConfig>` / `include_file_`+`include_key_` = 回写目标；`Load`/`snapshot`/`ApplyPatch`/`SetEnabled`/`SetElementEnabled`/`SetElementColor`/`Dump`/`dirty`/`Persist`）+ `WriteFileAtomic`（`.tmp`+fsync+rename+fsync dir）。`NodeConfigManager::ExpandInclude()` 展开后注入 `_include_file`（realpath）+ `_include_key`（`channels/<ch>`/`general`/空），节点才知道回写去哪儿；这两个键在 `hot_dump()`/`Persist()` 前剔掉。节点：`run()`/`draw_once()` 每帧取一次快照（绘制线程永不看到半份配置）、`stop()` 里 `Persist()` 把参数对象原子写回 `config/osd.json` 的对应段（**只在 dirty 时写**、`_comment` 保留、写前自检、内联配置明确拒绝）、新增 7 个线程安全 `hot_*` 入口（整节点开关 / 单元素开关 / 改颜色 / 通用 patch / `hot_dump` 回执 / dirty·目标查询 / `hot_save_now`）—— **通信总线仍未接**（`evs_comm` 侧无命令），接口已就绪（接法见 `src/pipeline/module_osd/README.md` §11）。`config/osd.json` 元素加显式 `id`（`title`/`center`/`pip`/`gen-*`）。验收：T9 **256 项 PASS**（新增 M 段 65：`enable=false` 整帧 memcmp 0 差异 / 三种 selector / 改色逐分量一致 / 非法 patch 原子回滚 / 回写"注释保留 + 其它段不动 + 无 .tmp + 往返一致" / `stop()` 自动回写 / 并发 300 次不撕裂）、T3 116、T8 13/13、构建 RC=0、真实 `evs_media` 打印 `[OsdNode] 参数回写目标: …/config/osd.json ← channels/0`。文档：TESTLOG §5.41、INTERVIEW §4.28、DESIGN_OSD §7+§8+§9、`src/pipeline/module_osd/README.md` §11、`config/README.md` §5.6、HANDOFF §0/§1.2/§1.4/§1.9/附录 B。★ `run_t5_builder.sh` 仍 RC=2（`test_builder` target 早已被注释，非本轮引入）。

### 2026-12-03 · 指令协议层 `src/comm/protocol/`（未入库、未接总线）

工作树追加（2026-12-03，**指令协议层 `src/comm/protocol/`，未入库、未接总线**）：新增 `src/comm/protocol/{cmd_protocol.{h,cpp},media_protocol.{h,cpp},comm_protocol.h,upgrade_protocol.h,README.md}` —— 按进程分文件的指令协议：`cmd` **高字节 = 目标进程**（`0x01xx` media / `0x02xx` comm / `0x03xx` upgrade，一个 UDP 端口 / 一个 broker 上要能寻址三个进程），`channel` 独立字段（`0xFFFF` = 所有通道），`target` 与 `cmd` 段不符由 `ValidateEnvelope()` 直接回 `kBadTarget`；媒体进程五条命令 `MediaParam` = `0x0101` osd.enable / `0x0102` osd.color / `0x0103` crosshair.enable / `0x0104` crosshair.color / `0x0105` crosshair.size（`1..4096`，与 OSD 的 `kMaxCrosshairSize` 一致）+ 预留 `0x011x` / `0x011F` osd.patch / `0x018x` 查询·回写；`MediaParamToPatch()` 只把命令翻译成 `OsdNode::hot_apply_patch()` 认的 patch JSON，**协议库不链 `pipeline_api`**（`comm_api` 只多两个 `.cpp`，T8 的 MPP/RGA 依赖守卫继续绿）。**本轮不接总线**：不进 CMake、不订阅 topic、无 UDP 二进制编解码、`evs_media` 侧无分发器；验收用仓库外 `/tmp/t_cmd_protocol.cpp`（`-std=c++14 -Wall -Wextra -Wswitch` → RC=0 / 0 warning，运行 **RESULT: PASS**：8 正向 + 10 负向 + 回执 + 往返）。两条被纠正的判断：① `FindElements` 不接受空 select → `osd.color` 默认作用域 `text`（该通道必须真有 text 元素）；② 回执 `gen` 暂时填 0（`generation()` 在 `OsdParams`，`OsdNode` 未转发）。记录 TESTLOG §5.42 / INTERVIEW §4.29；接法见 `src/comm/protocol/README.md` §5/§7。

### 2026-12-03 补记 · 协议层下一轮接法

- 记录：TESTLOG §5.42 / INTERVIEW §4.29 / HANDOFF §0+§1.9+附录 B / `src/comm/README.md` §1+§9；下一轮接法见 `src/comm/protocol/README.md` §5（DecodeJson → DecodeMediaCommand → 按 channel 找 `OsdNode` → `MediaParamToPatch` → `hot_apply_patch` / `hot_dump` / `hot_save_now` → `EncodeResultJson`）与 §7（CMake 三步：加两个 `.cpp`、给 `comm_api` 加 `src/common` 头路径、**不链 `pipeline_api`**）。

### 2026-12-03 · 协议层改造：表驱动 + 三入口（Json/Hex/Bin）+ codegen

工作树追加（2026-12-03，**协议层重构，仍未入库、未接总线**）：把 `media_protocol.cpp` 从 484 行改成
**表驱动** —— `ToString` / `ParseMediaParam` / `IsPatchParam` / `DecodeMediaCommand` / `MediaParamToPatch`
五处手写收敛成「一份 json + 一张表 + 一份通用引擎」。根因账目：11 条命令 × 5 处 × ~6 行 ≈ 330 行（占 69%）。

- 新增 `src/comm/protocol/protocol_spec.{h,cpp}`：`ParamSpec`（cmd / name / cxx / ValueType / SelPolicy /
  sel_default / value_min·max / max_len / PatchShape / field / is_action / note）+ `SelPolicy`
  （forbidden / empty_ok / default / required）+ `PatchShape`（none / top_enable / element / raw）+
  `FindSpec*` + `ValidateSpecTable()`（查重复、段外、策略自相矛盾、漏项 —— **替代 `-Wswitch` 且更强**）。
- 新增 `src/comm/protocol/media.json`：11 条命令的**唯一真源**（含 `limits`：selector 96 B / text 4096 B）。
- 新增 `src/comm/protocol/media_protocol_gen.{h,cpp}`：**脚本生成物**（枚举 `MediaParam` + `kMediaSpecs[]` +
  `ToString` / `ParseMediaParam` / `FindMediaParam` / `ValidateMediaParamTable`）。
- 新增 `scripts/protocol/gen_protocol.py`（python3，仅标准库）：`--in` 生成 / `--check` 判漂移（exit 1）/
  `--emit-md` 打印命令表。**构建不调用它**（生成物入库），`CMakeLists` 无 python 依赖。
- `cmd_protocol.{h,cpp}`：加**三入口同名重载** `Decode(JsonWire|HexWire|BinWire, CmdMessage*, …)`；
  二进制线格式 = `target(u8) + cmd(u16) + channel(u16) + TLV`（tag `0x10` selector / `0x20` bool /
  `0x21` int32 / `0x22` color / `0x23` text / `0x24` none，未知 tag 跳过）；`BinReader` 逐字节小端 +
  全程边界检查 + 同 tag 重复即拒；`DecodeJson` 保留为兼容包装。新增整包预算
  `kMaxPayloadBytes = 16 KiB`（JSON）/ `kMaxDatagramBytes = 1200` / `kMaxBinaryMessageBytes = 4096`。
- `media_protocol.{h,cpp}`：枚举 / 映射 / 常量改由生成物提供；`DecodeMediaCommand` 只按 `SelPolicy`
  （4 分支）与 `ValueType`（5 分支）走，`MediaParamToPatch` 只按 `PatchShape`（3 分支）+ `spec->field`
  取键名 —— 三处都**与命令数量无关**；新增三个 6 行入口，参数校验只有一份（都落 `DecodeMediaCommand`）。
- 验收：4 个 TU `g++ -std=c++14 -Wall -Wextra -Wswitch -Wshadow` **RC=0 / 0 warning**；
  新测试 `/tmp/t_protocol_v2.cpp` **145 项 PASS / 0 FAIL**（表自检 / 枚举↔助记符↔编号 / JSON 正负向 +
  patch 生成 / 二进制 14 项含截断·重复 tag·未知 tag·超限 / JSON↔hex 逐字段等价）；
  上一轮 `/tmp/t_cmd_protocol.cpp` 仍 **RESULT: PASS**（零回归：patch 与错误文案逐字一致）；
  `gen_protocol.py --check` RC=0（期间真的抓到一次"改了生成器没重生成"的漂移，修后复验通过）。
- 边界：**未进 CMake、未订阅 topic、UDP 帧头 / 分片重组未实现**（`BinWire` 只是编解码）。
  记录 TESTLOG §5.43；说明与线格式见 `src/comm/protocol/README.md` §10。

### 2026-12-03 · topic 与事件表也进真源（`transport` + `events[]`）

工作树追加（2026-12-03，**仍未入库、未接总线**）。起因：用户问「media 协议里怎么没有 topic」。

- 事实核查：`media.json` 里**零个 topic**；而 `DESIGN_IPC.md` §5.1/§5.3、`DESIGN_PROCESS_SPLIT.md` §5.1、
  `src/comm/protocol/README.md` §4 三处都写 `evs/v1/media/cmd/{start,stop,set_osd}` ——
  `start` / `stop` / `set_osd` 这三个动作名在协议真源里**一个都不存在**。同时 `target` 是**死键**
  （`target→component` 改名后，只剩生成器校验列表里还留着它）。
- `media.json` 增 `transport{root:evs/v1, cmd:cmd, ack:ack, evt:evt}`（★ `ack` 于同日改名为 `report`，见下一条）、`event_segment`（`0x01A0`–`0x01BF`）、
  `event_enum=MediaEvent`、`event_array=kMediaEvents`、`events[]` 6 条（started / stopped / error /
  heartbeat / stats / offline，每条带 `suffix` + `qos` + `retain`；heartbeat、offline 是 `retain=1`，
  offline 是 LWT 遗嘱），删 `target`。
- `scripts/protocol/gen_protocol.py`：新增 `TOPIC_SEG_RE`、`validate_transport()`（方向段合法且**互不相同**）、
  `validate_events()`（段内 / 唯一 / **与 commands 跨表撞号** / suffix 合法且唯一 / qos 0..2）；
  `gen_header()` 出 topic 常量 + `MediaEvent` 枚举 + 表声明，`gen_source()` 出表实现 + `FindMediaEvent` +
  `MediaEventTopic()`（switch，返回**静态字符串**，运行期不拼串）+ `ToString` / `ParseMediaEvent` +
  `ValidateMediaEventTable()`（运行期再用 `FindSpec` 反查命令表查撞号，防"生成物被手改"）。
- `src/comm/protocol/protocol_spec.{h,cpp}`：`EventSpec` + `FindEvent` / `FindEventByName` /
  `FindEventBySuffix` / `ValidateEventTable`（表内规则；跨表撞号由下面那条运行期自检负责）。
- `src/comm/protocol/cmd_protocol.{h,cpp}`：`TopicDir`（cmd / ack / evt）+ `ParseTopic()`（段数 ≥ 4、
  组件段认 `TargetProcess`、方向段只认三值、`evt` 允许带后缀）+ `CheckTopicComponent()`
  （**topic 第 3 段必须等于信封头 `component`** —— 防「订阅 `comm/cmd` 却带 `component=media`」的跨进程越权）。
- 三条设计取舍：① topic **不带动作**（动作已是头字段 `action`，再带一遍 = 双重寻址）；
  ② `evt` 的 suffix 决定 QoS / retain，属**事件语义**，必须与编号同表、同脚本生成；
  ③ `ack` 只一条主题，关联靠 `action` + `seq`，`msg_id` **不进 topic**（否则等于让订阅方替协议层做关联）。
- 验收：4 个 TU + 临时测试 `g++ -std=c++14 -Wall -Wextra -I src/common -I src/comm/protocol`
  → **RC=0 / 0 warning**；`/tmp/evs_topic_test.cpp` **41 passed / 0 failed**（topic 常量 / `ParseTopic`
  正负向 / `CheckTopicComponent` / 事件表查询 / `MediaEventTopic` / `ParseMediaEvent` / 两表自检 / 方向边界）；
  `gen_protocol.py --check` **RC=0**；4 个 `/tmp/neg_*.json` 负向配置（撞号 / suffix 含 `/` / 方向重名 /
  编号出段）**全部 exit=2 且一次列全所有问题**。
- 边界：仍未进 CMake、仍不订阅 topic；`evt` 方向**只有表没有收发器**（无发布函数、无 suffix→`EventSpec` 反查），
  `Decode*` 只解 cmd 方向（`action=0x01A3` 会被判 `kUnknownCmd`，属设计如此）。
- 记录：TESTLOG §5.44 / INTERVIEW §4.31 / BUG_CASES §2.26；说明见 `src/comm/protocol/README.md`
  §4（topic / 信封 / 事件）+ §6.8-9（限制）+ §8（加命令 / 加事件）+ §10.7（生成范围）。
### 2026-12-03 · `ack` → `report`：方向段改名（全链路一致，不留两种写法）

工作树追加（同日，仍未入库、未接总线）。起因：用户要求「ack 修改为 report」。

- **为什么改**：`ack`（acknowledgement）暗示"确认收到"，而这一方向实际承载的是**执行结果** ——
  `code`（成功 / 9 种错误码）、`err`（下层原文）、`gen`（落地版本号）、`dirty`（有未回写改动）。
  叫 `report` 才与负载相符；也避免与 MQTT 自身的 PUBACK（QoS1 传输层确认）同名混淆。
- **改的是名字，不是语义**：编号空间、关联方式（`action` + `seq`）、体结构（原 `AckBody` → `ReportBody`）
  全部不变，只是 `ack` 这个词全线消失。**不做别名兼容** —— 两套写法并存就是又造一个漂移源。
- 改动清单：
  - `media.json`：`"ack": "ack"` → `"report": "report"`，notes 补改名说明；
  - `gen_protocol.py`：`REQUIRED_KEYS` / `validate_transport()` 的方向列表 / 常量名映射
    `(("cmd","Cmd"),("report","Report"),("evt","Evt"))` / 两条报错文案；
  - `media_protocol_gen.{h,cpp}`：重新生成 → `kMediaTopicReport = "evs/v1/media/report"`；
  - `cmd_protocol.h`：`TopicDir::kAck` → `kReport`、`struct AckBody` → `ReportBody`、注释与 `ToString` 契约；
  - `cmd_protocol.cpp`：`ToString(TopicDir)` 返回 `"report"`、`ParseTopic()` 认 `"report"`、
    报错文案改成 `<root>/<component>/cmd|report|evt` 与 `方向段只能是 cmd / report / evt`；
  - 文档：`src/comm/protocol/README.md`（§4.1 对照表 / §4.2 示例 / §5 链路 / §6.8 / §10.7）、
    `DESIGN_IPC.md`（§5.1 命名 + 表 + report 约定、§5.2 `msg_id`、§5.3 示例、§6.1 UDP `type=3`、§10 待定项）、
    `DESIGN_PROCESS_SPLIT.md` §5.1、`HANDOFF.md` §1.2、`INTERVIEW.md` §4.31。
- 验收：4 TU + 测试 `g++ -std=c++14 -Wall -Wextra` → **RC=0 / 0 warning**；
  `/tmp/evs_topic_test` **43 passed / 0 failed**（新增 2 条：`ToString(kReport)=="report"`、
  **旧方向段 `ack` 必须被 `ParseTopic` 拒绝** —— 保证不存在"两种写法都能用"的过渡期）；
  `gen_protocol.py --check` **RC=0**。
- 边界：未入库、未进 CMake、未接总线；`DESIGN_IPC` §6.1 的 UDP 帧头 `type=3` 注释同步改了，
  但**该帧头本身仍未实现**（与改名前的状态相同）。
- **上一条记录里出现的 `ack` 均为改名前的写法**（那是当时的事实，不回头篡改）。
- 记录：TESTLOG §5.45；说明见 `src/comm/protocol/README.md` §4.1。

### 2026-12-03 · 方向 → 表映射进真源（`transport.directions`）

工作树追加（同日，仍未入库、未接总线）。起因：用户指出「`commands` 属于 `transport.cmd`，
你却没有对应的映射或字段，别人一看只能靠猜」。

- **问题是真的**：`transport.cmd` 是裸字符串 `"cmd"`，顶层表叫 `commands`，两者之间
  **没有任何机器可校验的链接** —— 写成 `"command"`（少个 `s`）`--check` 照样绿；
  `report` 方向干脆没有表，只能靠 README 散文解释。**"名字长得像"不是定义。**
- **先否掉"给 `commands[]` 每条加 `transport` 字段"**（用户最初的想法）：同一条命令
  **同时出现在两个方向** —— `osd.enable` 在 `cmd` 方向是请求、在 `report` 方向是执行结果
  （`EncodeResultJson` 把 `action` 原样回带），标一个方向则 report 无处安放，
  标两遍就得写两个不同的值，字段语义直接崩。**方向是通道的属性，不是消息的属性。**
- **主流做法**（同时写进 json 的 notes 与 README §4.1）：AsyncAPI 3.x 的
  `operations[x].{action, channel:$ref, messages:$ref}`（2.x 是 `channel.publish.message.$ref`）、
  OpenAPI 3 的 `requestBody` / `responses.$ref`、gRPC 的 `rpc M(Req) returns (Resp)` ——
  **全部在"通道 / 操作 / 方法"侧引用消息类型，没有一家标在消息定义上**。
- 改动（**方案 C：单一事实源、无冗余**）：
  - `media.json`：`transport` 从 `{root, cmd, report, evt}` 四个裸字符串改为
    `{root, directions:{cmd / report / evt: {segment, table}}}`；`notes` 增一段说明
    （含"为什么映射在方向侧"与"report 的 table 也是 commands"）；
  - `gen_protocol.py`：新增 `DIRECTION_KEYS` / `MESSAGE_TABLES` 常量；`validate_transport()` 重写
    （方向键必须正好三值 / `segment` 合法且互不相同 / `table` 必须指向真实存在的表 /
    **每张表至少被一个方向引用**，死表报错）；`gen_header()` 出 `DirectionSpec` +
    `kMediaDirections[]` + `FindMediaDirection()` 声明，并把"为什么需要这张表"写成文件头注释；
    `gen_source()` 出表实现（`#include <cstring>` + `strcmp`）；`gen_markdown()` 出
    「方向 / 主题 / 消息表」表；原先 5 处 `tr["cmd"]` 之类的取值改走
    `tr["directions"][k]["segment"]`；
  - 生成物 `media_protocol_gen.{h,cpp}` 重新生成（topic 常量的值一字未变 —— 这轮只加映射）。
- 为什么不是"顶层加一个 `direction_tables` 段"：那样方向名会在 `transport` 与
  `direction_tables` 两处各写一遍，只能靠交叉校验守冗余；方案 C 把 **键 / 段名 / 表放同一处**。
- 白拿的收益：下一轮 `evt` 分发器可直接
  `FindMediaDirection(ToString(dir))->table` 按表分派，不必 `switch` 硬编码 ——
  **硬编码的 switch 就是第二份真源**。
- 验收：4 TU `-Wall -Wextra` **RC=0 / 0 warning**；`/tmp/evs_topic_test` **53 passed / 0 failed**
  （比上一条多 10 条：方向表 3 项 / 三个方向各自的 `table` / `ParseTopic`→`ToString`→
  `FindMediaDirection`→`commands` 的链路闭环 / `ack` 不在表里 / 大小写敏感 / `NULL` 安全 /
  两张表都被引用）；`gen_protocol.py --check` **RC=0**；**6 个负向配置**（缺方向 / 表名写错 /
  段重复 / 死表 / 未知方向 / 段非法）**全部 exit=2，报错精确到 json 路径**。
- 边界：`MESSAGE_TABLES` 是生成器里的硬编码常量（加第三张表要人工改，见 README §6 第 11 条）；
  仍未入库、未进 CMake、未接总线。
- 记录：TESTLOG §5.46 / INTERVIEW §4.32；说明 → `src/comm/protocol/README.md`
  §4.1 / §6.8 + §6.11 / §10.7。

### 2026-12-03 · 四方向四表：`reply`(/rpy) 与 `report`(/report) 拆分 + 两张空表占位

工作树追加（同日第 6 条，仍未入库、未接总线）。起因：用户要求「`report` 的 `table` 另建一张表」
「再加一张 `reply` 表」，并让我给 `reply` 定 topic 段名。

- **先把语义摆平**：一条命令的处理结果和周期性状态上报是两件事 ——
  前者**一对一关联请求**（回带 `action` + `seq`），后者**定时器驱动、无 seq 关联、订阅方是云**。
  原来两者都挤在 `report` 一个方向上，`report.table` 还写着 `commands`，
  读代码的人必须先读完 README 才能明白"为什么一对二"。
- **定案（方向键 = 语义名，段名 = wire 段，两者分开）**：
  `cmd`/`cmd`/`commands`、`reply`/`rpy`/`replies`、`report`/`report`/`reports`、`evt`/`evt`/`events` —— **方向 : 表 = 1 : 1**。
- **段名为什么是 `rpy` 不是 `reply`**：`/reply` 与 `/report` 前缀几乎完全相同，日志和抓包里会认错；
  `rpy` 与 `cmd`/`evt` 同为 3 字母。否掉的候选：`res`（视频项目里 `res` 会读成 **resolution**）、
  `rep` / `rpl` / `rsp`（与 `rpt` 只差一位，等于没区分）、`ack`（"确认收到" ≠ 执行结果，已在同日否决过一次）。
  ★ 这里用的是上一轮刚建好的机制：`segment` 与方向键**本来就是两个字段**，所以键写全词、段写缩写不用改 `report` 的现值。
- **两张空表是刻意的**：`replies: []`（结果体统一为 `ReportBody`，没有成员可登记）、
  `reports: []`（心跳/统计的成员用户「还没想好」）。生成期把 `[]` 当"表存在"，
  所以「还没内容」与「表不存在」是两条路径 —— 后者报死表 / 指向不存在的表。
  **不提前双写**：让 `heartbeat` 同时留在 `events[]` 又进 `reports[]`，会同一秒往两个主题发同一条心跳。
- **改动**：`media.json`（`directions` 加 `reply`、`report.table` → `reports`、两张 `[]`、notes 增"四方向分工 + 与 events 的边界"）；
  `gen_protocol.py`（`DIRECTIONS` 元组把键与 topic 常量后缀绑死、`DIRECTION_KEYS`/`DIRECTION_TOPIC_NAME` 由它派生、
  `DIRECTION_NOTES` + 同步自检、`MESSAGE_TABLES` 扩到 4、段重复文案改成派生）；
  `cmd_protocol.h/.cpp`（`TopicDir::kReply = 3` **追加在末尾**不重排旧值、`ToString` → `"rpy"`、
  `ParseTopic` 加 `rpy` 分支、报错文案列**段名**而不是方向键）；README + `DESIGN_IPC.md` §5.1；生成物 2 个。
- 为什么 `kReply` 追加在末尾：`TopicDir` 不落 wire（topic 是字符串），但插在中间会让 `kReport`/`kEvt`
  的整数值变化，给"拿枚举值当数组下标"的代码埋雷。**语义顺序与整数值顺序无关。**
- 验收：4 TU `-Wall -Wextra` **RC=0 / 0 warning**；`/tmp/evs_topic_test` **62 passed / 0 failed**（比上一条 +9）；
  `--check` **RC=0**；**7 个负向配置**（缺 reply / 多 bogus / 表名写错 / 段撞 / 死表 / 删表键 / 表类型错）
  **全部 exit=2**。
- 边界：`evt.heartbeat`(0x01A3) / `evt.stats`(0x01A4) **仍在 `events`**，未迁 `reports`；
  判据（跃变 vs 周期）写进 json notes 与 `DESIGN_IPC.md` §5.1，将来按它迁移、不靠记忆。
- 记录：TESTLOG §5.47；说明 → `src/comm/protocol/README.md` §4.1 / §6.11 / §10.7。

### 2026-12-03 · 删掉 `evt` / `events`：上行只留 `report` 一条通道（方向 4 → 3、表 4 → 3）

- **触发**：用户「把 `evt` 和 `events` 去掉」。先确认 6 条成员的去向（不是凭空删），
  用户选定「**搬进 `reports[]`，保留编号/qos/retain，topic 从 `/evt/<suffix>` 改成 `/report/<suffix>`**」。
- **为什么合并**：上一轮按「跃变 vs 周期」把上行拆成 `evt` 与 `report` 两条通道，那个边界是
  **假设**而不是契约 —— 同一个 `started` 既是"状态变了一次"也是"当前状态"，判据一换归属就变。
  代价却很实：订阅方要收全所有上行必须订两条主题，分发器要维护两套表结构，而两套解析字段
  **完全一样**（`suffix` / `qos` / `retain`）。合并后表只有一张、主题段只有一种，
  "按 suffix 过滤"的能力一点没丢（`/report/error`、`/report/heartbeat` 照样能单独订阅）。
  判据从「该不该进 `events`」改成「**要不要带 suffix**」：带 suffix 进 `reports`。
- **不是只摘方向，是把名字一起改**：只摘方向会留下"表叫 `reports`、类型叫 `EventSpec`"的两套写法，
  正是本层反复修掉的漂移。`EventSpec`→`ReportSpec`（字段 `evt`→`id`）、`MediaEvent`→`MediaReport`、
  `kMediaEvents[]`→`kMediaReports[]`、`kEvt*`→`kReport*`、`MediaEventTopic()`→`MediaReportTopic()`、
  `FindMediaEvent`/`ParseMediaEvent`/`ValidateMediaEventTable`→`…Report…`、
  `FindEvent{,ByName,BySuffix}`/`ValidateEventTable`→`FindReport{,ByName,BySuffix}`/`ValidateReportTable`、
  `kMediaTopicEvt` **删除**、`kMediaTopicEvtWildcard`→`kMediaTopicReportWildcard`；
  json 键 `event_segment`/`event_enum`/`event_array`→`report_segment`/`report_enum`/`report_array`。
  助记符 `evt.*`→`report.*`（旧名不留别名，`ParseMediaReport("evt.stats")` 返回 false）。
- **`TopicDir` 重排**：删 `kEvt` 后重排成 `kCmd=0`/`kReply=1`/`kReport=2`。
  上一轮把 `kReply` 追加在末尾是为了不扰动旧值，但删掉 `kEvt` 会在中间留一个空洞（`2` 没人用）——
  **空洞比重新编号更难读**；`TopicDir` 不落 wire，重排安全。
- **★ 本轮踩到的真坑**：负例里把 `events` 键加回 json，本以为会报"死表"，实测**既不报错也不生成**
  —— 生成器只认 `MESSAGE_TABLES` 白名单，白名单外的表被**静默忽略**。文件看着还有这张表、
  实际没接线，而且连一条 warning 都没有，是"两套写法并存"里最危险的一种。
  已补两条生成期检查：顶层残留 `events`/`event_*` → 报错并给新键名；
  顶层出现"像消息表"的键（非空数组、成员带 `id`）却没登记 `MESSAGE_TABLES` → 报错。
- **改动**：`media.json`（删 `evt` 方向与 `events[]`、`reports[]` 收 6 条、`event_*`→`report_*`、
  `notes` 重写为「为什么把 evt 并进 report」）；`protocol_spec.h/.cpp`（6 个符号 + 4 个实现）；
  `gen_protocol.py`（`DIRECTIONS`/`MESSAGE_TABLES`/`DIRECTION_NOTES` 各减一项、`validate_events`→`validate_reports`、
  三处模板、**新增两条旧键残留检查**）；`cmd_protocol.h/.cpp`（枚举删项重排 + `ToString`/`ParseTopic`/报错文案）；
  README §2/§4.1/§4.3/§6.9/§6.10/§6.11/§8/§9/§10；`DESIGN_IPC.md` §5.1/§5.3/§5.4/§9；
  `DESIGN_PROCESS_SPLIT.md` §0/§5.1/§2；`HANDOFF.md` §0；生成物 2 个。
- 验收：4 TU `-Wall -Wextra` **RC=0 / 0 warning**；`/tmp/evs_topic_test` **66 passed / 0 failed**（比上一条 +4）；
  `--check` **RC=0**；**11 个负向配置全部 exit=2**（含新增的 events 键复活 / event_enum 残留 / 未登记表）。
- 范围：**只改 media 段**。`upgrade`/`comm` 的 `evt` 是各自 json 的事（且都还没落 `transport`），未动；
  `DESIGN_IPC.md` §5.1 已注明"其它域仍按设计保留 evt、尚未实现"。
  `upgrade_service.cpp` 的局部变量 `kEvtTail` 与协议方向无关，按「不做范围外顺手改」保留。
- 记录：TESTLOG §5.48；README §4.1 / §4.3；`DESIGN_IPC.md` §5.1；BUG_CASES B27 + INTERVIEW §4.33（静默忽略坑）。

### 2026-12-03 · `evs_media` 接上命令通道（MQTT 订阅 `/media/cmd/#` → OsdNode → 回执 `/rpy`）

- **触发**：用户「在 media 启用一个全局 comm 对象，把 mqtt 的服务端启动，让 media 去订阅 cmd 里面的 topic」。
  即把 `src/comm/protocol/README.md` §5 那条链路从"下一轮不做"变成真跑。
- **四件事**：① 协议层 4 个 `.cpp` 进 `comm_api`（此前一直"未进 CMake"）+ `PUBLIC` 暴露 `src/comm/protocol/`
  + `PRIVATE` 加 `../common`（`json.hpp`）；② 新模块 `src/main/media/media_command_bridge.{h,cpp}`；
  ③ `media_service.cpp` 在 `start_all()` 之后建通道、主循环 `drain()`、**退出时先 `stop()` 再 `stop_all()`**；
  ④ 配置只用环境变量（`EVS_MQTT_HOST` / `EVS_MQTT_PORT` / `EVS_MEDIA_COMM=0`），不新增配置文件。
- **★ 回调里不做业务**：收包回调只拷 payload 入队（上限 64，满了丢最旧并计数），解码/施效/回执全在主循环
  `drain()`。回调跑在接收线程且每对象只有一条，在里面解 JSON 再拿 `OsdParams` 写锁，会同时拖慢收包和热更。
- **★ 重连写在 `drain()` 里**：`Start()` 失败 = 接收线程没起 = `MqttComm::ReceiveLoop()` 里的运行期重连
  **永远跑不到**。这是 `BUG_CASES` B19 的原样复现风险，所以进程层自己做退避（1→2→4→…→30 s 封顶），
  实测日志 `2000 → 4000 → 8000 → 16000 → 30000 ms`，broker 起来后打 `重连成功，命令通道恢复`。
- **校验顺序不能换**：`ParseTopic` → `Decode(JsonWire)` → **`CheckTopicComponent`** → `DecodeMediaCommand`。
  交叉自检必须在参数校验之前 —— 否则"主题 media、头 comm"的信封会被当合法命令执行（跨进程越权）。
  实测 `component:"comm"` + `action:0x0101` 被 `bad_target` 丢弃，且**不回执**（信封没解出来，没有 `seq` 可关联）。
- **节点定位按类型不按名字**：`channel` 精确匹配 + `dynamic_cast<OsdNode*>`，`0xFFFF` = 本进程全部。
  命名是配置里的事（`create()` 拼成 `osd0`），改名不该让分发失效。实测 `ch=all → 2/2`
  （当前配置只有 ch0/ch1 有 osd，ch2/ch3 没有，没多算）。
- **`hot_dump()` 只进日志不进回执**：dump 很容易超 4 KB 单条上限（protocol/README §6 第 7 条）。
  `osd.query` 的回执只有 `code=ok`。
- **role 用 `kServer` 的含义**：对 MQTT 它不是 broker（broker 是独立进程），只是"被动接收命令的一端"。
  订阅/发布两个 topic 都显式给（`kMediaTopicCmdWildcard` / `kMediaTopicReply`），所以 kServer/kClient
  运行行为一致，选它是为了日志读起来符合拓扑。
- 验收：构建 RC=0 / 0 warning；`readelf -d libcomm_api.so` 仍**无** MPP/FFmpeg/ZLM/rga/pipeline（T8 边界没破）；
  端到端 17 项全过（改颜色 / 值校验 / channel 展开 / 不存在通道 / 越权 / query / 多余后缀 /
  运行期掉线 / 启动期 broker 不在 / 有序退出 / 关闭开关），见 TESTLOG §5.49。
- 范围：**只做 media 收 cmd**。`report` 上报仍无发布路径、`evs_comm` 仍只打印、`evs_upgrade` 未动。
  环境变量而非 `config/node.json`：加 `global.comm` 段要改 `NodeConfigManager`/`GlobalDesc` + 其单测，
  属 T2 范围（见 TESTLOG §5.49 末尾的取舍说明）。

### 2026-12-03 · 命令通道 `seq=0` 不回执 + 终端纪律（同一工作树，未入库）

工作树追加（同日第九条）。起因：用户问「`seq` 到底怎么用」，翻代码发现 `send_result` **无条件回执** ——
`Envelope::seq` 的注释和 `protocol/README.md` §4.2 都写着「0 = 不要求关联回执」，实现里却没这句判断。

- **改动（1 处）**：`src/main/media/media_command_bridge.cpp` 的 `send_result()` **开头短路**
  （`if (req.seq == 0)` → 记一行 `[media/comm] seq=0（不要求回执）` → return）。回执只有一个出口，
  覆盖三个调用点（信封解码失败 / `no_channel` / 正常结果），所以一处判断 = 三条路径同时收敛。
- **为什么放在 bridge 而不是协议层**：`EncodeResultJson` 是**编码器**，它不该知道"要不要发" ——
  发不发是调用方策略；塞进编码器会让"只想拿字符串自己发"的调用点被无声吞掉（副作用藏在纯函数里）。
- **验收**（TESTLOG §5.50）：`seq=77` 的 `osd.color` → **恰 1 条**回执（`{"action":258,…,"seq":77}`）；
  同一命令**不带 `seq`** → 颜色照变（`[osd0] 热更: …`）、回执 **0 条**、日志出现 `seq=0（不要求回执）`。
- **同一轮**：新增 `.clinerules/01-terminal.md`（终端纪律：单 agent 单终端 / 命令自证结束 / 收尾不留后台进程 /
  存量清理）+ `docs/ops/COMMANDS.md` §13（手法：`{ …; } > /tmp/x.log` 自证结束 · 认 `ptyHost` 子 shell ·
  `setsid` 清理脚本 · 收尾自检），并清空 570 个残留的 VS Code 集成终端 shell。
- **文档**：`protocol/README.md` 新增 §5.1 + §6 第 12 条 / `comm/README.md` §9 第 1·9 条 / `config/README.md` §13 /
  `HANDOFF.md` §0·§0.1·§1.2·§1.8·§1.9·附录 B / `STATUS.md` §1·§3 / 根 `README.md` / `AGENTS.md` /
  `.clinerules/00-handoff.md` / `docs/README.md` / `docs/history/README.md` / `src/README.md` /
  `BUG_CASES.md` B28 / `INTERVIEW.md` §4.34。
- **边界**：仍未入库；`report` 上报、`evs_comm` 转发/分发、UDP 帧头与分片仍没做。

### 2026-12-04 升级运行时 M0–M2：组件闭包布局 + 解包/校验/晋升/清理 + 多服务事务 + FreeType 剥离

- **背景（三个致命现状，都是"配置写的和部署做的不是一回事"）**：
  ① unit 的 `ExecStart=@@EVS_ROOT@@/out/bin/evs_media` 渲染出来是**仓库源码目录**（`install.sh` 的
  `ROOT` = 仓库根），所以"切 `current` 符号链接"这套 A/B 机制在板上**完全无效**；
  ② 两个数据根打架：`install.sh` 默认 `DATA_DIR=/var/lib/evs`、`config/upgrade.json` 写
  `/data/edgevision`，且 `/data` 根本不存在；③ `upgrade.json` 只有 `services.media`，
  `upgrade_service.cpp` 也只读 `media` —— **comm 没有任何被停起的入口**。
- **M0/M1 部署形态（`scripts/deploy/install.sh` 新增 `layout` 动作）**：
  `out/` 产物按**组件闭包**装成 `<install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}`
  （闭包 = `readelf -d` 递归算出的自研 `.so`，第三方库留在 `install/<平台>/lib` 作为平台基线），
  再落 `current` / `previous` 两个指针（**出厂预置 previous = current**，第一次升级就有回滚点）。
  新增 `@@EVS_APP@@` 占位符；三个业务 unit 的 `ExecStart`/`LD_LIBRARY_PATH` 改指
  `<install-root>/current/<组件>/{bin,lib}`，`out/lib` **有意移出**搜索路径（否则残留旧构建会盖住
  release 里的库）。实测：media 8 个 .so / comm 2 个 / upgrade 3 个，**总计 59 MB**；
  三个二进制在"只有闭包 + 平台库"下 `ldd` 无 `not found`；`evs_upgrade --help` 正常。
- **M2 库层（`src/upgrade/`）**：新增 `proc_util`（非交互子进程：不经 shell、超时杀进程组）+
  `service_control`（systemd 白名单两道 + `StopAll` 逆序停/失败反补 + `StartAll` 正序起/失败停回）；
  `slot_manager` 四个桩全部落地：`ExtractPackage`（tar 两跳 + 拒绝非普通文件 + 逐文件/逐目录 fsync）、
  `VerifyStagedFiles`（sha256 + mode 纠正 + 清单白名单）、`PromoteStaged`（`rename` 原子晋升）、
  `PruneOldReleases`（current/previous 永不删）+ 新增 `RemoveTree`/`ListSubdirs`；
  `health_check::CheckFps` 用 `ffprobe -count_frames -read_intervals %+N` 真算帧率。
- **M2 编排层（`src/main/upgrade/upgrade_service.cpp`）**：ACTIVATING 改成
  「逆序停 → 一次 rename 切链 → 正序起 → 健康检查」，停服失败**不切链**、切链失败把服务起回；
  STAGING 后新增 `PromoteStaged`；`--apply --dry-run` 打印完整计划（解包/停哪些服务/切到哪版/清理）
  且**不落盘不停服**；COMMIT 后按配置 `restart_self` 用 `systemctl restart --no-block` 重启自己
  （阻塞 restart 会与我们互相等到超时）。`config/upgrade.json` 的 `services` 段扩成
  `units[]/allowed[]/systemctl_bin/tar_bin/stop_timeout_sec/start_timeout_sec/restart_self`。
- **FreeType 剥离（`src/common/CMakeLists.txt`）**：`preprocess/` 6 个源文件从 `common_api` 拆成
  新库 `osd_api`（FreeType `PRIVATE` 只给它）。修掉"通信进程凭空加载一个字体解析器"的缺陷：
  `libcommon_api.so` 的 `DT_NEEDED` 只剩 `libstdc++/libgcc_s/libc/ld-linux`，`evs_comm`/`evs_upgrade`
  运行期 `ldd` 里 **freetype 归零**；T8 依赖守卫新增 4 条断言（13b/14/15/16）守住这条边界。
- **验证**：T7 **171 项全 PASS**（新增解包/校验/晋升/清理 + 假 systemctl 的停起顺序与反补断言，
  原先"桩必须 E_NOTIMPL"的 3 条已替换为真行为断言）；T8 **17/17 PASS**；T9 **ALL PASS**；
  全量构建 RC=0 无 warning；`install.sh layout` 与 `install --dry-run`（含 `systemd-analyze verify`）通过。
- **边界**：仍未入库。单组件升级（M3：`kind=component` + 硬链接组合 release + `abi_stamp` 门禁）未做；
  配置外置到 `data_root/config` 未做（目录已建、不写入）；`/opt/edgevision` 真实安装需 root，本轮只在
  `/tmp` 布局验证。

### 2026-12-04 升级运行时 M3：单组件升级（硬链接组合 release）+ `abi_stamp` ABI 门禁 + `E_DEPS` 闭包检查

- **为什么要有 M3**：M0–M2 只能整包升级（三个组件一起换）。现场真正想要的是**只换 comm**，
  带着 8 MB 的 media 一起下发/一起停起既慢又把风险面放大；而“只换一半”正是最难查的故障形态：
  新 comm 起得来，老 media 第一次调用新符号才 `-ENOSYS`，表现成“升级成功但不出图”。
  M3 = 允许单组件升级，同时把这条契约变成**可比较的字符串**（两道门禁）。
- **组合式 release（`slot_manager::PromoteComponentStaged` + `HardLinkTree`）**：
  `.staging/<ver>`（只有本组件内容）`rename` 进 `releases/<ver>/<component>`，其余组件从
  `releases/<prev>` **硬链接**克隆（不是复制、不是符号链接）。选硬链接的理由：同 inode 省空间，
  且**删掉旧版本不会让新版本悬空**（符号链接实现会）——T7 有断言守住“删 1.0.0 后 1.0.1 仍可读”。
  没 previous（首装）时多组件包一律拒：组出来的 release 会缺组件，比“升级失败”更糟。
- **ELF 只读解析（`elf_abi.{h,cpp}`）**：自己读 `ELF64-LE` 的 `DT_NEEDED` 与 `.dynsym` 导出
  （GLOBAL/WEAK），**不用 `readelf`/`nm`/`dlopen`**。三条理由写进了头文件：板端不一定有 binutils；
  `nm -D` 的**输出格式**会随版本漂移，而它是哈希输入（格式一变同二进制算出两个戳）；
  `dlopen` 会真把库映射进升级进程并跑静态构造器——“验证手段本身污染现场”。
  非 ELF（脚本、被误当 `.so` 的文本）返回 `false`，调用方必须当作“不参与 ABI 判定”，不是“检查失败”。
- **ABI 戳（`abi_stamp.{h,cpp}`）**：`sha256(component|proto_ver|libs|non_elf|exports_sha256|headers_sha256)`。
  headers 也算进来是因为**只比导出符号会漏掉“结构体加字段但符号名没变”**这类破坏（公开头是唯一可靠信号）。
  文件固定放在 `<组件目录>/abi.json`：跟着硬链接组合、跟着回滚一起走，不需要额外版本映射表。
- **两道门禁（`E_DEPS` / `E_ABI`）**：`CheckClosure` 只看命中 `own_lib_prefixes` 的 `DT_NEEDED`
  （系统库由 rootfs 负责，缺了进程本来就起不来），可用集合 = release 内所有 `<comp>/lib/*` ∪
  `platform_lib_dirs`；`CheckAbiRequirements` 比对清单 `requires[]` 与设备上 `abi.json` 的 stamp，
  `abi.require_stamp=true` 时“缺 abi.json”也算失败（产线建议开，存量布局先关）；
  `CheckOwnAbiStamp` 防“清单说这是 media-1.2.3，包里其实是另一个构建”。三道都在**切链之前**跑。
- **清单新增字段**：`kind`（`full`/`component`，缺省 `full` → 老清单一个字节都不用改）、
  `component`、`proto_ver`、`abi_stamp`、`requires[]{component,abi_stamp}`；
  严格校验：`kind=component` 缺 `component` → `E_SCHEMA`、组件名含 `..` → `E_SCHEMA`、
  `requires` 缺 `abi_stamp` → `E_SCHEMA`、`requires` 指向自己 → `E_SCHEMA`（永远对不上）。
- **发布侧接线（`install.sh layout` + `--gen-abi-stamp`）**：`evs_upgrade --gen-abi-stamp=<组件目录>`
  `[--headers=…] [--proto-ver=N] [--component=…]` 算戳并写 `abi.json`（stdout 最后一行是戳，过程走 stderr）；
  `layout` 每装完一个组件就调它一次，`component_abi_inputs()` 显式列“哪个头目录进哈希”（**不自动扫 `src/`**：
  扫全仓会让一次无关注释改动就改掉戳）；`proto_ver` 目前统一 0（协议还没有独立版本号字段），
  一旦引入必须与协议改动同一提交里改这一列。
- **修一个真问题**：`PromoteComponentStaged` 原实现先 `rename` 消耗暂存区、**之后**才校验 previous 里
  其余组件是否齐全，失败回退时暂存内容已找不回来（现场表现：同一个包重试一次反而报“暂存目录不存在”）。
  已把全部前置条件（组件名/版本号/是否在 `components` 列表/暂存区存在/previous 及其余组件是否齐全）
  前移到动盘之前 → BUG_CASES §2.31 / INTERVIEW §4.37。
- **修第二个真问题（B32，远程命令通道）**：为回答"从远程通信怎么升级"，用真 MQTT 命令跑了一遍
  `cmd/#` 通道，撞出 `check` 完成后 `phase` 停在 `CHECKING`、`Busy()` 据此把后续命令全拒
  （含本该执行的 `apply`，云端只收到 `E_BUSY` 与一条 `progress`、没有终态；`phase` 还落盘，
  重启不愈）。`DoCheck` 只写 `from`/`to` 不收尾，而命令 `check` 是**无副作用**动作（不下载/不停服/不切链）
  —— "阶段"与"在飞动作"被同一段代码复用、收尾责任没定义。修法只动 `HandleCommand`：
  ① `check` 发现新版本补发 `evt/done`（"已是最新"分支在 `DoCheck` 内已发过，不能重复）；
  ② `check`/`download` 结束后 `phase` 收回 `kIdle` 并落盘 → BUG_CASES §2.32 / INTERVIEW §4.38 /
  TESTLOG §5.53；手工命令清单 → `docs/ops/COMMANDS.md` §12.6。
- **验证**：T7 **247 项全 PASS**（+76 = 第 10–13 段：ELF 解析 / ABI 戳 / 组合式 release / 两道门禁）、
  T8 **17/17**、T9 **ALL PASS**、全量构建 RC=0 无 warning；`--gen-abi-stamp` 确定性（同参数同戳、
  改 `proto_ver` 变戳、目录不存在 `rc=2`）；`layout` 三个组件各出 `abi.json`（media 8 / comm 2 /
  upgrade 3 个 `.so`，`non_elf=0`），总计 61 MB。
- **边界**：仍未入库。板端真机单组件升级全流程、`require_stamp=true` 在存量布局上的迁移、
  跨机（x86 发布机 ↔ aarch64 板端）戳一致性都**未实测**；掉电轮转恢复未做。
- 细节与断言清单 → TESTLOG §5.52；部署形态那一半 → 上一条（M0–M2）。
### 2026-12-04 · 升级包样例与一键演练（`src/upgrade/examples/`，已入库 `3cd5f4b`）

要回答的问题不是"代码写得对不对"，而是**"换个人、换台机器，能不能自己造包并升一遍"**。
以前这条路只存在于临时脚本里（造包命令、`manifest.json` 字段、签名口径、沙箱配置全靠口述），
一旦离开这台机器就复现不了。收进 `src/upgrade/examples/` 两个入口：

- **`build_packages.sh`**：不自己重算库闭包，而是**调 `scripts/deploy/install.sh layout`**
  到一个临时 `install_root`，再按 target 打 tar —— 发布侧和部署侧用同一段 `lib_closure()` 与
  同一个 `--gen-abi-stamp`，否则两边各算一套、迟早对不上（这类不一致第一现场极难看出来）。
  同一个 release 出**四份包**：`full` + `media`/`comm`/`upgrade` 各一份；
  **每个 target 独占一个目录**，因为设备侧包名写死 `evs-app-<version>-<hw>.tar.gz`
  （`DoDownload` 的默认规则），四份放一起会互相覆盖。
  清单与签名：`tools/manifest.py` 逐文件 `sha256`+`mode` 生成 `files[]`（白名单口径，
  多一个没声明的文件就是 `E_SCHEMA`），`tools/requires.py` 给组件包写 `requires[]`
  = 另外两个组件的 `abi_stamp`；签名用 `openssl pkeyutl -sign -rawin` 对**原始字节**签，
  签完立刻用公钥验回来（与设备侧 `verifier` 同一条密码学路径）。
- **`run_upgrade.sh`**：`full` / `single <组件>` / `check` / `rollback` / `status`，
  三种模式 —— `sandbox`（默认）、`mqtt`、`real`。
  **`sandbox` 是重点**：造隔离的 `install_root`/`data_root`（都在 `examples/payloads/sandbox/`），
  `systemctl_bin` 换 `/bin/true`、`base_url` 用 `file://`、`comm.protocol=none`
  → 不要 root、不碰本机服务，但**下载/验签/解包/逐文件校验/晋升/硬链接组合/切链/回滚全是真跑**。
  沙箱基线（`--baseline`，默认 `0.9.0`）用 `install.sh layout` 现铺一份，与新包同源 → ABI 戳一致，
  这样单组件升级的 `requires` 门禁是**真在比对**，不会靠"缺 `abi.json` 就跳过"混过去（日志实测
  `requires 2 条已比对`）。
  `mqtt` 模式本机 `python3 -m http.server` 发包装 + `mosquitto_pub/sub` 发命令收事件；
  顺手踩到一个真坑：板端 `mosquitto_*` 在 `install/<平台>/bin`、动态库在 `../lib` 不在
  ld 缓存里 → 必须自带 `LD_LIBRARY_PATH`，否则 `libmosquitto.so.1: cannot open shared object file`。
- **诚实边界（脚本里写死，不假装）**：沙箱没有真视频流 → 健康检查必然失败 → 自动回滚；
  脚本把这个终态当"按预期拦截"（数据面已跑通）并 `rc=0`，要 `COMMITTED` 只能真机 + 真流。
- **补一次体验层缺陷（用户实跑反馈）**：第一次跑直接报"缺 `out/bin/evs_upgrade`"。
  这不是 bug 而是 `out/` 在 `.gitignore` 里（构建产物），但**示例脚本的第一屏就卡在环境上**
  等于把成本转给使用者 → 两个脚本先改成缺产物时自己补编
  （`make media comm upgrade` / `make upgrade`，日志 `payloads/build.log`，`--no-build` 可关），
  并且**只编 target、不动 CMakeCache 的 `EVS_PROCESS`**（否则会把用户
  `make proc PROC=media` 的选择悄悄改回 all）。实测重编出的三个二进制与原产物
  **sha256 逐字节一致**，增量构建 10.5 s。
- **又把默认翻回去了（同一天，用户第二次反馈）**：自动补编有三个副作用 ——
  ① `run_upgrade.sh status`（只看状态）也会触发构建，命令语义被偷偷放大；
  ② `--mode mqtt` 根本用不到本机二进制（命令发给设备、设备自己执行），却仍被拦；
  ③ 脚本该只做它名字说的事。现在 `NO_BUILD=1` 默认，缺产物只 `die` + 打印该敲的 `make`，
  `--build` 才补编；调用点改成 `[ "$MODE" = "mqtt" ] || ensure_upgrade_bin`。
  TESTLOG §5.56（推翻 §5.55 的默认，旧记录保留）。
- 验证 → TESTLOG §5.54 / §5.56；用法/结构/限制 → `src/upgrade/examples/README.md`，
  原理一节 → `src/upgrade/README.md` §7.8。
### 2026-12-04 · `examples/mqtt_upgrade.sh`：把"远程升级"收成一个纯 MQTT 客户端脚本（已入库 `3cd5f4b`）

用户第三次反馈把需求说清了：**"我想要一个脚本，直接当 MQTT 客户端，向 upgrade 发升级数据"**，
不要造包、不要沙箱、不要本机二进制。原来 `run_upgrade.sh --mode mqtt` 虽然能做，
但造包 / 沙箱 / 真机 / 发布包装全挤在一个入口里，前置与语义都太重。

- **`examples/mqtt_upgrade.sh`**：`--broker HOST:PORT [--action check|download|apply|rollback]`
  `[--url URL] [--serve DIR] [--wait N] [--force] [--reason …]`。
  先 `mosquitto_sub -t evs/v1/upgrade/evt/#`、再 `mosquitto_pub -t evs/v1/upgrade/cmd/<action>`
  `{"action","url","reason","force"}`（字段名与 `Session::OnFrame` 的解析逐字对齐），
  逐行打 `phase` / `percent` / 终态，收 `evt/done|failed` 就退。
  退出码 `0/2/3/1` = done / failed / 超时 / 用法·环境错。
- **说清一件事**：包体不走 MQTT（几十 MB，协议里没这个设计）。MQTT 只传命令与事件，
  tar.gz 由设备按 http(s) 自己下 —— 要么设备 `source.base_url` 指对，
  要么 `--url` 显式覆盖包地址（清单/签名永远按 `base_url` 取，命令里的 `url` 只覆盖包）。
  `--serve DIR` 顺手起 `python3 -m http.server` 把包发出去，省得再开一个终端。
- **rollback 的终态语义**：设备对主动 rollback 上报的是 `failed + rolled_back=true + code 空`
  （语义是"这次升级尝试失败、已回滚"）。对 `--action rollback`，回滚做完就是用户要的结果，
  脚本认成成功（`rc=0`），否则 CLI 永远只能拿到 `2`。
- **过程中两个"自己错却表现为成功"**：① 插入落点差一行 → serve 分支收尾 `fi` 跑到第 3 段之后，
  不带 `--serve` 时整段发命令/等事件被 `if` 吞掉、脚本静默 `rc=0`（靠 `bash -x` 定位）；
  ② 事件叶片用 `${line##*/}` 取最后一个 `/` 之后，被 payload 里 `http://…/manifest.json` 打断，
  `case` 全不匹配 → 失败事件识别不到、本该 `rc=2` 拖成超时 `rc=3`。改 `topic="${line%% *}"; leaf="${topic##*/}"`。
  → INTERVIEW §4.39 / TESTLOG §5.57。

### 2026-12-04 · 下载层四处硬化：真实进度 / 不留孤儿 curl / `.part` 毒化与 Range 不支持自愈（已入库 `3cd5f4b`）

起点是用户问「`fork/exec` 调 curl 这套下载设计靠谱吗」。逐项核对后：传输层机制是齐的
（`.part` + `rename` 原子、`-C -` 续传、size+sha256 独立校验、curl 退出码分类），
但有**三处短板**，而且都不是"再加一层防护"能解决的，得改机制。

- **进度**（原先恒 0）：`curl -sS` 关掉输出 + `waitpid(pid,&st,0)` 阻塞 = 没有任何观测点。
  新增 `ProgressFn(done_bytes)`；`RunCurl` 用 `waitpid(WNOHANG)` + 200 ms 轮询
  `stat(.part).st_size` 回调，成功后再补报一次最终大小（19 MB 本地下载几十毫秒，采样抓不到中间态）。
  `DoDownload` 换算百分比：**两级节流**（Fetcher 采样 200 ms + 只在百分比真变时发）、
  **上限 99**（100 留给校验通过之后），重下时归 0（0 由 `EnterPhase(kDownloading,0)` 发）。
  **不解析 curl 的 `--progress-bar`**：终端控制序列、格式随版本漂，且会破坏
  "`fork/exec` 不解析子进程输出"这条既有约束；盘上大小才是事实。只覆盖 http(s)，
  file:// 是内存 64 KB 循环拷贝、不回调（不让同一份代码有两种时序）。
- **孤儿 curl**（原先父进程被 `kill` 后 curl 继续下完）：`fork` 后 `execvp` 前
  `prctl(PR_SET_PDEATHSIG, SIGKILL)`。`.part` 停在原地当续传点（半成品本来就是合法状态）。
- **`.part` 毒化自愈**（原先永久 `E_HASH`）：根因是 `-C -` 只按**偏移**续、不校验"配不配这个远端包"，
  而校验失败不删 `.part` → 自持的永久失败。`DoDownload` 改成「下载+校验」最多两轮循环，
  size/sha256 不符 → 删包 + 删 `.part` → 整包重下（**只允许一次**，避免放大流量）。
- **Range 不支持自愈**（原先永久 `E_NET` + 裸「curl 退出码 33」）：`FetchHttpOnce` 遇 33 且
  `.part` 在 → 打印原因、删 `.part`、递归一次全量下载（`allow_range_restart=false` 防无限递归）；
  `MapCurlExit` 补 `case 33` 文案。
- **接口**：`FetchToFile` / `FetchLocationToFile` 的 progress 参数带默认值 → 老调用点一字不改
  （T7 的 `TestFetcher` 零改动）。

验收（TESTLOG §5.58）：`make upgrade` rc=0 零 warning；file:// 回归 rc=0 且 percent 只有 `0/100`；
http 限速下 `0 5 10 … 99`、0 只发一次；毒化 `.part` 首条 `percent:39`（真在续传）→ 丢弃重下 → 通过；
`kill -9` 后 curl 归零、`.part` 停在 851,968 B；Range 不支持场景 **rc=2 → rc=0**；T7 **247 项全 PASS / 0 失败**。
原理 → BUG_CASES §2.33 / INTERVIEW §4.40；模块说明 → `src/upgrade/README.md` §7.9。

- **MQTT 端到端实测（同日补）**：按真实通道（broker 常驻 + `evs_upgrade` 常驻 + `mqtt_upgrade.sh`）
  跑 `check` / `download` / `apply`，暴露 `download` 只打本地日志、**不发 `evt/done`** →
  远程脚本等满 900 s 后 `rc=3`（设备侧日志却写着「命令 download 完成」）。
  修：`upgrade_service.cpp::OnFrame` 的 `download` 分支，`DoDownload` 成功后补
  `PublishDone(false, …)` + `AppendAudit("download","done")`；三条边界（失败由 `Fail()` 发、
  已是最新由 `DoCheck` 发、`apply` 不走这里）见 BUG_CASES §2.34。
  复测：`download` `rc=0`（`✅ 已下载并校验`）、`apply` 走完
  `staging 100% → activating → health_checking → rolling_back` 并 `E_HEALTH` 自动回滚（沙箱无真视频流，按设计）。
  原理 → BUG_CASES §2.34 / INTERVIEW §4.41；证据与「T7 不覆盖 MQTT 通道」这个盲区 → TESTLOG §5.59。

## 2026-12-04 · 每个进程一个版本号：组件版本进 `abi.json`/`version.json`/manifest，设备侧按它判重

**起因**：整包版本带构建戳（`1.00.00.20261204.201616`），天生「总是比设备上那个大」，
于是**判不出「media 根本没改」**——只改一个组件的包每次重发，设备都要白下一次 8.4 MB、
白停一次服务、白切一次链。

**做了什么**

1. **新增 `.versions`（入库）**：一组件一行 `media=1.00.00`，人工维护、**不带构建戳**；
   `make package COMP_VERSIONS="…"` 覆盖并写回（与 `.version` 同构）。
2. **三处落地**（都跟着组件目录走，硬链接组合 / 回滚时自动跟随）：
   - `<comp>/abi.json` 新增 `version`（**不进 stamp 哈希**——戳答的是「导出了什么」，
     版本答的是「叫什么」；算进哈希会出现「改版本号 → ABI 门禁说 media 不匹配」）；
   - `<comp>/version.json` 的 `version` 改成组件版本，新增 `release` = 整包版本；
   - 组件 `manifest.json` 新增 `component_version`（3~5 段纯数字，非法 `E_SCHEMA`），
     `full` 包带 `components{}`。
3. **设备侧判重**（`manifest.cpp::CheckManifest`）：单组件包先比组件版本，
   **位置在整包 `cmp` 之前**（否则单组件包永远走不到：它的整包版本永远更大）。
   `==` → `E_DOWNGRADE`+「组件版本未变」→ 上层幂等收尾（`evt/done result=up-to-date`），
   不下载不切链；`<` → 拒绝组件降级。读不到（老包 `abi.json` 无 `version`）→ 跳过判重。
   ★ `slot_manager::ReadComponentVersion` **刻意不回退读 `version.json`**：老包里那是整包版本
   （带戳），拿来比会把正常升级误判成「组件降级」而拒装。
4. **`--status` 新增** `component_versions: media=1.00.00 comm=1.00.00 upgrade=1.00.01（release …）`，
   老包显示 `unknown`。
5. **顺带修 B36**：判重收尾的 `evt/done` 曾报 `from=0.9.0/to=0.9.0`（设备实际在 201001）——
   `PublishDone/PublishProgress` 直接读 `state_.from/to`，而 `state_` 是从磁盘恢复的
   **上一次会话残值**。改成 `DoCheck` 进 `CHECKING` **之前**校正成真实 `current` 并清空 `to`。
   原理 → BUG_CASES §2.36 / INTERVIEW §4.42。

**验证**：T7 **264 PASS / 0 FAIL**（+17）；`make package ONLY=media` 三处落地均正确；
组件版本相同 → 判重命中（`duration_ms=18`、零下载、不切链）；
组件版本 +1 → 正常下载 8.4 MB → 切链 → `E_HEALTH` 自动回滚。证据 → TESTLOG §5.60。

**★ 同日补两个「只打一个组件」时的静默缺口**（BUG_CASES §2.37 / INTERVIEW §4.43）：
`COMP_VERSIONS` 是**增量**语义（只写要改的那个），但 ① `Makefile::package` 写回用 `>` **全量覆盖**
→ 只升 media 会把 `comm`/`upgrade` 两行从 `.versions` 里删掉；② `build_packages.sh` 把「命令行没
提到」当「没有版本」→ 那两个组件的 `component_version` 在包里静默缺失 → 设备侧判重从「18 ms
up-to-date」悄悄退回「每次都重下 8.4 MB」，而打包 rc=0、包大小不变、构建链路零告警。
修法：写回改 **awk 合并**（已存在的键改值、未提到的保留、新键追加，临时文件 + `mv`）；
打包脚本对未提到的组件**按 `.versions` 补齐**并打一行日志。证据 → TESTLOG §5.61。

**★ 同日改：构建戳从「打包时现算」改为「编译时生成」**（用户 2026-12-04 明确要求：*"我需要是每次编译变化，
因为我可能一个稳定版本多次打包，而没有编译"*）。原实现 `BUILD_STAMP := $(shell date)` 在 `make package` 那一刻
取值 → 同一份二进制每打包一次就换一个版本号 → 「稳定版本反复打包」造出 N 个 `1.00.00.<不同戳>`，
设备侧判重全废。现在：`stamp` target 比较 `out/bin/evs_*` / `out/lib/lib*.so` 的 mtime 与 `.build_stamp`，
**只有产物真的更新了才换戳**；`build` / `media` / `comm` / `upgrade` / `proc` 编完各调一次；
`package` 改成 `package: build`（增量）并读戳。实测：同一二进制连打两次 → 都是 `1.00.00.20261204.210618`；
`touch` 一个源文件重编 → `20261204.210908` → 包名随之变。要「只改配置也出新版本」就 `VERSION=1.00.01`。
`.build_stamp` 进 `.gitignore`（本机状态）。证据 → TESTLOG §5.62。

### 2026-12-05 · AI 检测节点（`module_ai`）选型与设计稿：RKNN + YOLOv8n + 链内异步抽帧

**背景**：用户要给媒体进程加「匹配识别」节点（需求确认为**通用目标检测**：人/车/安全帽/特定物体 + 定位框），要求「快速集成 + 效果好」，先出方案、不动代码。

**产出**：`docs/design/DESIGN_AI.md`（设计文档第七篇，状态 = **规划（未落地）**）：

1. **选型**：RKNN + YOLOv8n（COCO 预训练）先跑通，自定义类（安全帽等）并行准备数据集；明确**不引 OpenCV/NCNN**——官方 demo 的 `postprocess.cc` 用了 `cv::Mat`，只借推理与解码思路，不拷代码（否则违反「不引入 `install/` 没有的库」）。
2. **四种集成形态比选**（同步串联 / **链内异步** / 旁路订阅 / 独立进程），判据 = 主链增量 + 检测延迟 + 崩溃影响 + 改造量；结论 **B（P1 就做）→ C（P4，需 builder 支持扇出）**，A 被数字否决（单次 20–27 ms vs 30 fps 的 33 ms 帧间隔）。
3. **耗时实测**（仓库外探针 `/tmp`，本轮唯一"运行"的东西）：RGA `1080p NV12 → RGB888 640×640` = **avg 1.734 ms**（MPP DRM fd 直通，300 次均值）、`720p → 640` = **1.008 ms**；后处理 fp32 80 类全扫 1.489 ms → **int8 直读 + `class_filter` 0.095 ms（15.7×）**。**NPU 推理本身未实测**（缺 `rknn_api.h` 与模型），文中标为基准值并列入 P0 必测项。
4. **落地路径 P0–P4**（取证 / 骨架透传 / 推理 / 画框+上报 / 硬化，合计 5–7 人日）+ 文件级清单（`module_ai` 六个文件）+ `config/ai.json` 形状 + `report.detect` 报文 + 验收阈值 + 5 个版本坑 + 回滚方式。

**边界**：`src/pipeline/module_ai/`、`cmake/FindRKNN.cmake`、`BUILD_AI_RKNN`、`config/ai.json` **全部尚未创建**；`config/node.json` / CMake / C++ **零改动**。文档义务按 §2.10 判 **L-B** → 本 WORKLOG 一条 + `docs/design/README.md` 索引一行 + HANDOFF §1.9 一行；模块 `README.md` 随 P1 落地时补。

**环境事实（本轮复核）**：`librknnrt version: 2.3.0 (c949ad889d@2024-11-07)`；`/usr/lib/librknn_api.so` 在；**`rknn_api.h` 缺失**（P0 唯一外部依赖）；`rga_api version 1.9.1_[4]`、`imcheckHeader = Run successfully`；`FrameMemIsMpp = 1`（DRM 缓冲可用）。证据 → TESTLOG §5.63。

### 2026-12-05 · P0 取证完成：RKNN 2.3.0 跑通 yolov8n，NPU 实测 18.03 ms，RGA3 不能做 -128

**背景**：`DESIGN_AI.md` §7 的 P0 有 5 项验收（SDK 版本 / 模型 IO 与量化 / 输出 shape / 单帧耗时 / RGA→`rknn_create_mem` 零拷贝）。上一条 WORKLOG 记录时这五项全是空的，本轮全部填成实测值。

**取到的两件外部依赖**（探针在仓库外 `/tmp/rknn_p0/`；**头文件与 `.so` 副本已落位 `install/rk3588/{include/rknn,lib}`，见本条末尾「边界」**）：

1. **`rknn_api.h`**：从 `rknn-toolkit2@**v2.3.0**`（不是 master）取，35,551 B / 803 行。
   ⚠️ 关键：master 分支的 `rknn_init_extend` 已被改成含 `user_key` + `rknn_decrypt_key_mem`，**结构体布局变了**；`rknn_input`/`rknn_output` 两版一致。→ 必须锁 tag。
2. **`yolov8n.rknn`**：官方 `rknn_model_zoo` **只发 onnx**（zbox 网盘 `…/examples/yolov8/yolov8n.onnx` = 12,650,184 B，可下；同目录试 `.rknn` 全 404）。最终从 `Qengineering/YoloV8-NPU@main:rk3588/yolov8n.rknn`（**5,683,348 B**）取到，`rknn_init` 通过。
   ⚠️ 操作坑：`raw.githubusercontent.com` 对大文件**卡死在 65,536 B**（两次 180 s 超时），换 `cdn.jsdelivr.net/gh/…` 后 316 KB/s 成功。

**五项验收结果**：

| 验收项 | 结果 |
| --- | --- |
| SDK 版本 | `api_version=2.3.0 (c949ad889d@2024-11-07T11:35:33)`、**`drv_version=0.9.8`** |
| 输入 | `images` `[1,640,640,3]` **NHWC int8** `zp=-128 scale=0.00392157(=1/255)` |
| 输出 | **9 路**（不是 `[1,84,8400]`）：3 尺度 × (box 64ch raw / cls 80ch / sum 1ch)，全 NCHW int8；**DFL 在 CPU**、**sigmoid 已在图内** |
| 单帧耗时 | `rknn_run` **avg 18.031 / min 15.151 / p50 17.058 / p99 26.810 ms**；`rknn_inputs_set(UINT8)` 另 **0.332 ms** |
| 零拷贝 | `rknn_create_mem` → `fd=7`+`virt` 可写、`rknn_set_io_mem ret=0`、`improcess` 直写该 fd `status=1` 且 NPU 输出随输入变化 → **成立** |

**顺带查出的三件反向事实**（都推翻了设计稿里的乐观假设）：

1. **RGA3 不能做 `-128`**：模型要 int8(`zp=-128`)，RGA 出 uint8，差 128。`imquantize()`（`im2d_single.h:264`）在 RK3588 上直接 `status=0`（走 `RGA_BLIT` = RGA2 路径）；`improcess()`+`rga_buffer_t.nn`（`im2d_type.h:303`）**返回成功但静默忽略 offset**。→ API 在 ≠ 芯片支持。
2. **不值得为零拷贝改模型**：`rknn_inputs_set(UINT8)` 只 0.332 ms（单帧 1.8%，8 fps 下 0.26% 单核）。为此维护一份"onnx 前插 `Sub(128)`"的模型不划算 → 定为 **Q6 建议方案**。
3. **多核切分对单帧无收益**（1/2/3 核 = 20.56/22.62/18.49 ms），但**多实例并发真并行**（3 ctx 各绑一核 → 450 帧/3.087 s = **145.8 fps**）→ AI 节点用 1 ctx + 单核掩码即可。

**另记两个 P2 会立刻踩的坑**：`rknn_create_mem` 是 **cacheable**（`rknn_api.h:85` 明文警告），CPU 与设备之间必须 `rknn_mem_sync`（本轮就因缺 sync 误判过一次"RGA 没写进去"）；输出的 `size_with_stride` 远大于 `size`（`[1,1,80,80]` 是 6400 vs 102400），按 `size` 分配会踩内存。

**边界**：所有探针代码都在 `/tmp/rknn_p0/`（`rknn_probe.cpp` / `rga_probe.cpp` / `onnx_io.py`），**仓库内 C++ / CMake / config 零改动**，`src/pipeline/module_ai/` 仍未创建。**唯一落进仓库目录树的是依赖副本**：`install/rk3588/include/rknn/rknn_api.h`（35,551 B，tag v2.3.0）+ `install/rk3588/lib/librknnrt.so`（7,259,064 B，与 `librga.so` 同处）—— `install/` 在 `.gitignore` 内、**不进版本控制**，供 P1 的 `FindRKNN.cmake` 用 `NO_DEFAULT_PATH` 直接找；已验 `-I install/rk3588/include/rknn -L install/rk3588/lib -lrknnrt` + `-Wall -Wextra` **0 warning、运行全通**。文档义务按 §2.10 判 **L-B** → 本 WORKLOG 一条 + `DESIGN_AI.md` 多处回填（§0 C1/C3/C4/C7 + 新增 C8、§2.1、§5.1、§5.5、§5.6、§7、§8 八坑、§11 Q6–Q8、§12）+ TESTLOG §5.65/§4 一行 + `design/README.md` 状态 + 根 `README.md` / `docs/README.md` / `STATUS.md` / `ROADMAP.md` / `history/README.md` 索引同步。证据 → TESTLOG §5.65。

**下一步**：P1 骨架（`module_ai` + `BUILD_AI_RKNN=OFF` + `config/ai.json`，`enable:false`）可开工；P2 的第一件事是 R2 的 RGA 分核验证（`imconfig` 是否按线程生效，P0 未覆盖）。

### 2026-12-05 · 文档收尾：校准点回写 `3cd5f4b` + 停止写死「易变值」+ 推送后状态订正

**背景**：`39d7fc5`（AI P0 取证，16 文件）提交后，`docs/HANDOFF.md` §0 事实卡还写着「工作树**脏** / HEAD = `7ec5320` / 54 项未提交」，而代码校准点也已从 `43383a2` 变成 `3cd5f4b`（`feat(upgrade)` 那笔）。接手的下一个人只要照 §0 看一眼，就会判断错基线 —— 这正是 `.clinerules/00-handoff.md` 开头抱怨过的老毛病（`14c00ab` 曾被写进 11 个 md）第三次复发。

**做了什么**（三笔，全部推 `origin/rk3588`）：

1. `a9f6d3a` **事实订正**：校准点 `43383a2` → `3cd5f4b`（§0 / §1.2 ×2 / 根 README / STATUS 头）；12 处「工作树未入库」→「已入库 `3cd5f4b`」（HANDOFF §1.2 ×3 + 附录 B ×3、design/ROADMAP、design/DESIGN_UPGRADE、design/README、WORKLOG ×3）；附录 B 补 2026-12-05 一行。
2. 推送 2 笔到 `origin/rk3588`。
3. `32af2b4` **推后订正**：推完立刻发现 6 处「本地领先 1 笔纯文档、未推」全部过期，改成「已全部推送、领先 0 笔（实时以 `git log --oneline origin/rk3588..HEAD` 为准）」；同时把 §0 里写死的 `HEAD = <hash>` **全部删掉**。

**这次定下的规矩（比订正本身更重要）**：

- **只写死「代码校准点」**（`3cd5f4b`，只在 `feat`/`fix` 级别变更，寿命以天/周计）。
- **HEAD / 领先笔数 / 工作树脏否 → 一律不写值，只写查询命令**。理由不是"写了容易忘改"，而是**自指失效**：`HEAD = X` 这个字段，在承载它的那个提交被创建的一瞬间，X 就变成了另一个值 —— 逻辑上不可能正确。与编译器的自举问题同构。
- "推送状态"是**外部状态**（远端），本地文件离线自证不了，写死等于缓存一个**没有失效机制**的值。读的时候现算一次（`git rev-list --count origin/rk3588..HEAD`）成本是毫秒级。

**两个工具坑（都已修，值得记）**：

1. 在一条 `run_commands` 里**并行**跑两条 `git` 命令 → 本该分开的两笔提交合成一笔。教训：`git` 是状态机，**永远串行**；只有纯读（`grep` / `sed` / `read_files`）才能并行。
2. `python3 -c "…s.replace('**已入库 `3cd5f4b`**', …)"` 里，**反引号被 bash 命令替换吃掉**（`python3` 收到的是 `` `3cd5f4b` `` 执行结果 = 空串），于是静默写成 `**已入库 **` —— hash 凭空消失，且 grep 查不出来（破坏后的文本看起来仍"正常"）。修法：`cat > x.py <<'PY'`（单引号 heredoc，不做任何替换）+ 脚本里用 `Q = chr(96)` 拼反引号；改完**必须 `grep` 断言残留为 0**，不能靠肉眼看 diff。

**边界**：本轮仓库内改动 **100% 是 `.md`**，`src/` / `cmake/` / `config/` / `CMakeLists.txt` **零改动**，因此无需编译。`install/rk3588/{include/rknn,lib}` 是 `install/` 目录（`.gitignore` 内），`git ls-files install/` 为空。

**下一步**：P1 骨架按 `DESIGN_AI.md` §7 开工。

### 2026-12-06 · AI 检测节点 P1 骨架落地（`module_ai`：纯透传 + RKNN 通路可开可关）

**背景**：`DESIGN_AI.md` §7 把 AI 拆成 P0–P4，P0（取证）已完成（TESTLOG §5.63/§5.64/§5.65），
P1 的定义是「**骨架 + 纯透传**：`make` 产物与现在等价，T3/T5/T8/T9 全绿，4 路 fps/RSS 与基线一致」。

**新增（`src/pipeline/module_ai/`，6 个文件）**

| 文件 | 内容 |
| --- | --- |
| `ai_types.h` | `DetBox` / `AiResult` / `AiRequest` / `AiInputCfg` / `AiDrawCfg` / `AiReportCfg` / `AiConfig`（纯数据，无 rknn / json / 池子依赖） |
| `module_ai.{h,cpp}` | `AiNode` 四生命周期 + `run()`（P1 只有透传分支）+ `ParseConfig()`（18 字段校验，错误串带字段路径）+ `log_config()` |
| `ai_engine.{h,cpp}` | `AiEngine` 进程级单例（pimpl）：`init` 读模型字节 → `rknn_init` → `rknn_query(SDK_VERSION)`，`init/deinit` 引用计数；`submit()` **恒 false**（P2 接推理） |
| `ai_preprocess.{h,cpp}` | `AiPreprocess`（pimpl）：`imcheckHeader` 自检 + `improcess` 一步做 NV12→RGB888 缩放；`EVS_ENABLE_RGA` 未定义时返回 false |
| `ai_postprocess.{h,cpp}` | `FilterAndNms()`：conf + `class_filter` + **按类** IoU-NMS + 截断 `max_det`（纯 C++14，可单测） |
| `README.md` | 模块文档（状态 / 配置表 / P1 做了没做 / 所有权 / 构建 / 验证 / 5 条必读坑） |

**四处接入点**（DESIGN_AI §4.4 的原文口径）

1. `node_factory.cpp`：`#include "module_ai.h"` + `CreateAi()` + `register_type("ai", &CreateAi)`；
2. `src/pipeline/CMakeLists.txt`：4 个 `.cpp` 进 `target_sources`、`module_ai` 进 include；
   `if(TARGET_PLATFORM STREQUAL "rk3588" AND BUILD_AI_RKNN)` → `find_package(RKNN REQUIRED)` +
   **PRIVATE** 链接 + `EVS_ENABLE_RKNN=1`（与 `librga` / MPP 同一条"别泄漏到 evs_comm"的纪律）；
3. 顶层 `CMakeLists.txt`：`option(BUILD_AI_RKNN "…" OFF)`（默认 OFF = 产物等价，一条开关回滚）；
4. `config/node.json`：ch0 的 `vpss` 与 `osd` 之间插 `{"type":"ai","name":"ai","config":{"include":"ai.json"}}`
   + 新增 `config/ai.json`（`enable=false`）。

**顺手修正的一处陈旧断言**：`scripts/tests/t5_builder.cpp` 的 E10 写死「ch1~ch3 各 3 节点」，
而 ch1 从 2026-12-02 起就有 `osd`（4 节点）—— `test_builder` 不在默认构建里
（`src/main/CMakeLists.txt` 的 `add_subdirectory(test)` 是注释），所以这条断言**红了两周没人发现**。
本轮改成真实形状（ch0=7 含 ai、ch1=4 含 osd），并把 E11 的判定扩成 `vpss0→ai0→osd0→rtsp0`。

**边界（P1 明确没做）**：推理（`rknn_run`）、抽帧、取源帧 fd、DFL 解码、画框、`"ai"` 槽位、
`report.detect` 上报、参数热更 —— 见模块 README §3 的表；`run()` 里只留了 4 步注释形状。

**验收**：`make` 全量 0 warning；T3 116 PASS / T8 17 PASS / T9 256 PASS / T5（临时打开）65 PASS 0 FAIL；
4 路冒烟 ch0 29.70–29.91 fps、ch1~3 23.82–24.09 fps、RSS 116.7 MB（无 ai 节点对照 121.5 MB）、
线程 28（对照 27，+1 = AiNode 线程）、退出 `FreeMem: 释放 50 块 / 100 个槽位`；
`BUILD_AI_RKNN=ON` 在 `/tmp` 构建通过，`libpipeline_api.so` 正确 `DT_NEEDED librknnrt.so`，
模型装载失败时按 §6.4 降级透传、视频照常。证据 TESTLOG §5.66。

### 2026-12-06 · AI 检测节点 P2：推理打通（RGA → `rknn_run` → DFL 解码 → `"ai"` 槽位）

**背景**：P1 只做到"骨架 + 纯透传"（WORKLOG 上一节），`submit()` 恒 false、`AiEngine::init` 的成功路径
从没跑过（板端没有 v2.3.0 转出的模型）。P2 的定义（DESIGN_AI §7）是「RGA 预处理 + `rknn_run` +
解码/NMS + 槽位 + `NodeProfiler`」，且 §5.4 明确要求 **RGA 放推理线程**（硬化版），不许留在主链。

**开工前先补的三件取证**（都在仓库外 `/tmp/p2_ai/`，不入库）

1. **模型回来**：`Qengineering/YoloV8-NPU@main:rk3588/yolov8n.rknn` 走 `cdn.jsdelivr.net`
   （`raw.githubusercontent` 对大文件仍会卡）→ 5,683,348 B、md5 `83a34f14…`。
   板端 `/opt/edgevision` 与 `/data/edgevision` 都是 root 所有，落 `install/rk3588/model/`（`.gitignore` 内）。
2. **解码公式**：`ai_pipe_probe` 用 bus.jpg 转的 1920×1080 NV12 走完整链 → `kept=5`，
   `4×person(0.85~0.89) + 1×bus(0.86)`，与画面完全对得上 ⇒「9 路按通道数+H/W 配对」「DFL 4×16」
   「sum 通道快速筛」三件事成立（这三件**不能靠猜**：猜错就是系统性框偏移）。
3. **RGA 分核**（DESIGN_AI §5.6 R2，P0 没覆盖）：4 线程 × 300 次 → 不设核 **5873 job/s**、
   混合（2+2）1240、强制单核 653 ⇒ `imconfig` **线程级生效**，但强制单核慢 9 倍 →
   **决定不调 `imconfig`**（AI 占空比只有 1.4%，没有隔离需求）。这条把设计稿里的"待验证项"关掉了。

**代码（5 个文件，全部在 `src/pipeline/module_ai/`）**

| 文件 | 改了什么 |
| --- | --- |
| `ai_types.h` | 新增 `AiFrameRef{handle, user, release}`：池块的"保活 + 归还"凭据（幂等 `Release()`）；`AiRequest` 带上它 |
| `ai_preprocess.{h,cpp}` | `nv12_to_rgb888` 加落笔矩形（letterbox）+ **`wstride` 语义改成像素**（`dst_stride < dst_w*3` 那个闸门一并改） |
| `ai_postprocess.{h,cpp}` | 新增 `AiTensorView` / `AiGrid` / `AiDecodeGeom` / `DecodeYolov8()`：sum 快速筛 → 类别白名单取最大 → DFL softmax 加权 → 反 letterbox（x/y 两套 scale）→ `FilterAndNms` |
| `ai_engine.{h,cpp}` | `init`：查 IO 属性 → 9 路配成 3 尺度（`stride = in_w / grid_w`）→ `rknn_create_mem` 建输入 dma-buf 并预填 114 边条 + `SYNC_TO_DEVICE` → 起推理线程；`submit`：深度 1 覆盖式（覆盖时立刻归还旧块 + `dropped++`）；`deinit`：先停线程（pending 全部归还）再 `destroy_mem` / `rknn_destroy`；推理线程：RGA → **立刻 `frame.Release()`** → `mem_sync(FROM_DEVICE)` → `inputs_set(UINT8)` → `run` → `outputs_get(int8)` → 解码 → `outputs_release` → `latest[ch]` |
| `module_ai.{h,cpp}` | `run()`：抽帧（`interval - interval/10` 容差）→ `submit(AiRequest{fd, AiFrameRef}`) → `latest()` 挂 `"ai"` 槽位 → `push_input_pipe`；`submit` 成功那一路**不再 release**（所有权转移）；接 `NodeProfiler`（`ai0` 段） |

**踩到并修掉的一个真 bug**：所有「NV12(fd) → RGB888(fd)」都 `RGA_BLIT fail: Invalid argument`，
`improcess` 只给 `IM_STATUS_FAILED`。`dmesg` 里才看到 `Only get buffer 1228800 byte …,
but current image required 3686400 byte / memory param: w = 1920, h = 640, f = RGB888` ——
**`wstride` 要像素、不能给字节**（驱动自己乘 3）。原理与复用手法见 `BUG_CASES` §2.40、`INTERVIEW` §4.48。

**验收**：OFF/ON 两种构建 0 warning；T3 116 / T8 17 / T9 256 / T5 65 全绿；120 s soak
`infer=15.9~17.3 ms`、`det=1~3`、`out=get/release 840/840`、`rga_fail=0 run_fail=0 dropped=0`；
主链 `ai0=3~12 μs`；ch0 29.7~30.6 fps、ch1~3 23.82~24.09；线程 29；退出 `FreeMem 50 块 / 150 槽位`。
证据 TESTLOG §5.67；模块文档 `src/pipeline/module_ai/README.md` §3/§4/§6 已同步。

**遗留（写进 README §6，不当通过）**：抽帧实际 7.5 fps（帧栅格量化）、多路 AI 未压测、
推理线程无 crash 隔离、模型是社区转换版（上线前自己重转）。P3 = 画框 + `report.detect`。

### 2026-12-06 · AI 检测节点：四路压测 + 故障隔离（异常兜底 / 熔断 / 看门狗）

**范围**：P2 留下的两项（README §6 限制 2 / 3）—— 多路 AI 压测、推理线程 crash 隔离。

**压测方法**：用配置副本 `/tmp/ai4cfg/`（`config/` 的拷贝 + ch1~3 的 `nodes[]` 也插 `ai`、
`enable=true`、`model` 指 `install/rk3588/model/` 副本、`class_filter=[]`），**不动仓库里的
`config/node.json`**（它仍是 ch0 单路 + `enable=false`）。

**第一次压测就抓到一个真 bug（B41）**：ch1~3（1024×576）每帧 `nv12_to_rgb888: 参数越界`，
120 s 只有 ch0 在推理（`run=880`、`rga_fail=2846`），而视频完全正常。根因：
`ai_preprocess.cpp` 的闸门写 `dst_h > src_h`，拿 **640×640 画布**去比 **576** 的源高，
可 letterbox 真正落笔的只有 640×360。修法 = 只校验落笔矩形（正偶数 + 落在画布内），
不再跟源尺寸比大小（档案 `BUG_CASES` §2.41 / `INTERVIEW` §4.49）。

**隔离（全在 `ai_engine.{h,cpp}`；原理 `INTERVIEW` §4.50）**

| 层 | 代码位置 | 行为 |
| --- | --- | --- |
| ① 异常兜底 | `WorkerMain()` 的 `try/catch(...)` | 本帧丢弃 + `fail_exc`；池块靠幂等 `AiFrameRef::Release()` 归还 |
| ② 熔断 | `Impl::OnFrameFail()` / `OnFrameOk()` | **连续** 50 帧失败 → `degraded`、清 pending（还块）与 latest、`submit()` 恒 false；**发布点加 `if (!degraded)`**（挡住看门狗放弃的线程"晚到成功"） |
| ③ 看门狗 | `submit()` 查 `busy_since_us` → `TripHang()` | 单帧 >3 s 判卡死 → `detach`（不能 join，join 会冻住媒体线程）+ 熔断；**ctx 有意不销毁**（避免 UAF），`deinit` 打一行说明 |

`module_ai.cpp` 的"引擎拒绝提交"日志现在区分「已熔断」与「未就绪」；
新增测试钩子 `EVS_AI_FAULT=rga|run|hang:<ms>`（`init()` 读一次 `getenv`，默认不设 ⇒ 生产行为不变）。

**验收**：OFF/ON 构建 0 warning；T3 116 / T8 17 / T9 256 / **T5 65**（临时打开
`add_subdirectory(test)` → `/tmp/evs-t5b` 构建 `test_builder`，跑完 `git checkout` 还原，
`git status` 该文件为空）全绿；默认配置（`enable=false`）15 s 冒烟**零 `[ai]` 行**、
fps 29.82 / 23.81 / 23.70 / 23.67、退出 50 块 / 100 槽位（= P1 基线）。
四路 120 s：`run=3760`、每路 `infer=15.3~18.5 ms`、`det=0~2`、`dropped=0`、`out=3760/3760`、
`rga_fail=0 run_fail=0`、fps 不掉（ch0 29.48~30.60 / ch1~3 23.82~24.09）、线程 32、
RSS 169.4 MB、AI 线程 `nice=10` 占 10% 单核。三种注入：熔断在第 **50** 帧触发、
看门狗在 **3007 ms** 触发、退出账 `50 块 / 100 槽位` 且 `[main] FreeMem 完成，进程正常退出`。
证据 TESTLOG §5.68；模块 README §6.1 / §6.2 / §7 已同步。

### 2026-12-06 · AI 检测节点 P3：画框（Y 平面）+ `report.detect` 上报（走已有 report 通道）

**画框**（`module_ai.{h,cpp}`，M1 口径 = DESIGN_AI §6.1）

* `AiNode::DrawBoxes(fb, boxes, thickness, y_value)`：只写 NV12 的 **Y 平面**（`data[0]` +
  `stride[0]`，与 OsdNode 的 PiP CPU 路径同一手法），上下边整行 `memset`、左右边逐行 2×tk 字节；
  越界按帧裁剪、整框在帧外直接跳过、线宽夹到 `[1,20]` 且不超过框宽/高的一半（否则小框糊成实心）。
* 颜色：`RgbToY()`（BT.601 全范围），纯绿 (0,255,0) → **149**；U/V 不动 ⇒ 框是"同色偏亮的线"，
  不需要第二条 RGA 通路，也不需要 CPU 存 RGB。**这是 M1 的全部代价**：20 个框 ≈ 2.4 万字节。
* 画在**当前帧**（抽掉的帧也画），用 `AiEngine::latest(ch)` 的最新结果 ⇒ 框不会随 target_fps 闪。
  实测整节点 `ai0` 段 **0.042 ms/帧**（P2 时 4~26 μs）。

**上报**（三段式，任何一段跳过都会踩 comm/README §5 的硬约束）

1. `media.json` 的 `reports[]` 加 `0x01A6 kReportDetect`（suffix `detect`、qos 0、retain 0）→
   跑 `scripts/protocol/gen_protocol.py` 重新生成 `media_protocol_gen.{h,cpp}`（`--check` 绿）。
2. 节点侧：`AiReport` 结构（`ai_types.h`）+ **有界队列 32 条**（满了丢最旧并计数）+
   `min_interval_ms` 下限 + `only_on_change`（签名 = 框数量 + 类别序列；**不含坐标**，
   否则每帧抖 1~2 px 就退化成 always）。`drain_reports()` 只许媒体主循环调。
3. 发布侧：`CommBase::SendTo(topic, data, size, qos, retain)`（新增）+ `MqttComm::DoSendTo`
   实现（`DoSend` 改为委托给它，保证两条路校验/QoS 解析一致；**发布主题禁用 `#`/`+`**）；
   `MediaCommandBridge::publish_reports()` 在主循环 `drain()` 里把结果编码成
   `{"v","component","action","ts","msg":{"ch","w","h","frame_ts","infer_ms","dropped","boxes"}}`
   并用 `ReportSpec` 的 qos/retain 发到 `evs/v1/media/report/detect`。
   通道不可用 → 只计数丢弃 + 一条日志，视频链路零影响。

**踩到并当场修掉的一处口径错**：信封 `ts` 一开始用了 `NowMs()`（`steady_clock`，开机毫秒
≈ 6.6e6），而 `msg.frame_ts` 是帧采集时间（epoch ms ≈ 1.79e12）—— 同一条报文里两个时间基准
差三个数量级，下游算不了延迟。改法：新增 `NowEpochMs()`（`system_clock`）只给信封 `ts` 用，
`NowMs()` 继续只做进程内超时/退避比较（原理见 INTERVIEW §4.51）。

**验收**：OFF/ON 构建 0 warning；像素探针 `/tmp/p3_draw_probe.cpp` **17/17 PASS**；
A/B 两组（`draw.enable` on/off，同一个二进制）：on 组 `[ai0] draw=39/439 帧`、off 组 `draw=0 帧`；
把 draw 临时改成 `thickness=20 / 白` 后 ffmpeg 抓 RTSP 帧，在**上报框坐标处**看到 **20 行连续亮块**
（x≈338 长 955 / x=1273 长 397，对应上报 `x=323,w=972` / `x=1252,w=421`）→ 框确实经 push 编进了流；
`mosquitto_sub -t 'evs/v1/media/report/detect'` 16 s 收 **36 条**（23 条带框），字段/结构断言
**0 失败**、`ts` 与 `frame_ts` 同为 epoch ms；fps 不掉（ch0 **29.63** / ch1~3 **23.83~23.99**）；
退出账 `FreeMem 50 块 / 150 槽位` + `[main] FreeMem 完成，进程正常退出`；回归
T2 ALL PASS / T3 116 / T5 65 / T6 全 PASS（带 broker）/ T8 17 / T9 ALL PASS；默认配置（`enable=false`）
16 s 冒烟只有启动/停止 3 行 `[ai0]`，无运行期 AI 行。

**遗留**：P4 剩余（抽帧抖动、320 输入、`run_t11_ai.sh`）；标框文字（M2）与 OSD 动态元素未做；
`report` 方向仍**只发不收**（没有 report 分发器）。


**遗留**：>4 路 / 30 min 长稳未做；`SIGSEGV` 这类进程级崩溃仍靠 `crash_handler` + 重启兜
（要"AI 崩了视频一秒不断"只能拆进程，DESIGN_AI §3.5 形态 D）。





### 2026-12-06 · 「配好了却没框」：三层静默降级的定位与修复（+ B43）

用户报：`config/ai.json` 里 `enable=true` / `draw.enable=true`，跑 `evs_media` 画面**没有框**，进程不报错。
实跑复现后是**三个独立的前置条件都不满足**，任何一个都足以让框消失，而它们全都是"静默降级"：

1. **`out/` 是 OFF 构建**（默认 `make`）→ `[ai0] AiEngine 初始化失败: 本构建未启用 RKNN（EVS_ENABLE_RKNN 未定义…）`
   → `[ai0] 引擎未就绪，本节点全程透传`。更坑的是：`make CMAKE_FLAGS="-DBUILD_AI_RKNN=ON"` 对已 configure
   的目录**不重新 configure、静默忽略该变量**（`build` 目标只在 `$(BUILD)/Makefile` 缺失时才 configure），
   必须 `... reconfigure`。
2. **`config/ai.json` 的 `model` 在本机不存在**（`/opt/edgevision/models/yolov8n.rknn`；真实副本在
   `install/rk3588/model/yolov8n_rk3588.rknn`，`/opt/edgevision` 是 root 所有）→ 同样降级。
   P3 验收当时用的 `/tmp/ai4cfg/ai.json` 临时配置，正好掩盖了这一条。
3. **画面里没有人**：模型/引擎全就绪（`infer=16.0ms run=120 rga_fail=0`）但 `det=0` → `[ai0] draw=0 帧`；
   `class_filter=[0]` 只算 person，空场景本来就没有框。

修法（都是"让静默的东西变可观察 / 让默认配置真能跑"）：

- `Makefile` 的 `make info` 增加 `BUILD_AI_RKNN = ON/OFF（…能画框 / …纯透传，画面不会有框）`；
- `config/ai.json`：`model` 指向本机真实副本、`thickness` 2→4（1080p 缩略图上 2 px 几乎看不见）、
  注释把"三步缺一不可 + 必须 reconfigure + 只有 ch0 插了 ai 节点"写死；
- `module_ai/README.md` 新增 **§5.1「画面没有框？按这四步查」**（构建 → 模型文件 → 通道 → `draw=N 帧` 计数，
  每步给可 grep 的日志指纹）；§5 的构建命令统一改成带 `reconfigure`；
- `config/README.md` §5.7 增加规则行：**`_comment` 里的 `${...}` 也会被展开**，键不存在 → **整份配置被拒、
  进程启动即退出**（本轮自己踩到：`_comment[19]: 无法解析引用 ${REPO}`，见 B43）。

**闭环验证（确定性）**：`vi(file:test1.mp4) → ai(默认 ai.json) → record(nv12) → push` 跑 8 s，
日志 `[ai0] draw=3 帧`；扫录像 NV12 的 Y 平面 → 3 帧命中 `bbox x=0..319 y=141..493`，
**上下各 4 行 + 左右各 4 列**长段（= `thickness=4`），说明框确实写进了 Y 平面并经原帧落盘可见。
`out/` 已重建成 ON（0 warning），`make info | grep BUILD_AI_RKNN` → `ON`。

档案：`BUG_CASES` §2.43（B43）· `INTERVIEW` §4.52（52 题）· `TESTLOG` §5.70。

### 2026-12-06 · AI 检测节点 P4：抽帧 deadline 累加（7.5 → 8.0 fps）+ T11 验收脚本

**问题（B44）**：`config/ai.json` 写 `target_fps=8`，实跑只有 **7.5 fps**（20 s 150 次），
而 §5.67 当时把"加 10% 容差后 7.5 fps"记成了可接受 —— 等于把 bug 记成参数。根因是判据写成
"距上次提交多久"（`now - last_submit >= 0.9*interval`，提交后 `last = now`）：`run()` 只能在
帧到达时判断，30 fps 源的 33.3 ms 栅格把 125 ms 量化成 133 ms（`125/33.3 = 3.75 → 4 格`），
`last = now` 让这 8.3 ms 误差每一拍重吃一遍 → 稳态 7.5 fps；容差只能把 7.0 抬到 7.5，改不了栅格粒度。

**改动**

* `module_ai.{h,cpp}`：新增纯函数 `AiNode::ShouldSubmit(now_us, interval_us, &next_due_us)` ——
  `next_due += interval`（误差不累积）、首帧立即、落后 >1 间隔时**重新对齐不补跑**、`interval=0`/空指针
  安全返回；`run()` 改为调它，删掉 `last_submit_us_` 与 10% 容差魔数；提交失败不再改写时间状态
  （拒绝通常是永久的，按 `target_fps` 每拍重试一次即可）。
* 新增 `scripts/tests/t11_ai.cpp`（76 项）+ `src/pipeline/CMakeLists.txt` 的 `test_ai` target（与
  `test_osd` 同法：链接 `pipeline_api`，复用**同一份** `ParseConfig` / `DrawBoxes` / `ShouldSubmit`）：
  A 配置 36（含 320 输入、32 倍数、颜色、`class_filter`）· B 亮度 6（纯绿 → 149）· C 画框 15
  （只写 Y / U V 不动 / 线宽夹取 / 越界裁剪 / stride 语义 / 非 NV12）· D 调度 11（D7=160、D8=150）·
  E 节点 8（工厂注册 / 坏配置保持关闭 / `drain_reports`）。
* 新增 `scripts/tests/run_t11_ai.sh`（5 步）：编译 → 离线断言 → **构建开关**（`BUILD_AI_RKNN` ↔
  `libpipeline_api.so` 的 `librknnrt`；`common_api`/`evs_comm` 不许带）→ 默认配置自检（JSON / 32 倍数 /
  只有 ch0 挂 ai / 走 `include`）→ `--run [秒]` 实跑。实跑默认**自动生成确定性配置**（`/tmp/t11_cfg`：
  ch0 换成 `build/file/test1.mp4` 1024x576@24），否则摄像头没人时 `det=0`、画框断言只能 SKIP。
* `scripts/tests/run_t8_deps.sh`：加 17~19 三条 RKNN 边界断言（`BUILD_AI_RKNN` 与 `DT_NEEDED` 一致、
  `common_api` / `evs_comm` 不许带 `librknnrt`）。

**验证**

| 项 | 结果 |
| --- | --- |
| `test_ai` | **76 PASS / 0 FAIL**（D7 = 160 次 = 8.0 fps；D8 = 旧算法 150 次 = 7.5 fps） |
| `run_t11_ai.sh --run 10` | **93 PASS / 0 FAIL / 0 SKIP**；实跑 `[ai] run=80 / 10 s = 8.0 fps`、`[ai0] draw=3`、`AiEngine 就绪 api 2.3.0 / drv 0.9.8` |
| T8 | **20 PASS**（原 17 + 新 3） |
| 构建 | `cmake --build out --target test_ai` RC=0，**0 warning**；`out/` 仍 `BUILD_AI_RKNN=ON` |

**边界（不虚报）**：8.0 fps 是长期平均，单次间隔仍是 100/133 交替（帧栅格决定）；`320 输入`只做到
"通路就绪 + 32 倍数校验 + stride 自适应"（引擎以 `rknn INPUT_ATTR` 为准），**要真省一半 NPU 时间
必须换 320 转出的模型**，本机只有 640 模型 → 该项记为"缺模型"，不算完成。

档案：`BUG_CASES` §2.44（B44）· `INTERVIEW` §4.53（53 题）· `TESTLOG` §5.71 · 模块 `README` §6.4。

### 2026-12-06 · AI M2-1：跟踪补帧（8 fps 检测 → 30 fps 画框）

**为什么做**：P3 的画法是"每帧把上一次的检测框原样画上去"。抽帧 8 fps（125 ms 一拍）+ 画面 30 fps，
中间三帧框完全不动、第四帧突然跳几十像素 —— 录像里"一顿一顿"。这是 `DESIGN_AI` §6.1 M1 明确
留给 M2 的尾巴（§1.2 里"不改 OSD 参数模型"的另一半代价）。

**做了什么**（新增 `src/pipeline/module_ai/ai_track.{h,cpp}`，纯 CPU / 零新库）：

* `TrackManager::Update(dets, ts_ms)`（8 fps，只在 `fresh` 结果上）：同类别 + IOU ≥ `iou_threshold`
  按 IOU 降序**贪心**配对（NMS 顺序不稳定 → 靠排序不靠下标）；速度 `v = 0.6·v_old + 0.4·v_new`，
  `v_new = Δ中心 / 真实帧时间差`；配不上的检测建轨迹（`max_tracks` 封顶）、配不上的轨迹 `misses++`，
  静默 > `lost_ms` 才删；
* `TrackManager::Predict(now_ms)`（30 fps）：匀速外推，位移上限 `max_predict_ms`；
* `AiNode::SelectDrawBoxes(raw, track_on, tracker, now_ms, out)`：`track` 开 → 画外推轨迹，
  **上报仍发检测原框**（`maybe_queue_report` 不改）；轨迹表为空 → 退回 raw（首帧不丢）；
* `AiConfig::track`（`enable` 默认 **false**，`iou_threshold`/`lost_ms`/`max_predict_ms`/`min_hits`/`max_tracks`）
  + `ParseConfig` 校验 + `config/ai.json` 显式 `"enable": true`；
* 诊断：启动行 `track=on/iou0.3/lost500ms/predict500ms/hits1`；周期行多两段
  `draw=N 帧(轨迹 K) … 轨迹=J`（`K>0` 才证明补帧真的在画，`draw>0` 也可能退回 raw）。

**为什么不是 ByteTrack**：卡尔曼与低分框二阶段在这里都没有收益（`max_det=20` 贪心关联是 μs 级、
且不需要引入 Eigen；低分框关联的价值是维持轨迹 ID，而我们只在画框上用轨迹）。文档/注释/日志
统一写"跟踪补帧"。取舍细节见模块 `README` §6.5 ③。

**证据**：`test_ai` **101 项**（+A37~A40、+F1~F21）、`run_t11_ai.sh` **120 PASS / 0 FAIL / 0 SKIP**
（新增 12t/12u）、实跑 `--run 20`：`run=160 out=160/160`（8.0 fps）、`[ai0] draw=12 帧(轨迹 12)`、
`FreeMem 50 块 / 150 槽位` + 正常退出。详见 `TESTLOG` §5.72。

**边界**：上报协议**没加** `track_id`（要动 `media.json` + codegen）；框上文字没做（`module_ai` 不链
FreeType，属 M2-2）；匀速外推对突然变向的目标会短期过冲（≤ `max_predict_ms`）。

档案：模块 `README` §6.5 · `DESIGN_AI` §3.3 第 4 项 / §7 M2 表 · `TESTLOG` §5.72。

## 2026-12-06（M2-2）OSD `ai` 元素：AI 检测框与标签文字落到 OSD 侧

AI 检测结果原先只有 `AiNode` 自己往 Y 平面糊绿框（无文字，因为 AI 节点不链 FreeType）。
本次把这个能力挪到 OSD：**框从哪来由上游决定，画成什么样由 OSD 的参数对象决定**。

* `module_ai/ai_types.h`：新增 `constexpr const char *kAiResultSlot = "ai"` —— 槽位名的**唯一真源**
  （`AiNode` 挂、`OsdNode` 读；两边各写一次字面量时打错一个字符，运行期只表现成"画不出框"）；
* `osd_params.{h,cpp}`：新增元素类型 `OsdElementType::AI`（配置 `type: "ai"`），字段
  `label_mode`（`none`/`cls`/`cls_score`/`score`，默认 `cls_score`）+ `max_labels`（默认 10，
  框全画、字只画前 N 个），复用 `color`/`alpha`/`thickness`/`filled`/`scale`/`bg*`/`padding`；
  `OsdConfig::needs_ai()` 只统计 `enable=true` 的 AI 元素。**参数模型的三层结构 / 校验 / 回写
  一行没改** —— 元素类型本来就是数据驱动的（这是对 DESIGN_AI M2 表原判断的纠正）；
* 新增 `module_osd/osd_ai_draw.{h,cpp}`（纯函数，可单测）：COCO 80 类名表（越界 → `cls<N>`）、
  `OsdAiLabelText`、`OsdAiDraw`（遍历 `AiResult::boxes`，框走 `pre::FrameDrawer::draw_box`、
  标签走 `pre::OsdRenderer`；标签位置与 `track` 元素同口径：框外上方优先、贴顶挪进框内）；
* `module_osd.{h,cpp}`：`draw_once(FrameBuffer&, const AiResult*)` 重载（T9 断言像素不必伪造
  内存池）、`draw_frame/draw_element` 多一个 `ai` 参数、`run()` 只在 `needs_ai()` 时
  `data<AiResult*>(kAiResultSlot)`、`ai_box_total()` 计数、周期行
  `[osd0] ai 元素累计画框=N 个（已处理 M 帧）`（每 300 帧 ≈ 10 s 一条）；
* **两类"没东西可画"不算错**：没有槽位（冷启动 / 上游没接 AiNode）、`boxes` 为空（画面里没目标）；
  前者连续 60 帧（≈2 s）都没有才告警一次（`kAiMissWarnFrames`，避免冷启动误报），
  后者在 `draw_frame()` 里提前 `continue`，不触发"一个元素都没画成"的告警；
* `config/osd.json`：ch0 加 `id:"ai"` 元素，**默认 `enable:false`**，注释写明
  "打开时把 `ai.json` 的 `draw.enable` 设 false" —— 两个都开 = 同一个框画两遍；
* T9 加 **O 段 51 项**（307 PASS）：解析默认值/四取值/非法值/边界、热更 `selector:"ai"`、
  `needs_ai()`、COCO 名与标签字符串、无结果与空 boxes **帧 0 字节改动**、框角像素与
  `DetBox` 几何对齐、多框计数、越界裁剪、`enable=false` 语义。

**取舍**：不做 track id 标签（`AiResult` 不带轨迹 id，要给框编号得先扩 `report.detect` 协议）；
OSD 画的是检测原框（8 fps 位置），M2-1 的外推框仍归 `AiNode` 的 `draw.enable`，两者二选一。

**证据**：`test_osd` **307 PASS / 0 FAIL**（+O 段 51）、全量构建 0 warning；
实跑两次 + 一次负对照：`draw.enable=false` + ai 元素开 → `[osd0] ai 元素累计画框=176 个（300 帧）`；
ai 元素关 → `ai=0` 且无计数行；均 `FreeMem 50 块 / 150 槽位` + `RC=0`。详见 `TESTLOG` §5.73。

档案：模块 `README` §12 · `DESIGN_AI` §6.1 注 / §7 M2-2 · `TESTLOG` §5.73。

## 2026-12-07 · 全项审计后的批量修复（T3 断言 / T5 target / 配置相对路径 / 测试构建树）

> 判级 **L-C**（改配置基线 + 构建开关 + 测试构建树）。证据 `TESTLOG` §5.76，原理 `BUG_CASES` §2.45·§2.46，
> 面试口径 `INTERVIEW` §4.55·§4.56。

**起因**：对 `570992c` 做全量审计（构建 / `make test` / 逐脚本单跑 / 静态扫描 / 25 s 冒烟 / 文档漂移），
四条 P1 都属"不崩但不对"的类型，一起修掉。

### 1. T3 断言漂移 + `make test` 级联中止（B45）

* `scripts/tests/t3_node_json.cpp`：`elements.size() == 3` → `4`，并断言 `[2]=="pip"` / `[3]=="ai"`
  （`b683b69` 给 `config/osd.json` 的 `channels["0"]` 加了 `ai` 元素，测试期望值没跟上）。
* 连带发现 **E 段假 SKIP**：`run_t3_node_json.sh` 的 ffprobe 探测按 cwd 取 `vi.src`，
  改成相对路径后探不到 → `skip()`；总数 116→108 却仍 `fails=0`。已让探测也按**配置文件目录**解析。

### 2. T5 恢复可运行（B45 的第二半）

* `src/main/CMakeLists.txt`：注释掉的 `add_subdirectory(test)` → `option(BUILD_LEGACY_TEST OFF)` 开关。
* `src/main/test/CMakeLists.txt`：`testnode`（`main_node.cpp`，早期手写链路，与当前头文件未必同步）
  单独 `option(BUILD_TESTNODE OFF)`，避免它把默认构建带红。
* `scripts/tests/run_t5_builder.sh`：`-DBUILD_LEGACY_TEST=ON` generate + `BUILD="${BUILD:-out}"`。

### 3. 配置去绝对路径 + 相对路径规则（B46）

* `src/common/configmgr/node_config_manager.cpp`：新增 `ResolveAssetPath()`（匿名命名空间，
  紧邻 `JoinPath`），在 `ExpandInclude` / `ExpandRefs` 之后、`CheckNodeNumbers` 之前调用，
  只处理 `vi.src` 的 `file:` 部分与 `ai.model`；基准 = **主配置文件所在目录**（与 `include` 同一规则）。
  **不碰 `record.dir`**（那是"相对 cwd"的既有语义，改了录像会落到 `config/` 下）。解析后打印实测路径。
* `config/node.json`：ch1~ch3 → `"file:2.mp4"` + `1920x1080@30`（vi/push 四点同步，bitrate 4096），
  头注释与逐链路 `_comment` 按新规则重写（素材已入库、重 clone 即可四路出图）。
* `config/ai.json`：`model` → `"../install/rk3588/model/yolov8n_rk3588.rknn"`；注释同步。
* `src/pipeline/module_vi/module_vi.cpp`：`open` 失败日志补"该链路不会再出帧，其余链路继续 + 先查解析后路径"。
* `scripts/tests/run_t11_ai.sh`：临时配置在 `/tmp` 时把 `ai.json.model` 改回仓库绝对路径（基准变了）。

### 4. 测试构建树统一到 `out/`

* `run_t1_zlm_rtsp_key.sh` / `run_t5_builder.sh`：写死的 `build/` → `BUILD="${BUILD:-out}"`
  （`-L "${BUILD}/lib"`、rpath、`./${BUILD}/bin/…`）；`run_t1` 缺 cache 时自己 generate。
* `Makefile`：`test` / `test-t5` 的"⚠ 脚本写死 build/"注释改成"统一用 BUILD"。
* `scripts/tests/README.md` §3：把"仍待办"改成"已修（2026-12-07）"并写明 T5 的开关做法。

### 5. 文档

`config/README.md` §5.1 `src` 行 / §5.8 `model` 行 / **新增 §5.9 相对路径规则** / §10 素材段重写。

**验收**：`make` RC=0 / 0 warning；`make test` **RC=0**（9 个脚本全执行，T3 116-0-0、T5 65-0-2、T8 20-0、T9 ALL PASS）；
25 s 冒烟四路 29.1~30.7 fps、`[ai] infer=14.6~17.4ms det=0~1 out=160/160 rga_fail=0`、
`FreeMem 50 块/150 槽位`、`RC=0`。

### 2026-12-07 · 交付文档集 `docs/delivery/`（对外交付包装）

补齐"把项目当交付项目讲"的一层：**总览 + 三个技术专题（流水线节点优化 / 算法预处理与异步 / 升级进程优化）
+ 外场调试手册 + 验收边界**。定位与 `docs/` 其余部分互补 ——
**现状**仍以 `HANDOFF.md` §0 为唯一真源，**证据**仍在 `TESTLOG.md`，**原理**仍在 `BUG_CASES.md`，
本目录只做"交付视角的重组 + 指向"，不复制现状；改代码后按 `docs/delivery/README.md` §4 的触发表回写。

* 新增 `docs/delivery/` 七个文件：
  `README.md`（按角色选读 + 口径纪律 5 条 + 维护触发表）·
  `DELIVERY_OVERVIEW.md`（JG 项目背景口径 / 交付形态三纪律 / 指标对照表 / 交付物清单 / 里程碑 / 七条差距 G1–G7 / 支持方式）·
  `TOPIC_PIPELINE.md`（内存池与引用计数 / 配置驱动装配 / 零开销透传 / profiler 三口径 / 库边界瘦身 / 边界 / 汇报口径 + 4 个追问）·
  `TOPIC_AI.md`（四种集成形态选型 / RGA fd 直通两个坑 / 单引擎覆盖槽 / deadline 抽帧 / 9 路输出后处理 / 三档消费 / 三层隔离 / 边界 / 汇报口径）·
  `TOPIC_UPGRADE.md`（A/B 组件闭包 / 六步激活不可交换 / 包与清单 / 单组件三道门禁 / 下载四处硬化 / 幂等判重 / 远程四命令 / 边界 / 汇报口径）·
  `FIELD_DEBUG.md`（三条原则 / 体检 8 步 / 九类故障判定树 / core 抓不到 7 段 / 五个案例复盘 / 现场禁忌 / 证据包 / 值守 checklist）·
  `ACCEPTANCE.md`（9 套脚本矩阵 / 复验判读 / 本轮四条 P1 修复 / 风险分级 R1–R8 + 技术债 T1–T7 / 降级开关 / 交付确认清单）。
* `docs/README.md`：§1 导航 +1 行、§2 目录树加 `delivery/`（`interview/` 从 `└──` 改 `├──`）+ 分区判据 +1 行、§3 阅读顺序 +1 行。
* `docs/HANDOFF.md` §1.9：+1 行「写交付文档 / 对外汇报 / 现场排障手册」。

**口径**：数字全部取自已记录的实测（TESTLOG §5.40 / §5.51–§5.76 / §5.63–§5.73），未实测项一律写"未实测"；
与 `HANDOFF` / `STATUS` 冲突时以它们为准；`delivery/` 只写通用技术内容（不含甲方型号 / 合同指标 / 现场拓扑）。
**未改任何代码 / 配置 / CMake**（纯文档，故未重新编译、未重跑 `make test`）。

### 2026-12-07 · 三光三路参考配置 `config/node.3ch.json`（可见光 + 中波 + 短波，三路都跑 AI）

需求口径（用户 2026-12-07）：可见光 = 现有 ch0 摄像头；ch1/ch2 = `file:2.mp4` **模拟**中波/短波（规格按现状 1920×1080@30）；
**ch3 去掉**；**不拼屏**；**三路都要跑 AI**。

* 新增 `config/node.3ch.json`：三条链路 `vi → ai → osd → push → print`（ch0 摄像头、ch1/ch2 文件源），
  `ai` 只写 `{"include":"ai.json"}`、`osd` 用 `include`，**不插 `vpss`**（不拼屏不需要缩放，`VpssNode` 仍是桩）。
* **不动基线**：`config/node.json` / `ai.json` / `osd.json` 一字未改，`make test`（T3/T5/T9/T11）与冒烟仍按 4 路基线；
  新文件是"拿来就跑"的参考配置，跑法 `cd out && ./bin/evs_media ../config/node.3ch.json`（`make run-media` 固定用 `node.json`）。
* 文件内 `_comment` 已写清接**真实红外机芯**的三种改法（`dev:/dev/videoN` / `rtsp://…` / PAL-SDI 需外置转换板）、
  只改该路 `vi.src` + 同步该路 `vi`/`push` 宽高 fps、以及三路 AI 的预算口径（`target_fps=8 × 3 = 24 次/s`）。
* 文档：`config/README.md` §1 目录 +1 行、新增 §6「参考配置：三光三路」；`docs/HANDOFF.md` §1.9 +1 行。
* 实测见 TESTLOG §5.77（32 s 三路 29.81 / 29.92 / 30.69 fps、三路 AI `dropped=0`、`run=760 ≈ 24.5 次/s`、
  `FreeMem 50 块/150 槽位`）。**未改代码，故未重编 / 未重跑 `make test`**。

### 2026-12-07 · 探针归因：可见光那 8 ms = 放大 5.7 ms + 色彩转换 2.45 ms（顺带查清相机上限）

起因：用户问「想提高帧率是不是得改 FFmpeg 转码」。先量再答 —— 两个**零代码**探针（单链路 `vi → push → print`，
只改 `vi`/`push` 宽高，配置放 `/tmp` 不入库，各 20 s）：输出 640×480 时 `vi0 = 2.45 ms`，
输出 1920×1080 时 `vi0 = 8.1~9.5 ms` ⇒ ≈5.7 ms 是 `sws_scale` 双线性**放大**、≈2.45 ms 是 YUYV→NV12。

* `v4l2-ctl --list-formats-ext -d /dev/video0`：1080p **只有 MJPG@30**，YUYV / NV12 的 1080p 只有 **5 fps**，
  **没有任何 60 fps 模式** ⇒ 当前交付的「可见光 1080p」是 640×480 放大出来的，帧率天花板在相机而非软件。
* 顺带查到的潜在坑：`dev:` 第 3 段格式（`NV12` / `YUV420P`）只写进 `frame->fmt` 当标签，
  `v4l2_capture.cpp:86` 是**硬写 `V4L2_PIX_FMT_YUYV`**、不参与协商，写 `YUV420P` 会得到「标错格式」的帧。
* 文档修正：`config/node.3ch.json` 注释 + `config/README.md` §6 把「ch0 = 摄像头 1920×1080@30」改为
  「640×480@30 YUYV 采集 → 软件放大输出 1920×1080」，并补相机能力表与三条提速路径
  （RGA 替 `sws_scale` / 降输出分辨率 / 换 USB3·MIPI 相机）。记录：TESTLOG §5.78、INTERVIEW §4.57。
* **未改代码**，故未重编 / 未重跑 `make test`。

### 2026-12-07 · RGA 收敛成 platform 层通用模块 `rga_api`（两个节点私有 pimpl → 一份硬件 2D 后端）

起因（用户）：**「RGA 涉及硬件版本，比如海思、RK 是不一样的，需要整理成一个通用模块，
而不是哪里需要就在哪里用，放到 platform 适配层」**。改前的事实：`module_osd/osd_rga.{h,cpp}`
（PiP 两段式）与 `module_ai/ai_preprocess.{h,cpp}`（NV12→RGB888）**各封了一套 pimpl** ——
`imcheckHeader` 自检、`IM_STATUS` 文字映射、参数闸门、`wstride` 单位坑的注释都写了两份；
换芯片（海思 TDE / 旧 RGA2）要改两个节点，`rockchip/im2d.h` 也跟着节点走。

* 新增 `src/platform/include/rga_interface.h`：`plat::RgaInterface` **只有两个原语** ——
  `blit(src,srect,dst,drect)`（缩放 / 色转 / 带目标偏移，= `improcess`）与
  `crop_to_origin(src,srect,dst)`（1:1 裁到原点，= `imcrop` 快路径）；`RgaImage{fd,w,h,stride,fmt}`
  里 **`stride` 恒为像素步长**；工厂 `plat::CreateRga()` 不会返回 NULL。
* 新增 `src/platform/rga/`：`rockchip_rga.cpp`（**全工程唯一** include `rockchip/im2d.h` 的 TU）/
  `null_rga.cpp`（`ready()==false`，节点走各自 CPU 回退）/ `CMakeLists.txt`（`TARGET_PLATFORM` +
  `BUILD_RGA` **二选一编译**，两份 TU 各自提供 `CreateRga()`）。target 名 **`rga_api`**
  （产物 `librga_api.so`）—— 叫 `rga` 会与厂商 `librga.so` 同 soname，踩到 B47。
* 删除 `module_osd/osd_rga.{h,cpp}`、`module_ai/ai_preprocess.{h,cpp}`；`OsdNode::draw_pip()` 改
  `rga_->crop_to_origin` → `rga_->blit`，`AiEngine::ProcessOne()` 改一次 `rga_->blit`；
  两个头文件里只剩 `#include "rga_interface.h"` + `std::unique_ptr<plat::RgaInterface>`，
  节点代码里**再没有 `#ifdef EVS_ENABLE_RGA`**。
* 构建：`pipeline_api` **PRIVATE** 链 `rga_api`；`platform_api` **故意不挂**（否则
  `evs_comm`/`evs_upgrade` 也 DT_NEEDED `librga.so`，违反 §2.5-8）；开关改 `BUILD_RGA`
  （`-DBUILD_RGA_OSD=OFF` 作兼容名仍生效）。`src/platform/CMakeLists.txt` 无条件
  `add_subdirectory(rga)` —— 空后端也建 target，链接语句与节点都不用加条件。
* 验收新增 `scripts/tests/{t12_rga.cpp,run_t12_rga.sh}` + `test_rga` target（6 断言：SONAME /
  `libpipeline_api` DT_NEEDED `librga_api` / comm+upgrade 无 librga / **像素级四例**）。
* 实测：`make` RC=0 零 warning；`make test` RC=0（T12 6/6、T8 20/20、T9 ALL PASS、T11 115）；
  三路 `node.3ch.json` 24 s 冒烟 `建成 3 条 失败 0` + 三路 `预处理后端: rga` + `dropped=0 rga_fail=0`
  + 29.5~30.8 fps + `FreeMem 50 块/150 槽位` + 正常退出；PiP 临时配置 `PiP 后端: rga` 且 0 失败告警。
* 记录：TESTLOG §5.79（L2）、BUG_CASES §2.47、INTERVIEW §4.58、`src/platform/rga/README.md`。

### 2026-12-07 · 「外层只调用」收口：编码器工厂化 + 解码器死代码变活（档 1 + 档 2a）

起因（用户）：**「rk 模块的实现都在 platform 里面了吗，在外层希望都是调用」**。只读盘点结论：
6 类 RK 相关实现里 4 类在 platform（RGA / MPP 编码 / MPP 解码 / V4L2），2 类**不在**
（RKNN 在 `module_ai/ai_engine.cpp`、MPP DRM 帧内存在 `common/frame_mem.cpp`）；并且「外层只调用」
实测有 3 处**真违约**：`module_push.h:6` include 实现头 `rk_mpp_encoder.h`（→ `rockchip/rk_mpi.h`，
沿 include 链传到 `node_factory.cpp`，换芯片第一个编不过的会是 pipeline）、按值持有 `MppEncoder enc;`、
`module_vi.h:6` 死 include。用户拍板做「档 1 + 档 2a」（档 3 = RKNN 搬进 platform，改依赖闭包，独立立项）。

**档 1：pipeline 只依赖 platform 接口（不动依赖闭包）**

* `platform/include/encoder_interface.h` 增工厂声明 `std::unique_ptr<EncoderInterface> CreateEncoder()`
  —— 命名沿用 `CreateCapture` / `CreateRga`；解码侧 `create_decoder()` 保持历史小写名**不改**（改名属独立任务，
  已在头注释与 README 里标明）。
* `encoder/rk_mpp_encoder.cpp` 末尾实现工厂；新增 `encoder/null_encoder.cpp`（非 rk3588：`open()` 恒 false +
  一行说明，`PushNode` 走它本来就有的「编码器打不开」降级分支：打印 `failed open enc`、发空包、块照常归还）。
* `encoder/CMakeLists.txt` 按平台二选一（`rk_mpp_encoder.cpp` / `null_encoder.cpp`），与 `rga/` 同一手法；
  两份 TU 各自提供 `CreateEncoder()`，同一时刻只有一份参与编译。x86 的 `ffmpeg_encoder.cpp` 仍不编
  （`open()` 还是旧签名 `(int,int,PixelFormat,…)`，与当前接口不符，复活软编属独立任务）。
* `module_push.h`：`#include "encoder_interface.h"` + `std::unique_ptr<EncoderInterface> enc_`；
  `module_push.cpp` 三个调用点 `enc.` → `enc_->`，`start()` 里一次 `CreateEncoder()`。**行为零变化**
  （三个调用点本来就是接口方法，`MppEncoder : public EncoderInterface`）。
* `module_vi.h` 删死 include（全文件未使用，却把 `rockchip/*.h` 拖进 pipeline 的头依赖链）。

**档 2a：`create_decoder()` 从「孤儿声明」变成真能跑**

`decoder_interface.h` 声明 `create_decoder()` 但**全仓没有实现**，`rk_mpp_decoder.cpp`（145 行）编进
`libdecoder.so` 却没有任何调用方 —— 从写下那天起**一次都没执行过**，里面藏着三个必崩 bug（详见 BUG_CASES §2.48）：
① `MppCtx* m_mpp_ctx`（应为 `MppCtx`，`MppCtx` 本身就是 `void*` 句柄）→ `control()` 拿到的是指针变量的地址；
② **漏 `mpp_init()`**；③ `FrameBuffer fb{}; memcpy(fb.data, …)` 往**指针数组自身地址**写（三个元素全是 nullptr）。
修法：成员改 `MppCtx` + `mpp_create(&m_mpp_ctx,…)` + `mpp_init(...)`（**自由函数**，不是 `MppApi` 成员）；
解码输出走新 `EmitDecoded()`（`FrameBuffer::Allocate(w,h,NV12)` + 逐行按源 `hor_stride` / 目标 `stride` 拷 Y 与 UV，
NV12 的 UV 起点 = `hor_stride * ver_stride`）；取帧改 `DrainFrames(wait_ms)`（**有上界**：原实现
`while (ret == MPP_OK)` + timeout `continue`，没有帧时会每 1 ms 死转且无退出条件）。
新增 `decoder/null_decoder.cpp`（非 rk3588；`ffmpeg_decoder.cpp` 仍引用 `FrameBuffer` 已删除的
`linesize` / `pixel_fmt` 字段，同样不参与编译）。

**验收新增 T13**：`scripts/tests/{t13_adapters.cpp,run_t13_adapters.sh}` + `test_adapters` target
（注册在 `src/platform/CMakeLists.txt`，`make test` 的 `run_t*.sh` glob 自动纳入）。静态 4 条
（`src/pipeline` 无 RK 实现头 / `libencoder.so` 导出 `CreateEncoder` / `libdecoder.so` 导出 `create_decoder` /
`evs_comm`+`evs_upgrade` 无编解码器依赖）+ 动态 10 条（工厂非空 → 编码 3 帧 → Annex-B → 喂解码器 →
吐出 640x480 且 Y 抽样非一色）。

**实测**：`make` RC=0 零 warning；`make test` RC=0（**11 个脚本全过**：T13 6/6、T12 6/6、T8 20/20、T9/T11 ALL PASS、T3 116、T5 65）；
单路冒烟（mp4 源 + 8650 端口 + 独立 pool，**不碰用户当时正在跑的摄像头进程**）
`encoder opened: 1920x1080 h265` + 实测 29.9 fps + `rtsp1 ≈ 7~9 ms` + `FreeMem` 后正常退出。

**未做（明确划界）**：RKNN 搬进 `platform/ai`（档 3：改 `librknnrt` 的 DT_NEEDED 归属 + T8/T11 断言 + 基线文档）；
`zlm_push_server.h` 仍是 `module_push` 的第二个实现头（推流侧接口化是独立待办）；
`has_encoder()` 之类的运行期能力查询没做（空后端走 `open()` 失败这条既有路径）。
记录：TESTLOG §5.80（L2）、BUG_CASES §2.48（B48）、INTERVIEW §4.59、`src/platform/README.md` §1/§4、`src/platform/include/README.md` §1/§4。

### 2026-12-07 · 可见光那 8 ms 里的「5.7 ms 放大 + 2.45 ms 色转」交给 RGA（采集侧替 sws_scale）

起因：上一轮的性能归因（TESTLOG §5.78）把可见光那一路 **8.1~9.5 ms/帧** 拆成了
≈5.7 ms `sws_scale` 双线性放大（640×480 → 1920×1080）+ ≈2.45 ms YUYV→NV12 色转。
用户要求「先做 ①」——**用已经落地的 `platform/rga` 把这两步在硬件里一次做完**。
（② mp4 三路的 sws、③ MPP 硬解 是后续候选，本轮不碰。）

**关键判断：UVC 的缓冲不是我们的缓冲。** 池块是 MPP DRM 缓冲（有 `mpp_buffer_get_fd`，
RGA 直接吃），而摄像头那一侧的数据在 V4L2 的 **MMAP 内核缓冲**里，RGA 只认 dma-buf fd、
不认 CPU 虚拟地址 —— 所以缺的那一环是 `VIDIOC_EXPBUF`（把每块 MMAP 缓冲再导出一个 fd）。
不支持 EXPBUF 的驱动也没有别的零拷贝路子（`wrapbuffer_virtualaddr` 在本板 libRGA 里
连 `imfill` 都会 SIGSEGV，TESTLOG §5.35），只能退回 CPU。

- **`RgaFormat` 加 `YUYV422`**：`RgaFormat` 原来只认 NV12 / YUV420P / RGB888 / BGR888，
  而 UVC 的原生输出是打包 4:2:2（`Y0 U Y1 V`，2 字节/像素）。追加在枚举**末尾**是为了
  不动 RGB888/BGR888 的数值（日志里出现过 `static_cast<int>(fmt)`，虽无持久化，稳定更省事）。
- **4:2:2 的偶数约束与 4:2:0 不同**：420 是 2×2 下采样（宽高都偶），422 只有水平 2:1
  （**高度随便**）。所以单独写 `Is422Packed()` 只查 `width | x | w`，不做「顺手复用 Is420」——
  否则 1080 高的合法画面会被自己拒掉。
- **`V4l2Capture` 的后端选择收敛成一个函数** `SelectConvertBackend()`：`CreateRga().ready()`
  + 全部缓冲 EXPBUF 成功 + 源宽高偶数，三条都过才用 RGA；否则 `EnsureSws()` 建 sws 上下文。
  RGA 可用时**不建 sws 上下文**（`sws_getContext` 1080p 要占几 MB 内部表），真失败时
  在 `read_frame()` 里就地补建。日志一行：`[V4l2Capture] YUYV 640x480 → NV12 1920x1080 色转+缩放后端: rga`
  —— 与 osd 的 `PiP 后端` / ai 的 `预处理后端` 同一口径，验收一眼看得出走的是硬件还是 CPU。
- **失败一次就永久回落**：接口文档早就写了「`ready()` 为假不要每帧重试」；采集侧同理 ——
  `blit` 失败打一条带 `last_error()` 的告警、`delete m_rga`、之后所有帧走 sws。慢但不花屏。
- **资源清理顺序**：`close()` 里先 `delete m_rga` 再 `close(dma_fd)` 再 `munmap` 再关设备 fd；
  EXPBUF 的 fd 是 dup 出来的**新** fd，必须自己关（不关就是每路 4 个 fd 泄漏，进程重启前一直在）。

**实测**（`scripts/tests/t12_rga.sh`，探针第 ⑥ 段）：YUYV 640×480 → NV12 1920×1080 一条 `blit`
**1.65 ms/帧**，放大后抽 4 点（含右下角 1911,1071）Y=100 / UV=128 与源一致；T12 断言 6
（`libcapture.so` DT_NEEDED `librga_api`）PASS；`make` RC=0、`make test` RC=0（T12 7/7，
其余 10 个脚本照旧全过）。

**没验证的（写明）**：真机摄像头端到端 —— 本轮 `/dev/video0` 一直被用户自己的 `evs_media`
占着（pid 97854，没停也没抢）。RGA 吃 MPP DRM 缓冲已验过多轮，吃 **vb2（V4L2）dma-buf**
这一条要在摄像头空出来时补一次 30 s 冒烟：看日志里是否 `色转+缩放后端: rga`、`[print0] vi0`
耗时是否从 8~9 ms 掉到 1~2 ms，以及画面是否正常（回落路径保证最坏也只是回到改前的 8 ms）。

记录：TESTLOG §5.81（L2 · 含"未验证"声明）、`src/platform/rga/README.md` §4/§5、
`src/platform/capture/v4l2_source/README.md` §1/§3/§4/§5、`src/platform/README.md` §1。


## 2026-12-07 — 性能待办 ② 定案「不做」：mp4 路的 yuv420p→NV12 实测只要 0.53 ms，且 RGA 在本板接不了三平面格式

**问题**：`STATUS.md` §5.2 留着一句「FFmpeg 源（mp4 三路）… `sws_scale` 的 yuv420p→NV12 仍占
≈2~2.5 ms/帧」。这个数字其实是 §5.78 里 **V4L2** 那一路的色转耗时被顺手搬过来的。真动手前
先量**自己这条路**，再确认硬件到底能不能接 —— 两件事都做了，结论是"两头都不成立"。

**一、硬件能不能接：不能**（T12 第 ⑦ 段，真 dma-buf + 真像素）

任何含 `YUV420P` 的组合都失败：源/目标任一侧、MPP DRM / dma-heap `system` / `system-uncached`
三种缓冲全试过（对照的 NV12→NV12 成功）。librga 只回 `improcess: IM_STATUS_FAILED(EIO/驱动失败)`，
dmesg 给出真因：`rga: rga_mm_map_dma_buffer core[4] map dma buffer error!` + `Failed to map
attachment, ret[-5]`。⇒ **三平面格式只能跑 RGA2E(core 4)，而本板 RGA2E 映射不了任何 dma-buf**
（能导 dma-buf 的只有 RGA3 那 4 个 core，且只吃半平面/打包格式）。换缓冲无用 → **不是参数错**，
这条错误方向彻底排除；也解释了 2026-11-11 那批 `imfill / imblend→NV12 / imcvtcolor` 的 EIO（同一根因）。

**二、就算能接，值不值得：不值得**（`/tmp/probe_sws.cpp`，一次性探针、未入库）

| 源 → 目标（1920×1080 I420→NV12） | sws 均值 |
| --- | --- |
| 池块 dma-buf → 池块 dma-buf | 2.92 ms/帧 |
| 池块 → malloc | 2.95 ms/帧 |
| **malloc → 池块（= `transfer_frame()` 真实情形）** | **0.53 ms/帧** |
| malloc → malloc | 0.30 ms/帧 |

慢的是**读** dma-buf（≈1.3 GB/s），**写很快**（≈11 GB/s）—— 所以源是解码器 `malloc` 的 AVFrame 时
本来就只有 0.53 ms/帧，三路满帧 ≈ 0.05 核（0.6%）。真正的大头是**软解本身**和**编码前的整帧
`memcpy`**；前者只能靠 MPP 硬解（出口即 NV12，色转连"存在"都不存在）。

**改了什么**（只有测试与文档，生产代码零改动 —— 这是本轮刻意的边界）

1. `scripts/tests/t12_rga.cpp` 第 ⑦ 段：从"像素断言"改成**期望失败**的断言 —— 本板被拒 → PASS；
   哪天开始成功 → **FAIL + 写明该做什么**（把色转接进 `FfmpegCapture`、本段改像素+耗时断言）。
   即把硬件结论钉成**可执行翻红告警**，而不是只写在文档里。
2. `scripts/tests/run_t12_rga.sh` 断言 5 文案补「YUV420P 按预期被驱动拒」。
3. `src/platform/rga/{README.md,rockchip_rga.cpp}`：实测表加 420P 行；硬约束 4 补根因、新增第 6 条
   （"`YUV420P` 本板不可用，别再试"）。**这一条是给下一个人省时间的**：枚举值是合法值，不写清楚
   一定会有人再试一遍。
4. `src/platform/include/rga_interface.h`：`YUV420P` 枚举注释写明不可用 + 证据指针。
5. `src/platform/capture/ffmpeg_source/README.md` §3：新增第 6 条「色转留 CPU（已定案，别再改）」。
6. `docs/STATUS.md` §5.2：② 从"仍待办"改成"已定案不做"，附两组数字并纠正那个 2.4 ms 的来源。

**验收**：`make` RC=0；`./scripts/tests/run_t12_rga.sh` **PASS=7 FAIL=0 SKIP=0**（⑦ 行
`返回=0（本板期望 0）` / `err=improcess: IM_STATUS_FAILED(EIO/驱动失败)`）。

**没做（写明）**：没改 `FfmpegCapture`；没去追"让 RGA2E 能映射 dma-buf"（要动驱动/固件，
收益 0.05 核，不值）；MPP 硬解另立任务（那才是 mp4 路真正该省的）。

记录：TESTLOG §5.82（L2 · 含两张探针表与"未做"声明）、BUG_CASES §2.49、INTERVIEW §4.60。


## 2026-12-07 — mp4 采集直通硬解：只 demux 的编码包通路 + `MppDecoder` 逐包喂通（T14）

**起因**：mp4 三路的 CPU 大头是「FFmpeg **软解** + `sws_scale`」。同日上一条已经证明色转那 0.53 ms
不值得动，真正该省的是软解本身 —— 板上有 VPU，MPP 硬解出口就是 NV12。但要接硬解，需要的只有一样
东西：**编码包**（H.264/H.265 码流），不需要解出来的那一帧。

**改了什么**

1. **新接口** `src/platform/include/encoded_packet_source.h`（新增文件，上层唯一可见的契约）：

   * `open_demux(src)` —— 只 `avformat_open_input` + 找视频流，**不建软解器**（与 `CaptureInterface::open()`
     的区别就在这一步）；
   * `set_annexb_output(on)` —— 默认开：mp4/mov 的 AVCC（长度前缀 + avcC/hvcC）→ Annex-B，
     并在首包前补 SPS/PPS。MPP 解析器只吃起始码；源本来就是 Annex-B（RTSP / MPEG-TS）时
     该开关无副作用（`h264_mp4toannexb` 会识别并原样透传）；
   * `read_packet(EncodedPacketView*)` —— 阻塞读**一个视频包**（音频/字幕内部丢弃），
     `view.data` 指向源内部缓冲，只在「下一次 `read_packet()` / `close()`」之前有效；
   * `extradata(size_t*)` —— Annex-B 参数集（H264 = SPS/PPS，H265 = VPS/SPS/PPS），给硬解预热用；
   * `CreatePacketSource()` 工厂（`capture_factory.cpp`，目前统一返回 `FfmpegCapture`）。

   单独抽成接口而不是复用 `CaptureInterface`：守 platform 隔离 —— pipeline / 探针只 include 这个头，
   不碰 `ffmpeg_capture.h`（那里 `extern "C"` 拉进一堆 `libav*`）。T14 断言 3 用 grep 把它钉住。

2. **`FfmpegCapture` 同时实现两条正交通路**（`ffmpeg_capture.{h,cpp}`）：`open()` + `read_frame()`
   （软解，旧路径，**行为不变**，T14 断言 3/4 回归）与 `open_demux()` + `read_packet()`（直通，新路径）。
   BSF 用 `av_bsf_alloc/av_bsf_init`（`h264_mp4toannexb` / `hevc_mp4toannexb`），BSF 必须拿到流的
   avcC/hvcC extradata 才能补参数集；建失败只试一次（`m_bsf_failed`）之后原样透传，不每包重试。
   `close()` 一并释放 `m_bsf_ctx` / `m_pkt_out`，并把每流状态复位（否则第二次 `open_demux()` 泄漏）。

3. **解码器接口补两个可选能力**（`decoder_interface.h`，都是**带默认实现**的虚函数，空后端/软解
   后端零改动）：`set_extradata(data, len)`（Annex-B 参数集预热）与 `needs_annexb()`（该后端是否
   要求起始码）。

4. **`MppDecoder` 真吃硬解链路**（`rk_mpp_decoder.{h,cpp}`）：`needs_annexb() → true`；
   `set_extradata()` 缓存参数集，只在**第一次** `decode()` 时拼在包前送一次（幂等、代价几十字节）。

5. **顺手修掉两个真 bug（T14 逐包喂才暴露，都不在上一轮 T13 的覆盖范围内）**：
   ① `MPP_ERR_BUFFER_FULL(-1012)` 是输入 port（`mInputTaskCount = 4` + `MPP_POLL_NON_BLOCK`）的
   **背压**，被当致命错误 → 只有前 4~5 包进得去、P 帧全丢；改成 `SendPacket()` 有界重试
   （`kPutRetryMs = 200`，每轮重新 `mpp_packet_init` + 顺手 `DrainFrames(0)` + `usleep(1000)`，
   超时才认输并打丢包字节数）。② 输出 port 非阻塞时「没帧」返回 **`MPP_OK` + `frame == NULL`**
   （不是 `MPP_ERR_TIMEOUT`），原 `if (!frame) return;` 让 `wait_ms` 形同虚设 → 帧数恒 0；
   `DrainFrames()` 改成「第一帧等到 deadline、取到过帧后非阻塞排空」+ deinit 后清 `frame`。
   原理 → `BUG_CASES §2.50`，面试说法 → `INTERVIEW §4.61`。

6. **顺手订正**：`open()` 的日志原来写死 `HEVC`，T14 走 H.264 时日志把人往错方向带 → 按参数打。

**验收**（新增 T14 `scripts/tests/{run_t14_demux_mpp.sh,t14_demux_mpp.cpp}` + `test_demux_mpp` target，
注册在 `src/platform/CMakeLists.txt`，同 `test_adapters` 手法）

| 项 | 结果 |
| --- | --- |
| `make -j8` | RC=0 |
| `run_t14_demux_mpp.sh` | **PASS=4 FAIL=0 SKIP=0**（静态 3 条 + 动态 1 条），探针内层 **12 条全 PASS** |
| 其中关键 3 条 | mp4 → 编码包 → 硬解出帧且尺寸 = 1920×1080、Y 抽样非一色；`set_extradata()` 预热后**剥掉内联 SPS/PPS 仍能解**；旧软解路径 `open()+read_frame()` 不回归 |
| `run_t13_adapters.sh` | **PASS=6 FAIL=0 SKIP=0**（改 `SendPacket`/`DrainFrames` 没弄坏编→解回环） |
| `make test` | 11 → **12** 个脚本，RC=0 全绿（明细 TESTLOG §5.83） |

**边界（写明没做）**：① **没有节点在用这条通路** —— `module_vi` 仍是 `CaptureInterface::open() +
read_frame()`（软解），要把 mp4 路切到「demux → `MppDecoder` → 池块」还得给节点加一次后端二选一 +
帧内存归属（MPP 出的是 `FrameBuffer` 自有内存，不是池块），属独立任务；② 只验了 H.264 mp4
（`config/2.mp4`），H.265 mp4 未测；③ RTSP/TS 源没测（`set_annexb_output` 对它们理论上是透传）；
④ 没做 EOS flush / 动态分辨率重配。

记录：TESTLOG §5.83、BUG_CASES §2.50、INTERVIEW §4.61；接口与实现说明更新在
`src/platform/include/README.md` §1、`src/platform/decoder/README.md` §1/§3/§4、
`src/platform/capture/ffmpeg_source/README.md` §2/§5、`scripts/tests/README.md` §1。


## 2026-12-08 — ch0「底部横条纹闪烁」逐级排除；修推流时间轴（单位/帧边界）与编码器 `ver_stride` 对齐

**起因**：用户报 P0 —— 0 通道镜头移动时底部横条纹闪烁。链路 `dev:/dev/video0`（640×480 YUYV@30）
→ RGA 色转+缩放 1080p → OSD 标题 → H.265(FIXQP33/4096k) → RTSP。

**先取证后动手**：写了 5 个一次性探针（都在 `/tmp`，未入库）把"哪一级是脏的"钉成数据 ——
V4L2 90 帧（满帧 / 0 ERROR / 0 跳号）、RGA 哨兵探针（1080+540 行全写满）、60 帧时域探针
（每行都在更新，底部 `temporal≈0.47`）、同源 `sws_scale` 对照（梳状度 2.76 vs 2.48、行均值剖面与
自相关逐项一致）、编码器底部标记探针（60 精确保留）、真实运动素材编解码保真（逐 64 行 ≤2.35，
最大在顶部）、MPP 缓冲抢占压力测试（3 线程抢块 + 主线程编 30 帧，零异常 ⇒ `mpp_buffer_put`
早于 `encode_put_frame` 安全，**不动**）。结论：采集 / RGA / 编码 / 池内存都干净，缺陷在推流侧与编码器。

**改了三处（同源：帧边界 + 单位 + 行对齐）**

1. `pipeline/module_push/module_push.{h,cpp}`：删除 `frame_interval_us_`；`sendFrame()` 改为**只累积**
   进 `pending_encoded_`（录制与推流共用一份整帧码流）；新增 `push_frame_to_rtsp()`，在
   `run()` 里 `enc_->encode()` 返回后**按帧**推一次，时间戳 `pts_ms = frame_index_ * 1000 / fps`
   （毫秒、整数精确、严格单调、按帧自增、不用系统时钟）。
2. `platform/encoder/rk_mpp_encoder.{h,cpp}`：新增 `m_hor_stride/m_ver_stride`（`align(w,128)` /
   `align(h,16)`，1080 → **1088**），`prep:hor_stride/ver_stride` 与 `mpp_frame_set_*_stride`
   **用同一对值**；`encode()` 按对齐尺寸 `mpp_buffer_get`，改为**逐行逐平面**拷贝，
   padding 列与尾部 padding 行先填标准黑（Y=16 / UV=128）。
3. 文档：`module_push/README.md` §4（时间戳单位 / 帧边界）、`platform/encoder/README.md` §3
   （对齐与越界读）。

**验收**：`make` RC=0；编码保真与修前**逐字节同尺寸**（`101380` B、max 2.35、mean 1.06），
底部标记仍 60；真跑 4 路录 ch0 6 s：181 包、步长 `2970×119 / 3060×60 / 720×1`、**非正步长 0**、
声明时长 6.01 s ≈ 30 fps、`ffmpeg -loglevel verbose` **无** `non monotonically increasing dts`
（修前是 90 tick + 满屏重复告警）；`make test` **RC=0（12 脚本、0 条 `[FAIL]`）**，逐脚本计数与基线一致
（T3=116 / T5=65·SKIP2 / T8=20 / T11=115·SKIP2 / T12=7 / T13=6 / T14=4）。

**边界（写明没做）**：① 静态场景下"底部横条纹"本身**没有复现**（相机不能由我移动）——
三处修复都是"实证缺陷"，若用户侧仍能看到，下一步按「录 20 s + 摇镜头」的时域数据判定
采集侧还是推流 / 播放侧；② 该 UVC 机芯**没有** `power_line_frequency`（只有亮度 / 对比度 / 饱和度 /
色调 / 白平衡自动），50 Hz 工频横带不在软件可解范围；③ 没把"一帧多包"做成可复现用例
（当前编码配置恒 1 包/帧），只在代码层面把帧边界收口。

记录：TESTLOG §5.84、BUG_CASES §2.51、INTERVIEW §4.62；现状回写
`docs/HANDOFF.md` §0 事实卡 / §1.2 / §1.9、`docs/STATUS.md` §4.1/§4.2。


## 2026-12-08 — 「延迟好几秒」定位为**起播落后**：`push.gop` 从未接线（IDR 5 s → 1 s）+ 作废两轮延迟测量

**起因**：同日上一轮「推流时间轴 / 编码器对齐」修完后，用户报「延迟非常高，几乎好几秒钟」。
这一轮先建可信量法，再改代码，最后**把自己前两轮的测量结论作废掉**。

**1. 量法（三轮，只有第三轮可用）**

- `ffprobe format=duration` → +3.00 s / +2.57 s：**作废**。两个实例日志里都有
  `rtsp server create fail code:-99`（8550 被残留 `evs_media` 占着），拉到的是**别人进程的流**
  （690 帧 / 22.99 s 媒体只花 20.04 s 墙钟 = 34.4 fps，而配置写 30）。
- `ffmpeg -progress pipe:1` 采样 → +0.6~1.8 s：**作废**。管道采样有缓冲，采样点与真实进度不同步。
- `ffmpeg -t 5 -c copy -f null -` + 墙钟 → 采用，并**限定它能得出什么结论**（见 3）。

**2. 4 分钟长跑（干净实例，`gop=30`）**：落后量 −0.14 / +0.64 / +0.40 / +0.77 / +0.55 s，
**不随运行时长增长**、媒体时钟斜率 **1.01×** ⇒ 证伪"时钟漂移"。同期 29.81~29.85 fps、
节点合计 12~15 ms、首尾跨度 ≈45 ms（管线内无积压）。

**3. 干净 A/B（`gop=150` 走 8560 端口 vs `gop=30` 走 8570 端口；先 `ss -lnt` 自证端口空闲、
起服务后 `grep 'server create fail'` 自证没被占坑）**：两腿落后量**几乎一样**
（0.788/0.012/−0.023/−0.048 vs 0.662/0.011/−0.050/−0.003）⇒ 这个量算的是**媒体时钟斜率**、
不是"接上那一刻落后多少"（`-t N` 从"客户端收到的第一帧"起算，而第一帧是流里的第几秒它不知道）。
`-copyts` 也救不回来（ffmpeg 仍把首包重定基到 `0.023`）。
但同一份抓流给出两条**正面证据**：**首包即关键帧**、关键帧 `pts` = `0.023/1.023/2.023`
⇒ 关键帧间隔**精确 1.000 s**，配置 `gop=30` 真生效；服务端确实"从 IDR 起发" ⇒ 起播偏移 ≤ 一个 GOP。

**4. 代码改动**

1. `platform/include/encoder_interface.h`：`open()` 增第 6 参 `gop`（帧，`<=0` → `fps` 兜底），
   注释写明"GOP 界 = 直播起播落后的上界"。
2. `platform/encoder/rk_mpp_encoder.{h,cpp}`：新增 `m_gop`，`rc:gop` 从写死 `fps*5` 改为 `m_gop`，
   `open success` 日志加 `gop=%d(帧, %.1fs)`；`ffmpeg_encoder`（`gop_size = gop>0?gop:fps`）与
   `null_encoder` 同步签名。
3. `pipeline/module_push/module_push.{h,cpp}`：`gop_`（缺省 30）真正传进 `open()`，`encoder opened`
   日志加 `gop=30(1000ms)`，删掉"预留未生效"的注释。
4. `scripts/tests/t13_adapters.cpp` 6 参调用；文档：`config/README.md`、`config/push.json` 注释、
   `module_push/README.md`、`platform/encoder/README.md`。

**验收**：`make` **RC=0**；`make test` **RC=0**；两腿日志 `gop=150(帧, 5.0s)` / `gop=30(帧, 1.0s)`；
I 帧间隔直方图 **150 ×3 → 30 ×14**；客户端视角关键帧间隔 1.000 s、首包即 IDR；
每腿收尾 `pgrep -af bin/evs_media` 无残留、临时配置 `config/.tmp_*` 已删。

**边界（写明没做）**：① 客户端"绝对晚几秒"**没量出来** —— 本链路画面里没有时间基准，
`-t N` 与 `-copyts` 都被 ffmpeg 重定基挡住；要量请把**手机秒表放进镜头**截图对比（含播放器 jitter buffer，
不在本仓库）；② A/B 显示服务端补缓存两种 gop 下都只有 ~0.7 s（一次性）⇒ **服务端侧没有"好几秒"的来源**，
若用户仍看到好几秒，方向应转向播放器缓存 / 网络；③ gop 只接到 1 s，没继续压到 0.5 s（码率会上升）；
④ `rec.mp4` 只做了抽帧确认，未据此复现延迟。

记录：TESTLOG §5.85、BUG_CASES §2.52（含 §1 索引 B52）、INTERVIEW §4.63。

## 2026-12-08 · 「运动时才有横条纹」= 编码器输入缓冲用了 MPP 默认组（可能 cached）且从不 sync（延迟修好后的收尾）

起因：延迟（上一条）修好后用户报「延迟好了很多，但这个条纹还存在，**只要镜头移动、场景变的地方就会有横条纹**」，
并猜「会不会是硬解没对齐」。

**先证伪「硬解没对齐」**（三条，都不改代码）：① 文件源 1080p 走同一编码器 → `record` 落 fmp4 → **软解**抽帧干净
⇒ 编码/封装这一层没问题；② 池块 `frame_mem.cpp:32` 显式 `MPP_BUFFER_TYPE_DRM`（非 cacheable）⇒ CPU 读不存在缓存陈旧；
③ `v4l2_capture.cpp` 的 RGA 走 `improcess(..., IM_SYNC)`、`QBUF` 在转换之后 ⇒ 相机不覆盖正在转换的缓冲。
再补一条物理判据：pitch/stride 错是整幅斜切/固定错行，**与画面动没动无关**。

**复现**（必须先有运动）：静态场景拍 20 s 段只有 59~79 KB（P 帧 100~250 B），什么都看不出；请用户**平移镜头 15 s**
后段大小涨到 **719~805 KB**（10 倍），抽帧看到 1~2 px 高、几十 px 宽的暗条，平坦墙面最明显；
**抽到 I 帧（帧内编码）也有条** ⇒ 与运动补偿/参考帧/解码器 DPB 无关。

**定位**：`rk_mpp_encoder.cpp::encode()` 用 `mpp_buffer_get(NULL, …)`，MPP 按内核默认优先级自建组
（`mpp_buffer.h`：kernel ≥5.10 = `DMA_HEAP > DRM > ION`），dma-heap 可能 cached；CPU `memcpy` 的 3 MB 还脏在
D-cache 里，VPU 走 DMA 读到**上一帧旧行** ⇒ 码流「旧行+新行」= 横条。静态画面新旧相同所以看不出来。

**改法**：`open()` 建编码器自持的 **DRM** 组（`m_frm_grp`，与池块同类型；建组失败回退默认组并告警）；
`encode()` 从该组取块、拷完 `mpp_buffer_sync_end(buf)` 再 `encode_put_frame()`；
`close()` 与 `open()` 两条失败分支 `mpp_buffer_group_put()`。

**验收**：客观 A/B —— 固定墙面 `crop=700:400:1150:150` 逐帧 `YMIN`：改前 `82 82 90 90 … 83 78`（抖 17 级）
→ 改后 **恒 84**（另一段恒 83）；采集健康度不变（29.81 fps、`vi8≈1.8 ms`）；`make` RC=0、
`make test` **RC=0（12 脚本、0 条 `[FAIL]`，日志 `/tmp/mt_after_fix2.log`）**。

**边界（写明没做）**：① 没单独归因「换 DRM 组」与「加 `sync_end`」各自贡献；② 快速平移 + 高细节内容仍有横向拖影，
那是 FIXQP `qp=33` 的量化/运动补偿损失（判据：**看平坦区**——cache 陈旧在纯色墙面凭空造暗条，量化损失只在纹理/边缘）；
③ 顺带发现未改：ch0 实际 `YUYV 640x480` 采集 + RGA 放大 3 倍到 1080p（该机 `YUYV 1080p` 仅 5 fps、`MJPG` 才 1080p30，
而采集层硬编码 YUYV）；`prep:split_sps_pps` 键在当前 MPP 版本不存在（每次 `open()` 报 `failed ret -1`，从未生效）。

记录：TESTLOG §5.86、BUG_CASES §2.53（含 §1 索引 B53）、INTERVIEW §4.64、`src/platform/encoder/README.md` §3-7。


## 2026-12-08　残影（运动拖影）：采集层补 MJPG + 软解 + 重复帧去重（真 1080p30）

**起因**：横条纹修好后用户把优先级提到「首要解决残影」。方向直觉是编码器 `qp=33`。

**先证伪（三步）**

1. 有真值的文件源（`config/2.mp4` 1080p30）走同一条编码链 → 录回逐帧比：**PSNR Y 36.2 dB / SSIM 0.972**
   ⇒ 编码器只有正常量化损失，**不是残影主因**（不先动 QP）。
2. 段内 pts 间隔 33/34 ms 二值 ⇒ 不是时间戳抖动让播放器重复帧。
3. n=29(P) vs n=30(IDR) 两帧同款（`YAVG=2.3`）⇒ 码流里没有「混进别的帧」。

**再定量（绕开自己的代码直接抓相机）**

- `ffmpeg -f v4l2 YUYV 640x480@30` 6 s + `tblend` 帧间差：**178 帧里 29 帧与前一帧逐字节相同（16%，每 ~7 帧一次）**；
- 换 `MJPG 1920x1080`（`-c copy` 不转码）同样 1/7 重复 ⇒ 相机/驱动行为，与格式无关（弱光凑帧率）；
- `v4l2-ctl --list-formats-ext`：`YUYV 1080p` **5 fps**（USB2 带不动 124 MB/s）、`MJPG 1080p` **30 fps**；
- 采集层 `S_FMT` **写死 YUYV** + 配置只写 `dev:/dev/video0`（`ResolveSrc()` 补 `640:480`）⇒
  「1080p」一直是 **640×480 经 RGA 放大 3 倍**（横向 3×、纵向 2.25×，画幅比例也变）。

**改动**

- `src/platform/capture/v4l2_source/v4l2_capture.{h,cpp}`：
  `MJPG`/`MJPEG` 令牌 → 请求 `V4L2_PIX_FMT_MJPEG`；`EnsureMjpegDecoder()`/`DecodeMjpegFrame()`
  用 libavcodec 软解（MPP 的 jpeg 解码器本机起不来）；`open()` 增加 **S_FMT 回读校验**（静默降级判死）；
  `read_frame()` 对压缩帧**逐字节判重**并丢弃（152 KB `memcmp` ≈ 15 µs）；
  `ConvertYuv420ToNv12()` 手写快路径（Y 256 项 LUT 做 full→limited + UV 交织，**2.35 ms**，只有缩放才回 sws）。
- `src/pipeline/module_vi/module_vi.cpp`：`ResolveSrc()` 注释与错误提示补 MJPG 说明。
- `config/node.json` / `config/node.3ch.json`：ch0 → `dev:/dev/video0:1920:1080:MJPG:30`。
- `scripts/tests/t3_node_json.cpp`：旧断言「ch0 vi.src == dev:/dev/video0」换成
  「必须显式五段 + 含 `:MJPG:`」（原断言会把这次的基线改动判红）。

**量出来的三个数（`/tmp/probe` 探针，不进仓库）**

| 项 | 数 |
| --- | --- |
| avcodec 解 1080p MJPEG | 7.0 ms/帧（`thread_count` 1/2/4/8 无差别） |
| sws YUVJ420P→NV12 同尺寸 | 14.3 ms（写 DRM 14.2 / 写 malloc 14.4 ⇒ **不是非 cacheable 的锅**） |
| 手写 LUT+交织 / 纯拷贝 | 2.35 ms / 1.17 ms |

根因三条：① 假 1080p（写死 YUYV + 默认 640×480）② 相机 16% 重复帧 ③
`install/rk3588/lib/libswscale.so` **无 NEON**（与 `3rdparty/rk3588/ffmpeg/lib` md5 相同）。

**结果**：`vi0` 1.8 ms → **8.1 ms**（多花 6.3 ms 换来真实 1080p），单帧总耗时 15.2 ms，
出帧率 **24.9 fps**（= 相机真实唯一帧率，重复帧已丢），画面文字清晰、比例正确；`make test` RC=0。

记录：TESTLOG §5.87、BUG_CASES §2.54（含 §1 索引 B54）、INTERVIEW §4.65、
`src/platform/capture/v4l2_source/README.md` §2/§3/§5、`src/platform/capture/README.md` §5。

## 2026-12-08　电子变倍：`blit()` 就是 zoom（RGA 探针 → `VpssNode` → T15）

**需求**：用户问「RGA 里有变倍的函数吗？直接在 VpssNode 调用，评估」。

**评估结论**：`plat::RgaInterface` **没有也不需要** `zoom()` ——
`blit(src, srect, dst, drect)` 在 `srect` 与 `drect` 尺寸不同时即为缩放，
一条 `improcess` 同时完成 裁 ROI + 放大 + 色转（`rockchip_rga.cpp:135`），
加专用原语只会让每个平台适配层各写一遍（`rga_interface.h` 的"两个原语"纪律）。
"RKMPI 的 `RK_MPI_VPSS_SetChnCrop`" 路子不可用：`install/rk3588` 没有 rkmpi 头/库，
且 RK3588 没有独立 VPSS 硬件块（ISP 之后就是 VDPU/RGA 封装）。

**实测代价（探针 `/tmp/probe/zoom_bench.cpp`，真实 MPP DRM dma-buf，N=20）**：

| 倍率 | 1.0× | 2.0× | 4.0× | 7.0× | **8.0×** | 对照 same-size | 对照 crop |
| --- | --- | --- | --- | --- | --- | --- | --- |
| ms | 1.21 | 1.69 | 1.72 | 1.74 | **拒单** | 1.24 | 0.37 |

⇒ 缩放几乎免费（成本主要是写满 1080p），**单次放大上限 7×**（8× = `IM_STATUS_FAILED`）。

**落地**（`module_vpss`）：

- 配置 `zoom {ratio 1.0~7.0, cx, cy}`（>4 只告警画质）、`out_frames 2~32`（默认 12）；
- `ZoomRoi()` 纯函数：4:2:0 偶数对齐 + 帧内夹紧 + ≥2×2（违反任一条 = 整帧失败）；
- `process_frame()` = 一条 `blit`，CPU 不碰像素；RGA 后端不可用 → 关变倍 + 告警一次；
- 输出帧从「每块一份」（池 64 块 → **190 MiB**）改为**节点自持 12 帧环**（**35 MiB**），
  以 `FrameRef` 借用视图挂 `out_slot`（`MemMeta` 新增 `FrameRef` + `frame(name)`）；
- `PushNode` 新增 `src_slot`（默认 `nv12`，老配置零变化）+ 取不到时回退并告警一次；
- `need_process_` / `run()` 判据都算上 `zoom_enabled_`（否则只配变倍 = 静默透传）。

**结果**：`vpss0=1.78~1.98 ms`、`实测=24.87~25.68 fps`、`media_rc=0`；
像素判据（同场景连拍两帧 PSNR）**中心 2× 假设 24.0 dB** ≫ 未变倍 11.6 dB ≫ 3× 13.9 dB；
`VmHWM` 开/关变倍都 ≈43 MB（MPP DRM 缓冲 CPU 不落笔，不进 RSS）；
新增 **T15**（`scripts/tests/t15_vpss.cpp` 29 项 + `run_t15_vpss.sh` 配置口径/源码守卫 10 项）
→ **39 PASS / 0 FAIL**；`make -j4` RC=0 / 0 warning；`make test` **RC=0**（0 条 `[FAIL]`）。

**边界（写明）**：变倍流里**没有 OSD 叠加**（链序 `vi→vpss→ai→osd→push`，osd 画在 `nv12` 上、
push 读的是更早的 `vpss_out`）；要"叠加+变倍"把 vpss 挪到 osd 之后（配置一行，未做）。
AI 看的仍是全幅；3 路并发 MJPG + 变倍余量未验；像素级只有真机 PSNR 判据。
默认 `config/node.json` 的 `vpss.enable=false`，基线行为未变。

记录：TESTLOG §5.88、BUG_CASES §2.55（含 §1 索引 B55）、INTERVIEW §4.66、
`src/pipeline/module_vpss/README.md` §2/§2.1/§3.1/§3.2/§4/§5、`docs/HANDOFF.md` §1.9、
`docs/STATUS.md` §1「流水线节点」行。

## 2026-12-09　媒体进程控制命令补齐：OSD 开关 / 变倍 / 录像开关（协议 → 分发器 → 节点）

**起因**：三个需求「osd 开关、变倍命令、录像开关」要能从总线控制，运行期生效、不重启。
开工前核对现状：`osd.enable`（`0x0101`）**已经有**且已接线（`OsdNode::hot_apply_patch`），
真正缺的是**变倍**与**录像开关**，以及分发器里「所有命令都落到 OSD」这个隐含假设。

**协议层（唯一真源 + 生成物）**

- `media.json` 增 `0x0120 zoom.ratio`（int **100…700** = 百分比倍数，`PatchShape::kZoom`）、
  `0x0130 record.enable`（bool，复用 `top_enable`）；命令数 11 → **13**。
- 每条命令增 `"node": "osd" | "vpss" | "record"` → 生成成 `ParamSpec::node`（新枚举
  `cmd::NodeTarget`，`protocol_spec.{h,cpp}`）。**为什么不是分发器里按编号段猜**：
  那是又一处「协议真源之外的知识」，换人加 0x0140 时没人会回来改分发器。
- `gen_protocol.py`：`NODE_TARGETS` 白名单 + `shape=zoom` 的取值约束 + `--emit-md` 多一列
  「落到」；生成物入库、`--check` 无漂移。

**分发器** `media_command_bridge.cpp`：按 `spec->node` 分流到 `OsdNode` / `VpssNode` /
`RecordNode`；`CollectNodes<NodeT>`（channel 过滤口径只一份）与 `ApplyPatchToNodes<NodeT>`
两个模板消掉三份重复循环；OSD 独有动作（`osd.query` / `osd.save`）路径原样保留。

**节点层（关键：谁改"能力位"）**

- `VpssNode`：`hot_set_zoom()` / `hot_apply_patch()` 只写**期望值**（`zoom_want_*` + 互斥锁）
  并置 `zoom_pending_`；`run()` 每帧开头 `reconcile_zoom()` 才去建 RGA / 改
  `zoom_enabled_` / `need_process_` —— 这些是流水线线程判分支用的能力位，跨线程改会出现
  "偶尔一帧不变倍"的半状态。`need_process_` 的表达式抽成 `recompute_need_process()` 只此一份。
  后端不可用时 `hot_zoom_backend()` 让命令**诚实拒单**（不要"回执 ok、画面不动"）。
- `RecordNode`：`hot_set_enabled()` 只改 `std::atomic<bool> live_enable_`；"开/收口"由录制
  线程在帧边界做（关 → `close_segment(true)` 写 trailer + fsync + 原子 rename）。
- `PushNode`：`publish_encoded_packet()` 从「`start()` 扫一次」改成**每帧重算**
  `wants_encoded_packet()` —— 否则运行期开录，push 永不发布编码包（命令 ok、一段没录到）。

**踩到的坑（真机才暴露）**：第一次 E2E，`record.enable=true` 回执 `ok`、`[rec0] 录制已按命令开始`，
但 `[Mp4Muxer] 参数集不完整（h265 需要 VPS+SPS+PPS）` → 一段都没录到。根因：**MPP 只在流
启动后的头几个 IDR 里带参数集**，而默认 `record.enable=false` 时录制节点根本不接触码流。
修法（两层）：`observe_packet()` 关闭期也攒参数集（只读、不写盘）；
`wants_encoded_packet()` 在「参数集没齐」时仍索取码流（攒齐即停，回到零开销；600 帧放弃兜底）。

**结果**：`make -j8` RC=0 / 0 warning；新 **T16** = `test_cmd` 52 项 + 守卫 11 条 → **63 PASS / 0 FAIL**；
真机 E2E 8 条命令回执全对（ok / bad_value 800 / no_channel ch3），运行期开录 13.8 s →
`ffprobe` 可播 `hevc 1920x1080 13.834 s`，变倍 2×→3×→关 全程 `实测≈25 fps`、`vpss0≈1.8 ms`。

**边界（写明）**：命令**不落盘**（重启回配置值）；`zoom.center`（平移）未做命令（节点侧已支持）；
倍率 ramp 未做；`make test` 里 T3 有 1 条 FAIL，原因是工作树 `config/node.json` 的
`vpss.enable=true` 与 T3 断言的基线 `enable=false` 冲突（与本次代码无关，基线取哪种待用户定）。

记录：TESTLOG §5.89、INTERVIEW §4.67、`src/comm/protocol/README.md` §1/§3/§3.1、
`src/pipeline/module_vpss/README.md` §5、`src/pipeline/module_record/README.md` §5、
`src/pipeline/module_push/README.md` §2、`scripts/tests/README.md`、`docs/HANDOFF.md` §1.9。

**同日补记 · 文档全量同步（只改文档，不改代码）**

- `src/comm/protocol/README.md` 新增 **§11 附录：全部命令的发送示例**（13 条命令逐条可复制报文 +
  回执原文 + 9 种失败 `code` 对号入座 + 连发脚本 + "本节不覆盖什么"），并把 §3 表、§5 分发链、§6 限制、
  §8 加命令步骤同步到"`node` 分流"的口径；24 个 payload 对着 `media.json` 脚本化核过（0 不符、13/13 覆盖）。
- 把"**只有 OSD / 五条命令**"这类过期口径在全仓改正（这是本轮最容易漏的一类漂移）：
  `src/main/media/README.md`（分发链 + 已知限制）、`src/comm/README.md`（`MediaParam` 语义）、
  `docs/ARCHITECTURE.md`（`module_vpss` 一行）、`docs/design/DESIGN_IPC.md`（§1 现状注 + §5.3 指针）、
  `docs/ops/COMMANDS.md`（新增 **§2.8 总线下发媒体控制命令**）、`docs/STATUS.md`、
  `docs/interview/INTERVIEW.md` §0.3 第 5 条（`VpssNode` 不再是纯透传）、交付三篇
  （`DELIVERY_OVERVIEW`/`ACCEPTANCE`/`TOPIC_PIPELINE`：脚本数 9 → **14**、断言 ~986 → **~1120**、
  `VpssNode` 边界改写）、`docs/HANDOFF.md` §0/§1.2/§1.4/附录 B。
- 新增 `BUG_CASES §2.56`（录像开关三层快照）与索引 B56；TESTLOG §5.89 加**逐脚本复跑**结果
  （13 套 RC=0、T3 `passes=116 fails=1`、T6 的 MQTT 段需 broker）。
- 顺手把 `config/node.json` ch0 `vpss` 的 `_comment` 从"当前 `enable=false` = 纯透传"改成与
  `enable=true` + `zoom.ratio=2.0` 一致的真实说明（**代码行为未改**）。
- 未做（记在 STATUS §3）：`/tmp/check_doc_examples.py` 没入库 → 文档与真源仍可能再次漂移；
  `OsdParams::Persist()` 关机整体重排 `config/osd.json` 的缺陷未修（独立一轮 + BUG_CASES）。

**同日收口 · T3 的"基线冲突"（`t3_node_json.cpp`）**

- 事实：文档全量同步后逐脚本复跑，唯一红项是 `FAIL : ch0 的 vpss 当前为 enable=false`
  —— 断言过期（写于 `VpssNode` 还是桩的年代），不是回归。**默认基线就此定案**：
  ch0 `vpss.enable=true` + `zoom.ratio=2.0` + push `src_slot="vpss_out"`（= 真机 E2E 验证过的状态，
  `config/node.json` 取值一个字没改）。
- 改法：删 `enable == false` 这条取值断言，换成三条**不随基线变化的不变式** ——
  `zoom.ratio ∈ [1.0, 7.0]`、`(push.src_slot=="vpss_out") == (vpss.enable && ratio>1)`（两侧口径）、
  原有的拓扑位置断言。删 1 加 3，T3 `passes=116 fails=1` → **`passes=118 fails=0`**，
  14 套脚本自此全绿（除 T6 的 MQTT 段需 broker）。
- 档案：`BUG_CASES §2.57` + 索引 B57（同类坑第二次，对照 B45）、`INTERVIEW §4.68`、
  `TESTLOG §5.90`；文档口径回写 `HANDOFF §0/§1.4`、`STATUS`（流水线行 + 测试行 + §3 清单）、
  `delivery/ACCEPTANCE`·`DELIVERY_OVERVIEW`·`TOPIC_PIPELINE`、`ops/COMMANDS §11`、`history/README`。
- 顺带订正：`INTERVIEW.md` 目录与 §4 标题的"53 题"是过期计数（实际 4.1–4.68 连续 **68 题**）。

## 2026-12-09　修 P1：`zoom.ratio` 发回 1.00× 画面冻结（`VpssNode` 透传分支漏挂 `out_slot`）

**症状**：总线下发 `zoom.ratio=100` → RTSP 停在最后一帧；无客户端断流、无服务端报错、
`push` 的"取不到 `vpss_out` 回退 `nv12`"告警一次都没打；再发 `zoom.ratio=250` 立刻恢复。

**根因**（`module_vpss.cpp` / `MemPool.cpp`）：`VpssNode::run()` 的透传分支只
`push_input_pipe(block)`，**不再挂 `out_slot_`**；而槽位挂在**池化块**上、`MemPool::release()`
的 `block->reset()` **不清槽位表**，块被 `ViNode` 重新填了 `nv12` 后仍带着上一轮的
`FrameRef`（指向变倍输出帧环里的某一帧）。`PushNode` 按 `src_slot="vpss_out"` 每帧都**取到非空
旧指针** ⇒ 编码器逐帧编同一张图 ⇒ 画面冻结。即"发布方停止发布 ≠ 下游取不到"。

**改了什么**

| 文件 | 改动 |
| --- | --- |
| `module_vpss.cpp` / `.h` | 新增 `mount_src_as_output(block)`：透传分支把**本帧源帧**以 `FrameRef` 借用挂到 `out_slot_`（零拷贝；`src_slot_==out_slot_` / `enable_=false` 时跳过）；契约 = "只要 `enable_`，`out_slot_` 每帧都指向本帧"；`reconcile_zoom()` 关闭日志改成"切回透传…每帧借用源帧" |
| `run_t15_vpss.sh` | +4d（`mount_src_as_output(block)` 必须存在）、+4e（必须 `set_ptr(out_slot_, new FrameRef(src))` 借用）；3e 配置口径放宽成三段 |
| `t3_node_json.cpp` | 同一条不变式同步放宽成三段（项数不变，仍 118） |
| 文档 | `module_vpss/README` §5 改口径 + 新增"发布纪律"引 B58；`comm/protocol/README` §3.1/§9/§11.11；`config/README` §5.2；`config/node.json` vpss `_comment` |

**为什么改上游而不是给下游加兜底**：`push` 的"取不到才回退"只挡 `nullptr`，挡不住"取到旧指针"；
若改成每帧校验新旧，每个下游节点都得长一份脏检测。补齐上游契约后 `push.src_slot="vpss_out"`
可以**全倍率常驻**，用户改倍率不用再动链路配置（原来文档要求"两处一起改"）。

**结果**：构建 RC=0；T15 **41/0/0**（39→41）、T3 **118/0/0**；真机 2.0×→100→250 全程连续，
抓帧 PSNR 13.49 dB（切变前 46.6 = 没换帧）；1.00× 截图为全幅实时画面。
断言总数 ~1122 → **~1124**，`HANDOFF §0` / `STATUS` / `delivery/*` 已同步。

**记录**：`BUG_CASES §2.58` + 索引 B58、`INTERVIEW §4.69`、`TESTLOG §5.91`；
`INTERVIEW` §4.68 补了一行"该回退告警本身就是缺陷"的后续指针。

### 2026-12-14 · rockit 后端设计稿 `DESIGN_ROCKIT_BACKEND.md`（纯文档，未落代码）

纯文档（L-B 设计稿；**未改代码 / 未改配置 / 未跑构建**）：新增 `docs/design/DESIGN_ROCKIT_BACKEND.md` —— 第二个媒体方案（rockit 后端 VI / VPSS / VGS / RGN / VENC，编译期切换）：`make rockit` = `cmake -B out-rockit -DEVS_MEDIA_BACKEND=rockit` → `out-rockit/bin/evs_media_rockit`。**三条已拍板（用户 2026-12-14）**：① 允许 `VpssNode` / `OsdNode`（以及 `module_vi.cpp::ResolveSrc()` 的 `rk:` 前缀）加 `#if EVS_WITH_ROCKIT` 可选钩子（默认关，native 预处理后逐字节一致）；② rockit VGS 的 `backend()` 返回 `"rockit-vgs"`（t9 / t11 白名单追加）；③ 独立构建目录 `out-rockit/` + 产物 `evs_media_rockit`。**方案要点**：编译期 TU 替换（`rga_api` / `encoder` / `capture` 按宏选 TU，`*_interface.h` 零改动）；VGS、VENC 在 rockit 构建默认 ON；VI 按 `rk:` 源前缀可选；VPSS / RGN 编译期可选、默认 OFF（`GetChnFrame` / RGN 不能回写用户池块 dma-buf）；白名单外零改动（`src/pipeline/**` 仅三处 `#ifdef` 钩子；`src/common` / `src/comm` / `src/upgrade` / `config` / 协议生成物全部零改动）；通信指令 `0x0101–0x0181` / `0x0120`（必须吃满 100–700%）/ `0x0130` / `0x01A0–0x01A6` / `0x0201/0x0202` 语义不变，`evs_comm` 不在 rockit 构建；依赖 `3rdparty/rk3588/rockit-sdk`（`librockit.so` + `rk_mpi_*.h`，`DT_NEEDED librockchip_mpp.so.1`）；验收 `scripts/tests/run_t17_rockit.sh`（待建）；落地顺序 S0 探针 → S1 骨架 → S2 VENC → S3 VGS → S4 VPSS（可选）→ S5 VI（可选）→ S6 RGN（可选）→ S7 文档。**未做**：S0 探针（MB 包装 ↔ VGS 往返 / VENC 1 帧 1 回调 / VPSS 拷贝成本 / RGN 通道 / VI 的 MIPI+ISP 前提）与任何代码。文档同步：`docs/design/README.md`（七篇→八篇）、`docs/README.md` 两处、`docs/HANDOFF.md` §1.4 + §1.9、`.clinerules/00-handoff.md` 跳读表；判级 **L-B**（§0 / §1.2 / 附录 B / `STATUS.md` 不动）。




[返回文档索引](../README.md) · [接手入口](../HANDOFF.md)
