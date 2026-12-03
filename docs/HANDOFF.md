# EdgeVisionService 接手工作流

> **给谁看**：接管本项目的 AI 助手或新加入的工程师。
> **解决什么问题**：切换对话 / 换人后，不用重新读全部代码就能在 10 分钟内安全动手。
> **怎么用**：先读 §0 与 **第一部分（当前项目情况）**，动手前必读 **第二部分（必须遵守的规定）**，具体任务照 **第三部分（操作规程）** 执行。
>
> 本文只写"接手要知道什么、不许做什么、按什么流程做"。
> 架构细节 → [ARCHITECTURE.md](ARCHITECTURE.md)；现状与 P0–P2 问题 → [STATUS.md](STATUS.md)；未来计划 → [ROADMAP.md](design/ROADMAP.md)。
> **事实冲突时的优先级：实际代码 > STATUS.md > ARCHITECTURE.md > 本文 > README > ROADMAP.md。**
>
> 最后更新：2026-11-14；适用分支：`rk3588`；校准点：`f0b7899`（其后新增 `src/comm/`，见 §0 与 §1.4）。
> 纯 `docs:` 提交不算"基线漂移"，不需要回写校准点；只有 `src/`、`CMakeLists.txt`、依赖或构建方式变化时才更新本文。

## 0. 30 秒事实卡（**只想知道现状 → 读完本节即可停止**）

