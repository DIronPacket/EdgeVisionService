# scripts/tests/ —— 可重跑的回归 / 验收脚本

> 定位：**不需要摄像头、不需要 RTSP 服务、不需要推流**就能验证逻辑正确性的脚本 + 一个 C++ 用例。
> 结果必须写进 [../../docs/history/TESTLOG.md](../../docs/history/TESTLOG.md)（L2 小节），脚本本身不保存历史。

## 1. 清单

| 脚本 | 覆盖 | 断言数 | 硬件依赖 | 记录 |
| --- | --- | --- | --- | --- |
| `run_t1_zlm_rtsp_key.sh` | T1：`rtsp://` URL 生成与 ZLMediaKit `MediaInfo::key` 一致性（`vhost/app/stream` 拼接规则） | 18 | 需 ZLM 库（`3rdparty`） | TESTLOG §5.5 |
| `run_t2_node_config.sh` | T2：`node.json` 解析 + 校验（缺字段 / 类型错 / 重复 channel / 端口冲突 / fps=0） | 53 | 无 | TESTLOG §5.6 |
| `run_t3_node_json.sh` | T3：`config/node.json` v1 全量自检（JSON 语法 + `include` 展开外置段（B2 段）+ `ffprobe` 探测素材分辨率/帧率/编码，缺失则跳过实测比对） | 116 | `ffprobe`（可选） | TESTLOG §5.7 / §5.35 |
| `run_t5_builder.sh` | T5：`NodeFactory` 按 `type` 造节点 + `PipelineBuilder` 按配置建链路（**只 build 不 start**） | 65 | 无 | TESTLOG §5.8 |
| `run_t6_comm.sh` | T6：通信层 —— `CommManager` 工厂/命名/查表、UDP 本机回环（server 记住对端回包）、Start/Stop 幂等、MQTT pub/sub 回环（**需要 `127.0.0.1:1883` 有 broker，没有则 SKIP**） | 43 | 无（MQTT 分支需要 broker） | TESTLOG §5.21 |
| `run_t7_upgrade.sh` | T7：升级库 —— 状态码/清单/semver/兼容性/**组件版本判重**/SHA-256/**真 Ed25519 验签**（脚本现生成密钥对）/槽位原子性/**解包 + 逐文件校验**/取数/**ELF ABI 戳**（含「版本号不进戳」）/RTSP+TCP+ffprobe 探活 + `evs_upgrade` 一次性动作（`--status`/`--check`/`--verify`/`--apply --dry-run`/`--rollback`/退出码） | **264** | 无（`openssl` 命令；不碰 /opt、不联网、不需要 root） | TESTLOG §5.25（首版 159 项）→ §5.60（264 项） |
| `run_t8_deps.sh` | T8：**依赖守卫（库边界断言）** —— `libcommon_api.so` 不带 MPP（无 `DT_NEEDED`、无未定义 `mpp_*`、不定义 `FrameMemAlloc`）**且不带 librga / libfreetype / librknnrt**；`libframe_pool_api.so` 导出 6 个 `FrameMem*` 且（rk3588）带 MPP；`libcomm_api.so` 不链 frame_pool；`libpipeline_api.so` 必须链；`evs_comm`/`evs_upgrade` 的 `ldd` 递归不含 MPP/FFmpeg/ZLM/frame_pool/**librga**/**librknnrt**；`evs_media` 必须含 frame_pool + mpp（另检 `ldd` 的 `not found`）；**AI 开关**：`BUILD_AI_RKNN` 与 `libpipeline_api.so` 的 `librknnrt` `DT_NEEDED` 必须一致（ON↔有、OFF↔无） | **20** | 无（纯 `readelf`/`nm`/`ldd`，需先 `make`） | TESTLOG §5.34 / §5.35 / §5.71 |
| `run_t9_osd.sh` | T9：`OsdNode` 声明式叠加节点 —— `ParseConfig` 段级校验（空串/坏 JSON/缺 `osd` 段/类型错）、字体与 engine 段、元素通用字段（`color` 三种写法 + BT.601 换算、`alpha`/`thickness`/`filled` 边界、元素数上限）、五类元素（`text`/`box`/`crosshair`/`track`/`pip` 的必填与范围，PiP 1:1 约束；**2026-12-06 加第六类 `ai`**：动态检测框，框来自块上 `"ai"` 槽位）、节点行为（非法配置→关闭透传、合法→启用、`enable=false` 零触碰）、工厂注册（`create(3,"osd")`→`osd3`）、像素基元（`pre::FrameDrawer` 的 draw_box/blit 数值断言）、接线（`draw_once()`：`enable=false` 全帧 `memcmp` 0 差异、五类元素落像素、PiP 逐像素一致、源越界不改帧、非 NV12 返回 false、缺字体只跳文字）、PiP 后端（RGA 与 CPU 结果 `memcmp` 相同、`fd<0` 不冒充硬件）、**S6 参数对象 M 段**（`hot_*` 三种 selector / 颜色逐分量 / 非法 patch 原子回滚 / 回写"注释保留 + 其它段不动 + 无 `.tmp` + 往返一致" / `stop()` 自动回写 / 并发 300 次不撕裂 / **M2-2 `ai` 元素 O 段 51 项**：解析默认值与边界、热更 `selector:"ai"`、COCO 类名、标签四模式字符串、无结果/空 boxes 帧 0 字节改动、框角像素与 `DetBox` 几何对齐、多框计数、越界裁剪、`enable=false`） | 307 | 无（纯解析 + 内存帧，不起线程/不需要字体文件/不碰硬件） | TESTLOG §5.35 · §5.36 · §5.37 · §5.39 · §5.41 · §5.73 |
| `run_t11_ai.sh` | T11：`AiNode`（AI 检测节点）—— 5 步：① 编译 `test_ai`（链接 `pipeline_api`，复用**同一份** `ParseConfig`/`DrawBoxes`/`ShouldSubmit`）② 离线 **101 项**（A `ParseConfig` 40：段级错误 / 默认值 / 32 倍数 / 320 输入 / `class_filter` / 颜色 / `report` / `track` · B `RgbToY` 6（纯绿 → 149）· C `DrawBoxes` 15（只写 Y、U/V 一字节不动、线宽夹 [1,20] 且 ≤ 框一半、越界裁剪、整框在帧外、stride 语义、非 NV12）· D 抽帧调度 11（**D7 = 600 帧栅格 160 次 = 8.0 fps / D8 = 旧算法 150 次 = 7.5 fps**、长停顿不补跑、`interval=0`）· E 节点行为 8 · **F 跟踪补帧 21**（IOU 数值 / 建轨迹 / ID 稳定 / 外推数值与上限 / 类别不关联 / `lost_ms` 保留与删除 / 漏检仍外推 / `min_hits` / `max_tracks` / 顺序颠倒 / `SelectDrawBoxes` 三条路径 / `Reset`·`SetCfg`））③ 构建开关（`BUILD_AI_RKNN` ↔ `librknnrt`；`common_api`/`evs_comm` 不许带）④ 默认配置自检（JSON / 32 倍数 / 只有 ch0 挂 ai / 走 `include` / **12t·12u `track` 字段与区间**）⑤ `--run [秒]` 实跑（默认自动生成 `/tmp/t11_cfg` 用 `build/file/test1.mp4`，断言 `AiEngine 就绪` + 实测 fps + `[ai0] draw>0`） | 101（离线）<br>+19（脚本） | 第 1~4 步无；`--run` 需 rk3588 + 模型 | TESTLOG §5.71 / §5.72 |
| `run_t12_rga.sh` | T12：**RGA 适配层**（`platform/rga` → `librga_api.so`）—— 静态：库存在、SONAME 不与厂商 `librga.so` 撞名、`libpipeline_api.so` / `libcapture.so` 正确 `DT_NEEDED librga_api`、不画图的进程（`evs_comm`/`evs_upgrade`）不许被 `DT_NEEDED`；动态：像素级探针（`crop_to_origin`、`blit` NV12→NV12 / NV12→RGB888、越界拒绝、YUYV422→NV12 3 倍放大、YUV420P 被驱动拒） | **7** | 静态无；动态需 rk3588（否则 SKIP） | TESTLOG §5.79 / §5.82 |
| `run_t13_adapters.sh` | T13：**编解码适配器**（`CreateEncoder()` + `create_decoder()`）—— 静态：`src/pipeline` 无 RK 实现头 include、`libencoder.so` 导出 `CreateEncoder`、`libdecoder.so` 导出 `create_decoder`（历史孤儿声明已闭环）、不推流的进程无编解码依赖；动态（`t13_adapters.cpp` 内 10 条）：工厂建实例 → 编码 3 帧 → Annex-B → 解码回环 640×480 + Y 抽样非一色 | **6** | 静态无；动态需 rk3588（否则 SKIP） | TESTLOG §5.80 |
| `run_t14_demux_mpp.sh` | T14：**mp4 采集直通硬解**（`EncodedPacketSource` → `MppDecoder`）—— 静态 3 条：`libcapture.so` 导出 `CreatePacketSource`、`MppDecoder::set_extradata` 是真 override（不是吃接口默认空实现）、`src/pipeline`+`src/comm` 不 include `ffmpeg_capture.h`；动态（`t14_demux_mpp.cpp` 内 12 条）：`CreatePacketSource()` 有实现、未 open 前 `read_packet()==false`、旧软解路径回归 1920×1080、`read_packet()` 取到包、包以 `00 00 00 01` 开头、`extradata()` 给出 SPS/PPS、`needs_annexb()==true`、**逐包喂硬解出帧**、尺寸 = 流分辨率、Y 非一色、**剥掉内联 SPS/PPS 靠预热仍能解** | **4** | 静态无；动态需 rk3588（否则 SKIP） | TESTLOG §5.83 |
| `run_t15_vpss.sh` | T15：**`VpssNode` 电子变倍**—— 4 步：① 编译 `test_vpss`（链接 `pipeline_api`，复用**同一份** `VpssNode::ZoomRoi`）② 离线 **29 项**（关闭档 ratio≤1/0/负 → 空矩形；几何 1920×1080@2.0→(480,270)960×540、@4.0→(720,404)480×270、@7.0→(822,462)274×154（与 RGA 探针同值）、16:9 不变形；取景中心 cx/cy=0/1/0.25 的**夹紧而非越界**；奇数源 1919×1079、1024×576@1.5→682×384；极小源 4×4、2×2；幂等）③ 配置口径（`zoom.ratio∈[1,7]`、`out_frames∈[2,32]`、`cx/cy∈[0,1]`、**`push.src_slot` 与 `ratio` 必须自洽**）④ 源码守卫 3 条 grep（`need_process_` 含 `zoom_enabled_`、`run()` 判据含 `zoom_enabled_`、输出帧用 `FrameRef`）—— 后两组专治"变倍配了没反应"这类静默降级回归 | **39** | 无（纯函数 + 文本 grep，不碰 RGA/不读视频） | TESTLOG §5.88 |
| `run_t16_cmd.sh` | T16：**媒体进程三类控制命令**（OSD 开关 / 变倍 / 录像开关）—— 4 步：① 编译 `test_cmd`（同时链 `comm_api` + `pipeline_api`，复用**同一份**解码与节点实现）② 协议层 **52 项**（`zoom.ratio` 250→`{"zoom":{"ratio":2.5}}` / 100 / 700；越界 99·800、类型错、selector 被拒；`record.enable` 与 `osd.enable` 的 `top_enable` 形状；二进制 TLV 与 JSON 编出同一个 patch；`commands[].node` 归属 osd/vpss/record；未分配 0x0140 → `kUnknownCmd`）③ 节点层（`VpssNode::hot_apply_patch` 改期望倍率、越界不改、enable=false 拒单；`RecordNode::hot_set_enabled` 让 `wants_encoded_packet()` 翻转、nv12 模式不索取）④ 源码守卫 9 条（分发器按 `spec->node` 分流、push 每帧重算、record 用 `live_enable_` + 参数集探针、vpss 帧边界 `reconcile_zoom()`、`media.json` 每条命令有合法 node、生成物 `--check` 无漂移） | **63** | 无（纯 CPU + 文本 grep，不碰 RGA/broker/相机） | TESTLOG §5.89 |

