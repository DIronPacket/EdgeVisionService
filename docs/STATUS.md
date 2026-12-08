# EdgeVisionService 项目现状与已知问题

> 记录当前代码“做到哪、哪里会坏、先修什么”，不描述未来计划。
> 架构与扩展方式见 [ARCHITECTURE.md](ARCHITECTURE.md)；未来排期见 [ROADMAP.md](design/ROADMAP.md)；项目入口见 [README](../README.md)。
> 最后更新：2026-12-08（**「残影」（镜头一动就拖影）= 假 1080p + 相机重复帧 + 无 NEON 的 libswscale（工作树未提交）**：**先证伪编码器**（文件源 `config/2.mp4` 走同一条编码链 → 录回逐帧比 PSNR Y **36.2 dB** / SSIM **0.972**；pts 33/34 ms 二值；P 帧与 IDR 同款）→ **绕开自己的代码直接抓相机**：`ffmpeg -f v4l2` 6 s 里 **29/178 帧与前一帧逐字节相同（16%，每 ~7 帧一次；换 MJPG `-c copy` 也一样 ⇒ 相机/驱动在弱光下重复帧凑帧率）**；`v4l2-ctl --list-formats-ext` 显示该机 `YUYV 1080p` 只有 **5 fps**（USB2 带不动 124 MB/s）、`MJPG 1080p` 才 30 fps，而采集层 `S_FMT` **写死 YUYV** + 配置只写 `dev:/dev/video0`（`ResolveSrc()` 补 `640:480`）⇒「1080p」一直是 **640×480 经 RGA 放大 3 倍**（横向 3×、纵向 2.25×，画幅比例都变）。**改动**：`v4l2_capture.{h,cpp}` 新增 `MJPG`/`MJPEG` 格式段（请求 `V4L2_PIX_FMT_MJPEG` + libavcodec 软解 —— MPP 的 jpeg 解码器本机起不来）+ `open()` **S_FMT 回读校验**（静默降级判死）+ `read_frame()` **压缩帧逐字节去重**（152 KB `memcmp` ≈ 15 µs）+ `ConvertYuv420ToNv12()` 手写快路径（Y 256 项 LUT 做 full→limited + UV 交织 **2.35 ms**；本机 `libswscale` 与 `3rdparty` md5 相同且**无 NEON**，1080p 要 14.3 ms）；`config/node.json` / `node.3ch.json` 的 ch0 → `dev:/dev/video0:1920:1080:MJPG:30`；T3 断言改「显式五段 + 含 `:MJPG:`」。**验收**：`vi0` 1.8 → **8.1 ms**、单帧总 15.2 ms、出帧率 **24.9~25.5 fps**（= 相机真实唯一帧率）、抽帧文字清晰/比例正确、`make` RC=0、`make test` **RC=0（0 条 `[FAIL]`）**。**未做**：相机无曝光控件（1/30 s 运动模糊物理消除不了，除非上 MJPG 60 fps）、3 路 MJPG 1080p 余量未验、判重无单测。证据 TESTLOG §5.87、BUG_CASES §2.54、INTERVIEW §4.65）。上一批 = **mp4 采集直通硬解：只 demux 的编码包通路 + `MppDecoder` 逐包喂通（T14，工作树未提交）**：新增 `src/platform/include/encoded_packet_source.h`（`open_demux` / `set_annexb_output` / `read_packet` / `extradata` + 工厂 `CreatePacketSource()`，**只 demux 不解码**）+ `FfmpegCapture` 两条正交通路（`open()`+`read_frame()` 软解行为不变；`open_demux()`+`read_packet()` 直通，mp4 的 AVCC 经 `h264/hevc_mp4toannexb` BSF 转 Annex-B）+ `MppDecoder` 的 `set_extradata()` 参数集预热与 `needs_annexb()`。**顺带修两个真 bug**（T14 逐包喂才暴露）：`MPP_ERR_BUFFER_FULL(-1012)` 是输入 port（4 个 task）的**背压**却被当致命错（→ 有界重试 200 ms，超时打丢包字节数）；输出侧「没帧」返回 `MPP_OK` + `frame==NULL` 而非 `MPP_ERR_TIMEOUT`，原 `if (!frame) return;` 让 `wait_ms` 形同虚设（→ 第一帧等 deadline、取到过帧后非阻塞排空）。新增 **T14**（静态 3 + 动态 12），`make test` **12 脚本全绿**（RC=0）。**未做**：没有节点在用这条通路（`module_vi` 仍软解）、H.265 mp4 / RTSP·TS 源未测、无 EOS flush。证据 TESTLOG §5.83、BUG_CASES §2.50、INTERVIEW §4.61。上一批 = **V4L2 采集的「YUYV→NV12 + 缩放」改由 RGA 一条 `blit` 完成**：`VIDIOC_EXPBUF` 把 V4L2 的 MMAP 缓冲导成 dma-buf，`read_frame()` 一条 `improcess` 同时做色转 + 放大写进池块（**CPU 不碰像素**），实测 **1.65 ms/帧** vs `sws_scale` ≈8 ms；`libcapture.so` 因此 `DT_NEEDED librga_api.so`，T12 升到 **7 断言**；无 RGA / EXPBUF 不支持 / 源宽高奇数 / `blit` 失败一次 → 永久回落 sws（行为与改前一致）。**待补**：真机摄像头端到端冒烟（设备被占用）。工作树未提交。上一批 = **「外层只调用」收口 + 解码器死代码变活（工作树，未提交）**：① platform 层新增编码器工厂 `CreateEncoder()`（+ `null_encoder.cpp` 空后端），`module_push.h` 不再 include `rk_mpp_encoder.h` / 不再按值持有 `MppEncoder`，`module_vi.h` 删死 include → **pipeline 头依赖链里再无 `rockchip/*.h`**；② `create_decoder()` 从"只有声明没有实现"补成真能跑，顺带修掉 `MppDecoder` 里三个必崩点（`MppCtx*` 类型错 / 漏 `mpp_init` / `memcpy` 写到 `FrameBuffer::data` 指针数组自身）+ 取帧循环改有界；③ 新增 **T13** 验收（`run_t13_adapters.sh` + `test_adapters`：静态 4 条 + 编→解回环 10 条）。现 `make test` **11 个脚本 RC=0 全绿**（T13 6/6、T12 7/7、T8 20/20、T9 ALL PASS、T3 116、T5 65）；单路冒烟（mp4 源 + 8650 端口）`encoder opened: 1920x1080 h265` + 29.9 fps。证据 TESTLOG §5.80、BUG_CASES §2.48、INTERVIEW §4.59。此前同批：RGA 收敛 `rga_api`（已入库 `dc8c89f`，未推送）+ 全项审计四条 P1（TESTLOG §5.76））。适用分支：`rk3588`（代码校准点 = `feat(comm,osd,ai)` `b683b69`，2026-12-06；**本地领先 `origin/rk3588` 6 笔未推送**：`4ffd3d1` / `860c045` / `acd55e1` / `ac7f818` / `dc8c89f` / `d4f5345`，以 `git log --oneline origin/rk3588..HEAD` 为准）。

## 1. 模块完成度总览

> 完成度为“代码可读 + 主路径已实现”的粗略评估，不代表已在板端验收。