| 项 | 值 |
| --- | --- |
| 项目是什么 | RK3588S 边缘视觉原型：采集 → 内存池 `MemBlock`（块内像素内存 2026-11-11 起由 `common/frame_mem.*` 分配，rk3588 上是 MPP DRM 缓冲）→ `PipelineNode` 流水线 → MPP 编码 → ZLMediaKit RTSP 推流 |
| 主线状态 | 单链路出帧可跑通、进程编排已配置驱动（T5/T6）、**采集源已配置化**（T7：`vi.src` 前缀选后端，4 路同时出帧已实测），未产品化（仍无日志 / 单测 / CI）；mp4 loop 待 T7b |
| 最新进展（2026-11-12，构建入口） | **新增顶层 `Makefile`（薄包装）+ 默认构建目录 `build/` → `out/`**：`make` / `make run` / `make clean`（保留手写 `run.sh`）/ `make distclean FORCE=1`；`.gitignore` 增 `out/`。换目录当场暴露 **P1-2**（`BUILD_RTSP_MODULE` 从未 `option()`，靠旧缓存掩盖）并已修 → `out/lib` 首次全量编译 0 error、含 `librtsp.so`。详见 [TESTLOG.md §5.18](history/TESTLOG.md)、本文附录 B |
| 通信层（2026-11-14 新增，已入库） | 新增 `src/comm/` → `out/lib/libcomm_api.so`：`CommBase` 抽象基类（模板方法 `Init/Start/Stop/Send` + 内部接收线程 + 状态机 + `last_error()`，子类实现 `DoInit/DoStart/DoStop/DoSend/ReceiveLoop` 五个钩子）+ `UdpComm`（POSIX socket/poll，**零第三方依赖**）+ `MqttComm`（libmosquitto **C API** + pimpl；`install/rk3588` 已有 2.0.22）+ 全局单例 `CommManager`（按 `CommType` 工厂、按 name 注册表、统一回调带通道名）。**UDP 与 MQTT 都不需要引入 zltoolkit**（`install/` 无其 C++ 头文件，且违反 §2 红线 2）。★ MQTT 的 `kServer` 不是 broker：libmosquitto 只有客户端 API，「服务端」= 通配订阅 `evs/v1/#` 的**订阅端角色**，broker 是独立进程。验收 `scripts/tests/run_t6_comm.sh` → 43 项全 PASS（MQTT 分支真起 broker 跑通 pub/sub 回环）。**★ 2026-12-03 起 `evs_media` 也已接总线**（命令下行 + 回执，见本表下一行；此前的"媒体进程尚未接总线"已失效） |
| 指令协议层（2026-12-03，**已入库 `43383a2`；`evs_media` 已接总线**） | `src/comm/protocol/`：信封 `cmd_protocol`（**三入口同名重载** `Decode(JsonWire/HexWire/BinWire)` + 二进制 TLV + 整包预算）、参数表契约 `protocol_spec`、**唯一真源 `media.json`**、**生成物 `media_protocol_gen.{h,cpp}`**（枚举 + 表 + 映射，由 `scripts/protocol/gen_protocol.py` 生成，`--check` 判漂移）、媒体段 `media_protocol`（表驱动：加命令 = 改 json + 重跑脚本）。已单独编译验收（4 TU RC=0 / 0 warning，145 项 PASS + 旧测试零回归）。**（2026-12-03「六改」已改）4 个 `.cpp` 已进 `comm_api`、`evs_media` 已订阅 `kMediaTopicCmdWildcard` 且有分发器（`src/main/media/media_command_bridge`）；UDP 帧头/分片仍未实现**。一行摘要与边界 → `docs/history/WORKLOG.md` 2026-12-03 七条；接口/生成流程/线格式/限制/接法 → `src/comm/protocol/README.md` §5/§6/§7/**§10**。TESTLOG §5.42+§5.43+§5.44+§5.45+§5.46+§5.47+§5.48 / INTERVIEW §4.29+§4.30+§4.31+§4.32+§4.33。（以下「补 / 再改 / 三改 / 四改」是当日演变记录，**最终态见本行末尾「五改」**：方向只有 `cmd` / `rpy` / `report` 三个，对应 `commands` / `replies` / `reports` 三张表，`evt` / `events` **已删除**）★ **2026-12-03 补：topic 与上报表也进真源** —— `media.json` 增 `transport{root,cmd,report,evt}` + `events[]`（6 条 `0x01A0`–`0x01A5`，每条带 `suffix`/`qos`/`retain`），生成 `kMediaTopic{Cmd,Report,Evt}` + `MediaEvent` 枚举 + `kMediaEvents[]` + `MediaEventTopic()`；`cmd_protocol` 增 `ParseTopic()` / `CheckTopicComponent()`（topic 第 3 段与信封头 `component` **同源交叉自检**，防跨进程越权）。旧文档里的 `evs/v1/media/cmd/{start,stop,set_osd}` 三个动作名协议里**一个都不存在**（双重寻址 + 真源外手写），已全线改正；`target` 死键删除。43 项新测试 PASS + 4 个负向配置用例全部按预期被抓。★ **同日再改：`ack` → `report`** —— `ack` 暗示"确认收到"，实际承载的是结果（`code`/`err`/`gen`/`dirty`）；`transport` 键、`kMediaTopicReport`、`TopicDir::kReport`、`ReportBody` **全链路一致改名**，旧方向段 `ack` 现被 `ParseTopic` 拒绝（不允许两种写法并存）。★ **同日三改：方向 → 表映射进真源（方案 C）** —— `transport` 从四个裸字符串改为 `{"root":…, "directions":{"cmd"/"report"/"evt": {"segment":…, "table":"commands"\|"events"}}}`：原来 `transport.cmd` 与顶层 `commands[]` **没有任何机器可校验的链接**，读者只能靠「名字像」猜（写成 `command` 也不报错）；方向是**通道**的属性而非消息的属性（同一条命令既走 `cmd` 又出现在 `report` 回带，标在消息上无法表达），与 AsyncAPI 3.x `operations.messages.$ref` / OpenAPI `requestBody`+`responses.$ref` / gRPC `rpc` 同构。生成 `DirectionSpec` + `kMediaDirections[]` + `FindMediaDirection()`；生成期强制「方向键正好三值 / 段名互不相同 / `table` 指向真实存在的表 / **每张表至少被一个方向引用**（死表报错）」四条。测试 43 → **53 项 PASS**（新增 10 条，含 `ToString(kReport)`→`FindMediaDirection`→`commands` 的运行时链路闭环）；6 个负向 json（缺方向 / 表名写错 / 段重复 / 死表 / 未知方向 / 段非法）**全部 exit=2**。★ **同日四改：`report` 拆成 `reply`（命令结果）+ `report`（周期状态）** —— `directions` 变四键 `cmd` / `reply` / `report` / `evt`（**键 = 语义名，段名 = wire 段**：`cmd` / `rpy` / `report` / `evt`，**方向 : 表 = 1 : 1** → `commands` / `replies` / `reports` / `events`）；`replies[]` 与 `reports[]` 是**空表占位**（结果体统一为 `ReportBody` 所以无成员可登记；心跳/统计成员未定），**空表算「表存在」**（生成期「还没内容」≠「表不存在」）；`TopicDir::kReply = 3` **追加在末尾**不重排旧值，`ToString(kReply)` 返回**段名** `"rpy"`；命令结果主题由 `/report` 改为 **`/rpy`**，`/report` 语义改为周期状态上报；`ParseTopic` 拒绝 `reply` 段（不允许键/段两套写法并存）。测试 53 → **62 项 PASS**，7 个负向 json 全部 exit=2。★ **同日五改：`evt` 并入 `report`（方向 4 → 3、表 4 → 3）** —— 原按「跃变 vs 周期」拆的两条上行通道合并为一条：`directions` 只剩 `cmd` / `reply` / `report`（段名 `cmd` / `rpy` / `report`），`events[]` 的 6 条**整体搬进 `reports[]`**（编号 `0x01A0`–`0x01A5` / `suffix` / `qos` / `retain` 全不变），主题从 `evs/v1/media/evt/<suffix>` 改为 **`evs/v1/media/report/<suffix>`**；C++ 侧整体改名（`EventSpec`→`ReportSpec`（字段 `evt`→`id`）、`MediaEvent`→`MediaReport`、`kMediaEvents[]`→`kMediaReports[]`、`MediaEventTopic()`→`MediaReportTopic()`、`FindMediaEvent`/`ParseMediaEvent`/`ValidateMediaEventTable`→`…Report…`、`kMediaTopicEvt` 删除、`kMediaTopicEvtWildcard`→`kMediaTopicReportWildcard`、`TopicDir::kEvt` 删除并重排 `kCmd=0`/`kReply=1`/`kReport=2`）；json 键 `event_segment`/`event_enum`/`event_array` → `report_*`；生成器 `validate_events()`→`validate_reports()`，并新增两条「删干净」检查（顶层残留 `events`/`event_*` → 报错；顶层出现像消息表却没登记 `MESSAGE_TABLES` 的键 → 报错 —— 后者**实测踩出来的**：残留 `events` 键原本**既不报错也不生成**，文件看着还有这张表实际没接线）。测试 62 → **66 项 PASS**，11 个负向 json 全部 exit=2。TESTLOG §5.47+§5.48 / INTERVIEW §4.29+§4.30+§4.31+§4.32+§4.33。★ **同日「六改」：`evs_media` 接上命令通道（首个真正用上协议的进程）** —— 协议层 4 个 `.cpp` 进 `comm_api`（`PUBLIC` 暴露 `src/comm/protocol/`、`PRIVATE` 加 `../common` 给 `json.hpp`）；新增 `src/main/media/media_command_bridge.{h,cpp}`：`CommManager::getInstance()` 建 **MQTT `kServer`** 通道（`kServer` 对 MQTT **不是 broker**，只是"被动收命令的一端"），订阅 `kMediaTopicCmdWildcard`、回执发 `kMediaTopicReply`；**收包回调只拷 payload 入队**（上限 64，满丢最旧），解码/施效/回执全在主循环 `drain()`（回调在接收线程且每对象一条，不能在里面解 JSON + 拿 `OsdParams` 写锁）；链路 = `ParseTopic` → `Decode(JsonWire)` → **`CheckTopicComponent`** → `DecodeMediaCommand` → 按 `channel`/`dynamic_cast<OsdNode*>` 找节点（`0xFFFF` = 全部）→ `hot_apply_patch` / `hot_dump`(只进日志) / `hot_save_now` → `EncodeResultJson` 发 `/rpy`；**`Start()` 失败 = 接收线程没起 = 库内重连跑不到（B19）**，故 `drain()` 里自己按 `reconnect_delay_ms` 指数退避（实测 2→4→8→16→30 s，broker 起来后打「重连成功」）；配置只用环境变量 `EVS_MQTT_HOST`/`EVS_MQTT_PORT`/`EVS_MEDIA_COMM`（加 `global.comm` 段要改 `NodeConfigManager`，属 T2）。板端实测 17 项（改色端到端 / 值校验 / `ch=all` 只命中真有 osd 的 2 路 / 不存在通道 / 跨进程越权丢弃且不回执 / `osd.query` 不回 dump / 运行期 kill broker 自愈 / 启动期 broker 不在退避后恢复 / 有序退出先停通道 / `EVS_MEDIA_COMM=0` 关闭）；`readelf -d libcomm_api.so` 仍无 MPP/FFmpeg/ZLM/rga/pipeline（T8 边界未破）。**仍未做**：`report` 上报的发布路径、`evs_comm` 的转发/分发、`evs_upgrade`。TESTLOG §5.49 ＋ **同日补：`seq=0` = 不要求回执已落地**（`send_result` 唯一出口短路 → 带 `seq>=1` 才回执、回执里带回 `seq`；"不带 seq 也能收到一条无关联号回执"的旧用法失效），契约见 `src/comm/protocol/README.md` §5「回执与 seq」，记录 TESTLOG §5.50 / BUG_CASES B28 / INTERVIEW §4.34 |

| 设备侧 MQTT 服务端（2026-11-30，已入库 `55b7627`） | **MQTT 的「服务端」= broker**，仓库自带 `install/rk3588/sbin/mosquitto` 2.0.22（实测常驻 RSS 636 KB / VSZ 8.6 MB，MQTT 3.1/3.1.1/5.0 + TLS + bridge + `$SYS`）：新增 `config/mosquitto.conf`（`listener 1883 0.0.0.0`，**不带 `-c` 时只监听 127.0.0.1 → 外部 MQTTX 连不上**；首期匿名、`persistence false` 迁就 eMMC、`max_packet_size 1 MiB`、bridge 模板注释）+ `scripts/deploy/evs-broker.service`（`Restart=always`、`Before=evs-media/comm/upgrade`、`WantedBy=evs.target`）+ `Makefile run-broker` + `run-all.sh` 第一步起 broker（端口就绪轮询、复用既有、逆序收尾、`stdbuf -oL -eL` 防日志全缓冲）；`evs.target` 增 `Wants=`、`evs-comm.service` 增 `After=/Wants=evs-broker`（**软依赖**，broker 挂了不连坐）；`install.sh` 6 个 unit + `status` 的 1883 实听检查。**`evs_comm` 自愈**：启动期失败由 `main_comm.cpp` 主循环**指数退避** `Start()`（1→2→4→…→30 s），运行期断开由 `MqttComm::ReceiveLoop` **指数退避** `mosquitto_reconnect`（×2，封顶 `min(max(base×8,5 s),30 s)`，成功后重订阅）。实测：T6 43 项全 PASS；「comm 先起 / broker 后起」第 4 次尝试连上、「broker 中途 kill 再起」仍能收包；`make run-all` 顺序与收尾全 `rc=0`；`install.sh --dry-run` 6/6 渲染 + verify 0 告警。原理见 BUG_CASES §2.19 与 INTERVIEW §4.20 |
| 帧内存池拆库（2026-11-30，**已提交：`14c00ab`**） | **`common_api` 不再带 MPP**：新增 `frame_pool_api`（`MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`；MPP **PRIVATE** 链它、`EVS_FRAME_MEM_MPP` 只给它），`common_api` 只留 crash / configmgr / preprocess。头文件**不搬家**（`MemManager/`、`frame_mem.h` 仍原地，两库都 PUBLIC 暴露同样路径 → 调用方 include 零改动），依赖单向（`frame_pool_api` 不反向依赖 `common_api`，profiler 是 header-only）。使用者按需链：`pipeline_api`（`MemQueue::getBlock/pushFrame`、`FrameBuffer::Allocate`）、`evs_media`（`MemManager::MemInit/FreeMem`）、`decoder`（`rk_mpp_decoder.cpp:104` / `ffmpeg_decoder.cpp:62` 栈上 `FrameBuffer`，析构就要 `FrameMemFree`）。起因：`evs_comm` / `evs_upgrade` 启动也打印 `mpp[..]: mpp_platform: client 12 driver is not ready!` —— 根因是 `libcommon_api.so` 的 `DT_NEEDED librockchip_mpp.so.1`，MPP 的 `INIT_ARRAY` 在 `main()` 之前就跑；**把 `PUBLIC` 改 `PRIVATE` 无效**（`NEEDED` 是链接期事实）。新增 **T8 依赖守卫** `scripts/tests/run_t8_deps.sh`（13 条 `readelf`/`nm -D`/`ldd` 断言，`make test` 自动纳入；做过负向实验：冒充 .so 后 6 条 FAIL，还原后 13/13 PASS）。实测：`libcommon_api.so` 的 `NEEDED` 只剩 `libstdc++/libgcc_s/libc/ld-linux`；`evs_comm` 日志首行变为 `[crash] 崩溃处理已安装…`；T8 12/12、T6 43 项全 PASS；`make run-media` 仍见 `[FrameMem] backend: MPP DRM buffer group (mpp_buffer_get + mmap)` + `[MemManager] FreeMem: 释放 50 块 / 100 个槽位`。原理见 BUG_CASES §2.20 / INTERVIEW §4.21 / TESTLOG §5.34 |
| 叠加节点 `module_osd`（2026-12-02，**已入库：S0–S6**） | 新增 `src/pipeline/module_osd/{module_osd.h,module_osd.cpp,osd_rga.h,osd_rga.cpp,README.md}` = 声明式叠加节点：`set_data` 一次把 JSON 编译成 `std::vector<OsdElement>`（颜色在配置期按 BT.601 有限范围 RGB→YUV），运行期逐帧零解析；五类元素 `text` / `box` / `crosshair` / `track` / `pip`；严格校验（未知字段忽略、已知字段类型/范围/枚举错**整体拒**、错误串带 `elements[2].rect:` 定位）；非法配置或 `enable=false` → **纯透传零开销**（`[osd0] Osd Node 透传`）。`config/node.json` ch0 = `vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`（S4 起 **`enable=true`**：text "CAM0" + crosshair 两个元素在线）。ch1 = `vi1 → osd1 → rtsp1 → print1`（同日新增，走 `general` 分支）。★ **2026-12-02 配置外置**：osd 的 `config` 只写 `{"include": "osd.json"}`，内容在 **`config/osd.json`**（`general` = ch1~ch3 1024×576：text "EVS" + crosshair(512,288) + box；`channels["0"]` = ch0 1920×1080：text "CAM0 1920x1080" + crosshair(960,540)，**命中通道整段替换 general、不合并**）；`NodeConfigManager::ExpandInclude()` 是**通用**机制（任何节点可用；`include` 必须独占该段、不递归、路径相对主配置文件目录；外部文件里的 `${...}` 按该文件根展开；加载打印 `[configmgr] 节点 <where> 的配置来自外部文件 <path> ← <general|channels["N"]>`）。T3 因 B2 段 8 项升到 **116 项**（B24：脚本原写死 `-L build/lib` 链到旧库造成假绿灯，已改 `${BUILD:-out}`）。验收 `scripts/tests/run_t9_osd.sh` → **256 项 PASS**（S1 104 + S2 J 段 47 + S4 K 段 21 + S5 L 段 19 + S6 M 段 65）；T8 13/13（第 13 条断言：`librga` 只随 `pipeline_api` 走，`libcommon_api` / `evs_comm` / `evs_upgrade` 不含）；T3 **116 项**。★ **S3+S4 已完成（2026-12-02）**：`OsdNode::draw_once()`（run() 与 T9 共用的唯一入口）→ `draw_frame()` → `draw_element()` 只做"配置 → `pre::` 结构体"的翻译，五类元素全部落到 `pre::FrameDrawer` / `pre::OsdRenderer`（text 需 `BUILD_FREETYPE_OSD=ON`，缺字体只跳文字）；★ **S5 已完成（2026-12-02，PiP 换 RGA 两段式）**：新增 `src/pipeline/module_osd/osd_rga.{h,cpp}`（pimpl 封装，头文件不出现 im2d 类型；`EVS_ENABLE_RGA` 宏切 CPU/RGA，`imcheckHeader()` 启动即查头/库版本）；`draw_pip()` = `imcrop`（裁到私有 `pip_buf_`）→ `improcess`（独立 `srect`/`drect` 贴到目标偏移），失败只告警一次并回落 CPU（`pip_copy_cpu()`，S4 原实现未改）；门禁 `engine.rga_pip && fb.fd()>=0 && rga_.ready() && 框宽>=68 && 目标框整体在帧内 && pip_buf_ 就绪`。★ **S5 探针纠正 S0 的理解**：`imcrop(src,dst,rect)` 的 `rect` **只约束源**、图像固定落 dst 原点（S0 探针 dst 与 src 同尺寸才让"落点=裁剪偏移"的假象成立）；另测出两条驱动下限：**rect 宽 < 68 一律 EIO**（`kRgaMinRectWidth`，窄于此直接走 CPU）、**中转缓冲 stride 必须 16 对齐**（`kPipBufStrideAlign`，68 宽按 80 分配；stride=68 失败、80 通过且像素一致）。可观测：加载时 `[osd0] PiP 后端: rga（…）`，代码里 `pip_backend()` / `pip_stats(){cpu,rga,fallback}`（CPU 兜底后画面同样正确，只比像素证明不了硬件活着 —— B24 同源教训）。验收 T9 **191 项 PASS**（L 段 19：L5「同一帧同配置，RGA 与 CPU 各画一次整块 `memcmp` 相同」、L6 锁 stride 对齐、L3b/L4 锁"该走 CPU 时必须 CPU"）+ 真实链路 `file → osd(pip 320×180) → record{nv12}`（`osd0` 0.76~1.20 ms/帧、24fps 不掉帧、录像帧 312×172 区域 Y/UV 0 差异）。原理 BUG_CASES §2.25 + M19/M20 / INTERVIEW §4.27 / TESTLOG §5.39。`enable=false` **一个像素都不读写**（T9 K2 `memcmp` 全帧 0 差异）。S4 阶段（当时 172 项）的**帧级目视验收**（`file → osd → record{nv12}` 录 10 s，第 60 帧逐像素采样：box 976 / crosshair 156 / track 471 / pip 边框 396 / 白字 149 命中，bbox 全部落在配置坐标；PiP dst 内部与 src **33728 像素 0 差异**；`enable=false` 负向对照五项命中全 0）；真实配置 1080p `osd0` **0.94~1.54 ms/帧**、链路 29.2~30.4 fps 不掉帧；默认构建（`BUILD_FREETYPE_OSD=OFF`）RC=0、0 warning。顺带修 `draw_banner()` 底条漏乘 `scale`（BUG_CASES §2.23）。★ 板端 RGA 探针结论（**决定"谁画"**）：`imcrop` 1:1 可用（640×360 = 0.124/0.210 ms、1080p = 0.775/1.269 ms，像素逐行校验一致），其余 `imfill`/`imfillArray`/`imrectangle`/`imblend`(→NV12)/`imcvtcolor`(NV12↔RGBA) **全 EIO**（dmesg `Failed to map attachment, ret[-5]`，dma-buf 映射失败而非参数错）→ **只有 PiP 走硬件，文字/框/十字/半透明混合全 CPU 直写 NV12**；`engine.blend` 的 `auto/cpu/rga` 当前等价。设计见 [DESIGN_OSD.md](design/DESIGN_OSD.md)（§2.4 S5 探针 · §6 S5 已完成 · §9 S6 参数对象）、原理 BUG_CASES §2.21+§2.22+§2.23+§2.25（M19/M20）/ INTERVIEW §4.22+§4.23+§4.24+§4.27+§4.28 / TESTLOG §5.35+§5.36+§5.37+§5.38+§5.39+§5.41。★ **S6 已完成（2026-12-02，参数对象 + 运行期热更 + 关机回写）**：新增 `src/pipeline/module_osd/osd_params.{h,cpp}`（`OsdElement`/`OsdConfig` 搬来 + 元素 `id`/`id_explicit` + `ParseOsdSegment()` + **`OsdParams`**：`Load`/`snapshot`（COW `shared_ptr<const OsdConfig>`）/`ApplyPatch`/`SetEnabled`/`SetElementEnabled`/`SetElementColor`/`Dump`/`dirty`/`Persist` + `WriteFileAtomic`）；`ExpandInclude()` 注入 `_include_file`（realpath 绝对路径）+ `_include_key`（`channels/<ch>`/`general`/空）；节点侧 `run()`/`draw_once()` 每帧取快照、`stop()` 里 `Persist()`（**只在 dirty 时写**，`.tmp`+fsync+rename+fsync dir + 写前自检 + 旧段 `_comment` 保留 + 内联配置明确拒绝）、新增 7 个线程安全 `hot_*` 入口（整节点/单元素/颜色/通用 patch/`hot_dump`/dirty·目标查询/`hot_save_now`）；patch = `{enable, src_slot, font, engine, elements[{select:{id|type|index},…}]}`，无 `select` = 追加、`"remove": true` = 删除（删除延后到合并结束），任何一步失败整条回滚；`config/osd.json` 元素加显式 `id`。验收 T9 **256 项 PASS**（M 段 65 项：`enable=false` 整帧 memcmp 0 差异 / 三 selector 开关元素 / 改色逐分量一致 / 非法 patch 原子回滚 / 回写"注释保留+其它段不动+无 .tmp+往返一致" / `stop()` 自动回写 / 并发 300 次不撕裂）、T3 116、T8 13/13、真实 `evs_media` 打印 `[OsdNode] 参数回写目标: …/config/osd.json ← channels/0` |
| 崩溃现场采集（2026-11-14，已入库 `f0b7899`） | 新增 `src/common/crash/crash_handler.{h,cpp}`：致命信号 → 写 `crash/crash_<app>_<pid>_<epoch>_sig<N>.log`（程序 / signal / 故障地址 / `pc sp lr fp` / 业务 tag / 调用栈）→ **解除该信号屏蔽后重抛** → 内核按 `core_pattern` 落 core；`std::set_terminate` 抓未捕获异常。构建侧未指定时默认 `RelWithDebInfo`（`-g`）+ `-fno-omit-frame-pointer` + `-rdynamic`。诊断脚本 `scripts/coredump/{enable_coredump,symbolize_report,analyze_core,gcore_now}.sh` + systemd 单元。实测：探针 `probe_rc=139` 出报告 + core（gdb 读到 `chain_id=7` / `f={1920,1080,"vi0"}`）；真实 4 路 `SIGQUIT` → `RC=131` + `out/core.75879`（353 MB、24 线程全解析）。详见 [COMMANDS.md §11](ops/COMMANDS.md)、[TESTLOG.md §5.19](history/TESTLOG.md)、BUG_CASES B12/B13 |
| RGA 实测（2026-11-11，**纯文档**） | `6d3f985`：**RGA 消费池块（MPP DRM 缓冲）的可行性已实测通过** —— `mpp_buffer_get_fd` → `importbuffer_fd` → `wrapbuffer_handle`，无需物理地址 / 无需 memcpy / 无需 flush；`imcopy`（字节不一致 0）/ `imcvtcolor` / `imresize` / `imcrop` / `improcess`（裁剪+缩放、指定位置贴图）均可用。三条硬限制：**矩形宽 < 68 被 RGA3 拒绝**（高度无下限、面积无关、宽度须偶数）、`imblend()` 无 rect 参数须改用 `improcess`、alpha 混合输出值待标定（叠字仍走 CPU）。**未改一行代码**（★ **2026-12-02 复测只复现出 `imcrop` 1:1**：`imfill` / `imfillArray` / `imrectangle`（含 `thk=-1` 填充）/ `imblend`→NV12 / `imcvtcolor` NV12↔RGBA **全部 EIO**，dmesg 为 `Failed to map attachment, ret[-5]` + `rga_mm_map_dma_buffer core[4]`（dma-buf 映射失败）；`wrapbuffer_virtualaddr` + `imfill` 还在 libRGA 内 SIGSEGV。两次探针的缓冲/句柄类型与库来源不同、**未做二分**，所以文档不写"RGA 不能填充"，只写"本仓库当前路径下不可用"——见 TESTLOG §5.35、[DESIGN_OSD.md](design/DESIGN_OSD.md) §3）；实现要点与落地顺序见 [STATUS.md §5.2](STATUS.md)，实测证据见 [TESTLOG.md §5.17](history/TESTLOG.md) |
| 升级骨架（2026-11-15，已入库 `017b19d`） | 新增 `src/upgrade/` → `out/lib/libupgrade_api.so`（`upgrade_types` 状态码 · `manifest` 清单解析+semver+兼容性+路径穿越拦截 · `verifier` SHA-256/Ed25519 + OpenSSL 版本自检 · `fetcher` file/http 取数（`fork/execvp` 调 curl，`.part` + 重试） · `slot_manager` releases/current/previous + 原子写 + 磁盘水位 · `health_check` RTSP URL + TCP 探活）+ `src/main/upgrade/` → `out/bin/evs_upgrade`（`main_upgrade.cpp` 只做 argv/崩溃 handler；`upgrade_service.{h,cpp}` 是状态机真源）+ `config/upgrade.json` + `scripts/tests/{t7_upgrade.cpp,run_t7_upgrade.sh}`。**已实现**：检查（取清单→验签→解析→hw/abi/降级/min_from 判定）、下载、`size_bytes`+`payload_sha256` 校验、槽位原子切换、状态原子持久化、MQTT 命令/事件、`boot_count`、审计日志、`--status/--check/--verify/--rollback/--on-media-started` 一次性动作；**仍是桩**（一律 `E_NOTIMPL`，不假装成功）：解包、逐文件校验、`systemctl`、ffprobe 帧率、旧版本清理、掉电轮转恢复。验收 `run_t7_upgrade.sh` → **146 单元 + 13 CLI 全 PASS**。★ 验签口径 = `openssl pkeyutl -sign -rawin`（**不预哈希**）；★ OpenSSL 默认用 `install/<平台>` 3.5.4（configure 与进程启动都打印版本，系统 3.0.2 不再有机会混入）。详见 TESTLOG §5.25 与 `src/upgrade/README.md` |
| 录像节点（2026-11-30，**已提交：`feat(record)`**） | 新增 `src/pipeline/encoded_packet.h` + `src/pipeline/module_record/{module_record,mp4_muxer}.{h,cpp}`：`record` 节点三种落盘格式（`format` = `fmp4` 默认 / `es` 编码裸流 / `nv12` 原始帧，解析容忍大小写与别名 `mp4`·`raw`·`annexb`·`bitstream`·`yuv`·`rawvideo`，非法值只告警并保留原值）：fmp4 只**封装** push 已有码流（不二次编码）→ 按关键帧切段的 fMP4（`.tmp` + `fsync` + 原子 `rename`，掉电最多丢当前分片）；es = 同一路 Annex-B 原样追加成 `.h265/.h264`（零封装开销，段首强制补 VPS/SPS/PPS 保证每段独立可解，无时间戳/索引、不能拖进度）；nv12 = 不经编码器，直接落上游 `"nv12"` 槽位的原始帧成紧凑 `.nv12`（stride≠width 时逐行剥 padding）+ 同名 `.json`（宽高/帧数/时长/估算 fps/`ffplay` 命令），按 `segment_seconds` 在帧边界切段；`PushNode::start()` 扫下游 `wants_encoded_packet()`（`nv12` 返回 false → 不发布、零额外拷贝），仅当本链有录制节点时才把每帧 Annex-B 挂到块上的 `"encoded"` 槽位（无录制零开销）；`NodeFactory` 注册 `record`、`PipelineBuilder::is_sink_type` 增 `record`；`config/node.json` ch0 = `vi → vpss → push → record → print`（`dir=recordings` / `segment_seconds=300` / `retention_days=7` / `min_free_mb=512` / `min_free_mem_percent=20`）。保留策略：`max_files` / `retention_days` / 磁盘水位 / 内存水位（`/proc/meminfo` 每秒最多读一次）。实测：文件源 5 段 `hevc 1024x576` MP4（每段 5 s / 120 帧，受 MPP 实际 `gop=120` 限制）、SIGINT 末段原子收口、`max_files=2` 清理生效（TESTLOG §5.28）；新增代码裸 include FFmpeg 曾导致 `evs_media` 链接失败，已按工程约定改成 `extern "C" { … }`（BUG_CASES B15）。★ `segment_seconds` 只是下限（`gop` 未接线：1080p30 → gop=150 → 5 s 段）；`dev:/dev/video0` 单路 1080p 录像**已实测**（默认配置 10 s → 1 段 `hevc 1920x1080` / 282 帧 / 9.47 s / 162 KB，`rec0` 0.03 ms·帧⁻¹，SIGINT 收口）；**4 路并发录像**、`retention_days`、`min_free_mb`、`min_free_mem_percent` 分支未实测；**三格式落盘已实测**（ch1 文件源 1024x576@24 各跑 7~9 s）：fmp4 2 段（`ffprobe` `hevc 1024x576`、120 帧、可解码）/ es 2 段 `.h265`（`xxd` 段首 `VPS→SPS→PPS→IDR`、首段 120 帧、两段都能独立解码）/ nv12 4 段（`ffmpeg -f rawvideo -pixel_format nv12 -video_size 1024x576` 解码 OK，`.json` 里 `frames`/`duration_seconds`/`fps_estimated≈24` 正确，`max_files=2` 连带删 `.json` 不留孤儿），`format=mp4` 落到 fmp4、`format=xyz` 告警并保留 fmp4（TESTLOG §5.30）；**2026-11-30 全仓改名 `moudle_*` → `module_*`**（节点目录/源文件/头保护宏，测试见 TESTLOG §5.29）；**同日检查分析修 6 项**：磁盘/目录检查失败 5 s 退避（nv12 逐帧 `statvfs` + 日志刷屏，4 s 93 行 → 1 行）、es 参数集不齐不开段、0 帧段丢弃、保留同秒 tie-break（mtime 相同按文件名）、sidecar 增 `decode`（ffmpeg 命令；本机 `3rdparty` 无 `ffplay`）、内存水位日志打印真实阈值；7 个补测场景（`vi → record(nv12)` 不依赖 push、`push.enable=false` 下 fmp4/es 均可录、`max_files` 删序、磁盘不足、内存不足、es 缺编码包负向）见 TESTLOG §5.31 |
| 分支 / 基线 | `rk3588`（跟踪 `origin/rk3588`）· **代码校准点 = `43383a2`（`feat(comm)`，2026-12-03：指令协议层 + `evs_media` 命令通道，回执 `seq >= 1` 才发）；前一个 = `97a84af`（`feat(osd)`，2026-12-02：OSD S0–S6），再前 `14c00ab`（`build(deps)`，2026-11-30：拆出 `frame_pool_api` + T8 依赖守卫）**；远端 `origin/rk3588` = `d71be99`（2026-12-03 已推送 `97a84af..d71be99` 共 3 笔：`feat(comm)` / `chore(rules)` / `docs:`；其后的纯 `docs:` 回写不改变代码校准点）· 领先笔数以 `git log --oneline origin/rk3588..HEAD` 为准（收尾时为 0）· 再前校准点 `4842da3` / `45466ae`（`flush`：注释掉历史兼容壳 `EdgeVisionService` 的 CMake target（`src/main/CMakeLists.txt`）、把 `config/2.mp4`（32.6 MB）提交入库、根 README 增 ffplay 拉流 demo；**`make`/`make run` 不再重建该壳**，`out/bin/EdgeVisionService` 为旧产物）· 前一代码校准点 `017b19d`（2026-11-15：升级骨架 `src/upgrade/` + `evs_upgrade` + 三进程 systemd unit `scripts/deploy/` + `make run-all`；再前 `422b2c4` = ZLM 日志级别 error-only，再前 `0117907` = 2026-11-14 `comm:` 通信层 + 进程拆分；`c61dc21` 只改 `Makefile` + 文档、`7d5d222` 为根 README 同步）· 工作树**干净**（`config/2.mp4` 已随 `45466ae` 入库、32.6 MB，不再是"未跟踪"；按"C 接受现状"处理）· 更早校准点 `f0b7899`（崩溃现场采集：`crash_handler` + 默认 `RelWithDebInfo` + `-fno-omit-frame-pointer` + `-rdynamic` + `scripts/coredump/*` + `scripts/run/{out,build}/start.sh`）、再前 `45a070c`（顶层 `Makefile` 薄包装 + 默认构建目录 `out/` + 修 P1-2 `option(BUILD_RTSP_MODULE ... ON)`）、`12f5480`（帧内存改由 MPP DRM 缓冲提供：新增 `common/frame_mem.{h,cpp}` 唯一分配边界，`Allocate()` → `mpp_buffer_get`+`mmap` / `Release()` → `mpp_buffer_put` / `FreeMem()` 末尾 `FrameMemDeinit()`，非 rk3588 仍 `new[]`）、`15cf975`（P0-9 / P0-11 修复 + P0-10 ①② RAII 收口）、`114c94d`（P0-14）、`c557d89`（P0-13）、`eac4bb0`（T7 + P0-2）、`29ab58b`（T6）；只改文档 / JSON 注释的 `docs:`、`config:` 提交不算漂移） |
| 构建（已实测通过 2026-11-14） | **`make`**（顶层薄包装 → `cmake -S . -B out` + `cmake --build out -j"$(nproc)"`；默认构建目录 **`out/`**，`build/` 为历史目录）。**进程可分别编译**（2026-11-14 起，2026-11-15 增 `upgrade`）：`cmake -S . -B out -DEVS_PROCESS=media\|comm\|upgrade`（可逗号组合；**不指定 = `all`**：`evs_media` + `evs_comm` + `evs_upgrade` （★ 历史兼容壳 `EdgeVisionService` 的 target 已在 `45466ae` 注释掉、不再编；`out/bin/EdgeVisionService` 为旧产物））、`make media` / `make comm` / `make upgrade`（只编某一个 target，无需重新 configure）、`make proc PROC=comm`（改默认进程集，写进 `out/CMakeCache.txt` 持久生效；`make info` 可查当前值） |
| 开机自启 | **broker + 三进程 = 6 个 unit**（2026-11-30 起）：`sudo scripts/deploy/install.sh install`（渲染 `scripts/deploy/` 的 6 个 unit → `enable evs.target` → **先起 `evs-broker`（MQTT 服务端 / mosquitto）**，再 `evs-media` / `evs-comm` / `evs-upgrade`）；`evs-broker` 写 `Before=evs-media/comm/upgrade`，`evs-comm` 写 `After=/Wants=evs-broker`（**软依赖**，broker 挂了不连坐，靠指数退避重试自愈）。先 `scripts/deploy/install.sh install --dry-run` 只看渲染 + `systemd-analyze verify`，`status` 查状态（含 1883 实听检查）、`uninstall` 卸载。历史单进程单元 `scripts/deploy/evs-edgevision.service` 与三进程**会抢 8550**，脚本会告警。见 `docs/ops/COMMANDS.md` §12 + `scripts/deploy/README.md` |
| 冒烟运行 | 媒体进程 **`make run-media`**（等价 `cd out && LD_LIBRARY_PATH="lib:../install/rk3588/lib" ./bin/evs_media ../config/node.json`）；通信进程 **`make run-comm`**（`./bin/evs_comm ../config/comm.json`，无 broker 时按 `reconnect_delay_ms` **指数退避重试**并继续等信号 —— broker 后起 / 重启都能自动连回）；**设备侧 MQTT 服务端（broker）`make run-broker`**（前台起 `install/rk3588/sbin/mosquitto -c config/mosquitto.conf`，`BROKER_CONF=` 可覆盖；MQTT 的「服务端」就是 broker，`evs_comm` 始终是客户端）；历史兼容壳 **`make run`**（`./bin/EdgeVisionService`，与 `evs_media` 同一份 `media_service`，只差崩溃报告里的程序名；**★ 该 target 已在 `45466ae` 注释掉，全新构建目录下 `make run` 会因缺二进制失败，现有 `out/bin/EdgeVisionService` 为旧产物**）；升级进程 **`make run-upgrade`**（`./bin/evs_upgrade ../config/upgrade.json`，默认常驻等 MQTT 命令；一次性动作用 `ARGS`：`make run-upgrade ARGS="--status"` / `ARGS="--check --dry-run"` / `ARGS="--verify=/tmp/manifest.json"`）；**全栈一起跑 `make run-all`**（`scripts/run/run-all.sh out`：**broker 先起**（端口就绪轮询 ≤5 s，1883 已被占用则复用现有 broker）→ media 先起（等日志出现「条链路已启动」）→ comm / upgrade，日志写 `out/logs/{broker,media,comm,upgrade}.log`，Ctrl+C 一次全收（media 先停走 `FreeMem`，broker 最后停）；任一业务进程自己退出即整体收尾并返回非 0，broker 中途挂了只告警；`EVS_BROKER=0` 用外部 broker）；单独调试某个进程仍用 `run-media` / `run-comm` / `run-upgrade`，跟日志用 `make logs`（`tail -f out/logs/*.log`）；清录像产物用 **`make delete-record`**（默认 `rm -rf out/recordings`，含 nv12 的 `.json` 与残留 `.tmp`；`make info` 先看体积，`REC_DIR=` 指别处，`""`/`/`/`.`/`..` 拒绝执行） |
| 两个进程（2026-11-14 拆分，已入库） | **`src/main/media/` → `out/bin/evs_media`（进程 1）**：`media_service.{h,cpp}` 是编排真源（崩溃 handler → `load_with_fallback` → `MemInit` → `build_all` → SIGINT → `stop_all` → `FreeMem`，**日志前缀仍是 `[main]`**），`main_media.cpp` 只做入口；`src/main/main.cpp` 降为兼容壳（`EdgeVisionService`）同样调 `evs::media::Run()`（**★ 该兼容壳 target 已在 `45466ae` 注释掉，不再产出新二进制**）。**`src/main/comm/` → `out/bin/evs_comm`（进程 2）**：读 `config/comm.json` → `CommManager` 建通道 → 统一收包/状态回调打印 → 信号 → `StopAll`+`Clear`；只链 `comm_api`+`common_api`，**不碰 `pipeline`/`platform`**。★ `src/comm/` 仍是**库**（`comm_api`），进程入口在 `src/main/comm/`，两者不是一个目录。**`src/main/upgrade/` → `out/bin/evs_upgrade`（进程 3，2026-11-15 骨架）**：`upgrade_service.{h,cpp}` 状态机（CHECKING→…→COMMITTED / ROLLING_BACK）+ 命令入队后由主线程执行，`main_upgrade.cpp` 只做 argv 与崩溃 handler；只链 `common_api`+`comm_api`+`upgrade_api`。`src/main/test/`（`testnode`）仍不参与构建 |
| 语言 / 环境 | **C++14**（禁用 17+）· aarch64 板端本机编译 · cmake 3.22 · g++ 11.4 |
| 最大问题 | P0 共 14 项（P0-2 / 3 / 4 / 6 / 7 / 12 / 13 / 14 已修复；**P0-5 于 2026-11-10 核实为非缺陷**；**P0-9 / P0-11 于 2026-11-10 修复**，同日 `FrameBuffer` 补 RAII 收口 P0-10 的 ①②；剩 3 项 = P0-1 x86 FFmpeg 路径 / P0-8 解码器写栈 / P0-10 残余（仅 `capacity` 语义）），见 [STATUS.md §4.1](STATUS.md) |
| 硬约束（节选） | C++14 不变 · 不引新库 · 不改目录名 · 取块必有 `release` · **`git push` 前必须先问用户**（2026-11-14）· **修完问题必须把「原因 + 解决措施」写进 `docs/interview/INTERVIEW.md` §4**（2026-11-30） |

## 0.1 按需跳读表（全文约 10k token，**不要默认全文读**）

| 你要做的事 | 读哪些章节 | 大致 token |
| --- | --- | --- |
| 只想了解现状 | §0 事实卡 + §1.2 快照 | ~800 |
| 要动手改代码 | §0 + §1.2 + §1.4 目录 + §1.7 API + **§2 全部规定** | ~4k |
| 修某个 P0/P1 | §1.9 索引表 + §1.5 构建坑 + R1 + R4 + STATUS 对应行 | ~2k |
| 加一个新节点 | §2.4 内存规定 + R2 + §1.7 | ~1.5k |
| **复盘某个 bug 为什么发生 / 面试怎么讲** | 不在本文：用 **`docs/history/BUG_CASES.md`**（原理剖析 + 函数级位置 + 定位手法 + 面试说法；修 bug 后必须追加） | ~1k |
| **终端怎么用 / 关掉多余的集成终端** | 不在本文：用 **`.clinerules/01-terminal.md`**（单 agent 单终端 · 命令自证结束 · 收尾不留后台进程 · 存量清理）+ **`docs/ops/COMMANDS.md` §13** | ~0.5k |
| **某条命令怎么敲 / 怎么看内存 / 怎么写临时探针** | 不在本文：用 **`docs/ops/COMMANDS.md`**（分类命令手册：构建 · 运行 · 看内存 · 临时探针 · 进程端口 · git · 坑表） | ~1.5k |
| **准备面试：项目怎么讲、会被问什么、哪里碰过内核、哪里能练 C** | 不在本文：用 **`docs/interview/INTERVIEW.md`**（高频/核心/深入问答 + 内核边界与不能吹的清单 + C 语言落点与练法） | ~3k |
| 首次全量接手 / 换人 | 全文（约 450 行） | ~10k |

> 章节行号自查（编辑后行号会漂移）：`grep -nE '^#{1,2} ' docs/HANDOFF.md`

> 章节标题自查：`grep -nE '^#{1,2} ' docs/HANDOFF.md`（本文编辑后行号会漂移，先用这条命令刷新再定向读）。
> 需要**文件清单**时看 §1.4，需要**当前状态**看 §0/§1.2，需要**限制**看 §2 —— 这三处覆盖了 90% 的接手问题，不必 `search_codebase` 全仓扫描。

## 0.2 接手三步（新对话开头照做）

| 步骤 | 动作 | 目的 | 耗时 |
| --- | --- | --- | --- |
| 1 | 读 §0 事实卡 + §1.2 快照 | 建立事实认知：分支、环境、构建、主链路 | 1 min |
| 2 | 跑 **附录 A** 的自检命令 | 确认代码与本文描述一致（git / build / 依赖） | 1 min |
| 3 | 动手前读 **§2 全部规定** | 避免违反项目红线（C++14、依赖、命名、git） | 3 min |

**不要做的事**：不要用 `search_codebase` 全仓扫描来"重新了解项目"——文件清单在 §1.4，现状在 §0/§1.2，限制在 §2，索引在 §1.9。

**不知道该看哪个文件？** 直接查 §1.9「任务 → 文件」索引表。

---

# 第一部分　当前项目情况

## 1.1 一句话定位

边缘视觉服务原型：**V4L2/FFmpeg 采集 → 统一内存池 `MemBlock` → `PipelineNode` 节点流水线 → MPP 硬编码 → ZLMediaKit RTSP 推流**。
主目标平台 RK3588S（本机即板端，原生 aarch64 编译）；x86_64 是规划中的开发调试目标，**当前不可用**。

当前阶段：**原型链路已跑通，未产品化**。推流参数已由 `config/node.json` 配置化（旧 `config/push.json` 已迁出；采集源路径已可配，编码 QP 仍未配置化），没有日志/指标、没有单测/CI。

## 1.2 关键坐标（2026-11-30 校准）

| 项 | 值 |
| --- | --- |
| 本地分支 | 只有 `rk3588`，跟踪 `origin/rk3588`；**代码校准点 = `43383a2`（`feat(comm)`，2026-12-03：指令协议层 + `evs_media` 命令通道）；前一个 = `97a84af`（`feat(osd)`，2026-12-02：OSD S0–S6），再前 `14c00ab`（2026-11-30 `build(deps)`：拆出 `frame_pool_api` + T8 依赖守卫）。远端 `origin/rk3588` = `d71be99`（2026-12-03 推送 `97a84af..d71be99` 3 笔）；领先笔数以 `git log --oneline origin/rk3588..HEAD` 为准**（收尾时 = 0）；**工作树干净**，`config/2.mp4`（32.6 MB）已随 `45466ae` 提交入库、不再是未跟踪（按"C 接受现状"处理，不移出索引；`config/test.nv12` 本机已删） |
| 代码校准点 / 最近提交 | **代码校准点 = `43383a2`（`feat(comm)`，2026-12-03：指令协议层 `src/comm/protocol/` + `evs_media` 命令通道（`media_command_bridge`）+ `seq=0` 不回执）；前一个 = `97a84af`（`feat(osd)`，2026-12-02：叠加节点 `module_osd` S0–S6 + T9 256），再前 = `14c00ab`（`build(deps)`，2026-11-30：拆出 `frame_pool_api`（把 MPP 从 `common_api` 剥离）+ 新增 `scripts/tests/run_t8_deps.sh` 依赖守卫）**；前一代码校准点 = `4842da3`（`feat(record)`，2026-11-30：录像节点 `record`（fmp4 / es / nv12）+ 全仓 `moudle_*` → `module_*` + `make delete-record`）与 `55b7627`（`feat(comm)`，2026-11-30：设备侧 MQTT broker，已推送）；**推送状态以 `git log --oneline origin/rk3588..HEAD` 为准（收尾时 0 笔；`97a84af..d71be99` 的 3 笔已于 2026-12-03 推送）**；再前 = `45466ae`（`flush`，2026-11-15：注释掉历史兼容壳 `EdgeVisionService` 的 CMake target、提交 `config/2.mp4`（32.6 MB）入库、根 README 增 ffplay demo）；再前 = `017b19d`（`upgrade:` 升级骨架 `src/upgrade/` + `evs_upgrade` + 三进程 systemd unit `scripts/deploy/` + `make run-all`，2026-11-15）；再前 `422b2c4`（`zlm:` ZLM 日志级别默认 error + `EVS_ZLM_LOG_LEVEL` 覆盖）、`0117907`（`comm:` 通信层 + 进程拆分）、`c61dc21`（`build:` 运行配方加 `exec`，只改 `Makefile` + 文档）、`809c5e7` / `7d5d222`（`docs:` 回写与根 README 同步，不改代码校准点）；再前 `f0b7899`（`feat: 崩溃现场采集`：`common/crash/crash_handler` + 默认 `RelWithDebInfo` + `scripts/coredump/*`）、`c6d040c`（`docs:` 目录分类与脚本归位）、`45a070c`（顶层 `Makefile` 薄包装 + 默认 `out/` + 修 P1-2）、`12f5480`（帧内存改由 MPP DRM 缓冲提供）、`15cf975`（P0-9 / P0-11 + P0-10 ①②）、`114c94d`（P0-14）、`c557d89`（P0-13）、`eac4bb0`（T7 + P0-2）、`29ab58b`（T6） |
| 前几个提交 | `eac4bb0`（`pipeline:` T7 采集源解析 + P0-2）、`33d6690` / `fe48838`（`docs:` / `config:` 纯文档与注释）、`29ab58b`（`main:` T6 重写真实入口）、`3319441`（`docs:` T6 坐标回写）、`b461ece`（`pipeline:` T5 `NodeFactory` + `PipelineBuilder`）、`1402903`（`docs:` T5 坐标回写）、`0635ad1`（`docs:` T3 坐标回写）、`e0ce88f`（`docs:` 坐标回写）、`8d87731`（`config:` 新增 `NodeConfigManager`，T2）、`e9a620c`（`docs:` 坐标回写）、`87127e0`（`rtsp:` 修 P0-6/P0-7）、`e82e39e`（预处理框架 + `VpssNode`）、`d9f5ca2`（多链路设计 + `node.json` + `TESTLOG` 制度）、`7a2055b`（`docs:` 同步 fps）、`d158eca`（P0-3 修 `read_frame` 未归还）、`3ee3913`（报表加实测 fps）、`ccc305f`（`docs:`）、`9678e42`（耗时统计 + `PrintNode`）、`283bab5`（`config/push.json` 配置化，后迁为 `node.json`），再往前 `fa082f7`、`af6b307`、`aa5846d`、`15e4438`、`e30ccb3`、`787edbd`（总数以 `git rev-list --count HEAD` 为准） |
| 远程 | `origin = git@github.com:DIronPacket/EdgeVisionService.git`（SSH，密钥 `~/.ssh/id_ed25519`） |
| 远程其他 ref | `refs/heads/main = b9c39ef`（旧代码，仍含已删除的 media 试验框架）、`refs/tags/base = 90b8c88` |
| 通信层坐标（2026-11-14 新增） | 代码 `src/comm/{comm_types,comm_base,udp_comm,mqtt_comm,comm_manager}.{h,cpp}` + `src/comm/README.md`；构建 `src/comm/CMakeLists.txt`（`comm_api` + `test_comm`）、`cmake/FindMosquitto.cmake`；依赖 `install/rk3588/{include/mosquitto/,lib/libmosquitto.so}`（2.0.22）；验收 `scripts/tests/{t6_comm.cpp,run_t6_comm.sh}`；记录 TESTLOG §5.21。**已随本提交入库** |
| 进程拆分坐标（2026-11-14 新增） | 代码 `src/main/media/{main_media.cpp,media_service.{h,cpp},CMakeLists.txt}`（`evs_media`）+ `src/main/comm/{main_comm.cpp,CMakeLists.txt}`（`evs_comm`）+ `src/main/main.cpp`（兼容壳 `EdgeVisionService`）；构建开关 `src/main/CMakeLists.txt::EVS_PROCESS`（`all\|media\|comm\|media,comm`，默认 all）+ 顶层 `Makefile`（`media`/`comm`/`proc`/`run-media`/`run-comm`/`run-all`）；配置 `config/comm.json`（`channels[]`）；记录 TESTLOG §5.22、`docs/design/DESIGN_PROCESS_SPLIT.md` §2/§7。**已随本提交入库** |
| 升级骨架坐标（2026-11-15，已入库 `017b19d`） | 库 `src/upgrade/{upgrade_types,manifest,verifier,fetcher,slot_manager,health_check}.{h,cpp}`（`upgrade_api`，PUBLIC 链 `common_api` + `OpenSSL::Crypto`）；进程 `src/main/upgrade/{main_upgrade.cpp,upgrade_service.{h,cpp},CMakeLists.txt}`（`evs_upgrade`）；构建开关 `src/main/CMakeLists.txt::EVS_WITH_UPGRADE` + `src/CMakeLists.txt::add_subdirectory(upgrade)` + 顶层 `Makefile`（`upgrade`/`run-upgrade`）；配置 `config/upgrade.json`（§10.2 全字段 + `target`/`comm.protocol`/`source.curl_bin`）；验收 `scripts/tests/{t7_upgrade.cpp,run_t7_upgrade.sh}`（146 单元 + 13 CLI）；说明 `src/upgrade/README.md`；记录 TESTLOG §5.25、`docs/design/DESIGN_UPGRADE.md` §5.4/§10.2/§11。★ OpenSSL 一律取 `install/<平台>`（3.5.4），系统 3.0.2 不许混入 |
| 录像坐标（2026-11-30，**已提交：`feat(record)`**） | 节点 `src/pipeline/module_record/{module_record,mp4_muxer}.{h,cpp}` + `src/pipeline/encoded_packet.h`；三格式：`RecordNode::Format{FMP4,ES,NV12}` + `ParseFormat`/`FormatName`（别名与非法值兜底）· fmp4 = `Mp4Muxer` · es = `open_segment` + `write_es`（`HasNalType` 判重后补 VPS/SPS/PPS）· nv12 = `handle_frame` + `open_nv12_segment` + `write_nv12`（剥 stride）+ `write_sidecar`（`.json`）；`close_segment` 三格式共有（fsync → close → sidecar → rename → `FsyncDir`，失败删 `.tmp` 与 `.json`）；保留/水位按 `IsRecordingName`（`.mp4/.h264/.h265/.nv12`）+ `RemoveRecording`（`.nv12` 连带 `.json`）；接线 `pipeline_node.h`（`wants_encoded_packet()`，`nv12` 返回 false）、`node_factory.cpp`（注册 `record`）、`pipeline_builder.cpp::is_sink_type`、`module_push/module_push.{h,cpp}`（`publish_encoded_packet` / `pending_encoded_`）、`config/node.json`（ch0 `record` 段）；构建 `pipeline/CMakeLists.txt`（2 源文件 + `find_package(FFMPEG REQUIRED)` **PRIVATE** 链）；记录 TESTLOG §5.28、BUG_CASES B15（三格式落盘见 TESTLOG §5.30）。★ 本仓库 `install/<平台>/include` 的 FFmpeg 头**没有 `extern "C"`**，C++ 里必须自己包（`mp4_muxer.cpp` 已改）。实测：文件源 5 段（TESTLOG §5.28）+ **默认配置摄像头路**（`dev:/dev/video0` 640x480 → 1920x1080@30，与 3 路文件并发）录 1 段 `hevc 1920x1080`/282 帧/9.47 s/162 KB，`rec0` 0.03 ms·帧⁻¹ |
| 帧内存池拆库坐标（2026-11-30，**已提交：`14c00ab`**） | 库 `frame_pool_api`（`src/common/CMakeLists.txt` 第 9 段；源文件 = `MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`；MPP **PRIVATE** + `EVS_FRAME_MEM_MPP` 只给它）；`common_api` 只剩 crash / configmgr / preprocess；链接：`pipeline_api`（PUBLIC `frame_pool_api`）、`evs_media`（PRIVATE）、`decoder`（PRIVATE，栈上 `FrameBuffer` 析构要 `FrameMemFree`）；守卫 `scripts/tests/run_t8_deps.sh`（13 条 `readelf`/`nm -D`/`ldd` 断言，`make test` 的 `run_t*.sh` glob 自动纳入）；记录 TESTLOG §5.34、BUG_CASES §2.20、INTERVIEW §4.21。★ 头文件仍在 `src/common/MemManager/` 与 `src/common/frame_mem.h`，`#include` 零改动 |
| 叠加节点坐标（2026-12-02，**已入库：S0–S6**） | 节点 `src/pipeline/module_osd/{module_osd.h,module_osd.cpp,osd_params.h,osd_params.cpp,osd_rga.h,osd_rga.cpp}`（`OsdNode`：`set_data` = `OsdParams::Load()` 编译 `OsdConfig` 快照，`draw_once()` → `draw_frame()` **S4 已接线**；**参数对象 `OsdParams`（`osd_params.*`）**：raw JSON + COW 快照 + `ApplyPatch` / `hot_*` 热更 + `Persist()` 关机回写；PiP 的 RGA 两段式封装在 `osd_rga.*`：pimpl，头文件不出现 im2d 类型）+ 说明 `src/pipeline/module_osd/README.md`（§5 真实错误串 · §6 RGA 探针表 · §9 S4 口径与实测）；构建 `src/pipeline/CMakeLists.txt`（加源文件 + `test_osd`；`find_package(RGA)` 后 `pipeline_api` **PRIVATE** 链 `librga`）；工厂 `node_factory.cpp` 注册 `"osd"`；配置 `config/node.json` ch0 第 3 个节点（**S4 起 `enable=true`**）；验收 `scripts/tests/{t9_osd.cpp,run_t9_osd.sh}`（**256 项**：S1 104 + S2 J 段 47 + S4 K 段 21 + S5 L 段 19 + S6 M 段 65；M 段 = 参数对象/热更/回写）；像素原语在同级 `common/preprocess/frame_drawer.{h,cpp}`、文字排版在 `common/preprocess/osd_renderer.{h,cpp}`；设计 `docs/design/DESIGN_OSD.md`（§2.4 S5 探针（imcrop 语义 + 68/stride16 下限）· §3 RGA-vs-CPU 判据 · §4 取舍 · §5 文件与 JSON · §6 S0–S6 分期 · §7 语义与风险 · §8 已知限制 · §9 S6 参数对象）；记录 TESTLOG §5.35+§5.36+§5.37+§5.39+§5.40+§5.41、BUG_CASES §2.21+§2.22+§2.23+§2.25、INTERVIEW §4.22+§4.23+§4.24+§4.27+§4.28。★ **S3+S4 已完成**：五类元素都真画（text / box / crosshair / track / pip）；**S5 已完成**：PiP 走 RGA 两段式（`imcrop` → 私有 `pip_buf_`（stride 16 对齐）→ `improcess`），门禁含"框宽 ≥ 68、目标框整体在帧内"，失败只告警一次回落 CPU（`pip_copy_cpu()` = S4 原实现），`pip_backend()` / `pip_stats()` 可查后端与计数。★ **2026-12-02 正式配置接入 PiP**：`config/osd.json` 的 `channels["0"].elements` 追加第 3 个元素（`pip`：`src_rect [0,0,640,360]` → `dst_rect [1280,720,640,360]`，白框 2px；同帧自搬运，元素顺序在 text/crosshair 之后 → 右下那份带左上文字，目视即可确认），`general` 不动（1024 宽放不下 x=1280，会整条回落 CPU 反而看不清谁走硬件）；T3 断言随之 `元素数 2 → 3` + 断言第 3 个是 `pip`（**仍 116 项**）。三方实测（同机同时刻 4 路负载，`[print0] osd0` 中位数）：无 pip **3.30 ms** / RGA **4.02 ms** / 强制 CPU（`engine.rga_pip=false`）**6.10 ms** → PiP 增量 RGA ≈ **0.7 ms/帧**、CPU ≈ 2.8 ms/帧，RGA 省约 2.1 ms 且分布更紧（max 6.29 vs 7.76），三组均 29.1~30.7 fps 不掉帧、无回落告警；端到端像素证据（`osd.json` 符号链接正式配置 + ch0 `record{nv12}` 录 10 s）：第 100 帧 dst 内部 vs src **0 差异**（Y 636×356、UV 636×178）（TESTLOG §5.40）。★ **S6（2026-12-02，参数对象 + 热更 + 关机回写）**：`set_data` → `OsdParams::Load()`；`run()`/`draw_once()` 每帧取 `snapshot()`（COW，写时复制）；`stop()` 里 `Persist()` 把**当前参数对象**原子写回 `config/osd.json` 的 `_include_key` 段（只在 dirty 时写、`_comment` 保留、内联配置拒绝）；7 个 `hot_*` 入口供将来的通信指令调用（整节点 / 单元素 / 颜色 / 通用 patch / 回执 / dirty·目标查询 / 立即回写）；T9 **256 项**（M 段 65）、T3 116、T8 13/13、TESTLOG §5.41
| 命令通道坐标（2026-12-03，**已入库 `43383a2`**） | 协议层 `src/comm/protocol/`（信封 `cmd_protocol` · 媒体段 `media_protocol` · 真源 `media.json` · 生成物 `media_protocol_gen.{h,cpp}` · `scripts/protocol/gen_protocol.py`）；媒体侧 `src/main/media/media_command_bridge.{h,cpp}`（订阅 `kMediaTopicCmdWildcard` → `ParseTopic` → `Decode(JsonWire)` → `CheckTopicComponent` → `DecodeMediaCommand` → `OsdNode::hot_*` → 回执 `kMediaTopicReply`）；接线 `media_service.cpp`（建通道 → 主循环 `drain()` → 退出**先** `stop()` 再 `stop_all()`）+ `src/main/media/CMakeLists.txt` + `src/comm/CMakeLists.txt`（4 个协议 `.cpp` 已进 `comm_api`）；运行期配置 = **环境变量** `EVS_MQTT_HOST` / `EVS_MQTT_PORT` / `EVS_MEDIA_COMM`（字段见 `config/README.md` §13）；验收 TESTLOG §5.49 + §5.50 |
| 历史状态 | 本地与远程旧 `rk3588`（`776fb4f`）无共同祖先，已于 2026-11-05 用 `--force-with-lease` 覆盖。旧代码只能从 GitHub 提交页或 `base` tag 追溯，本地已无引用 |

> ⚠️ 因为主干历史已被重写，**任何"重新 clone 后合并"的思路都会失败**，见 §2.6。

## 1.3 环境与工具链

| 项 | 值 | 说明 |
| --- | --- | --- |
| 架构 / 核数 | `aarch64` / 8 核 | 本机就是 RK3588S 板端，非交叉编译 |
| CMake | 3.22.1 | 顶层要求 ≥ 3.16 |
| 编译器 | g++ 11.4.0（Ubuntu 22.04） | `CMAKE_CXX_COMPILER=/usr/bin/c++` |
| **C++ 标准** | **C++14**（`CMakeLists.txt:4`） | **禁止**使用 C++17+ 特性（`std::any`、`if constexpr`、结构化绑定等） |
| 库类型 | `BUILD_SHARED_MODULE=ON` → 自研模块编 `.so` | 产物统一输出到 `out/lib` 与 `out/bin` |
| 依赖位置 | `install/rk3588/{include,lib}` | FFmpeg 5.x、Rockchip MPP、ZLMediaKit(`libmk_api.so`)、RGA(`librga.so`) |
| 交叉工具链 | `cmake/rk3588.toolchain.cmake` | 路径写死 `/usr/aarch64-linux-gnu/bin/aarch64-linux-gnu-g++`，**本机不存在，当前不可用** |
| 被忽略目录 | `out/` `build/`（历史） `install/` `3rdparty/` `bin/` `lib/` `.vscode/` `*.zip` | 见 `.gitignore`；**这些目录里的文件不属于仓库内容** |

## 1.4 目录与模块地图（只列真实存在的东西）

```text
EdgeVisionService/
├── .clinerules/00-handoff.md   # ★ AI 助手自动加载入口（跳读表 + 硬约束 12 条 + 收尾流程；现状只放一行指针）
├── AGENTS.md                   # ★ 跨工具 agent 入口（均指向 docs/HANDOFF.md）
├── CMakeLists.txt              # 平台探测、库类型、全局输出目录、add_subdirectory(src)
├── cmake/                      # 依赖查找：FindFFMPEG / FindMPP / FindZLMediaKit / FindMosquitto / FindRGA + rk3588.toolchain.cmake（说明见 cmake/README.md）
├── config/                     # node.json：v1 多链路（4 路，真实入口直接消费）· osd.json：ch0/ch1 的 OSD 叠加（由 `{"include":"osd.json"}` 外置，规则见 config/README.md §5.7）· comm.json / upgrade.json / mosquitto.conf：通信 / 升级 / broker · push.json：v0 单链路（T8 删除）；本机素材 2.mp4 / test.nv12（2.mp4 已入库，说明见 config/README.md）
├── scripts/                    # 脚本总览见 scripts/README.md
│   ├── tests/                  # 验收：run_t1_zlm_rtsp_key.sh（18 断言）· run_t2_node_config.sh + fixtures/（53）· run_t3_node_json.sh（**116**）· run_t5_builder.sh（64）· run_t6_comm.sh（43）· run_t7_upgrade.sh（146 单元 + 13 CLI）· run_t8_deps.sh（**13** 条 readelf/nm/ldd 断言）· run_t9_osd.sh（**172**）
│   ├── coredump/               # 崩溃现场：check_coredump_env（体检）· enable_coredump（root 开 core）· symbolize_report · analyze_core · collect_core（归档改名带函数名）· gcore_now
│   ├── deploy/                 # 三进程 systemd：install.sh（渲染+装+启停+自检）+ evs.target + evs-broker.service + evs-{media,comm,upgrade,rollback}.service；evs-edgevision.service 为历史单进程单元
│   └── run/{out,build}/start.sh# 一键启动 out/ 或 build/ 里的 EdgeVisionService（ulimit -c / LD_LIBRARY_PATH / EVS_CRASH_DIR / 前台 exec）
├── docs/                       # 总索引 README.md；根：HANDOFF(本文) · ARCHITECTURE · STATUS；
│                               #   design/：ROADMAP · DESIGN_MULTI_PIPELINE · DESIGN_PROCESS_SPLIT · DESIGN_UPGRADE · DESIGN_IPC
│                               #   ops/：COMMANDS(命令手册) · CRASH_DUMP(崩溃全链路)
│                               #   history/：TESTLOG(测试留痕) · BUG_CASES(原理档案)
│                               #   interview/：INTERVIEW(面试手册)
├── install/rk3588/             # 第三方头文件与库（不入库）
├── 3rdparty/{rk3588,x86_64}/   # 第三方源码包（不入库）
├── out/                        # 构建产物（默认，不入库；由 make 生成）
├── build/                      # 历史构建目录（不入库，可删；见 §1.5）
├── Makefile                    # 顶层薄包装：只转发给 CMake，规则不由它定义
└── src/
    ├── README.md               # ★ src 结构总览：构建产物 / 分层依赖 / 帧流动 / 关键类 / 改动落点
    ├── CMakeLists.txt          # add_subdirectory: common · pipeline · platform · comm · main（algorithm / streamer 仍注释）
    ├── common/                 #                      → libcommon_api.so + libframe_pool_api.so
    │   ├── frame_buffer.h      # 多平面 FrameBuffer（data[3]/stride[3]/fmt/size + owned_mem + native；~FrameBuffer() 调 Release 归还，拷贝已删）
    │   ├── frame_mem.{h,cpp}   # ★ 帧内存的唯一分配边界：rk3588 走 MPP DRM 缓冲（mpp_buffer_get + mmap），其他平台 new[]；MPP 头只在本 cpp 里
    │   ├── json.hpp            # nlohmann/json 单头库
    │   ├── configmgr/          # 节点配置管理：node_config.h（数据模型 ImgSpec/NodeDesc/PipelineDesc/GlobalDesc…）· node_config_manager.{h,cpp}（v1 node.json 解析 + 校验 + ${global.*} 展开 + v0 push.json 适配）
    │   ├── profiler/           # 耗时统计：node_profiler.h（NodeProfiler）+ block_profiler.h（get_profiler / RAII 作用域）
    │   ├── preprocess/         # 预处理框架：image_preprocessor（门面：转码+叠加）· frame_converter（格式互转）· frame_drawer（画框/贴图/截图）· osd_renderer（字符叠加）· glyph_source + freetype_glyph_source（点阵 / FreeType 字形）
    │   ├── MemManager/         # MemMeta.h · MemPool.{h,cpp} · MemManager.{h,cpp} · media_define.h
    │   └── crash/              # 崩溃现场采集：crash_handler.{h,cpp}（信号 handler + terminate handler：写报告 + 触发内核 core）
    ├── pipeline/               #                      → libpipeline_api.so
    │   ├── pipeline_node.{h,cpp}   # 节点基类：link_to / push_input_pipe / push_data / m_queue
    │   ├── node_factory.{h,cpp}    # T5：type → 节点对象（单例注册表，内置 osd/vi/vpss/push/print/record）
    │   ├── pipeline_builder.{h,cpp}# T5：PipelineDesc → 已连线链路（拓扑校验 R1–R5 + 装配 + 批量启停）
    │   ├── module_vi/              # ViNode：采集源节点
    │   ├── module_push/            # PushNode：编码 + 推流节点
    │   ├── module_print/           # PrintNode：终点节点，打印各节点耗时与合计
    │   ├── module_vpss/            # VpssNode：中间处理节点（转码+叠加，样板齐全，process_frame 待填）
    │   ├── module_osd/             # OsdNode：声明式 NV12 叠加（text/box/crosshair/track/pip；A/B/C 方案取舍见 DESIGN_OSD）
    │   │                            #   osd_params.* = 参数对象（解析/校验 + COW 快照热更 + 关机回写 config）
    │   └── module_record/          # RecordNode + Mp4Muxer：录像（只封装 push 的 "encoded" 槽位 → fMP4 分段；唯一碰 libav* 的地方；目录/文件名与兄弟节点一致：`module_<type>/module_<type>.{h,cpp}`）
    ├── platform/               #                      → platform_api（INTERFACE 聚合层）
    │   ├── include/            # capture / decoder / encoder / processor 四个抽象接口
    │   ├── capture/            # capture_factory + ffmpeg_source/ + v4l2_source/ + desktop_source/(空)
    │   ├── encoder/            # rk_mpp_encoder（RK 可用）+ ffmpeg_encoder（x86 未完成）
    │   ├── decoder/            # rk_mpp_decoder（草稿）+ ffmpeg_decoder（x86 未完成）
    │   └── rtsp/               # zlm_push_server：ZLMediaKit C API 封装
    ├── comm/                   #                      → libcomm_api.so（T6，2026-11-14 新增）
    │   ├── comm_types.{h,cpp}  # CommType{kUdp,kMqtt} · CommRole{kServer,kClient} · CommState · CommConfig（两后端字段并集）· CommFrame（data 仅回调期间有效）· Receive/State 回调 + ToString/Parse*
    │   ├── comm_base.{h,cpp}   # 抽象基类：Init/Start/Stop/Send + 内部接收线程 + 状态机 + last_error()；子类实现 DoInit/DoStart/DoStop/DoSend/ReceiveLoop
    │   ├── udp_comm.{h,cpp}    # UDP（POSIX socket + poll，零第三方依赖）：server=bind 且记住最近对端；client=connect；shutdown 唤醒 poll（可重复 Start）
    │   ├── mqtt_comm.{h,cpp}   # MQTT（libmosquitto C API + pimpl）：通配订阅/重连重订阅；★「server」=订阅端角色，broker 是独立进程
    │   ├── comm_manager.{h,cpp}# 全局单例工厂：Create(type/role/host/port) · Find/Destroy/Start/Stop/StartAll/StopAll/Clear · 统一回调带通道名
    │   └── README.md           # ★ 用法 / server-client 语义 / 回调三条硬约束 / 为什么不用 zltoolkit / 已知限制
    ├── upgrade/                #                      → libupgrade_api.so（升级骨架，2026-11-15 新增）
    │   ├── upgrade_types.{h,cpp}   # Phase(11) / ErrorCode(16+1) ↔ 字符串、状态持久化结构（枚举值冻结）
    │   ├── manifest.{h,cpp}        # manifest.json 解析 + semver + §5.5 兼容性/防降级 + files[].path 穿越拦截
    │   ├── verifier.{h,cpp}        # SHA-256 + Ed25519（PEM / 32 字节裸公钥）+ OpenSSL 编译期/运行期版本
    │   ├── fetcher.{h,cpp}         # file / http(s) 取数：fork+execvp 调 curl，.part + 重试退避（不走 shell）
    │   ├── slot_manager.{h,cpp}    # releases/current/previous、原子写（fsync 文件+目录）、状态文件、磁盘水位
    │   ├── health_check.{h,cpp}    # RTSP URL 解析 + TCP 端口探活（首帧/帧率是桩）
    │   └── README.md               # ★ 现状/桩清单/8 条实现约束/API 速查/验证命令
    └── main/                   # 进程入口（四个 target 由 EVS_PROCESS 决定默认编哪些）
        ├── CMakeLists.txt      # 解析 EVS_PROCESS（all|media|comm|upgrade|逗号组合）→ EXCLUDE_FROM_ALL 控制默认集
        ├── main.cpp            # 历史兼容壳（EdgeVisionService）：取 argv[1] → app_name → evs::media::Run()
        ├── media/              # → out/bin/evs_media（进程 1：媒体处理）
        │   ├── main_media.cpp  # 入口三件事（argv → app_name="evs_media" → Run()）
        │   ├── media_service.{h,cpp}  # 编排真源：崩溃 handler → 配置 → MemInit → build_all → 信号 → stop_all → FreeMem（日志前缀仍 [main]）
        │   └── CMakeLists.txt  # 链 common_api + comm_api + pipeline_api + platform_api，-rdynamic
        ├── comm/               # → out/bin/evs_comm（进程 2：通信服务）
        │   ├── main_comm.cpp   # 读 config/comm.json → CommManager 建通道 → 收包/状态打印 → 信号 → StopAll+Clear
        │   └── CMakeLists.txt  # 只链 common_api（crash_handler/json.hpp）+ comm_api，-rdynamic
        ├── upgrade/            # → out/bin/evs_upgrade（进程 3：升级代理，2026-11-15 骨架）
        │   ├── main_upgrade.cpp      # 只做 argv（--check/--apply/--rollback/--on-media-started/--verify/--status）+ 崩溃 handler
        │   ├── upgrade_service.{h,cpp}  # 状态机真源：CHECKING→DOWNLOADING→VERIFYING→STAGING→ACTIVATING→HEALTH_CHECKING→COMMITTED，失败落盘+上报；收包只入队
        │   └── CMakeLists.txt        # 链 common_api + comm_api + upgrade_api，-rdynamic
        └── test/               # T6 起 builder 驱动的验证程序（main_node.cpp 等 4 个），**当前不参与构建**（# add_subdirectory(test) 注释状态）
```

必须知道的四条：

1. **节点目录统一为 `module_*`**（`module_vi` / `module_vpss` / `module_push` / `module_print` / `module_record`）：`module` 是正确拼写，早期曾错拼成 `moudle_*`，已作为独立任务在 2026-11-30 全仓改名（目录 + 源文件 + 头保护宏 `MODULE_*_H` + CMake + 文档）。新增节点一律 `module_<type>/module_<type>.{h,cpp}`，**不要再引入 `moudle_`**。
2. `src/pipeline/module_vpss/`、`src/platform/capture/desktop_source/` 是**空目录**，git 不跟踪，重 clone 不存在。
3. ✅ **P1-2 已修（2026-11-12）**：`BUILD_RTSP_MODULE` 原先在 `src/platform/CMakeLists.txt:34` 被使用却**从未 `option()` 定义**，于是新构建目录里该开关默认关 → `rtsp` 不加入 → `pipeline` 随后因缺两条 include 路径而编译失败（`rtsp` 的 `PUBLIC ${ZLM_INCLUDE_DIRS}` 是 `avformat.h` 与 `zlm_push_server.h` 唯一的传播来源）。现已补上 `option(BUILD_RTSP_MODULE "..." ON)`。
   → 教训：**旧 `build/CMakeCache.txt` 里手工设过的值会长期掩盖这类缺陷**（`BUILD_RTSP_MODULE:BOOL=ON` 就这么来的），换构建目录（`out/`）立刻暴露。改动构建目录或新增开关后，必须重新 configure + 全量编译验证（TESTLOG §5.18）。
4. `pipeline_api` **T5 起 `PUBLIC` 链 `common_api` + `platform_api`**（`PipelineBuilder` 要读 `NodeConfigManager`，同时拿到 `configmgr` 头路径）。2026-11-08 之前它只链 `platform_api`，`common_api` 靠可执行文件层补链（`testnode` 里手写）——那段隐式依赖已随 T5 消除，但**其它新增 target 仍应显式链 `common_api`**，别指望传递依赖。
5. **进程入口都在 `src/main/`**（2026-11-14）：`main/media/` = 媒体进程 `evs_media`（编排真源 `media_service.cpp`）、`main/comm/` = 通信进程 `evs_comm`、`main/main.cpp` = 历史兼容壳 `EdgeVisionService`。★ 注意 `src/comm/` 是**库**（`comm_api`），`src/main/comm/` 是**进程**，名字像但不是一回事。编哪些进程由 `main/CMakeLists.txt` 的 `EVS_PROCESS` 决定（默认 `all`），细节见 §2.5 第 7 条。2026-11-15 起再加一个 `main/upgrade/` = 升级进程 `evs_upgrade`（状态机在 `upgrade_service.cpp`），同样注意 `src/upgrade/` 是**库**（`upgrade_api`）。

## 1.5 构建产物现状（最容易踩坑的地方）

`out/` 是**默认构建目录**（顶层 `Makefile` 的 `BUILD ?= out` 决定）；`build/` 是 2026-11-12 之前的历史目录，里面混着陈旧产物，**可整目录删除**（`make distclean BUILD=build FORCE=1`）。

| 事实 | 说明 |
| --- | --- |
| 构建入口 | `make`（薄包装：首次自动 `cmake -S . -B out`，之后 `cmake --build out -j`）；等价手写 `cmake -S . -B out && cmake --build out -j"$(nproc)"` |
| 产物位置 | `out/lib/*.so`、`out/bin/*`（`out/` 已在 `.gitignore`） |
| ✅ 全量构建已实测 | `make` → `[100%] Built target evs_comm`，0 error（2026-11-14）；`out/bin` 四个可执行：`evs_media` / `evs_comm` / `EdgeVisionService`（兼容壳）/ `test_comm`（T6 验收）；产物含 `librtsp.so`（P1-2 修好后才成立，见 §1.4 第 3 条） |
| ✅ 进程可选编（2026-11-14 实测） | 三种写法都验过：`cmake -S . -B X -DEVS_PROCESS=media` → `X/bin` 只有 `evs_media`+`EdgeVisionService`；`-DEVS_PROCESS=comm` → 只有 `evs_comm`；未选中的 target **仍是有效 target**（在 media-only 树里 `cmake --build X --target evs_comm` 成功）。`make media` / `make comm` / `make proc PROC=comm` / `make proc PROC=all` 均 rc=0，`make info` 打印当前 `EVS_PROCESS`。非法值（`-DEVS_PROCESS=foo`）→ configure 阶段 `FATAL_ERROR` 并列出可选值 |
| ✅ 冒烟 | 媒体：`timeout --preserve-status -s INT 14 make run-media` → 4 条链路建成、`[print3] 实测=23.82fps`、`FreeMem: 释放 50 块`、`[main] FreeMem 完成，进程正常退出`；兼容壳 `make run` 输出与之一致（同样 4 路 + 释放 50 块）。通信：`make run-comm` 有 broker → `通道=cmd → running` + `[comm] 收包 通道=cmd topic=evs/v1/media/evt/heartbeat peer=127.0.0.1:1883 size=17`；无 broker → `Connection refused` 后**不退出**、继续等信号（`StopAll`+`Clear` 后正常退出 `rc=0`） |
| ⚠️ 历史 `build/` | 缓存 `CMAKE_HOME_DIRECTORY` 仍指向本机（可复用但不再默认）；`build/bin/testnode`、`test_builder` 等是旧产物，`src/main/CMakeLists.txt` 的 `add_subdirectory(test)` 当前为注释状态 |
| ❗ `run.sh` 不再必需 | 它做的就是「`cd` 到构建目录 + 导出 `LD_LIBRARY_PATH` + `exec bin/$@`」；`make run` / `make run-node` 已内联同样逻辑，**删掉构建目录也不会失效** |
| ⚠️ 验收脚本的构建目录 | 2026-12-02 已修 T2 / T3（`LIB_DIR="${LIB_DIR:-$ROOT/out/lib}"`、`BUILD="${BUILD:-out}"`），修前写死 `build/lib` 会链到几周前旧库 → **假绿灯**（BUG_CASES §2.24/M18）；**仍未修**：`run_t1_zlm_rtsp_key.sh` / `run_t5_builder.sh` 硬编码 `build/`（`make` 后仍会失败，见 `scripts/tests/README.md` §3） |

`out/run.sh`（可选，等价 `make run`；想手写时照此建）：

```bash
#!/bin/bash
set -e
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); cd "${SCRIPT_DIR}"
export LD_LIBRARY_PATH="${SCRIPT_DIR}/lib:${SCRIPT_DIR}/../install/rk3588/lib:$LD_LIBRARY_PATH"
exec "${SCRIPT_DIR}/bin/$@"
```

## 1.6 运行时主链路（代码级）

```text
入口（T6，`main/test/main_node.cpp`，加一路只改配置）：
  NodeConfigManager::load_with_fallback(argv[1])   // 优先 node.json，没有则 v0 push.json
        → MemManager::MemInit()                     // 进程级资源（池块数待 T10a 配置化）
        → PipelineBuilder::build_all(sets)          // 工厂 + 拓扑校验 + 连线，单链失败只告警
        → signal(SIGINT/SIGTERM) → start_all(sets)  // 逆序：终点先起
        → while (g_run) sleep 200ms                 // 取代旧 while(1)
        → stop_all(sets)（正序：源头先停）→ sets.clear() → FreeMem() → return 0
        │
        ▼  每条链路内部（node.json 的一条 pipelines[i]）
MemManager::getInstance().MemInit(50)        // 预建 50 块 1920x1080 NV12，每块再挂一个 NodeProfiler
        │
        ▼
ViNode::create(0, "vi")   → start()          // 独立线程 run()：按通道取 CaptureInterface，30fps 节流
   采集：FfmpegCapture / V4l2Capture → 写 FrameBuffer(NV12, stride 128 对齐) → MemMeta::set_ptr
   耗时：profiler->begin("vi0") / end("vi0") 包住 read_frame（不含末尾的节流 sleep）
        │
        ▼  push_input_pipe(block)  → 下游 m_queue.pushFrame(block)（深度 20，满则丢最老帧）
PushNode::create(0, "rtsp") → start()        // 独立线程 run()：MppEncoder，codec/fps/码率来自 config/push.json
        │  编码回调 EncodedPacket → zlm_rtsp_input_encodeData() → ZLMediaKit RTSP Server
        │  耗时：profiler->begin("rtsp0") / end("rtsp0") 包住 encode
        ▼
PrintNode::create(0, "print") → start()      // 终点：按 print.interval 打印各节点耗时与合计（默认每 30 帧）
        │
        ▼  m_queue.release(block) 归还池子（MemBlock::reset() 顺带清空 profiler，下一帧从零开始）
```

节点连接关系存在 `PipelineNode::next_nodes_` / `parent_nodes_`（**公有裸指针 `std::list`**），`link_to()` 双向登记。`PipelineNode` 继承 `std::enable_shared_from_this`，但链路本身用裸指针。

**已知与上图不一致的地方**（照 STATUS.md 执行修复，不要"顺手美化"）：

- `main.cpp` 根本没装配流水线，真实入口在 `main/test/main_node.cpp`（**T6 起由 `PipelineBuilder` 驱动**：配置 → 进程资源 → 装配 → `start_all`/`stop_all` → `FreeMem`；旧的 `while(1)` 与永不执行的 `stop()` 已删除，退出码 0 实测见 TESTLOG §5.9）。
- `ViNode` 写死 `CAPTURE_V4L2`，x86 下工厂返回 `nullptr` 后解引用（P0-2）。
- `PushNode` 编码器是**值成员** `MppEncoder enc`（不是接口指针），`EncoderInterface` 抽象未真正生效。
- 队列丢帧、丢帧计数、背压都没有对外开放。
- 配置只覆盖「采集输出分辨率/帧率 + 编码 codec/fps/码率 + RTSP 端口/app/stream」；`gop` 字段已解析但 `EncoderInterface` 没暴露，**暂不生效**；`rtmp`/裸 RTP 协议**后端未实现**，写进配置会明确报错并跳过推流。

## 1.7 内存池与节点 API 速查（改代码前先看这段）

命名空间 `pool`（`src/common/MemManager/MemPool.h`）。★ **实现编在 `libframe_pool_api.so`**（`MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`，MPP 只被它 PRIVATE 链），头文件仍在原路径、`#include` 不变；`libcommon_api.so` 不含内存池（T8 守卫断言）：

| 类 | 关键接口 | 要点 |
| --- | --- | --- |
| `MemPool`（单例） | `getInstance()` · `addBuffer(MemMeta*)` · `acquire(name)` · `release(block,name)` · `pushBlock(block,name)` · `registerQueue(queue,name)` · `delGetBlock()` | 全局 `free_list_` 单锁 `free_mtx_`；**`Size()` 读 size 未加锁（P1-9）** |
| `MemQueue` | `InitQueue(name, size=20, type)` · `getBlock(timeout=100)` · `pushFrame(block)` · `release(block)` · `release(block,name)` · `Size()` | `QueueType::OWNER`（源头取空块）/ `USER`（下游收块）；满则 drop-oldest |
| `MemBlock` | `data()`→`MemMeta*` · `userCnt()` · `setOwner/addUser/subUser` · `reset()` | 引用计数是"名字列表"实现，**多下游扇出时不可靠（P0-5）**；`reset()` 同时清空块上的 `NodeProfiler` |
| `MemMeta` | `set_ptr<T>(name,ptr)` · `data<T>(name)` · `has(name)` · `clear()` | 内部 `unordered_map<string, MemSlotBase*>` + `MemSlot<T>`：槽位析构会调 `freeObj()` → `slot_free(t)` → `delete t`（`FrameBuffer*` 也走主模板，`~FrameBuffer()` 自己 `Release()`，**已无 `slot_free<FrameBuffer*>` 特化**）；有析构、删了拷贝，`set_ptr` 覆盖同名先释放旧槽位（同一指针重复登记则保留在用的对象），`data<T>` 用 `dynamic_cast` 校验类型（P0-11 / P1-10 已于 2026-11-10 修，TESTLOG §5.14）。**放新类型的规矩**：`new` 出来的裸指针直接挂（主模板 `delete` 就够，析构照常跑）；首选让类型自己写析构；分配器不匹配 / 不便加析构的（`malloc`/`new[]`/C 句柄）在该类型旁特化 `slot_free<T*>`；栈对象和 `BindMemory` 视图**不要入槽位**（槽位即所有权，`clear()` 会无条件 `delete`）；同一裸指针只能挂**一个**槽位名（`clear()` 不查重，挂两处即双删） |
| `MemManager`（单例） | `MemInit(size=50)` · `FreeMem()` · `addImgConfig(ImgConfig)` | 建块时挂 `FrameBuffer` + `profile::NodeProfiler`（slot 名 `"profiler"`）；`FreeMem()` 统一调 `MemMeta::clear()` 把所有槽位（含节点自建的 `vpss_out`）连对象一起还回去，再删 `MemMeta` / `MemBlock` —— 不再按 `imgMap` 点名（P0-9 + P0-11 已修，TESTLOG §5.13 / §5.14） |
| `FrameBuffer` | `Allocate(w,h,fmt,align)` · `BindMemory(base,w,h,fmt,align)` · `Release()` · 字段 `data[3]/owned_mem/native/stride[3]/fmt/width/height/capacity/data_size/timestamp_ms` | 两种来源：`Allocate()` 自己 `new[]` 一块（基址记 `owned_mem`）、`BindMemory()` 只绑外部内存（`owned_mem == nullptr`）。**析构调 `Release()`（RAII）**：`delete frame` 即归还，栈上视图是 no-op；**拷贝/赋值 `= delete`**（拷一份就是两份额度 → 双释放）。**同一份 `FrameBuffer` 挂在块上、被所有链路共享，所以这些字段是「块级状态」**：任何写入方（采集后端等）在使用前必须按自己的输出分辨率 `BindMemory` 一次，否则会沿用别的链路留下的 `stride/宽高/UV 偏移`（P0-14，TESTLOG §5.12）。P0-10 只剩 `capacity` 语义（恒为 `w*h*3`）未改 |

节点工厂 / 装配（T5，`src/pipeline/`）：

- `NodeFactory::getInstance()`：`register_type(type, creator)` · `create(type)` · `has_type(type)` · `types()` · `last_error()`。内置 `vi`/`vpss`/`push`/`print` 在 `node_factory.cpp::RegisterBuiltins()` 里集中注册（**不要改成各模块静态自注册**：`pipeline_api` 是动态库，未引用的 TU 会掉符号）；`create()` 失败返回 `nullptr` 并写 `last_error()`，**不抛异常**。
- `PipelineBuilder(const config::NodeConfigManager&)`：`build_one(desc, set)` · `build_all(sets)` · `start_all(sets)` · `stop_all(sets)`；静态 `check_order(desc, err)` 可单独校验拓扑（R1 至少 2 节点 · R2 首节点必须是 `vi` · R3 末节点必须是 `push`/`print` · R4 `vi` 只能在首位 · R5 `print` 只能在末位），错误串带字段路径 `pipelines[i].nodes[j].…`。
- 装配顺序固定：`factory.create(type)` → `node->create(channel, name)` → `set_data(配置原文)` → `link_to(下一个)`；**`start()`/`stop()` 只经 builder 调用**（`start_all` 倒序、`stop_all` 正序），不要自己逐个 `start()` 打乱启停顺序。`build_all` 是**单链失败隔离**（N3）：失败链跳过并记 `errors()`，其余链继续。
- 入口侧（T6，`src/main/test/main_node.cpp`）的固定序列：`load_with_fallback` → `MemInit` → `build_all` → `signal` → `start_all` → `while (g_run) 200ms` → `stop_all` → `sets.clear()` → `FreeMem` → `return 0`。**`sets.clear()` 必须在 `stop_all` 之后、`FreeMem` 之前**（先释放节点再放池）；`PipelineSet` 持 `shared_ptr`，析构里的 `stop()` 是空操作，所以生命周期只由 builder 管。信号处理函数只写 `volatile sig_atomic_t g_run`（**不打印、不加锁、不分配**）。

编码器 / 推流的常用入口：

- `MppEncoder`：`open(w,h,CodingType,fps,bitrate)` · `encode(FrameBuffer*)` · `set_encode_callback(EncodeCallback)`；NV12、stride 128 对齐、QP 33、GOP 150。
- `CaptureInterface`：`open(uri)` · `read_frame(FrameBuffer*)` · `set_capture_callback` · `close()`；工厂 `CreateCapture(CaptureType)`（`CAPTURE_FFMPEG` / `CAPTURE_V4L2`）。
- ZLM 封装（`zlm_push_server.h`）：`zlm_rtsp_onekey_start(...)` · `zlm_rtsp_input_encodeData(...)` · `zlm_rtsp_stop(...)`；**`stop` 的流 key 与注册时不一致（P0-6）、入参校验顺序错（P0-7）**。

节点耗时统计（`src/common/profiler/`，两个 header-only 头文件，不产生 `.so` 符号）：

- `profile::get_profiler(block)`（`block_profiler.h`）：从 block 的 `MemMeta` 取 `NodeProfiler*`；块/槽位缺失返回 `nullptr`，**调用方必须判空**。
- `NodeProfiler::begin(节点名)` / `end(节点名)`（`node_profiler.h`）：节点拿到块后写开始时间戳、处理完传下游前写结束时间戳，内部用 `steady_clock` 微秒。
- `report(frame_no, fps = -1)`：单行报表「各节点耗时 + 节点合计 + 首尾跨度 [+ 实测帧率]」；`fps < 0`（默认）时不输出帧率段，`PrintNode` 传入自己算的窗口帧率。`NodeCostScope` 是 RAII 版，**代码块里含等待下一帧的 sleep 时不要用**（会把空闲时间算进去）。
- 挂在块上的 slot 名是 `profile::kProfilerSlot`（`"profiler"`），由 `MemManager::MemInit()` 注册、`MemBlock::reset()` 清空。
- 读表口径：**首尾跨度 ≈ 帧节拍 `1/fps` + 末端节点耗时**，与「节点合计」的差值主要是 `ViNode` 的帧率节流 sleep（`end("vi0")` 写在 `sleep_for()` 之前），队列排队实测 ~0.1ms。实测 30fps → 合计 14.9/跨度 40.0，15fps → 13.1/71.7，10fps → 39.1/106.5（推导见 ARCHITECTURE §2.2）。
- **实测 fps 不等于 `1000/跨度`**（跨度是重叠窗口，取倒数会偏小）：它是「上一行报表到本行报表的帧数 / 墙钟时长」。`fps` 配得比采集端高时（如 60 配 V4L2 30fps），实测会稳定在采集端帧率、跨度反而小于帧节拍。

## 1.8 当前能力与缺口（摘要，明细看 STATUS.md）

| 能力 | 现状 |
| --- | --- |
| 采集 | FFmpeg（本地文件 / 摄像头 / RTSP / RTMP / HTTP 输入）可用；V4L2 固定 YUYV→NV12、无 `poll`；**T7 起采集源由 `vi.src` 前缀选择**（`dev:`→V4L2，`file:` / 网络流→FFmpeg，无前缀按老规则兜底），源分辨率仍由 `dev:` 的 5 段写法或文件本身决定，输出分辨率可配（TESTLOG §5.10） |
| 内存池 | `MemManager + MemPool + MemBlock + MemQueue` 单消费者链路可跑通；引用计数链路完整（`acquire/push` → `addUser`、`release` → `subUser`，P0-5 已核实为假阳性），但 **fan-out 拓扑不可达**（builder 只连 `i→i+1`，STATUS §4.2 第 24 条） |
| 流水线 | `ViNode → PushNode → PrintNode` 单链路可运行；分辨率/帧率/codec/码率/端口已由配置驱动，错误路径丢块仍未全修。**T5 起装配不再手写**：`NodeFactory`（type→节点）+ `PipelineBuilder`（拓扑校验 + 装配 + 连线 + `start_all`/`stop_all`），`config/node.json` 能直接建成并启动 4 条链路（TESTLOG §5.8）。**T6 起真实入口已接入 builder**：`main_node.cpp` 只做配置 → 进程资源 → 装配 → 启停 → `FreeMem`，SIGINT 后正序 `stop_all` + `FreeMem` + 退出码 0 已实测（TESTLOG §5.9）；**T7 起 `ViNode` 按 `vi.src` 前缀选采集实现，4 路（1 摄像头 + 3 mp4）同时出帧已实测**（TESTLOG §5.10） |
| 耗时统计 | 每块挂 `NodeProfiler`；Vi/Push 各自记录本节点耗时，终点 `PrintNode` 按 `print.interval` 打印（默认每 30 帧），报表带实测 fps |
| 编码 | MPP H.264/H.265 可用（每帧 `memcpy`，无 EOS flush）；FFmpeg 软编/软解未完成 |
| 推流 | 单路 RTSP 可演示，参数来自 `config/push.json`；stop/空指针问题待修；`rtmp`/裸 RTP 未实现 |
| 配置解析 | `common/configmgr`（M1/T2）：能读 v1 `node.json`（多链路 + 字段级校验 + `${global.*}` 展开 + 默认值）与 v0 `push.json`（合成单链路），见 TESTLOG §5.6；`PipelineBuilder`（T5）与真实入口 `main_node.cpp`（T6）都已消费它，**入口不再手写装配**（TESTLOG §5.8 / §5.9），`global.pool.*` 仍无人读取（T10a）。`config/node.json` 已按 4 路定稿（ch0 = `dev:/dev/video0` 1080p@30，ch1~ch3 = 3 个 mp4，实测 **1024×576@24**），T3 验收 **116 项**断言（含 include 展开 B2 段）见 TESTLOG §5.7；**4 路同时出帧已实测**（T7：`ViNode` 按 `vi.src` 选后端，TESTLOG §5.10），mp4 loop 待 T7b |
| 录像 | `record` 节点（2026-11-30，**已入库 `4842da3`**）：三种落盘格式 `format` = `fmp4`（封装 push 编码流，按关键帧切段）/ `es`（同路 Annex-B 原样落 `.h265/.h264`，段首补参数集）/ `nv12`（原始帧 `.nv12` + `.json` 元数据，不经编码器）；收口统一 `.tmp` + `fsync` + 原子 `rename` + `FsyncDir`；保留策略（`max_files` / `retention_days` / 磁盘水位 / 内存水位）覆盖三种后缀；fmp4 与三格式冒烟均已实测（TESTLOG §5.28 / §5.30） |
| 叠加（OSD） | `osd` 节点（2026-12-02，**已入库 `97a84af`（S0–S6）**）：声明式配置（`elements[]`：`text`/`box`/`crosshair`/`track`/`pip`），`set_data` 期完成校验 + 颜色 RGB→YUV 预算，**配置外置**到 `config/osd.json`（`{"include": "osd.json"}`，`general` + `channels["<id>"]` 整段替换不合并，规则见 `config/README.md` §5.7）；`draw_once()` → `draw_frame()` → `draw_element()` 已接线五类元素（box/crosshair/track 走 `pre::FrameDrawer`，text 走 `pre::OsdRenderer`（需 `BUILD_FREETYPE_OSD=ON`），PiP 走 **RGA 两段式**：`imcrop` → 私有 `pip_buf_`（stride 16 对齐）→ `improcess`，门禁含框宽 ≥ 68 / 目标框整体在帧内，失败回落 CPU，`pip_stats()` 可查后端）；`enable=false` 零读写、纯透传；验收 T9 **256 项**（含 S6 M 段：参数对象 / 热更 / 关机回写，TESTLOG §5.35–§5.41），真实 1080p `osd0` **0.94~1.54 ms/帧**、PiP 实测 0.76~1.20 ms/帧。★ **S6 起参数可在运行期热更**：`OsdNode::hot_*`（整节点开关 / 单元素开关 / 改颜色 / 通用 patch / `hot_dump` 回执 / dirty·回写目标 / `hot_save_now`），`OsdParams` 内部写时复制快照，绘制线程每帧取一次；`stop()` 时若参数被改过，自动把**那一段**原子写回 `config/osd.json`（`_include_file`+`_include_key` 由 `ExpandInclude()` 注入）。**通信总线已接（2026-12-03）**：`evs_media` 订阅 `evs/v1/media/cmd/#` → `OsdNode::hot_*` → 回执 `/rpy`（实现 `src/main/media/media_command_bridge.cpp`；**`seq=0` 不回执**）；上报 `report/*` 仍未接（缺口见 §1.8「未落地」行） |
| 未落地 | RGA 预处理（`processor/` 仍空）、OSD 的半透明混合硬件化（`imblend`/`imcvtcolor` 在真实 DRM 池上仍 EIO，见 DESIGN_OSD §3；`engine.blend` 目前三者等价于 CPU）、多通道、**OSD 热更的通信入口**（参数对象与 `hot_*` 已就绪，`evs_comm` 侧命令未接）、其它节点的配置热更（只有 osd 实现了 `OsdParams` 这套）、日志/指标/健康检查、单测、CI、Docker、OTA |

**P0 共 14 项**（构建失败 / 必现崩溃 / 资源泄漏；P0-2、P0-3、P0-4、P0-6、P0-7、P0-12、P0-13、P0-14 已修复，P0-5 已核实为**假阳性**（引用计数链路完整），P0-9 于 2026-11-10 修复（TESTLOG §5.13 / BUG_CASES §2.10），P0-11 于 2026-11-10 修复（TESTLOG §5.14 / BUG_CASES §2.11），**剩 3 项**：P0-1、P0-8、P0-10（部分修复：`owned_mem`/`Release()` 已加，仍可拷贝无析构）；编号保留以维持引用稳定），清单见 [STATUS.md §4.1](STATUS.md)。接手后若不知从哪下手：**先修 P0-1（x86 构建），改动小、收益大。**

## 1.9 任务 → 文件 索引表

| 我要做的事 | 主文件 | 关联 |
| --- | --- | --- |
| 改推流分辨率/编码(h264,h265)/协议/端口 | `config/push.json`（改完重跑 `testnode` 即生效，无需重编） | `module_push.cpp::set_data`、`module_vi.cpp::set_data` |
| 改配置格式 / 调配置校验规则 / 加配置字段 | `src/common/configmgr/node_config_manager.cpp`（`ParseV1` / `ParseV0` / `ExpandRefs` / 数值守护） | `node_config.h`（数据模型 `GlobalDesc`/`PipelineDesc`/`NodeDesc`）、`config/node.json`、DESIGN §5、验收脚本 `scripts/tests/run_t2_node_config.sh`（53 项断言，改校验必跑） |
| 改多链路配置（4 路：摄像头 + mp4） | `config/node.json`（ch0 = `dev:/dev/video0`；ch1~ch3 = `file:...mp4` + `loop`；**vi 与 push 的宽高/fps 必须等于素材实测值**，换素材先 `ffprobe`） | 验收脚本 `scripts/tests/run_t3_node_json.sh`（**116 项**断言，改配置必跑；含 ffprobe 交叉校验、v0 等价断言与 include 展开断言 B2）、`config/push.json`（v0 对照）、TESTLOG §5.7 / §5.38 |
| 节点配置外置（`{"include": "xxx.json"}`）/ 按通道覆盖 | `src/common/configmgr/node_config_manager.cpp`（`DirOf` / `JoinPath` / `ExpandInclude`；`ParseV1` 的 `base_dir`） | `config/README.md` §5.7（规则表）、`config/osd.json`（唯一消费者）、T3 B2 段、TESTLOG §5.38、BUG_CASES §2.24（脚本链旧库的假绿灯） |
| 改采集行为（含「哪种源用哪个后端」） | `platform/capture/{ffmpeg_source,v4l2_source}/*.cpp`；`vi.src` 前缀 → 后端的映射在 `pipeline/module_vi/module_vi.cpp` 的 `ResolveSrc()`（T7） | `capture_interface.h`、`capture_factory.cpp`、TESTLOG §5.10 |
| 改编码参数（QP/GOP/码率） | `platform/encoder/rk_mpp_encoder.cpp`、`pipeline/module_push/module_push.cpp` | `config/push.json`、`module_push.h` 里的默认成员 |
| 新增 rtmp / 裸 RTP 推流后端 | `platform/rtsp/zlm_push_server.cpp`、`module_push.cpp` | `platform/CMakeLists.txt`（`BUILD_RTSP_MODULE`） |
| 改内存池/引用计数 | `common/MemManager/MemPool.{h,cpp}`、`MemMeta.h`、`MemManager.cpp`（**编在库 `frame_pool_api`**；改完跑 `scripts/tests/run_t8_deps.sh`） | `common/frame_buffer.h`、`common/frame_mem.{h,cpp}`、`scripts/tests/run_t8_deps.sh`（12 条库边界断言） |
| 加/改流水线节点 | `pipeline/pipeline_node.h`、`pipeline/module_*/` | `pipeline/CMakeLists.txt`、`pipeline/node_factory.cpp`（在 `RegisterBuiltins()` 里加一行 `type → creator`，否则 `create()` 认不出新 type） |
| 改录像 / 加录制能力（分段、格式、保留、磁盘/内存水位） | `pipeline/module_record/module_record.cpp`（`Format`/`ParseFormat` · `handle_packet`（fmp4/es）· `handle_frame`+`write_nv12`+`write_sidecar`（nv12）· `close_segment` 三格式收口 · 保留策略 · 磁盘水位 · 内存水位）+ `mp4_muxer.cpp`（fMP4 封装，唯一碰 `libav*` 的地方；**FFmpeg 头必须 `extern "C"` 包裹**，见 BUG_CASES B15） | `pipeline/encoded_packet.h`（`EncodedPacket` + `AnnexBHasIdr`）、`module_push/module_push.cpp::publish_encoded_packet`（码流来源）、`config/node.json` 的 `record` 段（`format`）、TESTLOG §5.28 / §5.30 |
| 改叠加 / 加 OSD 元素（文字、框、十字、目标框、画中画） | `pipeline/module_osd/osd_params.cpp`（`ParseOsdSegment` 校验与错误串 · `ParseElement` 五类元素 · `ParseColor`（`#RRGGBB`/`[r,g,b]`/`[r,g,b,a]` → BT.601 有限范围 YUV）· **`OsdParams`：`ApplyPatch` / `Persist` / 写时复制快照**）+ `pipeline/module_osd/module_osd.cpp`（`draw_once()` / `draw_frame()` / `draw_element()`（S4 已接线）· `draw_pip()` 的偶数对齐与越界跳过 · `run()` 的透传/降级 · **`hot_*` 七个热更入口**） | `module_osd/README.md`（§5 真实错误串 · §6 RGA 探针表 · §9 S4 口径与实测 · **§11 参数对象/热更/回写**）、`docs/design/DESIGN_OSD.md`（§3 RGA-vs-CPU 判据 · §5 JSON 形状 · §6 分期 · **§9 S6 参数对象**）、`common/preprocess/frame_drawer.{h,cpp}`（**S2 已实现**：`draw_box` / `blit` / `fill_span` / `put_pixel` / `put_chroma`；改半透明务必读 BUG_CASES §2.22）、`common/preprocess/osd_renderer.{h,cpp}`（**S3 已接线**；改 `draw_banner()` 尺寸要读 BUG_CASES §2.23）、`config/node.json` 的 `osd` 段（只写 `{"include": "osd.json"}`）、**`config/osd.json`**（`general` + `channels["<id>"]`，**整段替换不合并**；规则见 `config/README.md` §5.7；元素可写 `id` 供热更寻址）、`common/configmgr/node_config_manager.cpp`（`ExpandInclude()` 注入 `_include_file`/`_include_key`）、验收 `scripts/tests/run_t9_osd.sh`（**256 项**，改校验/改绘制/改热更必跑）、TESTLOG §5.35+§5.36+§5.37+§5.38+§5.41 |
| 改装配逻辑 / 拓扑规则（谁能接谁、第几个） | `pipeline/pipeline_builder.cpp`（`check_order` 的 R1–R5 规则、`build_one` 的 `create → node->create → set_data → link_to` 顺序） | `pipeline/pipeline_builder.h`（`PipelineSet` / `describe()` / 计数与 `errors()`）、验收脚本 `scripts/tests/run_t5_builder.sh`（64 项断言，改规则必跑）、TESTLOG §5.8 |
| 接入 / 修改预处理节点（转码+叠加，VPSS 位置） | `pipeline/module_vpss/module_vpss.{h,cpp}`（`VpssNode::process_frame` 是唯一待填函数） | `config/push.json` 的 `vpss` 段、`common/preprocess/image_preprocessor.{h,cpp}`、`main/test/main_node.cpp`（装配位置） |
| 做多链路 / 改配置格式 / 上提进程级资源 | `docs/design/DESIGN_MULTI_PIPELINE.md`（方案与分期；**已确认 D1–D8：4 路 = 1 摄像头 + 3 路 mp4、共用端口、不做热加载/鉴权/子码流、迁移后删 `push.json`**；**已落地 T2 配置 / T3 定稿 / T5 builder / T6 入口 / T7 采集源**，剩 T7b（loop + 缩放）、T8（删 `push.json`）、T10a（池参数接线）） | 现状事实见本文 §1.4/§1.7、`config/push.json`、`main/test/main_node.cpp`、`platform/rtsp/zlm_push_server.cpp`、`pipeline/module_vi/module_vi.cpp`（T7 的 `ResolveSrc`）、`platform/capture/ffmpeg_source/ffmpeg_capture.cpp`（文件源不循环、不缩放）、STATUS §4.1 的 P0-5 |
| 转码 / 画框 / 贴图 / OSD 字符叠加（预处理） | `common/preprocess/image_preprocessor.{h,cpp}`（门面） | `frame_converter`（格式互转）、`frame_drawer`（画框/贴图/截图）、`osd_renderer` + `glyph_source`（字形）、`common/preprocess/README.md`、开关 `BUILD_FREETYPE_OSD` |
| 看每帧各节点耗时 / 调打印频率 | `config/push.json` 的 `print` 段（改完重跑即生效） | `common/profiler/*.h`、`pipeline/module_print/*`、`module_vi.cpp::run`、`module_push.cpp::run` |
| 改装配服务入口 / 媒体进程编排 | `main/media/media_service.cpp`（**唯一真源**：`InstallCrashHandler` → 配置 → `MemInit` → `build_all` → 信号 → `start_all` → 有序停止 → `FreeMem`）；`main/media/main_media.cpp`（`evs_media` 入口）与 `main/main.cpp`（`EdgeVisionService` 兼容壳）都只是薄壳，改行为只改 `media_service.cpp` | `pipeline/pipeline_builder.cpp`（`build_all` + `start_all`/`stop_all`）、`common/configmgr/node_config_manager.cpp`（`load_with_fallback`）、`main/CMakeLists.txt`（`EVS_PROCESS`）、TESTLOG §5.9 / §5.22 |
| 加 / 改通信进程（`evs_comm`） | `main/comm/main_comm.cpp`（读 `config/comm.json` → `CommManager::Create` → `SetReceiveCallback` / `SetStateCallback` → `StartAll` → 信号 → `StopAll` + `Clear`） | `config/comm.json`（`channels[]`；字段见 `comm/comm_types.h::CommConfig`）、`src/comm/README.md` §3/§5、`main/comm/CMakeLists.txt` |
| 只编某个进程 / 加第 N 个进程 | `main/CMakeLists.txt`（解析 `EVS_PROCESS` → `EVS_WITH_MEDIA` / `EVS_WITH_COMM` / `EVS_WITH_UPGRADE`；新进程照抄 `add_subdirectory(xxx)` + `if(NOT EVS_WITH_XXX) set_target_properties(xxx PROPERTIES EXCLUDE_FROM_ALL TRUE)`）、顶层 `Makefile`（`media` / `comm` / `upgrade` / `proc` / `run-media` / `run-comm` / `run-upgrade` / `run-all`） | `make help`、`make info`（打印当前 `EVS_PROCESS`）、`docs/design/DESIGN_PROCESS_SPLIT.md` §7、本文 §2.5 |
| **加 / 改通信指令（把 OSD 参数从总线打到媒体进程）** | `src/comm/protocol/cmd_protocol.{h,cpp}`（信封 + 校验 + 回执）、`src/comm/protocol/media_protocol.{h,cpp}`（参数枚举 + `DecodeMediaCommand` + `MediaParamToPatch`）、`comm_protocol.h` / `upgrade_protocol.h`（自己进程的段） | `src/pipeline/module_osd/module_osd.h`（9 个 `hot_*` 入口，线程安全）、`src/pipeline/module_osd/osd_params.cpp`（`ApplyPatch` = patch 语义真源：顶层 `enable` / `elements[].select`）、`src/comm/protocol/README.md`（§5 接线链 · §6 已知限制 · §7 CMake 步骤 · §8 加命令步骤）、TESTLOG §5.42、INTERVIEW §4.29 |
| **媒体进程收命令 / 改命令分发（cmd → OsdNode → 回执 `/rpy`）** | `src/main/media/media_command_bridge.{h,cpp}`：`start()` 建 MQTT 通道（`kServer` = 订阅端，**不是 broker**）→ 收包回调**只拷 payload 入队** → 主循环 `drain()` 做 `ParseTopic` → `Decode(JsonWire)` → `CheckTopicComponent` → `DecodeMediaCommand` → `collect_osd()`（channel 精确匹配 + `dynamic_cast<OsdNode*>`，`0xFFFF` = 全部）→ `hot_apply_patch` / `hot_dump`(只进日志) / `hot_save_now` → `EncodeResultJson` 发到 `topic_pub`；`maybe_reconnect()` 是**启动期退避**（`Start()` 失败 = 接收线程没起 = 库内重连跑不到） | `src/comm/protocol/cmd_protocol.h`（`ParseTopic` / `CheckTopicComponent` / `Decode` / `EncodeResultJson` / `kChannelAll`）、`src/comm/protocol/media_protocol.h`（`DecodeMediaCommand` / `IsPatchParam` / `MediaParamToPatch`）、`media_protocol_gen.h`（`kMediaTopicCmdWildcard` / `kMediaTopicReply`，**不要手写主题字符串**）、`src/pipeline/module_osd/module_osd.h`（`hot_*` 线程安全）、`src/main/media/media_service.cpp`（§4.1 建通道 → 主循环 `drain()` → 退出**先** `stop()` 再 `stop_all()`）、`src/main/media/CMakeLists.txt`、`src/comm/CMakeLists.txt`（协议层 4 个 `.cpp` 已进 `comm_api`）、环境变量 `EVS_MQTT_HOST` / `EVS_MQTT_PORT` / `EVS_MEDIA_COMM`、**回执策略 = `seq >= 1` 才回（`seq=0` 静默，`send_result` 一处短路）**、`src/comm/protocol/README.md` §5（链路 + 回执与 seq）/§7（构建）、TESTLOG §5.49 / §5.50 |
| 用 UDP / MQTT 收发消息 / 加通信后端 | `src/comm/comm_manager.{h,cpp}`（全局单例工厂：`Create(CommConfig)` / `Create(type,role,host,port)`）+ `src/comm/comm_base.h`（五个钩子） | `src/comm/README.md`（§3 server/client 语义 · §5 回调三条硬约束 · §9 已知限制）、`udp_comm.cpp`（零依赖）、`mqtt_comm.cpp`（libmosquitto C API）、`cmake/FindMosquitto.cmake`、验收 `scripts/tests/run_t6_comm.sh`（43 断言）、TESTLOG §5.21 |
| 改升级 / OTA（清单、验签、取数、槽位、回滚） | `src/main/upgrade/upgrade_service.cpp`（**状态机真源**：阶段推进、`Fail()` 落盘+上报、命令入队后主线程执行）；库 `src/upgrade/`（`manifest` 清单 / `verifier` 验签 / `fetcher` 取数 / `slot_manager` 槽位 / `health_check` 探活） | `src/upgrade/README.md`（现状 + 8 条实现约束 + API）、`docs/design/DESIGN_UPGRADE.md`（§5 清单 / §6 状态机 / §7 回滚 / §9 topic / §10 配置 / §11 构建）、`config/upgrade.json`、验收 `scripts/tests/run_t7_upgrade.sh`（146 单元 + 13 CLI，改一行都要跑）、TESTLOG §5.25 |
| 发布升级包 / 手工验签 | 发布机：`openssl pkeyutl -sign -inkey ota_ed25519.pem -rawin -in manifest.json -out manifest.sig`（**对原始字节签，不要先 sha256**） | 设备端自检 `make run-upgrade ARGS="--verify=/path/manifest.json"`（签名默认同名 `.sig`）、见 `src/upgrade/README.md` §2 |
| 三进程通信 / 接高频 sensor / 定 MQTT·UDP·shm 协议 | `docs/design/DESIGN_IPC.md`（**设计稿，未落代码**：§1 三条通道结论 · §5 MQTT topic 表与 payload · §6 UDP 32 B 帧头 + CRC16 + 分片规则 · §7 shm 环布局与读写算法 · §9 P1–P5 落地顺序）。现状只有 `src/comm/` 的 UDP/MQTT 两种后端可直接复用；协议头/环/eventfd/DMA-BUF 传递都还没写 | `src/comm/README.md`（§3 server/client 语义 · §5 回调三条硬约束 · §9 已知限制）、`config/comm.json`、`src/common/frame_mem.{h,cpp}`（DMA-BUF 来源）、`docs/design/DESIGN_PROCESS_SPLIT.md` §4.1（broker 位置） |
| 开机自启 / 三进程 systemd / 部署 | `scripts/deploy/install.sh`（渲染 `@@…@@` → 装 6 个 unit（含 `evs-broker`） → `enable evs.target` → 启动；`--dry-run` 只渲染 + `systemd-analyze verify`）+ `scripts/deploy/evs{,-media,-comm,-upgrade,-rollback}.{target,service}` | `scripts/deploy/README.md`（每行为什么这么写）、[COMMANDS.md §12](ops/COMMANDS.md)、`docs/design/DESIGN_UPGRADE.md` §7.4/§11.4（`OnFailure` 兜底）、TESTLOG §5.26 |
| 拆三进程（媒体 / 通信 / 升级）/ 加进程间通信 | `docs/design/DESIGN_PROCESS_SPLIT.md`（§2 目标结构 · §3 分层决策 · §7 落地顺序）。**2026-11-14 进度**：通信库 = `src/comm/`→`comm_api`（文档原计划 `src/common/comm`，实际独立成顶层库）；进程入口 = `src/main/media/`（`evs_media`）+ `src/main/comm/`（`evs_comm`），**没有按文档放在 `src/media` / `src/comm`** —— `src/comm` 已被库占用，且约定进程代码集中在 `src/main/`。**2026-11-15 进度**：`src/upgrade/`（库）+ `src/main/upgrade/`（`evs_upgrade`）骨架已落地（清单/验签/取数/槽位/状态机；解包、`systemctl`、帧率为桩）。剩：broker 守护（`fork/exec`）、消息编解码 / 命令路由 / 心跳超时判定、媒体进程接入 `comm_api` 上报 `media/report/*`、升级进程与 `evs-media.service`（`OnFailure` / `ExecStartPost`）联调 | `src/main/{media,comm}/**`、`src/main/CMakeLists.txt`（`EVS_PROCESS`）、`src/comm/**`、`config/comm.json`、`install/rk3588/{sbin/mosquitto, include/mosquitto, lib/libmosquitto.so, lib/libssl.so}` |
| 改构建/依赖查找 | 顶层 `CMakeLists.txt`、`cmake/Find*.cmake`；**进程子集** = `src/main/CMakeLists.txt` 的 `EVS_PROCESS`（`all|media|comm|upgrade`，可逗号组合）+ 顶层 `Makefile` 的 `media`/`comm`/`upgrade`/`proc` | `src/*/CMakeLists.txt`、本文 §2.5 |
| 查"为什么跑不起来" | [STATUS.md §4](STATUS.md) | 本文 §3 排障规程 |
| 记测试 / 查回归结果 / 证明"已修复" | [TESTLOG.md](history/TESTLOG.md) | §4 是 L1 冒烟汇总表，§5 是 L2/L3 明细；写完仍按本文 §2.2 顺序验证 |
| 崩溃了 / 程序卡死 / 要抓现场看变量 | `src/common/crash/crash_handler.{h,cpp}`（handler 行为、报告字段、`SetCrashTag`） | [CRASH_DUMP.md](ops/CRASH_DUMP.md)（全流程 + core 命名 + 抓不到的原因（按链路 7 段 27 条））、`scripts/coredump/`（体检 / 开 core / 符号化 / 解析 core / 归档改名 / gcore / systemd 单元）、`scripts/run/{out,build}/start.sh`、[COMMANDS.md §11–§12](ops/COMMANDS.md)、本文 §1.10、BUG_CASES B12/B13 |


