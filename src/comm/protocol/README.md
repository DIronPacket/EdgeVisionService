# protocol —— 设备命令协议（按组件分文件）

> **状态（2026-12-03）**：只落了协议文件，**未加入 CMake、未接线**。
> 媒体进程还没有订阅任何主题（`src/comm/README.md` §9 的"命令路由"仍是空缺），
> 本轮交付的是"指令长什么样 + 怎么校验 + 怎么编译成 OSD patch"。
> 验证方式：仓库外临时程序 + `g++ -std=c++14 -Wall -Wextra -Wswitch -I src/common -I src/comm/protocol`
> （RC=0 / 0 warning，`RESULT: PASS`），记录见 `docs/history/TESTLOG.md` §5.42；
> **没有**走 `cmake` / `make`，也**没有**在真实 `evs_media` 里跑过。

## 1. 文件分工

| 文件 | 内容 | 编号段 | 状态 |
| --- | --- | --- | --- |
| `cmd_protocol.{h,cpp}` | 公共信封：`TargetProcess` / `ValueType` / `CmdValue` / `CmdMessage` / `CmdResult` / `CmdError`，`ValidateEnvelope`，JSON 编解码，颜色工具 | — | 完整 |
| `media_protocol.{h,cpp}` | 媒体进程参数：`MediaParam` + 预留 + 动作型，`DecodeMediaCommand`，`MediaParamToPatch` | `0x01xx` | 完整 |
| `comm_protocol.h` | 通信进程参数 `CommParam` | `0x02xx` | **空骨架**（header-only） |
| `upgrade_protocol.h` | 升级进程参数 `UpgradeParam` | `0x03xx` | **空骨架**（header-only） |
| `protocol_spec.h/.cpp` | **参数表契约**（`ParamSpec` / `SelPolicy` / `PatchShape` / `NodeTarget` + 查表 + 表自检）——手写一次，之后永不再动，与「有哪些命令」无关 | — | 完整 |
| `media.json` | **媒体命令的唯一真源**（13 条命令的编号 / 助记符 / 值类型 / 范围 / selector 策略 / patch 形状 / **落到哪类节点** / 说明） | `0x01xx` | 完整 |
| `media_protocol_gen.h/.cpp` | **脚本生成物**（枚举 `MediaParam` + `kMediaSpecs[]` 表 + `ToString`/`ParseMediaParam`/`FindMediaParam`/`ValidateMediaParamTable`）。★ 不要手改 | `0x01xx` | 生成 |

空骨架为什么是 header-only：没有状态也没有实现量，单独 `.cpp` 只会往构建里塞空目标；
等第一条命令落地时再拆 `.h/.cpp`（与 `media_protocol` 一致）。

## 2. 信封 = 头 + 体（三层寻址）

```
头 Envelope（cmd / reply / report 三个方向共用，只描述「路由」）
  ① enum TargetProcess component → 发给哪个组件（media / comm / upgrade）
     ③ uint16 action             → 哪个动作/参数（编号：0x01xx media / 0x02xx comm / 0x03xx upgrade）
        uint32_t seq              → 请求序号（回执原样带回；0 = 不要求关联）

体 msg（每个方向自己的内容）
  ② uint16 channel               → 哪一路（osd 是每通道一个节点：osd0 / osd1；0xFFFF = 所有通道）
     string selector             → 元素寻址（可空，语义由 action 决定）
     CmdValue value              → 值（bool / int / color / text，由 action 决定读哪一格）
```

`action` 的高字节决定它属于哪个组件段，`ValidateEnvelope` 会**交叉自检** `action` 与
`component` 是否一致（"发给 media 却带 0x03xx 的升级动作"会被拒，`kBadTarget`）。
所以外层 `component` 不是冗余：UDP 单端口服务三个进程时它就是路由键。

★ **为什么头体要分开**：头是「路由」，三个方向完全同形（report 上行也复用同一个头）；
体是「内容」，cmd 有 value/selector、reply 有 code/gen、report 是异构 JSON —— C++14 没有
`std::variant`，硬合并只会让每个方向有一半字段永远为空。往后要加 `ts` / `src` / `msg_id` /
`boot_id`，直接加在**头上**，`msg` 里的业务字段一个都不用动。

★ **为什么 `action` 走编号而不是字符串**：
- UDP 二进制侧只有 2 字节（`component u8 + action u16`），字符串装不下；
- 编号的高字节天然就是组件段，`TargetOfCmd()` 一次移位就能答"这条归谁"；
- 需要人读时用 `ActionName(component, action)` 反查助记符，`ResolveAction()` 还能拿到
  枚举名（`cxx_name`）。底层就是 `media.json` 生成的 `ParamSpec` 表（`name` / `cxx` 两列），
  **不是另造一张 map**。
- JSON 侧允许写助记符，只是输入便利（MQTTX 手打），**编解码后一律只存编号** ——
  两种线格式必须同构。

## 3. 媒体进程命令表（`--emit-md` 原样输出，2026-12-09 起 13 条）

| # | 编号 | 助记符 | `value` 类型 | 合法值 | `patch` 形状 | selector | 落到 | 说明 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | `0x0101` | `osd.enable` | bool | true / false | `top_enable` | forbidden | `osd` | 整节点开关；不接受 selector（元素级开关用 osd.element.enable） |
| 2 | `0x0102` | `osd.color` | color | `#RRGGBB` | `element` / `color` | default（`text`） | `osd` | OSD 文字颜色；selector 缺省 = text（十字有专属命令） |
| 3 | `0x0103` | `osd.crosshair.enable` | bool | true / false | `element` / `enable` | default（`crosshair`） | `osd` | 十字光标开关；selector 缺省 = crosshair（该通道全部十字） |
| 4 | `0x0104` | `osd.crosshair.color` | color | `#RRGGBB` | `element` / `color` | default（`crosshair`） | `osd` | 十字光标颜色；selector 缺省 = crosshair |
| 5 | `0x0105` | `osd.crosshair.size` | int | 1 … 4096 | `element` / `size` | default（`crosshair`） | `osd` | 十字光标单侧臂长（总跨度 2N+1） |
| 6 | `0x0110` | `osd.element.enable` | bool | true / false | `element` / `enable` | required | `osd` | 任意元素开关，selector 必填 |
| 7 | `0x0111` | `osd.element.color` | color | `#RRGGBB` | `element` / `color` | required | `osd` | 任意元素颜色，selector 必填 |
| 8 | `0x0112` | `osd.element.size` | int | 1 … 4096 | `element` / `size` | required | `osd` | 任意元素尺寸；只有 crosshair 认 size |
| 9 | `0x011F` | `osd.patch` | text | ≤ 4096 B | `raw` | forbidden | `osd` | 逃生口：直接给完整 patch JSON |
| 10 | `0x0120` | `zoom.ratio` | int | **100 … 700** | `zoom` / `ratio` | forbidden | `vpss` | 电子变倍倍数（百分比：100=1.00×，250=2.50×，700=7.00×；8× 被 RGA 拒单） |
| 11 | `0x0130` | `record.enable` | bool | true / false | `top_enable` | forbidden | `record` | 录像开关：true=开始录（下个 IDR 开新段），false=收口当前段后停 |
| 12 | `0x0180` | `osd.query` | none | — | `none` | forbidden | `osd` | 查询当前参数（动作型）；回执默认不放 `hot_dump()` |
| 13 | `0x0181` | `osd.save` | none | — | `none` | forbidden | `osd` | 立刻回写 `config/osd.json`（动作型） |

**「落到」这一列是协议事实，不是文档说明**：它就是 `media.json` 的 `commands[].node`，
生成成 `ParamSpec::node`（`cmd::NodeTarget`），分发器据此选 `collect_*` 与 `hot_*` 入口。
加变倍 / 录像命令之前，分发器**假设所有命令都是 OSD** —— 这个假设一变，命令就会
打到错的节点上（表现：回执 `ok`、画面/录像毫无变化）。

> 这一节的 13 条命令**逐条都有可粘贴的发送示例**（主题 / 信封 / 回执 / 失败 code 对号入座）
> → **§11 附录**。表改了记得同步改 §11（§10.3 的三道防漂移管不到文档）。

### 3.1 三条"整机级"命令的语义边界（2026-12-09 加）

| 命令 | 生效时机 | 落盘（关机回写） | 备注 |
| --- | --- | --- | --- |
| `osd.enable` | 下一个取到快照的帧 | **会**（`OsdParams` 的 dirty → `stop()` 回写 `config/osd.json`） | 老命令，语义没变 |
| `zoom.ratio` | 下一个到达 `run()` 的块（≤100 ms + 1 帧） | **不会**（重启回到 `config/node.json` 的 `vpss.zoom.ratio`） | 见下面三条硬约束 |
| `record.enable` | 下一个到达 `run()` 的块（≤100 ms） | **不会**（重启回到 `config/node.json` 的 `record.enable`） | 关闭时**先收口当前段**（写 trailer + fsync + rename） |