| 模块 | 主要文件 | 完成度 | 说明 |
| --- | --- | --- | --- |
| 构建/平台探测 | 顶层 `CMakeLists.txt`、`cmake/Find*.cmake` | 🟡 60% | 平台探测与查找模块齐全；x86 缺依赖即失败；RTSP 未接入构建；工具链路径待确认 |
| 内存池 | `common/MemManager/*` + `common/frame_mem.*`（**编在 `frame_pool_api`**） | 🟡 70% | `MemPool`/`MemBlock`/`MemQueue` 可跑通单消费者链路；块内像素内存由 `frame_mem.{h,cpp}` 统一分配（rk3588 = MPP DRM 缓冲，其他平台退回 `new[]`），编码前整帧 `memcpy` 仍在；仍存在无锁读取、类型不安全等问题。**2026-11-30 起这两部分编在 `libframe_pool_api.so`（唯一带 MPP 的公共库），`libcommon_api.so` 不再链 MPP** |
| 平台接口 | `platform/include/*` | 🟢 85% | 采集/编码/解码/**硬件 2D（`rga_interface.h`）**/预处理接口定义清晰；x86 编解码实现未对齐接口 |
| FFmpeg 采集 | `capture/ffmpeg_source/*` | 🟡 75% | 支持本地文件/摄像头/RTSP 输入，软解后 `sws_scale` 转 NV12 写入池；`AVDictionary` 构造后未实际传入。**2026-12-07 起同一个类还实现「只 demux」的 `EncodedPacketSource`**（`open_demux` / `read_packet` / `extradata`，AVCC→Annex-B 由 `h264/hevc_mp4toannexb` BSF 完成，供 MPP 硬解）：两条通路**正交**、`read_frame()` 旧路径行为不变（T14 断言 3/4 回归）；`open_demux()` 不建软解器，demux 侧资源（BSF / 输出包 / 每流状态）由 `close()` 释放并复位 |
| V4L2 采集 | `capture/v4l2_source/*` | 🟢 85% | RK 专用；缩放输出尺寸可由 `set_output_size()` 配置（默认 1920×1080）。**2026-12-07 起「YUYV→NV12 + 缩放」走 RGA**（`VIDIOC_EXPBUF` 把 MMAP 缓冲导成 dma-buf → 一条 `blit` 写进池块，**CPU 不碰像素**；实测 **1.65 ms/帧** vs `sws_scale` ≈8 ms），三条判据任一不成立（无 RGA / EXPBUF 失败 / 源宽高奇数）或 `blit` 失败一次即**永久回落** `sws_scale`；`open()` 打一行 `色转+缩放后端: rga\|sws(cpu)`。**2026-12-08 起新增 `MJPG` 源 = 真 1080p 通路**（该机 `YUYV 1080p` 只有 5 fps，原来「1080p」一直是 640×480 经 RGA 放大 3 倍 ⇒ 运动时糊成一片 = 用户报的「残影」）：`S_FMT(V4L2_PIX_FMT_MJPEG)` + **回读校验**（驱动静默换格式/尺寸判死）→ libavcodec 软解（MPP 的 jpeg 解码器在本机起不来）→ **压缩帧逐字节去重**（相机弱光下每 ~7 帧重复 1 帧 = 16%）→ 同尺寸时走手写 `ConvertYuv420ToNv12()`（**2.35 ms**，避开本机无 NEON 的 `sws_scale` 14.3 ms）。实测 `vi0` **8.1 ms**、单帧总 15.2 ms、出帧率 = 相机真实唯一帧率（≈25 fps）。**待补**：真机 RGA 端到端冒烟；3 路同时 MJPG 1080p 的 CPU 余量未验；仍无 `poll`、无缓冲区校验、失败路径未清理 |
| MPP 硬编码 | `encoder/rk_mpp_encoder.*` | 🟢 75% | H.264/H.265、NV12、FIXQP(QP=33)、**GOP 可配**（`EncoderInterface::open()` 第 6 参，见 §2.52）、回调输出裸流；每帧 `memcpy` 进 MPP buffer（**P0-13 后按 Y / UV 平面分别拷贝**，UV 不再被拷到池块级偏移，见 TESTLOG §5.11）。**2026-12-08 修「运动时横条纹」**：输入缓冲改为编码器自持的 **DRM** 组（`m_frm_grp`，与池块 `frame_mem.cpp` 同类型、非 cacheable）+ 送编码前 `mpp_buffer_sync_end()`（原来 `mpp_buffer_get(NULL,…)` 走 MPP 默认组，kernel ≥5.10 可能是 dma-heap **cached** 映射，CPU `memcpy` 后没 sync ⇒ VPU 读到旧行，静止看不出来、一运动平坦区就冒 1 px 横条；见 BUG_CASES §2.53），`close()`/失败分支都 `group_put()`；无 EOS flush/动态重配 |
| FFmpeg 软编码 | `encoder/ffmpeg_encoder.*` | 🔴 15% | `encode()` 主体被注释；`open()` 参数是 `PixelFormat`，与接口的 `CodingType` 不一致；x86 未编译 |
| MPP 解码 | `decoder/rk_mpp_decoder.*` | 🟢 75% | **2026-12-07 修通并在 T14 里逐包跑通**（此前是"零调用方的死代码"）：`MppCtx` 类型 / 漏 `mpp_init` / `memcpy` 写到 `FrameBuffer::data` 数组自身三处已修，输出走 `EmitDecoded()`（`Allocate` + 按源 `hor_stride` / 目标 `stride` 逐行拷 Y/UV），取帧改有界 `DrainFrames(wait_ms)`（原实现没帧时空转不退出）；工厂 `create_decoder()` 已实现（rk3588 = `MppDecoder`，其它 = `null_decoder.cpp`）。T13 的「编码 3 帧 → 喂解码器 → 吐 640×480」回环 PASS。**T14（2026-12-07）把它推到真链路**：mp4 只 demux 出编码包**逐包**喂 → 出帧 1920×1080、`set_extradata()` 参数集预热生效（剥掉内联 SPS/PPS 仍能解）；同一轮修掉两个只在逐包喂时暴露的 bug —— `MPP_ERR_BUFFER_FULL(-1012)` 是输入 port（`mInputTaskCount=4`）的**背压**不是错误（`SendPacket()` 改有界重试 200 ms，超时打丢包字节数）、输出 port 非阻塞时「没帧」= `MPP_OK + frame==NULL`（原 `if (!frame) return;` 让 `wait_ms` 形同虚设，改成第一帧等 deadline 后非阻塞排空）。**仍未接入流水线**（没有节点调它）、H.265 mp4 / RTSP·TS 源未测、无 EOS flush / 动态重配 |
| FFmpeg 解码 | `decoder/ffmpeg_decoder.*` | 🔴 15% | 使用已删除的 `avcodec_register_all()`；引用不存在的 `FrameBuffer::linesize/pixel_fmt`；未编译 |
| RTSP 推流封装 | `platform/rtsp/zlm_push_server.*` | 🟡 65% | 一键起服务/建流、送 H.264/H.265、停止释放；存在停止 key 不匹配、空指针解引用等问题 |
| 流水线节点 | `pipeline/pipeline_node.*`、`module_vi`、`module_vpss`、`module_push`、`module_print`、`node_factory.*`、`pipeline_builder.*` | 🟡 85% | Vi→Push→Print 单链路可演示；推流分辨率/编码/协议/fps/码率/关键帧间隔已由配置驱动；各节点耗时已可采集并周期打印；**T5 新增 `NodeFactory`（type→节点）与 `PipelineBuilder`（拓扑校验 + 装配 + 连线 + 批量启停）**，装配不再靠手写（TESTLOG §5.8）；**T6 接入真实入口** —— `main_node.cpp` 只做「配置 → 进程资源 → builder → SIGINT 优雅退出」，`config/node.json` 单独决定跑几条链，SIGINT 后正序 `stop_all` + `FreeMem` + 退出码 0 已实测（TESTLOG §5.9）；**T7 采集源已配置化** —— `ViNode` 按 `vi.src` 前缀选 V4L2/FFmpeg，`config/node.json` 四路（1 摄像头 + 3 mp4）同时出帧实测 29.96 / 23.96 / 23.93 / 23.94fps（TESTLOG §5.10）。**2026-12-08 起 `VpssNode` 有了第一个真功能：电子变倍** —— `zoom{ratio,cx,cy}` 配 1.0~7.0（8× 被 RGA 驱动拒单），`process_frame()` 用**一条 `blit`** 完成 裁 ROI + 放大 + 色转（`vpss0=1.78~1.98 ms`、CPU 不碰像素、输出仍 1920×1080 所以 push/record 配置不用改），输出帧改成**节点自持 12 帧环**（35 MiB，老"每块一份"在 64 块上是 190 MiB）并以 `FrameRef` 借用视图挂槽位；`PushNode` 新增可配 `src_slot`（默认 `nv12`；配 `vpss_out` 时靠**输出槽位"每帧都在"契约** —— `enable_` 时本节点每帧都挂 `out_slot_`（处理过 = 输出帧环、未处理 = 借用源帧 `FrameRef`），只有槽位名真配错才回退 `nv12` 并告警一次）。验收 T15 **41 PASS**（ROI 纯函数 29 + 配置口径 4 + 源码守卫 8）、`make test` RC=0；默认 `vpss.enable=false` 基线未变（TESTLOG §5.88、BUG_CASES §2.55）；★ **2026-12-09**：倍率可**总线下发热更**（`zoom.ratio` = `0x0120`，int 100…700，帧边界 `reconcile_zoom()` 落地），ch0 `vpss.enable=true` + `zoom.ratio=2.0` + push `src_slot=vpss_out` **已成为默认基线**（真机 E2E 验证过的状态），T3 断言相应改成校验「vpss ↔ push.src_slot 口径一致」（**三段**：`!enable` → `nv12`；`ratio>1` → `vpss_out`；`ratio=1` → 皆可；118-0-0，TESTLOG §5.90）。**同日又修 P1**：`zoom.ratio` 发回 1.00× 时画面冻结 —— 透传分支原先把 `out_slot_` 漏挂，而槽位挂在池化块上、`MemPool::release()` 不清，块上残留上一轮 `FrameRef` → 下游每帧取到同一张旧图（且取到非空，不触发回退告警）；补 `mount_src_as_output()`（本帧源帧以 `FrameRef` 借用挂上）后 `src_slot="vpss_out"` 全倍率常驻、改倍率不用再动链路配置（T15 41 / T3 118，TESTLOG §5.91、BUG_CASES §2.58、INTERVIEW §4.69）。**已知边界**：变倍流里没有 OSD 叠加（链序 vpss 在 osd 之前，`push` 读的是更早的 `vpss_out`）、AI 看的是全幅；编码 QP 未配置化、错误路径丢块、无多分支引用计数 |
| 硬件 2D 加速（2026-12-07，**已入库 `dc8c89f`，未推送**） | `src/platform/rga/{rockchip_rga.cpp,null_rga.cpp,CMakeLists.txt,README.md}`（`rga_api` → `librga_api.so`）+ 契约 `src/platform/include/rga_interface.h` | 🟢 80% | 通用平台模块：`plat::RgaInterface` 两个原语（`blit` / `crop_to_origin`），RK3588 后端（`imcrop`/`improcess`）与空后端按平台二选一编译；**三个调用方共用同一份**：OSD 的 PiP、AI 的 NV12→RGB888、**V4L2 采集的 YUYV→NV12 + 缩放（2026-12-07，实测 1.65 ms/帧 vs `sws_scale` ≈8 ms）**；`RgaFormat` 含 `YUYV422`（4:2:2 只约束宽度/水平偏移偶数）。边界由 T12（**7 断言**，含像素级 + `libcapture.so` DT_NEEDED）守住。**未做**：海思 TDE 后端（只留接法）、`YUV420P` 输入用例、本板不支持的填充/混合类原语 |
| 编解码工厂 / 外层只调用（2026-12-07，**工作树未提交**） | `src/platform/include/encoder_interface.h`（新增 `CreateEncoder()`）+ `decoder_interface.h`（`create_decoder()` 补实现）+ `src/platform/encoder/{rk_mpp_encoder.cpp,null_encoder.cpp}` + `src/platform/decoder/{rk_mpp_decoder.cpp,null_decoder.cpp}` + 调用方 `src/pipeline/module_push/module_push.{h,cpp}` | 🟢 85% | **"换芯片只换后端、节点零改动"从 RGA 扩到编解码**：两个工厂按平台二选一（rk3588 = MPP，其它 = 空后端 `open()` 恒 false），`module_push` 只持 `std::unique_ptr<EncoderInterface>`，`src/pipeline` 下**再无 `rk_mpp_*` / `rockchip/*` include**（T13 断言 1 防回归）。解码侧从"声明缺实现 + 实现零调用"补成真能跑（T13 编→解回环）。**未做**：RKNN 搬进 `platform/ai`（仍留在 `module_ai/ai_engine.cpp`，属独立 L-C）、`zlm_push_server.h` 接口化、x86 软编软解复活 |
| mp4 直通硬解 / 编码包通路（2026-12-07，**工作树未提交**） | `src/platform/include/encoded_packet_source.h`（`EncodedPacketView` + `EncodedPacketSource` + 工厂 `CreatePacketSource()`）+ `src/platform/capture/{ffmpeg_source/ffmpeg_capture.cpp,capture_factory.cpp}` + `src/platform/decoder/rk_mpp_decoder.{h,cpp}` + `src/platform/include/decoder_interface.h`（`set_extradata` / `needs_annexb`，带默认实现） | 🟢 70% | **省掉 mp4 路整次 FFmpeg 软解**：只 demux 出编码包 → MPP 硬解（出口即 NV12）。契约单独立了一个头（`EncodedPacketSource`，**不是** `CaptureInterface` 的重载），守「pipeline 不 include 实现头」——`run_t14_demux_mpp.sh` 断言 3 用 grep 钉住；mp4/mov 的 AVCC 经 `h264_mp4toannexb` / `hevc_mp4toannexb` BSF 转 Annex-B（建失败只试一次后透传），首包不保证带 SPS/PPS 时用 `set_extradata()` 预热（幂等）。逐包喂暴露并修掉两个解码器 bug（背压 `BUFFER_FULL` 当致命错、非阻塞 `MPP_OK+NULL` 废掉 `wait_ms`，见 BUG_CASES §2.50）。T14 = 静态 3 + 动态 12 全 PASS。**未做**：**没有节点在用**（`module_vi` 仍软解；接进节点还差帧内存归属：MPP 出的是 `FrameBuffer` 自有内存而非池块）、H.265 mp4 / RTSP·TS 源未测、无 EOS flush |
| 叠加节点（2026-12-02） | `pipeline/module_osd/{module_osd,osd_params,osd_ai_draw}.*` + `common/preprocess/{frame_drawer,osd_renderer}.*`（PiP 的 RGA 两段式 2026-12-07 起走 `platform/rga`） | 🟢 85% | 声明式**六类**元素（text/box/crosshair/track/pip/**ai**）+ 严格校验（错整体拒）+ `enable=false` 纯透传零开销；PiP 走 RGA 两段式（失败回退 CPU），文字/框/十字全 CPU 直写 NV12；配置外置 `config/osd.json`（`general` + `channels["<id>"]` 整段替换）；**S6 参数对象 `OsdParams`**（写时复制快照）+ 7 个线程安全 `hot_*` 热更 + `stop()` 原子回写该段（只写 dirty、保留 `_comment`）；**M2-2 `ai` 元素（2026-12-06）**：从块上 `kAiResultSlot` 槽位读 AI 检测结果画框 + 类名/置信度标签（`osd_ai_draw.cpp` 纯函数 + COCO 80 类名），与 `ai.json` 的 `draw.enable` 二选一；T9 **307 项**。**通信入口已接（2026-12-03；2026-12-09 起按 `node` 分流）**：`evs_media` 订阅 `evs/v1/media/cmd/#` → 按 `media.json` 的 `node` 交给 `OsdNode` / `VpssNode` / `RecordNode` 的 `hot_*` → 回执 `/rpy`（`seq=0` 不回执），见下一条与 `docs/design/DESIGN_OSD.md` §9 |
| 指令协议层 / 命令通道（2026-12-03 入库 `43383a2`；**2026-12-09 扩到 13 条命令 + `node` 分流**） | `src/comm/protocol/{cmd_protocol,media_protocol}.{h,cpp}` + `media.json`（唯一真源）+ `media_protocol_gen.{h,cpp}`（生成物）+ `scripts/protocol/gen_protocol.py`；媒体侧 `src/main/media/media_command_bridge.{h,cpp}` | 🟢 85% | 信封三层寻址（`cmd` 高字节 = 目标进程）+ 表驱动（加命令 = 改 `media.json` + 重跑生成器，`--check` 判漂移）+ topic/上报也进真源（`transport.directions`，方向 : 表 = 1 : 1）。`evs_media` 已真跑：订阅 `evs/v1/media/cmd/#` → `ParseTopic` → `Decode(JsonWire)` → `CheckTopicComponent`（跨进程越权丢弃）→ `DecodeMediaCommand` → **`FindMediaParam(...)->node` 分流到 `OsdNode` / `VpssNode` / `RecordNode` 的 `hot_*`** → 回执 `/rpy`；**回执策略 = `seq>=1` 才回**（`seq=0` 静默，`send_result` 一处短路）；收包回调只入队、业务在主循环（回调不碰像素/配置写锁），启动期失败由进程层指数退避（B19 同型风险）。**命令集**：OSD 启停/元素级 enable·color·size/十字参数/`osd.patch` 逃生口 + `zoom.ratio`（`0x0120`，int 100…700 = 百分比）+ `record.enable`（`0x0130`）+ `osd.query`/`osd.save`，共 **13 条**，逐条可复制示例 → `src/comm/protocol/README.md` **§11**（T16 守"表 ↔ 分发器 ↔ 节点归属"不漂移；**示例与表的对账脚本目前不在仓库里**，见 STATUS §3 已知缺口）。**未做**：`report` 上报的发布路径（除 `detect`）、`evs_comm` 转发/分发、UDP 帧头与分片、Hex/Bin 线格式的传输层 |
| 主程序 / 编排 | `src/main/media/media_service.cpp`（真源）· `main_media.cpp` / `main_comm.cpp` / `main_upgrade.cpp`（薄壳） | 🟡 70% | 编排真源 `media_service.cpp`：崩溃 handler → 配置 → `MemInit` → `build_all` → 信号 → 有序停止 → `FreeMem`；`src/main/main.cpp` 只剩兼容壳（target 已在 `45466ae` 注释）；`main/test/main_node.cpp` 当前不参与构建 |
| 节点配置管理 | `common/configmgr/*` | 🟢 90% | v1 `node.json` 解析 + 字段级校验（错误带字段路径）+ `${global.*}` 引用展开 + 默认值合并 + v0 `push.json` 单链路适配；`PipelineBuilder`（T5）与真实入口 `main_node.cpp`（T6）已能消费，**入口不再手写装配**（TESTLOG §5.8 / §5.9），`global.pool.blocks/queue_depth/quota_per_channel` 仍未被内存池读取（T10a）。`config/node.json` 已按 4 路定稿（ch0 摄像头 1080p@30 + ch1~ch3 三个 mp4 实测 1024×576@24），T3 验收 `passes=116`（当时口径；现 **118**，TESTLOG §5.7 / §5.90），**4 路同时出帧已实测（TESTLOG §5.10，T7）**，mp4 播完不重播待 T7b |
| 通信层（T6，2026-11-14） | `src/comm/{comm_types,comm_base,udp_comm,mqtt_comm,comm_manager}.{h,cpp}` | 🟡 60% | 抽象基类 `CommBase`（模板方法 + 接收线程 + 状态机 + `last_error()`）+ `UdpComm`（POSIX socket/poll，**零第三方依赖**；server 记住最近对端，client connect）+ `MqttComm`（libmosquitto C API + pimpl，`NO_CONN`/`CONN_LOST` 重连并重订阅，通配订阅时发布主题落到 `evs/v1/comm/evt/*`）+ 全局单例 `CommManager`（工厂/注册表/统一回调）。★ MQTT 的 `kServer` 是**订阅端角色**，broker 是独立进程（libmosquitto 只有客户端 API）。验收 `scripts/tests/run_t6_comm.sh` → 43 项 PASS（MQTT 分支真起 broker 跑通 pub/sub）。**未接主链路、无 TLS、无协议分帧**，见 `src/comm/README.md` §9 |
| 算法 / 流媒体扩展 | 注释中的 `algorithm/streamer` | ⚪ 0% | 仅目录规划 |
| AI 检测节点（2026-12-06：**P1 骨架 + P2 推理 + P3 结果消费 + P4** 完成） | `src/pipeline/module_ai/{module_ai,ai_engine,ai_postprocess,ai_types,ai_track}.{h,cpp}` + `README.md`（`ai_preprocess.*` 2026-12-07 删除 → 预处理走 `platform/rga`）；构建 `cmake/FindRKNN.cmake` + `option(BUILD_AI_RKNN)`（默认 OFF）；配置 `config/ai.json`（默认 `enable=false`）；上报链 `src/comm/protocol/media.json`（`0x01A6 report.detect`）+ `src/comm/comm_base.cpp::SendTo` + `src/main/media/media_command_bridge.cpp::publish_reports` | 🟢 90% | **推理链已打通**：抽帧(`target_fps`) → RGA `NV12(fd)→RGB888(fd)` → `rknn_inputs_set(UINT8)` → `rknn_run` → 输出 9 路 int8 → DFL 解码 + NMS → `"ai"` 槽位；单路 `infer≈16 ms`、`ai0=0.042 ms`（含画框）、`out` 取放 840/840 配平；**四路 120 s 压测** `run=3760`（31.3/s）、`dropped=0`、fps 不掉、线程 32、RSS 169.4 MB；**三层故障隔离**（异常兜底 / 连续 50 帧失败熔断 / 单帧 >3 s 看门狗 + `EVS_AI_FAULT` 注入钩子）。**P3 已做（2026-12-06）**：画框只写 NV12 的 Y 平面（`DrawBoxes`，像素探针 17/17，RTSP 抓帧能在上报框坐标处看到 20 行连亮块）+ `report.detect` 上行（节点有界队列 → 媒体主循环 `publish_reports()` → `CommBase::SendTo`，16 s 36 条报文 / 结构 0 错）。**P4 已做（2026-12-06）**：抽帧判据改 **deadline 累加**（`AiNode::ShouldSubmit`，30 fps 栅格上 7.5 → **8.0 fps**，实跑 `run=80 / 10 s`）+ `test_ai`（76 项离线断言）+ `scripts/tests/run_t11_ai.sh`（5 步，`--run` 实跑 **93 PASS**，含 `draw>0`）+ T8 加 3 条 RKNN 边界（共 20 PASS）。**M2-1 跟踪补帧已做（2026-12-06）**：`ai_track.{h,cpp}`（IOU 贪心关联 + 匀速外推 + EMA 速度，纯 CPU / 零新库；SORT 最简形态，**不是** ByteTrack），`track.enable` 默认 false、开了画框坐标变外推值（上报仍发检测原框）。**未做**：320 输入只有"通路就绪 / 缺 320 模型"（引擎以 `rknn INPUT_ATTR` 为准）、框上文字与 OSD 动态元素（M2-2）、子码流喂 AI（M2-3）、builder 扇出（M2-4）、`report` 方向仍只发不收。设计与分期 → [design/DESIGN_AI.md](design/DESIGN_AI.md) §7；证据 TESTLOG §5.66–**§5.72**；原理 BUG_CASES §2.40–**§2.44**、INTERVIEW §4.48–**§4.53** |
| 测试 | `scripts/tests/*` + `main/test/*` | 🟢 78% | **十四套**可重跑验收脚本 T1/T2/T3/T5/T6/T7/T8/T9/T11/T12/T13/T14/**T15**/**T16**（共 **~1124** 项断言：18+53+**118**+65+43+264（T7 单元+CLI）+20（T8 库边界）+307 OSD+115（T11 AI，含 `--run`）+7（T12 RGA）+6（T13 编解码适配器，内含编→解回环）+4（T14 mp4 直通硬解，内含 12 条回环断言：逐包喂出帧 / 参数集预热 / 旧软解路径回归）+**41**（T15 电子变倍：ROI 纯函数 29 + 配置口径 5 + 源码守卫 5，另含 slot/FrameRef/透传挂载守卫）+**63**（T16 命令分发：patch 形状 / 范围 99·700·800 / 二进制 TLV 与 JSON 同 patch / `node` 归属 / 13 条命令与生成物一致））；**2026-12-07 起 `make test` 一条命令全绿**（之前 T3 断言过时 + `set -e` 让 T5~T11 从没执行，见 BUG_CASES §2.45；T5 的 `test_builder` 由 `BUILD_LEGACY_TEST=ON` 打开、`testnode` 由 `BUILD_TESTNODE` 单独把着）；九个脚本统一用 `BUILD="${BUILD:-out}"`（与 `make` 同一棵构建树）；T8 用 `readelf`/`nm -D`/`ldd` 守库边界（负向实验 6 条 FAIL 证明能抓回退），2026-12-04 新增 4 条（freetype/osd_api 边界），2026-12-06 新增 3 条（`BUILD_AI_RKNN` ↔ `librknnrt`）；T11 分 5 步（离线 101 项 + 构建开关 + 配置自检 + `--run` 实跑 `draw>0`）；T7 的 systemd 停起顺序与失败反补用**假 `systemctl` 脚本**验证（不碰真实 unit）；`main_testpool.cpp` 已与当前代码脱节（默认不编）；仍无 CTest/CI。★ **2026-12-09 现状（必须按这个口径读）**：逐脚本跑 → **14 套 RC=0 全绿**；T3 的旧断言「ch0 的 vpss 当前为 enable=false」已**收口**——默认基线就是 `enable=true`（电子变倍在线：`zoom.ratio=2.0` + push `src_slot=vpss_out`，即真机 E2E 验证过的状态），断言改成校验**两侧口径一致**（三段：`!enable` → 只能 `nv12`；`ratio>1` → 必须 `vpss_out`；`ratio=1` → 两者皆可，另加 `ratio ∈ [1,7]`），T3 **118-0-0**（TESTLOG §5.90 / BUG_CASES §2.57、§2.58）；另 T6 的 MQTT 段需要 broker 在跑，否则 14 条 skip（29/43） |
| 文档/配置/脚本 | `README.md`、`docs/*`、`config/`、`scripts/` | 🟢 80% | HANDOFF / ARCHITECTURE / STATUS + `docs/{ops,design,history,interview}/` 已成体系；`config/` 有 node/push/comm/upgrade/mosquitto/osd 六份；`scripts/{tests,coredump,deploy,run}/` 四类，T1–T14 共 **~1004** 项断言；仍无 CI |
| 进程入口 / 构建选择（2026-11-14） | `src/main/media/`（`evs_media`）· `src/main/comm/`（`evs_comm`）· `src/main/main.cpp`（兼容壳 `EdgeVisionService`）· `src/main/CMakeLists.txt`（`EVS_PROCESS`）· 顶层 `Makefile` | 🟡 50% | 媒体与通信已拆成两个独立可执行，均支持选择性编译（`-DEVS_PROCESS=media\|comm\|upgrade`、`make media`/`comm`/`upgrade`/`proc`），媒体行为与拆分前一致（4 路 `实测=23.82fps`）。**业务面已部分互联（2026-12-03）**：`evs_media` 已建通道收命令（`media_command_bridge` → 按 `node` 分流到 `OsdNode`/`VpssNode`/`RecordNode` 的 `hot_*`（2026-12-09）→ 回执 `/rpy`）；**仍缺**上报 `report/*` 的发布路径、`evs_comm` 的转发/分发、心跳超时判定（协议设计见 DESIGN_IPC）；设备侧 broker（`config/mosquitto.conf` + `evs-broker.service` + `make run-broker`）与 `evs_upgrade` 均已落地（升级见下行） |
| 库依赖边界（2026-11-30 起；**2026-12-04 再拆 `osd_api`**） | `src/common/CMakeLists.txt`（`common_api` / `osd_api` / `frame_pool_api` 三目标）· `scripts/tests/run_t8_deps.sh` | 🟢 95% | `common_api` = crash / configmgr，**不带 MPP、不带 librga、不带 freetype**；`osd_api` = `preprocess/*`（OSD/预处理，**唯一带 freetype 的库**，`PRIVATE` 链）；`frame_pool_api` = MemManager + frame_mem，**唯一带 MPP 的公共库**；`pipeline_api` PUBLIC 链 `common_api`/`osd_api`/`frame_pool_api`，`evs_media` / `decoder` PRIVATE 链 `frame_pool_api`；`evs_comm` / `evs_upgrade` 递归依赖不含 MPP/FFmpeg/ZLM/frame_pool/librga/**freetype**/osd_api（**17 条** T8 断言 + 负向实验） |
| 升级运行时（2026-12-04，**已入库 `3cd5f4b`**） | `scripts/deploy/install.sh`（新增 `layout` + 组件 `abi.json`）· `scripts/deploy/evs-*.{service,target}`（`@@EVS_APP@@`）· `src/upgrade/{proc_util,service_control,slot_manager,health_check,elf_abi,abi_stamp}` · `src/main/upgrade/upgrade_service.cpp` · `config/upgrade.json` 的 `services` / `components` / `own_lib_prefixes` / `platform_lib_dirs` / `abi` 段 | 🟢 85% | **部署形态**：产物按组件闭包装成 `<install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}` + `current`/`previous` 相对指针（出厂预置 previous = current），unit `ExecStart` 指向 `current/<组件>/bin`，`out/lib` 移出 `LD_LIBRARY_PATH`；数据根统一 `/data/edgevision`。**库层**：`proc_util`（不经 shell 的子进程 + 超时杀进程组）、`service_control`（白名单两道 + 逆序停/正序起 + 失败反补）、`slot_manager` 四个桩全部落地（解包 tar 两跳 / 逐文件 sha256+mode+白名单 / rename 原子晋升 / 清理保 current·previous）、`CheckFps` 用 ffprobe 真算帧率。**编排层**：ACTIVATING = 逆序停 → 切链 → 正序起 → 健康检查（停服失败不切链、切链失败起回）；`--apply --dry-run` 打印完整计划；COMMIT 后 `restart --no-block` 重启自身。<br>**M3（单组件）**：`PromoteComponentStaged`（本组件 `rename` + 其余组件**硬链接**克隆 + `version.json` 记来源）+ `elf_abi`（自己解析 ELF64-LE 的 `DT_NEEDED`/导出符号，不调 binutils、不 `dlopen`）+ `abi_stamp`（`sha256(component\|proto_ver\|libs\|non_elf\|exports\|headers)`，存 `<组件>/abi.json`）+ 三道切链前门禁（`CheckOwnAbiStamp` / `CheckAbiRequirements` / `CheckClosure` → `E_ABI` / `E_DEPS`）；发布侧 `evs_upgrade --gen-abi-stamp` 由 `layout` 自动调。<br>**远程命令通道**：`check`/`download` 收尾回 `IDLE` 并补发 `evt/done`（B32：原来 `check` 后 `phase` 卡在 `CHECKING`，`Busy()` 据此把后续 `apply` 永远拒成 `E_BUSY`，云端还拿不到终态）；手工步骤 → `COMMANDS.md` §12.6，细节 → TESTLOG §5.53 / BUG_CASES §2.32。<br>**版本与判重（2026-12-04）**：`.versions` 给每个进程一个版本号（**不带构建戳**）→ 落到 `<组件>/abi.json.version`（**不进 ABI stamp 哈希**）/ `version.json`（组件版本 + 整包 release）/ 清单 `component_version`；设备侧 `CheckManifest` **在整包 `cmp` 之前**判组件版本（同版本 → `E_DOWNGRADE`+「组件版本未变」→ 幂等收尾，实测 18 ms、零下载、不切链；老包缺字段 → 跳过判重）。整包 build stamp 改由**编译**生成（`.build_stamp`；`make` 的 `stamp` target 只在产物 mtime 变新时刷新）→ 同一份二进制反复打包版本号不变，整包判重也能命中。说明 `src/upgrade/README.md` §7.10 / §7.11；证据 TESTLOG §5.60–§5.62；原理 BUG_CASES §2.36 / §2.37。<br>**未做**：配置外置到 `data_root/config`、真实 `/opt/edgevision` 安装（需 root）、掉电轮转恢复、跨机戳一致性 |

