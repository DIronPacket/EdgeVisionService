# BUG 档案（原理剖析 · 面试要点）

> **这份文档解决什么问题**：`TESTLOG.md` 记的是「跑过什么、结果如何」，`STATUS.md` 记的是「现在还有什么问题」。
> 两边都不回答「这个 bug **为什么**会发生、**怎么**一眼看出来、**下次**遇到同类怎么处理」。
> 本文专门收录**值得拿去面试讲**的缺陷：根因原理、精确代码位置、定位过程、以及可复用的排查手法。
>
> **记录规则（强制，用户 2026-11-09 提出）**：从本文建立之后，**每次修掉一个"有原理含量"的 bug 都要在本文追加一个案例**，
> 与代码同一批提交。判断标准：满足任一条即需记录 —— ① 现象与根因不在同一层（如画面坏在采集侧）
> ② 只在特定并发/时序/内存残留下复现 ③ 涉及资源所有权、生命周期、跨组件共享状态 ④ 曾被误判过方向。
> 纯笔误 / 拼写 / 一行空指针且无连带语义的，只在 `STATUS.md` 标注即可，不进本文。

## 1. 索引

| # | 症状（一句话） | 根因（一句话） | 提交 | 详见 |
| --- | --- | --- | --- | --- |
| B1 | RTSP 停止后 `servers` 永远回不到 0，同名流再注册报 `STREAM_EXIST` | 注册与注销**各自拼 key**，且 `bind_ip` 从未赋值；`ref_cnt++` 在判重**之前** | `87127e0`（T1） | §2.1 |
| B2 | 传 `out_code = nullptr` 必崩 | 「先判空、紧接着又写 `*out_code`」——判空写在了使用之后 | `87127e0`（T1） | §2.2 |
| B3 | 跑几十帧后整条链路**静默停摆**（不崩、不报错、报表还在跑） | 失败分支漏 `release()`，池块被逐帧抽干 → `acquire()` 永久阻塞 | `d158eca` / `283bab5` | §2.3 |
| B4 | 节点线程根本不起，链路静默堵死 | `std::atomic<bool> running_` **未初始化**（C++14 默认构造不写值），脏值为 `true` 使 `start()` 直接早退 | `9678e42` | §2.4 |
| B5 | x86 / 无该后端时启动即段错误 | 工厂返回 `nullptr` 未判空就 `open()`；根子是采集**类型与设备路径双硬编码** | `eac4bb0`（T7） | §2.5 |
| B6 | mp4 路**Y 正常、UV 大片绿斑/花屏** | `memcpy(data[0], data_size)` 一次性拷，而 NV12 的 `data[1]` 偏移按**池块**分辨率算 → UV 段拷到的是内存残影 | `c557d89`（P0-13） | §2.6 |
| B7 | 四路并发时 1080p 路**下半屏约 47% 全绿**、上半屏正常，间歇出现 | 池块上的 `FrameBuffer` 视图被**别的链路改写**，采集端沿用过期 `stride` 开 `sws_scale` | `eee3b01`（P0-14） | §2.7 |
| B8 | Ctrl+C 后不退出、`stop()` 永不执行 | 停止逻辑前有 `while(1)` 永久阻塞 | `29ab58b`（T6） | §2.8 |
| B9 | 播放端**加速/抖动**，或小分辨率素材花屏 | 配置的 `fps` / 宽高与素材真实值不符：`PushNode` 用 `1000000/fps` 推 PTS，`FfmpegCapture` 不缩放 | T3 | §2.9 |
| B10 | 每次 `MemInit`/`FreeMem` 都整块漏 12.44 MB，日志全绿、退出码 0 | `FrameBuffer` 注释写「不拥有内存」，`Allocate()` 却在 `new[]`；`FreeMem()` 只删 `MemMeta` → 6.22 MB/块无人认领。**同日收口**：`~FrameBuffer(){Release();}` + 删拷贝（RAII），漏放/双放两条路径一起关 | 工作树（2026-11-10，P0-9 → P0-10 ①②） | §2.10 |
| B11 | 反复启停仍每轮漏 128 B，且 vpss 自建的 `vpss_out` 帧整块 6.22 MB 永不回收 | 容器用 `void*` 存槽位：`void*` 不能安全 `delete`（UB、不调析构）也调不到 `freeObj()` → 槽位只增不减、`FreeMem()` 只能按 `imgMap` 点名 | 工作树（2026-11-10，P0-11） | §2.11 |
| B12 | 崩溃报告写得好好的，**一个 core 都不产生**（`ulimit -c unlimited`、`core_pattern` 都正常） | 信号 handler 执行期间内核自动屏蔽当前信号（无 `SA_NODEFER`）：`tgkill` 只把信号挂成 pending，随后 `_exit()` 把 pending 一起丢掉 → 内核 `do_coredump()` 从未被调用 | 工作树（2026-11-14，崩溃采集） | §2.12 |
| B13 | 崩溃报告里的帧换算出 `?? ??:0`（地址明明在二进制范围内） | `backtrace_symbols` 的 `模块(符号+0x偏移)` 是**符号内偏移**，直接喂 `addr2line` 等于把「符号内」当「模块内」；只有 `模块(+0x偏移)` 才是模块内偏移 | 工作树（2026-11-14，symbolize 脚本） | §2.13 |
| B14 | 跳过某个进程后脚本**卡 25 s 再自杀**（`RC=137`），日志停在「收到退出信号」 | 未启动的槽位 pid 仍是 `0`；`kill(2)` 把 `pid==0` 解释成**当前进程组**：`kill -0 0` 永远成功（等满超时）→ `kill -KILL 0` 连脚本自己和外层 `timeout` 一起杀掉 | 工作树（2026-11-15，`scripts/run/run-all.sh`） | §2.14 |
| B15 | 新增 `record` 节点后 `evs_media` **链接失败**，满屏 `undefined reference to avformat_alloc_output_context2 / av_new_packet …`（编译零错误） | 仓库 `install/<平台>/include` 的 FFmpeg 头是 **C 头**（没有 `extern "C"`）；`mp4_muxer.cpp` 裸 `#include` 后所有 av 函数被按 **C++ 规则 mangle**（`_Z21avformat_free_contextP15AVFormatContext`），与 `libav*.so` 导出的 C 符号对不上。工程既有写法是 `extern "C" { #include <libav…> }` | 工作树（2026-11-30，`module_record/mp4_muxer.cpp`） | §2.15 |
| B16 | 录像「录了但没用」：`es` 段单段解不开、`0 帧`段留下空文件 + `frames=0` 的 sidecar | 把「落盘成功」当成「产物可用」：开段前不校验参数集、收口时不校验帧数 —— 文件系统只保证字节在，能不能解是格式层契约 | 工作树（2026-11-30，`module_record.cpp`） | §2.16 |
| B17 | 磁盘不足时 4 s 刷 **93 行**同样的告警，且每帧一次 `statvfs` + `opendir` | 重试节奏被绑在帧上：`run()` 每帧调 `prepare_segment()`，失败即「一次系统调用 + 一行日志」，帧率多高就重试多快 | 工作树（2026-11-30，`module_record.cpp`） | §2.17 |
| B18 | `max_files` / 磁盘水位删掉的**不是最旧**的段，甚至删掉刚写好的段 | 比较器只比**秒级** `mtime`，同秒多段的相对顺序由**不稳定**的 `std::sort` 随意决定 → 「最旧」是随机的 | 工作树（2026-11-30，`module_record.cpp`） | §2.18 |
| B19 | broker 没起时通道**永久**停在 `error`，进程却一直打印「运行中」，MQTTX/命令全不通 | 重连逻辑写在**接收线程**里，而线程只在 `DoStart` 成功后才创建 → 启动期失败 = 场上根本没有重连者；状态机把 `kError` 当终态，没有回到 `kRunning` 的迁移，主循环又不看 state | 工作树（2026-11-30，`main_comm.cpp` + `evs-comm.service`） | §2.19 |
| B20 | 纯 MQTT 客户端 `evs_comm` / OTA 代理 `evs_upgrade` 一启动就打印 `mpp[..]: mpp_platform: client 12 driver is not ready!` | 帧内存池 `frame_mem.cpp` 编在 `common_api` 里 → `libcommon_api.so` 对 `librockchip_mpp.so` 产生 `DT_NEEDED`；MPP 的 `INIT_ARRAY` 在 `main()` 之前就跑。改 `PUBLIC`→`PRIVATE` **无效**（`NEEDED` 是链接期事实，与传递性无关） | 已提交（2026-11-30 `14c00ab`：拆 `frame_pool_api` + T8 守卫） | §2.20 |
| B21 | 同一个 RGA 句柄，`imcrop` 1:1 全成功且像素一致；`imfill` / `imrectangle` / `imblend` / `imcvtcolor` 对 NV12 帧**全部 EIO**，`wrapbuffer_virtualaddr` + `imfill` 直接在库内 SIGSEGV | 把「库调用」当成「同一条驱动路径」：`imcrop` 走 direct bitblt，填充/混合/CSC 在 RGA3 上要额外 `rga_mm_map_dma_buffer`，在 MPP DRM 池块上映射失败 → dmesg `Failed to map attachment, ret[-5]`（是映射错，不是参数错） | 工作树（2026-12-02，`module_osd.h` 成本表 + `DESIGN_OSD.md` §2） | §2.21 |
| B22 | 半透明遮挡块（`alpha=128`）颜色明显**偏深**：NV12 下应有 U=109，实测 96；4x4 块里四个色度单元一块比一块深 | 4:2:0 的 UV 由 2x2 像素**共享**，而混合循环是**行优先逐像素**写的 → 同一个色度单元被复合 alpha 2~4 次（`1-(1-a)^n`），亮度却只混 1 次 → 色度比亮度"更不透明" | 工作树（2026-12-02，`frame_drawer.cpp` 改「色度单元优先遍历」） | §2.22 |
| B23 | `scale=2` 时文字底条只有字宽的一半，右半截字压在原画面上（`scale=1` 完全正常） | 同一份"文本宽度"有两个口径：`text_width()` 返回 **1x** advance 之和，`draw_text()` / `draw_glyph()` 按 `advance * scale` 步进；`draw_banner()` 用前者算底框、后者画字 → 只在 `scale=1` 时两者相等 | 工作树（2026-12-02，`osd_renderer.cpp` 的 `draw_banner()`） | §2.23 |
| B24 | 改了 `node_config_manager.cpp`（新增 `include` 展开），T3 自检 8 项新断言**全 FAIL**，而真程序 `evs_media` 行为完全正确 | 验收脚本硬编码 `-L build/lib -rpath $ROOT/build/lib`，`build/` 是几周前的历史构建树 → 链接到**旧** `libcommon_api.so`；`NEEDED`/rpath 是链接期事实，源码改了自检仍跑老行为（假绿灯） | 工作树（2026-12-02，`scripts/tests/run_t{2,3}_*.sh`） | §2.24 |
| B25 | PiP 的 RGA 搬移：落点永远在 (0,0)；128×64 测试帧上 `imcrop` 必失败（dmesg 说「内存 > 4G」，其实是参数） | ① `imcrop(src,dst,rect)` 的 rect **只约束源**，目标固定落原点（S0 探针 dst 与 src 同尺寸 → 假象成立）；② RGA3 的 rect **宽 < 68 一律 FAILED**（与高/缓冲/stride 无关）；③ 中转缓冲 **stride 必须 16 对齐**（68 不 padding 失败、补到 80 通过） | 工作树（2026-12-02，`osd_rga.{h,cpp}` + `draw_pip`/`ensure_pip_buf`） | §2.25 |
| B26 | 协议真源（`media.json`）里**零个 topic**，而三份文档写着协议中**不存在**的动作名 `{start,stop,set_osd}`；另有一个没人读的死键 `target` | ① topic 里带动作段 = 同一事实两个可写位置（另一个是信封头 `action`），不一致时**没有仲裁者**；② "传输"这一半事实被留给文档 → 文档成了真源，而它既不被编译也不受 `--check` 约束；③ 改名后残留的必填键让校验只验"键存在"、不验"被消费" | `43383a2`（2026-12-03，`media.json` + `gen_protocol.py` + `cmd_protocol`） | §2.26 |
| B27 | 把已删除的 `events` 表键加回协议 json，生成器**既不报错也不生成**（`--check` 照样绿） | 生成期只认白名单 `MESSAGE_TABLES`；白名单外的顶层表**没有任何代码读它** → 旧键残留 = 无声失效，比报错更危险（文件看着有这张表，实际没接线） | `43383a2`（2026-12-03，`gen_protocol.py`） | §2.27 |
| B28 | 不带 `seq` 的命令（文档写明"0 = 不要求回执"）**照样收到一条回执**，且回执体里没有 `seq` —— 订阅方无法关联 | 「不要求回执」是**发送策略**，却被当成**编码器**的语义：`EncodeResultJson` 的 `if (seq != 0)` 只管"写不写字段"，不管"发不发消息"，于是声明与执行之间空了一段 | `43383a2`（2026-12-03，`media_command_bridge.cpp` 的 `send_result` 入口短路） | §2.28 |
| B29 | 整套 A/B 升级机制在板上**完全空转**：切 `current` 什么都不会发生；升级只停 `evs-media`，`evs_comm` 带着旧代码继续跑 | ① unit 的 `ExecStart` 渲染成**仓库源码目录**（`install.sh` 的 `ROOT` = 仓库根），进程根本不经过 `current`；② 数据根两份（`/var/lib/evs` vs `/data/edgevision`，且 `/data` 不存在）；③ `services` 只声明了 `media`，`upgrade_service` 也只读它 —— **comm 没有停起入口** | 工作树（2026-12-04，`install.sh layout` + unit 改指 `current/<组件>` + `services.units[]`） | §2.29 |
| B30 | `evs_comm` / `evs_upgrade` 这两个**不画图**的进程也加载了 `libfreetype.so.6`（多一份 mmap + 多一组 `INIT_ARRAY`，且字体库一崩三进程同源同时崩） | OSD 预处理（`osd_renderer` / `freetype_glyph_source`）与崩溃处理、配置管理编在**同一个** `common_api` 里；`BUILD_FREETYPE_OSD=ON` 时 `target_link_libraries(common_api PUBLIC FreeTypeOSD)` → `libcommon_api.so` 的 `DT_NEEDED` 带上 freetype。**共享 `.so` 的传播是"加载"不是"调用"**：只要被链接就会在 `main()` 之前加载 | 工作树（2026-12-04，拆 `osd_api` + T8 新增 4 条断言） | §2.30 |
| B31 | 单组件升级失败后**重试同一个包**，反而报「暂存目录不存在」；真实原因（previous 里缺组件）被这条假错误盖住 | `PromoteComponentStaged` 先 `rename(.staging/<ver> → releases/<ver>/<comp>)`（**暂存区被消耗**），**之后**才校验 previous 里其余组件是否齐全；`fail_compose` 只能删 `dst_root`，暂存内容已经不在原路径上 → 状态机再走一次 STAGING 就找不到包 | 工作树（2026-12-04，`slot_manager.cpp::PromoteComponentStaged` 前置条件前移 + T7 第 13 段） | §2.31 |
| B32 | 远程下发 `check` 之后，**后续每条命令都被 `E_BUSY` 拒**（含 `apply`），且云端只收到 `progress(checking)`、永远等不到终态 | `DoCheck()` 成功分支把 `state_.phase` 留在 `kChecking` 并落盘，而 `Busy()` 把 `kChecking` 当作"升级在跑"；`HandleCommand()` 的 `check` 分支成功后只 `Log`、不发 `evt/done`。"阶段"与"在飞动作"两个概念被同一段代码复用，收尾责任没定义 | 工作树（2026-12-04，`upgrade_service.cpp::HandleCommand` 补终态事件 + 收回 `kIdle`；MQTT 真命令复测） | §2.32 |
| B33 | OTA 下载层四处：① `.part` 一被污染就**永久 `E_HASH`**（远端换包后重试永远失败、只能人工进板子删）；② 远端不支持 Range 时**永久 `E_NET` + 裸「curl 退出码 33」**；③ `evt/progress.percent` **恒 0**；④ 父进程被停后 **curl 变孤儿继续下完** | `-C -` 只按**偏移**续传、不校验「`.part` 配不配这个远端包」，而校验失败不删 `.part` → 毒化**自持**；33 被当普通网络错重试（重试不改变「文件还在」这个前提）；`waitpid(…,0)` 阻塞 = 无观测点，且子进程无 `PR_SET_PDEATHSIG`（父死子不随之死） | 工作树（2026-12-04，`fetcher.cpp::RunCurl/FetchHttpOnce/MapCurlExit` + `upgrade_service.cpp::DoDownload` 两轮自愈；T7 247 项全 PASS） | §2.33 |
| B34 | 远程下发 `download` 后云端**永远等不到终态**：设备日志明明打了「命令 download 完成」，`mqtt_upgrade.sh` 却卡满 900 s 后 `rc=3`（同脚本 `check` 是 `rc=0`） | 「动作完成」有**两个观测面**：`Log()` 是**本进程视角**（journal），`PublishDone/Failed` 才是**协议视角**（云端唯一返回通道）。`OnFrame` 的 `download` 分支只做了前者 —— B32 修 `check` 漏发终态时，同款缺陷换了个分支留着；而终态契约没有框架级强制，全靠每个分支自觉 | 工作树（2026-12-04，`upgrade_service.cpp::OnFrame` download 分支补 `PublishDone` + `AppendAudit`；MQTT 端到端复测 `--action download` → `rc=0`） | §2.34 |
| B36 | 组件版本判重生效时，`evt/done` 报 `from=0.9.0, to=0.9.0`，而设备实际早就装在 `1.00.00.201001` 上（云端据此判断全错） | `PublishDone` 直接读 `state_.from/to`，而 `state_` 是**从上一次会话的落盘文件恢复**的 —— 上一轮（哪怕失败）留下的 `from/to` 不是「设备当前版本」。真实 current 在 `current_version_`（每轮 `ReadCurrentVersion` 重读），两者从未对齐 | 工作树（2026-12-04，`upgrade_service.cpp::DoCheck` 进 `CHECKING` 前校正 `state_.from = current_version_` 并清空 `state_.to`；见 §2.36） | §2.36 |
| B37 | 只打包一个组件（`make package ONLY=media COMP_VERSIONS="media=1.00.02"`）时，`.versions` **被整份截断成一行**、另两个组件的 `component_version` **静默消失**，设备侧判重悄悄退化成「每次都重下」 | 同一语义混淆犯两次：`COMP_VERSIONS` 是**增量**（要改哪些），Makefile 却用 `>` **全量覆盖**写回；`component_version_of` 对「没提到」返回空串，`manifest.py` 的 `if cv:` 又把「空」当「不写」。**缺省 → 缺失 → 字段消失 → 判重退化**，每一层都在自己的契约内，无人报错 | 工作树（2026-12-04，`Makefile::package` 改 awk 合并写回；`build_packages.sh` 其余组件按 `.versions` 补齐 + 一行日志；见 §2.37） | §2.37 |
| B38 | 同一份二进制**重新打一次包版本号就变了**，设备把它当新包：下载 8.4 MB → 切链 → 重启三进程，跑起来字节完全一样；「同版本就跳过」这条判重路径**永远命中不了**（只重编 `comm` 也会让整包版本变） | 版本戳被实现成**动作的身份**而不是**产物的身份**：`BUILD_STAMP := $(shell date …)` 在 make 解析时求值 = 每次打包拿当前时刻；而设备侧 `CheckManifest` 最前面的短路 `SemverNewer(manifest.version, current)` 里 `current` 来自 `releases/<ver>` 目录名 —— 每次打包都产生新目录名，短路口径恒为「有新版本」。凡「每次执行都会变」的量（`date` / 随机数 / PID）都不由内容变化驱动，不能当内容指纹 | 工作树（2026-12-04，`Makefile` 新增 `stamp` target + `.build_stamp`，按 `out/bin/evs_*`、`out/lib/lib*.so` 的 mtime 判新旧；`build`/`media`/`comm`/`upgrade`/`proc` 编译后各调一次；`package: build` + 戳为空直接报错；见 §2.38） | §2.38 |
| B40 | AI 预处理的 `improcess(NV12 → RGB888)` **一律 `IM_STATUS_FAILED`**（`RGA_BLIT fail: Invalid argument`），换 dst 格式 / 换缓冲（MPP、rknn mem）/ 加 `importbuffer_fd(size)` **全都不行**，看起来像"RGA3 不支持 YUV→RGB 缩放" | `wrapbuffer_fd` 的 `wstride` 是**像素/行**，不是字节/行。RGB888 按 640×3=1920 传，驱动当成"1920 像素/行"再 ×3 → 要求 `1920×640×3 = 3.6 MB` 的 dma-buf，而缓冲只有 1.2 MB → `job_commit` 里 map 失败 → 用户态只看到 `Invalid argument`。真凶在 `dmesg`：`Only get buffer 1228800 byte …, but current image required 3686400 byte` | 工作树（2026-12-06，`ai_preprocess.{h,cpp}` 改语义 + 闸门；探针 `/tmp/p2_ai/{rga_matrix,rga_size_probe,rga_imp_probe}.cpp` 逐步定位） | §2.40 |

| B39 | AI 预处理要 int8(`zp=-128`) 输入，头文件里 `im_nn_t`/`imquantize` 齐全 → 以为「RGA 能顺手减 128、输入全程零拷贝」；实际 `imquantize` 返回 `status=0`，`improcess+nn` **返回成功但 offset 被静默忽略**（输出 `00 00 FF` 而非 `80 80 7F`）；同期 CPU 通过 `rknn_create_mem` 的 `virt_addr` 读到陈旧值（两次跑 `FF 00 00 FF` / `00 00 00 00`）→ **一度误判成「RGA 没写进去」** | `nn`/`imquantize` 是 **RGA2 时代**的 normalize 通路，RK3588 只有 RGA3，`imquantize` 走老 `RgaBlit` → `Invalid argument`；`improcess` 虽解析并打印了 `nn`，RGA3 的 job 组装**丢掉该字段** → 静默降级。同时 `rknn_create_mem` 是 **cacheable**（`rknn_api.h:85` 明文要求 `rknn_mem_sync`），「没生效」与「看不到」两个问题互相掩护 | 仓库外 P0 探针（2026-12-05，`/tmp/rknn_p0/rga_probe.cpp`）：纯色单值断言 + `mem_sync` 修正观测 + 用「NPU 输出随输入变化」交叉验证；**不改仓库代码**，改用 `rknn_inputs_set(UINT8)`（实测 0.332 ms） | §2.39 |
| B41 | 4 路 AI 压测：ch0（1080p）正常，**ch1~3（1024×576）每帧 `nv12_to_rgb888: 参数越界`**，120 s 只有 ch0 的 880 次推理、`rga_fail=2846`（视频不掉帧，但那三路一个框都不会有） | 参数闸门拿**整块画布**（模型输入 640×640）跟源尺寸比大小（`dst_h > src_h` 即拒）。letterbox 真正落笔的只有中间块（1024×576 → 640×360，比源小），可画布高 640 > 源高 576 → 每帧被判越界。ch0 是 1080p（>640）所以单路验收完全掩盖了它；拉伸模式同理（640 > 576，本来就是 RGA 支持的 1.11× 放大） | 工作树（2026-12-06，`ai_preprocess.cpp` 闸门改为只校验「落笔矩形在画布内 + 宽高为正偶数」；见 §2.41） | §2.41 |
| B42 | `report.detect` 报文里 `ts=6635927` 而 `msg.frame_ts=1796551418145`：**同一条报文两个「毫秒」差三个数量级**，下游算延迟得负数、按 `ts` 排序全落在 1970 年 | 信封 `ts` 复用了 `NowMs()`（`steady_clock`，自开机单调毫秒，本来是给重连退避用的）；`frame_ts` 来自帧时间戳（`system_clock` / epoch ms）。**两种时钟的 `time_since_epoch().count()` 类型完全相同**，编译/运行/抓包都不报错 | 工作树（2026-12-06，新增 `NowEpochMs()` 只给信封 `ts` 用；断言脚本加 `1.6e12 < ts < 2.0e12` 量级检查；见 §2.42） | §2.42 |
| B43 | 把 `config/ai.json` 的 `model` 注释改成 `${REPO}/install/…` 后，**进程启动即退出**：`配置被拒绝 -> pipeline[0].nodes[2].config.include(整个文件)._comment[19]: 无法解析引用 ${REPO}（路径不存在）` | `config/` 的变量展开对 `include` 进来的**整个文件**做，连 `_comment` 数组里的字符串也算（JSON 没有注释语法，它只是普通字符串）。于是"写给人看的路径示例"被当成变量引用，展开失败直接拒掉整份配置；报错位置指向 `_comment[19]`，从日志很难联想到是自己写的注释 | 工作树（2026-12-06，注释改成 `<仓库根>/…`；`config/README.md` §5.7 增加规则行"`_comment` 也会被展开，示例里别写 `${...}`"；见 §2.43） | §2.43 |
| B44 | `config/ai.json` 写 `target_fps=8`，实跑只有 **7.5 fps**：`[ai] run=150 / 20 s`，文档里却当成"做到了 8 fps" | 抽帧判据是 `now - last_submit >= 0.9*interval` + `last = now`：我们只能在**帧到达时**判断，提交时刻被帧栅格（30 fps → 33.3 ms）量化成 133 ms，每拍把"这次晚了多少"丢掉 → 稳态 7.5 fps；10% 容差只是把 7.0 抬到 7.5，抬不回 8.0 | 工作树（2026-12-06，`AiNode::ShouldSubmit` deadline 累加：`next_due += interval`，落后 >1 间隔时重新对齐不补跑；`test_ai` D7/D8 把 160 vs 150 变成断言；README §6.4 / TESTLOG §5.71） | §2.44 |
| B45 | `make test` 一直是红的，且**只跑到第 4 个脚本就停**：T3 `elements.size()==3` 断言过时 → `set -e` 让 T5~T11 全部没执行（T5 另有 `test_builder` target 缺失） | 断言与配置形状耦合（`config/osd.json` 加 `ai` 元素后变 4），且 `set -e` + 字母序 glob 把"第一个失败"变成"唯一可见的失败" | 工作树（2026-12-07，`t3_node_json.cpp` 期望值 4 + 元素类型断言；`BUILD_LEGACY_TEST` 开关；见 §2.45） | §2.45 |
| B46 | 换机器后 ch1~ch3 **静默不出图**（进程正常退出 0、内存配平、其余三路正常），`config/ai.json` 的模型也读不到 | 配置把本机绝对路径（`/mnt/nvme/.../build/file/test1~3.mp4`、`.../install/.../yolov8n_rk3588.rknn`）焊死；`build/` 不入库 + `open` 失败只 `break` 掉该链路、无汇总 | 工作树（2026-12-07，`NodeConfigManager::ResolveAssetPath()` 按配置目录解析相对路径；ch1~3 改 `file:2.mp4` + 1080p30；见 §2.46） | §2.46 |
| B47 | 新建 platform 子库后 `make` 在**链接期**炸掉：`out/lib/librga.so: undefined reference to imcrop / improcess / wrapbuffer_fd_t / imcheckHeader`（明明是我们自己的产物，却缺厂商符号） | 子库 target 取名 `rga`，产物 `out/lib/librga.so` 与厂商 `librga.so` **同 soname**；厂商库是 `DT_NEEDED librga.so` 的唯一提供者，链接器按 `-L out/lib` 先命中**我们自己的**那份 → 符号当然找不到。改名 `rga_api`（`librga_api.so`）后还要**删掉残留的旧 `out/lib/librga.so`**，否则第二轮仍报同一串错（增量构建不会替你删改名前的产物） | 工作树（2026-12-07，target 改 `rga_api`；`run_t12_rga.sh` 断言 2 把 SONAME 钉死；见 §2.47） | §2.47 |
| B48 | 平台层声明了 `create_decoder()` 却没人实现，`MppDecoder` 编进 `libdecoder.so` 却零调用方 —— 145 行代码**从写下起从未执行**，里面 3 个必崩点一次没被触发过 | 「没调用方」= 死代码不等于「对的不跑」，而是「错的也不暴露」：`MppCtx*` 类型错（把指针变量的地址当句柄）、漏 `mpp_init()`、`memcpy` 写到 `FrameBuffer::data` 指针数组自身 | 工作树（2026-12-07，`rk_mpp_decoder.{h,cpp}` 修三处 + 补 `create_decoder()`；T13 编→解回环首次真跑；见 §2.48） | §2.48 |
| B49 | 想把 mp4 采集的 `yuv420p→NV12` 交给 RGA，**任何**含 `YUV420P` 的组合都失败：librga 只回 `improcess: IM_STATUS_FAILED(EIO/驱动失败)`；而 `STATUS.md` 里记的「≈2~2.5 ms/帧」其实是**别的链路**的数字 | 两层错：① 三平面格式只有 RGA2E 支持 → 任务被派到 `core[4]`，而本板 **RGA2E 映射不了任何 dma-buf**（dmesg `rga_mm_map_dma_buffer core[4] … ret[-5]`，MPP DRM / dma-heap system / uncached 三种缓冲都一样）；② 那句 2~2.5 ms 是从 V4L2 那一路搬过来的，mp4 路实测只有 **0.53 ms**（慢的是**读** dma-buf ≈1.3 GB/s，写有 ≈11 GB/s，而源本是解码器的 malloc 缓冲） | 工作树（2026-12-07，只改测试与文档：T12 第 ⑦ 段改成**期望失败**的翻红告警；`rga/README.md` §4/§5、`rockchip_rga.cpp` 实测表、`rga_interface.h` 枚举注释、`ffmpeg_source/README.md` §3、`STATUS.md` §5.2 全部补上结论；生产代码零改动；见 §2.49） | §2.49 |
| B50 | mp4 → 编码包 → MPP 硬解**逐包喂时一帧都出不来**：`decode()` 每次都返回 true、回调 0 次，日志刷 `decode_put_packet ret:-1012` | 两个独立 bug 叠在一条新链路上：① `mpp_init(MPP_CTX_DEC)` 里 `mInputTaskCount = 4` 且 `mInputTimeout = MPP_POLL_NON_BLOCK`，`mpp_put_packet` 抢不到 task 就回 **`MPP_ERR_BUFFER_FULL(-1012)`** —— 这是**背压不是错误**（官方 `mpi_dec_test` 就是 `while (ret == MPP_ERR_BUFFER_FULL)` 重试），原实现 `return false` → 只有前 4~5 包进得去，IDR 之后的 P 帧全丢；② 输出侧 `mOutputTimeout` 也是 `MPP_POLL_NON_BLOCK`，队列空时 `mpp_get_frame` 返回 **`MPP_OK` + `*frame == NULL`**（不是 `MPP_ERR_TIMEOUT`），原实现 `if (!frame) return;` 第一次就退出 ⇒ `DrainFrames(wait_ms)` 的 `wait_ms` 形同虚设：put 成功后帧还在解码器里、没人再来取，帧数恒 0。T13 的「整块一次性喂 3 帧」小到 4 个 task 装得下，把两个 bug 一起掩盖了 | 工作树（2026-12-07，`SendPacket` 对 `BUFFER_FULL` 有界重试（`kPutRetryMs=200`；每轮重新 `mpp_packet_init` + 顺手 `DrainFrames(0)` + `usleep(1000)`，超时才认输并打丢包字节数）；`DrainFrames` 改成「第一帧等到 deadline、取到过帧后非阻塞排空」+ `mpp_frame_deinit` 后清 `frame`；`open()` 日志按格式打 H264/HEVC；见 §2.50） | §2.50 |
| B51 | 用户报 P0「ch0 镜头移动 → **底部横条纹闪烁**」；逐级取证发现采集/RGA/编码**都干净**，反而在推流侧挖出**时间轴只走 1 ms/帧**、编码器 `ver_stride` **未 16 对齐** | 三个同源缺陷，都藏在"帧边界"和"单位"上：① 推流时间戳用**微秒**（`frame_index_ * frame_interval_us_`）喂给按**毫秒**解释的 ZLM C API；② `frame_index_` 在 `sendFrame()` 里**按 packet** 自增、每个包当一帧推（一帧多包时下半幅会单独成"帧"）；③ `prep:ver_stride`/`mpp_frame_set_ver_stride` 传画面高 1080（CTU 行需 1088），`mpp_buffer_get` 也只按 1080 分配 → 最后一行 CTU 越界读 8 行 Y + 4 行 UV | 工作树（2026-12-08，`push_frame_to_rtsp()` 按帧推 + `pts_ms = 帧号×1000/fps`；编码器 `m_hor_stride/m_ver_stride` 一处算两处用 + 缓冲按对齐尺寸分配 + 逐行逐平面拷 + padding 填标准黑；见 §2.51） | §2.51 |
| B52 | 用户报「时间戳修好之后**延迟非常高，几乎好几秒钟**」 | `mpp_enc_cfg_set_s32(cfg,"rc:gop", fps*5)` 把 IDR 间隔**写死 5 s**，而 `push.gop`（配置里明明写着 `30`）从来没传进编码器。RTSP 播放端只能从 **IDR** 起解码，ZLM 给新客户端补的正是「上一个 IDR 之后的缓存」→ 一连上就落后 `[0, gop)` 秒，且之后媒体时间轴与真实时间 **1:1** 前进（实测斜率 1.01），这个落后量**永远不会缩小**。修前 gop=150 → 落后 0~5 s（均值 2.5 s）= 用户说的"好几秒"；修时间戳前看不出来，是因为每帧 33 s 的跑飞时间轴逼着播放端丢弃追赶，把起播落后掩盖了 | 工作树（2026-12-08，`EncoderInterface::open()` 增第 6 参 `gop`（帧，`<=0` → `fps` 兜底）→ `MppEncoder` 用它设 `rc:gop` → `PushNode` 把 `push.gop` 传下去并打进启动日志；A/B 实测 I 帧间隔直方图 **150 → 30**，客户端视角关键帧间隔精确 **1.000 s**、**首包即 IDR**，起播偏移结构上界 **5 s → 1 s**（客户端"绝对晚几秒"本链路无画面时间基准、未实测）；见 §2.52） | §2.52 |
| B53 | 用户报「**只要镜头移动，场景变的地方就有横条纹**」（延迟修好之后仍在） | 编码器输入缓冲取的是 **MPP 默认组**（`mpp_buffer_get(NULL,…)`，kernel ≥5.10 优先级 `DMA_HEAP > DRM > ION`），dma-heap 有可能是 **cached** 映射，而 CPU `memcpy` 之后**从没做过 cache 同步** → VPU 按 DMA 去物理内存读到的是**旧行**。静止画面里新旧像素相同所以看不出来，一动就露出 1 像素高的暗条（I 帧也有 ⇒ 与运动补偿/参考帧无关） | 工作树（2026-12-08，编码器自持一个 **DRM** 缓冲组（与池块 `frame_mem.cpp` 同类型、非 cacheable）+ 送编码前 `mpp_buffer_sync_end()` + `close()`/两条失败分支 `mpp_buffer_group_put()`；同工况 A/B 固定墙面裁剪区逐帧 `YMIN` **82/90/…/78 抖动 17 级 → 恒 84**；见 §2.53） | §2.53 |
| B54 | 用户报「**镜头一动就拖影/糊**」（横条纹修好后剩下的） | 三条叠加，全被「静止画面」掩盖：① 采集层 `S_FMT` **写死 YUYV**，配置只写 `dev:/dev/video0` → 实际 `YUYV 640x480` 再被 RGA 放大 3 倍（横向 3×、纵向 2.25×，画幅比例都变）⇒「假 1080p」；② 该 UVC 相机弱光下**每 ~7 帧重复 1 帧（16%）**，重复帧被编码两次 = 「画面卡住一帧」；③ 本机 `libswscale` **无 NEON**，1080p YUVJ→NV12 要 14.3 ms（真 1080p 一来就成瓶颈） | 工作树（2026-12-08，采集层新增 `MJPG` 格式段 → `V4L2_PIX_FMT_MJPEG` + libavcodec 软解 + 帧字节级去重 + 手写 LUT 转换 2.35 ms；`config/node.json` ch0 改 `dev:/dev/video0:1920:1080:MJPG:30`；`vi0` 8.1 ms、画面文字清晰、重复帧丢弃、`实测=24.9 fps`（相机真实唯一帧率）；见 §2.54） | §2.54 |
| B55 | 「配了电子变倍画面没变」：日志说 `电子变倍已就绪`、`变倍首帧 ROI=(480,270) 960x540`、耗时还更好看，RTSP 流却和没开一样 | 变倍本身没错（`blit` 的 `srect≠drect` 就是缩放），错在**改内存方案时丢了下游找帧的契约**：为了省 190 MiB 把输出帧从"每块一份（挂块槽位）"改成"节点自持 12 帧环"，帧就不再出现在槽位里 ⇒ `PushNode` 取到 `nullptr` ⇒ 静默回退全幅 `nv12`（只有一行告警）。想挂回槽位又撞上 `MemMeta` 的**槽位即所有权**：`clear()`（`FreeMem()`）会 delete 槽位里的对象，与节点自己的 `release_out_frames()` 双重 delete；改用借用视图 `FrameRef` 后，下游若仍用 `data<FrameBuffer*>()` 会命中类型校验并**每帧刷一行 stderr** | 工作树（2026-12-08，`MemMeta` 新增 `FrameRef` + `slot_free<FrameRef*>` + `frame(name)`（两种挂法都认）；`VpssNode::next_out_frame()` 每帧 `set_ptr(out_slot_, new FrameRef(dst))`、`release_out_frames()` 独家负责释放；`ZoomRoi()` 纯函数保证 4:2:0 偶数/帧内/≥2×2；`PushNode` 新增 `src_slot` + 取不到时回退 `nv12` 并**告警一次**；`need_process_`/`run()` 判据都算上 `zoom_enabled_`；T15 新增 3 条 grep 源码守卫。实测 `vpss0=1.78~1.98 ms`、24.9~25.7 fps、PSNR 中心 2× 假设 **24.0 dB** ≫ 未变倍 11.6 dB、`make test` RC=0；见 §2.55） | §2.55 |
| B56 | 远程发 `record.enable=true`，回执是 `{"code":"ok"}`、控制面日志也打「热更: record.enable=true」，**盘上一个文件都没有** | 运行期开关要穿过**三层各自的快照/判据**，而三层都"按自己的规则正确地"把录制关掉了：① `PushNode::start()` 只在启动时扫一次下游 `wants_encoded_packet()`，配置里 `record.enable=false` ⇒ `publish_encoded_=false` 焊死，命令打开录制后块上**永远没有 `"encoded"` 槽位**；② `RecordNode` 用配置项 `enable_` 判"要不要写盘"，而命令改的是运行期开关 ⇒ 判据仍为假；③ 即便写盘，MPP 只在**第一个 IDR** 里带 VPS/SPS/PPS，开录那一刻参数集早已过去 ⇒ `mp4_muxer` 开段失败（"参数集不完整"） | 工作树（2026-12-09，`publish_encoded_packet()` **每帧重算**下游是否要码流；`RecordNode` 增 `std::atomic<bool> live_enable_`，`wants_encoded_packet()` 改成「非 nv12 且（运行期开关为真 或 参数集还没齐）」；关闭期也跑 `observe_packet()` 只读攒参数集（攒齐即停发、回到零开销）；T16 加 9 条源码守卫；真机 E2E `record.enable=true` → 落盘 `hevc 1920x1080`/ffprobe 可解码；见 §2.56） | §2.56 |
| B58 | 「倍率发回 100（1.00×）画面就死住了」：RTSP 推流停在最后一帧，客户端不报错、服务端不崩；再把倍率发到 ≥2.0，画面立刻恢复运动 —— 中间没有任何日志异常 | `VpssNode` 在 ratio≤1 时正确切回透传，但**漏掉了"已经承诺过的输出槽位"**：`run()` 透传分支只是 `push_input_pipe(block)`，没有再挂 `out_slot_`。而槽位是挂在**池化块**上的，`MemPool::release()` 只做 `block->reset()`（**不回收槽位**），块回到空闲链后被 `ViNode` 重新 `set_ptr("nv12", …)`、再流到 vpss —— 于是这块上仍留着**上一轮**挂的 `FrameRef`（指向变倍输出帧环里的某一帧）。`PushNode` 按 `src_slot_="vpss_out"` 每帧都能**取到帧**（因此一条告警都不打），只是取到的那张图**永远不变** ⇒ 编码器每帧编同一张图 ⇒ 客户端看到的是"卡住的画面"。这就是"**发布方停止发布 ≠ 下游取不到**"：池化块的槽位有记忆 | 工作树（2026-12-09，`VpssNode::run()` 透传分支加 `mount_src_as_output(block)` —— 变倍关闭时把**本帧源帧**以 `FrameRef` 借用方式挂到 `out_slot_`（零拷贝零额外内存，`src_slot_==out_slot_` 时跳过），reconcile 日志改成"切回透传"；`push.src_slot="vpss_out"` 从此全倍率常驻不用改；T15 加 4d/4e 两条源码守卫、T3/T15 的配置口径放宽为三段；实测 2.0×→1.00× PSNR 从"冻结"的 46.6 dB 掉到 13.5 dB（帧内容确实换了），见 §2.58） | §2.58 |








**读法建议**：面试前只看 §1 索引 + 每案末尾的「面试怎么讲」；要复盘细节再读中间的定位过程。

---

## 2.1 B1 · RTSP 停止路径静默失效 + 服务引用计数泄漏（T1）

**现象**：`stop` 之后 `zlm_rtsp_server_count()` 仍是 1（`streams=0 / servers=1`）；同一 `app/stream` 再注册永远返回 `ZLM_ERR_STREAM_EXIST`，端口也不释放。**全程没有任何错误日志、没有崩溃**。

**位置**：`src/platform/rtsp/zlm_push_server.cpp` — `zlm_rtsp_onekey_start()` / `zlm_rtsp_stop()` / `ReleaseServerRef()`。

**根因（两处，同源于"多处各自拼字符串 / 计数不配对"）**

1. 注销用的流 key 由 `bind_ip + ":" + port` 拼成，而 `RtspServerCtx::bind_ip` **从未被赋过值**（空串）→ 注销时算出的 key 是 `":8550"`，注册时存的是 `"8550"`。
   `g_stream_map.erase(":8550")` 什么也没删，`mk_media_release()` 也没执行 → **停止路径整体静默跳过**。
2. 重复注册分支里 `ref_cnt++` 写在判重**之后**（先加引用再返回 `STREAM_EXIST`），每重复注册一次就漏一个引用；最后一个流 stop 时 `ref_cnt` 归不到 0 → `mk_stop_all_server()` 永不执行 → server 永久滞留。

**修复要点**
- key 的**唯一生成入口**：`ServerKey(port)` / `StreamKey(port, app, stream)`；ctx 里**存下**注册时用的 key，注销直接读，不再拼第二次。
- `ref_cnt` 的**唯一释放点**：`ReleaseServerRef()`，三条路径共用（正常 stop / 重复注册回滚 / `mk_media_create` 失败）。
- 句柄先**在表内定位**再解引用（`zlm_rtsp_stop`、`zlm_rtsp_input_encodeData`）：stop 真正生效后 ctx 已释放，直接 `static_cast` 就是 UAF。
- 新增只读自检 `zlm_rtsp_stream_count()` / `zlm_rtsp_server_count()` —— 否则「stop 后两表为空」这条验收**无法被断言**。

**为什么难发现 / 踩过的坑**
- 失效是「什么都没发生」型的：没有错误码、没有日志，资源滞留只在**计数指标**上可见。
- **端口是否在监听不能当判据**：ZLM 的监听 socket 由 `TcpServer` 析构在 poller 线程里关闭，`stop` 返回瞬间端口可能仍被占用（实测同端口立刻重启会 `bind: address already in use`，脚本被迫做 ≤3s 退避重试）。
- 修好 A 才暴露 B：key 修对后 stop **真的**会销毁 ctx，原来的「对已停句柄再 stop / 再送帧」立刻变成 UAF —— 这类「修一个洞露出下一个洞」是资源生命周期问题最常见的形态。

**面试怎么讲**：一句话 —— *"我把'同一个键在两处各自生成'改成了单一生成入口，并给引用计数补上唯一释放点，包括失败回滚路径。"* 可延伸：单点真理（single source of truth）、RAII/引用计数必须覆盖**所有**分支（含失败回滚）、以及「没有报错的 bug 要靠可观测指标去断言，先补断言接口再修」。

---


## 2.2 B2 · 出参判空顺序错误（T1）

**现象**：调用方传 `out_code = nullptr`（只想拿句柄、不想看错误码）时进程直接段错误。

**位置**：`zlm_push_server.cpp::zlm_rtsp_onekey_start()` 开头。

**根因**：原实现形如

```cpp
ZlmServerStreamHandle h = nullptr;
if (!out_code) h = nullptr;      // “判了空”，但没有 return
...
*out_code = ZLM_ERR_OK;          // 仍然解引用
```

判空存在，但**没有形成控制流上的早退**，于是「判空」只是装饰。

**修复**：`out_code` 是**唯一**回传错误码的出口 ⇒ 必须最先判空并**立即 return**；其余入参（`app/stream` 空串、`w/h/fps <= 0`）统一返回 `ZLM_ERR_INVALID_PARAM`。

**面试怎么讲**：*"出参比入参更容易被忘——它是唯一出口，所以要在函数第一行就守。"*

---

## 2.3 B3 · 失败分支漏 `release()`：内存池被逐帧抽干（P0-3 / P0-4）

**现象**：跑十几到几十帧后，整条链路**完全静默** —— 没有崩溃、没有错误日志，报表可能还在打印，但再也没有新帧；`Ctrl+C` 之后还能优雅退出（说明线程没死，只是**卡在等块**上）。

**位置**
- `src/pipeline/module_vi/module_vi.cpp::ViNode::run()` —— `read_frame()` 返回 `false` 时 `continue`（未归还）；T7 又补了 `open()` 失败分支。
- `src/pipeline/module_push/module_push.cpp::PushNode::run()` —— `enc.open()` 失败时 `continue`（未归还）。

**根因（原理）**
`MemPool` 是**容量固定的池**（默认 50 块），`acquire()` 在无空闲块时**阻塞等待**，不是返回 `nullptr`。所以漏一次 `release()` 就等于**永久少一块**：

```
每帧失败 1 次 → 池块 −1 → 50 帧后 acquire() 永远等不到 → 节点线程挂起 → 下游队列永久空 → 静默停摆
```

触发条件很常见：**配置的 fps 高于采集端实际帧率**（`DQBUF` 拿不到新帧直接返回 false）、编码器打不开、队列满丢块。

**修复**：`getBlock()` 之后**所有**失败分支（读帧失败 / 编码打开失败 / 队列满 / 异常返回）都必须 `m_queue.release(block)`，并在 `continue`/`break` 前把 profiler 的 `end()` 补上（否则耗时统计里该节点永远显示 running）。这条已写成红线：**取块必有归还**。

**为什么这类 bug 很"贵"**
- 症状（静默停摆）与根因（漏一行 release）距离极远，且**不会自己报错**；
- 与 B4 叠加时更难分：一个是"线程没起"，一个是"线程起了但饿死"；
- 长跑才暴露，短跑 5 秒完全正常 —— 验证必须覆盖**稳态**而不只是"能出帧"。

**面试怎么讲**：*"固定容量池 + 阻塞式 acquire，把'漏归还'从内存泄漏变成了'死锁'——内存泄漏还能跑，这个是几十帧后整链停摆。"* 延伸：阻塞式资源获取要配「失败路径统一归还」的编码约定或 RAII guard。

---

## 2.4 B4 · `std::atomic<bool>` 未初始化导致线程起不来（P0-12）

**现象**：链路构建成功、日志打出 `Started`，但**没有一帧数据**，且无任何报错（同一份二进制有时正常、有时不正常）。

**位置**：`module_vi.cpp::ViNode::ViNode()`、`module_push.cpp::PushNode::PushNode()`。

**根因（原理）**
`std::atomic<bool> running_;` 在 **C++14** 下默认构造**不会**把底层值置为 `false`（C++20 起才 value-initialize）。`start()` 是

```cpp
if (running_.exchange(true)) return;   // 脏值恰好为 true → 直接 return
thread_ = std::thread(&ViNode::run, this);
```

内存里残留 `true` ⇒ `exchange` 返回 `true` ⇒ `start()` **早退，线程根本没创建**。

**修复**：构造函数初始化列表显式 `running_(false)`；不要依赖"堆对象会被清零"的假设（`make_shared` 出来的是未清零的堆内存）。

**面试怎么讲**：*"`std::atomic` 的默认构造在 C++14 与 C++20 语义不同——C++14 是未初始化，C++20 才给零值。"* 延伸：静态存储期与动态分配的区别；为什么这类 bug 偶发且难复现。

---

## 2.5 B5 · 工厂返回 `nullptr` 未判空 + 采集类型硬编码（P0-2 / T7）

**现象**：x86（或未编译 V4L2 后端的平台）启动后**必现段错误**；板端四路配置下 ch1~ch3 全部 `open file failed:/dev/video0...`。

**位置**：`module_vi.cpp::run()`。

**根因（两层）**
1. 直接 `CreateCapture(CAPTURE_V4L2)`，而 `capture_factory.cpp` 用 `TARGET_PLATFORM_RK3588` 把 V4L2 后端包住了 ⇒ x86 下工厂**返回 `nullptr`**，紧接着 `m_capture->open(m_src)` 就是空指针解引用。
2. 更底层：节点里**双硬编码** —— 采集类型写死 `CAPTURE_V4L2`、地址写死 `/dev/video0:640:480:NV12:30`，于是"几条链路 = 几个同样的摄像头"这种不可能配置也能被写出来。

**修复**
- `vi.src` 前缀解析（`ResolveSrc()`）：`dev:` → V4L2；`file:` / `rtsp://` / `rtmp://` / `http://` / `udp://` → FFmpeg；无前缀按老规则兜底（`/dev/video*` → V4L2，其余 → 文件）。`dev:` 只写设备路径时补成 V4L2 契约的 5 段 `设备:宽:高:格式:fps`；写一半（`dev:/dev/video0:640`）**直接报错不猜**。
- `run()` 改 `CreateCapture(m_capture_type)`，**判空后报错并退出本节点线程** —— 满足失败隔离（一条链起不来不拖垮其余链），而不是让整个进程崩。

**面试怎么讲**：*"工厂的可空返回值必须在调用点处理；同时我把'用哪个后端'从节点代码搬到配置里 —— 前缀即契约。"* 延伸：解析型配置宁可严格契约 + 「写一半就报错」，也不要"猜默认值"，静默降级会把问题推到下游。

---

## 2.6 B6 · NV12 的 UV 平面被一次性 `memcpy` 拷错（P0-13，T7 暴露）

**现象**：T7 打通四路（ch0 = `dev:` 1920×1080、ch1~ch3 = `file:` 1024×576）后，**所有小分辨率路**画面 Y 正常、UV 出现大片绿斑/花屏；1080p 路正常。

**位置**：`src/platform/encoder/rk_mpp_encoder.cpp::encode()`（与 `src/common/frame_buffer.h::BindDataPointers()` 的耦合）。

**根因（原理，关键在这条偏移公式）**
`FrameBuffer` 是**视图**，平面指针由 `BindDataPointers()` 算：

```cpp
data[0] = base_ptr;
data[1] = base_ptr + stride[0] * height;   // ← height 是「池块」的 height
```

而编码器当时是**一次性连续拷贝**：

```cpp
memcpy(dst_ptr, fb->data[0], fb->data_size);   // data_size = 本帧 Y+UV
```

两者对「UV 在哪」的假设不一致：
- `BindDataPointers` 认为 UV 在 `stride[0] × 池块高` 之后（实测打印 `d1off = 2073600 = 1920×1080`）；
- 连续拷贝隐含「UV 紧接在本帧 Y 之后」（偏移 = 本帧 `stride*height`）。

于是小帧（1024×576）拷进 MPP buffer 的 UV 段，实际取到的是**本帧 Y 之后的内存残影**（上一帧 / 其它链路的亮度数据）→ 亮度正常、色度全乱。
ch0 恰好因为 `d1off == 1920×1080 == 本帧 Y 大小` 而"碰巧正确"——这就是"为什么只有 mp4 路花屏"的完整解释。

**修复**：按平面分别拷贝，UV 紧接在 MPP buffer 的 Y 之后（偏移 = `hor_stride * ver_stride`）：

```cpp
const size_t y_size = frame_size / 3 * 2;               // NV12: Y 占 2/3
memcpy(dst_ptr, fb->data[0], y_size);
memcpy((uint8_t*)dst_ptr + y_size, fb->data[1], frame_size - y_size);
```
`frame_size == 0` 时按 `stride * height * 3 / 2` 兜底；`data[0]/data[1]` 为空时归还 buffer 并返回 false。

**定位手法（客观判据，不靠肉眼）**：拉流解码成 `yuv420p`，统计 U/V 均值±标准差，与**源 mp4** 同分辨率对比：
修复前 ch1 `U=105.4±41.1 / V=105.5±41.2`；源 `U=126.6±11.0 / V=128.2±1.7`（均值偏离 + 方差 4 倍）；修复后 `U=128.1±10.9 / V=128.0±1.6`。

**面试怎么讲**：*"`FrameBuffer` 是块级视图，'平面偏移'按块分辨率算；任何一次性连续拷贝都在赌'本帧尺寸 == 块尺寸'。我改成按平面拷贝，并把'UV 紧接 Y'这个物理布局显式写进偏移。"* 延伸：视图 vs 物理布局分离、stride/宽高不变量。

---

## 2.7 B7 · 池块上的 `FrameBuffer` 视图被跨链路改写（P0-14：下半屏绿）

**现象**：四路并发时 ch0（1920×1080）画面**上半屏正常、下半屏约 47% 以下全绿**，且**间歇出现**（同一路时好时坏）；单跑 ch0 时 176 帧全好。ch1~ch3（1024×576）正常。

**位置**
- `src/platform/capture/v4l2_source/v4l2_capture.cpp::read_frame()`（受害者）
- `src/platform/capture/ffmpeg_source/ffmpeg_capture.cpp::transfer_frame()`（改写着）

**根因（原理）**
`MemMeta` 里的 `FrameBuffer` **不是每帧私有的**，而是挂在共享池块上的**可变视图**：

```
MemBlock ──> MemMeta ──> FrameBuffer{ data[0], data[1], width, height, stride[0..2], fmt }
                          ↑ 四条链路共用同一批块
```

`FfmpegCapture::transfer_frame()` 写完自己那帧，会把视图改成**它的**分辨率（1024×576、`hw_stride=1024`）再随块 `release()` 回池；`V4l2Capture::read_frame()` 取到这种块后**直接沿用** `frame->stride[0]` 去开 `sws_scale`：

```cpp
int dst_linesize[4] = {frame->stride[0], frame->stride[1], 0, 0};   // ← 过期值 1024
sws_scale(ctx, src, src_ls, 0, m_src_height, dst_data, dst_linesize);
```

`stride=1024` 却要写 1080 行 ⇒ 只写满 `1024×1080 = 1 105 920` 字节 ⇒ 按 1920 宽折算**恰为 576 行**，其余部分保持旧数据/0。
数字完全自洽：10 段 Y 均值实测 `… 111.5 | 37.2 | 0 0 0 0`，band5 有数据的行数 `37.2/112×108 ≈ 36` 行 = `576−540` ✓。

**为什么难发现**
- 画面证据只能看出"下半屏绿"，**看不出 stride 是 1024 还是 1920**；
- 损坏是**间歇的**：取决于池块上一次被谁用、以什么分辨率用（单路时没有别的链路改写视图，永远正常）；
- 方向容易被"USB 带宽/丢帧/驱动"带偏（实测 `bytesused` 450 帧 `short=0`，源 YUYV 完全正常）。

**修复**
- 两个采集后端在**写块之前**按自己的输出分辨率重绑视图：
  `BindMemory(frame->data[0], 本链路宽, 高, FMT_NV12[, 128])`（`data[0]` 恒为块首地址，可安全复用；格式按**实际写入的字节布局**取 —— V4L2 侧固定 NV12，因为 `sws_getContext` 输出就是 `AV_PIX_FMT_NV12`）。
- V4L2 侧另加 `sws_scale` 返回行数校验：`ret_h != m_dst_height` ⇒ `VIDIOC_QBUF` 归还并丢帧，**不再静默产出半帧**。
- 已升格为红线（HANDOFF §2.4 第 7 条）：**任何生成/采集帧的后端，写块前必须重绑视图。**

**定位手法（可复用，本例最有价值的部分）**
1. **分层成对探针**：同一循环里同时打印「源」与「目标」（`srcY` 十段 vs `Ybands` 十段），才能一刀切开"源坏"还是"转换/拷贝坏"：
   - UVC 源十段正常（`169.9 152.7 … 109.1`）+ 输出 `… 111.5 | 37.2 | 0 0 0 0` ⇒ 坏在 sws **之后**；
   - MPP buffer（`memcpy` 之后）十段与采集侧**完全一致** ⇒ 排除编码器与传输（`memcpy` 是忠实的）；
   - dump 码流后本地解码同样下半屏 0 ⇒ 排除编码/解码/RTSP。
2. **打印"元数据"而不只是像素**：`stride[0]/width/height` 第 0 帧是 `1920/1920/1080`，第 30 帧起变成 `1024/1024/576`，甚至出现 `w=1920` 但 `st0=1024` 的混合态 —— **这一刻根因就确定了**。
3. 有了 stride 值就能**用算式验证**（1024×1080 / 1920 = 576 行），而不是"看起来像"。

**面试怎么讲**：*"坏的那一半让我先怀疑采集和驱动，但成对探针立刻排除了源——真正错的是写入时的行宽。根因是共享池块上的 FrameBuffer 视图是全局可变状态，别的链路按自己的分辨率改写了它；我在所有写入点前重绑视图，并加行数校验让错误显式化。"*

---

## 2.8 B8 · `while(1)` 挡住停止逻辑（T6）

**现象**：旧 `main_node.cpp` 按 Ctrl+C 进程不退出（只能 `kill -9`），`stop()` 与资源释放代码**从未执行过**。

**位置**：`src/main/test/main_node.cpp`（T6 重写前）。

**根因**：主线程结构是「装配 → `start()` → `while(1);` → `stop()`」——`while(1)` 不是"等待信号"，而是**无条件死循环**：既不判退出标志，也没有信号处理把控制流带出去。写在它后面的 `stop()` / `FreeMem()` 是**不可达代码**。

**修复（T6）**：

```cpp
std::signal(SIGINT, OnSignal);      // 必须在 start_all 之前装：启动瞬间按 Ctrl+C 不能变成默认动作杀进程
std::signal(SIGTERM, OnSignal);
PipelineBuilder::start_all(sets);
while (g_run) std::this_thread::sleep_for(std::chrono::milliseconds(200));
PipelineBuilder::stop_all(sets);    // 正序：源头先停
sets.clear();
MemManager::getInstance().FreeMem();
return 0;
```

信号处理函数只写 `volatile sig_atomic_t g_run = 0`（**异步信号安全**：不加锁、不打日志、不分配内存）。停止顺序与启动相反（终点先起、源头先停），已由日志实测：启动 `print0 → rtsp0 → vi0`，停止 `vi0 → rtsp0 → print0`。

**面试怎么讲**：*"死循环让后面的清理代码成了不可达代码；我用 `sig_atomic_t` + 轮询替代，并把信号注册放在启动之前。"* 延伸：为什么信号处理函数里不能 `printf`/`malloc`/加锁。

---

## 2.9 B9 · 配置值与素材真实参数不符（T3 定稿时发现）

**现象（两种，都不会崩）**
1. 播放端**加速/抖动**：画面像被按 1.25 倍速播放；
2. 小分辨率素材**花屏**：画面被拉伸/裁切后错位。

**位置**：`config/node.json`（ch1~ch3 的 `vi`/`push` 段）+ `module_push`（PTS 推算）+ `ffmpeg_capture.cpp::transfer_frame()`（不缩放）。

**根因（两个独立机制）**
1. `PushNode` 用 `dts/pts = 1000000 / fps` **递增推算**时间戳。素材实测 `23.976fps`（`ffprobe`：1024×576，8888s / 213098 帧），配置写 `30` ⇒ 每个时间戳比真实采集节奏**快 20%** ⇒ 播放端按声明节奏播放就表现为加速。
2. `FfmpegCapture::transfer_frame()` **不做缩放**（`vi.width/height` 只是声明），素材 `1024×576` 而配置写 `1280×720` ⇒ 推流声明的尺寸与实际帧数据不符 ⇒ 花屏。

**修复**：配置按 `ffprobe` 实测值定稿（`1024×576` / `fps=24`），并把「与 ffprobe 交叉校验」写成 T3 脚本的一条断言（`run_t3_node_json.sh` E 段），素材缺失时该段 SKIP 而不是失败。

**面试怎么讲**：*"这类问题不会崩，只会'看起来不对'——所以配置的正确性也要被测试断言。我用 ffprobe 的实测值去断言配置，素材缺失时降级为 SKIP。"* 延伸：用"帧序号×固定步长"推时间戳的前提是**配置 fps 等于真实采集节奏**；根治要靠文件循环 + 缩放适配（T7b）与按源帧率取 PTS。

---

## 2.10 B10 · `FrameBuffer` 所有权声明与实现相反：每次 `MemInit`/`FreeMem` 漏 12.44 MB（P0-9）

**现象**：进程**正常启停**——`FreeMem()` 打印"完成"、退出码 0、无段错误、无报错——但内存整块沉淀。4 路 1920×1080 默认池（32 块）一次起停就是 **199 MB**，反复启停几轮必然 OOM。比 B3 更阴：B3 是"跑着跑着静默堵死"，这个是"每次都漏一点、所有指标都绿"。

**位置**：`src/common/frame_buffer.h::Allocate/Release`、`src/common/MemManager/MemManager.cpp::MemInit/FreeMem`。

**根因（三层）**

1. **所有权声明与实现相反**（主因）。`FrameBuffer` 顶部注释写「仅作为 MediaBlock 的视图，**不拥有内存，不负责释放**」，而 `Allocate()` 的实现是 `new (std::nothrow) uint8_t[capacity]` —— 它**真的**分配了堆内存。`FreeMem()` 的作者按注释办事，只 `delete _memData`（`MemMeta`），那块 6.22 MB 从此无人认领。
2. **"绑自己的块"把所有权说了两遍**。`MemInit()` 在 `Allocate()` 之后又跟一句 `BindMemory(frame->data[0], ...)`，而 `BindMemory()` 的语义是"绑定外部内存的视图"。两个接口语义重叠 → 谁都不敢在释放路径上 `delete[]`，因为"看起来这是外部内存"。
3. **附带泄漏**：`new MemBlock(_memMeta)` 后未使用（`MemPool::addBuffer()` 内部自己 `new`），`MemMeta` 无析构 → `MemSlot<T>` 每块漏 2 个（32 B/个）。

**修复**

```cpp
struct FrameBuffer {
  uint8_t *data[3];
  uint8_t *owned_mem = nullptr;  // Allocate() 分配的基址；BindMemory() 的视图恒为 nullptr
  void    *native    = nullptr;  // 平台句柄（MPP MppBuffer），仅视图，不拥有
  void Release() {
    if (owned_mem) { delete[] owned_mem; owned_mem = nullptr; }
    data[0] = data[1] = data[2] = nullptr;
    native = nullptr;
  }
};
// MemInit：只调 Allocate()，失败即 delete frame + continue；不再补 BindMemory()（视图接口只用于外部内存）
// FreeMem：frame->Release() → delete frame，再删 NodeProfiler / MemMeta / MemBlock
```

**后续（同日，P0-11 复查时收口）**：上面的 `Release()` 还是"靠调用方记得调"。复查 `MemMeta::clear()` 时发现更省心的写法是让**析构**负责——

```cpp
struct FrameBuffer {
  FrameBuffer() = default;
  FrameBuffer(const FrameBuffer &) = delete;             // 拷一份 = 两份 owned_mem = 双释放
  FrameBuffer &operator=(const FrameBuffer &) = delete;
  ~FrameBuffer() { Release(); }                          // RAII：delete 即归还
};
// 于是 MemMeta 里的 slot_free<FrameBuffer*> 特化可以删掉，主模板 delete 一句就够
```

这条改动**必须连拷贝一起禁**：加了析构却没有禁拷贝，等于把原来"隐式拷贝 → 泄漏"升级成"隐式拷贝 → 必崩"。ASAN 实测（`/tmp/fb_raii_copy_probe`）刚好抓到这条链：

```
ERROR: AddressSanitizer: attempting double-free on 0x007f85900100
  #1 FrameBuffer::Release()        frame_buffer.h
  #2 FrameBuffer::~FrameBuffer()
  #3 main                          ← 拷贝体出作用域时二次 delete[]
freed by thread T0 here:
  #2 FrameBuffer::~FrameBuffer()
  #3 main                          ← 原对象 delete 时已释放
```

栈上的视图（`ffmpeg_decoder.cpp:62` 那种 `FrameBuffer fb;` + `BindMemory()`）不受影响：`owned_mem == nullptr`，析构是 no-op（ASAN 实测外部缓冲出作用域后仍可写）。详见 TESTLOG §5.15。

**为什么难发现（两个"指标陷阱"，这段最值钱）**

1. **"RSS 涨了才叫泄漏"不成立**：`new[]` 的页不写就不进 RSS。首版探针 6 轮 `VmRSS` 全平在 2364 kB，看着像"没漏"。
2. **换了 `hblkhd` 还会被骗第二次**：改看 `mallinfo2().hblkhd`（mmap 在用字节）后，第一轮 +12,443,648 B 很清楚——但**第二轮 init 显示 0**。原因是 glibc 在 free 掉大 mmap 块后会把 `mmap_threshold` 抬到该块尺寸，后续同尺寸分配改走 **brk 主堆**，于是 mmap 字节数不再增长。
3. 正确口径是 **`uordblks + hblkhd`（在用堆总量）**：未修时每轮净 +12.44 MB 且 free 后一分不还；修复后 init 12.52 MB → free 回落 82 kB、6 轮零累积（残余 128 B/轮 = `MemSlot`，属 P0-11）。
4. 方法论：这类 bug 的证据只能来自**能失败的测量**——先让探针在旧代码上稳定复现增长曲线，再改代码看它归零；"改完是平的"本身不构成证明。

**面试怎么讲**：*"这不是内存'漏'，是**所有权没说清**：结构体注释写着'不拥有内存'，它的 `Allocate()` 却在 `new[]`；初始化时又用'绑定外部内存'的接口绑了自己的块，等于把所有权声明了两遍，释放路径谁都不敢删。我改成 `owned_mem` 显式记基址 + `Release()` 显式释放，并把 `FreeMem()` 补成帧 / profiler / meta / block 全释放。验证上也踩过两个坑：RSS 不反映未触碰的 malloc 页，glibc 的动态 mmap 阈值会让 `hblkhd` 在第二轮假性归零——所以要用 `uordblks + hblkhd` 的在用堆总量，并且先在旧代码上复现出增长。"*

---

## 2.11 B11 · 类型擦除擦掉了「销毁」：`MemMeta` 槽位只建不销 + 节点自建槽位漏收（P0-11）

**现象**：P0-9 修完（B10）后，`MemInit(2)+FreeMem()` 每轮仍残留 **128 B**（2 块 × 2 个槽位），曲线是 `82208 → 82336 → 82464 …` 每轮稳定 +128 B；更隐蔽的一层是 `VpssNode::ensure_dst_frame()` 按块懒创建的输出帧挂在 `vpss_out` 槽位上，**整帧 6.22 MB/块**永远不会被回收——只是因为 `config/node.json` 里 vpss 是 `enable:false`，实测路径不触发，所以"看起来没问题"。

**位置**：`src/common/MemManager/MemMeta.h::MemSlot/MemMeta::set_ptr/data`、`src/common/MemManager/MemManager.cpp::FreeMem`、`src/pipeline/module_vpss/module_vpss.cpp::ensure_dst_frame`。

**根因原理（关键在"擦除擦过了头"）**

1. `MemMeta` 里存的是 `unordered_map<string, void*> data_map_`，槽位对象是 `new MemSlot<T>(ptr)` —— **容器这一层确实做到了类型无关**（谁都能挂、`data<T>` 取回），这是设计意图，没问题。
2. 但 `void*` 同时把**销毁**这条路擦掉了：`delete (void*)p` 是 **未定义行为**，标准明确它**不调用析构函数**；而唯一会把槽位里的对象还回去的函数 `MemSlot<T>::freeObj()` 是模板成员，调用点必须知道 `T`，运行期手里只有 `void*` 时**根本调不到**。
3. 后果一：`set_ptr()` 只能写成 `data_map_[name] = new MemSlot<T>(ptr)` —— 同名覆盖时旧槽位指针直接被顶掉，槽位结构体（32 B）+ 里面挂的对象（可能是 6 MB 帧）一起失联。
4. 后果二：`MemMeta` 没有析构、也没有 `clear()`，于是 `FreeMem()` 只能"按名字点名"遍历 `imgMap`（`nv12`）逐个 `Release()`+`delete`。名单是 `MemInit` 自己填的 ⇒ **节点后来挂上去的槽位天然不在名单里**（`vpss_out` 整帧漏收）；容器拿走了唯一能回收对象的指针，却不承担所有权。
5. 后果三（顺带）：`data<T>()` 是 `(MemSlot<T>*)it->second` 的 C 风格硬转，槽位名对应错类型时静默 UB（P1-10）。

**修复**（保留原 `MemSlot<T>` 抽象，只补"销毁通道"）

```cpp
// 1) 让擦除后的指针也能被正确析构
class MemSlotBase { public: virtual ~MemSlotBase() {} };

template <typename T>
class MemSlot : public MemSlotBase {      // setObj/freeObj/getObj/getObjPtr 语义不变
public:
  ~MemSlot() { freeObj(); }               // 槽位死 = 对象一起还回去
  void freeObj() { slot_free(t); t = nullptr; }
};

// 2) FrameBuffer* 要先 Release() 再 delete（否则 owned_mem 的几 MB 又漏回 P0-9）
template <typename T> inline void slot_free(T t) { delete t; }
template <> inline void slot_free<FrameBuffer *>(FrameBuffer *t) {
  if (!t) return; t->Release(); delete t;
}
//    ↑ 这段特化在当日稍晚随 `~FrameBuffer(){Release();}` 一并删除（见 §2.10 后续段），
//      现在主模板 `delete t` 一句就足够 —— 保留在此只为说明"当时为什么要它"

// 3) 容器改存基类指针，补 clear()/析构，set_ptr 覆盖前先释放旧槽位
std::unordered_map<std::string, MemSlotBase *> data_map_;
size_t clear() {  // swap 出 map → 锁外逐个 delete → 虚析构 → freeObj() → slot_free()
  std::unordered_map<std::string, MemSlotBase *> old; { std::lock_guard<std::mutex> lk(mtx_); old.swap(data_map_); }
  size_t n = 0; for (auto &kv : old) { delete kv.second; ++n; } return n;
}
// 4) FreeMem() 统一 _memData->clear()，不再按 imgMap 点名
// 5) data<T>() 用 dynamic_cast 校验类型，类型不符返回空 + 一行日志（同修 P1-10）
```

实测：`MemMeta` 探针 2 个槽位占 12.52 MB → 覆盖同名**不再多留一帧**（只 +128 B 记账）→ 同一指针重复登记**不双删**（保留在用对象）→ `clear() released=2` 回落 78 kB；`MemInit(2)+FreeMem()` 6 轮**恒定 82,080 B**；四路 `testnode` SIGINT 打印 `FreeMem: 释放 50 块 / 100 个槽位`、退出码 0。

**为什么难发现**

1. **前面刚修完一个更大的泄漏，128 B/轮看着像"噪声"**：如果不是刻意把残余量级算出来（2 块 × 2 槽位 × 32 B），很容易当成 allocator bookkeeping 放过。
2. **真正的坑被配置挡住了**：`vpss` 的 `enable:false` 让 6.22 MB/块那一条完全不发作；换句话说"没复现"不是因为修好了，而是因为那条代码没跑。
3. **`void*` 的破坏力在编译期完全安静**：`data_map_[name] = memSlot` 从 `MemSlot<T>*` 隐式转 `void*` 合法、无警告；`delete` 也编译得过（只是 UB）。这类"擦除擦过头"的缺陷只有把释放路径完整走一遍才暴露。
4. **`FreeMem()` 的"点名"写法看着很负责**：它确实逐个 `Release()`+`delete` 了，只是名单之外的东西它一无所知——按名单回收永远只是"已知集合"的回收。

**面试怎么讲**：*"我们那个数据池容器用 `void*` 做类型擦除，挂什么东西都行，看着很灵活。但我后来发现它把销毁那条路也擦掉了：`delete` 一个 `void*` 是 UB 而且不调析构，唯一会释放对象的 `freeObj()` 是模板成员，运行期没有 `T` 就调不到。结果槽位只能建不能销——同名覆盖就漏 32 B，节点自己挂上去的 6 MB 输出帧干脆整块漏，因为释放路径只能按初始化的名单点名。修法是给槽位补一个带虚析构的基类、容器改存基类指针并加 `clear()`，`delete` 时通过虚析构触发 `freeObj()`；`FrameBuffer*` 单独走先 `Release()` 再 `delete`。经验是：**类型擦除本身不难，难的是擦掉类型之后还得留下一条能正确销毁的通道**——虚函数或存一份删除器，二选一，别只留 `void*`。另外验证要算到字节级，128 B/轮也是漏。"*

---

## 2.12 B12 · 崩溃报告有了，core 却一个都没有（信号 handler 内的屏蔽语义）

**现象**：装上 `crash_handler` 后触发 SIGSEGV：报告 `.log` 正常写出、退出码 `139`、终端甚至没有 `(core dumped)`；`ulimit -c` 是 `unlimited`、`/proc/sys/kernel/core_pattern` 是 `core`、`PR_SET_DUMPABLE` 也在 handler 里设过 —— **但 `ls core*` 是空的**。

**位置**：`src/common/crash/crash_handler.cpp` — `OnFatalSignal()` 里「报告写完 → 重抛信号 → 产生 core」那段（`SYS_tgkill` 调用前一行）。

**根因原理（Linux 信号递送语义）**：
1. 内核递送信号、调用 handler 时，除非 `sigaction` 带了 `SA_NODEFER`，**会把"正在处理的这个信号"自动加入该线程的阻塞信号集**，handler 返回时才恢复。
2. 因此在 handler 里 `tgkill(getpid(), gettid(), SIGSEGV)` 并不会立刻杀死进程 —— 它只是把该信号放进该线程的 **pending** 集（blocked ∧ pending）。
3. 紧接着执行 `_exit(128 + sig)`：进程**正常退出**，pending 信号随线程销毁一起被丢弃 → 内核根本没有走到「按 `core_pattern` 写 core」的 `do_coredump()` 路径。

> 一句话：**信号"被处理过"不等于"递送完成"**。要自己再触发一次默认动作，必须先解除屏蔽。

**修复**：重抛前显式解除该信号屏蔽：

```cpp
sigset_t one; sigemptyset(&one); sigaddset(&one, sig);
sigprocmask(SIG_UNBLOCK, &one, NULL);          // ← 缺这一行就没有 core
syscall(SYS_tgkill, getpid(), gettid(), sig);  // SA_RESETHAND 已恢复 SIG_DFL
// 正常情况下内核在 tgkill 返回用户态前就终止进程，这里走不到
_exit(128 + sig);                              // 仅兜底 tgkill 失败
```

实测对比（同一探针、同一 `ulimit -c unlimited`）：

| | `ls core*` | 终端 |
| --- | --- | --- |
| 修复前 | 空 | 无 `(core dumped)` |
| 修复后 | `core.75255`（589,824 B） | `bash: ... Segmentation fault (core dumped)` |

**为什么难发现**
- 三个"经典嫌疑"（`RLIMIT_CORE=0`、`core_pattern` 是相对路径、`dumpable=0`）**都排查过且都正常**，很容易下结论「内核不让写」。
- 失败是**静默**的：报告成功、退出码正确、进程确实死了 —— 只有"core 文件不存在"这一个阴性证据，容易归咎于环境。
- 该规则在 `man 7 signal`（"the signal being delivered is added to the mask"）和内核 `signal.c` 里，但**不在 `sigaction(2)` 的 flags 说明里**，只看 API 文档读不出来。
- 顺带解释了一个常见困惑：`SA_RESETHAND` 只重置 **disposition**（处置函数），**不动 signal mask** —— 两件事在 `sigaction` 结构里相邻，语义完全不同。

**面试怎么讲**：*"我要在信号 handler 里重抛信号产生 core，结果报告有、core 没有 —— 因为 handler 执行期间内核会屏蔽当前信号，`tgkill` 只是挂 pending，被我随后的 `_exit` 丢掉了。修法是先 `sigprocmask(SIG_UNBLOCK)` 再 `tgkill`。"*
可延伸：`pending` vs `blocked` 的区别、`SA_NODEFER` 的用途（handler 内允许同信号嵌套）、多线程下必须 `tgkill` 到**崩溃线程**（`gettid()`）而不是 `kill(getpid())`，否则 core 的 `NT_PRSTATUS` 记录的是别的线程。

---

## 2.13 B13 · 栈帧地址换算成 `?? ??:0`（`backtrace_symbols` 的偏移语义）

**现象**：`symbolize_report.sh` 对 `crash_handler` 自身那一帧能解析出 `crash_handler.cpp:297`，但对 `crash_in_worker` / `main` 全部输出 `?? ??:0` —— 地址明明是有效地址、二进制也没被换过。

**位置**：`scripts/coredump/symbolize_report.sh` 的帧解析循环。

**根因**：`backtrace_symbols()` 输出有两种形态，**偏移的参照点不同**：

| 输出形态 | 偏移的含义 | 送 `addr2line` 前要做的事 |
| --- | --- | --- |
| `模块(符号+0x24)` | **符号内**偏移 | 先查符号 vaddr，`vaddr + 0x24` |
| `模块(+0x3618)` | **模块内**偏移（相对加载基址） | 直接可用（PIE 下 = 文件 vaddr） |

原脚本一律 `addr2line 0x<偏移>`，于是：
- 无符号那一帧（`+0x3618`）恰好对了 → 误以为"脚本没问题"；
- 有符号那几帧（`+0x24`）把"符号起点之后 0x24"当成"文件偏移 0x24" → 落在 header/空洞里 → `?? ??:0`。

**修复**：有符号名时用 `nm`（先 `-D`，再退回 `.symtab`）查该符号的 vaddr，加上偏移再送 `addr2line`：

```bash
sym_vaddr="$(nm -D --defined-only "$mod" | awk -v s="$sym" '$3 == s {print $1; exit}')"
[ -n "$sym_vaddr" ] || sym_vaddr="$(nm --defined-only "$mod" | awk -v s="$sym" '$3 == s {print $1; exit}')"
target="$(printf '0x%x' "$(( 16#$sym_vaddr + 16#$off ))")"   # 查不到就退回 0x$off
```

修复后：`crash_in_worker(int, Frame*) /tmp/evs_crash_probe.cpp:17`、`main …:38`。

**另一个同源坑（gdb 侧）**：`gdb exe core -ex "set solib-search-path ..."` 里 core 在**所有 `-ex` 之前**就被读进来，于是 14 个 `.so` 全部 `Could not load shared library symbols`；同时 `solib-search-path` 里的**相对路径**会被 gdb 再按 cwd 拼一次。修法：用绝对路径 + `-ex "file $EXE" -ex "core-file $CORE"` 显式加载，`missing=0`。

**面试怎么讲**：*"符号化失败的根因是偏移的参照点：`模块(符号+0x24)` 是符号内偏移，直接用会落到文件头变成 `??`；要先 `nm` 查符号地址再加。"* 可延伸：PIE/ASLR 下 `dladdr` 的 `dli_fbase` 与文件 vaddr 的关系、`-rdynamic` 只影响 `.dynsym` 不影响 DWARF、以及"为什么必须保存崩溃当时那份二进制"。

---

## 2.14 B14 · 跳过某个进程后脚本卡 25 s 再「自杀」：`kill -0 0` / `kill -KILL 0` 是进程组，不是空操作

- **现象**（2026-11-15，`scripts/run/run-all.sh`）：拿只有 `evs_comm` 的构建树跑 `bash scripts/run/run-all.sh /tmp/evs-comm-only`，脚本正确跳过 media / upgrade、comm 正常起来；按 Ctrl+C 后**卡住 25 s**，随后打印 `[run-all] 警告: media 25s 内未退出 → SIGKILL`，整条命令 `RC=137`，输出停在「收到退出信号」之后什么都没有 —— 看起来像 media 卡死，实际那一刻根本没有 media 进程。
- **位置**：`scripts/run/run-all.sh` 的 `wait_exit()`（收尾时按槽位逐个等待）。槽位用 `PIDS=(0 0 0)` 初始化，没起来的进程 pid 仍是 **0**，`wait_exit 0` 照样执行了 `kill -0 0` → `kill -KILL 0`。
- **根因原理**：POSIX `kill(2)` 对 `pid` 的取值有特殊语义，`0` 不是「无效 pid」：

  | 写法 | 真实含义 |
  | --- | --- |
  | `kill -0 0` | 给**当前进程组**发信号 0（只做存在/权限检查，不真发信号）→ 本组里总有脚本自己、`timeout`、shell → **永远返回成功** |
  | `kill -KILL 0` | 给**当前进程组**发 SIGKILL → 脚本自己 + 外层 `timeout` 一起死 → 上层看到 **137**（128+9） |
  | `kill 0` / `kill -9 0` | 同上（广播到进程组） |
  | `kill -1` | 广播到「所有有权限的进程」（更危险，禁止在脚本里出现） |
  | `wait 0` | 等价于「等任意一个子进程」，不是「等 pid 0」 |

  所以「用 0 当无效 pid 哨兵」在 `kill` 家族面前是危险的：检查永远通过 → 等待循环跑满超时 → 超时兜底那一刀正好砍在自己身上。
- **修复**：
  1. `wait_exit()` 入口判 `pid <= 0` → `RUNNING[i]=0; return 0`（代码里写明「`kill -0 0` 是当前进程组，会误杀自己」）；
  2. `stop_one()` 本来就靠 `RUNNING[i]` 守卫，未启动的槽位不发信号；
  3. 同一轮实测暴露的第二个坑：配置路径原本是 `../config/*.json`（相对**构建目录**），换到临时构建树 `/tmp/evs-comm-only` 就指向不存在的位置 → comm 被误判「配置不存在」而跳过。改成 `$ROOT/config/*.json` 绝对路径（cwd 仍是构建目录，媒体素材的相对路径语义不变），并允许第一个参数是绝对构建目录。
- **验证**：`bash -n` rc=0；`run-all.sh /tmp/evs-comm-only`（`cmake -S . -B /tmp/evs-comm-only -DEVS_PROCESS=comm`，树里只有 `evs_comm`）→ 跳过 media/upgrade、起 comm、SIGINT 后 `comm 已停止（rc=0）` + `全部结束（exit=0）`、`pgrep` 无残留；`run-all.sh out` 三进程仍全起（media `实测=23.94fps` + `FreeMem: 释放 50 块`）、三个 rc=0、无残留；`run-all.sh /tmp/no-such-build` → `构建目录不存在` rc=1。详见 TESTLOG §5.27。
- **为什么难发现**：
  1. 只有「某个进程没编」时才走到这段，全编的常规 `make run-all` 永远不进，`PIDS[i]=0` 是隐形的；
  2. 症状是「慢 + 137」，`timeout` 自己的合法返回码恰好也是 124/137，天然掩盖「脚本把自己杀了」这条线索；
  3. 要同时怀疑两件事才会定位：`kill(0)` 的进程组语义 + `PIDS` 用 0 初始化。
- **面试怎么讲**：讲成「哨兵值不能和 API 的特殊值撞车 —— 0 在 `kill(2)` 里是『当前进程组』，不是『空』；清理路径里 `kill 0` / `kill -1` 都是广播，必须先用 `>0` 或 `RUNNING` 标志守卫」，再引申「为什么脚本里的进程管理要用显式状态表，而不是靠 pid 变量默认值」。

## 2.15 B15 · C++ 里裸 include FFmpeg 的 C 头：编译零错误，链接时 av 符号全成 `_Z…`

- **现象**（2026-11-30，新增录像节点）：`make media` 编译全部通过（`mp4_muxer.cpp` 0 warning），到 `Linking CXX executable ../../../bin/evs_media` 时报 **17 条** `undefined reference to 'avformat_alloc_output_context2(AVFormatContext**, AVOutputFormat const*, char const*, char const*)' / 'av_new_packet(AVPacket*, int)' / 'av_dict_free(AVDictionary**)' …`。同一台机器上 `libcapture.so` / `libencoder.so` 早已在用 FFmpeg，唯独新加的 `libpipeline_api.so` 链接出问题。
- **位置**：`src/pipeline/module_record/mp4_muxer.cpp` 文件头的三条 include（`libavcodec/avcodec.h` / `libavformat/avformat.h` / `libavutil/mathematics.h`）。
- **根因原理**：
  1. C++ 里**函数名默认按 C++ 规则 mangle**（`avformat_free_context` → `_Z21avformat_free_contextP15AVFormatContext`），C 库里导出的是**未 mangle 的 C 符号**；`extern "C"` 的唯一作用就是关掉这层 mangle，让 C++ 声明与 C 定义对上。
  2. 上游 FFmpeg 头文件本身带 `#ifdef __cplusplus extern "C" {`，所以正常情况下裸 include 也没事。但本仓库 `install/rk3588/include` 的这套头**被剥掉了 `extern` 段**（`grep -c extern install/rk3588/include/libavformat/avformat.h` = **0**）——于是「裸 include」等于「按 C++ 链接」，而库是 C ABI。
  3. 错误为什么**只在链接 exe 时**才炸：`libpipeline_api.so` 允许带未定义符号（链接共享库默认 `--allow-shlib-undefined`）；等到链接 `evs_media`（可执行文件默认**不允许**输入 DSO 有未解析符号）时，ld 才去解析这些 `_Z…av*`，C 库里当然找不到。
  4. 定位判据：`nm -D out/lib/libpipeline_api.so | grep av` 全是 **C++ mangle** 的 `U _Z…`（对照 `libcapture.so` 是 `U avcodec_open2@LIBAVCODEC_59`），且 `ldd -r` 报 `undefined symbol: _Z21avformat_free_context…` —— 一眼就能区分「没链接库」和「链接了但名字不对」。
- **修复**：按工程既有约定（`src/platform/capture/ffmpeg_source/ffmpeg_capture.h`、`decoder/ffmpeg_decoder.h`、`encoder/ffmpeg_encoder.h` 都是这个写法）把 av 头包进 `extern "C" { … }`，并留注释说明为什么不能裸 include。CMake 侧**不需要**改（`FindFFMPEG.cmake` 的 `PRIVATE` 链接是对的：`libpipeline_api.so` 的 `DT_NEEDED` 已含 `libavformat/libavcodec/libavutil/libswscale/libswresample`）。
- **验证**：修前 `nm -D out/lib/libpipeline_api.so | grep -c av_` 中 C 符号 = 0、`ldd -r` 17 条 undefined；修后 `[ 70%] Building … mp4_muxer.cpp.o` → `[100%] Built target evs_media` rc=0；冒烟录出 5 段 `hevc 1024x576` MP4、`ffprobe` 可读、`ffmpeg -f null` 无解码错误（TESTLOG §5.28）。
- **为什么难发现**：
  1. 编译阶段完全正常（声明都存在，只是链接属性不同），报错出现在最后一个 target 的链接步骤，`make -j8` 下还容易被上面的构建噪音淹没；
  2. 报错文本只有函数名（`undefined reference to avformat_alloc_output_context2`），**看起来像「库没链上」**，第一反应会去查 `target_link_libraries` / `LD_LIBRARY_PATH`，而实际库链了、`DT_NEEDED` 也在；
  3. 同一仓库里别的模块用 FFmpeg 一切正常，强化了「链接配置没问题」的错觉 —— 差别只在**它们是先被包在 `extern "C"` 里**；
  4. 真正区分点是 `nm` 出来的**符号形态**（`_Z…` vs `av…@LIBAVCODEC_59`），不看符号表很难想到 mangle。
- **面试怎么讲**：讲成「C++ 调 C 库必须保证 **declaration 的 language linkage** 与库的 ABI 一致；`undefined reference` 先看 `nm` 的符号是 C 还是 C++ mangle，再决定是补 `extern "C"` 还是补 `-l`」，并引申「为什么共享库链接时不报错、链接可执行文件时才报（`--allow-shlib-undefined` 的默认差异）」和「vendor 提供的头文件不可假定与上游一致，要按工程封装层统一 include」。

## 2.16 B16 · 录像「落盘成功」≠「产物可用」：`es` 段缺参数集 + `0 帧`段留空文件

- **现象**（2026-11-30，`record` 节点新增 `format` 后自查）：两个方向都能构造 —— ①`format=es` 时如果某个 IDR 先到、参数集还没到过（例如上游只发 IDR、或进程刚起），会落下一个 `xxd` 看着像 H.265、`ffmpeg -f hevc` 却解不开的段；②刚开段就收到 SIGINT（`frames_ == 0`），产物是 0 字节 `.h265/.nv12` 或空 mp4，外加 `"frames": 0` 的 sidecar。
- **位置**：`src/pipeline/module_record/module_record.cpp` —— `open_segment()` 的 es 分支（`:629-644`）、`close_segment()` 的 fmp4 分支（`:891-915`）与 es/nv12 分支（`:916-966`）、参数集缓存（`OnEncodedPacket()` 里的 `vps_/sps_/pps_`）。
- **根因原理**：
  1. 分段录像有**两层**判据：文件系统层（字节是否落盘、是否原子可见）与**格式层**（这一段能不能独立解码）。原实现只守了前者 —— `fsync`/`rename` 失败才回退，而 `frames_ == 0` 和「参数集缺失」都被当成正常收口。
  2. `es`（Annex-B 裸流）没有容器头，参数集只能流内自带，所以「段首可解」的充要条件是「段首是 IDR **且** 参数集已缓存」。段首补参数集的代码只解决后半句，前半句（缓存里到底有没有）没人校验。
  3. `0 帧`段更隐蔽：`fsync` + 原子 `rename` 保证的是「读者不会看到半个文件」，**不保证文件里有内容** —— 「原子收口」这个正确性属性被误当成了「产物有效」。
  4. 后果比「没录」更重：下游按「有文件就是有录像」回放，拿到 0 帧/不可解文件，而日志里**没有任何一行是错误**，属于静默错误。
- **修复**：①`open_segment()` 的 es 分支先查 `!sps_.empty() && !pps_.empty() && (!hevc || !vps_.empty())`，不齐 `return false` 等下一帧，只告警一次（`warned_no_param_sets_`）；`fmp4` 不重复这层，`Mp4Muxer::open()` 自己校验 extradata。②`close_segment(true)` 里 `commit && frames_ == 0` 降级成 abort：fmp4 走 `abort_and_remove()`，es/nv12 走 `close + unlink`，且不写 sidecar、不计 `segments_`。
- **验证**：`vi → record(es)`（无 push、块上没编码包）只告警一次、不产文件、不崩；`push.enable=false` + `es` 两段都以 `00 00 00 01 40 01`（VPS）开头、各自 `ffmpeg -f hevc` 独立解码成功（TESTLOG §5.31 T6/T7）。
- **为什么难发现**：①正向链路（摄像头 + push 正常）永远走不到这两个分支，只有「刚起就停」「上游缺包」才触发；②`rename` 成功 + 日志「录像分段完成」会让人认为一切正常；③`es` 段首用 `xxd` 看确实是形如 `00 00 00 01 40 01 …` 的 NAL，肉眼像对的，只有真解码才暴露。
- **面试怎么讲**：讲成「**生产者对产物可用性负责**：文件系统的原子性只解决并发可见性，格式合法性必须由写文件的人自己守」。再引申两条通用判据：「提交前校验最小充分条件（参数集 / 帧数 / 字节数）」和「负向测试优先 —— 先证明不该产出的东西没产出，比证明能产出更早暴露判据缺失」。

## 2.17 B17 · 磁盘不足时 4 s 刷 93 行日志：重试节奏被绑在帧上

- **现象**（2026-11-30，`record` 新增 `nv12` 后自查）：`min_free_mb` 配成远大于剩余空间（`99999999`），跑 4 s 日志里出现 **93 行**一字不差的「磁盘剩余空间低于 min_free_mb…，暂停录像」，同时每帧一次 `statvfs` + `opendir`（`ListRecordings`）—— 1080p30 就是约 30 次/s；4 路并发则是 120 次/s，而且发生在磁盘本来就紧的时候。
- **位置**：`module_record.cpp`：`run()` 每帧调 `prepare_segment()` → `prepare_segment()`（`:590-612`）→ `EnsureDir()` / `disk_has_room()`（`:1046-1066`）。
- **根因原理**：失败处理写在「逐帧」的调用点上，于是**重试周期 = 帧周期**。这不只是「日志没限频」，而是「重试没有独立的时间基准」：帧驱动的重试，开销与日志量都随帧率线性增长。日志刷屏只是表象，真正的问题是**在资源紧张时放大 IO**（`statvfs` 要读文件系统元数据，`opendir` 要读目录）。
- **修复**：`prepare_segment()` 入口加时间窗 —— `kIoRetryMs = 5000`（`:30`），失败时置 `io_retry_after_ms_ = now + kIoRetryMs`（`:601` / `:610`），窗内直接 `return false`，不 `statvfs`、不打日志；日志注明「5s 内不再重试」。实测同一场景从 **93 行降到 1 行**，恢复延迟上界仍是 5 s。
  为什么不用「连续失败 N 次就停」：计数器方案的恢复延迟随帧率漂移（24fps 与 5fps 差 5 倍），且「失败一次」的代价只是少录一帧，不需要用 N 判定「真的坏了」——那是错误分类（可重试/不可重试）问题，不是限频问题。
- **为什么难发现**：①功能看起来完全正常（录像确实停了、目录确实没建），只有日志量与系统调用量异常；②单帧看只是「一行日志」，要跑起来数行数才看得出是「帧率 × 时间」；③第一反应容易去「给日志加限频」—— 那只是把症状藏起来，`statvfs` 照样每帧跑。
- **面试怎么讲**：「**重试的节奏必须独立于数据率**：给失败路径一个时间基准（退避窗口），才能同时钉住单次开销与恢复延迟；用计数器，恢复延迟会随帧率漂移。」再补一句「限频日志 ≠ 限频工作 —— 这是两个不同的修复对象」。

## 2.18 B18 · `std::sort` 不稳定 + 秒级 `mtime`：保留策略删错段

- **现象**（2026-11-30）：`segment_seconds=1` + `max_files=2` 跑出 12 段，删除顺序在多次运行间不一致；极端情况下先删掉**刚写完**的段、留下更旧的段（按 `ls -lt` 肉眼可验证）。
- **位置**：`module_record.cpp`：比较器 `ByMtimeAsc()`（`:240-247`）+ 三个使用点 —— `apply_retention()`（`:1013`）、`disk_has_room()` 的删旧段循环（`:1058`）。
- **根因原理**：`std::sort` **不保证等价元素相对顺序**；比较器只比 `mtime`，而 `mtime` 是**秒级**，`segment_seconds=1` 时同一秒天然有多段 → 比较器没有构成「全序」。等价类的顺序由算法内部实现（introsort 的划分/插入）与输入顺序共同决定，于是「按时间最旧」这个语义**在实现上根本没被表达**。而 `max_files` / 天数 / 磁盘水位的删除都依赖「第一个 = 最旧」这个假设。
- **修复**：比较器补兜底键 —— `mtime` 相同则比 `path`（`ch0_YYYYmmdd_HHMMSS_001` 的字典序等于时间序），得到严格弱序下的**全序**；删除顺序确定且与真实时间一致。
- **验证**：`max_files=2` + `segment_seconds=1` 跑 12 段，删除顺序严格最旧优先、`.json` 与视频成对删除、无孤儿（TESTLOG §5.31 T3）。
- **为什么难发现**：①单次运行「看起来合理」（确实删了、确实剩 2 个），只有跑多次或刻意造同秒多段才暴露；②`std::sort` 的行为随元素数量与 libstdc++ 版本变化，属于「偶发不可复现」；③`stable_sort` 能缓解但**不修复** —— 它保的是输入顺序，而输入来自 `readdir`（本来无序），换个文件系统又乱。
- **面试怎么讲**：「排序 + 按位置删」必须先问「比较器是不是全序」；等价元素不唯一时补一个确定性兜底键（时间戳 → 文件名/ID），比换 `stable_sort` 更正确，因为它让**语义**可验证而不是依赖实现细节。

## 2.19 B19 · 启动期连不上 broker → 通道永久 `error`，进程却报「运行中」（2026-11-30）

- **现象**：先起 `evs_comm`、后起 broker（或 broker 被单独重启后 comm 先被拉起）时，日志只有一条
  `部分通道启动失败: 连接 broker 127.0.0.1:1883 失败: Connection refused`，随后是
  `运行中（Ctrl+C 退出）`；broker 起来 3 s、30 s、10 min 后**都不会自己连上**，MQTTX 与外部命令全不通，
  只有重启进程才恢复。进程看着「活着」，实际是**僵死**。
- **位置**：`src/comm/comm_base.cpp:61-96`（`Start()`）、`src/comm/mqtt_comm.cpp:258-294`（`ReceiveLoop()`），
  以及把这件事说反的两处注释 —— `src/main/comm/main_comm.cpp:18-19`（旧文「重连由 MqttComm 内部负责」）、
  `scripts/deploy/evs-comm.service:18`（旧文「broker 未起时只告警并继续，所以不需要硬依赖」）。
- **根因原理**：`CommBase::Start()` 里 `DoStart()` 失败 → `SetLastError` + `SetState(kError)` + `return false`，
  **`rx_thread_` 根本没创建**；而唯一的自愈逻辑 `MqttComm::ReceiveLoop()` 里那段
  `MOSQ_ERR_NO_CONN / MOSQ_ERR_CONN_LOST → mosquitto_reconnect` 是在**这条线程里**跑的。
  于是「启动期失败」这条路径上，**没有执行者**——不是重连逻辑写错了，是它没机会被调度。
  第二层原因是**状态机缺边**：`kError` 在库内是终态（只有调用方再 `Start()` 才会离开），
  而进程主循环只做 `nanosleep` + 等信号，没有任何人观察 `state()`。systemd 的 `Restart=always`
  也救不了它：进程没退出，systemd 认为一切正常。
- **修复**（策略放进程层，库契约不动）：
  1. `main_comm.cpp` 主循环每 200 ms 遍历 `mgr.names()`，对 `state()==kError && !running()` 的通道
     按 `reconnect_delay_ms` 起步做**指数退避** `Start()`（1→2→4→…→**30 s 封顶**），成功即删记录、
     退避复位；日志给「第 N 次尝试 / 多久后重试 / 上次错误」。
  2. broker 侧**先起**：新增 `scripts/deploy/evs-broker.service`（`Restart=always`、`Before=` 三个业务
     unit），`evs.target` 用 `Wants=` 把它拉进同一次事务；`evs-comm.service` 用
     `After=/Wants=evs-broker.service`（**软依赖**，broker 停掉不连坐）。
  3. 开发态 `make run-broker` / `run-all` 第一步起 broker（端口就绪轮询，已有 broker 则复用）。
  实测：broker 在第 9 s 拉起 → 第 4 次尝试（t≈15 s）`状态 通道=cmd → running` + `重连成功`（TESTLOG §5.33）。
  4. 顺手把**运行期**掉线重连也统一成指数退避：`MqttComm::ReceiveLoop()` 原来是固定
     `reconnect_delay_ms`（默认 1 s、完全静默），broker 长挂时等于每秒一次无谓 connect；改成
     ×2 增长、封顶 `min(max(base×8, 5 s), 30 s)`，重连成功重订阅并 `ClearLastError()`，失败原因写进
     `last_error()`。注意 `mosquitto_reconnect_delay_set()` **不管**这条路径 —— 它只对 libmosquitto 自己的
     `loop_forever/loop_start` 自动重连生效，这里是手写 `mosquitto_reconnect()`。
     实测：连上后 `pkill mosquitto`（t=4）→ t=9 重新起 broker → t=15 外部发消息仍能收到 `size=20`。
- **为什么难发现**：①进程不退出、不打错误风暴，只有一行启动告警，之后彻底沉默（与 B17 相反：那边刷屏，
  这边**不吭声**）；②`Restart=always` 给人一种「有兜底」的错觉，但它只处理**退出**，不处理**僵死**；
  ③三处注释都写着「重连由库负责 / 不需要依赖 broker」，读文档会被直接带偏；
  ④`Start()` 返回 `false` 是**正确的契约**（T6 断言依赖它），所以问题不在库，而在「调用方没人接这个 false」。
- **面试怎么讲**：「重连逻辑写在接收线程里，而接收线程只在连上之后才存在 —— 这是个典型的
  **自举依赖**（bootstrap dependency）。凡是『只有成功之后才启动的那个组件里才有的自愈』，
  都要问一句：失败期谁负责？我们的修法是把重试放在**进程层**（库保持 `Start()` 的失败语义），
  systemd 侧用 `Wants=` + `Before=` 表达顺序（**不用 `Requires=`**，否则 broker 一停就把通信连坐停掉），
  两条腿互补：顺序保证减少失败概率，退避重试保证失败可恢复。」

## 2.20 B20 · `evs_comm` 启动就碰 MPP：库边界按目录划，依赖就漏到无关进程（2026-11-30）

**现象**：`evs_comm`（MQTT 客户端，只链 `common_api` + `comm_api`）和 `evs_upgrade`（OTA 代理）启动时，
日志最前面多一行 `mpp[64446]: mpp_platform: client 12 driver is not ready!`。功能完全正常，
`evs_comm` 照常连 broker、`evs_upgrade --status` 照常 `exit=0` —— 也就是说**没有任何失败信号**，
只有"一个不碰视频的进程加载了板端硬件编解码库"这一件事本身。

**位置**：
- `src/common/frame_mem.cpp` —— `pool::FrameMemAlloc/Free/Deinit/Usage/IsMpp` 的**唯一实现**：
  `#if defined(EVS_FRAME_MEM_MPP)` 下 `#include "rockchip/mpp_buffer.h"` 并调用
  `mpp_buffer_group_get_internal / mpp_buffer_get / mpp_buffer_get_ptr / mpp_buffer_put / mpp_buffer_group_clear`。
- `src/common/CMakeLists.txt`（拆分前）：
  `add_library(common_api SHARED … ${CMAKE_CURRENT_SOURCE_DIR}/frame_mem.cpp …)` +
  `target_link_libraries(common_api PUBLIC ${MPP_LIBRARIES})`（rk3588 分支）。
- 触发点不在函数调用：`librockchip_mpp.so` 的 **`INIT_ARRAY`**（动态库构造函数）在进程 `main()` 之前执行，
  里面做平台探测并直接写 stderr。用"只 `-lrockchip_mpp` 的空 `main()`"复现同一行即可证明它**与业务代码无关**。
  `client 12` 是 MPP 内部平台表下标，不是错误码（MPP 源码里 `mpp_platform` 的 `client` 字段）。

**根因原理（三层，缺一层都解释不完）**：
1. **`DT_NEEDED` 是库级、链接期的事实**：只要 `common_api` 的**任意一个** TU 引用了 `mpp_*`，
   `libcommon_api.so` 的 dynamic section 就会写一条 `NEEDED librockchip_mpp.so.1`。这与"谁调用 FrameMemAlloc"无关。
2. **`PUBLIC` / `PRIVATE` 只控制传递性**（编译 include 路径、链接行是否往下传），**不会回头改已经生成的 `NEEDED`**。
   实测：把 `PUBLIC` 改成 `PRIVATE` 后 `readelf -d libcommon_api.so` 里 `librockchip_mpp.so.1` 仍在 —— 这条直觉修法在本题上**无效**。
3. **加载顺序**：动态链接器先按 `NEEDED` 递归加载依赖库（跑各自的 `INIT_ARRAY`），再跳 `main()`。
   所以"进程根本没用到 MPP"也挡不住它被加载 —— 依赖是从**链接图**继承来的，不是从**调用图**。

**修复（按"谁真的分配帧"划库，而不是按目录划）**：
1. 新增 `frame_pool_api` = `MemManager/MemPool.cpp` + `MemManager/MemManager.cpp` + `frame_mem.cpp`；
   MPP **PRIVATE** 链它、`EVS_FRAME_MEM_MPP` 宏也只给它。`common_api` 里删掉这三个文件，
   回归"崩溃处理 / 配置 / 预处理(OSD)"这类与硬件无关的公共设施。
2. 头文件**不搬家**（仍在 `src/common/MemManager/`、`src/common/frame_mem.h`），两个库都 PUBLIC 暴露同样的搜索路径 →
   `#include "MemPool.h"` 一行都不用改。**依赖方向单向**：`frame_pool_api` 不反向依赖 `common_api`
   （`block_profiler.h` 只用 `MemBlock` 的类型 + `MemMeta::data<>` 模板，不碰非内联成员），所以没有环。
3. 使用者按需链：`pipeline_api`（节点 `MemQueue::getBlock/pushFrame`、`FrameBuffer::Allocate`）、
   `evs_media`（`MemManager::MemInit/FreeMem`）、`decoder`（`ffmpeg_decoder.cpp:62` / `rk_mpp_decoder.cpp:104`
   栈上 `FrameBuffer`，**析构**就要 `FrameMemFree`）—— 这一条最容易漏：只用 `FrameBuffer*` 参数的采集/编码不需要，
   但凡在栈上**构造**一个就要。
4. **把约束变成可执行断言**：`scripts/tests/run_t8_deps.sh`（12 条）——
   `libcommon_api.so` 无 MPP 的 `NEEDED` / 无未定义 `mpp_*` / 不定义 `FrameMemAlloc`；
   `libframe_pool_api.so` 导出 5 个 `FrameMem*` 且 rk3588 上带 MPP；`libcomm_api.so` 不链 frame_pool；
   `libpipeline_api.so` 必须链；`evs_comm`/`evs_upgrade` 的 `ldd` 递归不含 MPP/FFmpeg/ZLM/frame_pool；
   `evs_media` 必须含 frame_pool + mpp。并做过**负向实验**（把 frame_pool 的 .so 冒充 common_api → 6 条 FAIL），
   确认守卫能抓回退。
5. **不做**的两件事：`dlopen` 延迟加载（把链接期错误推到运行期，板端不值得）；
   给 `evs_media` 过滤那行 mpp 日志（它**真的**用 MPP，属正常信息）。

**为什么难发现**：
- 这一行长得很像"驱动没就绪"的**错误**，第一反应是查驱动/DTS/vendor 库版本，而不是问"我这个进程为什么加载 MPP"。
- 它是"多加载一个库 + 一行噪音"，没有功能影响 → 没有失败信号，永远排不上优先级；直到 broker 联调时**逐行读 `evs_comm` 日志**才发现。
- `PUBLIC → PRIVATE` 是最顺手、最像对的修法，改完 `cmake` 也过、`ldd` 也不报错，容易"以为好了"（必须用 `readelf -d` 验证）。
- 拆库时"谁需要 `frame_pool_api`"很容易只按"谁 include 了 MemPool.h"判断，漏掉**只构造栈对象**的使用者（decoder）——
  这类漏会在链接期以 `undefined reference to pool::FrameMemFree` 暴露，属于"晚到但明确"的失败。

**面试怎么讲**：*"这是**依赖泄漏**：库的边界按目录划（`src/common` 全塞一个 `.so`），而不是按**消费者集合**划，
于是 `frame_mem.cpp` 的 MPP 依赖被整个通信/升级进程继承。定位三步：`readelf -d` 看 `DT_NEEDED` → 追是哪个 target 链的 MPP →
确认 `PUBLIC→PRIVATE` 无效（`NEEDED` 是链接期事实）。修法是按'谁真的需要'拆出 `frame_pool_api`、保持单向依赖，
再用 `readelf`/`nm -D`/`ldd` 断言把边界固化在 CI 里 —— **架构约束不能只写在文档里，要能被执行器验证**，
否则下一个人把文件挪回去就静默复发。"*

---

## 2.21 B21 · RGA 能 `imcrop` 却不能 `imfill` / `imblend`：同句柄不等于同一条驱动路径（2026-12-02）

**现象**：OSD 节点板端能力探针，同一个 `rga_buffer_t`（`wrapbuffer_fd` + 内存池 dma-buf fd + `im2d` 1.9.1，
`imcheckHeader()=1`，HW `RGA_2_Enhance RGA_3`）：

| 调用 | 结果 | 耗时（30 次平均，两次实测） |
| --- | --- | --- |
| `imcrop` 1:1 320×180 / 640×360 / 1280×720 / 1920×1080 | **成功**，像素逐行比对一致 | 0.073/0.103 · 0.124/0.210 · 0.368/0.567 · 0.775/1.269 ms |
| `imfill` / `imfillArray` / `imrectangle(thk=-1)` / `imrectangle(thk=2)` / `imrectangleArray` | **EIO**（6 个变体全失败） | — |
| `imblend` RGBA→NV12 | **EIO**（RGBA→RGBA 成功，但对 NV12 帧无意义） | — |
| `imcvtcolor` NV12↔RGBA | **EIO** | — |
| `wrapbuffer_virtualaddr` + `imfill` | **libRGA 内 SIGSEGV** | — |

**位置**：一次性探针（`/tmp` 下，不入库）；结论固化在 `src/pipeline/module_osd/module_osd.h` 顶部成本表注释、
`docs/design/DESIGN_OSD.md` §2，对应节点侧 `OsdNode::draw_frame()`（`src/pipeline/module_osd/module_osd.cpp`）。

**根因（原理）**
- `dmesg` 直接给出证据：`rga: Failed to map attachment, ret[-5]` 紧跟 `rga_mm_map_dma_buffer core[4]`。
  `-EIO` 来自 **dma-buf attachment 映射失败**；参数校验失败会是 `-EINVAL` 且库侧先打 `Invalid parameters`。
  也就是说 fd 合法、格式合法、句柄合法，是**这条驱动路径吃不下这张 buffer**。
- 为什么"同一个句柄有的能跑有的不能"：`imcrop`/`imcopy` 走 direct 模式的普通 bitblt（源→目标搬移），
  只需要源/目标各一次基础映射；而 `imfill`/`imrectangle`（本地填充）、`imblend`（RGBA 混合）、
  `imcvtcolor`（CSC）在 RGA3 上会落到带 CSC/混合端口的通路，需要**额外的 attachment 或虚拟地址映射**，
  于是多走一次 `rga_mm_map_dma_buffer`，在 MPP `mpp_buffer_group_get_internal` 的 group buffer 上失败。
  —— 关键认知：**`im2d` 的 API 名不对应单一驱动路径**，能不能跑取决于 buffer 支持哪种 attachment。
- `wrapbuffer_virtualaddr` 崩溃与此同源：拿不到 `dma_buf` 时库内对 `va` 的兜底不完整（`imcheck` 通过后仍进映射流程），
  属**库内崩溃**而非调用方越界。所以不能把"试试别的 API"写成运行期降级逻辑。

**修复 / 处置**
1. 结论变成约束：**只有 PiP（1:1 `imcrop`）走 RGA，文字/框/十字/半透明混合全部 CPU 直写 NV12**；
   `engine.blend` 的 `auto/cpu/rga` 当前语义等价，字段保留等后续标定。
2. PiP 定成**两段式**（`src → 私有 pip_buf → dst`）：`imcrop(src,dst,rect)` 的 `rect` 同时是源裁剪框与落位，
   `src_rect`/`dst_rect` 重叠会读到已被覆盖的像素；两段式把重叠拆成两次不相交搬移，不赌驱动行为。
3. 文档纠错：`ROADMAP.md` 原写"RGA 叠加 + `stb_truetype`"、"先做 PoC 验证 RGA 能否把 RGBA 叠到 NV12"——
   实测**不能**，已改成"CPU 直写 + 只有 `imcrop` 可用"，并注明是实测约束而非偏好。

**为什么难发现**
- 返回值只有 `-EIO` 一个数字，库不打印失败阶段；不看 `dmesg` 会误判成"参数写错 / 格式不支持"，
  从而在 stride / UV 偏移 / 对齐上反复试错（这些在 `imcrop` 已证明是对的）。
- `imcrop` 成功会强误导：直觉是"句柄和格式都没问题，那 `imfill` 也该没问题"，
  真相是**调用不同 → 驱动路径不同 → 对 buffer 的映射要求不同**。
- 探针自身还有陷阱：`wrapbuffer_virtualaddr` 直接段错误，若把它写在节点里"失败就换一种试"，
  会把一次可诊断的 EIO 变成 core dump。

**面试怎么讲**：*"硬件加速能力不是二值的，是一张『调用 × 缓冲区来源』的矩阵。我用探针把它测出来才发现：
同一张 dma-buf，`imcrop` 好、`imfill` 全 EIO。定位靠 `dmesg` ——
`Failed to map attachment, ret[-5]` 一眼区分『我参数写错』和『这张 buffer 喂不进这条驱动路径』。
修法不是硬绕，而是**按实测矩阵分工**：1:1 搬移交硬件（PiP），逐像素绘制交 CPU（还更快，省掉每次调用的固定开销）；
同时把『能不能用』写成一次性探针结论 + 注释约束，避免下一个人重新踩。"

---

## 2.22 B22 · 半透明 OSD 偏深：4:2:0 共享色度被逐像素混合（2026-12-02）

**现象**：S2 写 `pre::FrameDrawer` 的 `draw_box`，`alpha=128`、蓝底（U=90,V=240）画在灰底（U=V=128）上，
按 `(90*128 + 128*127 + 127)/255 = 109` 断言 U —— 实测 **96**。而且不是固定偏差：色度值随绘制顺序
单调退化。亮度的混合值（Y=126）完全正确，只有色度不对。同一块区域写 4 次像素后 U 收敛到 90（= 纯前景色），
效果就是"半透明挡板看起来几乎不透明"。

**位置**：`src/common/preprocess/frame_drawer.cpp` — `FrameDrawer::draw_box()`（半透明分支）
与该轮最初的 `blend_pixel()`；根子在 `FrameDrawer::locate_pixel()` 表达的**色度共享规则**没在写入侧被尊重。

**根因（原理）**

1. NV12 / YUV420P 是 **4:2:0**：2×2 个亮度像素**共用一对 UV**（`locate_pixel()` 对 `x&~1`、`y&~1` 取单元起点，
   所以 `(0,0)`、`(1,0)`、`(0,1)`、`(1,1)` 返回的是**同一个 `uv` 指针**）。
2. 半透明混合是"读改写"：`out = bg + (fg-bg)*a`。对**共享的** UV 做 4 次读改写，等价于
   `out = bg*(1-a)^4 + fg*(1-(1-a)^4)` —— **alpha 被复合 4 次**；而 Y 每个像素只混 1 次。
   于是 δ亮度 = 0.5、δ色度 = 0.94：**同一块像素的亮度对了、色度错得很远**，肉眼看到的是颜色发闷/偏深。
   `a=128` 时具体数字：`U: 128 → 109 → 99 → 96 → 94`（四次）。
3. 为什么"看起来像对的"：`a` 很大（≥240）或面积很小时复合误差落在量化噪声里；只有**中等 alpha + 大块区域**
   才肉眼可见 —— 而正是"半透明底条"这个最常用的配置命中它。

**修复**

- 把写入侧从"行优先逐像素"改成 **色度单元优先遍历**：外层 `cy/cx` 按单元走（各自对齐偶数），
  内层只遍历落在绘制区域内的 2×2 像素；亮度逐点混合，**色度每单元只写一次**。
  这样不需要"记住哪些单元写过了"的状态/集合（那种去重表在跨行、跨 span 时会漏 —— 第一版就漏了：
  一行最后一个单元是 `uv[2]`、下一行第一个单元是 `uv[0]`，指针比较判不出"已经混过"）。
- 拆分私有原语，让"共享"这件事在函数签名上显式化：
  `put_pixel()` 只碰 Y（BGR888 目标则整像素三通道）、`put_chroma()` 只碰 UV 且**契约写明"每单元只调一次"**。
  不透明路径继续走 `fill_span()`（同单元重复写同值幂等，可以逐行整段写，最快）。
- blit 的单元色度取"本单元第一个被画到的像素"的颜色/alpha（RGBA 源同单元内颜色可能不同，
  UV 只有一份 —— 取首像素是**可预期**的近似，写进 DESIGN/TESTLOG）。

**为什么难发现**

- 断言只写"返回 OK"或"像素被写过了"时**完全发现不了**：值确实被写了，只是写得不对。
  是靠"期望值算到个位数"（109 / 184）才暴露的 —— 这也是 T9 J 段坚持断言具体数值的原因。
- 混合公式本身是对的，问题在**循环顺序 + 存储布局**的交叉点：两个模块各自正确、组合起来错。
- 该缺陷天然"自愈"于小面积/高 alpha 场景，容易在手工冒烟里被当成"颜色调得深一点"。

**面试怎么讲**：*"半透明的 OSD 底条画出来偏深，我先怀疑混合公式，算了一遍发现公式没错；
接着意识到 NV12 的 UV 是 2x2 共享的 —— 我的循环按行、按像素走，同一对 UV 被读了改、改了再读，
四次读改写相当于 alpha 复合四次，而亮度只混一次。判据很硬：U 应该 109，实测 96，而且随写入次数单调变。
修法不是加个`visited`集合（跨行会漏），而是把遍历顺序改成**色度单元优先**：外层单元、内层 2x2 像素，
既让每个单元天然只写一次，又不引入状态。顺带把原语拆成`put_pixel`只写 Y、`put_chroma`只写 UV，
把'共享'这个约束写进函数契约。教训是：**凡是'几个像素共享一个存储单元'的格式（NV12/NV21/YUV420P），
读改写型操作都必须以单元为粒度，不能以像素为粒度。**"*



## 2.23 B23 · `scale=2` 的底条只有字宽一半：测量口径与绘制口径不同源（2026-12-02）

**现象**：`pre::OsdRenderer::draw_banner()` 画"整行底条 + 文字"。`scale=1` 一切正常；
把 `style.scale` 调成 2 之后，**底条只有字形宽度的一半**，右半截字直接压在原画面上（深色/杂背景
下几乎读不出）。字的位置、大小、颜色都对，只有背景条宽度不对。

**位置**：`src/common/preprocess/osd_renderer.cpp` — `OsdRenderer::draw_banner()`：
`const int w = text_width(text) + pad * 2;`（漏乘 `scale`）。

**根因（原理）**

1. 同一份"文本尺寸"在代码里有两个口径：
   - **排版口径** `text_width()`：`glyph.advance` 求和，单位是"1x 像素"；
   - **绘制口径** `draw_text()` / `draw_glyph()`：`x += glyph.advance * scale`，按放大倍数步进。
2. `draw_banner()` 拿排版口径算底框宽、拿绘制口径画字 —— 两个口径**只在 `scale=1` 时相等**。
   高度那行原本就是 `font_height() * scale + pad * 2`（正确），宽度漏乘，两个方向不一致本身就是线索。
3. 为什么难发现：`scale` 默认 1；"底条略短"在浅色背景上像是有意为之（紧贴文字）。只有
   **`scale>=2` + 深/杂背景 + 真去看画面** 三个条件同时成立才可见。断言若只查"底条存在/返回 OK"，
   永远不报。

**修复**

- 宽度改成 `text_width(text) * scale + pad * 2`，与 `draw_text()` 回到同一口径；
  就地写注释说明"必须乘 scale，否则 scale>1 时底条比字窄"，防止下次被"简化"回去。
- 顺带把逐字形底块的 alpha 从硬编码 255 改成读 `style.bg_alpha`（S3 新增字段），
  让"半透明底条"在 `draw_text(bg=true)` 与 `draw_banner()` 两条路径上行为一致。

**为什么难发现**

- 单元测试只断言"字形像素被写到了"，没有断言**底条与字形的相对尺寸**；
- 默认参数（`scale=1`）下数学上恒等，回归测试天然覆盖不到；
- 发现途径是 S4 的**帧级目视验收**（录 `.nv12` 逐像素采样 + 看 bbox，TESTLOG §5.37），
  不是编译器/断言。

**面试怎么讲**：*"跑 S4 目视验收时发现 `scale=2` 的文字底条只有字宽一半。查下去是同一份文本宽度
有两个口径：测量函数返回 1x 宽度，绘制函数按 `scale` 步进笔位置，而我用测量口径算底框、用绘制口径
画字 —— `scale=1` 时两者恰好相等，所以测不出来，只有放大才露。修法是把底框宽乘回 `scale`，让
尺寸与绘制回到同一口径，并在原地注释写死原因。教训：**凡是既有'测量'又有'绘制'的几何量，
两边必须来自同一个口径**；默认参数下能对上不代表口径一致。"*


## 2.24 B24 · 验收脚本链接历史构建目录：源码改了，自检仍是旧行为（假绿灯，2026-12-02）

**现象**：给 `NodeConfigManager` 加了 `include` 展开（`config/node.json` 里 osd 节点只写
`{"include": "osd.json"}`），重新 `cmake --build out` 后**真实程序行为完全正确**
（`[configmgr] 节点 pipelines[0].nodes[2].config 的配置来自外部文件 ../config/osd.json ← channels["0"]`
两行都在、`osd0`/`osd1` 照常画）。但 `scripts/tests/run_t3_node_json.sh` 里新增的 B2 段 8 条断言
**全部 FAIL**，症状是 `config_json` 里 `include` 还在（等于没展开），而同一份断言在
`out/bin/evs_media` 的日志证据面前明显自相矛盾。

**位置**：`scripts/tests/run_t3_node_json.sh`（第 64~69 行，修前）：

```bash
g++ -std=c++14 -O2 "scripts/tests/t3_node_json.cpp" \
    -I src/common -I src/common/configmgr \
    -L build/lib -lcommon_api \                 # ← 历史构建树
    -Wl,-rpath,"$ROOT/build/lib" \              # ← 且 rpath 写死
    -lpthread -o "$OUT_DIR/t3_node_json"
```

（`run_t2_node_config.sh` 同样写死 `build/`。）

**根因（原理）**

1. 仓库在 `45a070c`（2026-11-12）把**默认构建目录**从 `build/` 改成了 `out/`，但 T1/T2/T3/T5 四个验收脚本
   没跟着改。`build/` 目录还在（历史产物没删），所以脚本**不报错**——它只是链到了几周前的
   `build/lib/libcommon_api.so`。
2. 动态库是**链接期绑定**的：编译产物里记的是 `DT_NEEDED libcommon_api.so` + `DT_RUNPATH=/…/build/lib`。
   只要 `build/lib` 里存在同名库，加载器就**不会**去 `out/lib` 找。于是"源码改了、`make` 也过了"
   与"自检跑的是哪份代码"是两件互不相关的事。
3. 更容易误导的是：`t3_node_json.cpp` 的**旧断言**（节点数、vi.src、端口）用旧库也全 PASS ——
   假绿灯只在我新增**依赖新代码**的断言上才暴露。若这次没有新增断言，这套脚本会一直"绿"下去。
4. 这跟 §2.20（`PUBLIC`→`PRIVATE` 改不掉 `NEEDED`）是同一类事实：**链接/加载期的信息不受源码里的
   意图控制**，要么改产物路径，要么改 `rpath`，改注释和改可见性都没用。

**修复**

- 两个脚本改成可覆盖的构建目录，默认 `out/`：
  - T3：`LIB_DIR="${LIB_DIR:-$ROOT/out/lib}"`，`-L "$LIB_DIR" -Wl,-rpath,"$LIB_DIR"`；
  - T2：`BUILD="${BUILD:-out}"`，`cmake --build "$BUILD" --target common_api` + `-L "$BUILD/lib"`。
- 改完 T3 → **116 项 PASS / fail=0**，T2 → `ALL PASS`；`scripts/tests/README.md` §3 把这条从
  "已知不一致"改写成"假绿灯"警示，并给出反查手法
  （`ldd $OUT_DIR/t2_node_config | grep common_api` 看 rpath 指向哪）。
- 未顺手改 T1/T5（任务边界外），在 README 里标为待办。

**为什么难发现**

- **脚本退出码 0 与断言 PASS 都是真的** —— 绿的只是旧实现；没有"版本号/指纹"能证明链的是哪份库。
- 现象方向与真实故障相反：真程序对、自检错，第一反应是"断言写错了"，很容易去改断言
  （那就把正确行为改成错误行为，永久污染基线）。
- 只有当"新加的断言依赖新代码"时才暴露；旧断言全绿会强化"环境没问题"的错觉。

**面试怎么讲**：*"改完配置管理器加了 `include`，真程序日志明确显示两个通道分别走了
`channels["0"]` 和 `general`，但自检脚本新加的 8 条断言全红。这里我没有先改断言 ——
先怀疑自检环境和真实程序不是同一份库。查下来脚本写死了 `-L build/lib`，而 `build/` 是几周前的
历史构建树，动态链接按 rpath 只认 `DT_NEEDED` 的同名 `.so`，所以我 `make out` 编出来的新库根本没被加载。
把脚本改成 `BUILD=${BUILD:-out}` 之后 116 项全过。教训是：**验收脚本必须链接'正在构建的目录'，
并且断言要包含至少一条'只有新代码才能满足'的项** —— 否则旧库也能全绿，你永远不知道自检到底测了谁。"*

## 2.25 B25 · `imcrop` 的 `rect` 并不是「源框 + 落点」；窄框与未对齐 stride 一律 EIO（2026-12-02）

**现象**（分三段暴露，都是同一条链路上的认知偏差）

1. S0 探针结论写着「`imcrop` 1:1 可用」，据此以为 PiP 一次调用就能完成「源 (sx,sy) → 目标 (dx,dy)」。
   真按这个写，落点永远是 dst 的 (0,0)：把 PiP 的 dst 挪到画面右下角时，图块出现在中转缓冲左上角。
2. 改成两段式后用 T9 的 128×64 DRM 测试帧跑，`imcrop` 返回 `IM_STATUS_FAILED`，
   libRGA 打印 `RGA_BLIT fail: Invalid argument`，dmesg 是
   `RGA_MMU unsupported memory larger than 4G!` / `scheduler core[4] unsupported mm_flag[0x0]!` /
   `job buffer map failed!` —— 看上去像"这块缓冲的物理地址在 4G 以上"，很容易误判成偶发环境问题。
3. 换新缓冲、换 `wrapbuffer_fd` 的 stride 写法，全部照样失败；直到把 rect 宽度从 64 调到 68 才突然成功。

**位置（函数级）**

- `src/pipeline/module_osd/osd_rga.cpp`：`OsdRga::crop_to_origin()`（`imcrop`，rect 只约束源，
  图像落 dst 原点）与 `OsdRga::paste_from_origin()`（`improcess`，`srect`/`drect` 各自独立）。
- `src/pipeline/module_osd/module_osd.cpp`：`draw_pip()` 的硬件门禁（`w >= kRgaMinRectWidth`）、
  `ensure_pip_buf()` 的 `FrameBuffer::Allocate(w, h, FMT_NV12, kPipBufStrideAlign)`。

**根因（原理）**

1. **`imcrop` 的语义是"裁到原点"**：`imcrop(src, dst, rect)` 里 `rect` 同时被 im2d 当作
   *源裁剪框*，目标永远按 `(0,0)` 落。S0 的探针恰好把 dst 开成与 src 同尺寸，于是"落点等于裁剪偏移"
   这个假象成立（`rect.x/y` 相同），没暴露矛盾。要 src/dst 偏移不同，只能用 `improcess`
   给独立的 `srect` / `drect`（`imcrop` 的封装里没有这个自由度）。
2. **RGA3 对 rect 宽度有下限（本板实测 68）**：宽 ≤ 66 一律 `IM_STATUS_FAILED`，与 rect 高、
   与缓冲尺寸、与 stride 都无关。这是**驱动/硬件参数约束**，不是"缓冲不可映射"——
   同一块缓冲把宽改成 68 就成功，正好推翻 dmesg 给出的方向（`unsupported memory larger than 4G`
   是 job 提交失败的连带信息，不是根因）。
3. **stride 必须 16 对齐**：中转缓冲按 `stride == w`（68）分配时 `imcrop` 失败；
   同一批像素把 stride 补到 80（逻辑宽仍 68）就成功且逐像素一致。
   `wrapbuffer_fd(fd, w, h, fmt, wstride, hstride)` 的 `w` 是逻辑宽、`wstride` 才是行跨度，
   两者必须分开传 —— 混成一个值就踩这条。
4. **两块下限叠加**才能解释"128×64 测试帧必失败"：rect 宽 64 < 68且 stride 未对齐，两条同时踩。
5. 附带一个**验收口径**问题：K4「PiP 目标区与源区一致」在 CPU 兜底时**也成立**，
   只用像素断言无法证明硬件路径活着（与 B24 的假绿灯同源）→ 必须暴露 `pip_stats()`。

**修复**

1. `osd_rga.{h,cpp}` 用 pimpl 封装 RGA，把两段语义写进接口名（`crop_to_origin` / `paste_from_origin`），
   头文件不出现 im2d 类型；构造时 `imcheckHeader()` 挡住"头/库版本不匹配"这种静默失败。
2. `draw_pip()` 的硬件门禁加两条硬条件：`w >= kRgaMinRectWidth(68)`、目标框整体在帧内
   （RGA 不做裁剪，越界会写到别的内存上）；不满足直接走 CPU，**不往驱动里塞必失败的 job**。
3. `ensure_pip_buf()` 用 `FrameBuffer::Allocate(w, h, FMT_NV12, 16)`，wrapbuffer 时把
   `pip_buf_.stride[0]` 单独传进去；逻辑宽高保持用户配置。
4. 失败语义：两段式任一段非 OK → `++pip_fallback_count_` + **只告警一次**（带 `last_error()`）
   → 本帧落回 CPU，视频不断流。
5. 验收补 `pip_stats()` / `pip_backend()` 与 L 段 19 项断言：其中 L5 把"同一份帧、同一份配置，
   RGA 与 CPU 各画一次再整块 `memcmp`"作为判据（比肉眼/录屏更严格），L3b/L4 锁"该走 CPU 时
   必须是 CPU"，L6 锁"68 宽 + stride 补 80 仍走硬件"（align 参数一改回 1 就红）。

**为什么难发现**

- 三段现象**方向互相矛盾**：先是落点错（语义理解错），再是必失败（宽度下限），
  dmesg 又把责任指向"内存地址 > 4G"（偶发的环境味道）—— 顺着 dmesg 会去查内存布局、CMA、IOMMU，
  而真正的判据是"宽 66 vs 68"这种参数级二分。
- 探针之间的差异被"看起来无关"的变量掩盖：S0 用 dst 与 src 同尺寸（隐藏了 rect 语义），
  T9 用 128×64（同时踩两条下限），probe2/3 只改缓冲尺寸（宽度一直是 32）→ 每轮都失败得"有理由"。
- 失败分支是**功能降级**（回退 CPU 后画面完全正确），只靠"画面看着对"永远发现不了。

**面试怎么讲**：*"把 OSD 的画中画从 CPU 拷贝切到 RGA 时，我以为 `imcrop` 一次就能完成
'从源框搬到目标框'。实测才发现它的 rect 只约束源，目标永远落原点——所以我改成两段：
先 `imcrop` 到一块私有中转缓冲，再用 `improcess` 给独立的源矩形和目标矩形贴回去。
接着在测试里用 128×64 的 DRM 帧跑，驱动直接返回 EIO，dmesg 说'内存地址大于 4G'，很像环境偶发。
我没有顺着 dmesg 查内存，而是先把变量拆开写探针：缓冲尺寸、stride 写法、rect 尺寸各扫一遍。
结论是两条硬约束：rect 宽度小于 68 一定失败（高、缓冲大小、stride 都无关），
中转缓冲的 stride 必须 16 对齐（68 宽不 padding 就失败，补到 80 就过）。
这两条现在写成代码里的命名常量：宽度不够就直接走 CPU，不要每帧往驱动里塞一个注定失败的 job；
中转缓冲按 16 对齐分配，但 wrapbuffer 时逻辑宽和行跨度分开传。
验收上我特意暴露了'这次到底是硬件还是 CPU 画的'计数——因为 CPU 兜底后画面同样正确，
只比像素的话硬件路径死了也看不出来。"*
## 2.26 B26 · 协议真源里零个 topic：topic 带动作名 + 事实只存在于文档（2026-12-03）

**现象**

用户问「media 协议里怎么没有 topic」。核查结果三条：

1. `media.json`（协议**唯一真源**）里**零个 topic**。
2. 三份文档却都写着 `evs/v1/media/cmd/{start,stop,set_osd}`：`DESIGN_IPC.md` §5.1 表 + §5.3 示例、
   `DESIGN_PROCESS_SPLIT.md` §5.1、`src/comm/protocol/README.md` §4。
3. `start` / `stop` / `set_osd` 这三个动作名在真源里**一个都不存在** —— 真实动作是
   `osd.enable` / `osd.color` / `osd.crosshair.size` / `osd.query` …
4. 附带：`media.json` 里留着一个**死键** `target` —— `target→component` 改名之后，
   只有 `gen_protocol.py` 的必填键列表里还有它，**没有任何代码读它**。

**位置（函数级）**

- `src/comm/protocol/media.json`：没有 `transport` 段、没有事件表；顶层却有 `target`。
- `scripts/protocol/gen_protocol.py`：`REQUIRED_KEYS` 含 `target`（校验"键在不在"，不校验"有没有人用"）。
- `docs/design/DESIGN_IPC.md`（§5.1 表 / §5.3 示例）、`docs/design/DESIGN_PROCESS_SPLIT.md` §5.1、
  `src/comm/protocol/README.md` §4：手写 topic 字符串。

**根因（原理）**

1. **topic 里带动作段 = 同一个事实有两个可写位置**。动作本来就是信封头 `action`（`u16` 编号），
   topic 再写一遍名字就有两处能表达"要做什么"，不一致时**没有仲裁者**。实测就是漂了：
   文档写的三个动作协议里根本不存在 —— 而没人发现，因为本轮之前**没有任何代码订阅过这些 topic**。
2. **真源边界画错**：json 覆盖了"命令表"（编号 / 助记符 / 校验 / patch），却把"传输"留给文档。
   于是 topic 的真源变成 md，而 md 不会被 `--check` 比、不会随代码编译验证。
   **任何"只存在于文档里的协议事实"都会漂，只是时间问题。**
3. **改名后没清理旧键**：`target→component` 时校验列表里的 `target` 被留下了。校验只查"必填键是否存在"
   → 所有 json 都必须写一个没人读的键，校验反而更"绿"。**校验"存在"是很弱的校验，要校验"被消费"。**
4. **事件的 suffix 不是装饰**：`heartbeat` / `offline` 必须 `retain=1`、`stats` 必须 `retain=0`。
   这些策略只有和事件编号**同表**才能同步；写进部署脚本或运维文档就是第二个真源。

**修复**

1. `media.json` 增 `transport`（当时是 `{root,cmd,report,evt}` 四个裸字符串，`cmd` 原名 `ack`；
   同日晚先改名 `report`，后进一步改成 `directions{cmd,report,evt}.{segment,table}` 以显式绑定
   "方向 → 消息表" —— 见 WORKLOG 第 4 / 5 条）
   + `events[]`（6 条 `0x01A0`–`0x01A5`，
   每条 `suffix` / `qos` / `retain`）；删 `target`。
2. 动作**不进 topic**：方向段只有 `cmd` / `report` / `evt`（`TopicDir` 枚举固定三值，`ack` 同日改名 `report`），
   事件名只作 `evt` 的子主题。
3. topic 常量由脚本生成（`kMediaTopicCmd/Report/Evt` + 通配），**不手写**；事件完整 topic 用
   `MediaEventTopic(action)` 取静态字符串（运行期不拼串）。
4. topic 第 3 段与信封头 `component` **同源**（同一个 json 的 `component` 键）；收包侧
   `CheckTopicComponent()` 交叉自检 —— 否则「订阅 `comm/cmd`、信封却带 `component=media`」会被 comm 执行，
   **跨进程越权**。
5. 撞号两处拦：生成时 `validate_events()`（与 commands 交叉比对，一次列全）、运行期
   `ValidateMediaEventTable()`（用 `FindSpec` 反查命令表，防生成物被手改）。
6. `gen_protocol.py` 去掉 `target` 必填项，新增键交给 `validate_transport()` / `validate_events()`。

**为什么难发现**

- 没人**订阅**过这些 topic → 错误的名字没有任何机会在运行里暴露。
- `--check` 一直是绿的：它比的是"json 与生成物"，而 topic 压根不在 json 里 ——
  **守卫再严，也只守它覆盖的范围**。
- 死键 `target` 是"校验列表里存在"造成的假安全感：字段在、校验过、就是没人用。
- **同类第二例：`notes`**。有人可能会想"那把说明也搬进 json 总行了吧" —— 不行：
  生成器对 `notes` **零消费**（`grep -n notes gen_protocol.py` 无命中），写进 json 的说明
  依然是"没人读的文档"，改错了 `--check` 也照样绿。**搬位置不等于进真源，判据是"有消费者"。**
  同理 `README` 曾把 `component_id` 写成 json 键（实际不存在，`TargetProcess` 编号手写在
  `cmd_protocol.h`）—— 文档描述了一个不存在的映射，同样是漂移。

**面试怎么讲**：*"我给设备做了套命令协议，真源是一份 json，脚本生成枚举和查表函数。有天被问
'协议里怎么没有 topic'，我去查，json 里真的一条 topic 都没有，而三份文档都写着
`.../cmd/{start,stop,set_osd}` —— 这三个动作名在协议里一个都不存在，真实动作是 `osd.enable`、
`osd.crosshair.size` 这些。也就是说 topic 的真源一直是文档。两条教训：第一，topic 里不该带动作名，
动作已经是报文头里的编号字段，topic 再写一遍就是同一个事实两个可写位置，不一致时没有仲裁者；
第二，任何只存在于文档里的协议事实都会漂，只是没人订阅过所以没暴露。修法是把 topic 也搬进 json：
加 `transport` 段生成主题常量，加一张事件表把编号、子主题、QoS、retain 放一起 ——
retain 这种策略是事件语义的一部分，不该散在运维脚本里。再加一条交叉校验：topic 第三段必须等于
报文头里的 component，否则'订阅 comm 的命令主题、却带 media 的报文头'就能跨进程越权执行。
顺带删掉一个改名遗留的死键 —— 它只在生成器的必填列表里，没有任何代码读它，
属于'校验存在'给的安全感假象。"*





| # | 手法 | 来自 | 一句话 |
| --- | --- | --- | --- |
| M1 | **成对探针**：同一循环里打印「源」与「目标」 | B7 | 只有对比才能判断坏在"输入"还是"转换/拷贝" |
| M2 | **打印元数据**（stride / width / height / 指针偏移） | B6、B7 | 画面看不出 stride，但算式能证明 |
| M3 | **分层排除，每层留证据** | B7 | 采集 → sws → memcpy → 编码 → dump 解码，逐层排除而不是猜 |
| M4 | **算一遍数字**：坏区大小 / 行宽 / 偏移是否互相自洽 | B7 | 576 行 × 1920 = 1024 × 1080 —— 一致即根因确定 |
| M5 | **客观统计代替肉眼**：Y/UV 十段均值、U/V 均值±标准差 | B6、B7 | 无 GUI 环境也能给出可复现判据 |
| M6 | **先补可观测接口再断言** | B1 | `zlm_rtsp_stream_count()` 让「资源是否归零」可测 |
| M7 | **回归必须先跑基线对照**（同环境、同轮次） | B6 | 否则容易把环境污染当成代码缺陷 |
| M8 | **不要 `pkill -9` 硬件编码进程** | B6 | rkvenc 来不及释放 → `dmesg` 出现 `soft reset timeout`，之后持续报编码错误；要 SIGINT 优雅退出 |
| M9 | **验证要覆盖稳态**，不只是"能出帧" | B3 | 池类资源问题只在长跑/高并发下暴露 |
| M10 | **修好 A 要复查 B**：停止路径生效后，UAF 才浮出水面 | B1 | 生命周期类修复往往连带暴露下一层 |
| M11 | **把重试节奏从数据率上摘下来** | B17 | 帧驱动的重试 = 开销随帧率涨；时间退避同时钉住「单次开销」与「恢复延迟」 |
| M12 | **负向场景优先于正向场景** | B16 | 「不该产出的东西有没有产出」比「能不能产出」更容易暴露判据缺失 |
| M13 | **排序后按位置删 ⇒ 先问比较器是否全序** | B18 | 等价元素不唯一时补确定性兜底键；`stable_sort` 只遮症状 |
| M14 | **失败期要问「自愈代码在哪跑、那时它存在吗」** | B19 | 写在「成功后才启动」的线程里的重连，等于没有重连；重试放调用方 + 顺序用 `Wants=/Before=` |
| M15 | **硬件能力要逐 `调用 × 缓冲区来源` 实测，别按 API 名推断** | B21 | 同句柄 `imcrop` 成功、`imfill` 全 EIO；判据看 `dmesg`（映射错 `-EIO` vs 参数错 `-EINVAL`），探针跑在一次性脚本里，不写成运行期降级 |
| M16 | **共享存储单元的格式，读改写要以单元为粒度** | B22 | NV12/420P 的 UV 是 2x2 共享；逐像素 `read-modify-write` = alpha 复合 n 次。改遍历顺序（单元优先）而不是加去重表 |
| M17 | **测量口径与绘制口径必须同源** | B23 | 底框宽度来自 `text_width()`（1x）而字形按 `scale` 步进，`scale=1` 时恒等 → 默认参数掩盖口径不一致。尺寸一律从"最终几何"推 |
| M18 | **绿之前先问「自检链的是哪份产物」** | B24 | 脚本写死 `-L build/lib` → 链到几周前的旧库，旧断言全绿、新断言全红。断言里必须至少有一条"只有新代码才能满足"；构建目录用 `${BUILD:-out}` |
| M19 | **驱动报错先当线索，不当结论** | B25 | dmesg 说「内存 > 4G」，真因是 rect 宽 < 68 + stride 未对齐。把变量拆成单维探针（缓冲尺寸 / stride 写法 / rect 尺寸各扫一遍）才能二分 |
| M20 | **问「改这个事实要改几个文件」，答案里有 md 就是隐藏真源** | B26 | 文档里的协议事实既不被编译也不被 `--check` 比，只能漂；做法是搬进真源 + 由脚本生成常量，并把交叉约束写成运行期自检 |
| M21 | **删功能时先问「残留的旧键谁在读」** | B27 | 白名单外的表既不报错也不生成 → 文件看着有、实际没接线。删表要配一条「旧键残留 → 报错」+ 一条「未登记的表 → 报错」，否则删除永远静默不彻底 |
| M20 | **有降级路径时，判据必须能区分「谁干的」** | B25 | CPU 兜底同样让像素断言全绿；暴露 `pip_stats()`（cpu/rga/fallback 计数）才能证明硬件路径活着，否则回归时"绿着死" |


## 2.27 B27 · 删掉的表键放回 json，生成器既不报错也不生成（白名单外的表是无声失效）

**现象**

用户要求把 media 协议的 `evt` 方向和 `events` 表整体删掉（6 条消息搬进 `reports[]`）。
删完后我按惯例做负例验收，其中一条是「把 `events` 键加回 json」，预期生成器会报
**死表**（`events` 没有任何方向引用）。实测：**RC=0，正常生成，一句话都没说**。

```text
dead-events-table      rc=0 MISMATCH
    want: 死表
    got : 更新 media_protocol_gen.h | 更新 media_protocol_gen.cpp | 共 11 条命令
```

更糟的是 `--check` 也照样绿 —— 它不是"错了但没报"，而是**根本没看这个键**。

**定位过程**

1. 先怀疑是「死表检查漏了」：读 `validate_transport()` 的死表分支 ——
   `for tbl in MESSAGE_TABLES: if tbl not in used: bad(...)`，逻辑没错，但它遍历的是
   **`MESSAGE_TABLES` 白名单**，不是「json 里实际有哪些表」。
2. 于是 `events` 压根不在这轮遍历里：白名单已经删掉它了，所以既不会报"死表"，
   也不会有任何代码去读 `doc["events"]`（`validate_reports()` 读的是 `doc["reports"]`）。
3. 一句话根因：**"这张表不该存在"和"这张表不存在"在生成期是同一件事** ——
   两者都表现为"没有任何代码碰它"。

**根因（到函数级）**

`gen_protocol.py` 的一切表知识都来自顶部硬编码的
`MESSAGE_TABLES = ("commands", "replies", "reports")`：
`validate_transport()` 只校验 `directions.<k>.table ∈ MESSAGE_TABLES`，
`gen_header()` / `gen_source()` 只按下标取 `doc["commands"]` / `doc["reports"]`。
白名单之外的一切顶层键**没有任何消费者** —— 这和白名单**之前**的 `target` 死键是同一个形状
（见 B26：「校验列表里存在」造成假安全感），只是这次是"**根本不在列表里**"，连假安全感都没有。

对使用者的后果：他把 `events: [...]` 留在文件里，读 json 的人（以及下一位接手的模型/同事）
看到"这张表还在"，但生成物里没有它、也没有任何 warning。等到运行时发现某个上报发不出去，
才会回头怀疑协议 —— 而那时改动已经提交了。

**解决措施**

两条生成期检查（都是「一次列全」风格，加进 `validate()`）：

```python
# ① 已知废弃键：残留就报错，并直接给出新键名
if "events" in doc:
    bad("events: 该表已删除（2026-12-03 并入 reports）；请把成员搬到 reports[]，"
        "旧键留着不会被生成，只会让人以为它还在")
for key, new_key in (("event_segment", "report_segment"),
                     ("event_enum", "report_enum"),
                     ("event_array", "report_array")):
    if key in doc:
        bad("%s: 已随 evt 通道删除；对应的新键是 %s" % (key, new_key))

# ② 通用兜底：顶层出现「像消息表」的键（非空 list，成员是带 id 的对象）
#    却没登记进 MESSAGE_TABLES —— 加了表却忘了接线，生成器会当它不存在。
for key, val in doc.items():
    if key in MESSAGE_TABLES or not isinstance(val, list) or not val:
        continue
    if isinstance(val[0], dict) and "id" in val[0]:
        bad("%s: 顶层有这张表但 MESSAGE_TABLES 里没有它（生成器会静默忽略）—— "
            "要么登记进 MESSAGE_TABLES 并接方向，要么删掉" % key)
```

② 的形状判据（`list` + 首元素是带 `id` 的 `dict`）刻意避开 `notes`（`list of str`）
与 `limits` / `id_segment`（`dict`），不必维护第二份白名单。

验收：3 个新增负例全部 `exit=2` 且报错含关键词 ——
`events` 键复活 → `events: 该表已删除`；`event_enum` 残留 → `event_enum: 已随 evt 通道删除`；
顶层塞一张 `extra_table` → `顶层有这张表但 MESSAGE_TABLES 里没有它`。正例 `--check` 仍 RC=0。

**为什么难发现**

- 它不是"校验写错"，而是"**没有任何校验覆盖这个位置**"—— 写错的地方永远比缺的地方显眼。
- 报"死表"需要**两个**条件同时成立：表存在 + 没被方向引用。删掉方向的同时删掉表，
  两个条件都归零，于是"什么都没有发生"，看起来完全正常。
- 同一天里我先在 `notes` 上吃过一次同类亏（B26 的第二例：写进 json 的说明生成器零消费），
  这次换了个位置（顶层表键）又是同一个形状 —— 说明这不是偶发失误，
  而是"白名单驱动"的生成器的**结构性盲区**。

**面试怎么讲**

*"我删协议里一条上行通道，验收时把删掉的表键又加回 json，本以为会报错，结果它安安静静地
生成成功了。查下去发现生成器所有表知识都来自一个硬编码白名单，白名单外的顶层键没有任何代码读 ——
所以'这张表不该存在'和'这张表不存在'在我这边是同一件事：都没有人碰它。这比报错危险得多，
因为报错会逼你处理，静默只会让人以为删干净了。我加了两条检查：一条点名叫出已废弃的键并给出
新键名，一条用形状判据兜底（顶层非空数组、元素带 id 字段，就算一张没登记的表），
后者刻意不维护第二份白名单。教训是：**删功能时不能只删消费者，还得加一条'旧键还在'的守卫**，
否则删除永远静默不彻底。"*

## 2.28 B28 · `seq=0` 说好"不要求回执"，回执却照发（声明与执行之间空了一段）

**现象**

`evs_media` 接上命令通道后，用 `mosquitto_pub` 发一条**不带 `seq`** 的 `osd.color`：

```json
{"v":1,"component":"media","action":"osd.color","msg":{"channel":0,"selector":"text","value":"#0000FF"}}
```

颜色正常改了（日志 `[osd0] 热更: …`），但 `evs/v1/media/rpy` 上**也收到一条回执** ——
体里**没有 `seq` 字段**。订阅方拿到的是"无法关联到任何请求"的消息：既不知道它回应哪条命令，
也不能拿它做超时判定。按 `seq` 批量下发 N 条命令时，这些无 `seq` 回执会混进结果流，
让"等 N 条回执"的判定提前满足或错配。

而两处文档写的是相反的话：

- `src/comm/protocol/cmd_protocol.h:108` 的 `Envelope::seq` 注释：`0 = 不要求回执`；
- `src/comm/protocol/README.md:230`：`` `seq` 可选（0 = 不要求关联回执） ``。

**位置**

`src/main/media/media_command_bridge.cpp:268` —— `CommandBridge` 收包处理里定义的**局部 lambda**
`send_result`（回执的唯一出口），短路写在 `:273`（`if (msg.hdr.seq == 0)`）。
`EncodeResultJson()`（`src/comm/protocol/cmd_protocol.cpp`）里确实有 `if (res.hdr.seq != 0)` ——
但它**只决定写不写 `seq` 字段，不决定发不发这条回执**。

**根因（原理）**

「不要求回执」是一条**发送策略**（要不要调 `SendText`），却被当成了**编码器**的语义。

1. **声明与执行之间空了一段**：协议层把 `seq` 声明成"可选关联号"，但没有任何一层负责执行
   这条声明 —— 编码器只序列化（它连 `CommManager` 都不知道），调用方 bridge 也没判断。
   这段空白由"没人想起来"填上了。
2. **"回执是被请求的，不是被产生的"**：请求方用 `seq` 表达"要不要关联"，响应方必须**先读请求、
   再决定发不发**；原实现把决定权交给了"字符串能不能拼出来"（`EncodeResultJson` 永远能拼）。
3. **多出口让语义更容易漂**：三个调用点（信封解码失败 `:319` / `no_channel` `:334` / 正常结果 `:410`）
   各自 `SendText`，想修就得改三处，很容易"只修看得见的那一处"（正常结果路径），漏掉错误路径。

**修复**

`send_result` 的**第一件事**就短路（一处覆盖三条路径）：

```cpp
// media_command_bridge.cpp:268 —— 回执唯一出口（on_payload 里的局部 lambda）
const auto send_result = [this, &msg](unsigned int ch, evs::cmd::CmdError c,
                                      const std::string &e, bool dirty) {
    // seq == 0 = 调用方不要求关联回执：回执里不带 seq 就没人能把它对上请求，发出去纯属噪声
    if (msg.hdr.seq == 0)   // Envelope::seq 的声明 / protocol/README.md §5.1
    {
        std::cout << "[media/comm] seq=0（不要求回执）→ 不回执，code="
                  << evs::cmd::ToString(c) << std::endl;
        return;
    }
    ...
};
```

三个取舍：

- **放 bridge 不放 `EncodeResultJson`**：编码器是纯序列化职责，不该有"发不发"的副作用；
  塞进去会让"只想拿字符串、自己决定怎么发"的调用点被无声吞掉。
- **放 lambda 入口而不是每个调用点**：入口是三条路径的唯一公共点，一处判断全覆盖。
- **不回执但一定打日志**：调用方本来就不要回执，可观测性只剩服务端日志 ——
  这行日志是排查"命令到底到没到"的唯一线索。

**为什么难发现**

1. **默认路径是对的**：带 `seq` 发命令行为完全正常（1 条回执、带 `seq`）；只有"不带 `seq`"
   这条**被文档描述为合法**的用法才暴露，而 TESTLOG §5.49 的 17 项验收全部带 `seq`。
2. **两处文档都写对了**，于是"读文档 → 读代码"这条常规核查会得出"实现没问题"的结论：
   注释说了 `0 = 不要求回执`，`EncodeResultJson` 里有 `if (seq != 0)` —— 两个"证据"都在，
   但一个是被注释的字段、一个是字段的序列化条件，**都不负责"发不发"**。
3. **缺陷形态是"多了一份没人要的东西"**：多余回执不让任何既有功能失效，只是噪声 ——
   噪声在人工测试里几乎必然被忽略（"反正命令生效了"）。

**面试怎么讲**

*"我实现了一条命令通道，回执里带 `seq` 关联号，协议注释写明 `seq=0` 表示'不要求回执'。
用 `seq=77` 发命令收到 1 条回执，一切正常。后来特意用不带 `seq` 的方式发了一次，
发现命令照常生效，但回执也发了一条 —— 只不过体里没有 `seq` 字段，订阅方根本没法关联到请求，
纯噪声。查下去发现：注释和 README 都写对了，编码函数里也确实有 `if (seq != 0)`，
但那个判断只决定'要不要写这个字段'，不决定'要不要发这条消息' —— 于是'不要求回执'这条声明
实际上没有任何一层在执行。我把判断挪到了回执的唯一出口函数入口：`seq == 0` 就记一行日志返回。
选这个位置两个原因：编码器是纯序列化职责，不该有'发不发'的副作用；函数入口是三条调用路径
（解码失败 / 通道不存在 / 正常结果）的唯一公共点，改一处全覆盖，避免'只修了正常路径'。
教训是：**写进注释的语义必须有一个明确的执行点**，否则它只是愿望；这个执行点还应放在
所有路径都必经的地方。"*




1. **新修一个满足文件开头「记录规则」的 bug ⇒ 在同一次提交里追加本文章节**，同时更新 §1 索引表（#、症状一句话、根因一句话、提交、详见）。
## 2.29 B29 · A/B 升级"切了链接却不生效"：部署形态与代码假设对不上

**现象**：整套 A/B 机制（`releases/` + `current`/`previous` + 原子换链）代码、单测、文档都齐，
但板上**切 `current` 之后什么都没变**：三个进程跑的还是旧的 `out/bin` 产物；而且就算链生效，
只有 `evs-media` 被停起，`evs_comm` 会带着旧代码一直跑下去（升级后"半新半旧"）。

**位置**（三个点，彼此独立但一起致命）：

1. `scripts/deploy/install.sh:28` `ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"` + `render_one()` 把
   `@@EVS_ROOT@@` 渲染成**仓库根**；而 `scripts/deploy/evs-media.service:36` 写的是
   `ExecStart=@@EVS_ROOT@@/out/bin/evs_media` → 渲染结果是**源码树里的构建产物**。
2. `install.sh:30` `DATA_DIR="/var/lib/evs"` vs `config/upgrade.json:9` `data_root=/data/edgevision`
   （现场 `/data` 甚至不存在）。
3. `config/upgrade.json:47` 只有 `"services": { "media": … }`，`upgrade_service.cpp:202`
   `ReadString(root["services"], "media", &cfg->media_unit)` —— 除 media 外没有第二个单元名，
   `DoApply()` 的 ACTIVATING 也只 `ControlService(cfg_.media_unit, …)`。

**根因（原理）**：**A/B 是一次"指针替换"，它要求进程启动路径必须经过指针**。
`ExecStart` 指向固定的源码路径时，指针换了也没人读它 —— 符号链接本身不产生任何效果，
效果来自"下一次 `execve` 走的是链接"。这类错配特别隐蔽，因为：
① 代码侧（`SlotManager`）的原子性、回滚、状态机全都对，单测也全绿；
② 板上现象是"升级成功、没有报错、进程还在跑"，**没有任何异常信号**；
③ 只有把"unit 实际渲染出的绝对路径"和"升级逻辑假设的路径"并排看才会发现。
第 2 点（两个数据根）是同一类错误的另一个面：**同一个事实（运行数据放哪）存在两个可写位置，
而没有仲裁者** —— 崩溃报告与升级状态会落在两个目录里，排障时只能找到一半。
第 3 点则暴露"多服务"根本没被建模：`services` 是单值而不是有序列表，
于是"停哪些、按什么顺序停、失败怎么反补"这些问题连表达的地方都没有。

**修复**：

1. `install.sh` 新增 `layout` 动作：把 `out/` 产物按组件闭包装成
   `<install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}`，并落 `current`/`previous`
   两个**相对**指针（`mv -T` 原子替换，不用 `ln -sfn` 的"先删后建"窗口）；
   出厂时 `previous` 预置成与 `current` 相同 —— 否则第一次升级失败时 `previous` 为空，
   回滚直接无路可走。
2. unit 增加 `@@EVS_APP@@` 占位符，三个业务单元的 `ExecStart`/`LD_LIBRARY_PATH` 改指
   `<install-root>/current/<组件>/{bin,lib}`；`out/lib` **从搜索路径移除**（否则残留旧构建
   会盖住 release 里的库，等于升级了但跑的是旧 `.so`）。
3. 数据根统一为 `/data/edgevision`（`install.sh` 默认值 = `upgrade.json` 的 `data_root`），
   `install` 时 `ensure_data_dirs()` 建 `crash/config/state/ota/download/logs/run`。
4. `services` 段升级为 `units[]`（**启动顺序**，停服 = 逆序）+ `allowed[]` 白名单；
   ACTIVATING 改成「逆序停 → 切链 → 正序起」，停服失败**不切链**、切链失败把服务起回。

**为什么难发现**：三层都在"自说自话"——代码假设"进程会经过 `current`"，部署假设"代码会用
`out/bin`"，配置假设"只有一个被升级的服务"。三者各自自洽，只有并排读才穿帮；
而现象（"升级成功但版本没变"）又完全可以被误判成"缓存/没重启"。

**面试怎么讲**：一句话 = **"符号链接不是魔法：只有当某次 `execve` 的路径真的穿过它时，换链接才有意义。
所以『切换生效』这件事必须由部署形态（`ExecStart` 指向哪里）来保证，而不是由切换代码自己保证。"**
展开讲三点：① 原子性再好也只管"指针换得干净"，不管"有没有人读指针"；
② 一个事实只允许一个可写位置（数据根 / 服务清单都一样），有两个就会出现"两边都对、合起来错"；
③ 验证手法应当落到"渲染后的绝对路径"（`install.sh --dry-run` 打印 + `systemd-analyze verify`），
而不是读代码猜。

## 2.30 B30 · 共享 `.so` 的传播是"加载"不是"调用"：通信进程凭空背上了字体解析器

**现象**：`evs_comm`（纯 MQTT 客户端）与 `evs_upgrade`（OTA 代理）这两个**完全不画图**的进程，
`ldd` 里都有 `libfreetype.so.6`。它们自己的代码一行 OSD 都没调。

**位置**：`src/common/CMakeLists.txt` —— `preprocess/{osd_renderer,freetype_glyph_source,
frame_drawer,glyph_source,frame_converter,image_preprocessor}.cpp` 与 `crash/crash_handler.cpp`、
`configmgr/node_config_manager.cpp` 一起编进 `common_api`；`if(BUILD_FREETYPE_OSD)` 段里
`target_link_libraries(common_api PUBLIC FreeTypeOSD::FreeTypeOSD)`。
`evs_comm` / `evs_upgrade` 只 `target_link_libraries(... comm_api)` / `(upgrade_api)`
→ 传递到 `common_api` → `DT_NEEDED libfreetype.so.6`。

**根因（原理）**：ELF 的 `DT_NEEDED` 是**链接期**事实，动态加载器在 `main()` 之前就把依赖链
全部 `mmap` 进来，并执行它们的 `INIT_ARRAY`；**与"这条代码路径有没有被执行"无关**。
所以"我不用 OSD"完全不影响"freetype 会被加载"。
更深一层：**共享 `.so` 的故障传播方式不是"进程间传染"，而是"同源同时崩"** ——
各自有私有地址空间，一个进程里的内存写坏不会串到另一个；真正的共同风险是
"三个进程都加载了同一份有 bug 的代码，于是同一触发条件（同一个畸形输入 / 同一处未定义行为）
在不同进程里**同时**炸"，而且 `crash_handler` 目前只有 `backtrace_symbols_fd`、
没有 `dladdr` 与 `/proc/self/maps` 快照，**连"崩在哪个 .so"都说不清**。
这与 B20（MPP 被 `common_api` 带进 comm/upgrade）是同一个错误模式的第二次发生：
第一次修的是"把帧内存池拆出去"，但没意识到**同一个反模式还在 preprocess 上**。

**修复**：把 6 个 preprocess 源文件拆成新库 `osd_api`（`FreeType` 改 `PRIVATE` 只给它），
`common_api` 只剩 crash + configmgr；`pipeline_api` 显式 `PUBLIC osd_api`；
`test_osd` 通过 `pipeline_api` 传递拿到符号。T8 依赖守卫新增 4 条断言固化边界：
`libcommon_api.so` 不许有 freetype 的 `DT_NEEDED`、`libosd_api.so` 必须存在且与
`BUILD_FREETYPE_OSD` 开关一致、`evs_media` 必须加载 `libosd_api`、`evs_comm`/`evs_upgrade` 的
`ldd` 里不许出现 `libfreetype|libosd_api`（`HEAVY` 正则扩展）。
实测：`libcommon_api.so` 的 `NEEDED` 只剩 `libstdc++/libgcc_s/libc/ld-linux`，
`evs_comm` / `evs_upgrade` 的 freetype 计数从 1/1 → **0/0**。

**为什么难发现**：`ldd` 不在任何人的日常检查里；"我没用它"是最自然的错误直觉；
而且它**不产生任何错误现象**——只是多几 MB 常驻内存、多一组初始化，直到字体库自己出问题
（或一个畸形字体文件）才会以"三个进程同时挂"的形式暴露，那时人已经很难把原因追到链接图上。

**面试怎么讲**：**"依赖是链接期决定的，不是运行期决定的；`DT_NEEDED` 一旦写上，加载器在
`main()` 之前就跑完了。所以『这个库该不该进这个进程』必须在 CMake 的库边界上回答，不能靠
『代码里没调用』来安慰自己。"** 再补一句止损思路："共享 `.so` 的危险不是 ABI 传染，而是
**同源同时崩**——把只有一条链路需要的依赖隔离到独立的库（`osd_api` / `frame_pool_api`），
既是省资源，也是把爆炸半径从『三个进程』缩回『一个进程』；而这件事必须用 `readelf -d` /
`ldd` 断言固化（T8），否则下一个人加一行 `target_link_libraries` 就全回来了。"

## 2.31 B31 · 校验写在"消耗资源"之后：重试一个本该报「previous 缺组件」的包，却报「暂存目录不存在」

**现象**：单组件升级（M3）在「盘上没有 previous release」的机器上执行，第一次失败码是
`E_APPLY`（"盘上没有 previous release…首装请用整包"），**看起来完全正确**；但把同一个包再走
一遍（状态机允许重试 STAGING→ACTIVATING），这次报的是 **"暂存目录不存在: …/.staging/2.0.1"**。
第二次的错误把真正的失败原因彻底掩盖了 —— 运维会去查"包是不是没下全"。

**位置**：`src/upgrade/slot_manager.cpp::SlotManager::PromoteComponentStaged()`。
原顺序：

```
① 校验组件名 / 版本号 / 是否在 all_components 里 / .staging/<ver> 存在
② MakeDirs(releases/<ver>) → rename(.staging/<ver> → releases/<ver>/<c>)   ← 暂存区在这一步被消耗
③ 才判断 prev_ok，并检查 previous 里其余每个组件目录是否存在
④ 失败 → fail_compose：RemoveTree(releases/<ver>)                          ← 只删得掉目标，找不回源
```

**根因（原理）**：`rename(2)` 是**同文件系统内的原子搬移**，不是复制 —— 源路径在成功后就不存在了。
这条流水线把"验收前置条件"和"消耗前置条件"排错了顺序：一旦第 ② 步执行，第 ③ 步的任何失败都
**不可回退**（`fail_compose` 删掉的只是目标目录，暂存内容既没复制也没留副本）。
换句话说：**校验必须在不可逆操作之前完成**，否则"回滚"只对目标有效，对源无效。
这也是原子写文件那套（`.tmp` → `fsync` → `rename`）能安全的原因：那里丢弃的是**可重建**的临时副本；
而这里丢弃的是**只有一份**的下载产物。

**修复**：把所有前置条件（组件名 / 版本号 / 在 `components` 列表 / `.staging` 存在 /
`prev_ok` / previous 里其余组件目录齐全）**全部前移到动盘之前**，然后再 `MakeDirs` + `rename`；
②段之后的循环只做"已知可达"的克隆。副作用是错误码也更准确了：缺 previous 组件是 `E_DEPS`
（组合不出完整 release），首装用多组件包是 `E_APPLY`（用法错），两者在动盘前就分开报。

**为什么难发现**：第一次失败**报的是对的**，谁也想不到第二次会变；而测试如果只跑一遍
（不重试）就永远发现不了 —— 这个 bug 是被 T7 里"同一个暂存目录连续走两次晋升"的用例撞出来的
（第一次故意用多组件包触发拒绝，第二次验证单组件系统首装应当放行）。
它属于典型的「**状态机的重试语义**只有真跑第二遍才暴露」那一类。

**面试怎么讲**：**"`rename` 是搬移不是复制，它一旦成功，源就没了 —— 所以凡是'消耗唯一副本'的操作，
必须排在所有校验之后。'失败可以回滚'这句话要拆开看：回滚得掉的是你复制出来的临时副本，
回滚不掉的是你搬走的唯一那份。"** 再补一句工程约束："我把它写成'先验收、后动盘'：
前置条件全过才 `rename`；这样错误码也更准（缺组件是 `E_DEPS`、用法错是 `E_APPLY`），
因为两类失败都发生在动盘之前。"

## 2.32 B32 · `check` 把状态留在 `CHECKING`：远程「① check ② apply」第二步永远被 `E_BUSY` 拒

**现象**（2026-12-04 实测：真 MQTT 命令 + `/tmp` 隔离现场，broker 走 1884、`services.systemctl_bin=/bin/true`）：
往 `evs/v1/upgrade/cmd/check` 发一条命令，升级进程日志**完全正常**：

```
[upgrade] 阶段 IDLE → CHECKING
[upgrade] 清单验签通过（公钥 …/ota.pub）
[upgrade] 发现新版本 1.4.2：1.0.0 → 1.4.2（4096 字节，0 个文件）
[upgrade] check: 有新版本 1.4.2（等 apply 命令）
[upgrade] 命令 check 完成
```

紧接着再发一条（`check` 或 `apply`）：

```
[upgrade] 已有升级在进行（CHECKING），拒绝 check
[upgrade] evt/failed {"code":"E_BUSY","phase":"checking","message":"已有升级在进行",…}
```

两个问题一起暴露：
1. 设备**永久**处于忙碌态 —— 不只是这一条被拒，后面 `apply` 一样被拒，除非每条命令都带 `force:true`；
2. 云端只收到 `evt/progress {"phase":"checking"}`，**没有任何终态事件**，平台侧永远停在"检查中"。

`phase` 还会落盘（`data_root/state/upgrade.json`），进程重启后读回来仍是 `CHECKING`
→ 重启也治不好，等于远程升级通道被打死。

**位置**：`src/main/upgrade/upgrade_service.cpp`
- `Session::DoCheck()`（成功分支）：只写 `state_.from / state_.to` 并落盘，**没把 phase 从 `kChecking` 收回去**；
- `Session::Busy()`：把 `kChecking` 算作"有升级在跑"；
- `Session::HandleCommand()` 的 `check` 分支：成功后只 `Log(...)`，不发终态事件。

**根因（原理）**：状态机把「**阶段**」和「**在飞的动作**」混为一谈了。`CHECKING` 描述"正在检查"，
但命令 `check` 是**一次性、无副作用**的动作 —— 不下载、不停服、不切链，执行完就已经不在飞了；
而 `apply` 内部的 `DoCheck` 确实是在飞的一环（紧接着就 `DOWNLOADING`）。同一段 `DoCheck` 被两种
语义复用，就**必须由调用方决定收尾**；原实现让 `DoCheck` 自己收尾，两种调用方于是都拿不到正确终态。
本质是"**阶段收尾责任没定义清楚**"：谁改 phase、谁负责把它改回 IDLE。

**修复**（只动 `HandleCommand`，不改 `DoCheck` / `DoApply` 语义）：
1. `check` 成功后补发 `evt/done`（`from`/`to` 带上新版本）+ 审计 `check/found`；
   "已是最新"分支原本就在 `DoCheck` 内部发过 `done`（`up_to_date`）→ 只在 `!new_version.empty()`
   时发，否则云端会收到两条终态。
2. `check` / `download` 执行完把 `phase` 收回 `kIdle` 并落盘（这两个动作不产生终态）。
   `apply` 内部虽然也用 `DoCheck` / `DoDownload`，但它紧接着 `EnterPhase(kDownloading/kStaging…)`
   覆盖 phase，不经过这段收尾。

**为什么难发现**：单条命令看日志"完全正常"——有检查、有验签、有结论、有"完成"。
只有**连发两条**才暴露；CLI（`--check` 是独立进程，做完就退出）永远撞不到，
**只有远程命令通道才触发**。T7 的 CLI 用例全是"一次进程一个动作"，247 项全绿也发现不了 ——
这正是"**常驻进程语义 vs 一次性进程语义**"的差异：`Busy()` 只在常驻模式下才有意义。

**面试怎么讲**：**"`check` 是无副作用动作，做完就该是 idle；但它把状态留在了 `checking`，
而 busy 判定把 `checking` 当成'升级在跑'，于是云端下发的第二步 `apply` 永远被 `E_BUSY` 拒 ——
根子是'阶段'和'在飞动作'两个概念被同一段代码复用了。修法是把收尾责任交给调用方：命令处理完
收回 idle，并补发一条终态事件，因为云端只收到 progress 是判断不了结果的。"** 可迁移判据：
① 常驻服务里"一次性动作"与"多步事务"必须分开定义收尾；
② **终态事件（done/failed）是远程可观测性的底线**，只发 progress 等于让平台瞎等；
③ 这类 bug 只有真发两条命令才撞得到 —— CLI 全绿不代表远程链路通。

## 2.33 B33 · `-C -` 只续"长度"不续"内容"：`.part` 一被污染，OTA 永久失败（同批修孤儿 curl 与恒 0 进度）

**现象**（2026-12-04，沙箱 + 自建 Range 服务实测）：

1. **`.part` 污染 → 永久 `E_HASH`**。先让一次下载中断（留下 40% 的 `.part`），把远端包换成新版本
   再重试：日志每次都是
   `包体校验失败（payload_sha256 不符：清单 7ea713f6…，实际 61e45f65…）` → `E_HASH`。
   `run` 十次、重启进程、重新下发命令，结论**一模一样** —— 只有人工进板子 `rm` 掉 `.part` 才能恢复。
   更隐蔽的是：这一次的 `percent` 是从 **39%** 开始涨的，说明续传"看起来工作得很好"。
2. **远端不支持 Range → 永久 `E_NET`**。同一个残留 `.part` 遇到 `python3 -m http.server`（不实现 Range）：
   `取数失败，第 2/3 次重试（curl 退出码 33）` → `失败于 DOWNLOADING：E_NET（已尝试 3 次）`。
   现场看到的只有裸的"退出码 33"，没有任何一个字提到 Range 或不支持续传。
3. **恒 0 进度**。`evt/progress` 从头到尾只发 `percent: 0`，然后直接跳到 `staging: 100`。
4. **孤儿 curl**。限速下载中 `kill -9 evs_upgrade`：curl 继续把 19 MB 下完，`.part` 还在长大，
   下一次启动的 `-C -` 看到的是"别的进程正在写的文件"。

**位置**：
- `src/upgrade/fetcher.cpp::FetchHttpOnce`（`-C -` 的开关只看 `stat(part).st_size > 0`）；
  `::RunCurl`（`waitpid(pid,&st,0)` 阻塞、子进程无 `PR_SET_PDEATHSIG`、无进度观测点）；
  `::MapCurlExit`（33 落到 `default` 分支，文案 = 裸退出码）；
- `src/main/upgrade/upgrade_service.cpp::DoDownload`（校验失败 `return Fail(kHash, …)`，**不碰 `.part`**；
  `EnterPhase(kDownloading, 0)` 之后到 `VERIFYING` 之间没有任何 `PublishProgress`）。

**根因（原理）**：**"续传"被当成了"续传内容"**。HTTP Range 续传的全部契约只是
「从第 N 个字节开始给我剩下的」—— 它保证的是**偏移**，不是**内容属于同一个版本**。
所以 `-C -` 的正确性前提是「`.part` 的前 N 字节 + 后面的 N+1..end 拼起来 = 目标文件」，
而这个前提**只在远端文件没变过时才成立**。代码把 `.part` 存在当成"可以续"，却没在任何地方
校验"这个 `.part` 配不配这个远端包"—— 于是毒化一旦发生就是**自持的永久失败**：
`.part` 让校验失败，校验失败不删 `.part`，下一轮继续拿它续。与"磁盘上的半成品是否可信"这个更一般的问题同构。

第二条同理但是另一面：`.part` 在**不支持 Range 的服务器上不是帮手而是障碍** ——
只要文件在，curl 就带 `-C -`，服务器回 200 全量，curl 判"无法续传"→ 33。代码把 33 归类成普通网络错误
（`kNet`）并重试，而重试**不会改变"文件还在"这个前提**，所以 3 次全同一个结果。

第三、四条是**观测与生命周期缺失**，不是设计错误：父进程把子进程当成"黑盒调用"（`exec` 完阻塞等），
于是既拿不到中间进度，也无法在父进程消失时把子进程带走。

**修复**（`fetcher.{h,cpp}` + `upgrade_service.cpp::DoDownload`，零新增依赖）：
1. **进度**：`ProgressFn(done_bytes)` 回调 + `RunCurl` 用 `waitpid(WNOHANG)` + 200 ms 轮询 `stat(.part).st_size`；
   状态机把字节数换算成 `percent`（两级节流、上限 99）。**不解析 curl 的进度条**（终端控制序列，版本相关）。
2. **生命周期**：子进程 `fork` 后 `execvp` 前 `prctl(PR_SET_PDEATHSIG, SIGKILL)` —— 父死子死，
   `.part` 停在原地当续传点（半成品本来就是合法状态）。
3. **毒化自愈**：`DoDownload` 变成「下载 + 校验」最多两轮循环；size / sha256 不符 → 删包 + 删 `.part` → 重下一次；
   **只允许一次**（不做无限重试，避免流量计费被放大），两轮都错才 `E_HASH`。
4. **Range 自愈**：`FetchHttpOnce` 遇 curl **33** 且 `.part` 在 → 打印原因、删 `.part`、递归一次全量下载；
   `MapCurlExit` 补 `case 33` 文案（只剩"删了还 33"才会走到）。

**为什么难发现**：
① 三种失败**共用一条"链路很长"的现场**：真机上只看到 `E_HASH` / `E_NET`，而下载、验签、解包、切链
的日志交织在一起，`curl 退出码 33` 这种裸码最容易被当成"网络抖动，重试就好"；
② 毒化路径要求"上一次下载中断 + 包变了"两个条件同时成立——顺序测试（每次都下完整）永远撞不到，
**必须手工造 `.part`**；
③ 进度恒 0 与"下载慢"在体感上无法区分，没人会怀疑它；
④ 孤儿 curl 只在 `kill`/`systemctl stop` 的瞬间存在，且**下一次升级会"看似正常地失败"**（`.part` 被占用/正在增长）。

**面试怎么讲**：**"HTTP Range 续传只保证偏移，不保证内容 —— 它成立的前提是远端文件没变过。
我们的 OTA 把'`.part` 存在'当成'可以续'，于是远端换包或残留旧包时，`-C -` 会拼出
'前一半旧包 + 后一半新包'：长度可能恰好对，sha256 一定不对；而校验失败不删 `.part`，
就变成自持的永久失败 —— 每次重试都拿同一个毒文件续。修法不是'多试几次'，而是
**把校验失败回灌到续传的入参上**：删掉 `.part` 整包重下一次（只允许一次，避免放大流量）。
同一条原理的另一面是：服务器不支持 Range 时，`.part` 是障碍不是帮手 —— curl 会报 33，
而重试不改变'文件还在'这个前提，所以要么删文件重来、要么永远失败。
顺带把'黑盒 exec'的两个缺口补上：`PR_SET_PDEATHSIG` 保证父死子死（不留孤儿下载），
以及用 `stat(.part).st_size` 做进度源 —— 磁盘上的大小才是事实，比解析 curl 的终端进度条可靠。"**
可迁移判据：① 任何"断点/缓存/增量"机制都必须回答"我续的那个东西还是同一个东西吗"；
② 失败分类要落到**用户能改的那一维**（"退出码 33"没法行动，"远端不支持续传，已改全量下载"可以）；
③ `fork/exec` 的子进程等于借出去的生命周期，父进程必须显式声明"我死了你怎么办"。


## 2.34 B34 · `download` 打完"命令完成"却不发终态：两个观测面只更新了一个（2026-12-04）

**现象**（2026-12-04，板端 aarch64 真 MQTT 链路实测：`mosquitto -c` + `evs_upgrade` 常驻 + `mqtt_upgrade.sh`）：

`check` 一切正常（`rc=0`、`✅ 有新版本可升：1.0.0`）。紧接着 `--action download`：

```text
[ota] checking           0.9.0 → 1.0.0
[ota] downloading        0.9.0 → 1.0.0  0%
[ota] downloading        0.9.0 → 1.0.0  99%
[ota] verifying          0.9.0 → 1.0.0
          ← 然后一直停在这里，直到 900 s 超时 rc=3
```

而设备侧日志**看不出任何异常**，最后两行是：

```text
[upgrade] 包体校验通过（19841616 字节, sha256=7ea713f6…）
[upgrade] 命令 download 完成
```

对照同一轮 `check` 的日志（它是好的）：

```text
[upgrade] check: 有新版本 1.0.0（等 apply 命令）
[upgrade] evt/done {"duration_ms":66,"from":"0.9.0","result":"done",…}
[upgrade] 命令 check 完成
```

差别只有一个：`check` 有 `evt/done`，`download` 没有。

**位置**：`src/main/upgrade/upgrade_service.cpp::OnFrame`（命令分发），
`else if (cmd.action == "download")` 分支 —— `ok = DoDownload(cmd.url);` 之后直接落进
`if (ok) Log("命令 %s 完成", …)`，**整条路径没有任何 `PublishDone`**。
同函数的 `check` 分支（B32 修过）与 `DoApply` 成功路径（`PublishDone(false, …)`）都有。

**根因（原理）**：**"动作完成"有两个观测面，代码只更新了本进程那个**。

- `Log("命令 X 完成")` = **本进程视角**：写 journald/stderr，人看；
- `PublishDone/PublishFailed` = **协议视角**：`evt/done|failed`，**云端唯一能拿到的返回通道**。

请求-响应模型搬到消息总线上之后，**没有返回值**了 —— `evt/done|failed` 就是那个 `return`。
漏发不是"少了一条通知"，而是**调用方永远挂起**：它既没拿到成功、也没拿到失败，
只能靠超时收场（`rc=3`）。这比失败更糟：失败至少能重试/告警，挂起只能等。

更一般地看，这是**隐式契约**的典型失效：`OnFrame` 里没有任何一处强制
「每条命令必须有且只有一条终态」，全靠每个 `else if` 分支自觉写。
于是 B32 修 `check` 时，同款缺陷原封不动留在 `download` 分支上 —— **同一类 bug 换了条分支重演**，
而两次的现场（"看着完成了，云端就是收不到"）一模一样。

**修复**（`upgrade_service.cpp`，只动 download 分支）：

```cpp
} else if (cmd.action == "download") {
  std::string v;
  up::Manifest m;
  ok = DoCheck(&v, &m);
  if (ok && !v.empty()) {
    manifest_ = m;
    ok = DoDownload(cmd.url);
    if (ok) {
      PublishDone(false, up::NowMs() - action_start_ms_);   // ← 补的就是这一条
      AppendAudit("download", "done");
    }
  }
}
```

三条边界必须同时成立，缺一条又会引入新 bug：
1. **失败分支不发**：`DoCheck/DoDownload` 内部 `Fail()` 已经发过 `evt/failed`，重复发等于两条终态；
2. **`v.empty()`（已是最新）时不发**：`DoCheck` 内部已经发过 `done(up_to_date)`；
3. **`apply` 不受影响**：`apply` 走 `DoApply()`，不经过这个分支（它内部也会调 `DoDownload`，但终态在 `DoApply` 末尾发）。

**为什么难发现**：
① 设备侧日志**自证"成功"**（"命令 download 完成"），运维第一反应是"云端/网络的问题"；
② `download` 是预热动作，日常升级走 `apply`（有终态），主流程一直是绿的；
③ 脚本侧表现是**静默等待**，唯一线索是 900 s 后的 `rc=3` + 一句 warn，容易被归因成"设备忙/网慢"；
④ **测试盲区**：`run_t7_upgrade.sh` 全部走 CLI 动作（`--apply` 等），**完全不碰 MQTT 命令通道** ——
   247 项断言里没有一条能发现它（改完重跑 T7 仍是 247 PASS / 0 FAIL，这也是证据）。

**可加固方向（未做，记录在此）**：把终态契约从"每分支自觉"变成"分发处强制" ——
在 `PublishDone/PublishFailed` 里置 `terminal_published_` 标志，`OnFrame` 末尾检查：
命令已结束但标志未置位 → 补发一条 `evt/failed(E_INTERNAL, "未发布终态")`。
这样新增任何分支漏发都会立刻变成一条显式错误，而不是无限挂起。

**面试怎么讲**：**"消息总线上的请求-响应，返回值要自己造出来。"**
我们把 `check` 修好之后，`download` 一直"看起来成功"——设备日志写着'命令 download 完成'，
但云端只能死等。根因不是一个函数写错，而是**'完成'被理解成了本进程的日志，而不是协议里的终态事件**。
在 RPC 里 `return` 是语言强制你写的；换成 MQTT，没人强制，于是每个 `else if` 分支都要自己记得发 ——
B32 修 `check` 时漏了 `download`，同款 bug 换个分支重演。
修法是补齐 `PublishDone`，并且**只补在成功且真的做了事的分支上**（失败由 `Fail()` 发、
'已是最新'由 `DoCheck` 发，多补一条就变成双终态）。
更彻底的解法是把契约下沉到分发处：'命令结束但没发过终态 → 自动补一条 failed'，
让漏发从'静默挂起'变成'立刻报错'。"
可迁移判据：① 任何"请求-响应"跨过进程边界，都要显式定义**终态事件**，并在新增分支时三问：
**谁发终态？失败时谁发？无需动作时谁发？** ② 日志里的"完成"永远不能替代协议里的"完成"——
两者服务不同消费者（人 vs 机器）；③ 契约要靠**框架强制**，靠自觉的契约迟早会被下一个分支破坏。





## 2.36 B36 · 判重收尾上报 `from/to` 是上一轮的遗留值：设备明明在新版本，云端却以为它还在老版本（2026-12-04）

**现象**：组件版本判重生效（`组件 media 已是 1.00.00`）后，`evt/done` 发出去的是
`{"from":"0.9.0","to":"0.9.0","result":"up-to-date"}`，而设备 `current` 实际指向
`releases/1.00.00.20261204.201001`。同一轮 `evt/progress` 更离谱：`to` 是
`1.00.00.20261204.194342`（**上一轮失败**留下的目标版本）。云端按这套字段记设备版本 → 全错。

**位置**：
- `src/main/upgrade/upgrade_service.cpp::PublishDone()` —— `j["from"] = state_.from;`
  `j["to"] = up_to_date ? state_.from : state_.to;`
- `Session::PublishProgress()` —— 同样直接取 `state_.from` / `state_.to`
- `Session::DoCheck()` 开头 —— 只调 `EnterPhase(kChecking)`，**没有校正** `state_` 的 from/to

**根因（原理）**：`state_` 是**持久化状态**（`data/state/upgrade.json`），进程启动时被
`ReadState` 原样恢复。它的 `from`/`to` 语义是「**上一次升级会话**的起点与目标」，不是
「设备当前版本」。而设备真实版本由 `current` 符号链接决定，每轮由
`slots_.ReadCurrentVersion(&current_version_)` **重新读**。两者是两个独立来源：

```
state_.from  ← 落盘文件（上一轮，可能是几个版本之前）
current_version_ ← current -> releases/<ver>（本轮真实）
```

正常升级路径上，`DoUpgrade` 会在开始时就重写 `state_.from = from_version_`、`state_.to =
m.version`，把残值覆盖掉 —— 所以这条缺陷**只在「上一轮非正常结束 + 本轮走判重收尾」时露头**：
判重分支只写了 `state_.to = current_version_`，`from` 一直没人管；`PublishDone(true)` 又特意
把 `to` 取成 `state_.from`（「没变」的语义），于是两边一起错，还错得自洽（`from == to`），
看起来像正常的上报。

**修复**（`DoCheck` 进阶段之前，三行）：
```cpp
if (!current_version_.empty() && state_.from != current_version_)
  state_.from = current_version_;   // 上报要报设备真实版本，不是上一轮的残值
state_.to.clear();                  // 解析清单前目标未知：留空比留上一轮的旧目标诚实
EnterPhase(up::Phase::kChecking);   // 放在后面：EnterPhase 里就会 PublishProgress
```
实测：`evt/progress {"from":"1.00.00.20261204.201001","to":""}` →
`evt/done {"from":"1.00.00.20261204.201001","to":"1.00.00.20261204.201001","result":"up-to-date"}`。

**为什么难发现**：① 要同时满足「上一轮失败过」和「本轮命中判重」两个前提，正常流的
`from/to` 每次都被覆盖，看不出问题；② 错得自洽 —— `from == to == 0.9.0` 在「up-to-date」
语义下看起来完全正常，只有把设备上的 `current` 符号链接读出来对照才能发现；
③ 这台设备上确实发生过回滚（`E_HEALTH` 回滚回 0.9.0），残值就是这么来的。

**面试怎么讲**：一句话 ——「**上报字段必须来自本轮的真实观测，不能来自持久化残值**」。
再展开：状态文件是「崩溃后可恢复的进度快照」，它的字段表达的是「上次会话干了什么」；
监控/上报要的是「现在是什么状态」，两者只能靠每轮重新探测（读 `current` 链接）来区分。
把 `state_` 直接当真相用，就等于把上电前的记忆当成现在的现实 —— 单测和正常流程都测不出来，
因为正常流程每次都会把它覆盖掉。修法也要注意顺序：**校正必须在阶段切换之前**，
因为 `EnterPhase` 内部就会发 `evt/progress`，晚一步又是一条假上报。

---

## 2.37 B37 · 只打包一个组件时，组件版本**静默消失**：把「这次没提到」当成「这个组件没版本」（2026-12-04）

**现象**：`make package ONLY=media COMP_VERSIONS="media=1.00.02"` 跑完 rc=0、包也签了名、
`ls` 看起来一切正常。两个症状都不报错：

1. 仓库根的 `.versions` **只剩一行** `media=1.00.02` —— `comm` / `upgrade` 两行被删掉了；
2. 直接调 `build_packages.sh --only media --component-versions media=1.00.02` 时，
   包内 `manifest.json` 只有 `component_version=1.00.02` 是对的，**另外两个组件在 `components{}`
   里连键都没有**；下一次不传 `COMP_VERSIONS` 的打包，comm/upgrade 的 `component_version` 也会缺。

后果不是「包坏了」，而是**判重悄悄失效**：设备侧 `CheckManifest` 读到空的组件版本 → 走「老包兼容」
分支跳过判重 → 每次都老老实实下载 8.4 MB、停一次服务、切一次链。从设备日志看完全像正常升级。

**位置**：
- `Makefile::package`（写回那一行：`printf '%s\n' "$(COMP_VERSIONS)" | tr ',' '\n' > $(VERSIONS_FILE)`）
- `src/upgrade/toolkit/build_packages.sh`（`component_version_of()` + `--component-versions` 解析段）
- 消费端：`src/upgrade/toolkit/tools/manifest.py`（`cv = ENV.get("COMP_VER"); if cv:` —— 空就跳过）

**根因（原理）**：
这是同一个语义混淆在两个层面各犯一次：**「这一次的输入里没有这个键」被当成了「这个键没有值」**。

- Makefile 那行是**覆盖写**（`>`）：`COMP_VERSIONS` 的语义本来只是「**要改哪些**」，
  但写回时被当成了「**完整的版本表**」。于是「只改 media」必然删掉另外两行 —— 改一个=
  删两个，而操作者以为自己只动了 media。
- 打包脚本那层同理：`component_version_of comm` 在命令行没提 comm 时返回空字符串，
  而 `manifest.py` 的写法是「空 = 不写这个字段」。两处各自都「合理」，串起来就是
  **缺省 → 缺失 → 字段消失 → 判重退化**。这类链式退化最难查，因为每一步都在自己的
  契约内是正确的，没有任何一层觉得该报错。

**修复**：
1. `Makefile::package` 写回改成 **awk 合并**：已在文件里的键就地改值、未提到的键原样保留、
   新键追加到末尾；临时文件 + `mv`，中途失败不留半截 `.versions`。
2. `build_packages.sh`：`--component-versions` 只给部分组件时，其余从 `.versions` **补齐**
   （命令行的值优先），并打一行 `组件版本：命令行未提到的按 .versions 补齐（comm=…,upgrade=…）`。
3. 三处帮助文本（Makefile 头注释 / `make help` / `--help`）都明确写「只写要改的那一个；写回是合并」。

**为什么难发现**：
- 打包 rc=0、签名成功、包大小没变（8.4 MB 一样），**构建链路零告警**；
- 缺字段的后果只出现在**设备侧判重**这条远端路径上，而且表现为「慢」而不是「错」；
- T7 单元测试直接调 C++（`CheckManifest`），根本不经过 Makefile / 打包脚本，测不到这个层面。

**面试怎么讲**：一句话 ——「**「没提到」和「没有值」是两个语义，中间少写一个 merge 就会把
前者降级成后者，而这条链路上的每一层都认为自己没错**」。
展开：① 写回配置文件时，输入是「增量」还是「全量」必须在代码里定死一种，本例 `COMP_VERSIONS`
天生是增量，所以写回必须 merge；② 下游 `if cv:` 这种「空即跳过」的写法是**宽容**，宽容在
配置层是对的（老包兼容），但**在生成层是危险的** —— 生成层应该「缺就报错」，只有消费层才该宽容；
③ 验证手段要打在最外层：判重失效这类问题在单测里看不见，必须跑一次真实打包 + 看包内 json。

---

## 2.38 B38 · 版本戳被当成「打包动作的时间」：同一份二进制每次打包都换版本号，设备侧判重永远不命中（2026-12-04）

**现象**：
一行代码都没改，重新跑一次 `make package`，版本号就从 `1.00.00.20261204.210618`
变成 `1.00.00.20261204.211530`。设备收到后照常下载 8.4 MB、解包、切 `current`、
把三个进程全重启一次 —— 跑起来的二进制和上一版**字节完全一致**。
另一种更隐蔽的形态：只重编了 `comm`，`media` / `upgrade` 一个字节没动，整包版本照样变，
设备也照样「全量升一遍」。结论：**「同版本就跳过」这条短路永远走不到**，判重等于不存在。

**位置**：
- `Makefile`：`BUILD_STAMP := $(shell date +%Y%m%d.%H%M%S)`（`:=` 立即展开 → 每次调用 make 都取当前时刻），
  以及 `package` 目标里拼 `VERSION=$(SEMVER).$(BUILD_STAMP)`、写回 `.version` 的那几行。
- 设备侧：`src/upgrade/manifest.cpp::CheckManifest`（最前面的 `SemverNewer(manifest.version, current)` 短路）、
  `src/upgrade/slot_manager.cpp::CurrentVersion`（`current` = `releases/<ver>` 目录名）。
- 发布侧：`src/upgrade/toolkit/build_packages.sh`（`dist/<ver>/` 的目录名来自同一个 `BUILD_STAMP`）。

**根因原理**：
版本号本该是**这批二进制的身份**（由「编译发生了什么」派生的量），实际被实现成**这次打包动作的身份**
（由「我什么时候跑的 make」派生的量）。`$(shell date …)` 在 make **解析 Makefile 时**求值，
所以它记录的时刻是打包时刻，与产物是否变化毫无关系。
链条闭合方式：`dist/<ver>/` 与设备侧 `releases/<ver>/` 的目录名都 = 打包时刻拼出来的字符串 →
同一批产物每次打包生成新目录名 → `SemverNewer(新名, 旧名)` 恒为真 → 短路分支永不进入 →
必然重下、必经切链、必然重启。
一般化：**凡「每次执行都会变」的量（`date` / 随机数 / PID / 自增计数器），只要它不由内容变化驱动，
就不能当内容指纹用**。这就是内容寻址（`sha256`）比时间戳可靠的原因；时间戳能用，但**刷新必须由内容变化触发**。

**修复**：
1. `Makefile` 新增 `stamp` target + `.build_stamp` 文件：拿 `out/bin/evs_*` / `out/lib/lib*.so`
   去和戳比 mtime（`find … -newer`），只有**产物比戳新**（或戳不存在）才写新戳，否则打印
   `产物未变，构建戳保持` 直接返回。
2. `build` / `media` / `comm` / `upgrade` / `proc` **每个编译入口编译完都调 `stamp`**
   —— 单进程构建不调的话，「只编 media + 打包」会得到「二进制变了、版本没变」的包，设备反而
   误判成同一个包（比原缺陷更难查）。
3. `package` 改成 `package: build`（增量，无改动约 2–4 s）+ 戳为空时直接报错：保证
   「打进去的二进制」与「戳」是同一批产物；顺带打印戳的来源与「same stamp ⇒ same version」。
4. 实现细节（必须记住）：`BUILD_STAMP ?= $(shell cat $(STAMP_FILE))` 要**递归展开**；
   写成 `:=` 会在解析时（编译前）把旧戳读进变量，症状是「这轮改完代码、打包版本号还是上一次的」。
5. 显式出口：纯配置变更要新版本 → `make package VERSION=1.00.01`（抬语义版本），不靠时钟；
   组件级变更仍走 `.versions` / `component_version`（B37）。

**为什么难发现**：
- 本机全绿：打包 `rc=0`、签名通过、包大小一致（8.4 MB），构建链路零告警；
- 症状全在**远端行为**：设备「变慢」而不是「变错」（每次多发 8.4 MB + 重启三进程），云端只看到
  「又升了一次」；单测直接调 C++ 的 `CheckManifest`，根本不经过 Makefile，测不到这一层；
- 它和 B37 是同一族：两处都是「标识的语义」错了（B37 = 缺省 vs 没有值；B38 = 产物 vs 动作），
  且都只在「真实打包 + 真设备」那条链路上显形。抓法都是**幂等性测试**：同一份输入跑两遍，
  比较产物/标识是否一致（本例：连打两次包，版本号必须相同）。

**面试怎么讲**：一句话 ——「**版本号必须是产物的身份，不能是动作的身份；由时钟驱动的量不可能识别内容。**」
展开：① 判重 / 缓存 / 增量更新都依赖「同一输入 → 同一标识」，所以标识必须由内容或编译事件派生；
时间戳可以用，但刷新必须由内容变化触发（这也是 CI 里用 commit hash 而不是构建时间做镜像 tag 的原因）；
② 排查靠幂等性 —— 同一份输入跑两遍输出应当一致，我们在本机连打两次包比对版本号，一次就暴露了；
③ 承认局限才可信：mtime 不是内容哈希（`make` 判无需重编时不刷新正是要的语义，但 `touch` 也会让戳变），
更强的是对产物做内容哈希当版本后缀，代价是每次扫全量产物、失去人可读的时间序；要跨机复现同版本号就得换内容哈希。

## 2.39 B39 · 头文件里明明有 `im_nn_t` 和 `imquantize`，RGA 却做不出 int8：**API 存在 ≠ 硬件支持**（2026-12-05）

**场景**：给 AI 节点做 RKNN 推理的预处理（P0 取证，仓库外探针，未入库代码）。
YOLOv8n 的 rknn 模型输入是 **int8 / `zp=-128` / `scale=1/255`**，而 RGA 只能输出 **uint8(0..255)**，两者差 128。
如果这个 `-128` 能由 RGA 顺手做掉，就能"RGA 直写 rknn 的 dma-buf"、输入全程零拷贝。设计稿当时就是这么假设的。

**现象（三连击，每一击都能把人带偏）**：

1. 头文件看起来**完全支持**：`install/rk3588/include/rockchip/im2d_type.h:275-282` 有 `im_nn_t{ scale_r/g/b, offset_r/g/b }`，`:303` 的 `rga_buffer_t` 里有 `nn` 字段，`im2d_single.h:264` 有 `imquantize(src, dst, nn_info, sync)` —— 官方注释写着 "nn quantize"，`offset_r = -128` 看起来就是干这个的。
2. 实际跑：
   - `imquantize(...)` → **`status=0`（IM_STATUS_FAILED）**，日志 `RgaBlit(1483) RGA_BLIT fail: Invalid argument`，且 `opt version[0x0]`、`set_core[0x0]`；
   - 改用 `improcess()` + `src.nn` → **`status=1`（成功！）**，但输出 `00 00 FF` 是**纯 CSC 结果**（源 RGBA(0,0,255) → RGB `00 00 FF`），**`-128` 被静默忽略，不报任何错**。
3. 更坑的是同时踩了第二个坑：CPU 通过 `rknn_create_mem` 的 `virt_addr` 读 RGA「刚写进去」的内容，读到的是 `00 00 00 00`（陈旧值），下一轮同样的代码又读到 `FF 00 00 FF`。**一度误判成"RGA 根本没写进去"**，方向错了半天。

**根因原理（到函数级位置）**：

1. **`nn` / `imquantize` 是 RGA2 时代的特性**。RGA2（RK3288/RK3399/RK3568 一类）有独立的 normalize 硬件通路；RK3588 的 **RGA3 没有这个通路**。
   `imquantize` 内部走的还是老的 `RockChipRga` blit 接口（日志 `RgaBlit(1483) RGA_BLIT fail`），在 RGA3 上直接 `Invalid argument`。
   而 `improcess` 的 `nn` 走的是「解析参数 → 组装 job」这条路：**参数被解析并打印了**（日志 `nn: scale[r,g,b] = [1,1,1], offset[r,g,b] = [0xffffff80,...]`），
   但 RGA3 的 job 组装**丢掉了这个字段**，于是"返回成功、结果不含 offset"。**静默降级比报错更危险**。
2. **`rknn_create_mem` 分配的是 cacheable 内存**，`rknn_api.h:85` 已经明文警告：
   > *"Users cannot directly access `output_mem->virt_addr`, which will cause cache consistency problems. If you want to use `output_mem->virt_addr`, you must use `rknn_mem_sync(ctx, mem, RKNN_MEMORY_SYNC_FROM_DEVICE)` to flush the cache."*
   RGA/NPU 是 DMA 设备，写的是 DDR；CPU 读时可能命中自己 cache 里的旧行 → 看到"没写进去"。这不是 RGA 失败，是**观测手段失效**。
3. 两个坑叠在一起会互相掩护：**"数据不对"既可能是"功能没生效"，也可能是"读的方式不对"**，如果只用一个观测量（CPU 读 buffer）去判断，就分不清。

**影响面（为什么值得写档案）**：这不是本项目代码的 bug，但它否掉了设计稿里的一个**核心假设**（RGA 出 int8 → 输入零拷贝）。若不实测就照设计写代码，会在 P2 花掉一两天去调一个**硬件根本不支持**的功能，而且因为 `improcess` 返回成功，还会先怀疑自己的参数写错了。

**定位过程（可复用的三步）**：

1. **把「功能是否生效」从「整条链路是否正常」里剥出来**：不用真实画面，用**纯色 + 单一可断言数值**。
   源填 RGBA(0,0,255)，期望（若 `-128` 生效）是 `80 80 7F`（= 0-128 / 0-128 / 255-128 的 int8 位模式），实际得到 `00 00 FF` → **一眼看出 offset 没生效**，与模型、与推理、与画面内容全部无关。
2. **先修观测手段，再下结论**：发现"两次跑读到不同值"时，不要急着怀疑功能，先查内存属性。
   `rknn_api.h` 里 grep `mem_sync` 就命中官方注释；加上 `SYNC_TO_DEVICE`（CPU 写后）与 `SYNC_FROM_DEVICE`（设备写后）后，`00 00 FF` 变成稳定可复现。
3. **换一条独立证据链交叉验证**：不看 CPU 读到的 buffer，而看**NPU 的输出是否随 RGA 写的输入变化**（灰度 `09 E7…` → 纯红 `06 E5…`）。
   输出变了 ⇒ RGA 确实写进去了、NPU 确实读到了；再叠加"CPU 读不到"⇒ 问题只在 CPU 视图 = cache，不在 RGA。

**解决措施**：

1. **不依赖 RGA 出 int8**（硬件不支持，别修了）。改用 `rknn_inputs_set(type=RKNN_TENSOR_UINT8, fmt=NHWC)`，让 runtime 自己做 `uint8 → int8(zp=-128)`。
   **实测代价 0.332 ms/次**（1.2 MB 转换+拷贝），占单帧 18.4 ms 的 1.8%；8 fps 下等于 0.26% 单核占用 → **不值得为省它去改模型**（`DESIGN_AI` §5.5 / §11 Q6）。
2. **CPU 与设备共享 buffer 一律走 sync**：CPU 写后 `RKNN_MEMORY_SYNC_TO_DEVICE`，设备写后 CPU 读 `RKNN_MEMORY_SYNC_FROM_DEVICE`。
   后处理读输出**优先用 `rknn_outputs_get()`**（runtime 内部管理 cache），而不是自己 `set_io_mem` 绑输出再手工 flush。
3. **写进设计文档的坑清单**：`DESIGN_AI` §8 第 6/7 条 + §5.5 三条"不做" + §0 结论 **C8**（不为零拷贝改模型），
   避免下一个人（或下一次的我）重新踩。
4. **方法论落成规则**：凡是"头文件里有 API"就认为"芯片能做"的假设，**必须在 P0 用 20 行探针验证**，不许直接写进设计当结论。

**面试怎么讲**：

一句话 ——「**头文件里有 API，不代表这块硅能做这件事；而且它可能返回成功、只是悄悄不做。**」

展开：① `improcess` 把 `nn` 参数解析了、打印了、返回 `SUCCESS`，但 RGA3 的 job 组装根本没这个字段 —— **静默降级是硬件抽象层最难查的一类缺陷**，
因为错误不在你的参数上，而在"这个功能在本代硬件上不存在"；② 判别方法是**构造单值断言**（纯色 + 期望 `80 80 7F`），
而不是拿真实画面看"效果对不对"，后者要排查的变量太多；③ 同一时刻踩到的 cache 一致性坑（`rknn_mem_sync`）说明
**跨 CPU/设备共享内存时，"没生效"和"看不到"必须分开验证** —— 我们最后是用"NPU 输出变了"这条独立证据把两者拆开的；
④ 工程结论是要有**成本意识**：既然 `UINT8` 转换只 0.332 ms（1.8%），就不该为了"零拷贝"这条洁癖去维护一份改过图的模型 ——
**优化的前提是收益大于维护成本**，这条比"能不能优化"更重要。

---

## 2.40 B40 · RGA 的 `wstride` 是「像素」不是「字节」：一条 `Invalid argument` 把七种猜测全试了一遍（2026-12-06）

**场景**：AI 节点 P2 打通推理链时，第一步就是 `improcess(NV12 1920×1080 → RGB888 640×640)`，
目标缓冲是 `rknn_create_mem` 给的 dma-buf（NPU 要直接读）。**每一帧都失败**。

**现象（七种组合，全 FAILED，长得都像"硬件不支持"）**

```
mpp NV12 -> mpp  fd  RGB888  -> 0 (FAILED)       ← 生产路径
mpp NV12 -> rknn fd  RGB888  -> 0 (FAILED)       ← 换成 rknn 的 dma-buf
rknn NV12 -> rknn fd RGB888  -> 0 (FAILED)       ← 源也换 rknn（排除 MPP 的锅）
RGBA -> RGB888（P0 复刻）    -> 0 (FAILED)       ← 连 P0 验过的那组也失败（因为 stride 同样按字节传）
importbuffer_fd(fd, size) + wrapbuffer_handle -> 0 (FAILED)   ← 显式给 size 也没用
stride=2048/2560（按 4bpp 试）  -> 0 (FAILED)
320x320 的那次"成功"其实是**行宽错了**：字节 960 被当 960 像素 → 要求 921,600 B ≤ 缓冲 1,638,400 B
                               → 通过校验但画面是错的（**静默错**，比失败更危险）
```

`improcess` 只回一个 `IM_STATUS_FAILED`，librga 的 dump 里 `rect/format/buffer` 全部"看起来正确"：

```
handl-fd-vir-phy-hnd-format[0, 13, (nil), (nil), 0, 0]
rect[0, 0, 1920, 1080, 1920, 1080, 2560, 0]      ← 最后一个数 2560 = RK_FORMAT_YCbCr_420_SP
handl-fd-vir-phy-hnd-format[0, 14, (nil), (nil), 0, 0]
rect[0, 0, 640, 640, 1920, 640, 512, 0]          ← dst: w=640 h=640 ws=1920(=字节) fmt=RGB888(0x200)
This output the user patamaters when rga call blit fail
```

**根因原理（到驱动日志）**：`im2d` 的 `wstride` 语义是**像素/行**，字节步长由 librga 按格式自己算
（RGB888 ×3）。把字节步长（640×3=1920）当像素传进去，驱动认为一行有 1920 像素 →
需要 `1920 × 640 × 3 = 3,686,400 B`；而 dma-buf 实际只有 `640×640×3 = 1,228,800 B` →
`rga_job_commit` 在 **map 阶段**就失败（`failed to map buffer`），返回用户态是 `EINVAL`。
**关键证据只在 `dmesg` 里**：

```
rga: Only get buffer 1228800 byte from dma_buf_ptr = 0xffffff852bbd2200, but current image required 4915200 byte
rga: memory param: w = 2560, h = 640, f = RGB888(0x2), size = 0     ← 传 2560 就要求 2560*640*4
rga: ID[6606]: dst channel map job buffer failed! / submit failed!
```

> 顺带一个反直觉点：**NV12 的 `wstride` 按像素给恰好等于字节**（1 字节/样本），所以
> OSD 的 PiP（NV12→NV12）一直是"对的"；只有 RGB888 这种 24/32bpp 格式才会暴露 3 倍/4 倍的差异。
> 这也是为什么"照抄 OSD 的写法"会踩坑：**同一组参数在 8bpp 上没错，在 24bpp 上错 3 倍**。


**定位过程（可复用的三步）**

1. **把变量收敛到一个数**：写"尺寸矩阵"探针，固定源、只改 dst 尺寸/格式/分配大小。
   当 `320×320`（需要 307,200）失败、`320×320 + 4096B` 成功、`640×640` 各种都失败时，
   "尺寸越大越容易失败"这个模式说明**问题与 buffer 大小校验有关**，与格式转换无关。
2. **别在用户态猜，去看驱动日志**：`dmesg | tail` 直接给出 `required 3686400 vs buffer 1228800`
   与 `memory param: w = 1920` —— 一行就说明"驱动认为一行是 1920 **像素**"。
   （`dmesg` 在这台板子上非 root 也可读；`/sys/kernel/debug/rknpu/*` 则要 root。）
3. **改一处、复跑矩阵**：`wstride` 改成像素后，NV12→RGB888 640×640 立刻 `status=1`，
   再用"纯色单值断言"（探针里 `mpp NV12 -> mpp VIRT RGB888` 与 fd 版像素一致）确认**行宽真的对了**，
   而不是"校验恰好通过"。

**解决措施**：

1. `AiPreprocess::nv12_to_rgb888` 的 `dst_stride` 语义显式写成**像素**，参数闸门从
   `dst_stride < dst_w * 3` 改成 `dst_stride < dst_w`，并在头文件里写清"驱动内部会乘 bpp"。
2. 引擎侧不传 `in_w * 3`，只传 `in_w`；letterbox 的落笔矩形另开参数（`dst_x/dst_y/dst_rect_w/h`），
   避免"矩形"和"步长"两个概念混在一个数里。
3. 写进 `DESIGN_AI` §8 第 9 条坑清单 + 模块 README §7 必读项：
   **凡 fd/虚拟地址包装，`wstride` 一律给像素数**。
4. 顺手留一条"静默错"的判别法：`improcess` 返回成功 ≠ 结果对。
   `320×320` 那次"成功"就是因为行宽错但没超缓冲，**画面会是错的**——
   所以验证一律用"整块像素 + 单值断言"，不用肉眼看效果。

**面试怎么讲**：

一句话 ——「**`EINVAL` 不一定是参数写错，而可能是"参数单位"和驱动理解的不一样；这种错在用户态看不出来，只在 `dmesg` 里有。**」

展开：① `im2d` 的 `wstride` 是像素而不是字节，24bpp 格式上差 3 倍，而 8bpp（NV12）上恰好相等，
所以"照抄能跑的代码"会踩着"看起来一样的参数"；② 定位靠**收敛变量**（固定源，只改 dst 尺寸/格式/分配大小）
+ **去驱动日志找真话**（用户态只回 `FAILED`，`dmesg` 直接说 `required 3686400 vs buffer 1228800`）；
③ 更值钱的教训是"**返回成功也可能错**"：同一份错行宽在 320×320 上会因为缓冲够大而"通过"，
于是画出错误的画面 —— 验证必须用可断言的值，不能用眼睛；
④ 工程上把语义写进**函数签名旁边的注释 + 闸门**（`dst_stride < dst_w`），
让下一个人（或下一次的我）在编译期/参数校验期就被挡住，而不是跑起来看像素。

---

## 2.41 B41 · 四路压测才暴露：参数闸门拿「整块画布」跟源比大小，1024×576 的三路每帧全废（2026-12-06）

**场景**：P2 单路验收（ch0 = 1920×1080 摄像头）全绿：`infer=15~17 ms`、`out=840/840`、
`rga_fail=0`。做「多路 AI 压测」时把 ch1~3（`build/file/test*.mp4`，**1024×576**）也接上
`ai` 节点，四路共用同一份 `config/ai.json`（`input 640×640` + `letterbox: true`）。

**现象（120 s，一眼看出「只有一路在干活」）**

```
[ai] ch0 infer=15.7ms det=2 dropped=0 run=800  out=800/800  rga_fail=2588 run_fail=0
[ai] ch3 RGA 预处理失败（nv12_to_rgb888: 参数越界（fd 28→75，src 1024x576 stride 1024，
         dst 640x640 stride 640，rect (0,140) 640x360)），本帧跳过（累计 2600）
[ai] ch1 RGA 预处理失败（… 同上 …）
[ai] ch2 RGA 预处理失败（… 同上 …）
```

`run` 是**全局**计数（每成功一次 +1），120 s 只到 880 ≈ 单路 7.3 fps；`rga_fail=2846`
≈ 三路各失败 950 次。视频侧一切正常（fps 23.8~30.6、无丢帧）——只是**那三路一个框都不会有**。

**根因（到行级）**：`ai_preprocess.cpp` 的参数闸门里这一句

```cpp
dst_stride < dst_w || dst_w > src_w || dst_h > src_h ||   // ← 错在这里
```

拿的是**整块目标画布**（模型输入 640×640，含 letterbox 边条）去和源尺寸比大小；
真正落笔的是 `dst_rect`（1024×576 → 640×360，**比源小**，`ai_engine.cpp::ComputeDstRect`）。
于是 `dst_h(640) > src_h(576)` 恒真 → 每一帧都在"参数越界"这一关被拒，连 RGA 都没进。
ch0 是 1080p（`640 ≤ 1080`、`640 ≤ 1920`），所以单路验收时这条判据一次都没触发。

**为什么单路验收抓不到（这才是重点）**

1. 判据跟**源的形状**有关，而单路只验了一种形状（1080p，两个维度都 ≥ 640）；
2. 失败被设计成"本帧跳过 + 限流日志"（DESIGN_AI §6.4 的降级语义），视频链路照样 30 fps，
   于是所有"看视频好不好"的验收都是绿的；
3. 唯一的反证是 `run` **增速**（880 而不是 4 路该有的 3 500+）与 `rga_fail` 不为 0 ——
   而这两个数在单路验收里分别是"看起来正常"和"一直是 0"。

**解决措施**

1. 闸门改成只校验**落笔矩形与画布的关系**：`dst_rect_w/h > 0`、宽高为正偶数、
   `dst_x + dst_rect_w ≤ dst_w`、`dst_y + dst_rect_h ≤ dst_h`；
   **不再**拿 `dst_w/dst_h` 跟源尺寸比大小（`ai_preprocess.cpp` 修订处带注释说明原因）。
2. 头文件/实现注释写清两种模式的预期：letterbox 落笔块**可能小于源**；拉伸模式落笔 = 整块画布，
   **可能大于源**（1024×576 → 640×640 是 1.11× 放大，RGA 本来就支持），两者都不是错误。
3. 验收口径补一条（写进 TESTLOG §5.68 / 模块 README §6）：**多路压测要看 `run` 的增速
   ≈ 路数 × target_fps**，并且 `rga_fail/run_fail` 必须为 0 —— 只看"视频没花屏"抓不到这类错。

**面试怎么讲**

一句话 ——「**参数校验要校验"真正会写的那块区域"，而不是"外框"**；这类错只有换一种输入形状
才暴露，所以"多路 / 异分辨率压测"不是锦上添花，是必需项。」

展开：① 边界检查写错方向（比错对象）不会报错，只会**永远拒绝**——日志里写着"参数越界"，
说的其实是"我算错了"；② 降级语义越优雅，越容易把 bug 藏起来：视频 30 fps 全绿、失败日志还限流，
只有 `run` 计数和 `rga_fail` 能说话，所以**验收必须看计数，不能只看现象**；
③ 修的时候顺手把"哪些是画布、哪些是落笔区"写进注释——下次改 `ComputeDstRect` 的人（很可能是我）
才知道这两个概念不能混。

## 2.42 B42 · 同一条报文里两个「毫秒」差三个数量级：`steady_clock` 混进跨系统字段（2026-12-06）

**场景**：AI P3 的 `report.detect` 刚打通，`mosquitto_sub -t 'evs/v1/media/report/detect' -v`
第一眼看着"没问题"，报文里有 `ts` 也有 `frame_ts`，都是整数、都像毫秒：

```json
{"v":1,"component":"media","action":422,"ts":6635927,
 "msg":{"ch":1,"w":1024,"h":576,"frame_ts":1796551418145,"infer_ms":14.8,"dropped":0,"boxes":[]}}
```

**现象 / 判据**：`ts ≈ 6.6e6`、`frame_ts ≈ 1.79e12`，差 **5~6 个数量级中的三个**。
按设计两者应是「发布时刻」与「采集时刻」，差值应落在 1~3 帧（几十毫秒）。若下游算
`ts - frame_ts` 会得到 `-1.79e12`；按 `ts` 排云端日志会全部落到 1970 年附近。
**本机看日志完全正常**（两个数都合法、JSON 也合法），只有跨系统消费才疼 —— 这类 bug
只能靠\"断言量级\"或人眼核对发现，不会自己报错。

**根因（到函数级）**：`media_command_bridge.cpp` 里已有的

```cpp
long long NowMs() {   // steady_clock：自**开机**起的单调毫秒
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
```

本来是给 `next_retry_ms_` / `retry_delay_ms_`（重连退避）用的 —— 那类场景**要的正是单调**，
不能被 NTP 调钟影响。我在新写的 `publish_reports()` 里图省事复用了它填信封 `ts`，
而 `msg.frame_ts` 来自 `FrameBuffer::timestamp_ms`（`system_clock` / epoch ms）。
→ 同一条报文里混了两种时间基准，而且**两者都叫"毫秒"**，所以编译、运行、抓包都不报错。

**解决措施**

1. `media_command_bridge.cpp` 新增 `NowEpochMs()`（`std::chrono::system_clock`），**只**给信封
   `ts` 用；`NowMs()` 保留给进程内超时/退避，两者注释互相点名"不要混用"。
2. 文档钉死口径：`ts` = 发布时刻（epoch ms）、`frame_ts` = 采集时刻（epoch ms），
   差 1~3 帧（`DESIGN_AI` §6.3 / `module_ai/README.md` §6.3 / protocol README §4.3）。
3. 加**结构断言**（仓库外 `/tmp/p3_rep_assert.py`）：除字段齐不齐，还断言
   `1.6e12 < ts < 2.0e12` —— 量级不对直接失败。修复后实测 `ts=1796551769700` /
   `frame_ts=1796551769628`（差 72 ms ≈ 2 帧），39 条报文 0 失败（TESTLOG §5.69）。

**为什么容易犯**：`steady_clock` 与 `system_clock` 的 `time_since_epoch().count()` 类型完全一样
（`int64` 毫秒），**接口层面没有任何东西阻止你拿错**；名字里的 "clock" 听起来也都能"表示时间"。

**面试怎么讲**

一句话 ——「**时间戳先问基准，再问精度**：`steady_clock` 保证单调但没有绝对含义（测超时用它），
`system_clock` 有绝对含义但会被调钟（跨系统对齐用它）；两者混进同一条报文，本机自测永远不会报错，
消费方却永远算不对差值。」

展开：① 一条消息里出现两个时间字段，就必须在命名/注释/文档上钉死"各自是什么基准"，
否则三个月后的自己一定拿错；② 这类错"单测全绿"（两个数都合法），所以要靠**跨系统视角**的断言
（量级 / 差值范围 / 单调性）来兜；③ 同一族问题：帧 PTS vs 墙钟、设备开机时间 vs 云端时间、
`CLOCK_MONOTONIC` vs `CLOCK_REALTIME` —— 凡是跨进程/跨设备比较时间，先对齐基准，再谈精度。

## 2.43 B43 · 注释不是注释：`_comment` 里的 `${REPO}` 让整份配置被拒（2026-12-06）

**场景**：排查"画面没有框"时，我把 `config/ai.json` 的注释改得更可读，写了

```json
"_comment": [
  "1) 模型要在 model 指的路径上：",
  "     ${REPO}/install/rk3588/model/yolov8n_rk3588.rknn   ← 仓库内副本"
]
```

**现象**：`evs_media` **启动即退出**（`rc=1`），日志最后两行：

```
[configmgr] 配置被拒绝 -> ../config/node.json: pipelines[0].nodes[2].config.include(整个文件)._comment[19]: 无法解析引用 ${REPO}（路径不存在）
[main] 配置加载失败: ../config/node.json: ...同上...
```

JSON 语法没问题（`python -m json.tool` 通过）、`schema` 校验也没报 —— 是**变量展开**这一层把它拒了。

**根因（到机制）**：`${...}` 展开作用在 `include` 进来的**整份文件**上
（`config/README.md` §5.7 原话："外部文件里的 `${...}` 按该文件的根展开"），它不判断"这串是不是注释"——
JSON 本来没有注释语法，`_comment` 只是个普通字符串数组。于是 `${REPO}` 被当成"取该文件的 `REPO` 键"，
键不存在 → 展开失败 → `include` 是全有或全无（§5.7 表格）→ 整份 `ai.json` 被丢 → 连带 `node.json` 加载失败。

**为什么难联想**：报错里出现的是 `_comment[19]`——人的直觉是"注释怎么会影响加载"，
第一反应会去查 `model` 字段和 include 路径，反而绕远。

**解决措施**

1. 注释里改写成 `<仓库根>/install/…`（不用 `${}`）。
2. `config/README.md` §5.7 表格新增一行规则：**`_comment` 也会被展开，示例里别写 `${...}`**。
3. 区分两类失败写进 `module_ai/README.md` §5.1：**配置加载失败 = 进程直接退出**；
   **前置条件不满足 = 进程正常跑但功能空转**（`[ai0] …降级为纯透传`）。

**验证**：改回 `<仓库根>` 后 `json.load` 通过、`evs_media` 正常启动，
`[ai0] 配置已加载: enable=true … draw=on/4px(0,255,0)`（TESTLOG §5.70）。

**面试怎么讲**

一句话 ——「**JSON 里没有注释**：`_comment` 是普通字段，会跟着配置层一起做变量展开与校验；
把"给人看的示例"塞进配置，就等于把它塞进了语义层。」

展开：① 本质是**分层混淆**——我以为在写文档，配置层以为我在声明变量引用；
② 判断依据不是"能不能解析成 JSON"，而是"配置层的**所有**处理（展开 → 校验 → 合并）会不会碰到它"；
③ 修法要落在机制上（README 写出规则），否则下一个人写 `${HOME}` 还会再踩一次。

---

## 2.44 B44 · 用「容差」掩盖调度错误：`target_fps=8` 实际只有 7.5 fps（2026-12-06）

**现象**

`config/ai.json` 写 `target_fps: 8`，节点日志 `[ai] ... run=N` 换算出来只有 **7.5 fps**
（20 s 跑 150 次）；P2 压测时四路 `run=3760 / 120 s`（标称 32 次/秒）也是同一档偏差。
当时（TESTLOG §5.67）的结论是"加 10% 容差后稳定 7.5 fps，可接受" —— 这等于**把 bug 记成了参数**。

**根因（到函数级）**

`AiNode::run()` 旧判据：

```cpp
const uint64_t due_us = submit_interval_us_ - submit_interval_us_ / 10;   // 0.9 × 125 ms
if (now_us - last_submit_us_ >= due_us) {
  /* submit */
  last_submit_us_ = now_us;      // ★ 把"这次晚了多少"丢掉
}
```

1. `run()` 只在**帧到达时**被调用，`now` 只能是帧栅格上的点。30 fps 源 → 栅格 33.3 ms；
   `target_fps=8` → 125 ms；`125 / 33.3 = 3.75` → 实际只能落在第 4 格 = **133.3 ms**。
2. `last = now` 意味着下一次比较从"这次实际提交的时刻"重新起算，那 8.3 ms 的量化误差
   **每一拍都重新吃一遍**，不累积也不抵消 → 稳态 `1/0.1333 = 7.5 fps`。
3. 10% 容差（`due = 112.5 ms`）只解决"3 格 = 100 ms 差一点点不够"，把结果从 7.0 抬到 7.5；
   它**不可能**把 4 格（133 ms）变成 3.75 格 —— 那是栅格本身的限制。

**解决措施**

把"什么时候该提交"从**相对差值**改成**绝对 deadline 累加**，并抽成纯函数（可单测）：

```cpp
bool AiNode::ShouldSubmit(uint64_t now_us, uint64_t interval_us, uint64_t *next_due_us) {
  if (next_due_us == NULL || interval_us == 0) return false;
  if (*next_due_us == 0) { *next_due_us = now_us + interval_us; return true; }  // 首帧立即
  if (now_us < *next_due_us) return false;
  *next_due_us += interval_us;                       // ★ 累加，不吃"这次晚了多少"
  if (*next_due_us <= now_us) *next_due_us = now_us + interval_us;  // 落后 → 重新对齐，不补跑
  return true;
}
```

* `next_due += interval` 让 deadline 序列严格是 125 ms 的整数倍，误差**不累积**；
  单次间隔在 100 / 133 ms 之间跳，长期平均严格 125 ms。
* 落后超过一个间隔（长时间没帧 / 引擎连续拒绝）时**重新对齐**而不是补跑：补跑会把 NPU
  瞬间打满，而且引擎的队列深度是 1（覆盖式），补跑的请求也是白丢。
* 容差这个魔数随之删除 —— `target_fps` 改成 30（interval = 33333）也不需要重新猜参数。

**验证（两层，都留了断言）**

| 层 | 证据 |
| --- | --- |
| 纯函数（`test_ai` D7/D8） | 同一段 600 帧 × 33333 μs 栅格：deadline 累加 **160 次**（8.0 fps）；旧算法 `last=now` **150 次**（7.5 fps） |
| 真链路（`run_t11_ai.sh --run 10`） | `[ai] ch0 infer=21.7ms det=0 dropped=0 run=80 out=80/80` → **80 次 / 10 s = 8.0 fps**（改前同口径 7.5） |

**为什么值得进档案（不只是"改了个算法"）**

1. **容差是症状级补丁**：当"实测值 ≠ 配置值"时，先问"是被什么量化了"，而不是把容差调大。
   本例里量化源是**帧栅格**；同族的还有"按 1 s 定时器做的节流实际 1.02 s""心跳按帧计数漂"。
2. **判据要能被单测**：把调度判断抽成 `static bool ShouldSubmit(now, interval, &due)`
   之后，"旧算法差多少"可以写成一条**反向断言**（D8）—— 这类回归只有把旧行为也保留在测试里
   才守得住，否则下一个人把 deadline 改回 `last = now` 也没人发现。
3. **诚实边界**：8.0 fps 是"长期平均"；单次间隔仍是 100/133 交替（帧栅格决定的，不可能更平滑）。
   要真正匀速只能改源帧率或让编码端做时间戳重采样 —— 不是抽帧这一层能解决的。

**面试怎么讲**

一句话 ——「**"按时间触发"的任务不要用"距上次多久"判断，要用"下一个 deadline"**：`last = now`
会把每次的量化误差重吃一遍，误差不抵消；`next_due += interval` 只让单次抖动、长期无漂移。
再加一条：当实测和配置对不上时，先找量化源（帧栅格 / 定时器精度 / 整数除法），别用容差去盖。」

展开：① 这类问题的"难"不在改法（三行代码），在于**发现**——7.5 和 8 差 6%，混在抽帧、丢帧、
启动耗时里看不出来，只有把"20 s / 150 次"这种口径固定下来才现形；② 我把旧算法留在测试里做
反向断言，这样"7.5 fps 是旧行为"这件事本身也成了被测对象；③ 顺手删掉 10% 容差这个魔数，
因为它当时的作用就是"让 bug 看起来像个参数"。



## 2.46 B46 · 配置里写死本机绝对路径：换机器后三路视频静默不出图（2026-12-07）

**现象**（审计时发现，HEAD `570992c`）

```jsonc
// config/node.json（改前）
"src": "file:/mnt/nvme/workspace/EdgeVisionService/build/file/test1.mp4"   // ch1~ch3 三处
// config/ai.json
"model": "/mnt/nvme/workspace/EdgeVisionService/install/rk3588/model/yolov8n_rk3588.rknn"
```

* `build/` 在 `.gitignore` 里 → **重 clone 后那三个 mp4 根本不存在**；
* 路径里还焊死了本机工作目录 `/mnt/nvme/workspace/EdgeVisionService`；
* 失败**不是崩溃**：`ViNode::run()` 里 `open` 失败 → `release(block)` → `break`，
  该链路线程直接结束，**其余三路照常跑**，`FreeMem` 也正常收口 —— 日志里只有一行
  `[vi1] open failed: …`，混在几百行 `frame#N` 统计里，看起来完全像"跑起来了但画面是黑的"。

**根因原理**

1. **配置值把"环境"编码进去了**：绝对路径 = 用一次性的机器状态描述长期配置。
   同一条 `node.json` 在别人机器上必然是错的，而 JSON 里没有"相对谁"的语义。
2. **失败粒度选错了**：`N3「失败不拖垮全局」`在**多链路**层面是对的（一路坏不该带死三路），
   但在**进度可见性**层面缺一环 —— 没有任何"这条链路已死"的汇总，
   于是"少 3 路"要靠人去数日志。
3. **为什么之前没被发现**：本机 `build/file/*.mp4` 一直在（历史遗留），
   `make run-media` 每次都能四路出图 → **缺陷只在别人的机器上复现**。

**解决措施**

| 层次 | 做法 |
| --- | --- |
| 规则（配置契约） | 相对路径 = 相对**主配置文件所在目录**（与 `include` 同一条规则），实现 `NodeConfigManager::ResolveAssetPath()`；只处理 `vi.src` 的 `file:` 部分与 `ai.model`，**不动** `record.dir`（那是"输出到 cwd"的既有语义，改了会把录像写到 `config/` 下） |
| 不静默 | 解析后打印 `[configmgr] <where>.src: 相对路径按配置目录解析 "file:2.mp4" -> "config/2.mp4"`；`open` 失败日志补上后果与排查方向（"该链路不会再出帧，其余链路继续；先查文件是否存在，再看上面的解析结果"） |
| 配置本身 | ch1~ch3 改成 `"file:2.mp4"` + 宽高 fps 按 `config/2.mp4` 实测（`h264 1920x1080 @30`）改 `1920x1080 / 30`（vi 与 push 四处同步）；`ai.model` 改成 `"../install/rk3588/model/yolov8n_rk3588.rknn"` |
| 验收脚本跟着对齐 | `run_t3_node_json.sh` 的 ffprobe 探测也按"配置文件目录"解析相对路径 —— 否则 E 段 9 条"vi 与素材实测一致"会因探不到文件而 **静默 SKIP**（比红更危险：总数从 116 掉到 108 但结论仍显示 `fails=0`）；`run_t11_ai.sh` 的临时配置落到 `/tmp` 后基准变了，脚本里把 `model` 改回仓库绝对路径 |

**验证**（`make test` RC=0 + 25 s 冒烟）

| 层 | 证据 |
| --- | --- |
| 规则生效 | `[configmgr] pipelines[1].nodes[0].config.src: 相对路径按配置目录解析 "file:2.mp4" -> "../config/2.mp4"`（`out/` 里跑，基准自动变成 `../config/`）；T3 **116/0/0**（E 段真的在跑） |
| 运行 | 四路 `successfully open stream`，fps ch0 **29.5~30.5** / ch1~3 **29.1~30.7**；`[ai] ch0 infer=14.6~17.4ms det=0~1 run=160 out=160/160 rga_fail=0`、`[ai0] draw=341 帧`；`FreeMem: 释放 50 块 / 150 个槽位`、`RC=0` |
| 换机等价性 | 目录结构里除了 `install/`（模型，本来就不入库）之外**没有任何本机路径**；`grep -rn '/mnt/nvme' config/` 为空 |

**为什么值得进档案**

* **"没崩"不等于"没问题"**：这条缺陷的所有可观测症状都是正常的（退出码 0、内存配平、三路有图），
  只有"三路没图"这一个事实，而且它在开发机上不可复现。
* **相对路径要先定义"相对谁"**：cwd（`make run-media` 会 `cd out/`）、配置文件目录、仓库根，
  三种都"看起来合理"。选配置文件目录是因为它与已有的 `include` 一致 —— **同一个文件里不能有两套路径基准**，
  否则解释 `"file:2.mp4"` 时还得先问"你从哪启动的"。
* **反向依赖的教训**：改配置后**必须**回头改验收脚本的探测逻辑，否则测试会"用 SKIP 保持绿灯"。

**面试怎么讲**

一句话 ——「**配置里出现绝对路径，等于把'我的机器'写进了产品**：换台机器就三路不出图，
而且它不崩、不报错、内存还配平，看起来一切正常。修法是给配置一个明确的路径基准
（相对配置文件目录，和 include 同规则）、在加载时把解析结果打出来，并把'某个链路死了'
这件事写进失败日志 —— 因为**静默降级在多链路系统里比崩溃更难查**。」
展开：① 这类"环境泄漏进配置"的问题往往在 CI / 别人的机器上才现形，所以验收脚本必须能在
"没有你本机资产"的环境下跑通；② 顺带发现测试自己的坑：探测不到素材时 `skip()` 而不是 `fail()`，
断言总数掉了 8 条却仍然全绿 —— **测试的 SKIP 也要有预算**。

## 2.45 B45 · 一条测试断言红了两周没人管：`make test` 因 `set -e` 连带不跑后 8 个脚本（2026-12-07）

**现象**（审计时抓到，HEAD `570992c`）

```
==== T3 node.json 自检结果: passes=115 fails=1 skips=0 ====
FAIL : ch0 osd 元素数 = 3（text + crosshair + pip，不与 general 合并）
make: *** [Makefile:344: test] Error 1
```

看起来只是"一条断言旧了"，实际损失是：`Makefile` 的 `test` 目标是
`set -e; for s in scripts/tests/run_t*.sh; do bash "$s"; done` —— T3 是字母序第 4 个，
它一红，**后面 8 个脚本（T5/T6/T7/T8/T9/T11 等）一个都没跑**。连续多天"CI 红"被读成
"就是那条老断言"，真正的回归没人看得见。

**根因原理**

1. 断言直接绑定了**配置的形状**：`t3_node_json.cpp` 写死 `seg["elements"].size() == 3`。
   `b683b69` 给 `config/osd.json` 的 `channels["0"]` 追加了 `ai` 元素（M2-2 检测框），
   元素数变 4 —— 代码改得没错，**测试的期望值没跟着改**。
2. 为什么两周没修：T3 的失败信息只说"元素数 = 3 失败"，不打印实际数组长度；
   而 `make test` 的输出在 `set -e` 下**截断在第一个失败点**，读日志的人看到的是
   "T3 红了"而不是"后面 8 个没跑"。两个不显眼叠加成"红灯免疫"。
3. 同类的第二处埋在同一批脚本里：`run_t5_builder.sh` 直接 `cmake --build build --target test_builder`，
   而 `src/main/CMakeLists.txt` 的 `add_subdirectory(test)` 早被注释 → 就算 T3 修好，
   T5 也会以 `No rule to make target 'test_builder'` 再把整条链停在这里。

**解决措施**

| 改动 | 位置 |
| --- | --- |
| 期望值改成 4，并**同时断言第 3/4 个元素类型**（`pip` / `ai`），顺序错也能抓到 | `scripts/tests/t3_node_json.cpp:229-234` |
| T5 的 target 恢复成**默认不编、脚本显式打开**：`option(BUILD_LEGACY_TEST OFF)` 包住 `add_subdirectory(test)`；`testnode`（早期手写链路）另加 `BUILD_TESTNODE=OFF` 单独把着，避免它把默认构建带红 | `src/main/CMakeLists.txt:103-111`、`src/main/test/CMakeLists.txt:34-54` |
| `run_t5_builder.sh` 自己 `-DBUILD_LEGACY_TEST=ON` generate（不要求人工改 CMake）、构建目录改用 `BUILD`（默认 `out/`） | `scripts/tests/run_t5_builder.sh:14-23` |

**验证**：T3 `passes=116 fails=0 skips=0`（数量与文档基线 116 对齐 —— 修复顺带确认
E 段 9 条"vi 与素材实测一致"真的在跑，见 B46）、T5 `passes=65 fails=0 skips=2`、`make test` **RC=0**。

**为什么值得进档案**

* 测试失败**自身也会级联**：`set -e` + 字母序 glob 让"第一个失败"变成"唯一能看到的失败"。
  只修断言不解决"下一次仍然只跑 4 个脚本"的问题 —— 真正的教训是**红的那一刻就要修**，
  因为被掩盖的不是一条断言，是后面 8 个脚本的覆盖面。
* 断言与配置耦合时，**把"为什么是这个值"写进注释**（本次在断言上方注明 pip / ai 各自哪次提交进来），
  下一个改配置的人才知道要同步改这里。

**面试怎么讲**

一句话 ——「**红灯本身不可怕，'红灯被当成常态'才可怕**：`set -e` + 字母序脚本让一个过时断言
静默停掉 8 个验收脚本，我以为 CI 红是在提醒我那条老断言，其实整个回归已经空转。
修法有两层：断言跟上配置（并把元素类型也断言死），以及给'历史调试 target'一个显式开关
（默认 OFF、脚本里 ON），别让它成为构建图里的隐形地雷。」

## 2.47 B47 · 自研库与厂商库同名：一条 `undefined reference` 把"库名"变成链接期暗坑（2026-12-07）

**现象**

把 RGA 收进 platform 层时新建了子库 `src/platform/rga/`，target 顺手取名 `rga`。
`make` 在 `[ 67%] Linked librga.so` **成功**之后，链接**可执行文件**时全线失败：

```
/usr/bin/ld: out/lib/librga.so: undefined reference to `imcrop(rga_buffer_t, rga_buffer_t, im_rect, int, int*)'
/usr/bin/ld: out/lib/librga.so: undefined reference to `imcheckHeader(unsigned int)'
/usr/bin/ld: out/lib/librga.so: undefined reference to `imStrError_t'
/usr/bin/ld: out/lib/librga.so: undefined reference to `wrapbuffer_fd_t'
/usr/bin/ld: out/lib/librga.so: undefined reference to `improcess(...)'
collect2: error: ld returned 1 exit status   ← evs_media / test_ai / test_osd / test_builder 全挂
```

读法很反直觉：**报错的对象是我们自己的库**，缺的是**厂商库**的符号 ——
说明链接器根本没用上 `install/rk3588/lib/librga.so`。

**根因原理（到链接器行为）**

1. 厂商库的文件名就是 `librga.so`，其 `SONAME` 也是 `librga.so`；我们的 target 叫 `rga`，
   CMake 产出 `out/lib/librga.so`，`SONAME` 同样是 `librga.so`。**两个不同的库共享同一个 soname**。
2. `rga_api`（当时叫 `rga`）用 `target_link_libraries(... PRIVATE ${RGA_LIBRARIES})` 链厂商库，
   于是它的 `DT_NEEDED` 记的是**soname 字符串** `librga.so`（不是绝对路径）。
3. 链接 `evs_media` 时，链接器要解析这个 `DT_NEEDED`，按 `-L` 顺序找 `librga.so` ——
   `out/lib` 在搜索路径里且**排在前面**（自研库都产出到那儿），于是命中的是**我们自己那份**
   （它当然不定义 `imcrop`）→ 一串 `undefined reference`。
4. 更阴的是**改名之后还会再挂一次**：旧产物 `out/lib/librga.so` 留在构建目录里
   （增量构建不会删除"改名前的产物"），`DT_NEEDED librga.so` 仍旧解析到它。
   第二次构建我把 target 改成 `rga_api`，报错**一模一样**，直到 `rm -f out/lib/librga.so` 才通。

**解决措施**

| 层次 | 做法 |
| --- | --- |
| 命名规则 | 自研库统一 `<模块>_api`（`comm_api` / `osd_api` / `frame_pool_api` / `pipeline_api` 本来就这条约定）；本次 `rga_api` → `librga_api.so`。**不要用被封装厂商库的名字** |
| 显式断言 | 新增 `scripts/tests/run_t12_rga.sh` 断言 2：`readelf -d librga_api.so` 里 `SONAME` 必须是 `librga_api.so` —— 下次谁改回去，测试立刻红 |
| 构建卫生 | 改库名 / 改 target 名之后**删掉旧产物**（`rm -f out/lib/<旧名>.so`）；判断方法是 `objdump -p` 看 `NEEDED` / `SONAME`，别靠猜 |
| 文档 | `src/platform/rga/CMakeLists.txt` 与 `README.md` §3 都写了这条（含"叫 rga 会怎样"） |

**验证**：改 `rga_api` + 删残留后 `make` **RC=0**；`libpipeline_api.so` 的 `DT_NEEDED` 同时出现
`librga_api.so`（我们）与 `librga.so`（厂商，由 `rga_api` 自己带），二者互不干扰；
`evs_comm` / `evs_upgrade` 均无 librga（T12 断言 4）。

**为什么值得进档案**

* 这不是"名字不好看"，而是**同名即共享 soname** 这一链接期事实：报错指向自己的库、
  缺的是别人的符号，第一反应容易去查 CMake 的 `find_package`/路径，白花时间。
* 同一类错误在本仓库已出现过两次（MPP 被 `common_api` 带进 comm / freetype 被带进 upgrade，
  见 B20/B30）：**"库边界"问题只信 `readelf`/`ldd` 的实测输出，不信 CMakeLists 写得对不对**。
  本次把它变成 T12 的可执行断言。

**面试怎么讲**

一句话 ——「**自研库不要和第三方库同名**：`librga.so` 是厂商的 soname，我的 `librga.so` 一产出就把
`DT_NEEDED` 的解析目标抢走了，于是链接器在我自己的库里找厂商符号，报一堆 `undefined reference`。
定性靠两条命令：`objdump -p` 看 `SONAME`/`NEEDED`，`readelf -d` 看谁依赖谁。改法是把自研库统一叫
`*_api`，删掉残留旧产物，并把 SONAME 写进验收脚本当断言 —— 这类"依赖闭包"问题，
文档写得再清楚也不如一条测试，因为它只在链接期暴露。」

---

## 2.48 B48 · 145 行「没人调用」的解码器：三个必崩点被"死代码"一起藏了半年（2026-12-07）

**现象**

做「外层只调用」收口时盘点 platform 层，发现两件互相咬合的事：

1. `src/platform/include/decoder_interface.h:45` 声明了工厂 `std::unique_ptr<DecoderInterface> create_decoder();`
   —— `grep -rn create_decoder src/` **只命中这个头文件本身**，全仓没有任何 `.cpp` 实现它。
2. `src/platform/decoder/rk_mpp_decoder.cpp`（145 行）**每天在编**（rk3588 分支必编进 `libdecoder.so`），
   但**没有任何调用方** —— 进程里从头到尾没有一行 `new MppDecoder`。

组合起来的后果是：这条解码路径**从写下那天起一次都没被执行过**。而它内部有三处一调就崩的写法：

```cpp
// rk_mpp_decoder.h（修前）
MppCtx* m_mpp_ctx{nullptr};              // ★ MppCtx 本身就是 void* 句柄，这里多了一层
// rk_mpp_decoder.cpp（修前，open()）
MPP_RET ret = mpp_create(m_mpp_ctx, &m_mpp_api);   // 传 void**，本应传 &m_mpp_ctx
// …然后直接进 control()
m_mpp_api->control(m_mpp_ctx, MPP_DEC_GET_CFG, cfg);  // 句柄是「指针变量的地址」→ 野句柄
// ⚠ 且全文没有 mpp_init()：MPP 的 ctx 在 init 之前不接受任何 control / put_packet
// decode()：
FrameBuffer fb{};                         // data[3] 三个元素全是 nullptr
memcpy(fb.data, buf_ptr, total_size);      // ★ 往「数组自身的地址」写 → 立刻段错误/踩栈
```

**根因原理**

1. **`MppCtx` 是句柄本身，不是句柄的指针**。MPP 的 C API 是
   `mpp_create(MppCtx *ctx, MppApi **mpi)`，`MppCtx` 已 `typedef void*`，所以正确写法是
   `MppCtx ctx; mpp_create(&ctx, &api)`。原实现声明成 `MppCtx* m_mpp_ctx`（= `void**`），
   于是 `control(m_mpp_ctx, …)` 把**指针变量的地址**当句柄交出去 —— 类型上能过
   （`void**` → `void*` 是隐式转换），行为上是把栈地址当对象用。这类错误**编译器不会吭声**，
   只有真跑才炸，而"没有任何调用方"正好让它永远不用真跑。
2. **`mpp_init()` 是 ctx 的"上电"**：`mpp_create` 只分配对象，`mpp_init(ctx, MPP_CTX_DEC, coding)`
   才完成角色与协议的绑定。原实现跳过了它 → 即使句柄指对了，`decode_put_packet` 也会失败。
   这类"缺一步"的 bug 在**只有一条路径、没有测试**的模块里存活成本极低。
3. **`FrameBuffer::data` 是 `uint8_t*[3]`（指针数组），不是缓冲区**。`FrameBuffer fb{}` 之后
   三个元素都是 `nullptr`，`memcpy(fb.data, src, n)` 的目标是**数组对象自身**（栈上 24 字节）
   → 100% 踩栈。正确做法是先 `fb.Allocate(w, h, NV12)` 拿到真实内存，再按**源 `hor_stride` /
   目标 `stride`** 逐行拷（NV12 的 UV 起点 = `hor_stride * ver_stride`，非 `w * h`）。
4. **循环没有出口**：取帧原实现是 `do { … if (timeout) { usleep(1000); continue; } … } while (ret == MPP_OK)`，
   `continue` 会跳过 `while` 的条件求值，于是"暂时没帧"= 每 1 ms 空转，且**永不退出**。
   这类写法在有帧时看起来完全正常，只在"没帧"时把线程钉死 —— 又一个"要真跑才暴露"的点。
5. **为什么能藏这么久（这是本条最值得记的部分）**：`decoder` 库本身在依赖闭包里、
   `libdecoder.so` 每天都产出、"编译 0 warning"，三条都是真的 —— **它们只证明"能编"，
   一点都不证明"能跑"**。这和 B45（一条断言红了两周没人管）是同一类认知错误：
   把"构建绿 / 测试绿"当成"代码正确"，而漏掉了"这段代码根本没被跑到"。

**解决措施**

| 层次 | 做法 |
| --- | --- |
| 类型 | `MppCtx* m_mpp_ctx` → `MppCtx m_mpp_ctx{nullptr}`；`mpp_create(&m_mpp_ctx, &m_mpp_api)`；头文件里写清「`MppCtx` 本身就是 `void*` 句柄」 |
| 生命周期 | `open()` 里补 `mpp_init(m_mpp_ctx, MPP_CTX_DEC, is_h265 ? HEVC : AVC)`（**自由函数**，不是 `MppApi` 成员 —— 第一次改我写成 `m_mpp_api->init(...)`，编译期就报 `MppApi has no member named 'init'`）；失败走 `close()` 回收 |
| 输出 | 新增 `EmitDecoded(frame, cb, arg)`：`FrameBuffer::Allocate(w,h,NV12)` → 逐行按 `hor_stride`（源）/ `out.stride[0]`（目标）拷 Y 与 UV → 回调期间有效、返回后自动 `Release`（RAII 语义与 pipeline 的池块视图一致） |
| 取帧 | 新增 `DrainFrames(wait_ms)`：`steady_clock` 截止时间 + `MPP_ERR_TIMEOUT` 时 `usleep(1000)` 有限重试；`frame == nullptr` **立即返回**；`info_change` 分支补 `MPP_DEC_SET_OUTPUT_FORMAT` + `MPP_DEC_SET_INFO_CHANGE_READY` |
| 工厂 | 在原文件末尾补 `create_decoder()`（rk3588）+ 新增 `decoder/null_decoder.cpp`（非 rk3588，`open()` 恒 false）—— 声明与实现闭环，调用方不再需要 `new MppDecoder` |
| 证据 | 新增 **T13** `scripts/tests/{t13_adapters.cpp,run_t13_adapters.sh}`：**编码 3 帧 → 收 Annex-B → 喂解码器 → 必须吐帧且尺寸对、Y 抽样非一色**；另加静态断言「`libdecoder.so` 必须导出 `create_decoder`」，让"声明了没实现"这种状态再也过不了 CI |

**验证**：`test_adapters` 10/10 PASS（`MppDecoder open success` + 640×480 回环），`make test` 11 个脚本全过，
`make` 零 warning；`src/platform/include/README.md` 里原来那句"`create_decoder()` 没有实现，别以为能调"已删除。

**面试怎么讲**

一句话 ——「**没被调用过的代码，不是"没问题的代码"，是"问题还没暴露的代码"**」。
我看到 `decoder_interface.h` 声明了工厂却 `grep` 不到实现，`MppDecoder` 编进 `.so` 却零调用方，
第一反应不是"补个工厂就完事"，而是"这条路径一次都没跑过，先让它真跑一次"。
跑之前先把三个必崩点讲清楚：`MppCtx` 已经是句柄（`void*`），多套一层 `*` 就等于把栈地址当对象，
而 `void**`→`void*` 是合法隐式转换，编译器不会拦；`mpp_create` 之后必须 `mpp_init` 才能 `control`；
`FrameBuffer::data` 是指针数组，`fb{}` 之后往里 `memcpy` 是踩栈 —— 得先 `Allocate` 再按 stride 逐行拷。
最后把"能编 ≠ 能跑"这件事变成机制：**编解码回环写成一个可执行的验收**（T13），
里面包含一条符号表断言，谁再把工厂删掉、或者让实现掉出编译，测试会立刻红。


---

## 2.49 B49 · 「格式看起来支持」不等于「能跑」：三平面 YUV420P 在 RK3588 上被派到 RGA2E，而 RGA2E 映射不了 dma-buf（2026-12-07）

**现象**

性能待办第 ② 项是「mp4 采集（三路 FFmpeg 软解）的 `yuv420p→NV12` 交给 RGA，省掉 `sws_scale`」，
`STATUS.md` §5.2 写着这步「仍占 ≈2~2.5 ms/帧」。照着做 T12 探针（真 dma-buf、真像素、CPU 写满源块）：

```text
[probe] YUV420P → NV12 1920x1080 1:1 返回=0
[probe]   err=improcess: IM_STATUS_FAILED(EIO/驱动失败)
```

看起来像"参数不对"（历史上的 `Invalid argument` 全是我自己 stride / 宽度传错），于是把能换的都换了一遍：

| 组合 | 结果 |
| --- | --- |
| MPP DRM `420P` → MPP DRM `NV12`（生产同款） | EIO |
| MPP DRM `420P` → dma-heap `system` NV12 | EIO |
| dma-heap `system` 420P → MPP DRM NV12 | EIO |
| dma-heap `system` 420P → dma-heap `system` NV12 | EIO |
| dma-heap `system-uncached` 420P → 同堆 NV12 | EIO |
| MPP DRM NV12 → MPP DRM **`420P`**（仅目标侧是 420P） | EIO |
| MPP DRM NV12 → MPP DRM NV12（对照） | 成功 |

**定位过程**

1. librga 只回 `IM_STATUS_FAILED`，没有更多信息 → 换 dmesg（`dmesg | tail`）：

   ```text
   rga: rga_mm_map_dma_buffer core[4] map dma buffer error!
   rga: Failed to map attachment, ret[-5]
   ```

   `core[4]` 是关键词：RK3588 有 5 个 RGA core（RGA3 的 4 个 + RGA2E 的 1 个），驱动会**按格式/操作
   能力**把任务派给其中之一。`ret[-5]` = `-EIO`，发生在 `dma_buf_attach/map_sg_table` 这一步。
2. 由此判断出：**三平面（planar）格式只有 RGA2E 支持**（RGA3 只吃半平面/打包格式），所以任务一定
   落到 core 4；而**本板 RGA2E 对 dma-buf 的映射是坏的** —— 三个缓冲源全试过都一样，换缓冲无用。
3. 这个根因往回一照，2026-11-11 那批「`imfill` / `imblend→NV12` / `imcvtcolor NV12↔RGBA` 全部 EIO」
   也有解释了：那些操作同样只能跑在 RGA2E 上。**当时写「不是参数错」是对的，但不知道为什么**，
   现在知道了。
4. 第二件事：就算能做，值不值得？用一次性探针量同一条 `sws_scale`（1920×1080，I420→NV12）：

   | 源 → 目标 | 平均 |
   | --- | --- |
   | 池块 dma-buf → 池块 dma-buf | 2.92 ms/帧 |
   | **malloc → 池块 dma-buf（= `transfer_frame()` 的真实情形）** | **0.53 ms/帧** |
   | malloc → malloc | 0.30 ms/帧 |

   慢的是**读** dma-buf（≈1.3 GB/s），**写很快**（≈11 GB/s）。mp4 路的源是解码器自己 `malloc` 的
   `AVFrame` → 本来就落在 0.53 ms 那一行，三路满帧合计 ≈0.05 核。**STATUS 里那句 2~2.5 ms 是从
   V4L2 那一路（源是相机缓冲）搬过来的**，属于"同一个词、不同链路"的串数。
5. 补一个反向验证（2026-12-07，`/tmp/probe_va.cpp`）：**"dma-buf 映射不了" ≠ "RGA 处理不了 420P"**，
   于是把唯一没覆盖的喂缓冲方式 `wrapbuffer_virtualaddr`（CPU 指针）也试了 —— 三用例、各自 fork：

   | 用例 | 缓冲 | 结果 |
   | --- | --- | --- |
   | `NV12(va) → NV12(va)`（对照） | `calloc`，va >4G | **成功**，像素与源一致，2.4~2.8 ms/帧（走 RGA3，有 IOMMU） |
   | `I420(va) → NV12(va)` | `calloc`，va >4G | dmesg `RGA_MMU unsupported memory larger than 4G!` + `scheduler core[4] unsupported mm_flag[0x8]!` → **librga 段错误，exit 139** |
   | `I420(va) → NV12(va)` | 显式 `mmap` 到 `0x10000000`/`0x20000000`（va 明确 <4G） | **一样失败、一样段错误** |

   ⇒ RGA2E 要的是**物理地址**，匿名页的物理页可能在 4G 之上，把 **va** 压到 4G 以下无效；只有
   物理连续低地址的 CMA 缓冲（`/dev/dma_heap/reserved`，root only）理论可行，但那要每帧先拷进
   CMA，比 0.53 ms 的 `sws_scale` 更慢 → 结论不变。**附带发现：librga 在这条失败路径上直接
   SIGSEGV（不是返回错误码）** —— 所以生产代码连"试一下、失败就回落"都不能做。

**根因原理**

1. **一个 SoC 上的多个 2D core 能力不同，驱动按能力派活**：`RK_FORMAT_YCbCr_420_P`（三平面）在
   RK3588 只有 RGA2E 收；**"格式在枚举/头文件里存在" ≠ "你手上这个 core 能跑它"**（与 §2.39
   「API 存在 ≠ 硬件支持」是同一类）。所以**看到 EIO 先看 dmesg 里的 core 号**，那才是"派给谁了"。
2. **同一种缓冲在不同 core 上的可映射性不同**：RGA3 支持 dma-buf 导入（也有 IOMMU，>4G 地址无所谓），
   RGA2E 在本板内核驱动上 `map_sg_table` 直接 `-EIO`，且**只认 4G 以下的物理地址**（所以换 CPU 指针
   也没用：va <4G 不代表物理页 <4G）。这不是我们传参的问题，换 MPP DRM / dma-heap / uncached / va
   四种喂法都一样的结果本身就是证据。
3. **性能数字必须"同链路"**：`sws_scale` 同一份代码，源在**缓存内存**和源在**dma-buf（不可 cache）**
   差 5.5 倍（0.53 vs 2.92 ms）。把别的链路测出来的毫秒数搬过来做决策，会把"不值得做的事"做成"必做"。
4. **读慢写快**是这类 DRM 映射的典型特征（写有 write-combining，读是逐字节 non-cacheable），
   所以"CPU 读一帧硬件缓冲"（色转 / 软处理）永远是贵的那一步，而"CPU 写一帧给它"相对便宜。

**解决措施**

1. **决策：不做**（生产代码零改动，`FfmpegCapture` 仍用 `sws_scale`，0.53 ms/帧）。要省这一步只能换
   MPP 硬解（出口即 NV12，色转"连存在都不存在"），那是另一件事。
2. **把结论钉成可执行断言**：T12 第 ⑦ 段改成**期望失败**的用例 —— 本板被拒 → PASS；哪天驱动/固件
   把 RGA2E 的 dma-buf 映射修好了 → **FAIL 并写明"请把色转接进 FfmpegCapture、本段改成像素+耗时断言"**。
   文档会过期，"翻红告警"不会。
3. **写进离代码最近的地方**（不是只写在 history 里）：`rga/README.md` §4 实测表 + §5 硬约束第 6 条、
   `rockchip_rga.cpp` 顶部实测表（把两条 EIO 归到同一根因）、`rga_interface.h` 的 `YUV420P` 枚举注释、
   `ffmpeg_source/README.md` §3-6、`STATUS.md` §5.2（② 改成"已定案不做"并纠正 2.4 ms 的来源）。
   理由：**枚举值是合法值，不加注释就一定会有下一个人再试一遍**。

**面试怎么讲**

一句话 ——「**EIO 不一定是参数错，先问'这个活派给了哪个 core'**」。
我会这样讲完整：想省掉 mp4 路的一次色转，先写探针，得到 EIO；按以往经验先怀疑自己（stride、宽高
偶数、缓冲类型），于是把三种缓冲 × 源/目标两个位置全排列试了一遍 —— 全 EIO，这就把"参数错"
排除了。转去看 `dmesg`，一句 `rga_mm_map_dma_buffer core[4] map dma buffer error!` 把问题变成
"为什么是 core 4"：RK3588 是 4×RGA3 + 1×RGA2E 的异构 2D 引擎，三平面格式只有 RGA2E 收，而本板
RGA2E 的 dma-buf 映射是坏的。结论是硬件做不了。
更值钱的是后半段：**做之前先量清楚能省多少**。同一个 `sws_scale`，源在 `malloc` 上 0.53 ms，
源在 dma-buf 上 2.92 ms —— 因为读不可 cache 的 DRM 缓冲只有 1.3 GB/s。而我们真正要改的那条链路
源本来就是解码器的 `malloc` 缓冲，所以"待优化项"的 2.4 ms 从根上就不成立（那是相机链路的数字）。
最后**把结论变成机制**：测试里留一条"期望失败"的断言，条件一变就翻红并告诉你下一步做什么 ——
文档会烂，测试不会。


## 2.50 B50 · 「`BUFFER_FULL` 不是错误，`MPP_OK` 也不代表有帧」：逐包喂硬解时一帧都出不来（2026-12-07）

**现象**

新建「mp4 只 demux → 编码包 → MPP 硬解」的回环探针（T14）。静态部分全绿、`FfmpegCapture` 的
`read_packet()`/`extradata()` 断言也全绿，只有最后两条红：

```text
[PASS] 9. MPP 硬解出帧（mp4 → 编码包 → 硬解回环跑通）   ← 实际是 FAIL
mpp_err: decode_put_packet ret:-1012                       ← 刷屏
[FAIL] 10. 解码尺寸 = 流分辨率 1920x1080
[FAIL] 11. 解码画面有内容（Y 抽样不是一色）
```

关键迷惑点：**`MppDecoder::decode()` 每次返回 `true`**（调用方以为送进去了），而**解码回调一次都没被调**。
同一份 `MppDecoder` 在 T13 的「编码 3 帧 → 整块喂进解码器」回环里是绿的 —— 所以第一反应会怀疑
「mp4 的包格式不对（Annex-B？参数集？）」，而不是解码器本身。

**根因原理（两个独立 bug 叠在一起）**

1. **输入端口是有界的：`MPP_ERR_BUFFER_FULL(-1012)` = 背压，不是错误。**
   `mpp_init(ctx, MPP_CTX_DEC, …)` 内部把解码器的输入 port 建好：`mInputTaskCount = 4`（4 个 task）
   且 `mInputTimeout = MPP_POLL_NON_BLOCK`（`mpp.c` 的 `mpp_init`）。于是
   `mpp_put_packet → mpp_poll(mInputPort, MPP_POLL_NON_BLOCK)` 只要 4 个 task 都被解码线程占着，
   `mpp.c` 立刻设 `ret = MPP_ERR_BUFFER_FULL;` 返回 —— **一毫秒都没等**。
   原实现把它当致命错误：

   ```cpp
   ret = m_mpp_api->decode_put_packet(m_mpp_ctx, pkt);
   mpp_packet_deinit(&pkt);
   if (ret != MPP_OK) { mpp_err(...); return false; }   // ← 这里
   ```

   T14 是**逐包喂**（一包 ≈ 33 ms 一帧），40 包只有前 4~5 包进得去，IDR 之后的 P 帧全被丢；
   更糟的是上层拿到 `false` 别无选择（包已经不在自己手里了），只能继续喂下一包 → **越喂越丢**。
   官方 `mpi_dec_test` 的写法就是 `do { ret = decode_put_packet(ctx, pkt); } while (ret == MPP_ERR_BUFFER_FULL);`
   —— 「满了就等一等再塞」才是这个返回值的语义。

2. **输出端口默认非阻塞：没有帧时返回的是 `MPP_OK` + `frame == NULL`，不是 `MPP_ERR_TIMEOUT`。**
   同一个 `mpp_init` 把 `mOutputTimeout` 也设成 `MPP_POLL_NON_BLOCK`。`mpp_get_frame` 在输出 list
   为空时的分支是 `*frame = NULL; return MPP_OK;` —— **成功**。原实现（上一轮改成的 `DrainFrames`）：

   ```cpp
   ret = m_mpp_api->decode_get_frame(m_mpp_ctx, &frame);
   if (ret != MPP_OK && ret != MPP_ERR_TIMEOUT) { ... }
   if (!frame) return;          // ← 第一次「暂时没帧」就整体退出
   ```

   `decode()` 是「put 一次 → `DrainFrames(50)`」，而 MPP 解码是**异步**的：put 成功那一刻帧还在
   解码线程里。`!frame` 立刻 return ⇒ **`wait_ms` 参数从来没生效过**，等价于每包都「问一句有没有帧，
   没有就走」。逐包喂的链路里没有第二次机会 → 帧数恒 0。
   （对比 T13：一次 `decode()` 里塞 3 帧、再等帧；且 `MPP_ERR_TIMEOUT` 分支之前被误当成唯一
   「没帧」表征，`!frame` 这条恰好被「已经取到过帧」的场景掩盖。）

**为什么 T13 绿、T14 红（这才是它藏得住的原因）**

| | T13 编→解回环 | T14 demux→硬解 |
| --- | --- | --- |
| 喂法 | 编码器回调里攒 3 包，**一次性**送进 `decode()` | demux 循环 **逐包** `decode()`，40+ 包 |
| 输入 task 压力 | 3 包 < 4 个 task，永远不 `BUFFER_FULL` | 包速率≈帧率，长期贴着 4 个 task 打满 |
| 取帧时机 | 送完之后调用方还继续喂，总有一次撞上帧已就绪 | 每包只问一次，没有「下一轮」 |

两个 bug 都只在**持续逐包喂**时暴露：`BUFFER_FULL` 需要「输入长期满」，`wait_ms` 失效需要
「put 与 get 之间帧还没解完」。T13 的规模刚好把两者都绕开了。

**解决措施**

1. `SendPacket()` 抽出「送一包」并改成**有界重试**（`rk_mpp_decoder.cpp`，`kPutRetryMs = 200`：
   1080p30 一帧 33 ms，4 个 task 最长约 1 帧周期，200 ms 留足余量）：

   * 每轮**重新** `mpp_packet_init(&pkt, data, len)` —— 上一轮的包已被 MPP 消费，不能复用；
   * `ret == MPP_OK` → 成功；`ret != BUFFER_FULL` → 真错误，打日志返回 false；
   * `ret == BUFFER_FULL` → 先判 deadline，超时才认输并**打印丢了多少字节**
     （`input queue full for >200 ms, drop N bytes`），**不把调用方永久挂住**；
   * 未超时就 `DrainFrames(0)`（顺手把已就绪的帧取走，既让输出侧不堆积、也让上层更早看到画面）
     + `usleep(1000)` 再试。
   * 包体生命周期是安全的：`mpp_packet_init` 建的是「无 buffer 的包」，`mpp_put_packet` 走
     `mpp_packet_copy_init` 把数据拷进 MPP 内部 pool，所以 put 完立刻 `mpp_packet_deinit`、
     调用方的 `std::vector` 下一行析构都没问题。

2. `DrainFrames(wait_ms)` 改成语义正确的两段式：**第一帧**允许等到 `deadline`（这才是 `wait_ms`
   的真实语义），**一旦取到过帧**（`got_any`）就不再等 —— 后续「暂时没帧」直接返回，否则每个
   空包都白等一个 `wait_ms`，会把实时链路按 `wait_ms/包` 拖慢。同时把「没帧」的两种表征都算进去
   （`MPP_ERR_TIMEOUT` 或 `MPP_OK + !frame`），并在每轮 `mpp_frame_deinit(&frame)` 之后
   **显式 `frame = nullptr`**（deinit 后指针悬空，不清会在下一轮把野指针交给 `EmitDecoded`）。

3. `open()` 的日志按参数打 `H264`/`HEVC`（原来写死 `HEVC`，T14 走 H.264 时日志把人往错方向带）。

4. 把结论钉进 T14（`scripts/tests/run_t14_demux_mpp.sh` + `t14_demux_mpp.cpp` 12 条断言）：
   逐包喂 40+ 包必须出帧、尺寸 = 流分辨率、Y 抽样非一色、`set_extradata()` 预热后剥掉内联
   SPS/PPS 仍能解、旧的软解路径 `open()+read_frame()` 不回归。

**面试怎么讲**

一句话 ——「**厂商 API 的返回值要先分清哪一类是'正常反馈'**：`BUFFER_FULL` 是背压不是错误，
`MPP_OK + NULL` 是'暂时没有'不是'成功拿到'」。

完整版：现象是 `decode()` 全 true、回调 0 次，先排除「包格式不对」（T13 同一解码器是绿的）。
读 MPP 源码看到 `mpp_init` 把输入/输出 port 都设成 `MPP_POLL_NON_BLOCK`、输入只有
`mInputTaskCount = 4` 个 task，于是两个坑一起浮出来：写侧把背压当致命错（照官方 `mpi_dec_test`
改成有界重试），读侧把「暂时没帧」当「别等了」（改成第一帧等 deadline、之后非阻塞排空）。
再加一条工程判断：**重试必须有界**，真卡死时打丢包字节数返回 false，而不是把调用方挂死；
**顺手取帧**则是把等待时间利用起来，而不是纯 sleep。
最后把两种规模都写进验收：T13 证明「能解」，T14 证明「持续逐包能解」—— 只留小规模那条，
这两个 bug 会一直绿着。

## 2.51 B51 · 「画面问题」不一定是画图那一层：三个同源缺陷（时间戳单位 / 帧边界 / 行对齐）（2026-12-08）

**现象**

用户报 P0：「**0 通道镜头移动，会出现底部横条纹闪烁**」。这一路是
`dev:/dev/video0`（640×480 YUYV@30）→ RGA 色转+3×/2.25× 放大到 1920×1080 → OSD 标题 →
H.265(FIXQP33/4096k) → RTSP。现象只在**画面/镜头在动**时明显，静止时几乎看不出来。

**关键判断：先别改代码，先问"哪一级是脏的"**

"底部 + 运动才显"这个组合能对上**至少六种**完全不同的机制（源帧丢包、RGA 少写底部行、
RGA 残留上一帧、编码器越界读、池块别名竞争、播放端丢帧），改错一级就白改。
所以逐级做**可判定的测量**（结论全部是"这一级干净"）：

| 级 | 判定方法 | 结论 |
| --- | --- | --- |
| V4L2 | 90 帧打 `bytesused` / `flags` / `sequence` | 满帧 614400、`ERROR` 帧 0、跳号 0 → 源完整 |
| RGA | 目标帧预填 0xAA，blit 后逐行数残留 | Y 1080 行 + UV 540 行**全写满** → 不是"少写底部" |
| RGA（时域） | 60 帧算每行帧间差 | 底部 `temporal≈0.47`（≠0）→ **不是**残留上一帧 |
| RGA（结构） | 同源 sws 对照：梳状度 / 行均值剖面 / 自相关 | RGA ≈ sws（2.76 vs 2.48、剖面逐项一致）→ 无隔行横带 |
| 编码器 | 「底部 16 行 Y=60」标记 + 8 帧编解码 | 底部仍是 60 → 1080 非 16 对齐**没把画质弄坏** |
| 编码器（运动） | `2.mp4` 40 帧编→解，逐 64 行比对 | 最大误差 2.35（在**顶部**）→ 保真 |
| MPP 缓冲 | 3 线程抢同尺寸块涂 0xA5 + 主线程编 30 帧 | 零异常 → `put` 早于 `encode_put_frame` 安全 |
| 生产流 | 录 4 路里的 ch0 → 解码 | 无 slice/参考帧/截断错误，1024 行 CTU 边界无突变 |

**根因原理（三个同源缺陷，都在"帧边界"和"单位"上）**

1. **时间戳单位错，时间轴被压成 1 ms/帧。** `PushNode::sendFrame()` 里
   `smooth_pts_us = frame_index_ * frame_interval_us_`（`1000000/fps`，**微秒**），
   直接传进 `zlm_rtsp_input_encodeData()` → `mk_media_input_h265(media, data, len, dts, pts)`
   —— ZLMediaKit 的 C API 这两个参数是**毫秒**。实测录下来的流：相邻帧只差
   **90 tick（90 kHz 时基 = 1 ms）**，应为 2970 tick（33 ms），并出现**重复 dts**
   （`31 >= 31`、`92 >= 92`…，ffmpeg 报 *non monotonically increasing dts*）。
   播放端拿到一条"几乎不走、还偶尔原地踏步"的时间轴，只能按到达时刻渲染 + 丢弃重复项，
   **画面运动时**丢帧造成的"上半幅新、下半幅旧"就显出来了；静止时新旧一样，看不出。
2. **帧边界按 packet 算，而不是按帧算。** 同一个 `sendFrame()` 上方注释已经写明
   「一帧可能由多个 MPP packet 组成」（录制路径也是这么拼的），但**推流路径是每包一推**，
   且 `frame_index_` 每包 +1。当前 1080p30 实测 1 包/帧（所以平时看不出来），一旦编码器
   按切片/SPS-PPS 拆包，同一个画面的**上半幅与下半幅会变成两个"帧"分别带时间戳送出去**
   —— 播放端先渲染上半幅（下半幅是上一帧残留）、再渲染下半幅，形态正是"底部横条纹闪烁"。
3. **行对齐差了 8 行，编码器读到缓冲之外。** `open()` 把 `prep:ver_stride` 设成画面高
   （1080），`encode()` 又 `mpp_buffer_get(NULL, &buf, stride*1080*3/2)` + 一次性 memcpy，
   而 H.264 宏块行 / H.265 CTU 行都按 **16 行**对齐读取 —— 1080 不是 16 的倍数（1088 才是）。
   于是最后一行 CTU 越界读 8 行 Y + 4 行 UV（1080p 共 **23040 字节**），读到的是 MPP 组里
   别的缓冲的残影。本机实测这条**没有**污染可见画面（越界那几行不在 picture 内、被
   conformance window 裁掉），但它把"边界行内容"交给运气 —— 一旦 MPP 内部布局/版本变化，
   底部就会翻车，属必须堵的隐患。

**解决措施**

1. 推流改**按帧**推：`sendFrame()` 只把 packet 追加进 `pending_encoded_`（录制与推流共用一份
   累积），`enc_->encode(fb)` 返回后调新增的 `push_frame_to_rtsp()` —— 每帧一次、
   推的是**整帧** Annex-B。
2. 时间轴改**毫秒 + 精确换算**：`pts_ms = frame_index_ * 1000 / fps`（整数运算，30 fps →
   0,33,66,100,133…，严格单调且不累积截断误差）；`frame_index_` 只在 `push_frame_to_rtsp()` 里
   **按帧**自增。仍然不用系统时钟（CLOCK_REALTIME 跳变会让时间轴回退）。
3. 编码器把对齐**收成一处**：`m_hor_stride = align(w,128)` / `m_ver_stride = align(h,16)`，
   `prep:hor_stride/ver_stride` 与 `mpp_frame_set_hor_stride/ver_stride` 用同一对值；
   缓冲按 `hor*ver*3/2` 分配，**逐行逐平面**拷贝（源 stride ≠ hor_stride、源高 < ver_stride
   都不再错位），padding 列与尾部 padding 行先填「标准黑」（Y=16 / UV=128），
   让界外读到的是确定值而不是别的链路残影。

**验收**（细节 TESTLOG §5.84）

- 时间轴：181 包 / 6.01 s ≈ 30 fps，步长 `2970×119 / 3060×60 / 720×1`，**非正步长 0**，
  `ffmpeg -loglevel verbose` 无 `non monotonically increasing dts`（修前是 90 tick + 满屏重复告警）。
- 编码保真不变：40 帧真实运动 `101380` 字节、逐 64 行最大 2.35、均值 1.06（与修前同尺寸）；
  底部 16 行标记仍为 60。
- 回归：`make` RC=0、`make test` RC=0（12 脚本、0 条 `[FAIL]`）。

**面试怎么讲**

一句话 ——「**"画面底部有问题"先别改画图那一层**：把'底部 + 运动才显'翻译成可判定的量
（行是否被写、是否随时间更新、与参考实现的差），一级一级排除，剩下的那一级才是根因」。

完整版：这题的价值不在最后那三行改动，而在**取证顺序**。我先给目标帧预填哨兵证明
"RGA 写满了 1080 行"，再用 60 帧的逐行帧间差证明"底部一直在更新"（排除残留上一帧），
再用同源 `sws_scale` 的梳状度/剖面/自相关对齐（排除隔行横带），接着用"底部 16 行标记"
和 40 帧真实运动内容证明编码器保真 —— 每一步都能**证伪**一个假设，而不是靠看画面猜。
真正的缺陷是在推流侧被**量化**出来的：录一段流用 `ffprobe` 看 `pts` 步长，只有 90 tick
（1 ms）而应为 2970 tick（33 ms）+ 重复 dts，于是"ZLM 的 dts/pts 单位是毫秒、我们喂的是微秒"
一眼就定住了；顺着看代码又发现 `frame_index_` 按 packet 自增（一帧多包就会把下半幅拆成
新的一帧 —— 这才是用户描述形态的直接对应物），以及 `ver_stride=1080` 未 16 对齐的越界读。
收尾还做了一次实验：3 线程抢 MPP 缓冲 + 主线程编码，证明"`mpp_buffer_put` 早于
`encode_put_frame`"是安全的（帧持引用）—— **该不动的地方就别动**，也是结论的一部分。

---

## 2.52 B52 · 「延迟好几秒钟」不是时钟漂移，是**起播落后** = IDR 间隔：`push.gop` 从没接进编码器（2026-12-08）

**现象**

时间戳单位修完（§2.51）之后，用户反馈「延迟非常高，几乎好几秒钟」——注意这是**修好之后反而更明显**，
所以不能简单归因成"新 bug"，要先分清「本来就有的落后」和「这次引入的」。

**测量方法（这次选对方法本身是关键）**

`ffmpeg -t N -c copy -f null -` 拉满 N 秒媒体，用**墙钟**量它花了多久，`落后量 = N − 墙钟耗时`：

- 落后量 > 0 → 客户端要"追赶"，即媒体时间轴比真实时间快（漂移）；
- 落后量 < 0 → 客户端**一开始就落后**，收到第 N 秒的内容时真实世界已经过去更久。

**4 分钟长跑（gop=30 已接通）**：`-0.14 / 0.64 / 0.40 / 0.77 / 0.55` 秒，**不随运行时间增长**；
同时实测 29.8 fps、首尾 pts 跨度 45 ms（≈1.5 帧，管线内无积压）。
→ **证伪"时钟漂移"**：媒体时钟斜率实测 **1.01×**（6.01 s 媒体 / 5.95 s 墙钟）；
若真有漂移，这个量会随运行时长线性变大，而它没有。

**但这个指标量的是「斜率」，不是「起播偏移」——A/B 之后必须承认这一点**

把 `gop` 换成 150 再跑同一套（两条腿各用独立端口 8560 / 8570，先 `ss -lnt` 自证端口空闲，
起服务后 `grep 'server create fail'` 自证没被别的实例占坑）：

| 腿 | #1 | #2 | #3 | #4 |
| --- | --- | --- | --- | --- |
| gop=150 | +0.788 s | +0.012 s | −0.023 s | −0.048 s |
| gop=30 | +0.662 s | +0.011 s | −0.050 s | −0.003 s |

两条腿**几乎一样**，只有第一条（刚起完服务）多出 ~0.7 s。原因在量法本身：
`-t 5` 让 ffmpeg 从**它收到的第一帧**起算 5 秒媒体——而"第一帧是流里的第几秒"它不知道，
所以这个量算的是"媒体时钟比墙钟快还是慢"，不是"画面比现实晚多少"；
那 ~0.7 s 是「服务端补缓存 + TCP 建链」的一次性开销，与 GOP 无关。

所以结论必须分两层写：

- **量出来的**：媒体时间轴 1:1、不漂移、不随运行时长累积（这条硬结论不变，也是"延迟不会越来越大"的证据）；
- **量不出来的**：客户端"接上那一刻画面落后几秒"。它需要**画面里有时间基准**才能量，
  本链路没有（相机对着静态场景）⇒ 只能给**结构上界**：播放端必须从 IDR 起解码，
  落后 ≤ 一个 GOP；ZLM 额外补多少缓存由它自己的 gop cache 配置决定。两者都随 gop 变小而变小，
  但"这台播放器到底晚几秒"要用户在画面里放个秒表才能核（见下方"边界"）。

**三次"看起来是 2.5~3 s"的测量为什么作废（教训比结论值钱）**

| 那次测量 | 报出的落后 | 作废原因 |
| --- | --- | --- |
| `ffprobe format=duration` | +3.00 s / +2.57 s | 那两个实例启动日志有 `rtsp server create fail code:-99` —— 8550 被**另一个残留 `evs_media`** 占着，我们拉到的是**别人进程的流**（`/tmp/lat_A.mp4` 里 690 帧 / 22.99 s 媒体只用了 20.04 s 墙钟 = 34.4 fps，根本不是配置里的 30 fps） |
| `ffmpeg -progress pipe:1` 采样 | +0.6 ~ 1.8 s | `-progress` 走管道有缓冲，采样点与真实进度不同步；`-t N -c copy -f null -` + 墙钟更可靠 |
| 混用"某次 3 s"当成基线 | — | 上面两类数字被混在一条结论里，掩盖了"常数 vs 增长"这个唯一能区分漂移与起播落后的判据 |

**根因原理（到函数级）**

`src/platform/encoder/rk_mpp_encoder.cpp::open()`：

```cpp
mpp_enc_cfg_set_s32(cfg, "rc:gop", fps * 5);   // 写死 150 帧 = 5 s @30fps
```

而 `config/push.json` / `config/node.json` 里明明白白写着 `"gop": 30`：`PushNode::start()`
把它读进 `m_gop` 就再没往下传（`module_push.h` 的注释甚至写着"预留未生效"）。
链路是断的，但**看不出来**——配置有值、日志不报错、码流也正常，只是 I 帧每 5 s 才来一个。

为什么"只影响延迟、不影响流畅度"：RTSP/RTP 客户端**只能从 IDR 起解码**（P 帧要参考，半路接进来解不了），
所以 ZLM 给新客户端补发的是「**上一个 IDR 之后的缓存**」。于是：

- 客户端连上的那一刻，画面已经是 `[0, gop)` 秒前的世界，**起点落后 = 0 ~ gop（均匀分布，均值 gop/2）**；
- 之后媒体时间轴与真实时间 1:1 前进（实测 1.01×），**这个落后量永远追不回来** ——
  播放器会一直"播缓存里的历史"，直播延迟 = 起播落后，恒定不变；
- **结构上界**（不是实测值）：gop=150 → 落后 `≤ 5 s`；gop=30 → 落后 `≤ 1 s`。
  为什么只写"上界"：客户端实测（下面 A/B 表）能证明时钟 1:1、不漂移，但量不到这个偏移的绝对值
  —— 需要画面里有时间基准，见 §"边界"。

**为什么"昨天之前不觉得"**：§2.51 修之前，推流时间戳是**微秒当毫秒**（每帧只前进 1 ms），
媒体时间轴比真实时间慢 33 倍 → 播放端为了追真实时间只能**丢弃/跳帧**，那个"跑飞的时间轴"把起播落后
掩盖掉了；时间戳一改对，缓存就按正确节奏播出，起播落后原样暴露。所以这不是"改坏了"，
而是**改对之后一个一直存在的缺陷变得可见**——这类现象最容易被误判成回归。

**解决措施**

1. `src/platform/include/encoder_interface.h`：`EncoderInterface::open()` 增第 6 个参数 `gop`（单位**帧**，
   `<=0` → 用 `fps` 兜底 = 1 s），语义写进接口注释（"GOP 上限决定了直播起播落后的上限"）。
2. `rk_mpp_encoder.{h,cpp}`：新增 `m_gop`，`rc:gop` 用它；启动日志打成 `gop=30(1000ms)` 便于现场核对。
   同批补齐 `ffmpeg_encoder`（`AVCodecContext::gop_size = gop>0?gop:fps`）与 `null_encoder` 签名。
3. `module_push.{h,cpp}`：把 `config` 的 `gop`（缺省 30）真的传进 `open()`，启动日志打出来；
   删掉"预留未生效"的注释。`scripts/tests/t13_adapters.cpp` 同步 6 参调用。
4. 现场判据（两条，都能在板端一条命令跑完）：
   - `ffprobe -show_packets` 数 I 帧间隔直方图 → gop=30 应得 `30`（A/B 实测：gop=150 得 `150`、gop=30 得 `30`）；
   - 抓一段落到文件后看**首包是不是关键帧** + 关键帧 `pts` 间隔 → 实测**首包即 IDR**、间隔精确 `1.000 s`。

**边界（写明没做，含一处自我修正）**

- 本轮把 gop 接到 **1 s** 就停：再往小（如 0.5 s）能进一步压低起播延迟，但码率会明显上升
  （IDR 帧比 P 帧大数倍），要按带宽预算单独定，不能顺手改。
- **客户端"绝对晚几秒"我没量出来**：`-t N -c copy` 量墙钟只能证明**时钟不漂移**（斜率 1.01×），
  量不到"接上那一刻落后多少"——因为 ffmpeg 把首包 `pts` 重定基到 0（`-copyts` 也一样，实测首包 `0.023`），
  而画面里没有时钟当基准。要量它，请把**手机秒表放进镜头**，截图对比"秒表读数 vs 系统时间"，
  改 gop 前后各测一次；这条留给用户侧做，因为它同时包含**播放器**（VLC / 网页 / ZLM 自带 WebRTC 播放页）
  的 jitter buffer —— 那一层几百 ms ~ 数秒不等，不在本仓库。
- 理论上还应确认「用户那次"好几秒"到底来自 GOP 还是播放器」：本轮 A/B 显示服务端给客户端补的缓存
  在两种 gop 下都只有 ~0.7 s（一次性），也就是说**服务端侧并没有"好几秒"的来源** ⇒
  若用户侧仍看到好几秒，嫌疑优先转向播放器缓存 / 网络，而不是编码参数。

**面试怎么讲**

一句话 ——「**"延迟高"先分两问：它会不会随时间变长（漂移）？接上那一刻是不是就已经落后（起播落后）？
后者由 I 帧间隔决定，因为直播流只能从 IDR 开始解码。**」

展开：我用 `-t N -c copy` 量墙钟做 4 分钟长跑，落后量在 0.4~0.8 s 抖动而**不线性增长**，
媒体时钟斜率 1.01×，"漂移"被证伪；于是去找"什么决定起点"→ 只有 IDR 间隔 → `grep rc:gop`
看到写死的 `fps*5`，而配置里的 `gop: 30` 只被解析、没被使用（**配置项存在 ≠ 生效**，这是最容易骗过自己的
一类 bug：有值、不报错、码流也正常）。修完用 `ffprobe` 数 I 帧间隔直方图（150 → 30）、
抓流看首包是不是 IDR、关键帧间隔是不是 1.000 s。
**这条线最值钱的部分是"我作废了自己四次测量"**：一次是端口被残留进程占着（`code:-99`）拉到别人的流
（34.4 fps 对不上配置的 30）；一次是 `-progress` 管道采样有缓冲偏差；A/B 之后又发现
`-t 5` 这个指标**量的是斜率不是偏移**，两种 gop 下结果一样 —— 于是把结论降级成"能量什么就说什么"，
绝对延迟改用"秒表进画面"交给用户侧。**测量工具必须先自证"测的是我这条流、测的是我以为的那个量"**，
否则一个假数字会把人带去查时钟、查编码器，而真凶只是一根没接的配置线。

## 2.53 B53 · 「运动时才有横条纹」不是解码没对齐：编码器输入缓冲是 MPP 默认组（可能 cached），CPU 写完没同步（2026-12-08）

**现象**

延迟（§2.52）修好之后用户报：「延迟好了很多，但这个条纹还存在，**只要镜头移动、场景变的地方就会有横条纹**」，
并猜「会不会是硬解没对齐」。

这个描述里有**两个可直接用的判据**：① 只在**运动**时出现；② 出现在**场景变化的地方**。
第 ① 条把「静态信号链问题」全排掉（坏行对齐、色彩错位、pitch 算错这些**每帧都在**），
指向「新数据没到/旧数据还在」。

**第一步：先证伪用户猜的「硬解没对齐」（三条独立证据）**

1. **编码器输出本身干净**：把 `config/2.mp4`（1080p30、含运动画面）走同一套编码器（h265 / gop=30 / FIXQP qp=33）
   → `record` 落成 mp4 → 用 **软件解码**抽帧看，运动的手部/瓶身边缘都没有横条。
   （这条能成立的前提是「落盘的是编码器输出、绕开播放器与网络」，所以它只证伪**编码/封装**这一层。）
2. **池块内存不会读到旧行**：`src/common/frame_mem.cpp:32` 池块显式走 `MPP_BUFFER_TYPE_DRM`，
   该映射**非 cacheable**（文件里原有注释就是这么写的），编码器从 CPU 读它不存在缓存陈旧。
3. **采集侧不会边写边读**：`v4l2_capture.cpp` 的 RGA 路径是 `improcess(..., IM_SYNC)` 同步返回，
   `VIDIOC_QBUF` 在转换**完成之后**（`:299` / `:352`），相机不会覆盖正在转换的缓冲。

另外「硬解没对齐」这条**在物理上也解释不了现象**：pitch/stride 错是整幅斜切或固定位置错行，
与「画面动没动」无关。

**第二步：把现象复现成可判定的数据（关键：必须有人动镜头）**

相机在**静态场景**下拍不出这个 bug —— 我先拍了 20 s，段大小 59~79 KB、P 帧只有 100~250 字节，
帧间差分≈0，什么都看不出来。请用户**平移镜头 15 秒**后，`record` 的 fmp4 段大小从 **76 KB 涨到 719~805 KB**
（涨 10 倍）说明真拍到了运动。

抽帧看（软解、`-c:v mjpeg -q:v 2`）：画面上散布 **1~2 像素高、几十像素宽的暗色横条**，
平坦的墙面/天花板上尤其明显。**关键一击**：抽到 gop 边界上的 **I 帧（帧内编码、不参考任何前一帧）**
—— 横条**同样存在** ⇒ 与运动补偿/参考帧/解码器 DPB 都无关，问题在**编码器吃进去的像素**或它读到的内存。

**第三步：用客观指标做 A/B（肉眼会骗人，`YMIN` 不会）**

取一块固定的墙面区域（`crop=700:400:1150:150`），逐帧统计亮度最小值 `YMIN`
（墙上凭空冒出暗条，`YMIN` 必然被拉低）：

| 采集 | 墙面 `YMIN`（连续 20 帧） |
| --- | --- |
| 改前 | `82 82 90 90 89 89 89 94 99 99 96 99 98 94 85 86 84 85 83 78` ← 抖 17 级 |
| 改后 | `84 84 84 … 84`（另一段 `83 83 … 83`）← **一帧都不抖** |

**根因原理（到函数级）**

`src/platform/encoder/rk_mpp_encoder.cpp::encode()`（改前）：

```cpp
ret = mpp_buffer_get(NULL, &buf, y_bytes + uv_bytes);   // 传 NULL！
...逐行 memcpy 整帧（1080 行 Y + 540 行 UV，约 3 MB）...
mpp_frame_set_buffer(frame, buf);
ret = m_mpp_api->encode_put_frame(m_mpp_ctx, frame);     // 交给 VPU
```

`mpp_buffer_get` 的 `group` 传 `NULL` 时，MPP 会**自己按内核默认优先级建一个组**
（`mpp_buffer.h` 注释：kernel ≥ 5.10 的优先级是 `MPP_BUFFER_TYPE_DMA_HEAP > DRM > ION`）。
dma-heap 的 `system` 堆在 RK3588 上**可能是 cached 映射**，而我们**从来没做过任何 cache 维护**
（头文件里 `mpp_buffer_sync_end()` 就是干这个的，改前一次都没调）。

于是时序变成：

1. CPU `memcpy` 把 3 MB 写进缓冲 —— 数据落在 **D-cache** 里，标脏，**尚未写回**物理内存；
2. `encode_put_frame` 把 frame 交给 VPU（硬件编码器）；
3. VPU 用 **DMA 直接读物理内存** —— 读不到还在 cache 里的新数据，读到的是**上一帧的旧行**；
4. 编码器就把「旧行 + 新行」混在一起的画面编进码流 → 解码出来是**散落的横条**。

为什么**只在运动时**看得见：静止画面里「上一帧那一行」和「这一帧那一行」内容相同，
读到旧数据**等于没读错**，所以画面完全正常 —— 这是这类 bug 最难判的地方
（它在静态场景下**正确地**呈现了一个**错误**的状态）。

为什么**编码器输入这条路**比池块危险：池块的 DRM 映射是**非 cacheable**（`frame_mem.cpp` 的注释专门写了
「DRM 缓冲默认不是 cacheable 映射，CPU 写完 VPU 直接可见」），而这里换成了 MPP 默认组，
`frame_mem.cpp` 里那条**为 DRM 成立**的前提被悄悄打破了。同类坑在仓库里已经记过一次：
BUG_CASES §2.39（`rknn_create_mem` 是 cacheable，必须 sync）—— **同一台 SoC 上「谁分配、谁 sync」的规则换了分配者就失效**。

**解决措施**

`src/platform/encoder/{rk_mpp_encoder.h,.cpp}`：

1. `open()` 里显式建一个**编码器自持的 DRM 缓冲组**（`mpp_buffer_group_get_internal(&m_frm_grp, MPP_BUFFER_TYPE_DRM)`
   + `mpp_buffer_group_limit_config(m_frm_grp, 0, 0)`），与池块 `frame_mem.cpp` **同类型**（非 cacheable）；
   建组失败不致命，`m_frm_grp` 保持 `nullptr` 时 `mpp_buffer_get(nullptr, …)` 语义等同旧代码。
2. `encode()` 改成从 `m_frm_grp` 取块；拷完后、交 VPU 前**显式 `mpp_buffer_sync_end(buf)`**
   （DRM 非 cacheable 上是空操作；一旦哪天退回 cached 映射，这一步是**必需**的）。
3. `close()` 与 `open()` 的两条失败分支都 `mpp_buffer_group_put()`（§2.4 的「取到的东西所有失败分支都要还」，
   否则每次重开编码器漏一个组）。

**验收**

- 同工况 A/B（同上表）：固定墙面 `YMIN` 抖动 17 级 → **恒定**；
- `make` **RC=0**；`make test` **RC=0**（12 脚本、`[FAIL]` 0 条），日志 `/tmp/mt_after_fix2.log`；
- 采集端健康度不变：29.81 fps、`vi8≈1.8 ms`、`rtsp8≈7.1~7.9 ms`。

**边界（写明没做）**

- **没有单独归因**「是换组治好、还是 `sync_end` 治好」：两处一起上的 A/B 只证明**这套改动之后暗条消失**；
  要拆开得各跑一版，本轮按"最小可用修复"处理（两处都是 MPP 官方 `mpi_enc_test` 的既有做法）。
- **快速平移 + 高细节内容仍有横向拖影**（用户笔记本屏幕上播放的电影画面）：那是 FIXQP `qp=33` 下
  运动补偿失败 + 量化偏粗的正常编码损失，属于**画质参数**问题（降 QP / 提码率 / 换 CBR-VBR 可解），
  与本次的 cache 陈旧**不是一回事** —— 区别看**平坦区**：cache 陈旧会在纯色墙面上凭空造暗条，
  量化损失只出现在纹理/边缘处。
- 顺带发现但**没改**（避免顺手修，见 §2 第 7 条）：
  ① **ch0 实际是 `YUYV 640x480` 采集再被 RGA 放大 3 倍到 1080p**（`config/node.json` 只写 `dev:/dev/video0`，
  `ViNode::ResolveSrc()` 补默认 `:640:480:30`；而这台相机 `YUYV 1080p` 只支持 **5 fps**、`MJPG` 才有 1080p30，
  采集层目前硬编码 `V4L2_PIX_FMT_YUYV` ⇒ 想真 1080p30 必须加 MJPEG 解码）；
  ② `mpp_enc_cfg_set_s32(cfg, "prep:split_sps_pps", 1)` 这个键在当前 MPP 版本里**不存在**，
  每次 `open()` 都报 `obj MppEncCfg set prep:split_sps_pps s32 failed ret -1`，从来没生效过。

**面试怎么讲**

一句话 ——「**"只在运动时出现"这个条件本身就是最大的线索：它说明新数据没到、旧数据还在。**」

展开：用户猜"硬解没对齐"，我先用三条证据把它否掉（编码器输出软解干净；池块是 DRM 非 cacheable；
RGA 是 `IM_SYNC` 且 `QBUF` 在转换之后），并且指出 pitch 错会整幅斜切、跟画面动没动无关。
然后**造一个能判定的量**：请用户晃镜头 15 s（段大小 76 KB → 750 KB 证明动起来了），
抽到 **I 帧也有横条** —— 帧内编码不参考任何帧，所以既不是运动补偿也不是解码器 DPB，
只能是"编码器吃进去的像素"。最后用固定墙面裁剪区的 `YMIN` 做 A/B（抖动 17 级 → 恒定），
根因是 `mpp_buffer_get(NULL, …)` 让 MPP 用默认组（可能是 cached），CPU 写完没 `sync_end` 就直接交给 VPU，
VPU 走 DMA 读到旧行。修法就是「自己建 DRM 组 + 送编码前 sync」。
**最值钱的一句**：这类 bug 在静态场景下会"正确地"呈现一个"错误"的状态，所以**必须在运动工况下取证**，
并且要选一个**平坦区域**当探针（`YMIN` 一抖就知道有东西凭空冒出来）。




## 2.54 B54 · 「镜头一动就拖影」不是编码器：假 1080p（640×480 放大 3 倍）+ 相机 16% 重复帧 + 无 NEON 的 libswscale（2026-12-08）

**现象**（用户）：「横条纹修好了，但**首要解决残影**」——镜头移动时整个画面拖影/糊，
静止时看着还行。用户第一反应是编码器（`qp=33`）或码率不够。

**取证顺序**（关键是**先证伪**再定量，别一上来改 QP）

| 步 | 做法 | 结论 |
| --- | --- | --- |
| 1 | 已录平移段抽 n=29(P) / n=30(IDR) 对比 | 两帧同款（`YAVG=2.3`）⇒ 不是「码流里混进了别的帧」 |
| 2 | 段内 pts 间隔 | 33/34 ms 二值 ⇒ 不是时间戳抖动导致播放器重复帧 |
| 3 | **文件源真值**：`config/2.mp4`(h264 1080p30) → 同一条编码链 → 录回 → 逐帧比 | **PSNR Y 36.2 dB / SSIM 0.972** ⇒ 编码器只有正常量化损失，**不是残影主因** |
| 4 | 绕过全部代码直接抓相机：`ffmpeg -f v4l2 YUYV 640x480@30` 6 s + `tblend` 帧间差 | **178 帧里 29 帧与前一帧逐字节相同（16%，每 ~7 帧一次）** |
| 5 | 同上换 `MJPG 1920x1080`（`-c copy` 不转码） | 仍是 1/7 重复 ⇒ 与格式/分辨率无关，相机/驱动行为 |
| 6 | `v4l2-ctl --list-formats-ext` | `YUYV 1080p` **只有 5 fps**；`MJPG 1080p` 30 fps；`NV12 1080p` 5 fps |
| 7 | 看采集层代码 + 配置 | `S_FMT` **写死 YUYV**；配置只写 `dev:/dev/video0` → 默认补成 `640:480:30` ⇒ **640×480 采集 + RGA 放大 3 倍** |

**根因（三条叠加）**

1. **假 1080p**：`v4l2_capture.cpp` 里 `fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV` 是写死的，
   而 `ViNode::ResolveSrc()` 对只写了设备路径的 `dev:/dev/video0` 会补默认 `:640:480:NV12:30`。
   于是「1080p」画面其实是 **640×480 被 RGA 放大**：横向 3×、纵向 2.25×（4:3 → 16:9 画幅都变了），
   源里没有的细节永远出不来，运动时整幅糊 —— 这就是用户看到的「残影」。
   为什么不能直接要 `YUYV 1080p`：USB2 带宽 `1920*1080*2B*30 ≈ 124 MB/s` 带不动，相机只给 **5 fps**；
   只有压缩的 `MJPG 1080p` 能给 30 fps。
2. **相机 16% 重复帧**：弱光下 UVC 拿不到标称帧率时**重复上一帧凑数**（`-c copy` 的 MJPG 也一模一样，
   证明在相机/驱动侧）。重复帧被原样编码 ⇒ 运动时「画面卡住一帧」，观感就是拖影。
3. **本机 libswscale 无 NEON**：`install/rk3588/lib/libswscale.so` 与 `3rdparty/rk3588/ffmpeg/lib` 的
   **md5 相同**、416 KB、**0 个 neon 符号**；1080p 同尺寸 `YUVJ420P→NV12` 实测 **14.3 ms/帧**
   （对比：手写 LUT+交织 **2.35 ms**，纯拷贝 1.17 ms）。真 1080p 采集一接上，这一层立刻成瓶颈。

**修法**（`src/platform/capture/v4l2_source/v4l2_capture.{h,cpp}`）

1. `src` 第 4 段新增 `MJPG`/`MJPEG` 令牌 → 请求 `V4L2_PIX_FMT_MJPEG`，用 **libavcodec 软解**成 NV12。
   为什么不是硬解：本机 MPP 的 jpeg 解码器没起来（`mpp_init(MPP_VIDEO_CodingMJPEG)` 返回 0，
   但 `decode_get_frame` 2000 次轮询无帧，日志 `mpp_platform: client 12 driver is not ready!`）；
   软解实测纯解码 299 fps，30 fps 只用 ~10% 单核。
2. **S_FMT 回读校验**：驱动可以静默把格式/尺寸改成它支持的 —— 现在一律判死并打印四个字符的实际格式，
   不然「配置写 MJPG、实际给 YUYV」这种静默降级最难查（旧 README §4 第 4 条就是这条薄弱点）。
3. **重复帧去重**：压缩帧逐字节比较（152 KB `memcmp` ≈ 15 µs），相同则 QBUF 后丢弃、不落池不编码。
   代价是通路少 16% 的帧，但**每一帧都是新画面**（`实测=24.9 fps` = 相机真实唯一帧率）。
4. **手写快路径**：解码输出是平面 YUV420 且尺寸等于目标时，Y 走「full→limited」256 项 LUT、UV 交织
   （2.35 ms）；需要缩放或别的像素格式才回 sws。

**证据**

| 项 | 改前 | 改后 |
| --- | --- | --- |
| 采集单帧 `vi0` | 1.8 ms（放大便宜，源只有 640×480） | 8.1~8.3 ms（解码 ~7 + 转换 ~1.2） |
| 画面 | 终端文字/窗框/盒子全糊、比例拉伸 | 文字清晰、16:9 正确（`/tmp/gt/new1080.jpg` vs `/tmp/gt/enc1080.jpg`） |
| 重复帧 | 16% 直通 | 丢弃（18 s 丢 61 帧） |
| 帧率 | 29.8 fps（含 16% 重复） | 24.9~25.5 fps（相机真实唯一帧率） |
| 全量回归 | — | `make test` RC=0、0 条 `[FAIL]` |

明细 → TESTLOG §5.87；面试说法 → INTERVIEW §4.65。

**边界 / 没做**

- **相机侧运动模糊没消除**：这颗 UVC 只暴露 `brightness/contrast/saturation/hue/WB`，**没有曝光控件**，
  曝光固定 ~1/30 s；要再降只能上更高帧率（实测 MJPG 1080p 能跑 60 fps，但解码+编码 CPU 与码率翻倍）。
- 3 路同时 MJPG 1080p 的余量没验（单路解码 ~7 ms 是纯 CPU 活，3 路有超预算风险，已写进 README §5）。
- 判重逻辑没有单测（需要跑道上才有重复帧），只有真机冒烟。

**面试怎么讲**

一句话 ——「**「糊」有两种：一种是编码器把细节丢了，一种是源里根本没有细节。先分清是哪一种，再动手。**」

展开：用户给的方向是编码器/码率。我先用**有真值的文件源**把编码器摘干净（PSNR 36.2 dB / SSIM 0.972，
qp=33 只有正常量化损失），再把 pts 和「帧是否被混」排掉，然后**绕开自己全部代码**直接抓相机 ——
一抓就看见两件代码里看不见的事：① 每 ~7 帧有 1 帧与上一帧**逐字节相同**（UVC 弱光凑帧率），
② 相机 `YUYV 1080p` 只有 5 fps（USB2 带宽算一下就懂），而我们的采集层写死了 YUYV、配置又只写了设备路径，
所以「1080p」一直是 640×480 放大 3 倍。修法就是走 MJPG（压缩帧 + 软解）+ 丢重复帧 + 避开没有 NEON 的 sws。
**最值钱的一句**：`ffprobe`/`v4l2-ctl`/裸 `ffmpeg` 抓一遍，比在流水线里猜十次有用 ——
「分辨率写在码流里」不等于「分辨率真的存在」。
## 2.55 B55 · 「配了变倍画面没变」：不是 RGA 的问题，是**输出帧跑出了槽位** + **槽位即所有权**（2026-12-08）

**现象**

给 `VpssNode` 加电子变倍（`blit` 裁 ROI + 放大回整幅）后，日志齐全：
`[vpss0] 电子变倍已就绪: ratio=2 后端=rga`、`变倍首帧: ROI=(480,270) 960x540 → 1920x1080`、
`vpss0=1.78 ms`、fps 不掉 —— 但 RTSP 流**和没开变倍一样**。
整条链路只有一行不起眼的告警：

```text
[PushNode] 块上没有 "vpss_out" 槽位，已回退编码 "nv12"（全幅原始帧）
```

**根因原理**

变倍本身没错（`blit` 的 `srect≠drect` 就是缩放，一条 `improcess` 完成裁+放+色转）。
错在**改内存方案时把"下游怎么找到帧"这条契约弄丢了**：

1. 老实现 `ensure_dst_frame()` 用 `block->_memMeta->set_ptr(out_slot_, frame)`
   把输出帧挂在**块的槽位**上 —— 下游靠槽位名取帧（`data<FrameBuffer*>("vpss_out")`）。
2. 为了省内存改成"节点自持 12 帧环"后，帧不再进槽位 ⇒ `PushNode` 取到 `nullptr`
   ⇒ 触发回退逻辑用 `nv12`（全幅）编码。**代码"成功"了，功能"失败"了**：
   降级路径太安静，是这里最危险的地方。
3. 想直接挂回去又踩第二个坑：`MemMeta` 的槽位**就是所有权**——
   `MemMeta::clear()`（`MemManager::FreeMem()` 里调）会 `delete` 槽位里的对象，
   而节点 `stop()` 也会 `delete` 自己那 12 帧 ⇒ **双重 delete**（退出时崩或踩堆）。
4. 于是改用 `FrameRef`（借用视图，`slot_free<FrameRef*>` 只删包装体）挂槽位。
   但下游若继续用 `data<FrameBuffer*>()` 取，会命中
   `dynamic_cast<MemSlot<T>*>` 的类型校验分支：**每帧往 stderr 打一行"槽位的类型不是"**，
   30 fps 的刷屏足以把真正的告警淹掉。

**解决措施**

| 位置 | 改动 |
| --- | --- |
| `common/MemManager/MemMeta.h` | 新增 `FrameRef`（借用视图）+ `slot_free<FrameRef*>` 特化（只删包装体）；新增 `frame(name)` —— 所有权型 `MemSlot<FrameBuffer*>` 与借用型 `MemSlot<FrameRef*>` **两种挂法都认**，其它类型静默返回空 |
| `pipeline/module_vpss/module_vpss.cpp` | `next_out_frame()` 每帧从环里取一帧、`set_ptr(out_slot_, new FrameRef(dst))`；`release_out_frames()` 负责环的释放（`stop()` / 析构都调）；`ZoomRoi()` 保证 4:2:0 偶数对齐 + 帧内 + ≥2×2 |
| `pipeline/module_push/module_push.cpp` | 取帧改 `_memMeta->frame(src_slot_)`；新增可配 `src_slot`（默认 `nv12`）；取不到时回退 `nv12` + **告警一次**（黑屏比"没变倍"难查得多）（**B58 起**：`vpss.enable_=true` 时 `VpssNode` 每帧都挂 `out_slot_`，`src_slot="vpss_out"` 全倍率常驻；"取不到就回退 + 告警一次"只在槽位名真配错时发生 —— 旧口径把运行期契约当成了解释不了的边界） |
| `pipeline/module_vpss/module_vpss.cpp`（门控） | `need_process_` 与 `run()` 的透传判据都算上 `zoom_enabled_`（只配变倍时 `pre_opened_` 本来就是 false） |
| `scripts/tests/t15_vpss.cpp` + `run_t15_vpss.sh` | ROI 纯函数 29 项断言 + 配置口径 4 项 + **源码守卫 3 条 grep**（`need_process_`/`run()` 判据/`FrameRef`），专治"改回去" |

**验证**

- 变倍生效：`[vpss0] 变倍首帧: 源 1920x1080 ROI=(480,270) 960x540 → 1920x1080 ratio=2`、`vpss0=1.78~1.98 ms`、
  `实测=24.87~25.68 fps`、`[PushNode] src_slot=vpss_out` 无回退告警；
- 像素判据（同场景连拍两帧 PSNR）：**中心 2× 假设 24.0 dB** ≫ 未变倍 11.6 dB ≫ 3× 13.9 dB；
- 退出 `media_rc=0`、无残留；`VmHWM` 开/关变倍都 ≈43 MB（MPP DRM 缓冲 CPU 不落笔，不进 RSS）；
- `make test` RC=0（含 T15 39 PASS；2026-12-09 加 `mount_src_as_output` 守卫后为 **41** 项，见 §2.58）。

**遗留（写明）**

- 变倍流里**没有 OSD 叠加**：链序 `vi → vpss → ai → osd → push`，`osd` 就地画在 `nv12` 上，
  而 `push` 读的是 `vpss` 阶段（更早）产出的 `vpss_out`。要叠加+变倍就把 `vpss` 挪到
  `osd` 之后（配置一行），代价是叠加层被放大插值 —— 本轮未做。
- 8× 会被驱动拒单，所以配置校验上限取 7×；>4× 只告警画质不拒绝。

**面试怎么讲**

一句话 ——「**日志说"就绪"、指标还更好看，功能却完全没生效：降级路径太安静本身就是 bug。**」

展开：变倍是 RGA `blit` 换参数就能做的事（所以先量代价：全倍率 1.2~1.9 ms，8× 驱动拒单）。
真正翻车在为了省 190 MiB 内存把输出帧改成节点自持：下游靠**槽位名**找帧，
帧一旦不经过槽位就"消失"了；而想挂回槽位又会撞上 `MemMeta` 的**槽位即所有权**
（`clear()` 会 delete），直接挂 = 双重 delete。解法是"借用视图 + 统一取帧入口"：
帧归节点所有、下游仍能按名字拿到、退出时只有一个人负责释放。
**第二层收获**：`PushNode` 的静默回退救了画面（没黑屏），却也把 bug 藏了 12 秒 ——
所以后来把"取不到配置的槽位"从静默回退升级成**回退 + 一次告警**，
并把三处容易改回去的地方写成 T15 的 grep 守卫。
**最值钱的一句**：`data<T>()` 的类型校验、`clear()` 时的 delete、降级回退的静默，
这三样单独看都是好设计，凑在一起就是"功能静默失效" —— **改内存方案时先问一句"谁还按老路子找这块数据"**。

---

## 2.56 B56 · 「命令回了 ok、文件一个没有」：运行期开关要穿过三层**各自的快照**（2026-12-09）

**现象**（2026-12-09，真机 + 自带 broker，ch0 = `/dev/video0` MJPG 1080p）：

```
mosquitto_pub -t evs/v1/media/cmd -m '{"v":1,"component":"media","action":"record.enable",
                                       "seq":13,"msg":{"channel":0,"value":true}}'
evs/v1/media/rpy   {"code":"ok","dirty":false}          ← 控制面说成功
media.log          [rec0] 热更: record.enable=true（录制线程从下个 IDR 起开新段）
media.log          [rec0] 块上没有编码包，跳过              ← 唯一的异常线索，一行、还是 INFO 口气
out/recordings/    （空目录）
```

关掉 `osd.enable` / 改 `zoom.ratio` 都是**立刻见效**的，只有录像开关是"回执漂亮、什么都没发生"。

**逐层取证（先把"哪一层是脏的"钉死）**

| 层 | 观测 | 结论 |
| --- | --- | --- |
| 命令 → 节点 | `[rec0] 热更: record.enable=true` 已打出 | 解码、`node` 分流、`hot_set_enabled()` 都跑到了 |
| 节点判据 | 日志「块上没有编码包」 | 问题在**块上**，不在文件系统（目录可写、水位充裕） |
| 上游发布 | 断点看 `PushNode::publish_encoded_` 恒 `false` | 上游从来没挂 `"encoded"` 槽位 |
| 参数集 | 手动把 `config/node.json` 的 `record.enable` 改 `true` 重启 → 立刻能录 | 说明录像本体没坏，坏的是"**运行期**打开"这条路 |

**根因：三层各自"正确地"把录制关掉了**（任何一层单独看都无 bug）

1. **`PushNode` 的快照在 `start()`**（`module_push.cpp:31-39`）：启动时遍历 `next_nodes_` 问一次
   `wants_encoded_packet()`，结果存进成员 `publish_encoded_`。配置里 `record.enable=false` ⇒ 那一刻
   答案是 false ⇒ 之后**每帧都不挂 `"encoded"` 槽位**。`record.enable=true` 只改了录像节点的意图，
   没人回来把 `publish_encoded_` 重新算一遍。
2. **`RecordNode` 的判据曾经是"配置项"**：`set_data()` 里把 `enable_` 当作"要不要写盘"的开关，
   而命令改的是运行期目标状态 —— 用配置项判运行期意图，等于**把启动时的配置当成当前事实**。
3. **MPP 只在第一个 IDR 里带 VPS/SPS/PPS**：即使前两层都通了，开录时刻流里已经没有参数集可抓
   （`prep:split_sps_pps` 这个 key 在当前 MPP 版本还会报 `failed ret -1`，等于没有周期重复头），
   `mp4_muxer` 只能以"参数集不完整"失败 —— 而这条失败在没有前两层修复时根本走不到。

**解决措施（一处只改一个概念，三层都改）**

| 层 | 改法 | 代码位置 |
| --- | --- | --- |
| 发布 | 把"下游要不要码流"从**启动快照**改成**每帧重算**（遍历 `next_nodes_` 调 `wants_encoded_packet()`；30 fps、1~2 个下游，纳秒量级，相对一次编码毫秒级可忽略） | `module_push.cpp::publish_encoded_packet()`（`:415-423`） |
| 意图 vs 能力 | 新增 `std::atomic<bool> live_enable_`（`set_data` 里 `store(enable_)` 初始化），`wants_encoded_packet()` 改成「非 nv12 且（运行期开关 或 参数集还没齐）」；命令只 `exchange(on)` 一个原子量 | `module_record.h:73-77`、`module_record.cpp::hot_set_enabled()`（`:416`） |
| 动作在帧边界 | "开始/收口"由**录制线程**做：`run()` 里比 `was_on` 与 `on` 的跃变 —— 开→关 就地 `close_segment(true)`（写 trailer + fsync + 原子 rename），关→开 交给"没开段 → 等下一个 IDR"的既有逻辑；调用方线程**永不碰** `muxer_`/`fd_`/段状态 | `module_record.cpp::run()`（`:505-530`） |
| 参数集 | 关闭期也跑 `observe_packet()`（只读码流、不写盘）攒 VPS/SPS/PPS，攒齐立刻 `param_ready_=true` 并停止索取，回到零开销；停止录制时**不清** `vps_/sps_/pps_`（编码器会话没变，清了再开就是"参数集不完整"） | `module_record.cpp::observe_packet()`（`:468`） |

验收：T16 加 9 条源码守卫（分发器按 `spec->node` 分流 / push 每帧重算 / record 用 `live_enable_` +
探针 / vpss 帧边界落地 / `media.json` 每条命令有合法 `node` / `--check` 无漂移）；真机 E2E
`record.enable=true` → `out/recordings/ch0_*.mp4`（`hevc 1920x1080`、13.834 s、`ffprobe` 可解码），
再发 `false` → 段立即收口且改名（无 `.tmp` 残留）。

**为什么难发现**

- 三层都是"**按自己的契约正确**"：push 的快照在只有配置驱动的年代完全合理；record 读配置也没错；
  MPP 只带一次参数集是它的规格。bug 只出现在"**运行期改意图**"这个新用法上。
- 失败路径**安静**：回执 `ok` 是真的（命令确实落到了节点）、节点日志只是陈述（"块上没有编码包"），
  没有任何一处说"我这一层把录制关掉了"。**三条 INFO 凑不出一个错误**。
- 单测容易骗自己：`RecordNode::hot_set_enabled()` 单测只验"标志翻转"，不验"盘上有没有文件"；
  只有"broker → 命令 → 进程 → 盘 → ffprobe"端到端跑一遍才会暴露。

**边界（本轮没做的）**

- `record.enable` **不落盘**：重启回配置值（与 `zoom.ratio` 一致；要持久化得改 `write-back` 口径）。
- nv12 格式的开录从**下一帧**起（无 IDR 概念），fmp4/es 从**下一个 IDR**起 —— 因此"打开后最多等一个 GOP"。
- 3 路以上同时开录、`retention_days` 等保留策略分支仍未实测（见 STATUS 测试行）。

**面试怎么讲**

一句话 —— "**回执是控制面的成功，不是业务面的成功**：一条运行期命令要穿过几层，每层都可能在自己的
快照里把新意图覆盖回去。"

展开：我先按层取证（命令到没到 → 节点判据 → 上游发布 → 参数集），四行日志就把范围锁到"块上没有编码包"。
然后认出三类"快照"：push 的 `publish_encoded_` 是**启动时**算的、record 的判据读的是**配置**、
MPP 的参数集是**流启动时**给的 —— 三个都是"过去某刻的事实"，运行期命令改的是"现在"。
改法是给每层各留一条**只读当前**的路：push 每帧重算、record 用 atomic 意图位并在帧边界做动作、
关闭期只读攒参数集。最后把这三处"容易改回去"的地方写成源码守卫（T16 的 grep 断言）——
**这类 bug 修法不难，难的是不让它回来**。

---

## 2.57 B57 · 「T3 永远红一条，但代码没错」：断言钉的是**某一侧的取值**，不是**两侧的关系**（2026-12-09）

**现象**（`bash scripts/tests/run_t3_node_json.sh`，2026-12-09）：

```
==== T3 node.json 自检结果: passes=116 fails=1 skips=0 ====
FAIL : ch0 的 vpss 当前为 enable=false
```

而此刻 `make` 全绿、四路出流正常、电子变倍实测可用 —— **只有这一条红**。
两次不同的人看到它，第一反应都是"配置写错了"，于是去改 `config/node.json`，
改完发现"变倍又没了"，再改回来 —— 一来一回，测试与配置互相拉扯。

**根因（到行级）**

`scripts/tests/t3_node_json.cpp:258`（收口前）：

```cpp
json seg2;
if (GetSeg(mgr.pipelines()[0].nodes[1].config_json, "vpss", seg2))
    check(seg2.value("enable", true) == false, "ch0 的 vpss 当前为 enable=false（不在链路上）");
```

这条断言写下时（`VpssNode` 还是桩）是**正确**的：桩节点接进链路只会白耗一次内存拷贝，
所以"`enable` 必须是 `false`"就是当时的设计决策。问题在于它把**一个时刻的配置取值**
写成了**契约**：

| 时间 | `VpssNode` 是什么 | `vpss.enable` | 这条断言 |
| --- | --- | --- | --- |
| 2026-11（写下时） | 桩（透传） | `false` | ✅ 通过 |
| 2026-12-08（T15 落进节点） | 能用的电子变倍 | `false`（基线未动） | ✅ 仍然通过（巧了） |
| 2026-12-09（真机 E2E 打开变倍） | 能用的电子变倍 | **`true`** | ❌ 红 |

**这是同一类坑的第二次**：B45 是 `elements.size() == 3` 追不上 `config/osd.json`
加了 `pip` / `ai` 变成 4 —— 当时也总结成"断言没跟着配置改"。但"跟着改"是治标：
每次配置演进都要人肉同步一遍测试里的字面量，漏一次就红一条，且**红的那条看起来像代码 bug**。

**为什么危险（比"少一条断言"严重）**

1. **它教人忽略红灯**：一条长期红、但"跟代码无关"的断言，会让后来的每次回归都变成
   "除了那条，其它都绿"。这正是 B43（`set -e` 让 T5~T11 从未执行）想要避免的心态。
2. **它把配置决策藏进测试**：想改默认基线（比如默认开变倍）就得先说服一条测试，而测试
   里没有任何上下文说明"为什么必须 false"。
3. **它和 T15 的守卫重复但方向相反**：T15 第 3 步守的是"`zoom.ratio` 与 `push.src_slot`
   必须一致"，这条守的是"`enable` 必须是 false" —— 一个是关系，一个是取值，后者一过期就打架。

**解决措施**

把"取值断言"换成**不随基线变化的不变式**（`t3_node_json.cpp`，B2 段之后）：

```cpp
const bool vpss_on = seg2.value("enable", false);
double ratio = 1.0;
if (seg2.contains("zoom") && seg2["zoom"].is_object())
    ratio = seg2["zoom"].value("ratio", 1.0);
check(ratio >= 1.0 && ratio <= 7.0, "ch0 zoom.ratio 在 [1,7]（8x 会被 RGA 驱动拒单）");

json puSeg;                                  // push 段：取下游真正读的槽位名
const std::string push_slot = (pu0 && GetSeg(pu0->config_json, "push", puSeg))
                                  ? puSeg.value("src_slot", std::string("nv12"))
                                  : std::string("nv12");
const bool need_out_slot = vpss_on && ratio > 1.0;
check((push_slot == "vpss_out") == need_out_slot, "ch0 vpss 与 push.src_slot 口径一致（…）");
```

三条断言各自守一件事，且**任何基线都成立**：

| 断言 | 守什么 | 违反时的现象 |
| --- | --- | --- |
| `ratio ∈ [1.0, 7.0]` | RGA 实测上限（8× 被驱动拒单） | 只在运行期炸，配置加载不报错 |
| `(src_slot=="vpss_out") == (enable && ratio>1)` | 两侧口径 | `ratio>1` + `nv12` ⇒ 变倍白配（画面没变）；`ratio=1` + `vpss_out` ⇒ 每帧一次回退告警 |
| `nodes[1].type=="vpss"`（原有） | 拓扑位置 | 链序错，`push` 编到别的槽位 |

**结果**：`passes=118 fails=0 skips=0`（删 1 加 3），`config/node.json` 取值**一个字没改**。
默认基线明确为 `enable=true` / `zoom.ratio=2.0` / push `src_slot="vpss_out"`
（= 真机 E2E 验证过的那个状态），并把"怎么回到全幅"写进 `config/node.json` 的 `_comment`。

**边界**

- 这条不变式只覆盖 ch0（只有它有 vpss）；ch1~3 没有 vpss 节点，`push.src_slot` 缺省 `nv12`。
- 它**不**保证变倍画面正确 —— 画面正确性由 T15（ROI 纯函数）+ 真机 RTSP 抓帧证明。
- 配置里的 `_comment` 文字不参与断言（`configmgr` 会剥掉 `_` 前缀键），改了不影响 T3。

**面试怎么讲**

一句话 —— "**测试的红灯要么指向代码，要么指向测试自己；指向测试自己的那条必须当天修掉，
否则团队会学会忽略红灯**。修法不是把期望值改成新值，而是找到那条**不随配置演进而失效的关系**。"

展开：我拿到 `FAIL : ch0 的 vpss 当前为 enable=false` 时先确认了三件事：`make` 绿、
RTSP 画面正常、变倍功能确实在用 —— 说明不是代码回归，而是断言过期。再往前追：这条断言
写下时 `VpssNode` 是桩，所以"`enable=false`"在当时是**设计决策**，不是巧合。于是问题变成
"这条测试到底想守什么" —— 答案不是"vpss 必须关"，而是"**vpss 关着的时候 push 别去读一个
不存在的槽位**"。把它改写成 `(src_slot=="vpss_out") == (enable && ratio>1)` 之后，
它守的东西一行没少，但从此任何基线都不用再动测试。这和 B45 那次是同一课的第二次：
**测试要钉不变式，不要钉快照。**

---




## 2.58 B58 · 「倍率发回 100 画面就死住」：**停止发布 ≠ 下游取不到** —— 池化块的槽位有记忆（2026-12-09）

**现象**（真机 E2E，RTSP 客户端 `ffplay` + 定点抓帧）：

```
基线 zoom.ratio=2.0（push.src_slot="vpss_out"）→ 画面正常，2 秒间隔两张截图 PSNR 47.1 dB（场景静止，正常）
总线下发 zoom.ratio=100（=1.00×，回执 ok）→ 画面**停在最后一帧**：
    2 秒间隔两张截图 PSNR 46.6 dB 且**完全相同**（去重后只剩 1 张 hash），客户端无报错、服务端无异常日志
再下发 zoom.ratio=250 → 画面立刻恢复运动（PSNR 12.4 dB，帧内容换了）
```

关键迷惑点：**没有任何告警**。`PushNode` 那句"块上没有 `vpss_out` 槽位，已回退编码 `nv12`"
一次都没打 —— 因为它**每帧都成功取到了帧**。

**根因（函数级）**

```
VpssNode::run()                       module_vpss.cpp
  for (;;) {
    if (zoom_pending_) reconcile_zoom();          ← ratio≤1 ⇒ zoom_enabled_=false
    block = m_queue.getBlock(100);
    if (!enable_ || !need_process_ || (!pre_opened_ && !zoom_enabled_)) {
        push_input_pipe(block);                   ← ★ 修复前：就此放过，out_slot_ 一帧都没挂
        m_queue.release(block);  continue;
    }
    dst = next_out_frame(block, src);             ← 变倍路径：set_ptr(out_slot_, new FrameRef(dst))
    …
  }

MemPool::release(block)               MemPool.cpp
  block->reset();                                 ← 只清"使用中"标志，**不动槽位表**

ViNode::run()                         module_vi.cpp
  block->_memMeta->set_ptr("nv12", new FrameBuffer(…))   ← 只覆盖 nv12，vpss_out 原封不动留着
```

于是同一个池块第二次流到 `PushNode` 时，`_memMeta->frame("vpss_out")` 仍然返回**上一轮**那个
`FrameRef` → 指向变倍输出帧环里的第 k 帧 → **内容永远相同**。编码器逐帧编同一张图，
H.265 的 P 帧全部是"无变化"，客户端解码出来就是一张静止画面（时间戳还在走，所以播放器
不觉得断流，也不会重连 —— 这正是"看起来像卡死、但协议层一切正常"的来源）。

**为什么配置期测试没抓到**

T3/T15 守的是**配置口径**（`ratio>1 ⟺ src_slot=vpss_out`），而这是个**运行期状态迁移**缺陷：
配置一直自洽（`enable=true` / `src_slot="vpss_out"` 一个字没改），只是倍率在跑的过程中跨过了
1.0。任何"读配置做断言"的测试都不可能看见它 —— 必须要么跑真机链路，要么守源码形状。
`module_vpss/README.md` 当年还写着"ratio 回到 1.0 会回退编码全幅 nv12 并告警一次，别当 bug 报"，
把缺陷**写成了规格**（最贵的一类文档债：它让下一个人主动放弃排查）。

**解决措施**

1. `VpssNode::run()` 透传分支 → `mount_src_as_output(block)`：变倍关闭时把**本帧源帧**
   以 `FrameRef` 借用方式挂到 `out_slot_`（零拷贝、零额外内存，与变倍路径同一套借用语义）。
   于是 `out_slot_` 的契约变成 **"只要 `enable_` 为真，每帧都指向本帧"**：
   处理过 → 输出帧环里的帧；没处理 → 源帧本身。
2. 两条边界写在函数注释里：`src_slot_ == out_slot_`（原地叠加）时跳过（否则把源槽位改成借用型
   → 源帧失去所有者）；`enable_=false`（节点本身关了）时**不**挂（下游按既有语义回退 `nv12`，
   这是配置者显式选择，不是缺陷）。
3. 文档全面改口径：`module_vpss/README.md` §5、`comm/protocol/README.md` §3.1/§9/§11.11、
   `config/README.md` §5.2、`config/node.json` 的 `_comment` —— 从"会回退、会卡"改成
   "**切回透传，槽位仍每帧挂着源帧，`push.src_slot` 不用改**"。
4. 回归守卫（T15 41 项、T3 118 项，2026-12-09 实跑 `0 FAIL`）：
   - T15 §4d `mount_src_as_output(block)` 必须出现在源码里；
   - T15 §4e 挂载必须是 `set_ptr(out_slot_, new FrameRef(src))`（借用，不是转移所有权）；
   - T3/T15 的配置口径放宽成三段（`!enable`→`nv12`；`ratio>1`→`vpss_out`；`ratio=1`→皆可），
     因为 `ratio=1` 从此不再产生"白回退"。

**验证（真机，2026-12-09）**

```
2.0× 两张（2 s 间隔）           PSNR 47.07 dB
下发 100 → 1.00× 两张           PSNR 43.58 dB（场景静止的正常量级）
2.0× vs 1.00× 相邻两帧          PSNR 13.49 dB  ← 修复前是 46.6（= 没换帧），现在是真换了
下发 250 → 2.50× vs 前一张      PSNR 12.42 dB
日志：[vpss0] 热更: zoom.ratio=1 → 变倍已关闭（本节点切回透传："vpss_out" 每帧借用源帧…）
截图人工确认：1.00× 是**全幅实时画面**（OSD 文字与整幅桌面都在），不再是 2× 的裁切区域
```

**可复用教训**

- **池化对象的槽位是"粘的"**：谁在某块上挂过槽位，这块回到池里再被捞出来时槽位可能还在。
  因此"发布"是一条**每帧都要履行**的契约，不是"这次没有就不挂"。
- **下游的兜底不能替代上游的契约**：`PushNode` 的"取不到就回退 `nv12`"只挡得住 `nullptr`，
  挡不住"取到一个**旧的**非空指针"。二者的日志表现相反（前者告警一次，后者完全安静），
  而后者更难查。
- **"文档把缺陷写成规格"要优先修**：`README` 里那句"别当 bug 报"直接让人跳过了唯一线索。

**面试怎么讲**

一句话 —— "**这是'发布方停止发布，不等于下游取不到'的经典变体**：槽位挂在池化块上，
块被复用时槽位不会被清，于是下游每帧都拿到了**同一个非空的旧指针**，画面冻结但零报错。"

展开：现象是"推流卡住"，第一反应都会去查编码器/网络/ZLM。我的定位办法是**用数据否掉分支**：
连抓两张截图算 PSNR —— 冻结的话两帧会几乎完全相同（46.6 dB）；再把倍率升到 2.5 立刻恢复，
说明编码器和链路都是好的，问题只可能在"每帧送去编码的那张图"。于是问题收窄成"这张图的来源
为什么不变"，顺着 `push.src_slot="vpss_out"` 往上找 `VpssNode`：它明明收到了新帧
（`nv12` 槽位每帧都被 `ViNode` 覆盖），但 ratio≤1 的分支没有履行"挂 `out_slot`"的契约。
修法不是给下游加"检测旧帧"，而是**让上游把契约补齐**（透传时挂源帧本身，借用 + 零拷贝），
顺带把 `push.src_slot` 变成"全倍率常驻"的配置，用户再也不用跟着倍率改链路。
测试上加了两条**源码形状守卫**（因为这是运行期状态迁移，配置断言天然看不见），
并把文档里"这是预期行为"的错误结论一起改掉 —— 这条比代码更重要。

