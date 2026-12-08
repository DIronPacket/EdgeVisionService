# EdgeVisionService 架构设计

> 描述当前代码的分层、目录、数据流、内存/线程模型、平台接口与扩展方式。
> 当前现状与已知问题见 [STATUS.md](STATUS.md)；未来计划见 [ROADMAP.md](design/ROADMAP.md)；项目入口见 [README](../README.md)。
> 最后更新：2026-12-02；适用分支：`rk3588`（代码校准点 = `feat(osd)` 叠加节点 S0–S6；前一校准点 `14c00ab`）。
> ★ **校准说明**：§1 目录图、§2.1 依赖、§3 构建现状已按 2026-11-30 现状重写（帧内存池拆出 `frame_pool_api`、
> 三进程、录像节点、设备侧 broker）；§2.2 的 fps 实测表与 §4.2 的配置草案保留 2026-11-05 的原始数据
> （那是当时的实测证据，不回改）。事实快照以 [HANDOFF.md](HANDOFF.md) §0 / §1.2 为准。

## 1. 目录结构

```text
EdgeVisionService/
├── CMakeLists.txt              # 平台识别、库类型、全局输出目录
├── cmake/                      # FindFFMPEG / FindMPP / FindZLMediaKit / FindMosquitto / FindRGA + toolchain
├── config/                     # node.json（v1 多链路）/ push.json（v0）/ comm.json / upgrade.json / mosquitto.conf
├── docs/                       # 总索引 README.md；HANDOFF / ARCHITECTURE / STATUS 在根，
│                               # design/ ops/ history/ interview/ 四类子目录
├── scripts/
│   ├── tests/                  # T1/T2/T3/T5/T6/T7/T8 可重跑验收（不需要硬件）
│   ├── coredump/               # 崩溃现场：体检 / 开 core / 符号化 / 解析 / 归档 / gcore
│   ├── deploy/                 # systemd：evs.target + broker/media/comm/upgrade/rollback + install.sh
│   └── run/                    # out/ 与 build/ 的 start.sh + 三进程 run-all.sh
├── install/rk3588/             # FFmpeg、MPP、ZLMediaKit、RGA、mosquitto、OpenSSL 的头与库
├── src/
│   ├── CMakeLists.txt          # 聚合 common / pipeline / platform / comm / upgrade / main
│   ├── common/                 # → libcommon_api.so（与硬件无关）+ libframe_pool_api.so（帧内存池，唯一带 MPP）
│   │   ├── frame_buffer.h      # 多平面 FrameBuffer（data[3] + stride[3] + owned_mem/native；析构即归还，拷贝已删）
│   │   ├── frame_mem.{h,cpp}   # 帧内存唯一分配边界：rk3588 = MPP DRM 缓冲，其他平台 new[]（编在 frame_pool_api）
│   │   ├── json.hpp            # nlohmann/json 单头库
│   │   ├── configmgr/          # node.json 解析 / 校验 / ${global.*} 展开（编在 common_api）
│   │   ├── profiler/           # 耗时统计（header-only，不产生 .so 符号）
│   │   ├── MemManager/         # MemMeta / MemPool / MemQueue / MemManager（编在 frame_pool_api）
│   │   ├── preprocess/         # 预处理框架（门面 + 转码 + 画框 + OSD，细节见其 README.md）
│   │   ├── crash/              # 崩溃现场采集：信号 handler → 报告 → 解除屏蔽重抛 → core
│   │   └── media_define.h      # 图像 / 编码公共枚举
│   ├── comm/                   # → libcomm_api.so：CommBase + UdpComm / MqttComm + CommManager
│   ├── upgrade/                # → libupgrade_api.so：manifest / verifier / fetcher / slot_manager / health_check
│   ├── platform/
│   │   ├── include/            # 抽象接口：capture / decoder / encoder / processor
│   │   ├── capture/            # FfmpegCapture + V4l2Capture + 工厂
│   │   ├── encoder/            # MppEncoder（RK）、FfmpegEncoder（x86，未完成）
│   │   ├── decoder/            # MppDecoder（RK，草稿）、FfmpegDecoder（x86，未完成）
│   │   └── rtsp/               # ZLMediaKit C API 封装（RTSP 服务 + 推流）
│   ├── pipeline/               # → libpipeline_api.so
│   │   ├── pipeline_node.{h,cpp}     # PipelineNode（MemQueue、wants_encoded_packet）
│   │   ├── node_factory.{h,cpp}      # T5：type → 节点（内置 vi/vpss/push/print/record/osd）
│   │   ├── pipeline_builder.{h,cpp}  # T5：拓扑校验 + 装配 + 批量启停
│   │   ├── encoded_packet.h          # EncodedPacket / AnnexBHasIdr（录像节点的码流载体）
│   │   ├── module_vi/                # 采集源节点 ViNode
│   │   ├── module_vpss/              # 预处理节点 VpssNode（电子变倍：一条 RGA blit 裁 ROI+放大，可总线热更 zoom.ratio）
│   │   ├── module_push/              # 编码推流节点 PushNode（并向 MemMeta 发布 "encoded"）
│   │   ├── module_record/            # 录像节点 RecordNode + Mp4Muxer（fmp4 / es / nv12）
│   │   ├── module_osd/               # 叠加节点 OsdNode（text/box/crosshair/track/pip）+ OsdParams（热更/回写）
│   │   └── module_print/             # 耗时打印节点 PrintNode（流水线终点）
│   └── main/                   # 进程入口（2026-11-14 拆分，2026-11-15 增 upgrade）
│       ├── CMakeLists.txt      # EVS_PROCESS=all|media|comm|upgrade（可逗号组合）
│       ├── media/              # evs_media：main_media.cpp（入口）+ media_service.cpp（编排真源）
│       ├── comm/               # evs_comm：main_comm.cpp（config/comm.json → CommManager → 信号退出）
│       ├── upgrade/            # evs_upgrade：main_upgrade.cpp + upgrade_service.cpp（状态机真源）
│       ├── main.cpp            # 历史兼容壳 EdgeVisionService（调同一个 evs::media::Run()；target 已注释）
│       └── test/               # testnode / testpool / 旧测试（部分未编译）
└── out/                        # 构建产物（默认，不入库）；build/ 为历史构建目录（可删）
```