## 1.10 崩溃现场采集（2026-11-14 新增，已入库 `f0b7899`）

出事时同时产出两样东西：**人可读报告**（`crash/crash_<app>_<pid>_<epoch>_sig<N>.log`）与**内核 core**（位置由 `core_pattern` 决定）。报告回答「哪个函数、什么信号、哪份配置」，core 回答「变量到底是多少」。

| 层 | 做了什么 | 文件 |
| --- | --- | --- |
| 编译 | 未指定时默认 `RelWithDebInfo`（`-g` → DWARF，gdb 才有变量）+ `-fno-omit-frame-pointer`；可执行加 `-rdynamic`（`backtrace_symbols` 才出函数名） | 顶层 `CMakeLists.txt`、`src/main/CMakeLists.txt` |
| 进程 | `sigaction(SA_SIGINFO\|SA_RESETHAND\|SA_ONSTACK)` 抓 SEGV/BUS/ILL/FPE/ABRT（+QUIT）；写报告 → **解除该信号屏蔽** → `tgkill` 重抛 → 内核落 core；`sigaltstack` 防栈溢出二次崩；`std::set_terminate` 抓未捕获异常 | `src/common/crash/crash_handler.{h,cpp}` |
| 系统 | `core_pattern` 绝对路径 + `%e.%p.%t.sig%s`、`sysctl.d` / `limits.d` 持久化、systemd `LimitCORE=infinity`；启动脚本里 `ulimit -c unlimited` | `scripts/coredump/enable_coredump.sh`、`evs-edgevision.service`、`scripts/run/{out,build}/start.sh` |
| 分析 | 报告符号化、core 批量解析、活进程 `gcore`、**体检（13 项 PASS/WARN/FAIL）**、**归档改名成 `core.<app>.<pid>.<epoch>.sig<N>.<函数>@<文件>:<行>`** | `scripts/coredump/{check_coredump_env,symbolize_report,analyze_core,collect_core,gcore_now}.sh` |