## 2. 已实现的主链路能力

1. **采集**
   - `FfmpegCapture`：按 `src` 前缀区分 `/dev/video*`、`rtsp/rtmp/http`、本地文件；解码后统一转 `AV_PIX_FMT_NV12`，按 `((w+127)/128)*128` 行宽写入 `FrameBuffer`。
   - `V4l2Capture`：解析 `设备:宽:高:格式:fps`（如 `/dev/video0:1920:1080:MJPG:30`）。格式段
     `MJPG` → `VIDIOC_S_FMT(V4L2_PIX_FMT_MJPEG)` + libavcodec 软解 + 重复帧去重（真 1080p30 通路）；
     其它（`NV12`/`YUV420P`）→ **YUYV** 输入 + RGA（或 `sws_scale`）转 NV12。MMAP 4 个缓冲。
2. **内存池**
   - `MemManager::MemInit(50)` 预建 50 个 `MemBlock`，每个块挂一个 1920×1080 NV12 `FrameBuffer`，由 `MemPool` 单例统一管理 `free_list_`（这套实现编在 `libframe_pool_api.so`，2026-11-30 起与 `common_api` 分离，见 §1「库依赖边界」）。
   - 块内像素内存由 `FrameBuffer::Allocate()` → `pool::FrameMemAlloc()` 分配：**rk3588 上是 MPP DRM 缓冲**（`mpp_buffer_group_get_internal(MPP_BUFFER_TYPE_DRM)` + `mpp_buffer_get` + `mpp_buffer_get_ptr`，句柄存在 `FrameBuffer::native`），其他平台退回 `new[]`；`Release()` 对称走 `pool::FrameMemFree()`，`MemManager::FreeMem()` 末尾调 `FrameMemDeinit()` 释放整个缓冲组（`mpp_buffer_put` 只回组的 unused 链表，不还系统）。非 rk3588 构建因此不引入 MPP 依赖。
   - 源头节点通过 `MemQueue(OWNER)` 取块；下游节点通过 `MemQueue(USER)` 收块；队列深度 20，满则丢弃最老帧。