## 2. 总体架构

### 2.1 分层与 CMake 依赖

| 库 / 目标 | 内容 | 依赖（PUBLIC / PRIVATE） |
| --- | --- | --- |
| `common_api` | crash / configmgr / preprocess（`json.hpp`、`profiler/` 头文件也在其 include 路径下） | 无第三方；**不带 MPP**（2026-11-30 起，T8 断言） |
| `frame_pool_api` | `MemManager/{MemPool,MemManager}.cpp` + `frame_mem.cpp` | `librockchip_mpp`（rk3588，**PRIVATE**）；不反向依赖 `common_api` |
| `pipeline_api` | `pipeline_node` / `node_factory` / `pipeline_builder` / `module_*` | PUBLIC `platform_api` + `common_api` + `frame_pool_api`；PRIVATE FFmpeg（`module_record/mp4_muxer.cpp`） |
| `comm_api` | `comm_base` + `udp_comm` / `mqtt_comm` + `comm_manager` | `libmosquitto`；**不链** frame_pool / MPP / FFmpeg / ZLM（T8 断言） |
| `upgrade_api` | `manifest` / `verifier` / `fetcher` / `slot_manager` / `health_check` | PUBLIC `common_api` + `OpenSSL::Crypto`；**不链** frame_pool（T8 断言） |
| `platform_api` | `INTERFACE` 聚合层：capture / decoder / encoder / rtsp | 子库各自链 FFmpeg / MPP / ZLM；`decoder` 额外 PRIVATE 链 `frame_pool_api`（栈上 `FrameBuffer` 析构要 `FrameMemFree`） |