`zoom.ratio` 的三条硬约束（都在节点侧拦，回执里是节点原话）：

1. **`vpss.enable` 必须是 true**（配置项，不支持运行期改）——否则变倍无处可落，命令被拒；
2. **倍率 100…700**（1.00×…7.00×），8× 会被 RGA 驱动 `IM_STATUS_FAILED` 拒单；
3. **ratio=100 等于关变倍**：节点切回透传，但 `vpss_out` 槽位**仍然每帧都挂**（内容 = 源帧
   本身，`FrameRef` 借用、零拷贝），所以 `push.src_slot="vpss_out"` 的链路不用改、也不会
   "回退告警"—— 画面就是全幅实时画面（2026-12-09 修，之前会卡在最后一帧，见 BUG_CASES §2.58）。
   只想"只转码 / 只叠加"而不放大，请配 `dst_fmt`。

`record.enable` 的前提：链路上**真的有一个 record 节点**（`config/node.json` 的 `type: "record"`），
且 `format != nv12` 时上游 push 必须持续发布编码包 —— 这件事 `PushNode` 是**每帧**
问一次下游 `wants_encoded_packet()` 的（不是 `start()` 时问一次），否则运行期打开录制
会"一段都录不到且没有报错"。

`hot_*` 的线程语义见 `src/pipeline/module_osd/README.md` §11：写时复制快照，**下一个取到
快照的帧**就生效，不需要重建链路；`stop()` 时若 `dirty` 会自动原子回写 `config/osd.json`。

## 4. 线的样子（MQTT，JSON）

### 4.1 Topic（由 `media.json` 的 `transport` 段生成）

```text
evs/v1/media/cmd              下行命令（QoS 1，不 retain）
evs/v1/media/rpy              命令结果（QoS 1，不 retain）           ← 段名 rpy，不是 reply
evs/v1/media/report/<suffix>  上行上报（事件 + 周期状态；QoS / retain 见 §4.3）
```

生成物里的常量（`media_protocol_gen.h`）：`kMediaTopicRoot` / `kMediaTopicCmd` /
`kMediaTopicReply` / `kMediaTopicReport` / `kMediaTopicCmdWildcard` /
`kMediaTopicReportWildcard`，以及**方向 → 表**映射 `kMediaDirections[]`
（`DirectionSpec{segment, table}`）+ `FindMediaDirection()`。
**订阅与发布都用常量，不要手写字符串** —— 手写的那一份迟早和协议本身不一致。

★ **三个方向、三张表 —— 严格一一对应**（读 `media.json` 时最容易卡住的地方）：

| 方向键 | 主题段 | 由哪张表定义 | `action` 取值空间 | 说明 |
| --- | --- | --- | --- | --- |
| `cmd` | `cmd` | `commands[]` | `id_segment`（`0x0100`–`0x01FF`） | 下行请求；一类消息一个编号 |
| `reply` | `rpy` | `replies[]`（**目前为空**） | 同上，**不占独立编号** | 命令结果 = "某条命令的处理结果"：`action` 由 `EncodeResultJson` **原样回带**请求的编号，体是固定结构 `ReportBody`。所有命令的结果体同形 → 表里没有成员可登记 |
| `report` | `report` | `reports[]` | `report_segment`（`0x01A0`–`0x01BF`） | 上行**一条通道装全部上报**（事件 + 周期状态）；完整主题 = `/report/<suffix>`，一类上报一个编号 |

一句话：**方向 : 表 = 1 : 1**。`directions` 里每个方向都能按自己的键直接查到表，
不再需要记"哪个方向复用哪张表"。

★ **`replies` 是空表不是漏写**（`"replies": []`）：结果体**统一**（`ReportBody`：`channel` /
`ok` / `code` / `err` / `gen` / `dirty`），没有"每条命令一个结果定义"可登记。

空表在生成期**算"表存在"**（在 `MESSAGE_TABLES` 里），所以「还没内容」与「表不存在」是两件不同的事：
后者报错（指向不存在的表 / 死表），前者合法。

★★ **为什么把原来的 `evt` 通道并进 `report`**（2026-12-03，`evt` / `events` 已整体删除）：

原来按「跃变 vs 周期」把上行拆成 `evt` 与 `report` 两条通道。这个边界是**假设**而非契约 ——
同一个 `started` 既是"状态变了一次"也是"当前状态"，判据一换归属就变；
代价却是实打实的：订阅方要收全所有上行就必须订两条主题，分发器要维护两套表结构，
而两套解析的字段完全一样（都是 `suffix` / `qos` / `retain`）。

合并后 **表只有一张、主题段只有一种**，而"按 suffix 过滤"的能力一点没丢
（`/report/error`、`/report/heartbeat` 照样能单独订阅，`retain` 也仍然是逐条的）。
判据从"该不该进 `events`"改成"**要不要带 suffix**"：带 suffix 就进 `reports`。

★ **段名与方向键分开**：`reply` 的键写全词（对应 `TopicDir::kReply`），段名是 `rpy` ——
与 `cmd` 同为 3 字母，且与 `/report` 一眼可辨。若段名也写 `reply`，
`/reply` 与 `/report` 在前缀上几乎分不出来，抓包里会认错。

历史：2026-12-03 由 `ack` 改名 `report`（`ack` 暗示"确认收到"，实际承载 `code` / `err` / `gen` / `dirty`）；
同日又把 `report` 拆成 `reply`（命令结果）+ `report`（上行上报）；
同日晚再把 `evt` 并回 `report`（见上）—— 方向数 4 → 3，表数 4 → 3。

**这张表不是文档手写的结论，是 json 里的字段**：`transport.directions.<方向>.table` 显式写着
每个方向指向哪张表，生成成 `kMediaDirections[]`（`DirectionSpec{segment, table}`）+ `FindMediaDirection()`。
起因：原来 `transport.cmd` 与顶层 `commands[]` **没有任何机器可校验的链接** ——
读者只能靠「`cmd` 和 `commands` 长得像」去猜，写成 `command`（少个 `s`）也没人报错。

生成期强制四件事（缺一个就 exit=2，一次列全）：

```text
directions 的键必须正好是 cmd / reply / report（多一个 / 少一个都报错）
每个 segment 必须是合法 topic 段，且各方向互不相同（撞了 → 两种消息混在一条主题上）
table 必须指向本文件里真实存在的表（commands / replies / reports；空数组也算存在）
每张表都必须至少被一个方向引用（加了 reports[] 却没人接 report 方向 = 死表）
```

另有两条**专治"删了却没删干净"**的检查（2026-12-03 加）：

```text
顶层还在 events / event_segment / event_enum / event_array → 报错并给出新键名
顶层出现"像消息表"的键（非空数组、成员是带 id 的对象）却没登记进 MESSAGE_TABLES → 报错
```

第二条是实测踩出来的：生成器只认 `MESSAGE_TABLES` 里的表，把 `events` 键留在 json 里
既**不报错也不生成**，文件看着还有这张表实际没接线 —— 那是最危险的一种漂移。

```cpp
// 分发器按表分派：ParseTopic 得到方向 → ToString → 方向表项 → table
cmd::TargetProcess comp = cmd::TargetProcess::kInvalid;
cmd::TopicDir dir = cmd::TopicDir::kCmd;
cmd::ParseTopic(topic, len, &comp, &dir, &err);
const cmd::DirectionSpec *d = cmd::FindMediaDirection(cmd::ToString(dir));
// d->table == "commands" / "replies" / "reports" / "events" —— 不用 switch 硬编码，也不用靠名字猜
```

★ **为什么映射放方向侧、而不是给 `commands[]` 每条加 `transport` 字段**：
同一条命令既走 `cmd`（请求）又出现在 `reply`（结果回带）——`osd.enable` 在 `cmd` 方向是
"把 OSD 打开"，在 `reply` 方向是"`osd.enable` 的执行结果是成功/失败"。给消息标一个方向，
reply 方向就无处安放（标两遍值都不一样，自相矛盾）。主流协议都是"方向侧引用消息类型"：
AsyncAPI 3.x 的 `operations[x].messages.$ref`、OpenAPI 的 `requestBody` / `responses.$ref`、
gRPC 的 `rpc Method(Req) returns (Resp)` —— **消息体从不标注自己是哪个方向**。