**四条必须记住的约束**

1. handler 只能 async-signal-safe：不用 `snprintf` / `malloc` / `std::cerr` / `localtime` / `strsignal`；数字与时间手写、路径与 tag 在安装时预格式化、写盘只用 `open`/`write`、栈用 `backtrace_symbols_fd`。
2. **重抛前必须 `sigprocmask(SIG_UNBLOCK)`**：handler 运行期间内核自动屏蔽当前信号，否则 `tgkill` 只挂成 pending、被 `_exit` 丢掉 → 一个 core 都不会有（BUG_CASES B12）。
3. core 只有 `-g` 编译才有变量，且必须配**当时那份二进制 / `.so`**；`-O2` 下部分变量是 `<optimized out>`（实测真实 core 的 `main(argc, argv)` 就是），要逐变量看就用 `make BUILD=out-dbg CMAKE_FLAGS="-DCMAKE_BUILD_TYPE=Debug"` 复现。
4. 报告里「模块(符号+0x偏移)」是**符号内偏移**，符号化要先 `nm` 查符号 vaddr 再加（BUG_CASES B13）。

命令与脚本用法见 [COMMANDS.md §11](ops/COMMANDS.md)（崩溃）/ §12（开机自启）；**全流程（信号 → 内核 → core → 归档）、`core_pattern` 格式符全表、"为什么抓不到"的原因（按链路 7 段 27 条）见 [CRASH_DUMP.md](ops/CRASH_DUMP.md)**；实测证据见 [TESTLOG.md §5.19–§5.20](history/TESTLOG.md)。