可执行文件（`src/main/`）：

| 可执行 | 链的库 |
| --- | --- |
| `evs_media` | `pipeline_api` + `platform_api` + `common_api` + `frame_pool_api` + `comm_api`（预留）+ FFmpeg / ZLM |
| `evs_comm` | `common_api` + `comm_api`（**不链** frame_pool / pipeline） |
| `evs_upgrade` | `common_api` + `comm_api` + `upgrade_api`（**不链** frame_pool） |
| `EdgeVisionService` | 同 `evs_media`；**该 target 已在 `45466ae` 注释掉**，`out/bin/EdgeVisionService` 为旧产物 |

三条要点：

1. `platform_api` 是 `INTERFACE` 库，本身不产生二进制，只聚合子模块与头文件路径。
2. **"谁带 MPP" 是链接期事实**：`frame_pool_api` 里调 `mpp_buffer_get`，所以只有它（以及链它的 `pipeline_api` / `evs_media` / `decoder`）会 `DT_NEEDED librockchip_mpp`。早期 `frame_mem.cpp` 编在 `common_api` 里，导致纯 MQTT 的 `evs_comm`、纯 OTA 的 `evs_upgrade` 也在 `main()` 之前跑 MPP 的 `INIT_ARRAY`（启动打印 `mpp_platform: client 12 driver is not ready!`）；把 `PUBLIC` 改 `PRIVATE` 不管用，只能搬文件（[BUG_CASES §2.20](history/BUG_CASES.md)）。
3. 这条边界由 `scripts/tests/run_t8_deps.sh` 的 13 条 `readelf` / `nm -D` / `ldd` 断言守住（`make test` 自动纳入；第 13 条是 `librga` 只随 `pipeline_api` 走的归属断言，S5 起）；改库依赖必须重跑。

> 历史结论（已修正）：早期本文写「`pipeline_api` 只链 `platform_api`，`common_api` 在可执行文件层补链」——该问题（P1-1）随后已用显式 `PUBLIC` 链接修复，现状见上表。

### 2.2 运行时数据流（当前主链路）

```text
V4L2 /dev/video0 ─┐
                  ├─ CaptureInterface::read_frame(FrameBuffer*) ── 写入池内存（NV12）
mp4 / RTSP 文件 ──┘
        │
        ▼
ViNode（独立线程）       getBlock → 取 FrameBuffer → 采集 + 30fps 节流（节流不计入耗时）
        │               profiler: begin("vi0") / end("vi0") 包住 read_frame
        ▼  push_input_pipe(block)（队列深 20，满则丢最老帧）
PushNode（独立线程）     getBlock → 取 FrameBuffer → MppEncoder::encode()
        │               profiler: begin("rtsp0") / end("rtsp0") 包住 encode
        │               编码回调 → zlm_rtsp_input_encodeData() → ZLMediaKit RTSP Server
        ▼  push_input_pipe(block)
PrintNode（独立线程）    getBlock → 取 profiler → 按 print.interval 打印各节点耗时与合计
        │
        ▼  m_queue.release(block) 归还池子（MemBlock::reset() 顺带清空 profiler）
```

报表形如（`print.interval=30`，即每 30 帧一行）：

```text
[print0] frame#60 耗时(ms): vi0=8.160 rtsp0=6.468 | 节点合计=14.628 首尾跨度=39.999 | 实测=29.94fps
```

- **节点合计**（`busy_us()`）= 各节点 `end - begin` 之和（纯处理耗时）。
- **首尾跨度**（`span_us()`）= 最早 `begin` 到最晚 `end` 的墙钟时间。
- **实测**（`report()` 的第二个参数，由 `PrintNode` 算）= 上一行报表到本行报表的平均产出帧率，窗口默认 30 帧（≈1s），第一行从首帧算起；窗口内不足 1 帧或时长为 0 时不输出该段。基准同样是 `steady_clock`。