★ **topic 只到方向，不带动作**。`action` 已经是信封头的字段，topic 再带一个动作就是
**双重寻址**（两个"谁说了算"的源）。旧文档写的是
`evs/v1/media/cmd/{start,stop,set_osd}` —— 而 `start` / `stop` / `set_osd` 这三个名字
在协议真源里**一个都不存在**（真实动作是 `osd.enable` / `osd.crosshair.size` / `osd.query` …）。
这就是"现状存在真源之外"的必然结果，所以 topic 现在也由 `media.json` 生成。

★ topic 第 3 段（`media`）与信封头 `component` **同源**（都来自 `media.json` 的
`component` 键）。两处一致是为了让 broker **不解包就能路由**；代价是必须交叉自检 ——
否则「主题 `evs/v1/comm/cmd` 却带 `component=media` 的信封」会被 `evs_comm` 收下并执行，
等于跨进程越权。

```cpp
cmd::TargetProcess comp = cmd::TargetProcess::kInvalid;
cmd::TopicDir dir = cmd::TopicDir::kCmd;
cmd::ParseTopic(kMediaTopicCmd, std::strlen(kMediaTopicCmd), &comp, &dir, &err);
// → comp = kMedia, dir = kCmd；段数不足 / 组件名不认识 / 方向段不认识 → false

// MQTT 回调里解包成功后立刻校验（一次 strcmp，换掉一整类事故）
if (!cmd::CheckTopicComponent(frame.topic.data(), frame.topic.size(),
                              msg.hdr.component, &err))
{
  // err 形如：topic: evs/v1/comm/cmd 的组件段是 comm，而信封头 component=media
  return; // 丢弃 + 记日志
}
```

### 4.2 JSON 信封：头在顶层，体在 `"msg"`

```json
// 1) 关掉 ch0 的整个 OSD
{"v":1,"component":"media","action":"osd.enable","seq":41,"msg":{"channel":0,"value":false}}

// 2) ch0 的 OSD 文字改成黄色（action 写编号也行：0x0102 = 258）
{"v":1,"component":"media","action":258,"seq":42,"msg":{"channel":0,"value":"#FFFF00"}}

// 3) 打开 ch0 的十字光标（selector 缺省 = crosshair，可省）
{"v":1,"component":"media","action":"osd.crosshair.enable","seq":43,
 "msg":{"channel":0,"value":true}}

// 4) 十字臂长 60（总跨度 121）
{"v":1,"component":"media","action":"osd.crosshair.size","seq":45,
 "msg":{"channel":0,"selector":"crosshair","value":60}}

// 命令结果（成功，发到 /rpy）：头原样带回，体是 ReportBody
{"v":1,"component":"media","action":261,"seq":45,
 "msg":{"channel":0,"ok":true,"code":"ok","gen":7,"dirty":true}}

// 回执（失败：err 是下层原文，别自己重写）
{"v":1,"component":"media","action":261,"seq":45,
 "msg":{"channel":1,"ok":false,"code":"rejected",
        "err":"select: 没有匹配的元素（type=\"crosshair\" ）"}}
```

`action` 可以写**助记符**（经 `ResolveCmdName` 查表）也可以直接写**编号**；但解出来的
`CmdMessage.hdr.action` **永远只存编号** —— 二进制侧只有 2 字节，两种线格式必须同构。

`channel` 省略 = `0xFFFF`（所有通道）；`seq` 可选（**0 = 不要求关联回执 —— 2026-12-03 起这条声明由实现强制：
`seq = 0` 一律不回执，见 §5.1**）。
`ts` / `src` / `msg_id` / `boot_id` 属于 `DESIGN_IPC` §5.2 的通用字段，**协议层不解析**
（进程层补；将来要进信封头，加在 `Envelope` 上，不动体）。

`"msg"` 整个缺省 = 全缺省体（空命令，一般会被组件层拒）。

### 4.3 上行上报：同一个头 + 异构体

上报的 `action` 落在**同一编号空间**的 `0x01A0–0x01BF` 段，体是各上报自己的 JSON
（`heartbeat` 和 `stats` 的字段完全不同 —— 所以体不能合并，见 §2）。

```json
// topic evs/v1/media/report/heartbeat（QoS 0，retain=1）
{"v":1,"component":"media","action":"report.heartbeat","seq":0,
 "msg":{"uptime_s":8642,"streams":4,"fps_total":96.1,"rss_mb":212,"state":"running"}}
```

上报表（`media.json` 的 `reports`，生成成 `kMediaReports[]` + `MediaReport` 枚举）：

| 编号 | 助记符 | topic 后缀 | QoS | retain | 说明 |
| --- | --- | --- | --- | --- | --- |
| `0x01A0` | `report.started` | `started` | 1 | 否 | 流启动完成；带原因码与耗时 |
| `0x01A1` | `report.stopped` | `stopped` | 1 | 否 | 流已停止（正常或按命令） |
| `0x01A2` | `report.error` | `error` | 1 | 否 | 运行期错误；带原因码 |
| `0x01A3` | `report.heartbeat` | `heartbeat` | 0 | **是** | 1 Hz 在线心跳（云端一连上就知在线） |
| `0x01A4` | `report.stats` | `stats` | 0 | 否 | 1 Hz 聚合：fps / 码率 / 丢帧 / 编码耗时 |
| `0x01A5` | `report.offline` | `offline` | 1 | **是** | 遗嘱（LWT），由 broker 代发 |
| `0x01A6` | `report.detect` | `detect` | 0 | 否 | AI 检测结果（`module_ai`）：`ch` / `w`·`h` / `frame_ts` / `infer_ms` / `dropped` / `boxes[]` |

**为什么 suffix 必须在协议里**：它决定 **QoS 与 retain 策略** —— `heartbeat` / `offline`
必须 `retain=1`，`stats` 必须 `retain=0`。这不是运维随手拍的部署细节，是上报语义的一部分，
所以和上报编号放在同一张表里、由同一个脚本生成。

`0x01A6 report.detect` 是 **2026-12-06（AI P3）新增**，也是目前**唯一有生产者**的上报：
媒体主循环 `MediaCommandBridge::publish_reports()` 把 `AiNode` 攒的检测结果发出去（发布走
`CommBase::SendTo()`，QoS/retain 直接取本表的 `qos`/`retain`）。报文示例（信封与回执同构，
`action` 只编编号）：

```json
{"v":1,"component":"media","action":422,"ts":1796551769700,
 "msg":{"ch":0,"w":1920,"h":1080,"frame_ts":1796551769628,"infer_ms":15.4,"dropped":0,
        "boxes":[{"cls":62,"score":0.589,"x":209,"y":287,"w":1060,"h":773}]}}
```

`ts` = 发布时刻（墙钟 epoch ms），`frame_ts` = 结果对应帧的采集时间（同样是 epoch ms，
与 `ts` 差 1~3 帧 = 抽帧 + 推理）。字段语义与验收见 `src/pipeline/module_ai/README.md` §6.3。

取完整 topic 用 `MediaReportTopic(action)`（返回 `"evs/v1/media/report/heartbeat"`，静态字符串，
运行期不拼字符串）；未知编号返回 `NULL`。

> **说明**：这 6 条原先在 `events[]` / `evt` 方向下（`MediaEventTopic` / `MediaEvent`），
> 2026-12-03 整体并入 `reports[]` / `report` 方向 —— 编号、`suffix`、`qos`、`retain` 一个没变，
> 只有主题段从 `/evt/` 变成 `/report/`。旧名不保留别名（`ParseMediaReport("evt.stats")` 返回 false）。

> **方向边界**：`Decode(JsonWire/HexWire/BinWire)` 只解 **cmd 方向**，它查的是 `ParamSpec`
> 表，所以 `action=0x01A3` 在 cmd 方向上会被组件层判 `kUnknownCmd` —— 上报不是命令。
> `report` 方向**发**已通（2026-12-06：`CommBase::SendTo` + `publish_reports()` 发 `detect`），
> 但**收**（分发器）仍未实现，见 §6.9。

## 5. 接线（**2026-12-03 已落地**，实现在 `src/main/media/media_command_bridge.{h,cpp}`）

