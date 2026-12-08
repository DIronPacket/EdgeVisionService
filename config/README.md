# config/ —— 运行时配置（改这里不用重新编译）

> 程序启动时读配置：**有 `node.json` 就用它（v1 多链路），没有才回退 `push.json`（v0 单链路）**。
> 字段校验规则在 `src/common/configmgr/node_config_manager.cpp`，改完配置必跑 `scripts/tests/run_t3_node_json.sh`。

## 1. 目录内容

| 文件 | 是否入库 | 作用 |
| --- | --- | --- |
| `node.json` | ✅ | **主配置（v1）**：`global` 进程级资源 + `pipelines[]` 多链路（当前 ch0 摄像头 + ch1~ch3 三个 mp4） |
| `osd.json` | ✅ | **OSD 节点的配置**（2026-12-02 起从 `node.json` 外置）：顶层 `general`（通用通道参数）+ `channels["<id>"]`（通道专属，**整段替换** general）。由 `node.json` 里的 `{"include": "osd.json"}` 引用，见 §5.6 |
| `push.json` | ✅ | **兼容配置（v0）**：单链路 `vi → push(rtsp) → print`，`node.json` 不存在或被显式指定时才用 |
| `ai.json` | ✅ | **AI 检测节点（`module_ai`）的配置**（2026-12-06）：普通对象（没有 osd 那种 `general`/`channels` 分段），`enable` 默认 **false** = 纯透传。由 `node.json` 里 ch0 的 `{"include": "ai.json"}` 引用；字段全集见 `src/pipeline/module_ai/README.md` §2，设计见 `DESIGN_AI.md` §6.2 |
| `comm.json` | ✅ | **通信进程（`evs_comm`）的通道配置**：`channels[]`（`type` udp/mqtt · `role` server/client · `host`/`port`/`topic` …）。媒体进程不读它（见 §11） |
| `node.3ch.json` | ✅ | **三光参考配置（2026-12-07）**：可见光 ch0（摄像头）+ 中波 ch1 + 短波 ch2，**三路都挂 `ai`**（`vi → ai → osd → push → print`），ch1/ch2 当前用 `file:2.mp4` 模拟 1920×1080@30。**不替换 `node.json` 基线**（T3/T5/T9/T11 与冒烟仍按 `node.json`），跑法 `cd out && ./bin/evs_media ../config/node.3ch.json`，说明与接真相机改法见 §6 |
| `mosquitto.conf` | ✅ | **设备侧 MQTT broker 配置**（`make run-broker` / `evs-broker.service` 用）：`listener 1883 0.0.0.0`、首期匿名、`persistence false`、`max_packet_size 1 MiB`；不带 `-c` 时 mosquitto 2.x 只监听 127.0.0.1（见 §12） |
| `upgrade.json` | ✅ | **升级进程（`evs_upgrade`）的配置**：`install_root`/`data_root` · `release.*` · `source.*`（file/http） · `verify.public_key` · `target.hw/abi` · `health.*` · `rollback.boot_count_max` · `services.{media,units,allowed,systemctl_bin,tar_bin,stop_timeout_sec,start_timeout_sec,restart_self}` · `components`（release 里的组件全集）· `own_lib_prefixes`（哪些 `DT_NEEDED` 算自研库，`E_DEPS` 只判这些）· `platform_lib_dirs`（平台基线库目录）· `abi.require_stamp`（缺 `abi.json` 是否算失败）· `comm.*`（`protocol=mqtt/none`）。字段语义见 `docs/design/DESIGN_UPGRADE.md` §10.2 与 §12.3（M3 新增四项，2026-12-04） |
| `2.mp4` (32.6 MB) | ✅ 已入库（`45466ae`） | 测试素材（推流/解码验证用）；体积大，只作冒烟，不要新增同类文件 |
| `test.nv12` | — | 本机 NV12 裸帧素材，**已从工作树删除**、不入库 |

`2.mp4` 已随 `45466ae` 入库（32.6 MB，本机素材例外获批）；**新增素材仍不要 `git add -A`**（GB 级文件塞进仓库后很难移除）。

## 2. 生效顺序（`load_with_fallback()`）

```text
命令行给了路径（argv[1]）
   → 只用该路径，失败直接退出（不静默回退）
没给路径
   → 先找 config/node.json（v1）
   → 不存在再用 config/push.json（v0：合成一条单链路）
启动日志第一行会打印「配置来源: <路径>（v1 node.json / v0 push.json → 合成单链路）」
```

## 3. `node.json` 整体结构

```json
{
  "version": 1,
  "global":   { "log": {...}, "pool": {...}, "media": {...} },
  "pipelines": [
    { "name": "ch0", "channel": 0, "enable": true,
      "nodes": [ {"type":"vi","name":"vi","config":{...}}, ... ] }
  ]
}
```