两者差值**主要不是**队列排队，而是 `ViNode` 在 `end("vi0")` 之后、`push_input_pipe()` 之前那段**帧率节流 sleep**——为了让采集耗时不被 30fps 节流恒定撑到 33ms，`end` 必须写在 `sleep_for()` 之前，于是这段空闲落在 `begin→end` 之外、却仍在 `begin→end` 的跨度之内。

实测（只改 `config/push.json` 的 `fps`，`print.interval=30`）：

| `fps` | 帧节拍 `1/fps` | `vi0` | `rtsp0` | 节点合计 | 首尾跨度 | 实测 | 分解（处理 + 节流 + 下游） |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 30 | 33.3 ms | 8.2 | 6.7 | 14.9 | **40.0** | 29.7~29.9 | 8.2 + 25.1 + 6.7 |
| 15 | 66.7 ms | 8.2 | 5.0 | 13.1 | **71.7** | 14.98 | 8.2 + 58.5 + 5.0 |
| 10 | 100 ms | 32.8 | 6.3 | 39.1 | **106.5** | 10.0 | 32.8 + 67.2 + 6.3 |
| 60（超采集上限） | 16.7 ms | 8.2 | 6.3 | 14.4 | 23.1 | 29.8 | 见下段 |

结论：**首尾跨度 ≈ 帧节拍 + 末端节点耗时**；队列排队实测仅 ~0.1ms（下游比上游快，`MemQueue` 不积压），一旦跨度明显超过「帧节拍 + 末端耗时」，就说明下游跟不上、开始排队丢帧（日志出现 `###`）。`fps=10` 那行 `vi0` 涨到 32.8ms 是另一回事：消费变慢后 V4L2 `DQBUF` 要等新帧，属采集侧阻塞，不算节流。

配置的 `fps` **高于采集端实际帧率**时是另一个形态：`read_frame` 频繁返回 `false`（`DQBUF` 没新帧），那半个循环直接归还块并重试，于是 `实测` 稳定在采集端帧率、而跨度反而**小于**帧节拍。实例：`fps=60` + V4L2 30fps → `实测=29.82fps`、跨度 23.1ms（`vi0` 8.2 + 节流补到 16.7 + `rtsp0` 6.3）。这也正是 P0-3 的触发条件。

### 2.3 内存/流水线模型

当前只有一套实现：`common/MemManager`（内存池） + `pipeline/`（节点）。

| 维度 | 实现 |
| --- | --- |
| 内存块 | `pool::MemBlock` + `MemMeta`（`void*` + `MemSlot<T>`） |
| 内存池 | `pool::MemPool` 单例，全局 `free_list_` |
| 队列 | `MemQueue`（`OWNER` / `USER`） |
| 生命周期 | 队列名 + `user_cnt` 增减 |
| 节点接口 | `create(int, name)`、`set_data(const char*)`、裸指针 `link_to` |
| 节点耗时 | 每块一个 `profile::NodeProfiler`（`MemMeta` slot `"profiler"`），节点 `begin/end` 写入；块回收时清空 |
| 构建接入 | ✅ `MemManager/*.cpp` + `frame_mem.cpp` 编在 `frame_pool_api`（唯一带 MPP 的公共库）；`pipeline_api` PUBLIC、`evs_media` / `decoder` PRIVATE 链接 |

已知短板：~~块没有独立的引用计数，多下游分支时会出现"一个分支归还后块被复用，另一个分支仍在读"~~ —— **该结论已于 2026-11-10 核实为过期**（`MemBlock` 的 `user_cnt` 增减链路完整，见 §2.4「引用计数」）；真短板是**扇出拓扑不可达**：`PipelineBuilder` 只连 `i→i+1`，多分支路径从未被真实触发，详见 [STATUS.md](STATUS.md) §4.2 第 24 条。

### 2.4 线程、队列与背压