3. **编码**
   - `MppEncoder` 支持 H.264/H.265；`prep:hor_stride` 128 对齐、`MPP_FMT_YUV420SP`；固定 QP 33、GOP 150；编码结果通过 `EncodeCallback` 交给上层。
4. **推流**
   - `zlm_rtsp_onekey_start()` 初始化 ZLMediaKit、启动 RTSP 服务、创建 `mk_media` 并初始化视频参数。
   - `zlm_rtsp_input_encodeData()` 按 H.264/H.265 调用 `mk_media_input_h264/265`。
   - `zlm_rtsp_stop()` 按引用计数停止流与服务。
5. **节点编排**
   - `PipelineNode` 提供 `link_to` / `push_input_pipe` / `push_data`，`ViNode` → `PushNode` → `PrintNode` 的连线与线程启停已可运行。
6. **耗时统计**
   - `MemManager::MemInit()` 给每块挂一个 `profile::NodeProfiler`（`MemMeta` slot `"profiler"`），块回收时由 `MemBlock::reset()` 清空。
   - `ViNode` / `PushNode` 在拿到块后 `begin(节点名)`、处理完传下游前 `end(节点名)`（`steady_clock` 微秒；采集侧的节流 sleep 不计入）。
   - 终点 `PrintNode` 按 `config/push.json` 的 `print.interval`（默认 30 帧）打印单行报表：各节点耗时 + 节点合计 + 首尾跨度 + 实测 fps；打印后归还块。
   - 实测 fps 由 `PrintNode` 自己算（上一行报表到本行的帧数 / 墙钟时长），**不能拿 `1000/首尾跨度` 反推**（跨度是重叠窗口，会偏小）。`fps` 配得比采集端高时（如 60 配 V4L2 30fps），实测会稳定在采集端帧率。