| 段 | 含义 | 谁在读 |
| --- | --- | --- |
| `version` | schema 版本，当前固定 `1` | `NodeConfigManager`（判定 v1） |
| `global` | **进程级**资源，全进程一份，与链路数量无关 | 见 §4 |
| `pipelines[]` | 每条链路 = 一个独立采集实例 + 一条流水线 | `PipelineBuilder::build_all` |
| `_comment` | 任意段的注释字段（数组），解析器忽略 | 只给人看 |

## 4. `global` 段逐字段

| 字段 | 类型 | 当前值 | 是否已生效 | 说明 |
| --- | --- | --- | --- | --- |
| `log.level` | string | `info` | ⚠️ 未接线 | 预留给日志模块 |
| `log.file` | string | `""` | ⚠️ 未接线 | 空 = 标准输出 |
| `pool.blocks` | int | 64 | ❌ **未接线（T10a）** | 目标：池块数。**现状仍用 `MemInit()` 里的代码默认值**，启动日志会明确提示 |
| `pool.queue_depth` | int | 8 | ❌ **未接线（T10a）** | 目标：节点队列深度 |
| `pool.quota_per_channel` | int | 10 | ❌ **未接线（T10a）** | 目标：每路最多同时占用块数，超了只丢该路 |
| `pool.images[]` | array | `nv12 1920x1080` | ❌ **未接线（T10b）** | 目标：池内图像规格；现状块尺寸硬编码 1080p |
| `media.rtsp.port` | int | 8550 | ✅ | RTSP 服务端口，**只在 global 写一处**，节点里不再写 port |
| `media.rtsp.bind_ip` | string | `0.0.0.0` | ✅ | 监听地址 |
| `media.rtsp.app` | string | `live` | ✅ | 播放地址 `rtsp://<ip>:<port>/<app>/<stream>` 的第二段 |

> 「配置里写了 ≠ 已生效」是这份配置最容易误判的地方。`main.cpp` 会把未接线字段直接打出来，别拿 `pool.blocks=64` 当事实用。

## 5. `pipelines[]` 与节点

| 字段 | 类型 | 必填 | 校验 / 说明 |
| --- | --- | --- | --- |
| `name` | string | ✅ | 链路名（日志与错误定位用） |
| `channel` | int | ✅ | **每条链路唯一**；队列名 = 节点名 + channel，重名会串队列 |
| `enable` | bool | 否（默认 true） | `false` 时不建这条链路 |
| `nodes[]` | array | ✅ | **顺序即连线顺序**，拓扑规则见 §7 |

每个节点对象：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `type` | string | `vi` / `vpss` / `push` / `record` / `print`；未知 type → 该链构建失败（其余链继续跑） |
| `name` | string | 节点名，缺省 = `type`；同一链路内应唯一 |
| `config` | object | 该节点的参数（下表），解析后包成 `{"<type>":{...}}` 交给节点的 `set_data()` |

### 5.1 `vi`（采集）

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `src` | string | **必填**。前缀决定后端：`dev:/dev/videoN` → V4L2；`file:` / `rtsp://` / `rtmp://` / `http://` / `udp://` → FFmpeg。`file:` 后面写**相对路径时以本目录（`config/`）为基准**（2026-12-07 起，见 §5.9），绝对路径原样使用 |
| `width` / `height` | int | **必须等于素材实际分辨率**（FFmpeg 采集当前不缩放，不一致会花屏），且要与该路 `push.width/height` 一致 |
| `fps` | int | **必须接近素材实际帧率**（mp4 实测 23.976 → 写 24），偏高会让播放端时间戳走快 |
| `loop` | bool | 文件源**必须 `true`**，否则 mp4 播完该路静默停摆；`dev:` 不需要 |

### 5.2 `vpss`（预处理：电子变倍，可选）

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `enable` | bool | `false` = 纯透传（零拷贝、零额外内存）。**默认基线（2026-12-09 起）= `true`**（ch0 在线电子变倍，真机 E2E 验证过的状态）；T3 不再断言这个取值，只校验「`vpss ↔ push.src_slot`」的口径一致（三段：`enable=false` → 只能 `nv12`；`ratio>1` → 必须 `vpss_out`；`ratio=1` → 两者皆可，因为透传分支也挂 `vpss_out`；TESTLOG §5.90/§5.91） |
| `src_slot` / `out_slot` | string | 输入/输出槽位名（`nv12` → `vpss_out`） |
| `dst_fmt` | string | 目标格式；空 = 不变 |
| `align` | int | 宽高对齐（默认 16） |
| `zoom.ratio` | float | **电子变倍倍率 1.0~7.0**（8× 被 RGA 驱动拒单，>4 只告警画质）；实现是一条 RGA `blit`（裁 ROI + 放大 + 色转），**输出分辨率不变**。★ **`ratio=1.0` 不是"关节点"**：节点切回透传，`vpss_out` 仍每帧挂着源帧（全幅实时画面），所以 `push.src_slot="vpss_out"` 的链路可以常驻不改（2026-12-09 修，见 BUG_CASES §2.58） |
| `zoom.cx` / `zoom.cy` | float | 取景中心（0~1，相对整幅；越界夹紧） |
| `out_frames` | int | 节点自持输出帧环（2~32，默认 12） |