```
MQTT 收包（订阅 kMediaTopicCmdWildcard = evs/v1/media/cmd/#）
  → CommManager 统一回调（回调里只入队，不碰像素 —— src/comm/README.md §5）
  → cmd::Decode(JsonWire{payload,…}, &msg, &code, &err)  // 信封：v / component / action / msg
  → cmd::CheckTopicComponent(topic, n, msg.hdr.component, &err)   // topic 与头交叉自检
  → cmd::DecodeMediaCommand(msg, &mc, &code, &err)       // 参数级校验 + selector 归一化
  → cmd::FindMediaParam(mc.param)->node  → 目标节点类型（osd / vpss / record，2026-12-09）
  → 按 mc.channel 收集该类节点（0xFFFF = 遍历；找不到 → kNoChannel）
  → cmd::MediaParamToPatch(mc, &patch, ...) → node->hot_apply_patch(patch, &err)
      或 IsPatchParam(mc.param)==false → OSD 的 hot_dump() / hot_save_now()
  → CmdResult{code, err = 下层原文, gen = 0（注 1）, dirty = node->hot_dirty()}
  → cmd::EncodeResultJson(res) 发到 kMediaTopicReply（**/rpy**；action 原样带回，靠它 + seq 关联）
```

★ **节点归属由协议表回答**（`commands[].node` → `ParamSpec::node`）：分发器里不能按编号段
猜（"0x0120 一定是 vpss"是协议真源之外的知识），也不能假设"都是 OSD"（2026-12-09 之前的
真实形态）。加一类新节点必须三处同改：`gen_protocol.py` 的 `NODE_TARGETS`、
`protocol_spec.h` 的 `NodeTarget`、分发器的 `collect_*` —— 这是有意保留的人工确认。

★ **结果 topic 不带 `<msg_id>`**（历史文档曾写 `evs/v1/media/ack/<msg_id>`，`ack` 后改名 `report`、
再拆出 **`reply`（段名 `/rpy`）** 专用于命令结果）：`msg_id` 是
`DESIGN_IPC` §5.2 的通用字段，协议层不解析也不生成；把它塞进 topic 等于让**订阅方**
替协议层做关联，而 MQTT 一条 report 主题就够 —— 关联键用头里的 `action` + `seq`，
两者都在**同一个 JSON 里**，客户端一次解析就够（拆到 topic + payload 两处反而要多记一个规则）。

**注 1**：`gen` 现在只能填 0 —— `OsdParams::generation()` 存在，但 `OsdNode` 没把它转出来
（9 个 `hot_*` 入口里没有 generation）。要精确"这条命令真的落地了"，下一轮给
`OsdNode` 加一行转发 `uint64_t hot_generation() const` 即可；在那之前用
`hot_dirty()` + 日志行 `[osd0] 热更: …` 判断。

**注 2**：`OsdParams::FindElements` 在 `raw_`（文件段镜像）上匹配，所以 `enable:false`
的元素照样能被命令选中 —— 这正是"用指令打开 `center`"的前提（`config/osd.json` 里
ch0 的 `center` 和 `pip` 都是 `enable:false`）。

**注 3**：参数**没有手写 switch** —— 形状、动作标志与校验全部来自 `media.json` 生成的表
（`MediaParamToPatch` 里先 `FindMediaParam`，再按 `spec->is_action` 分流），所以新增参数
不需要改分发代码；漏登记由 §10.3 的三道防漂移（`--check`）拦下。

### 5.1 回执与 `seq`：`seq = 0` 一律不回执（2026-12-03 落地）

`Envelope::seq` 是**可选关联号**，语义只有一条：**`seq >= 1` = 要回执；`seq = 0` / 不带 = 不要回执**。

实现上只有一个出口 —— `media_command_bridge.cpp:268` 那个局部 lambda `send_result`（`on_payload` 里定义），
它的**第一件事**就是短路（`:273`），覆盖三个调用点（信封解码失败 `:319` / `no_channel` `:334` /
正常结果 `:410`），所以不存在"某条路径漏判"：

```text
seq == 0  →  只写一行日志  [media/comm] seq=0（不要求回执）→ 不回执，code=…
             （命令本身照常执行：改颜色 / 开关元素 / hot_save_now 都生效）
seq >= 1  →  发到 evs/v1/media/rpy，回执里带回同一个 seq
```

两个后果，接线方必须知道：

1. **"发出去总能收到一条回执"不成立**：不带 `seq` 就静默（可观测性只剩 `evs_media` 那行日志）。
2. **回执里一定带 `seq`**，所以 `action` + `seq` 就是完整关联键（`EncodeResultJson` 仅在
   `seq != 0` 时写该字段）。

★ **唯一无法回执的路径**：信封本身解不出来（`v` / `component` / `action` 缺或非法）—— 连
`action` / `seq` 都不知道，无线索可关联，只能记日志。越权丢弃（`bad_target`）走的也是这条路，
见 §6 第 3 条。

**验收**（TESTLOG §5.50，板端实跑）：`seq=77` 的 `osd.color` → 恰 1 条回执
（`{"action":258,…,"seq":77,"v":1}`）；同一命令**不带 `seq`** → 颜色照样变、回执 **0 条**、
日志出现 `seq=0（不要求回执）`。

## 6. 已知限制（写在这里，避免后面误判成 bug）

1. **没有"所有元素"选择器**：`OsdParams::FindElements` 要求 select 至少给 `id`/`type`/`index`
   之一（`osd_params.cpp`），所以 `osd.color` 的默认作用域定成 `text` 而不是"全部"。
   要整屏换色就逐类发（text / box / crosshair / track / pip）。给 OSD 加 `select.all`
   是 OSD 侧改动，不在协议层。
   ★ 附带后果：**该通道必须真有 `text` 元素**，否则 `osd.color` 会以
   `select: 没有匹配的元素（type="text" ）` 被拒（当前 `config/osd.json` 的 ch0 与
   general 都有 text，所以默认配置下不会踩）。
2. **`osd.element.size` 只对 crosshair 有意义**：配置解析里 `size` 只被 crosshair 读取，
   其它类型静默忽略。协议层不知道 selector 命中什么类型，只能做范围校验。
3. **selector 口径差异**：协议层"类型名优先，其余按 id"；`OsdParams::SelectorToJson`
   是"显式 id 优先"。只有"用户起的 id 恰好等于某个类型名"时两者才会不同。
4. **颜色格式**：只认 `#RRGGBB`（大小写均可）与 `[r,g,b]`/`[r,g,b,a]`，与
   `osd_params.cpp` 的 `sscanf("#%6x")` 口径一致；不支持 `#RGB` 简写和颜色名。
5. **`value` 可缺省**：动作型命令（`osd.query`/`osd.save`）本来就没有值；缺省时
   `CmdValue.type = kNone`，是否合法由组件层判断。**但 `v` / `component` / `action` 三者必填**。
6. **UDP 二进制：编解码已实现，传输层未实现**：`Decode(BinWire)`/`Decode(HexWire)` 已落
   5 B 前缀 + TLV（见 §10.5，`cmd_protocol.cpp` 的 `BinReader`，逐字节小端 + 全程边界检查）。
   还缺 `DESIGN_IPC.md` §6.1 的 **32 B 帧头**与**分片重组**（`frag_idx/frag_cnt`、`total_len`、超时）。
   ★ 永远**不要** `memcpy(结构体)`（padding / 对齐 / 大小端三重坑），新增字段一律逐字节读写。
7. **`hot_dump()` 不进回执**：dump 很容易超过 `DESIGN_IPC` §5.2 的单条 4 KB 上限。
   要当前参数就发 `osd.query`，或看 `evs_media` 的 `[osd0] 热更: …` 日志行。
8. **topic 方向段只有 `cmd` / `rpy` / `report` 三个**（`TopicDir` 枚举固定，json 里
   `transport.directions` 的键也必须正好是这三个）：新增"分片""流式上报"
   之类**不得**加第四个方向 —— 它们在语义上仍属于这三类（分片归 `report` 或走 UDP）。
   生成器会拒绝方向段重名、拒绝 `directions` 多键/少键（`validate_transport()`）。
9. **`report` 方向只有"发"，没有"收"**：`MediaReportTopic` / `FindMediaReport` /
   `ParseMediaReport` / `MediaReport` 齐全（编号、后缀、QoS、retain 都在 `media.json` 里），
   发布入口是 `CommBase::SendTo(topic, data, size, qos, retain)`（2026-12-06 加，MQTT 实现；
   UDP 没有主题概念，返回 false）；`detect` 已有生产者（AI 节点 → `publish_reports()`）。
   缺的是**收**：没有 `ParseTopic` + `report` 的后缀 → 上报匹配器，也没有 `report` 分发器
   （`FindMediaDirection("report")->table == "reports"` 已就位，分发器按 `table` 选表即可）。
   `Decode*` 三个入口只解 cmd 方向（查 `ParamSpec`），拿 `action=0x01A3` 进去会被判
   `kUnknownCmd` —— 上报不是命令，这是**设计如此**，不是 bug。
   其余 6 类上报（started / stopped / error / heartbeat / stats / offline）仍**没有生产者**：
   表里有 ≠ 有人在发。