- **每个节点一个线程**：`ViNode::run()`、`PushNode::run()`、`PrintNode::run()` 各自 loop，`std::atomic<bool> running_` 控制退出（**必须在构造函数里显式初始化为 `false`**，C++14 的 `std::atomic` 默认构造不写值）。
- **队列容量**：`MemQueue::InitQueue(name, 20)`，队列满时 `push()` 丢弃最老的一帧并归还池子（drop-oldest）。
- **取帧超时**：`getBlock(100)` 毫秒，拿不到就回到循环检查 `running_`，停止延迟最多约 100ms。
- **引用计数**：`acquire()` 时 `addUser(owner)`；每个消费者队列 `pushBlock()` 再 `addUser(queue_name)`；消费者 `release()` 时 `subUser()`，计数归零才 `reset()` 并放回 `free_list_`。计数链路是完整的（P0-5 于 2026-11-10 核实为假阳性）；扇出时仍要注意**下游就地改写同一块会互相污染**，且 `PipelineBuilder` 目前不产生多下游拓扑（见 [STATUS.md](STATUS.md) §4.2 第 24 条）。
- **无显式背压**：上游不等待下游，队列满即丢帧。对实时预览可接受，但需要把丢帧计数暴露为指标。

### 2.5 平台抽象接口

| 接口 | 关键方法 | RK3588 实现 | x86_64 实现 | 状态 |
| --- | --- | --- | --- | --- |
| `CaptureInterface` | `open/read_frame/set_capture_callback/close` | `V4l2Capture` | `FfmpegCapture` | 均已实现基本路径 |
| `EncoderInterface` | `open(w,h,CodingType,fps,bitrate)/encode/set_encode_callback` | `MppEncoder` | `FfmpegEncoder` | x86 版本未完成且签名不一致 |
| `DecoderInterface` | `open(is_h265)/decode/set_decode_callback` | `MppDecoder` | `FfmpegDecoder` | 均为草稿，未接入流水线 |
| `ProcessorInterface` | `process(src,dst)` | RGA（未实现） | OpenCV（未实现） | 仅接口 |

> 注：`EncoderInterface::open` 的第三个参数是 `CodingType`，而 `FfmpegEncoder` 与旧测试代码使用的是 `PixelFormat`，两者不兼容；`FfmpegDecoder` 还引用了当前 `FrameBuffer` 中不存在的 `linesize`、`pixel_fmt` 字段。x86 路径即使补齐依赖也需先修接口。

## 3. 构建系统现状

- 顶层 `CMakeLists.txt` 判定 `TARGET_PLATFORM`（板端 aarch64 本机编译 = `rk3588`），第三方依赖只从 `install/<平台>` 查找（查找策略见 [../cmake/README.md](../cmake/README.md)）。
- **进程可选编**：`EVS_PROCESS=all|media|comm|upgrade`（可逗号组合），对应 `make media|comm|upgrade|proc`；未选中的 target 用 `EXCLUDE_FROM_ALL` 排除而不是不 `add_subdirectory`（否则 `make X` 失效）。
- `BUILD_RTSP_MODULE` 已由 `option()` 定义（默认 ON）—— 早期「从未定义导致 rtsp 不进构建」的 P1-2 已修（TESTLOG §5.18）。
- `common_api` / `frame_pool_api` 固定为 `SHARED`，未遵循顶层 `BUILD_SHARED_MODULE` 开关（历史例外，不要扩散；见 HANDOFF §2.5 第 2 条）。
- `pipeline_api` 已显式 `PUBLIC` 链 `platform_api` + `common_api` + `frame_pool_api`，`zlm_rtsp_*` 符号由 `rtsp` 子库提供（P1-1 已修）。
- 可执行不再只有 `main`：媒体 / 通信 / 升级三个进程各链自己需要的库（见 §2.1）；**`evs_comm` / `evs_upgrade` 不带 MPP**，由 `scripts/tests/run_t8_deps.sh` 断言。
- `BUILD_FREETYPE_OSD`（顶层 `option()`，默认 **OFF**）：控制 `src/common/preprocess` 的 OSD 是否使用
  FreeType 矢量字体。关闭时只用内置点阵字体（`.evsfont`），`freetype_glyph_source.cpp` 的
  `EVS_ENABLE_FREETYPE` 分支不参与编译；开启时由 `find_package(Freetype)` 找依赖（`install/` 里目前没有 freetype）。