**运行期覆盖**：`zoom.ratio` 可用总线命令 `0x0120` 热更（int **100…700** = 1.00×…7.00×），
帧边界生效、**不落盘**（重启回本文件的值）。示例 → `src/comm/protocol/README.md` §11.11。
★ `enable` 本身**不支持运行期改**（要重建输出帧环），只能改本文件后重启。

### 5.3 `push`（编码 + 推流）

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `enable` | bool | `false` 只跑采集与流水线，不推流 |
| `width` / `height` | int | 偶数；须与 `vi` 一致（FFmpeg 源不缩放） |
| `codec` | string | `h264` / `h265`（也接受 `avc` / `hevc` 别名） |
| `protocol` | string | `rtsp`（推荐）/ `tcp` / `udp` / `rtmp`（`tcp`/`udp` 只是 `rtsp` + `transport` 的简写；**rtmp 后端未实现**，会明确报错并跳过推流） |
| `transport` | string | `tcp` / `udp`；只记录进日志，实际由播放端 SETUP 决定 |
| `fps` | int | 编码帧率，同时决定推流时间戳间隔（`1000000/fps`） |
| `bitrate_kbps` | int | MPP 硬编目标码率（实际输出，不是声明值） |
| `gop` | int | 关键帧（IDR）间隔，单位**帧**；`<=0` → 用 `fps` 兜底（1 s 一个 I 帧）。**它也是延迟参数**：播放端只能从 IDR 起解码，服务端给新客户端补的是上一个 IDR 之后的缓存，所以它决定"一连上先落后多少秒"（2026-12-08 接通，见 `docs/history/BUG_CASES.md` §2.52） |
| `stream` | string | 播放地址最后一段，**每路唯一**（当前 `ch0`~`ch3`） |

### 5.4 `print`（链路终点 + 统计）

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `enable` | bool | `false` 不打印，但**仍负责把 block 回收进池** |
### 5.5 `record`（录像，可选）

当前 ch0 配了该节点（默认 `enable: false`）。三种落盘格式由 `format` 选，语义与边界见 `src/pipeline/module_record/` 与 TESTLOG §5.28 / §5.30。

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `enable` | bool | `false` 时节点只透传不落盘（默认 false） |
| `format` | string | `fmp4`（默认，可播分段）/ `es`（Annex-B 裸流 `.h264/.h265`）/ `nv12`（原始帧 + `.json` sidecar）；非法值只告警并保留默认 |
| `dir` | string | 输出目录（相对启动 cwd；`make run-media` 下为 `out/recordings`） |
| `stream` | string | 文件名前缀（与 `push.stream` 对齐即可，不强制） |
| `segment_seconds` | int | 分段长度**下限**：fmp4/es 实际段长 = 不小于它的整数个 GOP（GOP 由 `push.gop` 决定，默认 `30` 帧 ≈ 1 s；`segment_seconds=300` 时实际约 300 s/段）；nv12 到点按帧切 |
| `max_files` | int | 本节点保留的最大段数，0 = 不限；超了删**本节点最旧**段（nv12 连带 `.json`） |
| `retention_days` | int | 超过天数的段删除 |
| `min_free_mb` | int | 磁盘水位：低于该值先删本节点最旧段，再决定是否开新段 |
| `min_free_mem_percent` / `min_free_mem_mb` | int | 内存水位（`/proc/meminfo`，1 s 缓存）：低于阈值跳过写入，避免拖垮整机 |

> 写盘统一 `.tmp` + `fsync`（文件与目录）+ 原子 `rename`：掉电最多丢当前分片，不会留半个可播文件。三种格式都只由 `module_record.cpp` 碰，`libav*` 只在 `mp4_muxer.cpp`（FFmpeg 头必须 `extern "C"`，见 BUG_CASES B15）。
>
> **运行期覆盖**：`enable` 可用总线命令 `0x0130 record.enable`（bool）热更 —— 不重启、不落盘
> （重启回本文件的值）。fmp4/es 从**下一个 IDR** 开新段（最多等一个 GOP），nv12 从下一帧开；
> 关的时候录制线程在帧边界收口（写 trailer + fsync + 原子 rename）。示例 → `src/comm/protocol/README.md` §11.12；
> 背后踩过的三层"快照"坑 → BUG_CASES §2.56。

### 5.6 `osd`（叠加，可选）

当前 ch0、ch1 各配了一个。字段全集 / 元素类型 / 校验口径见 `src/pipeline/module_osd/README.md` §2；
这里只记位置规则与两句易错点：

- **必须在 `push` 之前**（push 编码的是叠加之后的画面；顺序错了要等出片才发现）；
- 配置通常**不写在本文件**，而是 `{"include": "osd.json"}`（见 §5.7）——因为 OSD 参数按分辨率不同，
  需要「通用通道参数 + 通道专属覆盖」两层。