**已知限制（当前实现没覆盖的）**

1. `sigaltstack` 是**按线程**生效：`InstallCrashHandler()` 只给调用它的线程（主线程）装了备用栈。工作线程栈溢出触发的 SIGSEGV，handler 仍会跑在坏栈上 —— 要在每个工作线程入口各调一次 `sigaltstack`（或提供 `InstallCrashHandlerOnThread()`）才能完全覆盖。普通空指针/越界崩在哪个线程都能抓。
2. 报告里的调用栈是**崩溃线程**的，不含其它线程；要看全线程现场必须靠 core（`analyze_core.sh` 的 `thread apply all bt full`）。
3. `core_pattern` 未改（仍为 `core`）时 core 落在进程 cwd：`start.sh` 会 `cd` 到构建目录 → `out/core.<pid>`；systemd 下用 `LimitCORE` + `enable_coredump.sh` 的绝对路径。
4. 报告目录优先级 `cfg.report_dir` → `EVS_CRASH_DIR` → `./crash`；两个 `start.sh` 把 `EVS_CRASH_DIR` 固定成 `<仓库根>/crash`，所以脚本启动时报告不在 `out/crash`。
5. 内核 `%e` 最多 16 字节：`EdgeVisionService` 会截成 `EdgeVisionServic`。名字要完整/带函数名，用 `collect_core.sh` 归档（它从 exe 与 gdb 取全名、函数、文件、行号）。

---

# 第二部分　接手本项目必须遵守的规定

> 这一部分是**红线**。违反其中任何一条，改动即使在技术上"更好"也算错误交付。

## 2.1 绝对禁止（红线）

| # | 禁止事项 | 原因 |
| --- | --- | --- |
| 1 | 未经任务明确要求**重命名目录 / 重构结构**（如 2026-11-30 的 `moudle_*` → `module_*` 全仓改名） | 会牵动 CMake、全部 `#include` 与文档，必须作为独立任务做 |
| 2 | 使用 **C++17 及以上**特性（`std::any`、`if constexpr`、结构化绑定、`std::string_view`） | 工程标准是 C++14（`CMakeLists.txt:4`） |
| 3 | 引入 `install/` 中**不存在**的新第三方库（OpenCV、gtest、spdlog、fmt…） | 板端依赖固定，加库等于加不可控风险；需要时先提方案 |
| 4 | 修改 `install/`、`3rdparty/`、`out/`、`build/` 里的第三方文件或旧产物 | 非仓库内容，改了下游无人知晓 |
| 5 | `git push --force` 到 `rk3588` / `main`，或 `git reset --hard`、`git clean -xfd` | 主干历史已重写过一次，二次改写代价极高 |
| 6 | 提交 `out/`、`build/`、`install/`、`3rdparty/`、`.vscode/`（包括 `git add -f`） | 已在 `.gitignore`，属于本机资产 |
| 7 | 重新引入 `src/common/media/` 一类**第二套内存池/框架** | 该试验框架已于 `e30ccb3` 彻底移除，不要再建"新框架" |
| 8 | 做任务范围之外的"顺手修"（批量格式化、调整无关代码风格、改注释排版） | 污染 diff，让 review 与回滚失效 |
| 9 | 在**没有实际执行构建/运行**的情况下声称"已修复/已通过" | 必须给出真实命令与输出 |
| 10 | 擅自改动 `main` 分支或推送其他远程分支 | 只操作 `rk3588`，其他分支需用户明确指定 |
| 11 | **未经用户明确同意执行 `git push`**（每次推送前必须先问，见 §2.6 第 9 条） | 用户 2026-11-14 明确要求：**远程可见的写操作必须先征得同意**，由用户决定"什么时候推、推哪几笔" |
| 12 | 修完问题却不把「**原因 + 解决措施**」写进 `docs/interview/INTERVIEW.md` §4（追加一题：现象 → 根因原理（到函数级位置）→ 解决措施 → 面试怎么讲） | 用户 2026-11-30 明确要求：修过的每个问题都要能直接当面试题讲；分析只留在当次对话里 = 没沉淀，下一个人（或面试时的自己）要重做一遍 |

## 2.2 构建与验证规定

1. **默认原生构建**（本机是 aarch64 板端，不需要交叉编译），首选顶层 Makefile：
   ```bash
   make                                   # = cmake -S . -B out + cmake --build out -j$(nproc)
   ```
   等价手写：`cmake -S . -B out && cmake --build out -j"$(nproc)"`。默认构建目录 **`out/`**（`build/` 是历史目录，不再使用）。
2. **不要盲目 `rm -rf out` / `rm -rf build`**：两者缓存里的 `CMAKE_HOME_DIRECTORY` 都指向本机，未必失效。要清就 `make distclean FORCE=1`（⚠ 会删该目录下手写的 `run.sh`）。
3. 改了 `CMakeLists.txt` / `cmake/Find*.cmake` 后，必须**重新 configure**（`make reconfigure` 或 `cmake -S . -B out`），不能只 `cmake --build`。
4. ✅ **P1-2 已修（2026-11-12）**：`BUILD_RTSP_MODULE` 已补成正式 `option(... ON)`，新构建目录也会编 `rtsp`。若有人显式 `-DBUILD_RTSP_MODULE=OFF`，`pipeline` 会因缺 `avformat.h` / `zlm_push_server.h` 而编译失败 —— 那不是环境问题，见 §1.4 第 3 条。
5. 验证顺序固定为：**编译通过 → `make run-media`（冒烟 + 真实主链路）→ 相关可执行**（`testnode` 当前未参与构建，见 §1.5）。
6. 媒体进程需要真实 `/dev/video0` 与 ZLMediaKit 端口；**无设备时崩溃属于已知 P0-2，不算你改坏**，但必须说明"未做运行验证及原因"。
7. x86 构建当前**必然失败**（P0-1）。若任务涉及 x86，必须先补 `install/x86_64` 或给 `FindFFMPEG.cmake` 加 `pkg-config` fallback，而不是靠改代码绕过。
8. 长跑类验证一律套 `timeout`，既避免挂死终端，又顺带验证优雅退出（**程序** `EXIT=0` + 无残留进程）：**要看程序 rc 用 `timeout --preserve-status -s INT 20 scripts/run/out/start.sh`（= 0）或直跑 `out/bin/evs_media`**；`timeout --preserve-status -s INT 20 make run-media` 只能证明「程序自己退干净了」—— make 自身返回 **130**（SIGINT 同时打到 make），判据是日志尾部 `[main] FreeMem 完成，进程正常退出`（通信进程同理：`make run-comm` / 直跑 `out/bin/evs_comm`，尾部 `[comm] 通道已清理，进程正常退出`）。
9. **每次验证都要留痕**：跑完按 [TESTLOG.md](history/TESTLOG.md) 分级记录（L1 一行 / L2 任务小节 / L3 里程碑），必须含命令、结果摘要、结论、未做项；提交代码时同一 commit 带上对应记录。没有记录的"已通过"按 §2.1 第 9 条处理。
10. **修 bug 必须写档案**（用户 2026-11-09 明确要求）：凡是"有原理含量"的 bug —— ① 现象与根因不在同一层 ② 只在特定并发/时序/内存残留下复现 ③ 涉及资源所有权、生命周期、跨组件共享状态 ④ 曾被误判过方向 —— 修完必须在 **[BUG_CASES.md](history/BUG_CASES.md)** 追加案例（固定顺序：现象 → 位置到函数级 → 根因原理 → 修复 → 为什么难发现 → 面试怎么讲），并更新其 §1 索引表；与代码同一批提交。纯笔误 / 单行空指针且无连带语义的，只在 [STATUS.md](STATUS.md) 标注。


## 2.3 C++ 代码规定

| 项 | 规定 |
| --- | --- |
| 标准 | C++14；不引入 17+ 特性 |
| 缩进 / 风格 | 2 空格缩进，K&R 大括号，与现有文件保持一致 |
| 头文件 guard | **新增文件**用 `EVS_<MODULE>_<FILE>_H`；老文件（`MEM_POOL_H` 等）不批量改，随任务落地 |
| 命名空间 | 内存池相关放 `pool`；新增公共组件放对应模块命名空间，**不要**新建 `evs::core` 之类大改造 |
| 内存管理 | 现状是裸指针 + 手工 new/delete；任务内可局部改善，**不要**把整条链路改成智能指针 |
| 日志 | 现状 `printf`/`std::cout`/`std::cerr` 混用；**新代码不要新增逐帧 `printf` + `fflush`**（P1-14） |
| 注释 | 中文，说明"为什么"；不写无信息量的注释 |
| 文件布局 | 一个 `.cpp` 配同名 `.h`；平台相关实现放 `platform/<backend>/`；对外接口不暴露 FFmpeg/MPP 类型，统一转 `FrameBuffer` |
| 错误处理 | 不使用异常跨模块传播；返回码/空指针约定与现有代码一致 |

## 2.4 流水线与内存池规定

1. **取块必有归还**：`acquire()` / `getBlock()` 之后的所有失败分支（读帧失败、编码打开失败、队列满、异常返回）都必须 `release()`。P0-3、P0-4 都是漏了这一步（均已修复）；`push_input_pipe()` 队列满丢块那条路径仍未处理（P0-5 一起修）。
2. `push_input_pipe()` **只入队**，不做耗时处理；耗时逻辑放节点自己的 `run()` 线程。
3. 链路的**终点节点负责 `m_queue.release(block)`**；中间节点处理后继续 `push_input_pipe()`。
4. **接多下游之前先补两件事**：① 扇出拓扑当前不可达（`PipelineBuilder` 只连 `i→i+1`，T9 / STATUS §4.2 第 24 条），要先让 builder 支持 `next: []` 并补一条多分支用例；② 引用计数已完整（P0-5 于 2026-11-10 核实为假阳性：`MemQueue::push` → `MemPool::pushBlock` 加、`release` 减），但下游若**就地改写**同一块仍会互相污染，必须约定"只读"或先拷贝。
5. `FrameBuffer` 有两个身份：`Allocate()` 出来的**拥有内存**（`owned_mem`，析构 `Release()` 归还），`BindMemory()` 出来的**纯视图**（`owned_mem == nullptr`，析构 no-op）。业务代码**不得**绕过这两个接口自己 `new/delete` `data[]`；也**不得**按值拷贝 `FrameBuffer`（拷贝已删，要共享就传指针）。
6. 不要绕过 `MemPool` 单例自行管理 `free_list_`；不要新增第二个全局池。
7. **写入块之前必须重绑视图**：`FrameBuffer` 的 `width/height/stride/data[1]` 挂在块上、被所有链路共享，别的链路用完会把视图改成自己的分辨率。任何采集 / 生成帧的后端在写块前都要 `BindMemory(frame->data[0], 本链路输出宽, 高, 格式[, 对齐])`（`data[0]` 恒为块首地址，可安全复用；格式按**实际写入的字节布局**取，不按配置期望）。违反即 P0-14 那种「多路并发时某一路下半屏绿」（TESTLOG §5.12）。

## 2.5 CMake 规定

1. 新增源文件必须显式加入对应 `target_sources` / `add_library`。
2. 新模块使用 `MODULE_LIB_TYPE` 变量，跟随顶层 `BUILD_SHARED_MODULE`（`common_api` 写死 `SHARED` 属于历史例外，不要扩散）。
3. 输出目录统一走顶层全局设置（`out/lib`、`out/bin`），不要自定 `LIBRARY_OUTPUT_DIRECTORY`。
4. 新开关必须 `option(... "描述" ON/OFF)` 给默认值并写注释；**改开关要同步 [ops/COMMANDS.md](ops/COMMANDS.md) §1（构建）与 [ARCHITECTURE.md](ARCHITECTURE.md) §3**（根 `README.md` 只留项目介绍与索引，不再重复构建细节）。
5. 依赖查找只放在 `cmake/Find*.cmake`，不在 `CMakeLists.txt` 里硬编码绝对路径。
6. 链接关系尽量用 `PUBLIC`/`PRIVATE` 表达真实依赖，避免依赖可执行文件层"补链"（P1-1 就是这类问题，修复时一次改到位）。
7. **进程子集开关 `EVS_PROCESS`（2026-11-14）**：定义在 `src/main/CMakeLists.txt`（`set(EVS_PROCESS "all" CACHE STRING ...)`），取 `all | media | comm | upgrade`（可逗号组合，如 `media,comm`），解析成 `EVS_WITH_MEDIA` / `EVS_WITH_COMM` / `EVS_WITH_UPGRADE`；未选中的可执行用 `set_target_properties(X PROPERTIES EXCLUDE_FROM_ALL TRUE)`——**不要用 `if(...) add_subdirectory()` 排除**，否则 `cmake --build out --target X` 与 `make X` 全部失效。新增进程照此追加一个 `EVS_WITH_<NAME>` 分支，并在 `Makefile` 加同名目标。
8. **库边界守卫 T8（2026-11-30）**："谁带 MPP" 是**链接期事实**（`.so` 的 `DT_NEEDED`），改 `PUBLIC`/`PRIVATE` 改不掉；不想让某个进程加载 MPP，只能把源文件搬进不带 MPP 的库。新增 / 调整库依赖后必须跑 `bash scripts/tests/run_t8_deps.sh`（13 条 `readelf`/`nm -D`/`ldd` 断言）：`libcommon_api.so` 不带 MPP 且不定义 `FrameMemAlloc`、`libframe_pool_api.so` 是唯一带 MPP 的公共库、`evs_comm`/`evs_upgrade` 的递归依赖不含 MPP/FFmpeg/ZLM/frame_pool。`make test` 已按 `run_t*.sh` glob 自动纳入。

## 2.6 Git 规定

1. **主干只有 `rk3588`**（远程同名，已建立 upstream）。实验性改动先在本地建 `feature/<主题>` 分支，不要直接在主干堆 WIP 提交。
2. **提交信息格式**：`<模块>: <动词> <对象>`，模块取 `build|capture|encoder|decoder|rtsp|mem|pipeline|docs|test`，例：
   - `pipeline: 修正 read_frame 失败未归还 MemBlock`
   - `docs: 补充 HANDOFF 接手流程`
3. **提交前必查** `git status --short`：不得出现 `out/`、`build/`、`install/`、`3rdparty/`、`.vscode/` 下的文件。
4. **一次提交只做一件事**：代码与文档分开提交（现有两次提交就是这个粒度）。
5. **推送前先 `git fetch origin`** 确认远程未被他人改动；本仓库 `origin` 是 SSH（`git@github.com:DIronPacket/EdgeVisionService.git`），已配 `~/.ssh/id_ed25519`。
6. **禁止 force 推送**。历史已重写过一次；若确实必须重写，前置条件：用户明确同意 + 在本地先打备份 tag。
7. **禁止在有未提交改动时**执行 `git reset --hard`、`git clean -xfd`、`git checkout -- .`。
8. 提交后如需同步，用普通 `git push origin rk3588`；不要推 `main`。
9. **每次 `git push` 之前必须先问用户**（用户 2026-11-14 明确要求，等同 §2.1 第 11 条红线）：
   - 推之前先说清三件事：**要推哪几个 commit**（`git log --oneline origin/rk3588..HEAD`）、**推到哪个分支/远程**、**涉及哪些文件**（`git show --stat`）；
   - 得到用户明确答复（"推" / "可以"）才执行；**不要**在收尾流程末尾自动推送，**不要**因为上一次同意过就默认继续推；
   - 用户没答复 = 不推，把命令留在回复里让用户自己执行或再说一次"推"。
   - `push --force` 属于第 6 条（永远禁止，除非用户**单独**授权并先打备份 tag）。

## 2.7 命名与目录规定

- 新目录小写；流水线节点统一 `pipeline/module_<type>/module_<type>.{h,cpp}`（头保护宏 `MODULE_<TYPE>_H`）；非节点辅助文件（如 `module_record/mp4_muxer.{h,cpp}`）放同目录但不加 `module_` 前缀。
- 公共类型放 `common/`；平台后端放 `platform/<backend>/`；业务节点放 `pipeline/`（未来为 `pipeline/nodes/<name>/`）。
- 配置字段与 schema 以 [ARCHITECTURE.md §4.2](ARCHITECTURE.md) 草案为准，落地时同步该节。
- 对外头文件不暴露 FFmpeg / MPP / ZLM 类型，统一收敛到 `FrameBuffer`、`CodingType` 等内部类型。

## 2.8 环境与资产规定

| 项 | 规定 |
| --- | --- |
| `install/rk3588/lib` | 交付依赖，**不得删除或替换**（尤其 `libmk_api.so`、`librockchip_mpp.so*`、`libavcodec.so.59`） |
| `3rdparty/` | 只放第三方源码包，不要在里面对源码打补丁 |
| `/dev/video0` | 板端独占设备，运行前确认没有其他进程占用；用完释放 |
| 进程管理 | 不 kill 他人进程；自己启动的测试程序用 `timeout` 包裹 |
| 系统层 | **不升级 glibc / 内核 / 驱动**：`libavcodec.so` 最高要求 `GLIBC_2.35`，`libmk_api.so` 依赖 OpenSSL 3，升级即破坏 ABI |
| 端口 | ZLMediaKit 默认 8550（代码里还有 8554 的默认成员，见 P1-11），起服务前确认端口空闲 |

## 2.9 交付前自检清单（每次都要过一遍）

- [ ] 只修改了任务范围内的文件（`git status` / `git diff --stat` 复核）
- [ ] **实际执行**了构建，并保留命令与输出
- [ ] 能运行就运行验证；不能运行则明确说明原因（缺设备 / 缺依赖 / 已知 P0）
- [ ] 无新增编译告警
- [ ] 没有引入 C++17+ 特性、没有引入新第三方库
- [ ] 所有取块失败分支都有 `release`
- [ ] 新文件已加入 CMake、头文件 guard 符合规范
- [ ] 行为/开关变化已同步 README、ARCHITECTURE、STATUS 中受影响的部分
- [ ] 提交信息符合 `<模块>: <动词> <对象>`
- [ ] 若修的是"有原理含量"的 bug：已在 **`docs/history/BUG_CASES.md`** 追加案例（含根因原理与函数级位置），并更新其 §1 索引表
- [ ] 修完的每个问题（bug / 边界 / 错误判断）都已把「**原因 + 解决措施**」写进 **`docs/interview/INTERVIEW.md` §4**（§2.1 第 12 条；现象 → 根因原理 → 解决措施 → 面试怎么讲）
- [ ] 没有提交被忽略目录的内容
- [ ] 如果这一步涉及推送：**已先问过用户并得到明确同意**（§2.6 第 9 条），没有自作主张 `git push`
- [ ] 文档已按 **§2.10 判过级**：只写了本级「必须写」的文件，过程细节在 `docs/history/WORKLOG.md`，没有把现状复制进 `.clinerules` / `AGENTS.md`

## 2.10 文档义务分级（2026-12-03 定；**先判级，再动笔**）

> 起因：2026-12-03 一个"只加了几个协议文件、还没进 CMake"的改动被当成"改基线"处理，在 6 个 md 里各写一段散文；
> 实测基线 `14c00ab` 被写进 **11** 个 md、`T9 256 项` 被写进 **11** 个 md，`.clinerules/00-handoff.md` 与 `AGENTS.md`
> 互为近似重复 —— 改一行代码要同步 6 处散文，文档成本超过代码成本。下面按**影响面**分三级，级别决定"必须写什么、不许写什么"。

| 级别 | 判据（满足任一即进本级） | 必须写 | **不要写** |
| --- | --- | --- | --- |
| **L-A 内部 / 试验** | 只增改实现细节；**未进 CMake**、未接总线、不改对外接口、不改构建方式、不改依赖闭包、不动基线 | `history/TESTLOG.md` **L1 一行**（命令 + 结果 + 未做项）<br>+ 已存在模块的 `README.md` 补一节（同目录说明顺手改） | §0 事实卡、§1.2、附录 B、`WORKLOG.md`、`.clinerules`、`AGENTS.md` **全部不动**；INTERVIEW / BUG_CASES 仅在「本轮修了 bug 或纠正了有原理含量的错误判断」时按 §2.1 第 11/12 条写（**唯一例外**，例如 2026-12-03 的文档治理 → §4.30） |
| **L-B 新能力** | 新增模块 / 节点 / 子系统、新增对外接口或文件、新增构建 target、新增配置项（仍不改基线） | L-A 全部<br>+ `history/WORKLOG.md` **一条**（`### YYYY-MM-DD · 主题`，写清边界与验收）<br>+ 该模块 `README.md` 一节<br>+ 本文 §1.9「任务 → 文件」**一行** | §0 事实卡、附录 B 不动（等入库变 L-C 再写） |
| **L-C 改基线** | 提交入库改变校准点 / 改依赖闭包或构建方式 / 改进程结构 / 修 P0·P1 / 修"有原理含量"的 bug | L-B 全部<br>+ §0 事实卡 + §1.2 + 附录 B（提交级一行）<br>+ §2 对应红线（规则本身变了才改）<br>+ `STATUS.md` 对应行<br>+ 修 bug：`BUG_CASES.md` 案例 + §1 索引 + INTERVIEW §4 一题 | 过程细节的复述（写 WORKLOG 就够，别在 §0 里再抄一遍） |

三条与级别无关的硬要求：

1. **一处一份**：同一句话只写在一个文件，其它地方写字号 + 指针（例：「见 `docs/history/WORKLOG.md` 2026-12-03 条」）。
2. **入口文件不存现状**：`.clinerules/00-handoff.md` 与 `AGENTS.md` 只留跳读表、硬约束、跳转指针；现状唯一真源 = §0，细节唯一真源 = `history/WORKLOG.md`。
3. **判级时机**：L-A / L-B 的代码一旦 `git commit`，下一次改动再判级时它就是 L-C（已经进了基线）；上一轮写过的散文不必回头改，**从现在起只写本级该写的**。

---

# 第三部分　常见任务操作规程

## R1 修一个 P0 / P1 问题（最常做）

1. 在 [STATUS.md §4](STATUS.md) 找到条目，确认**文件:行号**与影响面。
2. 打开对应文件，先读上下文（不要只看那一行），确认现有错误处理约定。
3. **最小改动**：只修这一条，不顺手重构。
4. 构建：`cmake --build build -j8`；如改动涉及 CMake，先 `cmake -S . -B build`。
5. 能验证就验证（板端设备/端口允许时）；不能验证就写清"未验证原因"。
6. 若问题已修复，**同步更新 STATUS.md 对应表格**（删行或改状态），并把行号变化一并核对。
7. 提交：`<模块>: <动词> <对象>`。

## R2 新增一个处理节点（算法 / OSD / 录像都走这套）

1. 在 `src/pipeline/` 下新建 `module_<name>/`（**注意是 `module`**），放 `<name>.h` / `<name>.cpp`。
2. 类继承 `PipelineNode`，实现四个纯虚函数：`create(int channel_id, const std::string& name)`、`start()`、`stop()`、`set_data(const char* config)`。
3. `start()` 起独立线程；`run()` 中 `m_queue.getBlock(100)` → 从 `MemMeta` 取数据 → 处理 → `push_input_pipe(block)`；终点节点改为 `m_queue.release(block)`。
4. 在 `src/pipeline/CMakeLists.txt` 的 `target_sources` 里加 `.cpp`，必要时在 `target_include_directories` 加目录。
5. 装配：**不要手写装配**。要验证一条新链路，改 `config/node.json` 让 `PipelineBuilder` 建（节点类型需先在 `NodeFactory::RegisterBuiltins()` 注册）；临时验证也可以在测试程序里手写 `MemInit` → `create` → `link_to` → `start`，但**不要往 `main_node.cpp` 里加节点名**——入口只剩编排。
6. 若引入新的数据类型，用 `MemMeta::set_ptr<T>()` 挂 slot，并在初始化处声明。
7. 节点自身耗时统计：`profile::NodeProfiler *p = profile::get_profiler(block); p->begin(m_name); ... p->end(m_name);`（判空；`end` 要放在等待下一帧的 sleep 之前）。
8. 多下游扇出前先补多分支拓扑与用例（`PipelineBuilder` 目前只连 `i→i+1`；引用计数已完整，详见 §2.4 第 4 条 / STATUS §4.2 第 24 条）。

## R3 新增平台后端（例如 RGA 预处理）

1. 先读 `src/platform/include/processor_interface.h`，接口是唯一契约。
2. 在 `src/platform/<模块>/<backend>_<模块>.{h,cpp}` 实现，**不暴露 RGA 类型到接口**。
3. 在对应 `CMakeLists.txt` 用 `cmake/FindRGA.cmake` 查依赖，加 `target_link_libraries`。
4. 在工厂里加选择分支（参考 `capture_factory.cpp`）。
5. 同步 ARCHITECTURE §2.5 的接口实现表。

## R4 排障口诀