## 3. 占位与未完成

- `ProcessorInterface` 仍无实现（**RGA 已有实现，但走的是 `platform/rga` + `rga_interface.h`，不是这个接口**；为什么没复用它见 `src/platform/include/README.md` §4-1）。
- 编解码工厂已补齐（`CreateEncoder()` / `create_decoder()`，见 §1「编解码工厂」行），但**解码器还没有节点用它**（录像回放 / 拉流解码未做）；x86 软编软解仍是旧口径未复活。
- ~~`main.cpp` 未组装任何流水线~~ —— 已过时：真源是 `src/main/media/media_service.cpp`（配置加载 / builder 装配 / 信号 / 有序停止），`src/main/main.cpp` 只剩兼容壳（target 已在 `45466ae` 注释）。
- ~~`scripts/` 为空~~ —— 已过时：`scripts/{tests,coredump,deploy,run}/` 四类齐全；采集源路径已由 `vi.src` 前缀配置化，**编码 QP 仍未配置化**。
- 没有统一日志（`printf`/`std::cout` 混用）、没有指标、没有健康检查。
- 通信层（`src/comm/`，T6，2026-11-14）**已可用，命令下行已接入**：`evs_media` 通过 `media_command_bridge` 订阅 `evs/v1/media/cmd/#` → 按 `node` 分流到 `OsdNode` / `VpssNode` / `RecordNode` 的 `hot_*` → 回执 `/rpy`（`seq=0` 不回执）；**仍缺**上行 `report/*` 发布路径、`evs_comm` 侧转发/分发、心跳超时判定；UDP/MQTT 均无 TLS。设备侧 broker 已随项目托管（`config/mosquitto.conf` + `evs-broker.service`）。
- **升级运行时（2026-12-04）仍未做完的部分**：① ~~单组件升级（M3）~~ —— **已落地**（`kind=component`
  + 硬链接组合 release + `abi_stamp` 门禁，见 §1 的 M3 行与 TESTLOG §5.52）；剩下 ② 配置外置到
  `data_root/config`（`install.sh install` 只建目录，不写配置，unit 仍读仓库 `config/*.json`）；
  ③ 真实 `/opt/edgevision` 安装（本轮只在 `--install-root /tmp/...` 验证过布局）；
  ④ 掉电轮转恢复（`state` 里停在 `ACTIVATING` / `HEALTH_CHECKING` 时的启动自愈）；
  ⑤ 崩溃归因：`crash_handler` 没有 `dladdr` 与 `/proc/self/maps` 快照，共享 `.so` 崩了定位不到模块；
  ⑥ 跨机 ABI 戳一致性（x86 发布机算戳 / aarch64 板端验戳）未实测。
- 没有 CTest/GoogleTest 单测；测试程序均为 `main()` 手工验证。
- `main_testpool.cpp` 仍是旧 API（`GlobalMemManager`、`FrameBuffer*`、`link_to(shared_ptr)`），与当前头文件不匹配，未参与编译。
- **协议文档 ↔ 真源的对账脚本不在仓库里**：`src/comm/protocol/README.md` §11 的 24 个报文样例目前靠一次性脚本
  （`/tmp/check_doc_examples.py`：拿 `media.json` 反查 topic/动作/范围，`24 payload / 0 不符 / 13-of-13 覆盖`）核过一遍，
  没有进 `scripts/tests/` ⇒ **改协议不会自动抓文档漂移**。建议并进 T16（守卫 3f/3g 已是同一个思路）。
- **`OsdParams::Persist()` 关机回写会整体重排 `config/osd.json`**（已知缺陷，未修）：热更过 OSD 参数后退出，
  一次实跑就把 `channels["0"].elements` 的顺序与格式重排（E2E 里发生过），`git diff` 里看不出是哪条命令的效果。
  当前应对：跑完 E2E 用 `git checkout -- config/osd.json` 复原；根治要单独一轮（只回写被改的字段 + 保序），
  届时按硬约束 9/11 补 BUG_CASES 案例。

## 4. 已知问题与风险

### 4.1 P0：阻断构建 / 必现崩溃 / 资源泄漏