- 当前内容（`config/osd.json`）：`channels["0"]` = text(`CAM0 1920x1080`) + crosshair + **pip**（右下 640×360，白框 2px，
  S5 起；同帧自搬运，**元素顺序在文字之后 → 右下那份带左上文字，目视一眼即可确认生效**）；
  `general` = text(`EVS`) + crosshair + box（ch1~ch3，1024×576）。改 PiP 只动 `channels["0"].elements` 里那条，
  走硬件还是 CPU 看启动日志 `[OsdNode] PiP 后端: rga|cpu`，实测数据见 TESTLOG §5.40。

**运行期热更 + 关机回写（S6，2026-12-02）**：`osd` 把本段抽成**参数对象**（`OsdParams`），
外部指令可以改 `enable` / 单个元素 `enable` / 颜色 / 几何 / `font` / `engine`，**下一个取到快照的
帧**就生效；进程 `stop()` 时把这**一段**（不是整份别的段）原子写回 `osd.json` 的原位。
口径三条（详见 `src/pipeline/module_osd/README.md` §11）：

- 元素可写 `"id"`（如 `"title"` / `"center"` / `"pip"`），热更按 id / 类型名 / 自动 id 寻址；
- 回写**只在真被改过时**发生（没热更过的进程不动文件、不改 mtime）；`_comment` 会保留；
- 内联写的 osd 配置（没走 `include`）**不能回写**，节点会明确报错（不猜 `node.json` 的哪一段）。

### 5.7 `include`（节点配置外置，2026-12-02）

任意节点的 `config` 都可以**只写一个 `include`**，把配置放到单独文件里：

```json
{ "type": "osd", "name": "osd", "config": { "include": "osd.json" } }
```

规则（实现：`src/common/configmgr/node_config_manager.cpp` 的 `ExpandInclude()`）：

| 项 | 口径 |
| --- | --- |
| 路径 | 相对**主配置文件所在目录**解析（`node.json` 在 `config/` → `"osd.json"` 就是 `config/osd.json`）；与启动时的 cwd 无关，所以 `out/` 里跑 `../config/node.json` 与仓库根跑等价 |
| 独占 | `include` 必须是**该段唯一的配置键**（`_comment` 除外）。与其它键混写直接拒绝：不允许"一半内联一半外置"的隐式覆盖 |
| 外部文件形态 1 | 普通对象 = 整个作为该节点配置（等价于内联） |
| 外部文件形态 2 | `{ "general": {...}, "channels": { "<id>": {...} } }`：按**该节点所属 `channel`** 选 → `channels[id]` 命中就**整段用它**（不与 `general` 合并），未命中用 `general`，两者都没有 → `{}`（节点回落到自己的默认值，如 osd 的 `enable=false`） |
| 嵌套 | **不支持**嵌套 `include`（外部文件里再写 `include` 一样拒） |
| `${...}` 引用 | 外部文件里的引用按**该文件的根**展开（不是 `node.json` 的根） |
| ⚠ 注释也展开 | **`_comment` 里的 `${...}` 照样展开**（JSON 没有注释语法，它只是普通字符串）。写"给人看的路径示例"时不要用 `${}` —— 键不存在会让**整份配置被拒、进程启动即退出**（报错形如 `_comment[19]: 无法解析引用 ${REPO}`，实测踩过：BUG_CASES §2.43） |
| 可观测 | 加载时打印 `[configmgr] 节点 <where> 的配置来自外部文件 <path> ← <general|channels["N"]>` |

为什么按"**整段替换**"而不是"深合并"：OSD 的 `elements` 是绝对像素坐标，1080p 的准星套到 576p 上是错的；合并会产出"半对半错"的配置，而错误只在画面里看得出来。替换让"谁生效"只需看一条规则（README `src/pipeline/module_osd/README.md` §2）。

当前消费者：`osd`（`config/osd.json`：`general` = ch1~ch3 1024x576，`channels["0"]` = ch0 1920x1080）。
验收：`scripts/tests/run_t3_node_json.sh` B2 段（include 已展开 / 内容正确 / 元素数证明没合并）。

### 5.8 `ai`（AI 检测，2026-12-06）

```json
{ "type": "ai", "name": "ai", "config": { "include": "ai.json" } }
```

位置：ch0 的 `nodes[]` 里放在 **`vpss` 之后、`osd` 之前**（ai 画的框要被 osd 的静态元素盖住，
且都在 `push` 之前 —— push 编码的是叠加后的那一帧）。`include` 机制与 `osd` 完全一样（§5.7）。

`config/ai.json` 与 `osd.json` 的差别：**普通对象**，没有 `general` / `channels` 分段
（所有通道共用一份参数；目前只有 ch0 插了 ai 节点）。