| 现象 | 先查 |
| --- | --- |
| `cmake -S . -B build` 配置失败 | P0-1：`install/x86_64` 缺失；确认是不是在本机（aarch64）构建 |
| 一启动就段错误（无摄像头 / x86） | P0-2 **已修（T7）**：采集后端不可用或设备/文件打不开时只打印 `[viN] open failed` 并退出该节点线程（不崩、其余链路照跑）；仍崩则查 P0-8（MPP 解码未分配 `FrameBuffer`） |
| 跑几秒后链路停摆、拿不到块 | 失败分支漏 `release` 导致池子耗尽（P0-3、P0-4 已修）；再查各节点 `release` 是否与 `acquire`/`getBlock` 成对（队列满丢最老帧是设计行为，`MemQueue::push` 里已 `release`） |
| 画面撕裂 / 花屏 / 脏数据 | 多下游共用块且被就地改写（扇出尚未启用，T9）；**若 Y 正常、只有 UV 大块绿斑/花屏** → P0-13（`MppEncoder` 一次性拷贝，已修 `c557d89`，TESTLOG §5.11）；**若某一路上半屏正常、下半屏全绿（多路并发才出现，单路正常）** → P0-14（池块 `FrameBuffer` 视图被别的链路改写，采集层未重绑，已修 `eee3b01`，TESTLOG §5.12） |
| `rtsp://` 打开 404、服务关不掉 | P0-6（stop 的 key 与注册不一致）、P0-7（参数校验崩溃） |
| 进程 `Ctrl+C` 无反应 / 停不下来 | 已非 P1-16（T6 已把 `while(1)` 换成 `while (g_run)`）：检查 `main_node.cpp` 里 `signal(SIGINT/SIGTERM)` 是否在 `start_all` 之前装上；停止卡住通常是 `stop()` 在 `join()` 等某个节点线程不退出 |
| 进程退出慢 / `stop_all` 之后还打日志 | 正常：`stop_all` 正序（源头先停），下游要把队列里已到的块处理完；`PushNode::stop()` 里还有 `zlm_rtsp_stop`（媒体注销 + 关 8550 端口） |
| 链接期 `undefined reference to zlm_rtsp_*` | P1-1：`pipeline_api` 未链 `common_api` / `rtsp` |

## R5 文档更新规则

各文档分工固定，不要混写（新增文档必须在本表登记）：

| 文档 | 只写 | 不写 |
| --- | --- | --- |
| [README.md](../README.md) | 项目定位、能做什么、快速开始、状态摘要、文档导航 | 细节问题清单 |
| [ARCHITECTURE.md](ARCHITECTURE.md) | 稳定的分层、数据流、模型、扩展方式、规范 | 临时问题 |
| [STATUS.md](STATUS.md) | 现状、完成度、P0–P2、优化建议 | 未来排期 |
| [ROADMAP.md](design/ROADMAP.md) | 目标、WBS、排期、验收、风险 | 现状细节 |
| [TESTLOG.md](history/TESTLOG.md) | **只有测试证据**：命令、结果摘要、结论、未做项（L1 冒烟 / L2 任务 / L3 版本三级） | 方案、现状盘点、规矩 |
| [BUG_CASES.md](history/BUG_CASES.md) | **已定案 bug 的原理剖析**：现象 / 函数级位置 / 根因 / 修复 / 定位手法 / 面试说法，附 §1 索引表 | 未修问题的跟踪（在 STATUS）、测试命令与结果（在 TESTLOG） |
| [COMMANDS.md](ops/COMMANDS.md) | **常用操作手法**：分类命令 + 作用 + 为什么这么写 + 实测输出（构建 / 运行 / 看内存 / 临时探针 / 进程端口 / git / 坑表） | 结论（在 STATUS）、测试证据（在 TESTLOG）、规矩（在本文） |
| [INTERVIEW.md](interview/INTERVIEW.md) | **对外讲述口径**：高频/核心/深入问答、内核接触面与"不能吹的边界"、C 语言落点与练法、诚实清单 | 新的 bug 原理（在 BUG_CASES）、测试证据（在 TESTLOG）、规矩（在本文） |
| **HANDOFF.md（本文）** | **接手所需的事实快照 + 红线规定 + 操作规程** | 重复上面四份的内容 |
| [WORKLOG.md](history/WORKLOG.md) | **实现细节流水**：按时间正序，一条一个 `### YYYY-MM-DD · 主题`，写清改了什么 / 边界 / 验收（L-B 起才写） | 现状（在 §0）、提交级（在附录 B）、测试证据（在 TESTLOG） |
| `.clinerules/00-handoff.md` / `AGENTS.md` | 入口索引：跳读表 + 硬约束 + 收尾流程；现状只放**一行指针** | **任何现状 / 细节展开**（唯一真源 = 本文 §0 与 `history/WORKLOG.md`，见 §2.10） |

改动后同步更新各文档头部"最后更新"日期。**纯文档提交不更新校准点**（见本文开头的说明）。

## R6 结束一轮工作 / 再次切换对话前

1. 更新本文 **§0 事实卡**、**§1.2 关键坐标**（HEAD、分支、远程 ref）与 **附录 B 变更记录**。
2. **按 §2.10 判级**：只有 L-C 才回写本文 **§0 事实卡 / §1.2 / 附录 B**；过程细节追加到 `docs/history/WORKLOG.md`。`.clinerules/00-handoff.md` 与 `AGENTS.md` **不再存现状**（只有一行指向 §0 的指针），改基线时校对一眼指针是否仍指向正确章节即可。
3. 确认工作树干净，或明确记录未提交改动的意图。
4. 若 STATUS.md 中的问题被修复，同步删改对应行。
5. 若新增/删除章节，检查 §0.1 跳读表与 `.clinerules/00-handoff.md` 的章节引用是否仍准确（两处都按章节名引用，不写行号，避免漂移）。

---

# 附录 A　接手自检命令（复制粘贴即可）

```bash
cd /mnt/nvme/workspace/EdgeVisionService

# 1) git 状态：应与 §1.2 一致（分支 rk3588、工作树干净；HEAD 不比校准点旧即正常）
git --no-pager branch -vv
git --no-pager log --oneline -5
git status -sb
git --no-pager remote -v

# 2) 环境：应与 §1.3 一致（aarch64 / cmake 3.22 / g++ 11.4 / 8 核）
uname -m; cmake --version | head -1; g++ --version | head -1; nproc

# 3) 依赖是否在位
ls install/rk3588/lib | grep -E 'libmk_api|librockchip_mpp|libavcodec'
ls install/rk3588/include | grep -E 'zlmediakit|ZLMediaKit|libavcodec'

# 4) 构建（约 1 分钟；失败先对照 §2.2 与 STATUS P0-1）
make 2>&1 | tail -20

# 5) 冒烟运行：期望 4 路出帧，Ctrl+C 后 "[main] FreeMem 完成，进程正常退出"
make run-media

# 6) 通信进程（无 broker 只告警，不退出）：make run-comm
#    testnode 当前未参与构建（add_subdirectory(test) 为注释状态）；
#    需要时取消注释 → make reconfigure && make → timeout 20 make run-node
```

# 附录 B　变更记录

> 本表只记**提交级**变更（哪笔 commit、改了什么、校准点是否前移）。
> 实现细节（为什么这么改、边界在哪、验收数据）在 **[WORKLOG.md](history/WORKLOG.md)**，本文不再复述。