10. **`media.json` 的 `notes` 是纯注释键，`--check` 不保护它**：`grep -n notes
    scripts/protocol/gen_protocol.py` **零命中** —— 生成器既不读它也不输出它，所以往
    `notes` 里写的任何"协议事实"**不会**进生成物，写错了 `--check` 照样是绿的。
    这与曾经的死键 `target` 是同一类陷阱（那次是"必填但没人读"，这次是"没人读也没人校验"）。
    口径：**协议事实**（编号 / 助记符 / 范围 / topic / 上报 QoS·retain）必须写进
    `commands[]` / `reports[]` / `transport`（会被消费、会被自检）；`notes` 只放人读的背景说明，
    且**不要**在里面写可验证的规格 —— 那些写在 §4 / §6 / §10 里更安全。
11. **允许被引用的表是生成器里的硬编码常量**：`scripts/protocol/gen_protocol.py` 顶部的
    `MESSAGE_TABLES = ("commands", "replies", "reports")` 决定了
    `transport.directions.<方向>.table` 能指向哪些表。加新表（`streams[]` 之类）必须**同时改这个常量**，
    否则 `table` 会被判非法。这是有意的"多一道人工确认"：一张表能被引用，就必须同时定义它的
    编号段、`suffix`/`qos`/`retain` 与自检规则，让生成器自动发现新表反而容易漏掉这些。
    ★ **空表（`[]`）算"表存在"**：`replies` 目前没有成员，但方向已经接线 ——
    所以「还没内容」（合法）与「表不存在」（报错）在生成期走的是两条不同的路径。
    ★ 2026-12-03：`evt` / `events` 已从 media 协议里整体删除（并进 `report` / `reports`，
    见 §4.1）。`comm` / `upgrade` 若有自己的 `evt` 方向，那是它们各自 json 里的事，
    **与 media 无关、未受影响** —— 现在只有 media 落了 `transport` 段。
    真出现"无事件通道的组件"时，要么给它加空表，要么放宽 `validate_transport()` 里那条
    `table` 存在性检查 —— 不许默默跳过。
12. **`seq = 0` 没有回执**（2026-12-03 起，见 §5.1）：**不要用"有没有收到回执"判断命令是否送达** ——
    回执只能回答"执行了、结果如何"。要送达保证就自己带 `seq >= 1` 并做超时重发（当前协议层
    **不做重试**：MQTT QoS1 保证到 broker，不保证对端处理）。
13. **`zoom.ratio` / `record.enable` 不落盘**（2026-12-09）：运行期生效、进程退出即失，
    重启回到 `config/node.json`。要持久化得走 `NodeConfigManager` 那条路（另一个任务）。
    `osd.*` 例外 —— `OsdParams` 有 dirty → `stop()` 回写 `config/osd.json`。
14. **`zoom.ratio` 关掉时会"换内容但不换通路"**（2026-12-09 修正）：ratio 回到 1.0 后
    `VpssNode` 切回透传，`vpss_out` 槽位仍每帧挂着源帧本身（`FrameRef` 借用），
    所以配了 `push.src_slot="vpss_out"` 的链路**不会**回退、也**不会**卡帧 ——
    `100 → 250` 这种来回切是安全的。旧版本文档说"会回退编码 nv12 并告警一次"，
    那是 BUG_CASES §2.58 修掉的缺陷（下游读到池化块上残留的旧帧 = 画面冻结）。
15. **`record.enable` 依赖三个参与者**（2026-12-09，原理见 INTERVIEW §4.67）：分发器送达、
    `PushNode` **每帧**重算 `wants_encoded_packet()`、`RecordNode` 在关闭期也攒参数集。
    任一处退回旧写法，表现都是"回执 ok、一段没录到"。T16 的源码守卫专治这三处回归。



## 7. 接进构建（**2026-12-03 已做**，留档备查）

1. ✅ `src/comm/CMakeLists.txt`：**四个** `.cpp` 已加进 `comm_api` ——
   `protocol/{cmd_protocol,media_protocol,protocol_spec,media_protocol_gen}.cpp`
   （后两个是「参数表契约 + 脚本生成物」；漏了会 `undefined reference to FindMediaParam`）。
2. ✅ 同一文件：`target_include_directories(comm_api PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)`
   —— `json.hpp` 只出现在 `.cpp` 里，不需要把这条头路径传染给 `evs_comm` / `evs_upgrade`。
   ★ 实现时用的是 `../common` 而不是 `${PROJECT_SOURCE_DIR}/src/common`：本仓库的 `3rdparty`
   子工程也调 `project()`，`PROJECT_SOURCE_DIR` 不保证等于仓库根。
   ★ 同时加了 `PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/protocol/`，上层才能写 `#include "cmd_protocol.h"`。
   ★ **没有**把 `pipeline_api` 链进来：协议层刻意不依赖流水线头，才能被三个进程共用。
3. ✅ 媒体侧订阅：`src/main/media/media_command_bridge` 建通道订阅 `kMediaTopicCmdWildcard`
   （不手写字符串），回调只入队 → 主循环 `drain()` 按上节链路走，**第一步是 `CheckTopicComponent`**。

T8 依赖守卫不受影响：`libcomm_api.so` 仍然不链 MPP / FFmpeg / ZLM / pipeline / rga
（接线后复测 `readelf -d`，`NEEDED` 只有 mosquitto / libstdc++ / libgcc_s / libc / ld）。

## 8. 加一条新命令 / 新上报（两个组件通用）

**加命令 = 改 `media.json` 再重跑脚本，C++ 一行不用改**（原因见 §10.1）：

1. 在 `commands` 里加一条：`id`（段内唯一）、`name`（助记符）、`enum`、`value` 类型、
   范围、`selector` 策略、`patch` 形状、**`node`（落到 osd / vpss / record 哪一类节点）**、`notes`。
   `node` 漏写会被生成器直接拒（白名单在 `gen_protocol.py` 的 `NODE_TARGETS`）；
   新增一类节点要同时改那个常量、`protocol_spec.h` 的 `NodeTarget`、分发器的 `collect_*`。
2. `python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json`
3. 若这条命令要**落到节点**：在分发器里按 `IsPatchParam` / `MediaParamToPatch` 走 —— 只有
   出现**新类型**（`ValueType` / `SelPolicy` / `PatchShape`）或**新动作**时才改 C++，
   `-Wswitch` 会提醒漏分支。

**加上报 = 只在 `reports` 里加一条**（编号落在 `report_segment` 内）：

| 键 | 必填 | 说明 |
| --- | --- | --- |
| `id` | ✓ | 十六进制字符串，落在 `report_segment` 段内，**不得与 commands 撞号** |
| `name` | ✓ | 助记符，`report.` 前缀（与命令的 `osd.` / `comm.` / `upgrade.` 前缀区分） |
| `cxx` | ✓ | 生成的枚举项名，`kReport` 前缀 |
| `suffix` | ✓ | topic 最后一段，**决定 QoS / retain 策略**，只允许字母数字 `_` `-` |
| `qos` | ✓ | 0 / 1 / 2 |
| `retain` | ✓ | `heartbeat` / `offline` 必须 true |
| `notes` | — | 给人看 |

撞号在**两处**拦：生成时 `validate_reports()`（与 commands 交叉比对，一次列全）、
运行期 `ValidateMediaReportTable()`（在生成物里，用 `FindSpec` 反查命令表）。

> **加命令 / 加上报都不用动 `transport.directions`** —— 方向指向的是"表"，不是"表里的某一条"。
> 只有当你要加**一张新表**（例如将来的 `streams[]`）时，才需要同时改三处：
> `media.json` 的 `directions.<方向>.table`、`gen_protocol.py` 顶部的 `MESSAGE_TABLES`、
> 以及新表自己的编号段与自检规则（见 §6 第 11 条）。

**空骨架组件（comm / upgrade）** 目前只有 topic 常量 + 空命令表；第一次加命令时
把它们从 header-only 拆成 `.h/.cpp`，并把 `.cpp` 加进 `src/comm/CMakeLists.txt`。

## 9. 相关文档

- `src/comm/README.md` —— 通信层（`CommBase` / `UdpComm` / `MqttComm` / `CommManager`），§5 回调三条硬约束
- `src/pipeline/module_osd/README.md` §11 —— 9 个 `hot_*` 入口的语义与线程安全（协议层只用到其中 4 个：`hot_apply_patch` / `hot_dump` / `hot_dirty` / `hot_save_now`）
- `docs/design/DESIGN_IPC.md` §5（MQTT 主题与 payload）、§6（UDP 帧头与序列化）
- `docs/history/TESTLOG.md` §5.49 / §5.50 —— 命令通道 17 项验收 / `seq=0` 不回执的实测证据
- `docs/history/BUG_CASES.md` §2.26–§2.28 —— 协议真源零 topic / 白名单外表无声失效 / `seq=0` 说好不回执却照发