| # | 问题 | 位置 | 影响 |
| --- | --- | --- | --- |
| 1 | x86 配置强制从 `install/x86_64` 找 FFmpeg，但仓库只有 `install/rk3588` | `cmake/FindFFMPEG.cmake:11-15` | `cmake -S . -B build` 直接失败，x86 无法开发/调试 |
| 2 | ✅ **P0-2 已修复**（T7，TESTLOG §5.10）：`ViNode` 曾固定创建 `CAPTURE_V4L2`，x86 下工厂返回 `nullptr` | `pipeline/module_vi/module_vi.cpp::run` | 随后 `m_capture->open()` 空指针崩溃；现采集实现由 `vi.src` 前缀选择（`dev:`→V4L2、`file:`/网络流→FFmpeg），工厂返回 `nullptr` 时明确报错并退出该节点线程（不崩、不拖垮其它链路） |
| 3 | ✅ 已修复（`d158eca`）：`read_frame()` 失败时直接 `continue`，未归还已取的 `MemBlock` | `pipeline/module_vi/module_vi.cpp::run` | 配置 fps 高于采集帧率时反复失败，池子几十帧内耗尽，整条链路静默停摆 |
| 4 | ✅ 已修复（`283bab5`）：`enc.open()` 失败时 `continue`，未归还 `MemBlock` | `pipeline/module_push/module_push.cpp::run` | 同上，且编码器会反复重试失败 |
| 5 | ✅ **P0-5 核实为非缺陷**（2026-11-10）：引用计数是**完整**的 —— `MemPool::acquire` → `addUser`、`MemQueue::push` → `MemPool::pushBlock` → `addUser`、`release` → `subUser`，四个节点（vi/vpss/push/print）均为 `push_input_pipe(block)` 与 `m_queue.release(block)` 成对；`git log -S` 显示该链路自首个提交 `787edbd` 就存在（不是后补的补丁）。原判断「第一个下游释放后块被复用」不成立。**但多分支拓扑当前不可达**：`pipeline_builder.cpp:156-159` 只连 `i→i+1`，故 fan-out 相关隐患并入 §4.2 第 24 条重新立项 | ~~`pipeline/pipeline_node.cpp:28-38`~~ | 现网不会出现该问题；真正的风险是"多下游路径从未被执行过"，等配置支持 `next:[]` 时需补用例 |
| 6 | ✅ 已修复（T1）：`zlm_rtsp_stop()` 曾用 `bind_ip + port` 拼流 key（`bind_ip` 从未赋值 → `":8550"` ≠ 注册时的 `"8550"`），服务 key 同样不一致；现由 ctx 自带 `key`，`ServerKey` / `StreamKey` 为唯一生成入口。**同修 ref_cnt 泄漏**：重复注册分支 `ref_cnt++` 后直接 `return`，最后一个流 stop 时计数归不到零、`mk_stop_all_server()` 永不执行 | `platform/rtsp/zlm_push_server.cpp` | 找不到流直接 return，`mk_media` 不释放，服务引用计数无法归零 |
| 7 | ✅ 已修复（T1）：`!out_code` 判断移到函数最前并直接返回，不再"先判空、后解引用" | `platform/rtsp/zlm_push_server.cpp` | 传 `nullptr` 直接崩溃 |
| 8 | ✅ **已修复（2026-12-07，T13 编→解回环验证）**：`MppDecoder` 回调前未分配 `FrameBuffer` 内存就 `memcpy`（往 `fb.data` 指针数组自身写）+ `MppCtx*` 类型错 + 漏 `mpp_init()` + 取帧循环无出口 | `platform/decoder/rk_mpp_decoder.{h,cpp}` | 修前必现段错误；现 `EmitDecoded()` 先 `Allocate` 再按 stride 逐行拷、`DrainFrames()` 有界、工厂 `create_decoder()` 补齐。原理 → BUG_CASES §2.48 |
| 9 | ✅ **P0-9 已修复**（TESTLOG §5.13）：`MemInit()` 里 `new MemBlock` 后未使用已删；`FrameBuffer` 增加 `owned_mem` + `Release()`；`FreeMem()` 按槽 `Release()` → `delete frame`，再删 `NodeProfiler` / `MemMeta` / `MemBlock` ；`Allocate()` 失败改为 `delete frame` + `continue` 并报错 | `common/MemManager/MemManager.cpp::MemInit/FreeMem`、`common/frame_buffer.h::Release` | 修复前每轮 `MemInit(2)+FreeMem()` 净增 12.44 MB 且永不归还；修复后 init 12.52 MB → free 回落 82 kB、6 轮零累积（残余 128 B/轮 `MemSlot` 归第 11 条） |
| 10 | ⚠️ **部分修复**（`FrameBuffer` 生命周期，2026-11-10）：`owned_mem` + `Release()` 让 `Allocate()` 的堆内存可回收；**同日补 RAII**（TESTLOG §5.15）：`~FrameBuffer()` 调 `Release()`、拷贝/赋值 `= delete`，于是「① 可拷贝 → 两份 `owned_mem` 双释放」「② 无析构 → 靠调用方记得 `Release()`」两条关闭，`MemMeta` 里的 `slot_free<FrameBuffer*>` 特化随之删除（`delete frame` 一句即归还）；**仍存在**：③ `capacity` 恒为 `w*h*3`（1080p NV12 实需 2.97 MB、实分 6.22 MB），且 `BindMemory()` 会把它重算成 `w*h*3`，掩盖真实分配大小 | `common/frame_buffer.h:17-135` | 跨链路只能传 `FrameBuffer*`（拷贝已编译期禁止），双释放/漏释放路径关闭；容量语义错误仍使 >1080p 链路失去越界保护 |
| 11 | ✅ **P0-11 已修复**（TESTLOG §5.14）：`MemMeta` 原本用 `unordered_map<string, void*>` 存 `MemSlot<T>*` —— `void*` 既 `delete` 不得（UB 且不调析构），也就永远走不到 `freeObj()`：`set_ptr()` 覆盖同名时旧槽位直接丢（实测 32 B/次）、`VpssNode::ensure_dst_frame()` 挂到 `out_slot_`（默认 `vpss_out`）的帧无人回收、`FreeMem()` 只能按 `imgMap` 点名。现 `MemSlot` 继承 `MemSlotBase`（虚析构）+ `~MemSlot(){ freeObj(); }`；`MemMeta` 改存基类指针，补 `clear()` / 析构 / 删拷贝，`set_ptr` 覆盖前先释放旧槽位（同一指针重复登记则保留在用的对象）；`slot_free<FrameBuffer*>` 先 `Release()` 再 `delete`（该特化已于当日稍晚随 `~FrameBuffer()` RAII 删除，见第 10 条 / TESTLOG §5.15）；`FreeMem()` 统一调 `clear()` | `common/MemManager/MemMeta.h`、`common/MemManager/MemManager.cpp::FreeMem`、`pipeline/module_vpss/module_vpss.cpp` | 修复前每轮 `MemInit(2)+FreeMem()` 残留 128 B（2 块 × 2 槽位），且节点自建槽位的 6.22 MB 整帧漏收；修复后 6 轮恒定 82,080 B，四路 `testnode` SIGINT 打印 `FreeMem: 释放 50 块 / 100 个槽位` 后正常退出 |
| 12 | ✅ 已修复（`9678e42`）：`ViNode` / `PushNode` 的 `std::atomic<bool> running_` 未初始化（C++14 默认构造不写值） | `module_vi.cpp::ViNode`、`module_push.cpp::PushNode` | 内存脏值时 `start()` 里 `running_.exchange(true)` 直接返回，节点线程根本不起，整条链路静默堵死 |
| 13 | ✅ **P0-13 已修复**（TESTLOG §5.11）：`MppEncoder::encode()` 把 `fb->data[0]` 起 `data_size` 字节**一次性 `memcpy`** 进 MPP buffer；而 `FrameBuffer::data[1]`（UV）的偏移由 `BindDataPointers()` 按**池块分辨率**算（`data[1] = base + stride[0] * 池块高`），不等于 `stride[0] * 本帧高` | `platform/encoder/rk_mpp_encoder.cpp::encode` | 本帧比池块小时（1024×576 的 mp4 跑在 1920×1080 池块上）UV 拷到的是本帧 Y 之后的内存残影（上一帧 / 其它链路数据）→ 播放端 **Y 正常、UV 大块绿斑与花屏**。T7 起四路出现不同分辨率才暴露。现 Y、UV 分别从 `data[0]` / `data[1]` 拷贝，UV 紧接 Y 之后 |
| 14 | ✅ **P0-14 已修复**（TESTLOG §5.12）：`MemMeta` 里的 `FrameBuffer` 是**块级共享视图**（`data[0]/data[1]/width/height/stride` 存在块上，四路共用同一个全进程池），`FfmpegCapture::transfer_frame()` 写完自己那帧就把视图改成自己的分辨率（1024×576 / `hw_stride=1024`）再随块归还池子；`V4l2Capture::read_frame()` 取到这种块后**直接沿用** `frame->stride[0]` 去开 `sws_scale`，视图过期时行宽与 `data[1]`（UV）偏移都是错的 | `platform/capture/v4l2_source/v4l2_capture.cpp::read_frame`、`platform/capture/ffmpeg_source/ffmpeg_capture.cpp::transfer_frame` | 四路（1 摄像头 1920×1080 + 3 路 1024×576 mp4）并发时 1080p 路**下半屏（约 47% 以下）全绿、上半屏正常**，且随块复用**间歇出现**（单跑 ch0 时 176 帧全好）。`stride=1024` 写 1080 行只覆盖 `1024×1080` 字节 = 576 行×1920。现两个采集后端**写块前都按自己的输出分辨率重绑视图**（V4L2 固定 NV12 + `sws_scale` 行数校验失败即丢帧），实测四路并发 ch0 坏帧 **0/166**、ch1 **0/73** |
| 15 | ✅ **已修复（2026-12-08）**：① 推流时间戳用**微秒**喂给按**毫秒**解释的 ZLM `mk_media_input_h264/h265` → 实测录下的流相邻帧只差 **90 tick(1 ms)**（应 2970）且出现重复 dts；② `frame_index_` 在 `sendFrame()` 里**按 packet** 自增、每包当一帧推（一帧多包时下半幅会单独成"帧"）；③ `prep:ver_stride` / `mpp_frame_set_ver_stride` 用画面高 1080（CTU 行需 1088）且 `mpp_buffer_get` 只按 1080 分配 → 最后一行 CTU **越界读 8 行 Y + 4 行 UV（23040 B）** | `pipeline/module_push/module_push.cpp::sendFrame/push_frame_to_rtsp`、`platform/encoder/rk_mpp_encoder.cpp::open/encode` | 现按帧推（`pending_encoded_` 累积整帧）+ `pts_ms = 帧号×1000/fps`；编码器 stride 收成 `m_hor_stride/m_ver_stride` 一处算两处用、缓冲按对齐尺寸分配、逐行逐平面拷 + padding 填标准黑（Y=16/UV=128）。取证链与"采集/RGA/编码都被证伪"的依据见 TESTLOG §5.84、原理 BUG_CASES §2.51、面试说法 INTERVIEW §4.62；验收：时间轴 181 包/6.01 s≈30 fps、非正步长 0、verbose 解码零告警、`make test` RC=0（12 脚本 / 0 `[FAIL]`） |
| 16 | ✅ **已修复（2026-12-08）**：`config/push.json` 的 `push.gop` **从未生效** —— `MppEncoder::open()` 把 `rc:gop` 写死成 `fps*5`（5 s 一个 I 帧），`PushNode` 只把配置读进 `m_gop` 就丢掉了（头文件注释还写着"预留未生效"）。直播播放端只能从 **IDR** 起解码，服务端补的是"上一个 IDR 之后的缓存" ⇒ **接上那一刻就落后 ≤ 一个 GOP，且媒体时间轴 1:1 前进、永不缩小**；修时间戳前每帧只前进 1 ms 的"跑飞时间轴"逼播放端丢帧追赶，把这条落后掩盖了（于是"改对之后反而更明显"）。改法：`EncoderInterface::open()` 增第 6 参 `gop`（帧，`<=0` → `fps`）→ `rk_mpp_encoder`（`m_gop` → `rc:gop` + 日志 `gop=30(1000ms)`）/ `ffmpeg_encoder`（`gop_size`）/ `null_encoder` 同步 → `PushNode` 真传配置值。验收 A/B（独立端口）：I 帧间隔直方图 **150 ×3 → 30 ×14**、客户端关键帧 `pts` 间隔 **1.000 s**、**首包即 IDR**；`make`/`make test` RC=0。**未证**：客户端"绝对晚几秒"（本链路无时间基准，需秒表进画面截图对比）。TESTLOG §5.85 / BUG_CASES §2.52 / INTERVIEW §4.63 | `src/platform/{include/encoder_interface.h,encoder/{rk_mpp_encoder,ffmpeg_encoder,null_encoder}.cpp}`、`src/pipeline/module_push/module_push.{h,cpp}` | 已接 `push.gop`，1 s 起步；如需更低可配 15 帧（0.5 s，码率上升，未做） |


### 4.2 P1：功能正确性 / 稳定性 / 性能