| 日期 | 变更 | 基线提交 |
| --- | --- | --- |
| 2026-11-05 | 新建本文：整理接手流程，明确"当前情况 / 必须遵守的规定"两部分 | `e30ccb3` |
| 2026-11-05 | 清理 remote 遗留的 `src/common/media/`、`src/pipeline/moduleRtsp/`，强推 `rk3588`；文档去除 media 试验框架描述 | `e30ccb3` |
| 2026-11-05 | 新增 AI 自动接手入口 `.clinerules/00-handoff.md`、`AGENTS.md`；HANDOFF 增加 §0 事实卡、§0.1 按需跳读表；§1.2 坐标前移 | `15e4438` |
| 2026-11-05 | 新增 `config/push.json` 推流配置（分辨率/编码/协议/端口/fps/码率）并打通到采集与推流节点；HANDOFF 同步 §0/§1.2/§1.4/§1.6/§1.8/§1.9，校准点前移 | `283bab5` |
| 2026-11-05 | 新增节点耗时统计（`common/profiler`，每块一个 `NodeProfiler`）与终点节点 `PrintNode`，链路变为 vi→rtsp→print；顺手修掉 `ViNode`/`PushNode` 的 `std::atomic<bool> running_` 未初始化（P0-12）。HANDOFF 同步 §0/§1.2/§1.4/§1.6/§1.7/§1.8/§1.9/R2，校准点前移 | `9678e42` |
| 2026-11-05 | 报表增加实测 fps（`report(frame_no, fps)` + `PrintNode` 窗口统计）；用 30/15/10/60 fps 实测校正「首尾跨度」与帧率的口径 | `3ee3913` |
| 2026-11-05 | 修复 P0-3：`read_frame` 失败分支未归还 `MemBlock`，fps 配得比采集端高时几十帧后池子耗尽、链路静默停摆（gdb 栈定位到 `MemPool::acquire`）。校准点前移 | `d158eca` |
| 2026-11-08 | 新增预处理框架 `src/common/preprocess/`（`pre::ImagePreprocessor` 门面 + `FrameConverter` / `FrameDrawer` / `OsdRenderer` / `glyph_source`；像素级实现留 TODO，未实现分支返回 `ERR_NOT_IMPL`）；新增开关 `BUILD_FREETYPE_OSD`（默认 OFF，`install/` 无 freetype，OSD 先用内置点阵字体）；同步 ARCHITECTURE §1/§3、README §3.1、本文 §1.4/§1.9。**已入库，见右列 commit** | `e82e39e` |
| 2026-11-08 | 新增中间节点 `pipeline/module_vpss/`（`VpssNode`）：生命周期/配置解析/槽位挂载/耗时统计/失败归还等样板代码已实现并实测通过（透传、输出帧、池子不泄漏），`process_frame()` 留空返回 true（等价透传）由使用者填；`pipeline/CMakeLists.txt` 加源文件与 `common/preprocess` 头路径；同步 ARCHITECTURE §1、本文 §1.4/§1.9。**尚未接入 `main_node.cpp`**（装配留到 M1 T5/T6） | `e82e39e` |
| 2026-11-08 | 新增设计文档 `docs/design/DESIGN_MULTI_PIPELINE.md`（提案，无代码改动）：`push.json` → 多链路 `node.json` + 全局配置对象 `NodeConfigManager` + 进程级资源上提（`MediaServer` 等 16 项）；含行业方案调研、四方案比选（A 轻量装配 → B 内核注入）、M1–M3 分期与人日、风险表、M1 文件级改动清单。同步本文 §1.4/§1.9 | `d9f5ca2` |
| 2026-11-08 | `DESIGN_MULTI_PIPELINE.md` 二次修订（纯文档）：与用户确认 8 项决策 D1–D8（**目标 4 路 × 30fps = 1 路 `/dev/video0` + 3 路 mp4 循环**；RTSP 共用 8550 端口只分 `stream`；不做热加载/鉴权/子码流；保持单进程；**迁移完成后删除 `config/push.json`**）；新增 §10 概念详解（主/子码流必要性、热加载边界、鉴权 vs rtsps）、§11 4 路容量估算与板端验收阈值；任务表加 **T7b**（`FfmpegCapture` 循环 + 缩放，当前 EOF 即停、且不缩放）、**T10a**（池块数 50 / 队列深度 20 配置化，4 路必做），M1 工期 5–8 人日。**无代码改动，仍为提案** | `d9f5ca2` |
| 2026-11-08 | 新增 `docs/history/TESTLOG.md`（测试与验证记录）：按 **L1 冒烟 / L2 任务 / L3 版本** 三级粒度记录「命令 + 结果摘要 + 结论 + 未做项」，含模板、必填项、维护约定与 token 成本评估；归档既有三项结论（基线冒烟、`VpssNode` 验证、`node.json` 语法校验）。同步本文 §1.4/docs 行、§1.9 跳读表、R5 文档分工表 | `d9f5ca2` |
| 2026-11-08 | 提交入库：`e82e39e`（预处理框架 + `VpssNode`，22 文件；提交前构建 `EXIT=0`）+ `d9f5ca2`（多链路设计 + `config/node.json` + `TESTLOG` 制度，6 文件）。同时回写 §0 事实卡、§1.2 坐标（HEAD / 代码校准点）、`.clinerules/00-handoff.md` 与 `AGENTS.md` 现状卡，并把附录 B 里标「未提交」的行补上实际 commit | `e82e39e` / `d9f5ca2` |
| 2026-11-08 | **T1 修 P0-6 / P0-7**（`src/platform/rtsp/zlm_push_server.{cpp,h}` + 新增 `scripts/tests/`）：流/服务 key 改为 ctx 自带并由 `ServerKey` / `StreamKey` 唯一生成（原 `bind_ip` 从未赋值，stop 拼出 `":8550"` 故停止路径静默失效）；新增 `ReleaseServerRef()` 收敛三处 `ref_cnt` 释放（原重复注册分支 `ref_cnt++` 后直接 return，导致 server 永久滞留、`mk_stop_all_server()` 永不执行）；stop / 送帧改为先按句柄在表内定位再解引用（避免已停句柄 UAF）；`!out_code` 判空移到最前；新增只读自检 `zlm_rtsp_stream_count` / `zlm_rtsp_server_count`。验收：`./scripts/tests/run_t1_zlm_rtsp_key.sh` → `ALL PASS (fails=0)`（18 项），全量构建 `EXIT=0`、冒烟 `EdgeVisionService start`，详见 TESTLOG §5.5 | `87127e0` |
| 2026-11-08 | 内存池归属定案（两次纯文档提交，**无代码改动、无需重新编译**）：`f87211f` 新增 `DESIGN_MULTI_PIPELINE.md` **§11.6**（现状事实：池为进程级单例、块尺寸统一硬编码 1080p、**一块挂所有 profile**、单一 `free_list_`、`acquire(name)` 无归属语义；A/A+/B 三方案对比；共享池三风险；内存账 199MB/92MB/63MB；DeepStream、GStreamer、ZLMediaKit、SRS、NVR 业界对照）+ `node.json` 增补 `global.pool.quota_per_channel`；`b6c639c` 把结论记为 **D9 = A（共享池 + 每路配额）**，A+ 不实施，**T10a 范围与人日扩为 1.5**（块数 + 队列深度 + 配额计数 + 丢帧分类计数 + 健康指标） | `f87211f` / `b6c639c` |
| 2026-11-08 | **T2 新增 `NodeConfigManager`**（新模块 `src/common/configmgr/`：`node_config.h` 数据模型 + `node_config_manager.{h,cpp}`；`src/common/CMakeLists.txt` 注册源文件与头路径）：v1 `node.json` 解析（字段级校验、错误带字段路径如 `pipelines[0].nodes[1].config.port`、`${global.*}` 整值引用保留 JSON 类型、节点未写时注入 `global.media.rtsp.{port,app}`、默认值合并）+ v0 `push.json` 单链路适配（`vi` → `push(name=rtsp)` → `print`，与现 `main_node.cpp` 一致）；单例 + 不可变快照，**校验失败不破坏已生效快照**，`load_with_fallback()` 优先 v1、显式路径不回退。新增验收脚本 `scripts/tests/run_t2_node_config.sh` + 7 份 `fixtures/*.json`（53 项断言 → `ALL PASS (fails=0)`），全量构建 `EXIT=0`、冒烟 `EdgeVisionService start`，详见 TESTLOG §5.6。**尚未接入 `main_node.cpp`**（T5/T6 才用）；`global.pool.*` 仍无人读取（T10a）；`config/node.json` 的本地改动按约定未入库 | `8d87731` |
| 2026-11-08 | **T5 新增 `NodeFactory` + `PipelineBuilder`**（`src/pipeline/node_factory.{h,cpp}`、`pipeline_builder.{h,cpp}`）：`NodeFactory` 为 type→节点单例注册表（内置 `vi`/`vpss`/`push`/`print` 集中注册在 `RegisterBuiltins()`，重复注册被拒不覆盖，未知 type 返回 `nullptr` 并写 `last_error()`，**不抛异常**）；`PipelineBuilder` 消费 `NodeConfigManager` 的 `PipelineDesc`，先 `check_order` 校验拓扑（R1 至少 2 节点 · R2 首节点必须 `vi` · R3 末节点必须 `push`/`print` · R4 `vi` 只能首位 · R5 `print` 只能末位，错误带字段路径 `pipelines[i].nodes[j].…`），再按 `create → node->create → set_data → link_to` 装配连线，`build_all` 单链失败隔离（N3）、`start_all` 倒序 / `stop_all` 正序。`pipeline/CMakeLists.txt` 加 2 源文件并 **`PUBLIC` 链 `common_api`**（同时消除 §1.4 第 4 条那处隐式依赖）；新增 `scripts/tests/run_t5_builder.sh` + `t5_builder.cpp`（64 断言 → `passes=64 fails=0 skips=2`），真实 `config/node.json` 建成 4 条链（ch0 4 节点、ch1~ch3 各 3 节点），T2/T3 回归通过，详见 TESTLOG §5.8。**只 build 不 start**（启停顺序留 T6/T7 板端验）；`main_node.cpp` 仍未接入（T6） | `b461ece` |
| 2026-11-08 | **T6 重写真实入口 `main_node.cpp`（builder 驱动 + SIGINT 优雅退出）**：删除 v0 手写装配（3 个 `make_shared` + 2 次 `link_to` + 自写候选路径读取 `load_push_config()`）、`while(1)` 死循环与永不执行的 `stop()`；新流程 `NodeConfigManager::load_with_fallback(argv[1])` → `MemManager::MemInit()` → `PipelineBuilder::build_all()`（单链失败只告警、全失败退出码 1）→ `std::signal(SIGINT/SIGTERM)` → `start_all()` → `while (g_run) 200ms` → `stop_all()` → `sets.clear()` → `FreeMem()` → `return 0`；信号处理只写 `volatile sig_atomic_t`（异步信号安全）；入口不再出现任何节点名/设备路径，并显式打印「配置里写了但尚未接线」的 `global.pool.*`（T10a）。实测：v0 单链路真拉 `/dev/video0` 12s（30fps 稳定）→ SIGINT → `vi0 → rtsp0 → print0` 正序停止 → ZLM 媒体注销 + 关 8550 → `FreeMem 完成` → `EXIT=0`、无残留；v1 `node.json` 4 条链全部建成并启动、逐链正序停止后同样 `EXIT=0`（ch1~ch3 因 `ViNode` 写死同一 `/dev/video0` 打不开设备，属 P0-2/T7）。T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS` 回归通过，详见 TESTLOG §5.9 | `29ab58b` |
| 2026-11-09 | **T7 `ViNode` 按 `vi.src` 前缀选采集后端 + 修 P0-2**（`pipeline/module_vi/module_vi.{h,cpp}`）：新增匿名命名空间 `ResolveSrc()`（`dev:`→`CAPTURE_V4L2`；`file:` / `rtsp://` / `rtmp://` / `http://` / `udp://`→`CAPTURE_FFMPEG`；无前缀按老规则兜底。`dev:` 只写设备路径时补成 V4L2 契约的 5 段 `设备:宽:高:格式:fps`，写一半直接报错）；`set_data()` 优先读 `vi` 段、回落 `push` 段，`src` 解析失败只告警、不静默降级；`run()` 改用 `CreateCapture(m_capture_type)`，工厂返回 `nullptr` 时报错并退出该节点线程（**P0-2 不再空指针解引用**），`open()` 失败分支补 `m_queue.release(block)`；`vi.src` 缺省时行为与 T7 前一致（v0 `push.json` 不变）。实测：v0 单链路不变（29.6–30fps）→ `EXIT=0`；v1 四路 = `dev:/dev/video0`（V4L2, 1920×1080）+ 3 个 `file:...mp4`（FFmpeg, 1024×576）全部 open 成功、**四路同时出帧** 29.96/23.96/23.93/23.94fps → SIGINT → 逐链正序停止 → `FreeMem` → `EXIT=0`；设备/文件打不开时只 `[vi0] open failed` 并干净退出（无段错误）；T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS` 回归通过，详见 TESTLOG §5.10 | `eac4bb0` |
| 2026-11-09 | **修 P0-13：`MppEncoder` 按平面拷贝 NV12**（`platform/encoder/rk_mpp_encoder.cpp`，+26/−1）：`encode()` 原先把 `fb->data[0]` 起 `data_size` 字节一次性 `memcpy` 进 MPP buffer，但 `FrameBuffer::BindDataPointers()` 里 `data[1]`（UV）偏移按**池块分辨率**算（`base + stride[0] * 池块高`），本帧比池块小时（1024×576 的 mp4 跑在 1920×1080 池块上）UV 段拷到的是本帧 Y 之后的内存残影 → 播放端 Y 正常、UV 大块绿斑/花屏（T7 让四路出现不同分辨率后暴露）。改为 Y、UV 分别从 `data[0]`/`data[1]` 拷贝（UV 紧接 Y，offset = `hor_stride * ver_stride`），`data_size == 0` 按 `stride * height * 3 / 2` 兜底，`data[0]`/`data[1]` 为空时归还 buffer 并返回 false。实测：四路 45s → 编码错误 0、29.82/23.94/23.93/23.96fps、SIGINT 正序停止 `EXIT=0`；拉流 UV 统计 `U=128.1±10.9 / V=128.0±1.6`（修复前 `105.4±41.1 / 105.5±41.2`，源 `126.6±11.0 / 128.2±1.7`），ch0 1080p 无回归；T5/T3/T2 回归通过，详见 TESTLOG §5.11 | `c557d89` |
| 2026-11-09 | **修 P0-14：两个采集后端写块前按本链路分辨率重绑 `FrameBuffer` 视图**（`platform/capture/v4l2_source/v4l2_capture.cpp` +24/−1、`platform/capture/ffmpeg_source/ffmpeg_capture.cpp` +9）：`MemMeta` 里的 `FrameBuffer` 是**块级共享视图**（`data[0]/data[1]/width/height/stride` 存在块上，四条链路共用同一个全进程池块），`FfmpegCapture::transfer_frame()` 写完自己那帧就把视图改成自己的分辨率（1024×576 / `hw_stride=1024`）再随块归还池子；`V4l2Capture::read_frame()` 取到这种块后**直接沿用** `frame->stride[0]` 去开 `sws_scale`，于是 1080p 路按 `stride=1024` 写 1080 行、Y 平面只覆盖 `1024×1080` 字节（= 576 行 × 1920），剩余部分保持旧数据/0 → 播放端**上半屏正常、下半屏（约 47% 以下）全绿**，且随块复用**间歇出现**（单跑 ch0 时 176 帧全好）。改为两个采集后端在 `sws_scale` 之前各自 `BindMemory(data[0], 本链路宽, 本链路高, FMT_NV12[, 128])`（`data[0]` 恒为块首地址；V4L2 侧固定 NV12 因 `sws_getContext` 输出恒为 `AV_PIX_FMT_NV12`，ffmpeg 侧 `align=128` 与原 `hw_stride` 算法一致，Y/UV 指针改取重绑后的 `data[0]/data[1]`），V4L2 侧另补 `sws_scale` 返回行数校验（异常则 `VIDIOC_QBUF` 归还并丢帧）。实测：四路并发拉流解码 ch0（1920×1080）**坏帧 0/166**（修复前四路 51/64、两路 63/129）、ch1（1024×576）**0/73**；四路 fps 照常（29.9 / 23.9×3）；T5 `passes=64` / T3 `passes=104` / T2 `ALL PASS`；冒烟 `EdgeVisionService start`，详见 TESTLOG §5.12 | `eee3b01` |
| 2026-11-09 | 新增 **`docs/history/BUG_CASES.md`（bug 档案 · 面试要点）**：收录 9 个已定案缺陷（B1 RTSP key/ref_cnt、B2 出参判空、B3 漏 release 抽干池、B4 atomic 未初始化、B5 工厂 nullptr、B6 UV 平面错位、B7 池块视图被改写、B8 `while(1)` 挡停止、B9 配置值与素材不符），每案含**现象 / 函数级位置 / 根因原理 / 修复 / 为什么难发现 / 面试怎么讲**，另附 10 条排查方法论（M1–M10）。同时把「**修掉有原理含量的 bug 必须追加档案**」写成强制规定：本文 **§2.2 第 10 条**、§2.9 自检清单、R5 文档分工表、§0.1 跳读表，以及 `.clinerules/00-handoff.md` 硬约束第 9 条与 `AGENTS.md` 入口清单（用户 2026-11-09 要求） | 本文纯文档，不改变代码校准点 |
| 2026-11-10 | **修 P0-9：`MemInit()`/`FreeMem()` 每轮净漏 12.44 MB**（`common/frame_buffer.h`、`common/MemManager/MemManager.cpp`，并删除已无引用的 `common/type_registry.h`）：`FrameBuffer` 头注释写「只是视图、不负责释放」，`Allocate()` 却 `new[]` 了一块，`FreeMem()` 只 `delete` `MemMeta`/`MemBlock` → 每块 6.22 MB 像素缓冲无人认领。现 `FrameBuffer` 增 `owned_mem`（`Allocate()` 记录的基址）+ `Release()`（`delete[]` 后清 `data[]`/`native`），`BindMemory()` 视图的 `owned_mem` 恒为 `nullptr`、`Release()` 不碰别人的内存；`MemInit()` 删掉残留的 `new MemBlock`、`Allocate()` 失败时 `delete` + 继续；`FreeMem()` 逐槽 `Release()` → `delete`。实测（`mallinfo2().uordblks + hblkhd` 口径）：修复前每轮 +12,443,648 B，修复后 init 12.52 MB → free 82 kB、6 轮零增长；四路 29.9/23.9fps → SIGINT → `FreeMem 完成`、退出码 0。详见 TESTLOG §5.13 / BUG_CASES §2.10 | 工作树（2026-11-10） |
| 2026-11-10 | **P0-10 收口：`FrameBuffer` 改 RAII + 禁拷贝**（`common/frame_buffer.h` +15/−3、`common/MemManager/MemMeta.h` −12）：P0-9 加的 `Release()` 仍"靠调用方记得调"，且结构体可拷贝（`Allocate()` 来的两份 `owned_mem` → 双释放）。现 `~FrameBuffer()` 调 `Release()`、拷贝构造/赋值 `= delete`，`MemMeta` 里 `slot_free<FrameBuffer*>` 特化随之删除（主模板 `delete t` 一句即归还），槽位侧不再需要认识 `FrameBuffer`。**加了析构必须连拷贝一起禁**——ASAN 反证：只加析构不禁拷贝＝隐式拷贝必双释放（`attempting double-free`，两次 `Release()`）。栈上视图（`BindMemory()`）`owned_mem == nullptr`，析构 no-op，实测外部缓冲不受影响。验证：`BUILD_RC=0`；`/tmp/meta_probe` 与 `/tmp/mem_probe 2 6` 数值与 P0-11 一致（6 轮恒定 82,080 B）；`/tmp/fb_real_probe`（真实头文件 + ASAN）零错误零泄漏；拷贝探针 2 处 `use of deleted function`；四路 `testnode` SIGINT → `释放 50 块 / 100 个槽位` + 退出码 0。详见 TESTLOG §5.15 / BUG_CASES §2.10 后续段 | 工作树（2026-11-10） |
| 2026-11-10 | **修 P0-11：`MemMeta` 槽位从不销毁 + 节点自建槽位漏收**（`common/MemManager/MemMeta.h`、`MemManager.cpp::FreeMem`、`pipeline/module_vpss/module_vpss.cpp` 注释）：`data_map_` 存 `void*`，而 `void*` 既不能安全 `delete`（UB、不调析构）也调不到 `MemSlot<T>::freeObj()` —— `set_ptr()` 覆盖同名即丢旧槽位（实测 32 B/次）、`FreeMem()` 只能按 `imgMap` 点名、`VpssNode` 懒创建的 `vpss_out` 帧整块 6.22 MB 漏收。现 `MemSlot` 继承 `MemSlotBase`（虚析构）+ `~MemSlot(){ freeObj(); }`，`MemMeta` 存 `MemSlotBase*` 并补 `clear()` / 析构 / 删拷贝，`set_ptr` 覆盖前先释放旧槽位（同一指针重复登记则保留在用对象），`slot_free<FrameBuffer*>` 先 `Release()` 再 `delete`，`data<T>` 改 `dynamic_cast` 校验（同修 P1-10）；`FreeMem()` 统一 `clear()`。实测：`MemMeta` 探针 2 槽位 12.52 MB → 覆盖同名不增帧 → `clear() released=2` → 回落 78 kB；`MemInit(2)+FreeMem()` 6 轮恒定 82,080 B（修复前每轮 +128 B）；四路 `testnode` SIGINT 打印 `FreeMem: 释放 50 块 / 100 个槽位`、退出码 0。详见 TESTLOG §5.14 / BUG_CASES §2.11 | 工作树（2026-11-10） |
| 2026-11-10 | **README 按 2026-11-10 状态重写 + P0-5「引用计数未实现」假阳性全仓纠正**（`README.md` 10 处、`docs/HANDOFF.md` §1.2/§2.4/R2/R4、`docs/ARCHITECTURE.md` §2.3/§2.4、`docs/design/DESIGN_MULTI_PIPELINE.md` 6 处、`docs/design/ROADMAP.md` 5 处）：阶段卡 P0 计数改为「14 项 / 已修 10 项 / 剩 3 项」；限制段改为真实缺口（扇出拓扑不可达 `pipeline_builder.cpp:156-159` 只连 `i→i+1`、下游就地改写）；补池块过分配（`capacity = w*h*3`：1080p NV12 实需 2.97 MB / 实分 6.22 MB）与编码器按平面拷贝（P0-13）；文档导航补 `BUG_CASES.md`；红线补「`FrameBuffer` 不可拷贝」。**P0-5 经代码核实为假阳性**：`acquire→addUser`、`MemQueue::push→MemPool::pushBlock→addUser`、`release→subUser`、`userCnt()==0→reset` 整链完整，与 STATUS §4.1 第 5 条一致 | `bd2077f` |
| 2026-11-10 | **新增 `docs/ops/COMMANDS.md`（常用命令手册）**：按「构建 / 运行与优雅退出 / 看内存 / 临时探针 / 进程·端口·线程·设备 / 自检脚本 / Git / 文档一致性体检 / 踩坑表 / 一屏自检」10 类归档本机实操命令，每条给**作用 + 为什么这么写 + 实测输出**，并标注 ✅ 实测项与日期；同步 5 处入口（本文 §0.1 跳读表、§1.4 `docs/` 目录行、R5 文档分工表、`README.md` §6 导航、`.clinerules/00-handoff.md` 跳读表与 `AGENTS.md` 入口清单）。实测依据：ASAN 探针 `CC_RC=0/RUN_RC=0`、`mem_probe 2 3` 每轮回落 82,080 B、`meta_probe clear() released=2`、禁拷贝反证 `CC_RC=1`、`timeout --preserve-status -s INT 10 testnode` → `EXIT=0` + `ss` 见 `*:8550` + `VmRSS=172708 kB`、`git check-ignore` 命中 `build/`；另记环境事实「`ffplay` / `valgrind` 未安装，`ffprobe` 在 `3rdparty/rk3588/ffmpeg/bin/`」 | 本次提交（纯文档，不改变代码校准点） |
| 2026-11-11 | **新增 `docs/interview/INTERVIEW.md`（面试问答手册）**：三档问答（高频 20 题 / 核心 15 题 / 深入 12 题）+ **§5 内核接触面**（直接：V4L2 `ioctl`+`mmap` 全时序；间接：MPP `/dev/mpp_service`、DMA 堆、ZLM epoll、procfs；并给出"不能吹的边界"对照表）+ **§6 C 语言 8 个落点**（每个给文件/行号、C 概念、练法与面试问法）+ §7 4 周准备路线 + §8 诚实清单/简历 bullet + §9 问题→代码位置速查。全部结论对齐 STATUS §4.1/§4.2、DESIGN §11、TESTLOG §5 与 BUG_CASES B1–B11；同步 5 处入口（本文 §0.1 跳读表、§1.4 `docs/` 行、R5 文档分工表、`README.md` §6 导航、`.clinerules/00-handoff.md` 与 `AGENTS.md`） | 本次提交（纯文档，不改变代码校准点） |
| 2026-11-11 | **帧内存改由 MPP DRM 缓冲提供**（新增 `common/frame_mem.{h,cpp}`；改 `common/frame_buffer.h`、`common/MemManager/MemManager.cpp`、`common/CMakeLists.txt`，其余零改动）：`FrameBuffer::Allocate()` 不再 `new[]`，改为 `pool::FrameMemAlloc()`（懒建 `MppBufferGroup(MPP_BUFFER_TYPE_DRM)` → `mpp_buffer_get` → `mpp_buffer_get_ptr`），句柄存新字段 `FrameBuffer::native`，`Release()` 对称走 `pool::FrameMemFree()`（`mpp_buffer_put`）；`MemManager::FreeMem()` 末尾加一行 `pool::FrameMemDeinit()`（`group_clear` + `group_put`），因为 `mpp_buffer_put` 只把缓冲挂回组的 unused 链表、不还系统。MPP 头只在 `frame_mem.cpp` 里（`EVS_FRAME_MEM_MPP` 宏隔离），**x86 / 离线探针仍走 `new[]`，`FrameBuffer` 的字段、`BindMemory()`、RAII、禁拷贝全未动**。依赖面：`common_api` 从此 `find_package(MPP REQUIRED)` 并 `PUBLIC` 链 `librockchip_mpp`（仅 rk3588 分支）。验证：`BUILD_RC=0` / warning 0；探针 `/tmp/mpp_pool_probe 2 2` → 记账 12,441,600 B、`data[1]-data[0]=2073600`、`FreeMem` 后归零、fd `11→11`（delta 0）；`/tmp/mpp_rss_probe 50` → 296 MB → 归零；四路 `testnode` 拉流 ch1 `U=128.1±10.9 / V=128.0±1.6`（源 126.6±10.9 / 128.2±1.7）、`hal_h265e` 0 报错、29.18/23.94/23.94/23.78fps、`EXIT=0`；T5/T3/T2 全通过。详见 TESTLOG §5.16 | 本次提交 |
| 2026-11-12 | **新增顶层 `Makefile`（薄包装）+ 默认构建目录改为 `out/`，并修 P1-2**：`Makefile` 只转发给 CMake（无源码/依赖规则），目标 `all`/`build` `configure` `reconfigure` `rebuild` `clean`（走 CMake `--target clean`，保留手写 `run.sh`）`distclean`（需 `FORCE=1`）`run` `run-node` `run-sh` `test` `test-t5` `info` `help`；变量 `BUILD ?= out`、`JOBS`、`CMAKE_FLAGS`、`PLATFORM`、`APP`、`NODE`、`CFG`、`ARGS` 均可覆盖；`RUN_ENV` 内联 `run.sh` 的 `LD_LIBRARY_PATH`，所以不依赖未入库脚本。`.gitignore` 增 `out/`。**换目录立刻暴露 P1-2**：`BUILD_RTSP_MODULE` 从未 `option()` 声明（旧 `build/CMakeCache.txt` 手工设过 ON 掩盖了它），新目录默认关 → `rtsp` 不加入 → `pipeline` 缺 `avformat.h` / `zlm_push_server.h` 编译失败；已在 `src/platform/CMakeLists.txt` 补 `option(BUILD_RTSP_MODULE "..." ON)`。实测：`make` → `[100%] Built target EdgeVisionService` 0 error、`out/lib` 出 6 个 `.so`（含 `librtsp.so`）；`make help` / `make info` RC=0；`make distclean` 无 `FORCE=1` 时 RC=1 拒绝执行。详见 TESTLOG §5.18 | `本次提交` |
| 2026-11-14 | **崩溃采集补齐（流程 / 命名 / 体检 / 启动脚本）**：新增 `docs/ops/CRASH_DUMP.md`（信号→handler→`do_coredump` 七步时序、`core_pattern` 格式符全表、`%e` 16 字节截断、抓不到的原因（按链路 7 段 27 条）按链路分段、本机实测结论表）；新增 `scripts/coredump/check_coredump_env.sh`（13 项 PASS/WARN/FAIL 只读体检）、`scripts/coredump/collect_core.sh`（gdb 解析崩溃帧 → 归档目录 `core.<app>.<pid>.<epoch>.sig<N>.<函数>@<文件>:<行>/`，内含 core 硬链 + `meta.txt`（build-id/core_pattern/ulimit）+ 崩溃线程栈 + 全线程栈 + `.so` 列表 + 自动配对的 `report.log`）；新增 `scripts/run/{out,build}/start.sh`（`ulimit -c` / `LD_LIBRARY_PATH` / `EVS_CRASH_DIR` / 前台 `exec`）；`enable_coredump.sh` pattern 改 `%e.%p.%t.sig%s`；`evs-edgevision.service` 改 `ExecStart=…/scripts/run/out/start.sh`。文档：`COMMANDS.md` §2.5/§11.7/§11.8/**§12（开机自启）**、本文 §1.4/§1.9/§1.10、`TESTLOG.md` §5.20、`AGENTS.md` 与 `.clinerules` 入口。实测：8 脚本 `bash -n` 全过；体检 `PASS=5 WARN=9 FAIL=0`；探针 core → `…sig11.crash_in_worker@evs_crash_probe.cpp:17`；真实 core → `…sig3.std::this_thread::sleep_for_…@this_thread_sleep.h:82`；两个 start.sh 各 4 路出帧且 `RC=0` | `f0b7899` |
| 2026-11-14 | **目录分类（docs/ 与 scripts/ 分子目录）+ 五份 README**（纯文档/脚本搬迁，无 C++ 改动）：`docs/` 根保留 `HANDOFF`/`ARCHITECTURE`/`STATUS`，新增 `design/`（ROADMAP·DESIGN_MULTI_PIPELINE·DESIGN_PROCESS_SPLIT）、`ops/`（COMMANDS·CRASH_DUMP）、`history/`（TESTLOG·BUG_CASES）、`interview/`（INTERVIEW）；`scripts/` 的 `diag/` 改名 `coredump/`、`evs-edgevision.service` 移入 `deploy/`；新增 `docs/README.md`（总索引）、`scripts/README.md` + `coredump/`/`deploy/`/`run/`/`tests/` 四份子 README、`cmake/README.md`、`config/README.md`、`src/README.md`。同步：38 个文件的 `docs/<旧名>.md` 与 `scripts/diag/` 引用改为新路径、markdown 相对链接按文件新位置重算（`../README.md` → `../../README.md`）；本文 §1.4 目录树、§1.9「装配服务入口」行（更正为 `main/main.cpp` 是真实入口、`main/test/` 当前不参与构建）、根 `README.md` §6 导航。验证：`bash -n` 12 脚本全过、链接体检 `missing=0`、无旧路径残留、`make` 0 error | `c6d040c` |
| 2026-11-14 | **入库并推送（`f0b7899` + `c6d040c`）** + `.gitignore` 例外修正：分类提交时发现 `scripts/run/{out,build}/` 被 `.gitignore` 的 `out/`、`build/` 规则**整目录吞掉**，`start.sh` 根本进不了仓库（而 `deploy/evs-edgevision.service` 的 `ExecStart` 正指向它）→ 追加两行否定规则 `!/scripts/run/out/`、`!/scripts/run/build/`；`git check-ignore` 复查：两个 `start.sh` 不再命中，真实构建目录 `out/`、`build/` 仍被忽略；`config/2.mp4`（33 MB）与 `config/test.nv12`（556 MB）为本机素材，保持未跟踪、不入库 | `f0b7899` / `c6d040c` |
| 2026-11-14 | **新增通信层 `src/comm/` → `libcomm_api.so`（本提交，已入库）**：`CommBase`（模板方法 `Init/Start/Stop/Send` + 接收线程 + 状态机 + `last_error()`；纯虚 `DoInit/DoStart/DoStop/DoSend/ReceiveLoop`）、`UdpComm`（POSIX `socket`+`poll`，server 记住最近对端，`shutdown` 唤醒使 Start 可重复，零第三方依赖）、`MqttComm`（libmosquitto C API + pimpl，`mosquitto_lib_init` 进程级引用计数，`NO_CONN`/`CONN_LOST` 按 `reconnect_delay_ms` 重连并重订阅，通配订阅时发布主题自动落到 `evs/v1/comm/evt/{server,client}`）、`CommManager`（`getInstance()` 单例 + `recursive_mutex`、`Create` 工厂 + `udp-server-1` 式自动命名、`Find/Destroy/Start/Stop/StartAll/StopAll/Clear/names/size`、统一回调注入通道名）。新增 `cmake/FindMosquitto.cmake`（`NO_DEFAULT_PATH` 只认 `install/<平台>`，缺失 `FATAL_ERROR`）与 `scripts/tests/{t6_comm.cpp,run_t6_comm.sh}`（`BUILD=${BUILD:-out}`）。`src/CMakeLists.txt` 启用 `add_subdirectory(comm)`；`src/main/test` 仍未构建，故 `test_comm` 定义在 `src/comm/CMakeLists.txt`。验证：`make` RC=0（新增 `libcomm_api.so` + `bin/test_comm`，主程序不受影响）；`run_t6_comm.sh` → 43 项 PASS、`fail=0`（MQTT 分支临时起 `mosquitto -c /tmp/evs_mosq_test.conf -d` 实跑 pub/sub 回环，broker 日志确认真实连接）；`timeout 12 make run` 4 路出帧 23.9~29.9fps、`FreeMem: 释放 50 块`、正常退出。★ 澄清：**UDP 不需要 zltoolkit**（`install/` 无 ZLToolKit 头，只有 `ZLMediaKit/*.h` C API 与 `libmk_api.so`/`libzlmediakit.a`），引它既编不过也违反红线 2。详见 TESTLOG §5.21 | `0117907` |
| 2026-11-14 | **进程拆分（媒体 / 通信）+ 进程可选编译（本提交，已入库）**：`src/main/` 下设两个进程目录 —— `main/media/`（`evs_media`：把 `main.cpp` 的编排抽成 `media_service.{h,cpp}`，`main_media.cpp` 只做入口）与 `main/comm/`（`evs_comm`：读 `config/comm.json` → `CommManager` 建通道 → 统一收包/状态回调打印 → 信号 → `StopAll`+`Clear`，只链 `common_api`+`comm_api`）；`main/main.cpp` 降为兼容壳（`EdgeVisionService` 调同一个 `evs::media::Run()`，日志前缀仍是 `[main]`，既有 TESTLOG 期望不变）。构建：`src/main/CMakeLists.txt` 新增 `EVS_PROCESS`（`all\|media\|comm\|media,comm`，默认 all）→ `EVS_WITH_MEDIA`/`EVS_WITH_COMM`，未选中的 target 用 `EXCLUDE_FROM_ALL` 而非排除子目录（保证 `--target` 随时可用）；顶层 `Makefile` 增 `media`/`comm`（单 target）、`proc PROC=...`（改默认集 + reconfigure + 构建）、`run-media`/`run-comm`，`info` 打印当前 `EVS_PROCESS`、`help` 增「进程」段。新增 `config/comm.json`（示例通道 `mqtt`/`server`/`127.0.0.1:1883`/`evs/v1/#`）。验证：`make` rc=0（`out/bin/{evs_media,evs_comm,EdgeVisionService}` + `test_comm`）；`-DEVS_PROCESS=media` 树只产 `evs_media`+兼容壳、`comm` 树只产 `evs_comm`，且在 media-only 树里 `--target evs_comm` 仍成功；`make media`/`comm`/`proc PROC=comm`/`proc PROC=all` 全 rc=0；`make run-media` 4 路 `[print3] 实测=23.82fps` + `FreeMem: 释放 50 块` + 正常退出，`make run` 输出一致（薄壳回归）；`make run-comm` 有 broker → `通道=cmd → running` 并收到 `evs/v1/media/evt/heartbeat`（`size=17`），无 broker → `Connection refused` 后继续等信号、退出码 0；非法 `-DEVS_PROCESS=foo` → configure 阶段 `FATAL_ERROR`。详见 TESTLOG §5.22 | `0117907` |
| 2026-11-14 | **`Makefile` 运行目标加 `exec`：去掉 Ctrl+C 后误导性的 `*** Interrupt`**：现象是关闭程序后日志在「进程正常退出」之后多一行 `make: *** [Makefile:131: run-media] Interrupt`，`timeout --preserve-status -s INT … make run-media` 还返回 130，看着像崩溃。原因：配方 `cd $(BUILD) && … ./bin/x` 需要 shell，Ctrl+C 的 SIGINT 打到整个前台进程组，程序自己捕获后 `return 0`，但**外层 shell 被打死** → make 判「被中断」并打印该行，make 自身也被打断 → 130。修法：`run`/`run-app`/`run-media`/`run-comm`/`run-node` 配方末尾加 `exec`（shell 被程序替换），并把原因写在 `RUN_ENV` 注释里。实测：三种 `make run-*` 的 `grep -c Interrupt` = 0、尾部仍是「进程正常退出」、make 仍 130（程序 0），`scripts/run/out/start.sh` 与直跑二进制仍 0。顺带纠正 `COMMANDS.md` §2.1/§2.3/§10 里「`make run-*` 的 EXIT=0」这一不准确旧结论，§9 踩坑表加 3 行。**只改 `Makefile` + 文档，未动 `src/`**，代码校准点仍 `0117907`。详见 TESTLOG §5.23 | `c61dc21`（已推送） |
| 2026-11-15 | **ZLM 日志级别默认改为 error（4）**：`src/platform/rtsp/zlm_push_server.cpp` 的懒初始化由 `mk_env_init2(4, 2, LOG_CONSOLE, …)` 改为 `mk_env_init2(4, ResolveZlmLogLevel(), …)`，新增 `kZlmLogLevelDefault = 4` 与 `EVS_ZLM_LOG_LEVEL`（0~4，非法值打 `[zlm] 忽略非法 …` 后按 4）。实测 4 路：ZLM `I` 行 **58 → 14**、日志总行 **239 → 178**，`实测=23.77fps`、`FreeMem: 释放 50 块`、rc=0；`EVS_ZLM_LOG_LEVEL=2` 回到 58 行、`=9` 回退默认。已知限制：`Load codec: …` 14 行是 `libmk_api.so` 静态初始化（main 之前）打的，压不掉；ZLM 日志走 **stdout**（`2>` 无效）。详见 TESTLOG §5.24、COMMANDS §2.6 | `422b2c4`（已推送） |
| 2026-11-15 | **根 `README.md` 同步（纯文档）**：§2 快速开始把 `make run-media` 的注释由「退出码 0」改为「程序自身退出码 0」（`make` 自身是 130），并新增两条 bullet ——「`make run` 与 `make run-media` 是**同一个程序**（都调 `evs::media::Run()`，`EdgeVisionService` 只是历史兼容名，只差 ZLM 日志前缀；通信进程用 `make run-comm`）」与「退出码 130 ≠ 崩溃（SIGINT 打到 make；要看程序 rc 用 `scripts/run/out/start.sh` 或直跑二进制；配方加 `exec` 后不再出现 `*** Interrupt`）」；页脚「最后更新」→ 2026-11-15、代码校准点 `f0b7899` → `0117907`、工作树状态 → 已推送 `origin/rk3588`。验证：相对链接 `links=25 missing=0`、代码围栏成对 | 本次提交（纯文档，不改变代码校准点） |
| 2026-11-15 | **升级骨架落地（`upgrade_api` + `evs_upgrade`）**：新增 `src/upgrade/`（`upgrade_types` 状态码 · `manifest` 清单/semver/兼容性/路径穿越 · `verifier` SHA-256+Ed25519+OpenSSL 版本自检 · `fetcher` file/http 取数（`fork/execvp` 调 curl，`.part`+重试） · `slot_manager` releases/current/previous+原子写+水位 · `health_check` RTSP+TCP 探活）→ `libupgrade_api.so`；新增 `src/main/upgrade/`（`main_upgrade.cpp` 只做 argv/崩溃 handler，`upgrade_service.{h,cpp}` 状态机 + 事件上报 + 命令入队）→ `evs_upgrade`；`src/main/CMakeLists.txt` 的 `EVS_PROCESS` 增 `upgrade`（`all` 默认包含）、`src/CMakeLists.txt` 加 `add_subdirectory(upgrade)`、`Makefile` 增 `upgrade`/`run-upgrade`；新增 `config/upgrade.json`、`scripts/tests/{t7_upgrade.cpp,run_t7_upgrade.sh}`、`src/upgrade/README.md`。验签口径定为 `openssl pkeyutl -sign -rawin`（不预哈希，并回写 DESIGN_UPGRADE §5.4）；OpenSSL 默认取 `install/<平台>` 3.5.4 且 configure/启动都打印版本。实测：`make` rc=0（三进程 + 两个测试）；`-DEVS_PROCESS=upgrade` 树只产 `evs_upgrade`；`run_t7_upgrade.sh` → 146 单元 + 13 CLI 全 PASS；`make run-upgrade ARGS="--status"` rc=0（非 root 时降级为不持久化）；`run_t6_comm.sh` 43 项回归 PASS。**桩（`E_NOTIMPL`，不假装成功）**：解包、逐文件校验、`systemctl`、ffprobe 帧率、旧版本清理、掉电轮转恢复。详见 TESTLOG §5.25 | `017b19d` |
| 2026-11-15 | **三进程开机自启 + 通信协议设计稿**：`scripts/deploy/` 新增 `evs.target`（聚合）+ `evs-media.service` / `evs-comm.service` / `evs-upgrade.service` / `evs-rollback.service`（oneshot 兜底，`OnFailure=` 首期注释）+ `install.sh`（渲染 `@@ROOT/DATA/USER/PLATFORM@@` → 装 unit → `enable evs.target`；子命令 `install` / `status` / `uninstall`，`--dry-run` 只渲染 + `systemd-analyze verify`）；`docs/design/DESIGN_IPC.md`（设计稿，零代码：MQTT 控制面 + UDP 32 B 头 + shm 环 seqlock + DMA-BUF fd 传递「待实测」）。已知坑：`StartLimitIntervalSec` / `StartLimitBurst` 必须放 `[Unit]`（放 `[Service]` 被 systemd 249 静默忽略）；`Environment=` 不展开 `$ROOT`；`ProtectHome=yes` 会挡住 `/home` 下的部署根。实测：`bash -n` rc=0、`install.sh install --dry-run` → 5/5 渲染 + verify 0 条项目相关告警；**未实装**（需 sudo）。详见 TESTLOG §5.26 | `017b19d` |
| 2026-11-15 | **`make run-all`：三进程一键起停（开发态）**：新增 `scripts/run/run-all.sh`（media 先起并等日志「条链路已启动」→ comm / upgrade；日志 `out/logs/{media,comm,upgrade}.log`；SIGINT 顺序停：media 先走 `stop_all` → `FreeMem`（25 s 上限）→ comm / upgrade；任一进程自己退出则打印 rc 并整体收尾、返回非 0；`EVS_PROCESS` 没编的进程跳过 + 告警）+ `Makefile` 的 `run-all` / `logs` 目标（`help` / `.PHONY` / 头部注释同步）。实测：`make run-all` 三进程全起（media 29.7/23.9 fps）→ `pkill -INT -f scripts/run/run-all.sh` → 三个 rc=0、`pgrep` 无残留、`MAKE_RC=0`；`kill -KILL` media → 捕获 rc=137 → `exit=1`；`make logs` 正常 tail 三份日志。**只改 `scripts/` + `Makefile` + 文档，未动 `src/` 与 CMake**，代码校准点仍 `422b2c4`。过程中修掉「`PIDS` 用 0 当哨兵 → `kill -0 0` / `kill -KILL 0` 其实是当前进程组，缺进程时空等 25 s 再自杀（`RC=137`）」与「配置路径相对构建目录」两个坑（BUG_CASES B14）。详见 TESTLOG §5.27 | `017b19d` |
| 2026-11-30 | **新增录像节点 `record`**：`src/pipeline/encoded_packet.h`（`EncodedPacket` + `AnnexBHasIdr`）+ `src/pipeline/module_record/{module_record,mp4_muxer}.{h,cpp}`；`PushNode` 增 `publish_encoded_packet()`（`start()` 扫下游 `wants_encoded_packet()`，有录制才把每帧 Annex-B 挂到 `MemMeta` 的 `"encoded"` 槽位，回调与 ZLM 解耦 —— `push.enable=false` 也能录）；`PipelineNode` 增虚函数 `wants_encoded_packet()`；`NodeFactory` 注册 `record`；`PipelineBuilder::is_sink_type` 增 `record`；`config/node.json` ch0 变 `vi → vpss → push → record → print`。录像只封装、不二次编码：按关键帧切段 → fMP4（`movflags=frag_keyframe+empty_moov+default_base_moof`）→ `.tmp` + `fsync`（文件与目录）+ 原子 `rename`；保留策略 `max_files` / `retention_days` / `min_free_mb`（不足时删本节点最旧段）/ `min_free_mem_percent`、`min_free_mem_mb`（`/proc/meminfo` 每秒最多读一次，不足先收口当前段再暂停）。**顺带修构建阻塞**：`mp4_muxer.cpp` 裸 include FFmpeg 头导致 av 符号 C++ mangle → `evs_media` 链接 17 条 undefined，改为 `extern "C" { … }`（BUG_CASES B15）。实测：`make media` rc=0；文件源 25 s → 5 段 `hevc 1024x576` MP4（每段 5 s / 120 帧，受 MPP 实际 `gop=120` 限制）、SIGINT 末段原子收口、`ffprobe` 可读、DTS 严格递增、`max_files=2` 清理生效、`FreeMem 释放 50 块`；`dev:` 摄像头与 4 路并发录像、内存/天数水位分支未实测。详见 TESTLOG §5.28 | 已提交（2026-11-30 `feat(record)`） |
| 2026-11-30 | **接受现状回写（对齐 `45466ae "flush"`，用户选 C）**：本地 HEAD `45466ae` 比 `origin/rk3588`（`4144dfb`）领先 1 笔，该笔改了三样——① `src/main/CMakeLists.txt` 把历史兼容壳 `EdgeVisionService` 整段 target 注释掉（`make` / `make run` 不再重建该壳，`out/bin/EdgeVisionService` 为旧产物）；② 把本机素材 `config/2.mp4`（32.6 MB）提交入库（原"有意不入库"事实失效）；③ 根 README 增「手动拉流测试 demo」ffplay 命令。本次仅回写文档（HANDOFF §0/§1.2/附录 B、`.clinerules`、AGENTS、README），不改代码、不把 mp4 移出索引。**纯文档回写，代码校准点 = `45466ae`** | `45466ae`（同批推送） |
| 2026-11-30 | **录像节点新增 `format`：`fmp4` / `es` / `nv12` 三种落盘**：`RecordNode` 增 `enum class Format{FMP4,ES,NV12}` + `ParseFormat`（大小写与 `mp4`/`raw`/`annexb`/`bitstream`/`yuv`/`rawvideo` 别名；非法值只告警并保留原值）；`wants_encoded_packet()` 在 `nv12` 返回 false（不经编码器、push 不发布编码包）。fmp4 不变；es = 同路 Annex-B 原样追加 `.h264/.h265`，段首用 `HasNalType` 判重后补 VPS/SPS/PPS，保证每段独立可解；nv12 = `handle_frame` 直接写上游 `"nv12"` 槽位，`stride != width` 时逐行剥 padding 落紧凑 `.nv12`，并写同名 `.json`（宽高/帧数/`duration_seconds`/`fps_estimated`/`start_epoch`/`ffplay` 命令，`.json.tmp` → rename）。`close_segment` 改为三格式共有（fsync → close → sidecar → rename → `FsyncDir`；失败删 `.tmp` 与 `.json`）；`ListRecordings` / 保留 / 水位改用 `IsRecordingName`（`.mp4/.h264/.h265/.nv12`）+ `RemoveRecording`（删 `.nv12` 连带 `.json`）；`make_final_path(ext)`；`config/node.json` 的 `record` 段增 `"format": "fmp4"` 并重写 `_comment`。实测（TESTLOG §5.30）：`make` rc=0；ch1 文件源 1024x576@24 三种格式各 7~9 s —— fmp4 2 段（120 帧、`ffprobe hevc 1024x576`、解码 OK）/ es 2 段（`xxd` 段首 `VPS(0x40)→SPS(0x42)→PPS(0x44)→IDR`、首段 120 帧、两段各自解码 OK）/ nv12 4 段（`ffmpeg -f rawvideo -pixel_format nv12 -video_size 1024x576` 解码 OK、字节数 = 帧数×884736、sidecar `fps_estimated=23~25`、`max_files=2` 连带删 `.json`）；`format=mp4` → fmp4、`format=xyz` → 告警保留 fmp4。未测：`stride != width` 的真实设备（本机 1024/1920 都对齐，剥 padding 分支只走代码没走数据）、nv12 接在 `vpss` 之后、`push.enable=false` 下三种格式、4 路并发 | 已提交（2026-11-30 `feat(record)`） |
| 2026-11-30 | **`format` 改造后的代码检查与边界补测**：按「数据来源 / 所有权 / 失败分支」重读并实测证伪 —— 确认 nv12 帧在异步线程安全（`MemQueue::push` → `addUser`，`userCnt==0` 才回池，`MemPool.cpp:109-121/199-213`）、`set_data` 只在 `start()` 前调用（无热切换风险）、`push.enable=false` 仍编码（`encoder_ready` 只看 `enc.open()`，`enable_` 只管 RTSP 服务）。修 6 项：① 目录/磁盘检查失败 5 s 退避（`kIoRetryMs` + `io_retry_after_ms_`：nv12 逐帧 `statvfs`+`opendir`+日志刷屏，4 s 93 行 → 1 行）；② es `open_segment` 先校验 VPS/SPS/PPS（不齐不开段、只告警一次）；③ `close_segment(true)` 遇 0 帧按 abort（不留空 `.h265/.nv12`、空 mp4、`frames=0` sidecar）；④ `ByMtimeAsc` 同 mtime 用路径 tie-break（避免 `max_files` 删错段）；⑤ sidecar 增 `"decode"`（ffmpeg 命令；本机 `3rdparty` 无 `ffplay`）；⑥ 内存水位日志打印真实阈值、暂停文案区分关键帧语义。实测 7 个场景全 PASS（`vi → record(nv12)` 不依赖 push / `push.enable=false` 下 fmp4 3 段与 es 2 段均可录且段首 VPS 独立可解 / `segment_seconds=1`+`max_files=2` 最旧优先删序 / `min_free_mb` 不足只 1 行告警 / `min_free_mem_percent=99` 首帧即暂停不建目录 / `vi → record(es)` 无 push 只告警一次）；`make` RC=0、默认配置冒烟 RC=0、`git diff --check` RC=0。详见 TESTLOG §5.31 | 已提交（2026-11-30 `feat(record)`） |
| 2026-11-30 | **设备侧 MQTT 服务端（broker）纳入项目 + `evs_comm` 启动期退避重试**：新增 `config/mosquitto.conf`（`listener 1883 0.0.0.0` / 首期匿名 / `persistence false` / `log_dest stderr` / `sys_interval 10` / `max_packet_size 1 MiB` / 注释版 bridge 模板）+ `scripts/deploy/evs-broker.service`（mosquitto、`Restart=always`、`Before=evs-media/comm/upgrade`、`WantedBy=evs.target`）；`evs.target` 增 `Wants=`、`evs-comm.service` 增 `After=/Wants=evs-broker`（软依赖，纠正「broker 未起只告警所以不用依赖」的旧注释）；`install.sh` 第 6 个 unit + broker 产物校验 + `status` 的 1883 实听检查 + 启停顺序；`Makefile` 增 `run-broker`/`BROKER` 变量/`info`；`run-all.sh` broker 提速为第一步（端口就绪轮询、复用既有 broker、逆序收尾、`stdbuf -oL -eL` 防日志缓冲）；`main_comm.cpp` 主循环对 `kError && !running()` 通道做**指数退避** `Start()`（1→2→4→…→30 s）；`mqtt_comm.cpp` 的运行期重连从**固定间隔**改为**指数退避**（×2、封顶 `min(max(base×8,5 s),30 s)`，成功后重订阅并清错）；`comm_types.h` 注释同步。实测：`make comm` 0 warning；T6 43 项全 PASS（MQTT 真跑）；场景「comm 先起 / broker 后起」→ 第 4 次尝试连上；「broker 中途 kill 再起」→ 退避重连后仍能收包；`make run-all` broker 最先就绪、收尾逆序全 `rc=0`、1883 释放；`install.sh install --dry-run` 6/6 渲染 + verify 0 告警。详见 TESTLOG §5.33、BUG_CASES §2.19、INTERVIEW §4.20 | 已提交（2026-11-30 `55b7627`） |
| 2026-11-30 | **全仓命名统一：`moudle_*` → `module_*`**：`git mv` 五组节点目录与同名源文件（`module_vi` / `module_vpss` / `module_push` / `module_print` / `module_record`，录像节点一并由 `record.{h,cpp}` 改名为 `module_record.{h,cpp}`）、头保护宏 `MOUDLE_*` → `MODULE_*`、`#include "module_*.h"`、`src/pipeline/CMakeLists.txt` 的源文件列表与 `target_include_directories`、`config/node.json` 与三处源码注释（`MemMeta.h` / `frame_mem.cpp` / `image_preprocessor.cpp`）；节点 type 字符串仍是 `record`（`config/node.json` / `NodeFactory` / `is_sink_type` 语义不变）。文档同步：HANDOFF §1.4/§1.9/§2.2/§2.7、`.clinerules`、`STATUS.md`、`DESIGN_PROCESS_SPLIT.md`、`TESTLOG`、`BUG_CASES`、`README.md`、`src/README.md`。实测：`make` → 0 warning / 0 error；全新目录 `/tmp/evs_cfg3` 配置 `RC=0` + 全量编译 `RC=0`（0 warning）；`nm -D out/lib/libpipeline_api.so` → `av*` 16 / `_Z…av` 0；`ldd -r` 未定义符号 0；`timeout 15 make run-media` 4 条链路 + `rec0` 落 1 段 `hevc 1920x1080` / 13.70 s（`ffprobe` 可读）+ `FreeMem 释放 50 块`/正常退出。详见 TESTLOG §5.29 | 已提交（2026-11-30 `feat(record)`） |
| 2026-11-30 | **拆出 `frame_pool_api` + T8 依赖守卫（把 MPP 从 `common_api` 剥离）**：起因是 `evs_comm` / `evs_upgrade` 启动日志第一行就是 `mpp[..]: mpp_platform: client 12 driver is not ready!` —— `frame_mem.cpp` 编在 `common_api` 里导致 `libcommon_api.so` 有 `DT_NEEDED librockchip_mpp.so.1`，MPP 的 `INIT_ARRAY` 在 `main()` 前执行（`client 12` 是平台表下标不是错误码；把 `PUBLIC` 改 `PRIVATE` 实测**无效**）。改动：`src/common/CMakeLists.txt` 新增 `frame_pool_api`（`MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`；MPP **PRIVATE** + `EVS_FRAME_MEM_MPP` 只给它），`common_api` 只剩 crash/configmgr/preprocess；`pipeline_api` PUBLIC、`evs_media` PRIVATE、`decoder` PRIVATE（`rk_mpp_decoder.cpp:104` 栈上 `FrameBuffer` 析构要 `FrameMemFree`）链 `frame_pool_api`；头文件不搬家 → include 零改动；新增 `scripts/tests/run_t8_deps.sh`（13 条 `readelf`/`nm -D`/`ldd` 断言，`make test` glob 自动纳入）+ `scripts/tests/README.md` 清单。实测：`libcommon_api.so` 的 `NEEDED` 仅剩 `libstdc++/libgcc_s/libc/ld-linux` 且无未定义 `mpp_*`；`ldd evs_comm` / `evs_upgrade` 无 MPP/FFmpeg/ZLM/frame_pool，`evs_comm` 日志首行变 `[crash] 崩溃处理已安装…`；`evs_media` 仍含 frame_pool + mpp 且 `make run-media` 走 `[FrameMem] backend: MPP DRM buffer group` / `FreeMem: 释放 50 块 / 100 个槽位`；T8 12/12 PASS（负向实验 6 FAIL 证明有效）、T6 43 项 PASS；`cmake --build out -j8` RC=0。详见 TESTLOG §5.34、BUG_CASES §2.20、INTERVIEW §4.21 | 已提交（2026-11-30 `14c00ab`） |
| 2026-11-30 | **新增 `make delete-record`：一键清 `out/recordings`**：顶层 `Makefile` 增 `delete-record` 目标 + `REC_DIR ?= $(BUILD)/recordings` 变量（`.PHONY` / 头部「常用」/ `help` 的「录像产物」段 / `info` 的 `REC_DIR` 行同步）；删除前打印「文件数 / 体积 / 前 3 个文件名」，`REC_DIR=""|"/"|"."|".."` 直接拒绝（`exit 1` → make `RC=2`），仓库根存在 `recordings/` 时只提示不删。落盘目录的真相 =「进程 cwd / `record.dir`」，`make run-*` 在 `out/` 里起进程 → `out/recordings`。实测：真实录 1 段 `ch0_20261130_154523.mp4`（2.4 MB，SIGINT 收口后从 `.mp4.tmp` rename）→ `make delete-record` 打印 `共 1 个文件 / 2.4M`、`RC=0`、目录消失；再跑一次打印 `没有 out/recordings，无需删除`、`RC=0`；`REC_DIR=/` 拒绝、`RC=2`；`make help` / `make info` 均显示目标目录。详见 TESTLOG §5.32 | 已提交（2026-11-30 `feat(record)`） |
| 2026-12-02 | **新增叠加节点 `module_osd`（S0 探针 + S1 骨架）**：① **S0 板端 RGA 能力矩阵**（真实 DRM 池帧，逐像素回读校验）：`imcrop` 1:1 **可用**（320×180 0.073/0.103 ms、640×360 0.124/0.210 ms、720p 0.368/0.567 ms、1080p 0.775/1.269 ms，30 次均值×2 轮），`imfill` / `imfillArray` / `imrectangle(thk=-1)` / `imrectangle(thk=2)` / `imrectangleArray` 全部 **EIO**，`imblend` RGBA→RGBA 通但 →NV12 EIO，`imcvtcolor` NV12↔RGBA EIO，`wrapbuffer_virtualaddr + imfill` 直接 SIGSEGV；dmesg 根因 `Failed to map attachment, ret[-5]` + `rga_mm_map_dma_buffer core[4]`（dma-buf 映射失败，不是参数错）；`RGA_API_VERSION 1.9.1_[4]`、`imcheckHeader()=1`、HW `RGA_2_Enhance / RGA_3`。与 2026-11-11 探针（§5.17 见 colorfill 通）不一致（缓冲/句柄类型、库来源两个变量不同、未做二分）→ **结论只写"本仓库当前路径下填充不可用"**，不写"RGA 不能填充"。② **S1 骨架**：`src/pipeline/module_osd/module_osd.{h,cpp}`（`ParseConfig` 严格校验 + 错误串定位、`ParseColor` 配置期 RGB→YUV、五类元素的解析与上限、`USER` 队列、非法配置/`enable=false` **纯透传零开销**、`last_error` 与诊断打印、`NodeProfiler` 钩子）+ `README.md`（§5 真实错误串 · §6 探针表）；`node_factory` 注册 `"osd"`；`config/node.json` ch0 = `vi → vpss → **osd** → push → record → print`（`enable=false`）；`pipeline/CMakeLists.txt` 加源文件 + `test_osd` + `find_package(RGA)` → `pipeline_api` **PRIVATE** 链 `librga`。③ **验收**：新增 `scripts/tests/{t9_osd.cpp,run_t9_osd.sh}` → **104 项 PASS**；T8 增第 13 条断言（`librga` 只在 `evs_media` 的依赖闭包里，`libcommon_api` / `evs_comm` / `evs_upgrade` 不带）→ 13/13 PASS；T3 105 项 PASS（6 节点 / 15 队列名 / osd 在 index 2）；T5 65 项 PASS（新增 E10/E11：ch0 六节点、osd 位于 `vpss0` 与 `rtsp0` 之间，脚本自身仍走 pre-existing 的 `build/` 布局问题，见 `scripts/tests/README.md` §3）；`make run-media` 30 s 冒烟：链路 `vi0 → vpss0 → osd0 → rtsp0 → rec0 → print0`、`[osd0] Osd Node 透传（enable=false）`、SIGTERM 干净收尾（`MEDIA_RC=124` 为 timeout 预期）。④ **诚实边界**：`draw_frame()` **只校验不绘制**（S2–S5 待做：`FrameDrawer` 像素原语 → `OsdRenderer` 文字 → 四类元素接线 → PiP 两段式 RGA）；`engine.blend` 的 `auto/cpu/rga` 当前全部等价于 CPU。文档：新增 `docs/design/DESIGN_OSD.md`（§3–§8）、`docs/design/README.md` 与 `docs/README.md` 索引、`ROADMAP.md`（RGA 行改写 + OSD 分期 + 字体计划）、TESTLOG §5.35、BUG_CASES §2.21 + M15、INTERVIEW §4.22 | 工作树（2026-12-02） |
| 2026-12-02 | **OSD S2：`pre::FrameDrawer` 像素基元落地（同一工作树的第二轮）**：`draw_box`（交集裁剪 → 实心/空心/半透明；`thickness<=0` 归一为 1，`2*t>=w/h` 或 `filled` 退化为实心）、`blit`（`MASK8` / `RGBA8888` / `BGRA8888`；`dst_rect.w/h<=0` 取源尺寸；整数最近邻**反向映射**；`blend=false` 时 `alpha>=128` 才画且画成不透明）、`fill_span`（逐行整段 + 色度单元）、`put_pixel`（只写 Y；BGR888 目标写整像素三通道）、`put_chroma`（只写 UV，**契约=每单元只调一次**）；`BoxStyle` 增 `uint8_t alpha = 255`；匿名命名空间新增 `BlendU8`（整数 `(fg*a+bg*(255-a)+127)/255`）、`Clampi`、`YuvToBgr`（BT.601 有限范围逆变换）。**过程中抓到并修掉一个真缺陷**：4:2:0 的 UV 由 2x2 像素共享，而第一版混合是「行优先逐像素读改写」→ 同一单元被复合 alpha 2~4 次（`alpha=128` 时 U 应 109、实测 96，随写入次数单调退化）→ 改成**色度单元优先遍历**（外层 cy/cx、内层 2x2 像素），不用 `visited` 去重表（第一版指针去重跨行会漏、仍掉到 99）。验收：T9 新增 J 段 47 项 → 合计 **151 项 PASS / `T9_RC=0`**（断言具体像素值：Y=126、U=109、V=184、四个色度单元 U 全 109、MASK8 2x 最近邻映射、RGBA 源 alpha 0/255、BGR888 通道序、YUV420P 三平面、320×180 整帧填充 0.13 ms < 20 ms）；T8 13/13、T3 105 项、全量 `cmake --build out -j8` RC=0、`timeout 25` 媒体冒烟 4 路出帧且 `osd0` 透传正常（`MEDIA_RC=124` 为 timeout 预期）。T5 仍因 `src/main/test/` 被有意关闭而 `No rule to make target`（既有问题，未复跑）。**诚实边界**：`draw_frame()` 仍未调用这些原语（S3/S4 待做），`config/node.json` 的 `enable=false` 不变；半透明色度是「逐单元近似」（同单元多颜色/多 alpha 取首像素，精确需 RGBA 合成而本板 `imcvtcolor` EIO）。文档：TESTLOG §5.36、BUG_CASES §2.22 + M16、INTERVIEW §4.23、DESIGN_OSD §6/§8、`module_osd/README.md` §7/§8 | 工作树（2026-12-02） |
| 2026-12-02 | **OSD S3+S4：FreeType 文字 + 五类元素接线 + 帧级目视验收（同一工作树第三轮）**：① **接线**：`draw_frame()` 不再是诚实桩 —— 新增 `OsdNode::draw_once()`（`enable_ && !elements_.empty()` 判断 + `draw_frame()`，`run()` 与 T9 共用同一入口），`draw_element()` 只做"配置 → `pre::BoxStyle`/`BlitParam`/`TextStyle`"的翻译（不写第二套 YUV 循环），`draw_text_element()` 走 `pre::OsdRenderer`，`draw_pip()` = **CPU 1:1 拷贝**（源/目标坐标 `& ~1` 偶数对齐、整块先进 `pip_scratch_` 再回写以支持同帧重叠、源区域必须整块在帧内否则跳过 + 告警一次；RGA 两段式属 S5）；`TextStyle` 增 `uint8_t bg_alpha = 255`，`osd_renderer.cpp` 逐字形底块改读它。② **修 bug**：`draw_banner()` 底条宽度漏乘 `scale`（`scale=2` 时底条只有字宽一半），见 BUG_CASES §2.23 + M17 + INTERVIEW §4.24。③ **配置**：`config/node.json` ch0 osd `enable=true`（text "CAM0" + crosshair 两个元素在线）。④ **验收**：T9 新增 **K 段 21 项**（`draw_once` 层面：`enable=false` 全帧 `memcmp` 0 差异、box/crosshair/track 上色到具体 YUV、pip 目标 64 像素与源逐像素一致、pip 源越界不改帧、非 NV12 返回 false、缺字体只跳文字）→ 合计 **172 项 PASS / `T9_RC=0`**；T8 13/13；T3 105；全量 `cmake --build out -j8`（`-DBUILD_FREETYPE_OSD=ON`）RC=0、0 warning；默认构建（不指定 `BUILD_FREETYPE_OSD`）另建目录 `BUILD_RC=0`、0 warning。⑤ **帧级目视验收**：临时配置 `file → osd（五类元素）→ record{format=nv12}` 录 10 s（237 帧），第 60 帧逐像素采样（BT.601 有限范围 YUV→RGB 按颜色分类）：box 976 命中 / bbox (200,150)-(518,328)、crosshair 156 / (472,248)-(550,326)、track 471 / (600,300)-(798,418)、pip 边框 396 / (740,20)-(994,162)、白字 149 / (18,18)-(142,34)，**PiP dst 内部与 src 33728 像素 0 差异**，文字底条半透明（4312 中 3655 像素 Y<100）；`enable=false` **负向对照**五项命中**全为 0**、PiP 区域差异 14.7%（证明判据不是素材自带的颜色）。⑥ **真实配置 1080p 冒烟**（`config/node.json`，ch0 摄像头 1920×1080@30，2 元素）：`osd0` 单帧 **0.94~1.54 ms**，链路 29.2~30.4 fps（另三路 23.8~24.1 fps），无 osd 告警。⑦ **诚实边界**：PiP 仍是 CPU（S5 才上 RGA）；半透明色度是"逐单元近似"；文字需 `BUILD_FREETYPE_OSD=ON`（默认构建下 text 被跳过，K7/K8 锁住这条行为）。文档：TESTLOG §5.37、BUG_CASES §2.23 + M17、INTERVIEW §4.24、DESIGN_OSD §6/§8、`module_osd/README.md` §1/§6/§8/§9 | 工作树（2026-12-02） |
| 2026-12-02 | **OSD 配置外置 + 通用 `include`（同一工作树第四轮）**：① **配置管理器** `src/common/configmgr/node_config_manager.cpp`：新增 `DirOf()` / `JoinPath()`（include 路径相对**主配置文件所在目录**，与 cwd 无关）+ `ExpandInclude(json&, int channel, base_dir, where, err, used)`；`ParseV1` 增 `base_dir` 形参、`Load()` 传 `DirOf(origin)`；节点循环先 `ExpandInclude`，**仅内联配置**再跑 `ExpandRefs`（外部文件按自身根展开，`from_include` 标志）。规则：`include` 必须是该段**唯一**配置键（`_comment` 除外，混写直接拒）；外部文件两种形态（普通对象 = 内联等价 / `{general, channels}` = 按节点 `channel` 选）；不递归；加载打印 `[configmgr] 节点 <where> 的配置来自外部文件 <path> ← <general|channels["N"]>`。② **配置**：新增 `config/osd.json`（`general` = ch1~ch3 1024×576：text "EVS" + crosshair(512,288) + box；`channels["0"]` = ch0 1920×1080：text "CAM0 1920x1080" + crosshair(960,540)，**故意没有 box** 用于证明"替换不合并"）；`config/node.json` ch0 osd 改 `{"include": "osd.json"}`，**ch1 新增 osd 节点**（`vi1 → osd1 → push1`，跑 `general` 分支）。③ **验收**：`cmake --build out -j8` RC=0 / 0 warning；T3 **116 项 PASS**（新增 B2 段 8 项：include 已展开 / 首元素文本 / 元素数 2 vs 3 证明未合并）；T9 172 项；T8 13/13；T2 `ALL PASS`；真程序日志两行（`← channels["0"]` / `← general`）；**帧级采样**：general 路径 crosshair 71/71 + box 116/116 + 白字 454 命中，`channels["0"]` 路径 crosshair 71/71 而 **general 的 box 命中 0/116**（替换而非合并的直接证据）。④ **顺带修 B24（假绿灯）**：`run_t3_node_json.sh` / `run_t2_node_config.sh` 原写死 `-L build/lib`，链到几周前的 `libcommon_api.so` → 源码改了自检仍跑旧行为（新断言全红而真程序正确）；改 `LIB_DIR` / `BUILD` 默认 `out/` 后全绿，`scripts/tests/README.md` §3 写成警示。⑤ **诚实边界**：`include` 不递归、不做深合并、不支持通配通道；配置仍不支持热更；T1/T5 脚本仍写死 `build/`（待办）。文档：TESTLOG §5.38 / BUG_CASES §2.24 + M18 / INTERVIEW §4.25 + §4.26 / `config/README.md` §5.6+§5.7 / `module_osd/README.md` §2 / `DESIGN_OSD.md` §5.1+§5.3+§6+§8 | 工作树（2026-12-02） |
| 2026-12-02 | **OSD S5：PiP 换 RGA 两段式（`imcrop` → 私有 `pip_buf` → `improcess`）+ 三条实测下限（同一工作树第五轮）**：① **新增** `src/pipeline/module_osd/osd_rga.{h,cpp}`（pimpl，头文件不出现 im2d 类型；`EVS_ENABLE_RGA` 宏切 CPU/RGA；`imcheckHeader()` 启动查头/库版本；`crop_to_origin()` = `imcrop`（rect 只约束源，图像落 dst 原点）、`paste_from_origin()` = `improcess`（独立 `srect`/`drect`））。② **`draw_pip()` 改为硬件优先 + CPU 兜底**：门禁 `engine.rga_pip && fb.fd()>=0 && rga_.ready() && 框宽>=68 && 目标框整体在帧内 && ensure_pip_buf()`；两段任一失败 → `fallback++` + 告警一次（带 `last_error()`）→ `pip_copy_cpu()`（S4 原实现未改）；新增 `pip_backend()` / `pip_stats(){cpu,rga,fallback}` 与加载期日志 `[osd0] PiP 后端: rga`。③ **探针纠正 S0 的理解**：`imcrop(src,dst,rect)` 的 `rect` **只约束源**、图像固定落 dst 原点（S0 探针 dst 与 src 同尺寸 → "落点=裁剪偏移"假象成立）；另测出两条驱动下限：**rect 宽 < 68 一律 EIO**（66 FAILED / 68 SUCCESS，与高/缓冲/stride 无关）、**中转缓冲 stride 必须 16 对齐**（stride=68 FAILED、补到 80 且逻辑宽仍 68 SUCCESS 且像素一致）→ 落成 `kRgaMinRectWidth=68` / `kPipBufStrideAlign=16`。dmesg 里的 `RGA_MMU unsupported memory larger than 4G` 是连带信息、不是根因。④ **构建**：`pipeline_api` 增 `osd_rga.cpp`；`rk3588 && BUILD_RGA_OSD` 时 `find_package(RGA)` + PRIVATE 链接 + `EVS_ENABLE_RGA=1`（configure 打印 `OSD: RGA enabled …`）。⑤ **验收**：`cmake --build out -j8` RC=0 / 0 warning；T9 **191 项 PASS**（新增 L 段 19：L5「同帧同配置 RGA 与 CPU 各画一次整块 `memcmp` 相同」、L6 锁 stride 16 对齐、L3b/L4 锁"该走 CPU 时必须 CPU"、L2 锁 `fd<0` 不冒充硬件）；T3 116 / T8 13/13；真实链路 `file → osd(pip 320×180) → record{nv12}`：`osd0` **0.76~1.20 ms/帧**、24fps 不掉帧、录像帧 312×172 区域 **Y/UV 0 差异**、无回退告警。⑥ **诚实边界**：RGA 只做 1:1（PiP 宽高必须相等）；框宽 < 68 走 CPU；`engine.blend` 仍三者等价于 CPU（`imblend`→NV12 依旧 EIO）；`pip_stats()` 是同线程口径。文档：TESTLOG §5.39、BUG_CASES §2.25 + M19/M20、INTERVIEW §4.27、DESIGN_OSD §2.4+§3+§6+§8、`module_osd/README.md` §1/§2/§6/§9/§10 | 工作树（2026-12-02） |
| 2026-12-02 | **OSD S6：参数对象（运行期热更 + 关机回写，同一工作树第六轮）**：① 新增 `src/pipeline/module_osd/osd_params.{h,cpp}` —— `OsdElement`/`OsdFontCfg`/`OsdEngineCfg`/`OsdConfig` 从 `module_osd.h` 搬来（避免两份定义）+ 元素新增 `id`/`id_explicit`（显式 id 优先，否则自动 `<type>#<下标>`）+ `ParseOsdSegment()` / `ParseOsdConfigString()`（解析校验整段从 `module_osd.cpp` 搬来，热更与配置文件共用同一口径）+ **`OsdParams`**（三层：`raw_` = 文件段镜像（连 `_comment` 都在）、`snapshot_` = `shared_ptr<const OsdConfig>` 不可变快照、`include_file_`/`include_key_` = 回写目标；方法 `Load` / `snapshot`（COW 读写分离）/ `ApplyPatch` / `SetEnabled` / `SetElementEnabled` / `SetElementColor` / `Dump` / `dirty` / `Persist`）+ `WriteFileAtomic`（`.tmp` + fsync 文件 + rename + fsync 目录）/ `ReadWholeFile`。② **回写定位**：`NodeConfigManager::ExpandInclude()` 展开成功后注入 `_include_file`（`realpath` 绝对路径）+ `_include_key`（`channels/<ch>` / `general` / 空 = 整文件），加载日志追加 `（回写目标 …）`；这两键 `hot_dump()` / `Persist()` 前剔掉。③ **patch 语义**：`{enable, src_slot, font, engine, elements[{select:{id|type|index}, …, remove?}]}`；无 `select` = 追加；`"remove": true` 的删除**延后到全部合并结束**（否则下标错位）；段级/`select` 未知键**拒绝**（控制面挡拼写错误）；任何一步失败 → 整个 patch 回滚（先在副本上合并，校验通过才 `Commit`）。④ **节点接线**：`set_data` = `params_.Load()`；`run()` / `draw_once()` 每帧取一次快照（`maybe_reload_font()` 比较三字段，字体变了才重开）；`draw_frame/draw_element/draw_pip` 收 `const OsdConfig&`；`stop()` 里 `Persist()`（先停线程再写盘；只在 `dirty()` 时写，含旧段 `_comment` 保留、写前 `json::parse` 自检、内联配置明确拒绝回写）；新增 7 个线程安全 `hot_*` 入口 + `PipStats` 之外的诊断访问器（`is_enabled`/`element_count`/`config` 全部改读快照）。⑤ **配置**：`config/osd.json` 元素加显式 `id`（`title`/`center`/`pip`/`gen-title`/`gen-center`/`gen-box`），`_comment` 增热更与 `id` 说明。⑥ **验收**：`cmake --build out -j8` RC=0 / 0 warning；T9 新增 **M 段 65 项** → **256 项 PASS**（`enable=false` 整帧 `memcmp` 0 差异 / 三种 selector 开关元素且元素留在数组里 / 改色后 Y·U·V 与 `rgb_to_yuv` 逐分量一致 / 非法颜色·未知键·越界 select 三种失败都整条回滚且 `hot_dump()` 一字未变 / 追加与删除 / 回写"段内新值 + 段内与顶层 `_comment` 保留 + `general` 段不动 + 元信息不落盘 + 无 `.tmp` + 重装往返一致" / `stop()` 自动回写 / 内联配置拒绝回写 / 绘制线程并发 300 次不撕裂）；T3 116（`config/osd.json` 加 id 后仍全绿）、T8 13/13、T2/T6/T7 RC=0；真实 `evs_media` 14 s 冒烟：`[configmgr] … （回写目标 channels/0）`、`[OsdNode] 参数回写目标: …/config/osd.json ← channels/0`、`FreeMem: 释放 50 块 / 100 个槽位`、正常退出。⑦ **诚实边界**：热更的**通信入口未接**（`evs_comm` 侧无命令，接口已就绪）；崩溃（SIGSEGV/SIGKILL）不回写；回写会把整份 json 按 key 字典序重排（故只在 dirty 时写）；其它节点还没有这套参数对象；`run_t5_builder.sh` 仍 RC=2（`test_builder` target 早已被注释，非本次引入）。文档：TESTLOG §5.41、INTERVIEW §4.28、DESIGN_OSD §7+§8+§9、`module_osd/README.md` §11、`config/README.md` §5.6、HANDOFF §0/§1.2/§1.4/§1.9 | 工作树（2026-12-02） |
| 2026-12-03 | **新增指令协议层 `src/comm/protocol/`（按进程分文件，本轮不接总线）**：`cmd_protocol.{h,cpp}`（信封：`TargetProcess` media/comm/upgrade、`kChannelAll=0xFFFF`、`ValueType`、`CmdValue`、`CmdMessage`、`CmdResult`、`CmdError`、`TargetOfCmd()`、`ValidateEnvelope()`（`target` 与 `cmd` 高字节交叉校验）、`ParseHexColor`/`FormatHexColor`、`DecodeJson`/`EncodeJson`/`EncodeResultJson`、`ResolveCmdName()`）+ `media_protocol.{h,cpp}`（`MediaParam`：`0x0101` osd.enable / `0x0102` osd.color / `0x0103` crosshair.enable / `0x0104` crosshair.color / `0x0105` crosshair.size + 预留 `0x0110..0x0112` / `0x011F` osd.patch / `0x0180` osd.query / `0x0181` osd.save；`DecodeMediaCommand()` 做类型·范围·selector 归一化；`MediaParamToPatch()` 出 `hot_apply_patch()` 认的 patch）+ `comm_protocol.h` / `upgrade_protocol.h`（空骨架，占 `0x02xx` / `0x03xx`）+ `README.md`（三层寻址 · 五条命令表 · MQTT 报文样例 · §5 接线链 · §6 已知限制 · §7 CMake 步骤 · §8 加命令步骤）。**路由规则**：`cmd` 高字节 = 目标进程（一个 UDP 端口 / 一个 broker 上要能寻址三个进程），`channel` 单独字段（`0xFFFF` = 所有通道），`target`/`cmd` 段不符直接 `kBadTarget`。**依赖方向**：协议库**不链 `pipeline_api`**（只把命令翻译成 patch JSON，不 include `module_osd.h`），`comm_api` 只多两个 `.cpp`，依赖闭包不出现 MPP/RGA/FFmpeg（T8 守卫可继续绿）。**本轮边界**：不进 CMake、不订阅任何 topic、无 UDP 二进制编解码；验收用仓库外程序 `/tmp/t_cmd_protocol.cpp` → `g++ -std=c++14 -Wall -Wextra -Wswitch …` RC=0 / 0 warning，运行 **RESULT: PASS**（8 正向 + 10 负向 + 回执编码 + 往返）。**两条被纠正的判断**：① `FindElements` 不接受空 select，故 `osd.color` 默认作用域 = `text`（要求该通道真有 text 元素）；② `gen` 暂时只能填 0（`generation()` 在 `OsdParams` 上，`OsdNode` 未转发）。文档：TESTLOG §5.42、INTERVIEW §4.29、`src/comm/protocol/README.md` | 已入库 `43383a2`（2026-12-03） |
| 2026-12-03 | **`evs_media` 接上命令通道 + `seq=0` 不回执**：① 协议层 4 个 `.cpp` 进 `comm_api`；新增 `src/main/media/media_command_bridge.{h,cpp}`（订阅 `evs/v1/media/cmd/#` → `ParseTopic` → `Decode(JsonWire)` → `CheckTopicComponent` → `DecodeMediaCommand` → `OsdNode::hot_*` → 回执 `/rpy`；收包回调只入队，业务在主循环 `drain()`；`Start()` 失败时进程层指数退避，B19 的复现风险）；`media_service.cpp` 建通道 + 退出**先** `stop()` 再 `stop_all()`；运行期配置只用环境变量 `EVS_MQTT_HOST` / `EVS_MQTT_PORT` / `EVS_MEDIA_COMM`（不加 `global.comm` 段）。板端实测 17 项（TESTLOG §5.49）。② **`seq=0` = 不要求回执**：`Envelope::seq` 与 protocol/README 早就这么声明，`send_result` 却无条件发 → 不带 `seq` 的命令也回一条**无 `seq` 字段**的回执（订阅方无法关联 = 纯噪声）；改为 `send_result` 开头短路，回执唯一出口一处覆盖三个调用点（解码失败 / `no_channel` / 正常结果）。实测 `seq=77` → 1 条回执、无 `seq` → 命令照常生效但 0 条回执（TESTLOG §5.50）。③ 同步新增 `.clinerules/01-terminal.md`（终端纪律：单 agent 单终端 · 命令自证结束 · 收尾不留后台进程 · 存量清理）与 `docs/ops/COMMANDS.md` §13，并把 570 个残留的 VS Code 集成终端 shell 清理干净。文档：`docs/HANDOFF.md` §0/§0.1/§1.2/§1.8/§1.9/附录 B、`STATUS.md`、`WORKLOG.md`、`BUG_CASES.md` B28、`INTERVIEW.md` §4.34、`src/comm/protocol/README.md` §5/§6、`src/comm/README.md` §9、`config/README.md` §13、根 `README.md`、`AGENTS.md`、`.clinerules/00-handoff.md`、`docs/README.md`、`docs/history/README.md` | 已入库 `43383a2`（2026-12-03） |

[返回 README](../README.md)