## 10. 代码生成：协议的唯一真源是 `media.json`

### 10.1 为什么要生成（不是"赶时髦"）

`media_protocol.cpp` 第一版 **484 行**，其中 **69%** 是把同一条命令的规则写了 **5 遍**：
`ToString` / `ParseMediaParam` / `IsPatchParam` / `DecodeMediaCommand` 的 `switch` /
`MediaParamToPatch` 的 `switch`。**11 条命令**时就有 11 × 5 处 × 平均 6 行 ≈ 330 行（现 13 条）。

改成「**一份 json + 一张表 + 一份通用引擎**」后：

| 原来（手写 5 处） | 现在 | 与命令数量有关？ |
| --- | --- | --- |
| `ToString` 30 行 + `ParseMediaParam` 19 行 | 生成物里 8 + 40 行（表驱动，一次生成） | ✘ |
| `IsPatchParam` 18 行 | `FindMediaParam(p)->is_action`（2 行） | ✘ |
| `DecodeMediaCommand` 176 行 | 按 `SelPolicy` 4 分支 + 按 `ValueType` 5 分支 ≈ 100 行 | ✘ |
| `MediaParamToPatch` 91 行 | 按 `PatchShape` 3 分支 + 按 `ValueType` 取字段 ≈ 60 行 | ✘ |

**加一条命令 = 在 `media.json` 里加一条 + 重跑脚本**，C++ 一行都不用改。
`-Wswitch` 的保护也没丢：现在的 `switch` 按**类型**（`ValueType` / `SelPolicy` / `PatchShape`）
而不是按命令编号，所以新增**类型**编译器仍会报漏分支 —— 这正是想要的（数据变了引擎不变，引擎变了编译器提醒）。

### 10.2 加 / 改命令的三个步骤

```bash
# 1) 改 media.json（唯一真源：编号 / 助记符 / 值类型 / 范围 / selector / patch 形状 / 说明）
# 2) 重新生成（生成物入库，和 json 一起提交）
python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json
# 3) 校验没有漂移（CI / 提交前）
python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json --check
```

`--check` 会重新生成到内存与仓库文件比对，不一致 **exit 1** 并列出哪个文件该重新生成。
`--emit-md` 打印**命令表 + 上报表**（与代码同源）。§3 那张命令表多一列"落到哪个节点"
（`osd` / `vpss` / `record`，即 `media.json` 的 `node`）
—— 那是给人读的说明；**编号 / 助记符 / 合法值 / 类型 / 归属节点必须与 `--emit-md` 输出逐字一致**。

**构建不依赖 python**：`CMakeLists.txt` 不调用本脚本，生成物是普通 `.cpp` 直接编。
板端 / 交叉编译环境不需要 python3（`scripts/` 下只有这一个 `.py`，属系统自带解释器，不引第三方包）。

### 10.3 三道防漂移

| 防线 | 时机 | 抓什么 |
| --- | --- | --- |
| `gen_protocol.py` 内的 `validate()` | 生成时 | 编号重复 / 段外 / 助记符不合规 / 值与 patch 形状矛盾 / `action` 与 `shape` 矛盾 … **一次列全所有问题** |
| `ValidateMediaParamTable()`（生成物里） | 单测 / 启动时 | 表项数 ≠ 枚举声明数（**生成物被手改过**）、编号/助记符/枚举名重复、策略自相矛盾 |
| `--check` | 提交前 / CI | **json 改了但没重新生成**（生成物与 json 不一致） |

### 10.4 三个解码入口（同名重载）

```cpp
// 信封层（cmd_protocol）
bool Decode(const JsonWire &, CmdMessage *, CmdError *, std::string *);  // MQTT JSON
bool Decode(const HexWire  &, CmdMessage *, CmdError *, std::string *);  // 十六进制文本（调试/上位机）
bool Decode(const BinWire  &, CmdMessage *, CmdError *, std::string *);  // UDP 原始字节

// 参数层（media_protocol）—— 三个入口都 = cmd::Decode(wire, &msg) + DecodeMediaCommand(msg,…)
bool Decode(const JsonWire &, MediaCommand *, CmdError *, std::string *);
bool Decode(const HexWire  &, MediaCommand *, CmdError *, std::string *);
bool Decode(const BinWire  &, MediaCommand *, CmdError *, std::string *);
```

要点：

- `HexWire` **只是输入法**（"01 05 01 00 00…" → 字节），内部转成 `BinWire` 再解；**线上永远发二进制**，
  不要把 hex 文本当第三种协议（体积 ×2）。
- 三个入口的**参数级校验只有一份**（`DecodeMediaCommand`），所以"JSON 与二进制语义等价"是结构保证的，
  不靠人守；测试里另有 `TestCrossWire` 用黄金样例逐字段对比兜底。
- `DecodeJson(const std::string&, …)` 保留为兼容包装（等价 `Decode(JsonWire{…}, …)`）。

### 10.5 二进制（`BinWire`）线格式：5 B 前缀 + TLV

与 JSON 字段**一一对应**，不另立语义：

```text
[0]     component u8   1=media 2=comm 3=upgrade（与 topic 第 3 段同源）
[1..2]  action    u16  LE（命令与上报共用这一编号空间）
[3..4]  channel   u16  LE（0xFFFF = 所有通道）
[5..]   TLV 区（可空）：tag u8 + len u16 LE + value
```

| tag | 含义 | len | 说明 |
| --- | --- | --- | --- |
| `0x10` | selector | N | UTF-8 原始字节，不带 NUL |
| `0x20` | value.bool | 1 | `0x00` / `0x01` |
| `0x21` | value.int32 | 4 | 小端 |
| `0x22` | value.color | 3 | R,G,B |
| `0x23` | value.text | N | UTF-8 |
| `0x24` | value.none | 0 | 动作型命令 |
| 其余 | 保留 | — | **跳过**（等价于 JSON 忽略未知字段） |

样例（`osd.crosshair.size = 60`，channel 0）：

```text
01 | 05 01 | 00 00 | 10 09 00 "crosshair" | 21 04 00 3C 00 00 00
     cmd=0x0105  chan   selector=crosshair     value int32 = 60
共 24 B（同一条 JSON ≈ 110 B）
```

三条纪律（写在 `cmd_protocol.cpp` 的 `BinReader` 上）：

1. **不做 `memcpy(结构体)`**，逐字节读小端（padding / 对齐 / 大小端三重坑）；
2. **每个字段都做边界检查**（`Tlv()` 里 `off + 3 + len > n` 一行是安全的全部）；
3. **同一 tag 出现两次 → 拒绝**（后写覆盖前写会造成"同一条命令两种解释"）。

### 10.6 这一层与 UDP 传输的关系（还没接）

本轮只落了**编解码**（`BinWire`）。真正走 UDP 还缺传输层：

- `DESIGN_IPC.md` §6.1 的 32 B 帧头（`magic/ver/type/src/len/seq/frag_idx/frag_cnt…`）尚未实现，
  `type` 需要追加 `5=cmd` / `6=cmd_ack`；
- **分片重组未实现**（`seq` 当 msg_id、`reserved u16` 可改名 `total_len`、`frag_cnt ≤ 4`、100 ms 超时、桶上限）；
- 单帧 `≤ 1200`、单消息 `≤ 4096`（`kMaxDatagramBytes` / `kMaxBinaryMessageBytes`），超了换共享内存 / 引用式载荷。

上限分层：**字段**（`kSelectorMaxLen` 96 / `kTextValueMaxLen` 4096）→ **消息**（4096）→ **帧**（1200）。

### 10.7 `transport` 与 `events` 也由 json 生成（topic 不进代码手写）

`media.json` 顶层键与生成物的对应关系（**"生成到 = 无" 的键不参与自检**，写错不会让 `--check` 变红）：