配套文件：

```text
scripts/tests/
├── t1_zlm_rtsp_key.cpp  t2_node_config.cpp  t3_node_json.cpp  t5_builder.cpp   ← 断言用 C++（各自链接被测库）
├── t6_comm.cpp                                                              ← T6：链 comm_api（由 src/comm/CMakeLists.txt 定义 test_comm 目标）
├── t7_upgrade.cpp                                                           ← T7：链 upgrade_api（由 src/upgrade/CMakeLists.txt 定义 test_upgrade 目标）
├── t9_osd.cpp                                                               ← T9：链 pipeline_api（由 src/pipeline/CMakeLists.txt 定义 test_osd 目标）
├── t11_ai.cpp                                                               ← T11：链 pipeline_api（定义 test_ai 目标；与 test_osd 同法）
├── t12_rga.cpp                                                              ← T12：链 rga_api（定义 test_rga 目标，在 src/platform/rga/CMakeLists.txt）
├── t13_adapters.cpp                                                         ← T13：链 encoder + decoder（定义 test_adapters 目标）
├── t14_demux_mpp.cpp                                                        ← T14：链 capture + decoder（定义 test_demux_mpp 目标）
├── t15_vpss.cpp                                                             ← T15：链 pipeline_api（定义 test_vpss 目标；复用 VpssNode::ZoomRoi）
├── t16_cmd.cpp                                                              ← T16：链 comm_api + pipeline_api（定义 test_cmd 目标，在 src/comm/CMakeLists.txt）
├── run_t1_zlm_rtsp_key.sh  run_t2_node_config.sh  run_t3_node_json.sh  run_t5_builder.sh  run_t6_comm.sh  run_t7_upgrade.sh  run_t8_deps.sh  run_t9_osd.sh  run_t11_ai.sh  run_t12_rga.sh  run_t13_adapters.sh  run_t14_demux_mpp.sh  run_t15_vpss.sh  run_t16_cmd.sh
└── fixtures/            ← T2/T3 的输入样例（正向 1 个 + 反向 6 个）
    ├── node_v1_ok_ref.json           正向基线
    ├── node_v1_missing_type.json     缺 type → 应报错
    ├── node_v1_broken.json           语法/结构破坏 → 应报错
    ├── node_v1_dup_channel.json      重复 channel → 应报错
    ├── node_v1_dup_node_name.json    重复 node name → 应报错
    ├── node_v1_fps_zero.json         fps=0 → 应报错
    └── node_v1_port_conflict.json    两个 pipeline 抢同一 rtsp 端口 → 应报错
```