## 4. 扩展方式与开发约定

### 4.1 新增一个处理节点

以“算法节点（YOLO 推理）”为例：

1. 继承 `PipelineNode`，实现 `create(int channel_id, const std::string& name)` 设置通道号与节点名。
2. 实现 `start()/stop()/set_data(const char* config)`：
   - `push_input_pipe(block)` 只做入队，不做耗时处理；
   - `run()` 线程内 `m_queue.getBlock(100)` 取块、从 `MemMeta` 取 `FrameBuffer`、调用算法、把结果写入 `YoloRes` slot；
   - 处理完继续 `push_input_pipe(block)` 交给下游，终点节点调用 `m_queue.release(block)` 归还池子。
3. 在 `main` 或配置装配处创建节点并 `link_to()` 上下游。
4. 若新增数据类型，在 `MemMeta` 中用 `set_ptr()` 注册对应 `MemSlot<T>`，并在池初始化时声明。
5. 编写节点级单测：构造假块 → `push_input_pipe` → 校验输出 slot 与 `user_cnt` 归零。

### 4.2 配置草案（目标态：`config/channels.json`）

> 现状：`config/push.json`（提交 `283bab5`）已落地下文的推流子集——`enable/width/height/codec/fps/bitrate_kbps/gop/port/app/stream/protocol/transport`，由 `PushNode::set_data()` 与 `ViNode::set_data()` 解析并下发到采集与编码；`service`、`channels[]`、`source`、`pool`、`queue` 仍是目标态。

```json
{
  "service": {
    "log_level": "info",
    "metrics_port": 9100
  },
  "channels": [
    {
      "id": 0,
      "name": "front_door",
      "source": {
        "type": "v4l2",
        "uri": "/dev/video0",
        "width": 1920,
        "height": 1080,
        "format": "NV12",
        "fps": 30
      },
      "pool": { "blocks": 20, "images": [{ "format": "nv12", "width": 1920, "height": 1080 }] },
      "encoder": { "codec": "h265", "fps": 30, "bitrate_kbps": 2000, "rc_mode": "cbr", "gop": 150 },
      "rtsp": { "port": 8550, "app": "live", "stream": "ch0" },
      "queue": { "depth": 20, "policy": "drop_oldest" }
    }
  ]
}
```

配置加载后应做校验（分辨率与池容量匹配、端口不冲突、app/stream 唯一），失败时拒绝启动并打印明确错误。

### 4.3 命名与目录规范

- 目录小写；节点目录统一 `module_<type>/`（源文件与目录同名 `module_<type>.{h,cpp}`），**不要再引入早期错拼的 `moudle_*`**（2026-11-30 已全仓改名）。
- 头文件 guard 使用 `MODULE_<TYPE>_H` / `EVS_<MODULE>_<FILE>_H`，避免跨目录冲突。
- 公共类型放 `common/`，平台相关实现放 `platform/<backend>/`，业务节点放 `pipeline/module_<type>/`；**库边界（谁带 MPP）由 T8 断言**，不要靠调 `PUBLIC`/`PRIVATE` 试图改变 `DT_NEEDED`。
- 对外接口不暴露第三方类型（FFmpeg/MPP 结构体），统一转换为内部 `FrameBuffer`。

### 4.4 提交与质量门禁

- 提交信息：`<模块>: <动词> <对象>`，例如 `pipeline: fix block leak on capture error`。
- 合并前必须：x86 构建通过、单测通过、无新增编译告警；涉及 RK 的改动需交叉编译通过并在板端跑 30 分钟。
- `main` 分支始终保持可构建；功能开发走 feature 分支，禁止直接提交到 `main`/`rk3588` 主干。

[返回 README](../README.md)