| # | 问题 | 位置 | 建议 |
| --- | --- | --- | --- |
| 1 | ✅ 已修复：`pipeline_api` 曾未链接 `rtsp` / `common_api`，`zlm_rtsp_*` 符号无提供者 | `pipeline/CMakeLists.txt`、`module_push.h` | 现为 `PUBLIC platform_api common_api frame_pool_api`（`zlm_rtsp_*` 由 `rtsp` 子库提供）；库边界另由 T8 断言（2026-11-30） |
| 2 | ✅ 已修复（2026-11-12，随「默认构建目录改 `out/`」）：`option(BUILD_RTSP_MODULE "..." ON)` 已补，新构建目录也会编 `rtsp`。历史上它靠 `build/CMakeCache.txt` 手工值掩盖，关掉时 `pipeline` 因缺 `avformat.h` / `zlm_push_server.h` 编译失败 | `platform/CMakeLists.txt:34` | — （验证见 TESTLOG §5.18） |
| 3 | V4L2 非阻塞 `DQBUF` 未用 `poll/select`，失败仅 `usleep(2ms)` | `v4l2_capture.cpp:163-169` | 使用 `poll()` + 超时，避免忙等与固定延迟 |
| 4 | V4L2 输入固定 YUYV，输出宽高固定 1920×1080，忽略池块实际容量 | `v4l2_capture.cpp:67-90`、`183-192` | 用 `VIDIOC_S_FMT` 返回的实际宽高；输出前校验 `capacity/data_size` |
| 5 | V4L2 `open()` 失败路径直接 return，未 `munmap`/`close` | `v4l2_capture.cpp:60-145` | RAII 或统一 `close()` 清理 |
| 6 | FFmpeg 采集构造了 `AVDictionary options` 与 `ifmt`，但 `avformat_open_input(..., nullptr, nullptr)` 未传入 | `ffmpeg_capture.cpp:15-55` | 传入 `&options`/`ifmt`，并用 `av_dict_free` 释放 |
| 7 | ✅ **已修复（2026-12-07）**：MPP 解码未处理 `info change`、未把输出接回内存池 | `rk_mpp_decoder.cpp::DrainFrames` | 现 `info_change` 分支回灌 `MPP_DEC_SET_OUTPUT_FORMAT` + 置 `MPP_DEC_SET_INFO_CHANGE_READY`；输出走 `EmitDecoded()` 拷进 `FrameBuffer::Allocate` 的内存（**仍未直接写池块** —— 没有节点调用解码器，等录像回放立项时再接） |
| 8 | x86 软编/软解与接口不一致，且使用已移除 API | `ffmpeg_encoder.h:16`、`ffmpeg_decoder.cpp:6,67-69` | 对齐 `CodingType`、`data[]/stride[]/fmt`，删除 `avcodec_register_all()` |
| 9 | `MemPool` 在无锁状态下读取 `free_list_.size()` | `MemPool.cpp:158`、`176` | 把 size 判断移入 `free_mtx_` |
| 10 | ✅ 已修复（2026-11-10，随 P0-11）：`MemMeta::data<T>()` 改用 `dynamic_cast<MemSlot<T>*>` 校验，类型写错返回空并打一行 `[MemMeta] 槽位 "x" 的类型不是 …` 日志，不再是 UB | `MemMeta.h::data` | — |
| 11 | ✅ 已修复（`283bab5`）：推流参数硬编码——端口 8550、`live/ch0`、1920×1080、H.265 已改由 `config/push.json` 驱动；`gop` 仍未透传 | `module_push.cpp::set_data` / `init_zlm_push` | 已按通道下发；剩余项见 ROADMAP |
| 12 | ✅ 已修复（`283bab5`）：编码 PTS 用文件级全局 `frame_index_`，多实例/多通道共享 | `module_push.cpp::sendFrame` | 已改为每实例成员，步长按配置 fps；**2026-12-08 再修**：单位改**毫秒**（`pts_ms = 帧号×1000/fps`）、`frame_index_` 改**按帧**自增、推流改按帧（`push_frame_to_rtsp()`），见 §4.1 第 15 条 / TESTLOG §5.84 |
| 13 | 首帧只打开编码器、不编码 | `module_push.cpp::run` | 打开后同帧继续编码，减少一帧延迟 |
| 14 | ZLMediaKit 发送加全局锁，且逐帧 `printf` + `fflush` | `zlm_push_server.cpp:145-158`、`module_push.cpp::sendFrame` | 按流加锁或无锁队列；日志分级并限流 |
| 15 | `mk_media_input_h264/265` 返回值为实际消费长度，封装层始终返回 `ZLM_ERR_OK` | `zlm_push_server.cpp:148-158` | 校验返回值，处理半包/失败 |
| 16 | ✅ 已修复（`29ab58b`，T6，TESTLOG §5.9）：`main_node.cpp` 在停止逻辑前 `while(1)` 永久阻塞，`stop()` 永不执行 | `main_node.cpp` | 已删除死循环，改为 `SIGINT/SIGTERM → stop_all（正序）→ FreeMem → return 0` |
| 17 | `main_testpool.cpp` 使用不存在的 `GlobalMemManager` 与旧 `FrameBuffer*` | `main_testpool.cpp:62,141-143` | 按当前 `MemBlock`/`MemPool` API 重写或删除 |
| 18 | ⚠️ **部分修复（2026-12-07）**：工厂补齐 —— `create_decoder()` 已实现（rk3588=`MppDecoder` / 其它=`NullDecoder`），并新增 `CreateEncoder()`（rk3588=`MppEncoder` / 其它=`NullEncoder`），`module_push` 已改为只依赖接口 | `platform/include/{encoder,decoder}_interface.h`、`platform/{encoder,decoder}/*.cpp` | 剩：x86 软编/软解实现仍是旧口径（`ffmpeg_encoder.cpp` / `ffmpeg_decoder.cpp` 未参与编译），复活属独立任务；`T13` 守「工厂符号必须存在」 |
| 19 | `ffmpeg_capture` 以固定 30fps 覆盖源帧率，`ViNode` 再按配置 fps 节流 | `module_vi.cpp::run` | 以源帧率为准，节流只做补偿，避免双重限速 |
| 20 | `MemQueue::Size()` 不加锁读 `user_queue.size()`，与 `push()`/`pull()` 并发是数据竞争；`module_print` 每帧 `printf` 无节流 | `MemPool.cpp::Size/push/pull`、`module_print.cpp::run` | `Size()` 内加锁（或用原子计数）；日志按级别限流（如每 N 帧一行） |
| 21 | `MemBlock::reset()` 不重置 `user_cnt` / `user_list`；成员 `void *owner` 从未赋值也从未使用 | `MemPool.cpp::MemBlock::reset`、`MemPool.h:62` | `reset()` 归零计数与列表；删掉 `owner` 或真正用它标识持有者 |
| 22 | `MemBlock::subUser(name)` 按名 `remove` **全部**同名项却只 `--user_cnt`（同名 `addUser` 两次后计数与列表不一致） | `MemPool.cpp::MemBlock::subUser` | 改成"找到第一个就 `erase` 并返回"，或用 `unordered_map<name,cnt>` 记计数 |
| 23 | `MemQueue::getBlock(uint64_t timeout)` 的 `timeout` 是无符号，函数内却判 `timeout < 0`（死分支），也无法表达"永久阻塞" | `MemPool.cpp::MemQueue::getBlock` | 改 `int64_t`（`-1` = 永久等待）或改用枚举；删死分支 |
| 24 | **fan-out 拓扑不可达**：`PipelineBuilder` 只连 `i→i+1`，`push_input_pipe()` 的多下游分支（含引用计数路径）从未被真实触发 | `pipeline_builder.cpp:156-159` | 配置支持 `next: []` 多下游；补一条多分支 L2 用例（同块两下游、下游各自 `release`）后再启用 |
| 25 | ✅ 已修复（2026-12-04）：OTA 下载层四处 —— ① `evt/progress.percent` **恒 0**（`curl -sS` 关掉输出 + `waitpid(…,0)` 阻塞 = 无观测点）；② 父进程被停后 **curl 变孤儿**继续下完；③ `.part` 被污染后**永久 `E_HASH`**（`-C -` 只按偏移续、校验失败又不删 `.part` → 毒化自持）；④ 远端不支持 Range 时**永久 `E_NET` + 裸「curl 退出码 33」** | `src/upgrade/fetcher.{h,cpp}`、`src/main/upgrade/upgrade_service.cpp::DoDownload` | 已修：`ProgressFn` + `stat(.part)` 轮询（上限 99）；`PR_SET_PDEATHSIG`；「下载+校验」两轮自愈（删 `.part` 只一次）；curl 33 删 `.part` 全量重下。原理 BUG_CASES §2.33 / INTERVIEW §4.40 / TESTLOG §5.58。仍未做：**中途取消接口**、速率与剩余时间估算 |

### 4.3 P2：工程质量

- ~~`config/`、`scripts/` 为空~~ —— 已过时：`config/` 有 node / push / comm / upgrade / mosquitto 五份配置，`scripts/` 分 tests / coredump / deploy / run 四类；`docs/` 已拆成 HANDOFF / ARCHITECTURE / STATUS + `ops/`（命令与崩溃）/ `design/` / `history/` / `interview/`。
- 日志混用 `printf`、`std::cout`、`std::cerr`，无时间戳/级别/模块名，难以定位板端问题。
- 无单元测试与 CI；`out/`（默认构建）与历史 `build/` 产物与源码同仓（均被 `.gitignore` 忽略，但本地残留旧缓存/旧产物易误用，见 HANDOFF §1.5）。
- 命名：节点目录已统一为 `module_*`（2026-11-30 全仓改名）；仍有 `ZlmServerStreamHandle` / `MppEncoder` 风格混用。
- 大量注释掉的配置代码（MPP CBR/VBR/QP、安全发包等）增加阅读成本，建议移到配置或文档。

## 5. 优化建议

### 5.1 架构收敛（最高优先级）

1. **在现有 `MemPool + MemBlock + MemQueue` 上补齐引用计数。** 保留 `common/MemManager` 单例池，把 `user_cnt` 升级为块级原子引用计数，使一个源可以安全扇出到编码、算法、录像多个下游。这样可以获得：
   - 块级 `refcnt`，天然支持一个源多个下游（编码、算法、录像）；
   - 池容量与水位可观测，避免所有通道争抢同一个全局 `free_list_`；
   - 类型化 slot 统一计算图像/结构体大小，新增格式只需注册。
2. **统一 include guard。** 所有头文件加模块前缀（如 `EVS_MEM_BLOCK_H`），目录名与命名空间统一（`evs::core`）。
3. **明确模块边界。** `platform` 只依赖抽象接口，不依赖 `pipeline`；`pipeline` 依赖 `platform_api + common_api + frame_pool_api`；`main` 只做装配。用 `target_link_libraries(... PUBLIC/PRIVATE)` 表达真实依赖，禁止依赖可执行文件层“补链”。（**2026-11-30 已落地**：MPP 从 `common_api` 剥离到 `frame_pool_api`，`evs_comm` / `evs_upgrade` 不再加载 MPP，边界由 T8 断言。）
4. **统一 cmake 配置入口。** 提供 `cmake/options.cmake`，集中定义 `BUILD_PLATFORM_*`、`BUILD_RTSP`、`BUILD_TESTS`、`ENABLE_ASAN` 等开关；为 x86 提供 `install/x86_64` 或允许 `pkg-config` fallback。

### 5.2 内存与零拷贝