## 2. 跑法

```bash
# 全部（逐个跑，任一失败即停）
for t in scripts/tests/run_t*.sh; do echo "== $t"; bash "$t" || break; done

# 单个；输出落盘再读（否则终端截断，且拿不到退出码）
bash scripts/tests/run_t5_builder.sh > /tmp/evs_t5.txt 2>&1; echo rc=$?; tail -30 /tmp/evs_t5.txt

# T5 换配置
bash scripts/tests/run_t5_builder.sh config/node.json

# T3 指定中间产物目录
OUT_DIR=/tmp/t3 bash scripts/tests/run_t3_node_json.sh
```

判据：**退出码 0 且末行 `ALL ... PASS`**；`rc!=0` 时不看输出先看第一个 `FAIL` 行。

## 3. 已知不一致（必须知道，别被误导）

**已修**：`run_t2_node_config.sh` / `run_t3_node_json.sh` 于 2026-12-02 改为 `BUILD="${BUILD:-out}"`（默认 `out/lib`）。原因见下方「假绿灯」，记录见 TESTLOG §5.38。

**已修（2026-12-07）**：`run_t1_zlm_rtsp_key.sh` / `run_t5_builder.sh` 已统一成 `BUILD=\"${BUILD:-out}\"`（`-L "${BUILD}/lib"`、`-rpath "$ROOT/${BUILD}/lib"`、`./${BUILD}/bin/xxx`），仓库里**不再有**脚本指向 `build/`，`make test` 与手工跑脚本验的是**同一棵构建树**。