| 字段 | 默认 | 说明 |
| --- | --- | --- |
| `enable` | `false` | false = 纯透传（不装载模型、不碰 NPU）。**上线默认关** |
| `src_slot` | `"nv12"` | 上游帧槽位名 |
| `model` | — | `.rknn` 路径；**相对路径以 `config/` 为基准**（§5.9），绝对路径原样使用；读不到 → 降级透传 + error 日志（不重试） |
| `input.{width,height}` | `640` | 必须 **32 的倍数**（YOLOv8 stride=32）；320 可省一半推理时间 |
| `input.fmt` | `"rgb888"` | 目前只支持 rgb888 |
| `input.letterbox` | `true` | 保持长宽比 + 居中填边（边条由引擎预填 114，RGA 只写中间那块）；false = 直接拉伸 |
| `target_fps` | `8` | 抽帧频率（4 路 × 8 = 32 次/秒） |
| `conf_threshold` / `nms_threshold` / `max_det` | `0.35` / `0.45` / `20` | 后处理参数 |
| `class_filter` | `[0]` | 只算 person；**空数组 = 全 80 类**（NMS 慢 ~10×） |
| `draw.{enable,thickness,color}` | `true` / `2` / `"0,255,0"` | 画框（P3 已接线）；只写 Y 平面，颜色取亮度（纯绿 → 149）；线宽 1~20，且自动夹到框宽高一半内 |
| `report.{enable,min_interval_ms,only_on_change}` | `true` / `1000` / `true` | AI 上报（P3 已接线）；走 `evs/v1/media/report/detect`（QoS 0 / retain 0 取自 `media.json` 的 `reports[]`） |

**当前阶段（P3 结果消费，2026-12-06）**：`enable=true` + `-DBUILD_AI_RKNN=ON` + 模型到位时，
链路是「抽帧 → RGA 预处理 → `rknn_run` → DFL 解码/NMS → 结果挂到帧的 `"ai"` 槽位 →
**在 Y 平面上画框** → 新结果入上报队列 → 媒体主循环发 `evs/v1/media/report/detect`」；
每 40 次推理打一行 `[ai] ch0 infer=15.4ms det=2 dropped=0 run=120 out=120/120 …`、
每 40 帧打一行 `[ai0] draw=439 帧 上报入队=13 条（丢弃 0，待发 0）`。

看上报：`mosquitto_sub -t 'evs/v1/media/report/detect' -v`（报文结构见 `DESIGN_AI.md` §6.3）。
看画面：`ffplay rtsp://<板端IP>:8550/live/ch0` 或看录像（`draw.enable=false` 则录像是干净的）。

`enable=false`（默认）时零开销；只要模型读不到 / 没开 `BUILD_AI_RKNN` / `rknn_init` 失败，
节点会自己降级成透传并在启动日志里打印原因，视频不受影响。
字段校验（错误串带字段路径）在 `src/pipeline/module_ai/module_ai.cpp::ParseConfig`；
字段全集与「P1/P2/P3 做了/没做」的完整表见 `src/pipeline/module_ai/README.md` §2/§3。



只有 `node.json` 不存在时才用；它会被**合成为一条单链路** `vi → push(name=rtsp) → print`。

| 段 | 字段 | 说明 |
| --- | --- | --- |
| `print` | `enable` / `interval` | 与 v1 的 `print` 节点语义相同 |
| `push` | `enable` `width` `height` `codec` `protocol` `transport` `port` `app` `stream` `fps` `bitrate_kbps` `gop` | 与 v1 的 `push` 节点字段相同，**但 `port` / `app` / `stream` 也写在这里**（v0 没有 `global` 段） |
| （隐含） | 采集源 | **`vi` 段不在本文件里**：`ParseV0` 从 `push` 段复制 `width`/`height`/`fps` 合成 `vi` 节点，采集源不写 → `ViNode` 走缺省 `/dev/video0`（V4L2）。这也是要迁移到 v1 的原因（T8 后删除本文件） |

注意：`push.json` 里的 `port` 与 `node.json` 的 `global.media.rtsp.port` 是**两套来源**，不要同时改两处而只改一个。

## 5.9 相对路径（2026-12-07）

配置里指向**磁盘资产**的两个字段支持相对路径，基准 = **主配置文件（`node.json`）所在目录**（与 `include` 同一条规则）：

| 字段 | 相对路径示例 | 解析结果 |
| --- | --- | --- |
| `vi.src` 的 `file:` 部分 | `"file:2.mp4"` | `config/2.mp4` |
| `ai.model` | `"../install/rk3588/model/yolov8n_rk3588.rknn"` | `<仓库根>/install/rk3588/model/…` |

- 实现：`NodeConfigManager` 的 `ResolveAssetPath()`（`src/common/configmgr/node_config_manager.cpp`），在
  `include` / `${...}` 展开之后、节点校验之前执行；只认 `file:` 前缀的 `src` 与 `ai` 的 `model`，其余字段（尤其
  `record.dir`）**不碰** —— `record.dir` 仍按进程 cwd 解析（`out/recordings`）。
- 不静默：解析后打印 `[configmgr] <where>.src: 相对路径按配置目录解析 "file:2.mp4" -> "config/2.mp4"`，
  换机后一眼看出实际用了哪个文件。