| `media.json` 键 | 生成到 | 生成什么 |
| --- | --- | --- |
| `component` | `.h` `.cpp` | 段名字符串 `"media"`（topic 第 3 段 + `ToString(TargetProcess)`）。**编号不是生成的**：`kMedia = 1` 手写在 `cmd_protocol.h` 的 `TargetProcess` 里，json 没有 `component_id` 这个键 |
| `transport` | `.h` `.cpp` | `kMediaTopicRoot/Cmd/Reply/Report` + 两个 `...Wildcard`，以及 **`DirectionSpec` + `kMediaDirections[]` + `FindMediaDirection()`**（方向 → 消息表映射，3 项） |
| `commands` | `.h` `.cpp` | `MediaParam` 枚举 + `kMediaSpecs[]` + 4 个查/自检函数 |
| `replies` | **无（当前是空表）** | 命令结果体统一为 `ReportBody`，没有成员可登记；方向接线靠 `transport.directions.reply` |
| `reports` + `report_segment` + `report_enum` + `report_array` | `.h` `.cpp` | `MediaReport` 枚举 + `kMediaReports[]` + `MediaReportTopic` + 3 个查/自检函数（2026-12-03 起装的是原来的 events 成员） |
| `notes` | **无** | 纯人读注释：生成器**不消费**（`grep -n notes scripts/protocol/gen_protocol.py` 零命中），见 §6 第 10 条 |
| `limits` | `.h` | `kSelectorMaxLen` / `kTextValueMaxLen`；`media_protocol.cpp:55/157/242` 拿它们卡字段级上限（`validate()` 另用它校验声明的范围） |

**为什么 topic 要生成而不是写死**：本轮之前的教训就是"文档里写的 topic 与协议真源无关"
（`evs/v1/media/cmd/{start,stop,set_osd}` 三个动作名协议里一个都没有）。
只要有一处手写的 topic 字符串，它就会独立演化。现在 `transport` 和 `component` 在同一个 json 里，
`validate_transport()` 会检查：`root` / 各方向段都是合法 topic 段（只允许字母数字 `_` `-`），
**`cmd` / `rpy` / `report` 三者互不相同**（否则两种消息混在一条主题上，
"我只订阅命令"这个意图就没法用 ACL 表达），以及每个方向的 **`table` 指向一张真实存在的表**
且**每张表至少被一个方向引用**（死表直接报错）。

> 2026-12-03 晚之前 `transport` 是 `{"root":…, "cmd":…, "report":…, "evt":…}` 四个裸字符串，
> 方向与表之间**只能靠名字相似去猜**。现在改成
> `{"root":…, "directions":{"cmd":{"segment":…,"table":"commands"},…}}` —— 见 §4.1。


**上报表的运行期自检**（`ValidateMediaReportTable`）比命令表多一条：它用
`FindSpec(id)` 反查**命令表**，撞号就报错 —— 生成时的 `validate_reports()` 已经拦过一次，
运行期这次是防"生成物被手改"（生成物入库，谁都能改）。

生成器现在的自检项（`--check` 之外，`validate()` 里一次列全）：

```text
编号段外 / 编号重复 / 与 commands 撞号 / 助记符不合规（必须以 evt. 开头）
suffix 非法（含 '/' 或空）/ suffix 重复 / qos 不在 0..2 / retain 不是 bool
transport.directions 键不是正好 cmd / reply / report / evt / 方向段非法或重名
transport.directions.<方向>.table 指向不存在的表 / 有表没被任何方向引用（死表）
```

## 11. 附录：全部命令的发送示例（13 条逐条可粘贴，2026-12-09）

> 本节是 §3 命令表的**可执行版本**：一条命令一段，粘到终端就能发。
> 表仍然是唯一真源（`media.json` 生成），这里只把「表里的行 → 线上的字节」写死一次，
> 免得每次手推编号 / 键名 / 值类型。改协议后**必须回来核对本节**（§10.3 三道防漂移管不到文档）。

### 11.1 三条通用约定（先读这三行，后面的例子才抄得对）

```bash
# ① 下行主题只有一个：evs/v1/media/cmd（QoS 1，不 retain）
# ② 要回执就必须带 seq >= 1；seq 缺省或 0 = 静默执行（§5.1）
# ③ 回执主题只有一个：evs/v1/media/rpy
mosquitto_sub -h 127.0.0.1 -t 'evs/v1/media/rpy' -v     # 另开一个终端挂回执
```

- `action` **写编号或助记符都行**（`258` ≡ `"osd.color"`），解出来内部只存编号；
- `msg.channel` **省略 = `0xFFFF`**（该进程所有该类节点）；写具体值 = 只打那一路；
- `value` 类型由命令决定：`bool` → `true/false`，`int` → 数字，`color` → `"#RRGGBB"`，`text` → 字符串；
- 媒体进程共 **13 条**命令，按节点分三类（**osd 9 条 / vpss 1 条 / record 1 条** + 2 条 OSD 动作型），
  顺序与 §3 表一致。

### 11.2 osd —— `osd.enable`（`0x0101` = 257，bool）

```bash
# 关掉 ch0 的整个 OSD（selector 禁止：元素级开关走 0x0110）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":257,"seq":101,"msg":{"channel":0,"value":false}}'
# → {"v":1,"component":"media","action":257,"seq":101,"msg":{"channel":0,"ok":true,"code":"ok","dirty":true}}

# 打开（助记符写法，等价）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":"osd.enable","seq":102,"msg":{"channel":0,"value":true}}'

# 所有通道一起关（省掉 channel → 0xFFFF）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":257,"seq":103,"msg":{"value":false}}'
```

`dirty=true` 说明关机时会回写 `config/osd.json`（§3.1 表）。

### 11.3 osd —— `osd.color`（`0x0102` = 258，color）

```bash
# ch0 的文字改黄色；selector 缺省 = text
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":258,"seq":111,"msg":{"channel":0,"value":"#FFFF00"}}'
# → ...{"channel":0,"ok":true,"code":"ok","dirty":true}
```

### 11.4 osd —— `osd.crosshair.enable`（`0x0103` = 259，bool）

```bash
# 开十字；selector 缺省 = crosshair（该通道全部十字元素）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":259,"seq":121,"msg":{"channel":0,"value":true}}'
```

### 11.5 osd —— `osd.crosshair.color`（`0x0104` = 260，color）

```bash
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":260,"seq":131,"msg":{"channel":0,"value":"#00FF00"}}'
```

### 11.6 osd —— `osd.crosshair.size`（`0x0105` = 261，int 1…4096）

```bash
# 单侧臂长 60 → 总跨度 121 像素
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":261,"seq":141,"msg":{"channel":0,"selector":"crosshair","value":60}}'
```

### 11.7 osd —— `osd.element.enable`（`0x0110` = 272，bool，selector 必填）

```bash
# 只关 ch0 的 title 元素（元素 id 来自 config/osd.json：title / center / pip / ai）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":272,"seq":151,"msg":{"channel":0,"selector":"title","value":false}}'
# → {"v":1,"component":"media","action":272,"seq":151,"msg":{"channel":0,"ok":true,"code":"ok","dirty":true}}

# 漏 selector → 控制面就拦下（selector 策略 = required，code 是 bad_value）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":272,"seq":152,"msg":{"channel":0,"value":false}}'
# → {"msg":{"channel":0,"ok":false,"code":"bad_value",
#      "err":"selector: osd.element.enable 必须给元素 id 或类型名（如 \"center\" / \"crosshair\"）"}}

# selector 指向不存在的元素 → 节点拒单，err 是下层原文（别自己重写）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":272,"seq":153,"msg":{"channel":0,"selector":"nope","value":false}}'
# → {"msg":{"channel":0,"ok":false,"code":"rejected","err":"select: 没有匹配的元素（id=nope）"}}
```

### 11.8 osd —— `osd.element.color`（`0x0111` = 273，color，selector 必填）

```bash
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":273,"seq":161,"msg":{"channel":0,"selector":"title","value":"#FF0000"}}'
```

### 11.9 osd —— `osd.element.size`（`0x0112` = 274，int，selector 必填）

```bash
# 只有 crosshair 认 size；打到别的元素上节点如实拒单
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":274,"seq":171,"msg":{"channel":0,"selector":"center","value":40}}'
```

### 11.10 osd —— `osd.patch`（`0x011F` = 287，text ≤4096 B，逃生口）

`value` 是一段**完整的 patch JSON 字符串**（语义真源 = `OsdParams::ApplyPatch`，见
`src/pipeline/module_osd/README.md` §5）：顶点级 `enable` / `src_slot` / `font` / `engine`，
元素级 `elements[].select` + 要改的字段。

```bash
# 一次改两个元素（段级不动）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":287,"seq":181,"msg":{"channel":0,"value":"{\"elements\":[{\"select\":\"title\",\"enable\":false},{\"select\":\"ai\",\"color\":\"#00FFFF\"}]}"}}'

# 只改引擎（blend / rga_pip）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":287,"seq":182,"msg":{"channel":0,"value":"{\"engine\":{\"blend\":\"rga\"}}"}}'
```

> 能正常发 `0x0110` / `0x0111` 就别用逃生口：`osd.patch` **绕过协议层的逐字段校验**，
> 字段写错只有节点会拒（`bad_field` / `rejected`）。它也是唯一能改 `src_slot` / `font` 的运行期入口。