- **让 FrameBuffer 成为“视图 + 元数据”**：`data[3]` 指向池块 `MemBlock` 的 slot，禁止在 `FrameBuffer` 内 `new/delete`；由 `MemBlock` 的引用计数决定归还时机。（**已部分落地 2026-11-11**：`new/delete` 已收敛到 `common/frame_mem.{h,cpp}` 单一分配边界，rk3588 上拿的是 MPP DRM 缓冲；`FrameBuffer` 仍持有 `owned_mem/native`，尚未完全退化为纯视图。）
- **消除 MPP 编码前的 `memcpy`**：池块在 rk3588 上已经是 MPP DRM 缓冲（`mpp_buffer_get`），下一步用 `mpp_buffer_import`（`MPP_BUFFER_TYPE_EXT_DMA`）把池块句柄直接交给编码器，或让采集直接写 DMA 缓冲；至少要避免“池内存 → 新 MppBuffer”的整帧拷贝（当前仍是 `memcpy`，见 STATUS §4.2 / TESTLOG §5.16「未做」）。**RGA 侧已实测证明「拿 fd 直传硬件」这条路走得通（`mpp_buffer_get_fd` → `importbuffer_fd`，TESTLOG §5.17），编码器侧同理可省掉这次整帧拷贝。**
- **RGA 预处理**：V4L2/MPP 输出后直接用 RGA 做缩放/格式转换（NV12↔RGB、裁剪、旋转），替代 `sws_scale`，降低 CPU。
  **采集侧已落地（2026-12-07）**：V4L2 的「YUYV→NV12 + 缩放」一条 `blit` 做完（**1.65 ms/帧 vs sws ≈8 ms**，
  [TESTLOG §5.81](history/TESTLOG.md)），OSD 的 PiP 与 AI 的 NV12→RGB888 也走同一个 `platform/rga` 子库；
  **FFmpeg 源（mp4 三路）这条已定案「不做」（2026-12-07，实测 + 驱动双重否定）**：
  ① 那步 `sws_scale`（yuv420p→NV12，1080p 1:1）实测只要 **0.53 ms/帧** —— 源是解码器的 CPU 缓冲、
     目标是池块，**慢的是"读" dma-buf（2.92 ms）而不是"写"**；三路满帧合计 ≈0.05 核，换硬件最多也就省这么多
     （此前记的「≈2~2.5 ms」是错把 V4L2 那一路的数字搬过来的，见 [TESTLOG §5.82](history/TESTLOG.md)）；
  ② 而且 RGA **根本做不了**：三平面 `YUV420P` 被调度到 RGA2E(**core 4**)，本板它映射不了 dma-buf
     （dmesg `rga_mm_map_dma_buffer core[4] … ret[-5]`；MPP DRM / dma-heap system / uncached 三种缓冲全试过），
     T12 第 ⑦ 段把这条当**翻红告警**钉住了。真正的大头是**编码器侧的整帧 `memcpy`** 与**软解本身**
     （后者 → MPP 硬解，出口即 NV12，连色转都省了）。
  下面是 2026-11-11 首次实测的结论，实现细节照它做（探针源码 `/tmp/rga_probe{,2,3,4,5}.cpp`）：

  - **内存直传（零拷贝）**：池块是 MPP DRM 缓冲，直接 `mpp_buffer_get_fd(fb->native)` → `importbuffer_fd()`（`im_handle_param_t{w,h,format}`）→ `wrapbuffer_handle()`；**不要**找物理地址、**不要** memcpy、**不要** flush cache（DRM 映射非 cacheable，CPU 写完硬件立即可见）。用完必须 `releasebuffer_handle()`；**fd 归 MPP 管，不许 `close()`**。
  - **格式映射**：`FMT_NV12` → `RK_FORMAT_YCbCr_420_SP`、`FMT_YUV420P` → `RK_FORMAT_YCbCr_420_P`、`FMT_BGR888` → `RK_FORMAT_BGR_888`。NV12→RGB888 走 BT.601 limited（纯 Y=64 得到 `(55,55,56)`），**不要按 `Y==64` 写断言**。
  - **已实测可用的调用**：`imcopy`（两帧逐字节不一致 0）、`imcvtcolor`、`imresize`（1080p→720p，纯色 Y 保持 64）、`imcrop(src,dst,rect)`（裁剪位置精确到像素）、`improcess()`（`src_rect`+`dst_rect` 一步裁剪+缩放；`dst_rect` 的 x/y 就是贴图位置）。
  - **必须内置回退（不写一定踩）**：矩形**宽度 < 68** 驱动直接拒，只回一句 `RGA_BLIT fail: Invalid argument`（实测 64/66 失败、68 起通过；**高度无此下限**，16 高也能过；面积无关；宽度须偶数，否则报 `src, Error yuv not aligned`）→ 窄条 / 小图标走 CPU。`imblend()` **没有 rect 参数**、按整块 dst 算缩放比（64×32 贴 720p 直接 `scaling more than 1/16 ~ 16 times`），**不要用**，一律 `improcess(..., IM_SYNC | IM_ALPHA_BLEND_SRC_OVER)`。
  - **叠字暂不走 RGA**：alpha 混合能提交，但输出值不符预期（`Y(0,0)=205` 期望 ~70、`UV(0,0)=(110,25)` 期望 ~(109,184)），通道序 / alpha 语义未标定；要用就先做「逐通道纯色 + 不同 alpha 回读」标定，或改试 `imosd()` / `imcolorkey()`。当前 CPU 叠字（`OsdRenderer` → `FrameDrawer::blit` 直接写 `data[]`，即同一块 DRM VA）**零改动可用**。
  - **前置改造**：`FrameMemFd()` / `FrameBuffer::fd` 尚未暴露（封装前先加）；注意 `BindMemory()` 出来的视图帧 `native == nullptr`，取 fd 前必须判空。
  - **构建注意**：板端 `/usr/local/include/rockchip/` 下 17 个 RGA 头是 **0 字节空壳**（MPP 头正常），`cmake/FindRGA.cmake` 的 `find_path` 会误判 `RGA_FOUND`；编译显式用 `3rdparty/rk3588/librga-1.9.1/include`，并给 CMake 加「头文件非空」校验（命令与判读见 [COMMANDS §4.6 / §9](ops/COMMANDS.md)）。
  - **建议落地顺序**：① 编码器零拷贝（`mpp_frame_set_buffer`，去掉 `rk_mpp_encoder.cpp` 两段 `memcpy`，4 路 1080p ≈ 360 MB/s）→ ② `FrameMemFd()` + `FrameBuffer::fd` → ③ `src/platform/processor/rk_rga_processor.*`（cvt/resize/crop/paste，内置「宽 < 68 回退 CPU」）→ ④ 需要 RGA 叠字时再做 blend 标定或 `imosd()`。
- **池容量与水位**：按 `帧率 × 最大处理延迟 × 下游分支数` 估算块数；提供 `acquired/free/dropped` 计数与高水位告警。
- **生命周期 RAII**：为 `MemBlock` 设计 `BlockRef`（类似 `shared_ptr` 的轻量句柄），在析构时自动 `release`；所有 `continue`/异常路径都不会漏归还。
- **零拷贝边界清晰**：跨线程只传 `MemBlock*`（带引用计数）；跨进程/网络再序列化；不要在回调里保存裸 `FrameBuffer*`。

### 5.3 流水线与线程

- **类型化队列**：`BlockQueue` 封装 `mutex + condition_variable + 容量 + 丢弃策略`；提供 `push/pop(timeout)/close()`，停止时 `close()` 唤醒所有等待者。
- **背压策略可配置**：`DROP_OLDEST`（实时预览）/`BLOCK`（录像）/`DROP_NEWEST`（告警），并在 `set_data` 中选择。
- **多下游引用计数**：`dispatch_to_children` 先对每个下游 `add_ref`，下游处理完各自 `release`；源节点最后释放自己的引用。
- **节点状态机**：`Created → Initialized → Running → Stopping → Stopped → Error`，`start/stop` 幂等，重复调用安全；析构前必须 `unlink_all`。
- **异常隔离**：节点 `run()` 外层 `try/catch`，单节点异常只标记该节点 `Error`，不拖垮进程；回调中禁止抛异常。
- **时间戳统一**：采集侧写入 `pts_us`（源时间基），编码侧只做换算；不要用“帧序号 × 33ms”假装时间戳，否则断流/重连后音画/播放器会异常。

### 5.4 平台层

- **采集**：V4L2 使用 `poll` + `VIDIOC_QUERYCAP/S_FMT/G_FMT/S_PARM`，把实际宽高/stride/格式写回 `FrameBuffer`；FFmpeg 传入 `AVDictionary`，支持 `rtsp_transport=tcp`、超时、重连、`av_seek_frame` 循环播放。
- **编码**：MPP 增加 `MPP_ENC_SET_HEADER_MODE`、EOS flush、关键帧请求、动态码率/帧率；把 CBR/VBR/FIXQP 做成配置项，而不是注释代码。
- **解码**：完成 `info change` 的 buffer 重分配；输出直接写池块；与编码器共用 `EncoderConfig/DecoderConfig`。
- **工厂**：补齐 `create_capture/create_encoder/create_decoder/create_processor`，按 `TARGET_PLATFORM` 或运行时能力选择实现；对外只暴露接口头。
- **x86 可调试**：用 FFmpeg 软编/软解 + 文件源跑通完整链路，作为 CI 与开发机回归基线；RK 专有代码用条件编译隔离。

### 5.5 推流与协议

- 修复 `zlm_rtsp_stop()` 的 key：统一 `StreamKey(port, app, stream)`，不要混入空 `bind_ip`。
- 每路流独立锁/队列，避免全局 `g_mtx` 串行化所有通道；`mk_media_input_*` 的返回值要检查。
- 缓存 SPS/PPS/VPS，在关键帧前补发；确保播放器中途接入可解码。
- 支持多通道：`port/app/stream` 由配置生成；停止时引用计数归零再 `mk_stop_all_server()`。
- 增加断流检测与自动重连（采集侧）与推流侧超时清理。

### 5.6 配置、日志与可观测性

- **配置**：`config/channels.json` 描述通道（源地址、分辨率、帧率、编码类型、码率、RTSP 路径、启停策略），启动时加载并校验；支持 `SIGHUP` 热加载。
- **日志**：统一 `Logger`（级别、时间、线程、模块、通道），支持输出到文件与环形缓冲；高频日志限流。
- **指标**：每通道采集帧数、编码帧数、发送字节、队列深度、丢帧数、错误码；通过 HTTP `/metrics` 或共享内存暴露。
- **健康检查/看门狗**：节点心跳超时自动重启；进程崩溃写 core/回溯。
- **优雅退出**：`SIGINT/SIGTERM` → 停止采集 → flush 编码器 → 停止推流 → 归还所有块 → 退出。

### 5.7 工程质量

- 引入 CTest + GoogleTest（或 Catch2），优先覆盖：内存池生命周期、队列满/超时、引用计数、ZLM key 逻辑、配置解析。
- CI：x86 构建 + 单测 + ASan/UBSan；RK 交叉构建只编译不运行；产物归档。
- 静态检查：`clang-tidy`、`cppcheck`；编译开启 `-Wall -Wextra -Werror`（分阶段）。
- 压测：`ffmpeg -f lavfi -i testsrc` 模拟源，4 路 1080p30 连续 72 小时，记录内存/RSS/丢帧/延迟。

## 6. 测试与验证现状

- **可重跑验收（`scripts/tests/`）**：T1 RTSP key（18）· T2 配置解析（53）· T3 `node.json` 全量（118）· T5 builder（64）· T6 通信（43，MQTT 分支需 broker）· T7 升级（**264** 单元+CLI）· T8 库依赖边界（**20**）· T9 OSD（**307**，含 M2-2 `ai` 元素 O 段 51 项）· T11 AI（**101** 离线 + 19 脚本项）· T12 RGA 适配层（**6**，含像素级）· T13 编解码适配器（**6**，含编→解回环）· T15 电子变倍（**41**）· T16 媒体命令（**63**），共 **~1124 项**；`make test` 按 `run_t*.sh` glob 串联。
- **冒烟 / 长跑**：`make run-media`（4 路出帧，SIGINT → `FreeMem` → rc 0）、`make run-all`（broker + 三进程）、`make run-comm` / `make run-upgrade ARGS="--status"`；崩溃采集链路见 TESTLOG §5.19 / §5.23。
- 仍没有 CTest/GoogleTest 与 CI；`main_testpool.cpp` 使用旧 API，未参与编译；`run_t1/t2/t3/t5` 仍硬编码历史构建目录 `build/`（`run_t6/t7/t8` 用 `out/`，见 `scripts/tests/README.md` §3）。
- x86 侧仍会在 CMake 配置阶段失败（P0-1，缺 `install/x86_64`）；RK 侧主链路已实测。
- 建议顺序：补齐 x86 依赖 / 修 `main_testpool`，再引入 CTest + ASan/UBSan 与 4 路压测；排期见 [ROADMAP.md](design/ROADMAP.md)。

[返回 README](../README.md)