- 绝对路径、`dev:` / `rtsp://` 等其它前缀 → 原样使用（行为与以前完全一致）。

## 6. 参考配置：三光三路 `node.3ch.json`（2026-12-07）

现场要「可见光 + 中波红外 + 短波红外」三路同时出流、**三路都跑 AI**，而基线 `node.json` 是 4 路
（ch0 摄像头 + ch1~ch3 三个 mp4）且只有 ch0 挂 `ai`。`node.3ch.json` 是按该场景单独写的一份**参考配置**，
**不替换 `node.json`**（T3 / T5 / T9 / T11 / 冒烟全部按基线跑，改这个文件不会动它们）。

| 路 | 链路 | 采集源 | OSD 走哪段 |
| --- | --- | --- | --- |
| ch0 可见光 | `vi → ai → osd → push(ch0) → print` | `dev:/dev/video0`（相机出 640×480@30 YUYV，**软件放大**到 1920×1080 输出） | 命中 `channels["0"]` |
| ch1 中波 | 同上（`push(ch1)`） | `file:2.mp4` 1920×1080@30（**模拟**） | `general` |
| ch2 短波 | 同上（`push(ch2)`） | `file:2.mp4` 1920×1080@30（**模拟**） | `general` |

- **不拼屏 → 不插 `vpss`**：三路各出各的画面，不需要缩放/拼接（`VpssNode` 目前也是桩，
  预处理门面未实现、恒透传）。要"三路统一成一个画面"必须先补 RGA 缩放，那时才在本文件里插 `vpss`。
- **三路都跑 AI**：`ai` 段只写 `{"include": "ai.json"}`，三路共用同一份参数与**同一个 NPU context**
  （`AiEngine` 单例按 `channel` 分槽，`pending` 深度 1 覆盖式）。`target_fps=8 × 3 路 = 24 次/s`，
  单帧推理 15~18 ms ⇒ 占空约 35%~42%（实测 32 s 共 760 次 ≈ 24.5 次/s、`dropped=0`，见 TESTLOG §5.77）。
  提到 15 fps（三路 45 次/s ≈ 66% 占空）只改 `ai.json` 的 `target_fps`，不用动本文件。
- **接真实红外机芯**：只改该路 `vi.src`（内核已出设备 → `dev:/dev/videoN`；网口裸流 → `rtsp://…`），
  并同步该路 `vi` / `push` 的宽高与 fps（FFmpeg 路**不缩放**，配错就花屏）；PAL / HD-SDI / CameraLink
  需外置转换板（RK3588 无原生接口）。
- **可见光帧率的天花板在相机本身**：`v4l2-ctl --list-formats-ext -d /dev/video0` 实测这块 UVC 相机
  1080p 只有 **MJPG@30**，YUYV / NV12 的 1080p 只有 **5 fps**，**没有任何 60 fps 模式**。当前链路是
  「640×480@30 YUYV 采集 → `sws_scale` **放大**到 1920×1080」，单链路 `vi0` 8.1~9.5 ms 里 ≈5.7 ms 是放大、
  ≈2.45 ms 是 YUYV→NV12（探针 A（640×480 输出，`vi0=2.45 ms`）/ 探针 B 对照，见 TESTLOG §5.78）。
  所以想提速/提画质只有三条路：**换 RGA 做缩放+转换**（≈1.5~2 ms）、**降输出分辨率**（整链 4.7 ms 仍 29.8 fps）、
  **换 USB3 / MIPI 相机**；**调 FFmpeg 解码/转码参数没有用** —— 编码侧已在 MPP 硬件上（7.1 ms 里只剩编码前
  整帧 memcpy 的 1~2 ms 可捞）。
- 跑法（`make run-media` 固定用 `node.json`，所以要显式传路径）：

  ```bash
  cd out && ./bin/evs_media ../config/node.3ch.json
  # 期望： [main] 配置来源: ../config/node.3ch.json（v1 node.json） / 链路 3 条
  #        [builder] 汇总: 建成 3 条, 失败 0 条, 跳过 0 条
  ```

- 与 `node.json` 一样的两条规矩：`channel` 唯一（队列名 = 节点名 + channel），`push.stream` 不重名；
  文件源必须留 `"loop": true`。

## 7. 拓扑规则（`PipelineBuilder` 校验，违反则该链构建失败）

| 规则 | 内容 |
| --- | --- |
| R1 | 每条链路**至少 2 个节点** |
| R2 | 首节点必须是 `vi` |
| R3 | 末节点必须是 `push` 或 `print` |
| R4 | `vi` 只能出现在首位（一条链只能有一个采集源） |
| R5 | `print` 只能出现在末位 |

错误信息带字段路径，例如 `pipelines[1].nodes[2].type: 缺失或为空`，直接对着配置改。

## 8. 改完配置怎么验