### 11.11 vpss —— `zoom.ratio`（`0x0120` = 288，int 100…700，百分比）

```bash
# 3.00×
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":288,"seq":201,"msg":{"channel":0,"value":300}}'
# → {"v":1,"component":"media","action":288,"seq":201,"msg":{"channel":0,"ok":true,"code":"ok","dirty":false}}
#   节点日志：[vpss0] 热更: zoom ratio=3.00 … 变倍已生效（后端=rga）

# 2.50×（助记符写法；value 仍是整数百分比，不是 2.5）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":"zoom.ratio","seq":202,"msg":{"channel":0,"value":250}}'

# 关变倍（=1.00×）：节点切回透传，vpss_out 仍每帧挂着源帧（全幅实时画面，§3.1 第 3 条）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":288,"seq":203,"msg":{"channel":0,"value":100}}'
```

三种被拒的形态（回执能区分「控制面拦」和「节点拦」）：

```bash
# ① 超范围 → 控制面 bad_value（根本到不了节点）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":288,"seq":204,"msg":{"channel":0,"value":800}}'
# → {"msg":{"channel":0,"ok":false,"code":"bad_value",
#      "err":"value: zoom.ratio 必须在 100..700（当前 800）"}}

# ② 没有这一路 vpss → 分发器 no_channel
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":288,"seq":205,"msg":{"channel":3,"value":200}}'
# → {"msg":{"channel":3,"ok":false,"code":"no_channel","err":"没有 channel=3 的 vpss 节点"}}

# ③ vpss.enable=false（配置项，不支持运行期改）→ 节点 rejected
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":288,"seq":206,"msg":{"channel":0,"value":200}}'
# → {"msg":{"channel":0,"ok":false,"code":"rejected",
#      "err":"本节点 enable=false（vpss 纯透传），变倍命令被拒；请先把 config/node.json 的 vpss.enable 设为 true（这一项不支持运行期改）"}}
```

### 11.12 record —— `record.enable`（`0x0130` = 304，bool）

```bash
# 开始录：下一个 IDR 起开新段
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":304,"seq":301,"msg":{"channel":0,"value":true}}'
# → {"v":1,"component":"media","action":304,"seq":301,"msg":{"channel":0,"ok":true,"code":"ok","dirty":false}}
#   日志：[rec0] 开始录像: recordings/ch0_20261208_145428.mp4 (1920x1080,h265)

# 停止：先给当前段写 trailer + fsync + 原子 rename，再断开
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":"record.enable","seq":302,"msg":{"channel":0,"value":false}}'
#   日志：[rec0] 录制已按命令停止（累计 1 段）
```

真机验收（2026-12-09，`ffprobe` 判 `hevc 1920x1080 / 13.834 s / 137843 B`）：

```bash
ffprobe -v error -show_entries stream=codec_name,width,height \
        -show_entries format=duration,size -of default=nw=1 \
        out/recordings/ch0_20261208_145428.mp4
```

> 这条命令最容易被误判成"功能没做"：回执 `ok` 但目录空 —— 见 §6 第 15 条与 INTERVIEW §4.67
> （push 每帧重算 + 关闭期攒参数集，三处都对才出文件）。

### 11.13 osd —— `osd.query` / `osd.save`（`0x0180` = 384 / `0x0181` = 385，动作型无值）

```bash
# 查询：回执只有 ok/dirty，参数内容进 evs_media 日志（[osd0] 当前参数: {...}）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":384,"seq":401,"msg":{"channel":0}}'
# → {"v":1,"component":"media","action":384,"seq":401,"msg":{"channel":0,"ok":true,"code":"ok","dirty":true}}

# 立刻回写 config/osd.json（等价 stop() 自动做的那一步，带原子替换）
mosquitto_pub -h 127.0.0.1 -q 1 -t 'evs/v1/media/cmd' \
  -m '{"v":1,"component":"media","action":385,"seq":402,"msg":{"channel":0}}'
# → {"...","msg":{"channel":0,"ok":true,"code":"ok","dirty":false}}   ← 回写完 dirty 归零
```

这两条 `value.type = none`（`ValueType::kNone`），**带 value 反而会被拒**。

### 11.14 失败回执的 9 种 `code`（`CmdError` 全集，对号入座别自己编）

| `code` | 枚举 | 谁判的 | 报文里 `err` 长什么样 | 排查方向 |
| --- | --- | --- | --- | --- |
| `ok` | `kOk` | 节点 | — | 看 `dirty` + 节点日志是否真落地 |
| `bad_version` | `kBadVersion` | 协议层 | `v: 协议版本 2 != 1` | 信封 `v` 敲错 |
| `bad_target` | `kBadTarget` | 协议层 | `component: comm 不是 media` | `component` 与编号段不一致（越权） |
| `unknown_cmd` | `kUnknownCmd` | 协议层 | `action: 0x01A3 不是已知的媒体动作…` | 把**上报**编号当命令；或本进程没这条 |
| `bad_value` | `kBadValue` | 协议层 | `value: zoom.ratio 必须在 100..700（当前 800）` / `selector: 272 … 必须给元素 id…` | 值类型/范围/长度不对；selector 策略 violated |
| `no_channel` | `kNoChannel` | 分发器 | `没有 channel=3 的 vpss 节点` | channel 不存在 / 节点类型不匹配 |
| `no_element` | `kNoElement` | （已定义，**当前无生产者**） | — | selector 命中 0 条；现在 OSD 走 `rejected` + 原文 |
| `not_ready` | `kNotReady` | （已定义，**当前无生产者**） | — | 参数对象未装载（配置被拒 / 节点没起来） |
| `rejected` | `kRejected` | 节点 | `select: 没有匹配的元素（id=nope）` / `本节点 enable=false（vpss 纯透传）…` | 下层拒绝：配置前提不满足或 patch 语义不对 |

```json
// 完整失败回执：头（component / action / seq）原样回带，体固定是 ReportBody
{"v":1,"component":"media","action":288,"seq":205,
 "msg":{"channel":3,"ok":false,"code":"no_channel","err":"没有 channel=3 的 vpss 节点","dirty":false}}
```

两条判读规则：**`code` 决定"该改谁"**（协议层 = 报文写错；分发器 = 通道/节点不存在；
节点 = 配置前提或语义）；**`err` 永远是下层原文**，不要按关键字猜中文、也不要在中间层重写它。

### 11.15 连发一串（要等回执 / 做流水线验收时用这个）

```python
#!/usr/bin/env python3
# pip install paho-mqtt；每条都带 seq，配合 11.1 的 mosquitto_sub 看回执
import json, paho.mqtt.client as mqtt

TOPIC_CMD = "evs/v1/media/cmd"          # = kMediaTopicCmd
_c = mqtt.Client(client_id="evs-cmd-demo")
_c.connect("127.0.0.1", 1883)
_c.loop_start()

def send(seq, action, channel=0, value=None, selector=None):
    msg = {"channel": channel} if channel is not None else {}
    if selector: msg["selector"] = selector
    if value is not None: msg["value"] = value
    pkt = {"v": 1, "component": "media", "action": action, "seq": seq, "msg": msg}
    _c.publish(TOPIC_CMD, json.dumps(pkt), qos=1)
    print("→", json.dumps(pkt, ensure_ascii=False))

send(11, 257, 0, False)     # osd.enable=false
send(12, 288, 0, 300)       # zoom.ratio=3.00x
send(15, 304, 0, True)      # record.enable=true
send(16, 304, 0, False)     # record.enable=false
send(17, 257, 0, True)      # osd.enable=true
send(18, 288, 0, 100)       # zoom.ratio=1.00x（关）

_c.loop_stop(); _c.disconnect()
```

### 11.16 本节**不**覆盖的东西（免得以为漏写）

| 没写的 | 原因 | 看哪里 |
| --- | --- | --- |
| `0x02xx` 通信段 / `0x03xx` 升级段 | 目前**只有 `kNone`**（空骨架，没有任何成员） | `comm_protocol.h` / `upgrade_protocol.h`；OTA 走自己的 UDP 流程 → `src/upgrade/README.md` |
| `report` 上行（7 条） | 不是命令，是媒体进程**发**出去的 | §4.3 表 + `MediaReportTopic()`；目前唯一有生产者的是 `0x01A6 report.detect` |
| `BinWire`（二进制 TLV） | MQTT 只走 JSON；UDP 传输侧**还没接** | §10.5 / §10.6 |
| 鉴权 / TLS / 重试 | 协议层不管：QoS1 只保证投递到 broker | §6 第 12 条 |