- T5 另有一处历史坑：`test_builder` 在 `src/main/test/`，该目录默认**不进构建**（`BUILD_LEGACY_TEST=OFF`）；`run_t5_builder.sh` 自己加 `-DBUILD_LEGACY_TEST=ON` generate，所以不需要人工改 CMakeLists。`testnode`（`main_node.cpp`，早期手写链路）另有 `BUILD_TESTNODE=OFF` 单独把着，默认不编。

> ⚠️ **假绿灯（2026-12-02 实际踩到）**：`build/` 是**旧**构建树，里面的 `libcommon_api.so` 是几周前的产物。T3 当时硬编码 `-L build/lib`，于是「源码已改、自检仍按旧行为跑」——新增的 8 条 include 断言全 FAIL，而真程序 `out/bin/evs_media` 行为完全正确。**判定原则**：验收脚本必须链接**正在构建的目录**（默认 `out/`），跑之前先 `make`。反查手法：`ldd $OUT_DIR/t2_node_config | grep common_api` 看 rpath 指到哪。

**例外**：`run_t6_comm.sh`（2026-11-14）与 `run_t7_upgrade.sh` / `run_t8_deps.sh`（2026-11-15/11-30）已按新约定写成 `BUILD="${BUILD:-out}"`，不需要造 `build/`。