```bash
# 1) 结构与素材交叉校验（JSON 语法 + 字段 + ffprobe 探测 ch1~ch3 实际分辨率/帧率）
bash scripts/tests/run_t3_node_json.sh > /tmp/t3.txt 2>&1; echo rc=$?; tail -20 /tmp/t3.txt
#    期望末行 ALL ... PASS；若素材不存在，ffprobe 段会跳过而不是失败

# 2) 解析/校验规则回归（改了 node_config_manager.cpp 才必须跑）
bash scripts/tests/run_t2_node_config.sh

# 3) 起程序看配置是否真的生效（前 3 行日志就是配置来源与链路清单）
scripts/run/out/start.sh
#    [main] 配置来源: /mnt/nvme/workspace/EdgeVisionService/config/node.json（v1 node.json） / 链路 4 条
#    [main] global: rtsp 端口 8550 / app "live" / pool.blocks 64 / queue_depth 8
#    [main] 注意: pool.blocks / queue_depth / quota_per_channel 尚未接线（T10a），当前仍用 MemInit() 默认值
#   （若走的是 v0，多一行 [main] 提示: 当前走 v0 push.json 适配（合成单链路）…）
```

## 9. 常见配置错误 → 现象对照

| 配置错误 | 看到的现象 | 原因 |
| --- | --- | --- |
| `vi.width/height` 与素材不一致 | 画面花屏 / 撕裂 | FFmpeg 采集不缩放，按源尺寸写入块，推流按配置尺寸读 |
| `vi.fps` 配得比素材高 | 播放端"加速"、时间戳走快 | `PushNode` 用 `1000000/fps` 算帧间隔 |
| 文件源漏写 `"loop": true` | 播几分钟后该路无声无息停帧 | 文件读完即 EOF，采集不再产出 |
| 两条链路 `channel` 相同 | 串流 / 一路帧跑到另一路 / 卡死 | 队列名 = 节点名 + channel，重名即共用队列 |
| 两个 `push` 写不同 `port` | 启动第二个 RTSP 服务失败，日志有 `ZLM_ERR_*` | 端口只应在 `global.media.rtsp.port` 配一处 |
| `codec` 写成 `h264x` / `protocol` 写 `rtmp` | 该链构建或推流失败（其余链仍跑） | 取值白名单：`h264|h265(avc|hevc)`、`rtsp|tcp|udp` |
| 以为 `pool.blocks=64` 已生效 | 实际内存占用与配置对不上 | T10a 未接线，仍用代码默认值（启动日志有提示） |
| ~~以为 `gop` 有效~~ | 关键帧间隔没变化 | **2026-12-08 已接线**：`gop` 经 `EncoderInterface::open()` 传给 MPP 的 `rc:gop`（单位帧，`<=0` 用 `fps` 兜底）。启动日志有 `encoder opened: … gop=30(1000ms)` 可核对 |

## 10. 素材（ch1~ch3 的 mp4）

- 当前三路文件源都指向 **`config/2.mp4`**（**已入库 32.6 MB**，`h264 1920x1080 @30fps`），写法 `"src": "file:2.mp4"`。
  三条链路各自独立 seek/解码，**重 clone 后不用补任何素材就能四路出图**。
- 2026-12-07 之前写的是绝对路径 `/mnt/nvme/.../build/file/test1~3.mp4`：`build/` 不入库、路径还带本机目录，
  换机器后三路 `open` 失败（日志一行 `open failed`）而其余链路照跑 → 看起来"跑起来了但没图"。相对路径规则见 §5.9。
- 换机器 / 换素材：先 `ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 <文件>`，
  把文件放进 `config/`，改该路 `src`，再**同时**改 `vi.width/height/fps` 与 `push.width/height/fps`（四处必须一致）。
- 素材缺失时程序不会崩：该链 `open` 失败、其余链继续跑；现在失败日志会明确写出"该链路不会再出帧"并提示查解析后路径。

## 11. `comm.json`（通信进程 `evs_comm` 的通道配置）

媒体进程（`evs_media` / `EdgeVisionService`）**不读这个文件**；只有 `evs_comm` 读它（`src/main/comm/main_comm.cpp`；候选路径 `config/comm.json` → `../config/comm.json`，也可 `argv[1]` 显式指定）。

```json
{
  "channels": [
    { "name": "cmd", "type": "mqtt", "role": "server",
      "host": "127.0.0.1", "port": 1883, "topic": "evs/v1/#",
      "keepalive_sec": 30, "reconnect_delay_ms": 1000, "recv_timeout_ms": 200 }
  ]
}
```

| 字段 | 取值 | 说明 |
| --- | --- | --- |
| `name` | 字符串 | 管理器内唯一名；空 = 自动 `udp-server-1` 式命名 |
| `type` | `udp` \| `mqtt` | **必填**，其余字段缺失即取默认值 |
| `role` | `server` \| `client` | 缺省 `client`。★ MQTT 的 `server` 是**订阅端角色**（订阅 `evs/v1/#`），不是 broker —— broker 是独立进程 `install/rk3588/sbin/mosquitto`（见 `src/comm/README.md` §3） |
| `host` / `port` | 字符串 / 0–65535 | UDP `client` 必填；MQTT 空 = `127.0.0.1`，`port` 0 = 1883 |
| `topic` / `topic_pub` | 字符串 | 订阅 / 发布主题；空值语义见 `src/comm/comm_types.h::CommConfig` |
| `client_id` / `username` / `password` | 字符串 | MQTT 连接参数；空 = 自动 id + 匿名 |
| `keepalive_sec` / `qos` / `retain` / `reconnect_delay_ms` | 整数 / 布尔 | `qos` 只接受 0/1/2（订阅固定 0）；断线按 `reconnect_delay_ms` 重连并重订阅 |
| `recv_timeout_ms` | 整数 | 单次等待超时，决定 `Stop()` 的响应延迟（100–500 合适） |
| `udp_broadcast` | 布尔 | UDP `server` 打开 `SO_BROADCAST` |

行为约定（实测口径见 [../docs/history/TESTLOG.md](../docs/history/TESTLOG.md) §5.22）：

- **语法/取值错误** → 打印 `[comm] 配置错误: channels[i]: …` 后退出码 1（快速失败，避免带错配置长跑）。
- 单个通道 `Create`/`Start` 失败 → 只告警，其余通道照跑（与流水线「单链失败只告警」同一策略）。
- 找不到配置文件 / 一个通道都没有 → **不退出**，打印试过的路径并等信号（systemd 下不会因 broker 没起来反复重启）。
- 改完怎么验：`make run-comm` → 期望 `[comm] 通道就绪 …` → `[comm] 1 个通道已启动` → `[comm] 运行中`；另一侧用 `mosquitto_pub` 或 `out/bin/test_comm` 发消息，能看到 `[comm] 收包 通道=… topic=… peer=… size=… body="…"`。

## 12. `mosquitto.conf`（设备侧 broker）

`make run-broker` 与 `scripts/deploy/evs-broker.service` 都用它启动 `install/rk3588/sbin/mosquitto -c config/mosquitto.conf`。

- `listener 1883 0.0.0.0`：**必须带 `-c` 且显式写 listener**，否则 mosquitto 2.x 默认只监听 `127.0.0.1`，外部 MQTTX 连不上。
- 首期匿名 + `persistence false` + `log_dest stderr` + `max_packet_size 1 MiB`；`sys_interval 10` 供状态查询。
- 上线前必须补 `password_file` / `acl_file` / TLS（文件里只有注释模板）；上行 bridge（设备 → 平台 EMQX）同样是注释模板。
- 验证：`make run-broker` 后 `ss -ltn | grep 1883`；`scripts/deploy/install.sh status` 也会实听 1883。

## 13. `evs_media` 命令通道的运行期配置（**环境变量，不是文件**）

媒体进程的命令通道**不读任何配置文件**（要加 `node.json` 的 `global.comm` 段得改 `NodeConfigManager`
+ 其单测，属 T2 范围）。参数全部来自环境变量，默认值 = 本机 broker + 1883 + 启用，
代码里的读取点集中在 `src/main/media/media_command_bridge.cpp` 的 `EnvString` / `EnvInt` / `EnvDisabled`。

| 环境变量 | 默认 | 作用 |
| --- | --- | --- |
| `EVS_MQTT_HOST` | `127.0.0.1` | broker 地址 |
| `EVS_MQTT_PORT` | `1883` | broker 端口（非法数字回落默认） |
| `EVS_MEDIA_COMM` | 启用 | **`0` = 关闭命令通道**（视频链路不受影响，日志 `[media/comm] 命令通道已按 EVS_MEDIA_COMM=0 关闭`） |

```bash
# 关掉命令通道（排查"是不是 MQTT 影响的"时用）
EVS_MEDIA_COMM=0 make run-media

# 指到另一台机器的 broker（先 make run-broker 的是本机那台）
EVS_MQTT_HOST=192.168.1.50 make run-media

# 板端手工验一条命令：ch0 的 OSD 文字改红（seq>=1 才会收到回执；seq=0 = 不要回执）
install/rk3588/bin/mosquitto_pub -h 127.0.0.1 -p 1883 -t evs/v1/media/cmd \
  -m '{"v":1,"component":"media","action":"osd.color","seq":77,"msg":{"channel":0,"selector":"text","value":"#FF0000"}}'
install/rk3588/bin/mosquitto_sub -h 127.0.0.1 -p 1883 -t evs/v1/media/rpy -C 1
# 期望回执：{"v":1,"component":"media","action":258,"seq":77,"msg":{"channel":0,"ok":true,"code":"ok",…}}
```

通道行为：订阅 `evs/v1/media/cmd/#`、回执发 `evs/v1/media/rpy`；**`seq >= 1` 才回执**（`seq=0` 静默）。
报文格式、命令编号表与校验规则见 [../src/comm/protocol/README.md](../src/comm/protocol/README.md) §3 / §4 / §5.1；
端到端实测（17 项 + `seq` 2 项）见 `docs/history/TESTLOG.md` §5.49 / §5.50。