**`run_t8_deps.sh`（2026-11-30）**：不编译任何东西，只对 `<BUILD>/lib` / `<BUILD>/bin` 做 `readelf` / `nm -D` / `ldd` 断言（`libcommon_api.so` 不带 MPP、`libframe_pool_api.so` 是唯一带 MPP 的公共库、`evs_comm` / `evs_upgrade` 递归依赖不含 MPP/FFmpeg/ZLM/frame_pool、`evs_media` 必须含）。**跑之前必须先 `make`**，且 `BUILD` 必须指到已经构建过的目录。

> ⚠️ **代号冲突**：这里的 `T8` 指「依赖守卫」；`docs/design/DESIGN_MULTI_PIPELINE.md` 里的 `T8` 指「删除 `config/push.json`」的设计任务号，两者无关。它只构建一个目标（`test_comm`），不做 `-rpath` 注入，而是运行时给 `LD_LIBRARY_PATH="${BUILD}/lib:${ROOT}/install/rk3588/lib"`（T7 同法，跑 `test_upgrade`）。

## 4. 新增一个验收脚本的模板

```bash
#!/usr/bin/env bash
# T<N> 验收脚本：<被测对象>
# 用法：./scripts/tests/run_t<N>_<topic>.sh
# 记录见 docs/history/TESTLOG.md §5.<x>（L2）
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

OUT_DIR="${OUT_DIR:-$(mktemp -d)}"; mkdir -p "$OUT_DIR"
# 1) 构建被测目标  2) 编译用例  3) 跑正向 + 反向  4) 打印 PASS/FAIL 汇总

echo "ALL T<N> CHECKS PASS"
```

三条要求：① `set -euo pipefail`；② 反向用例（坏输入必须报错）至少和正向一样多；③ 末行固定 `ALL ... PASS`（便于 grep）。
