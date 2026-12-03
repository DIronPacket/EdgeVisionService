#ifndef EVS_COMM_PROTOCOL_CMD_PROTOCOL_H
#define EVS_COMM_PROTOCOL_CMD_PROTOCOL_H

// ============================================================
// 命令协议（公共信封）—— 三个进程共用这一份，组件私有部分各自成文件
//
//   进程层：cmd_protocol.h       TargetProcess / ValueType / CmdValue / CmdMessage
//                                CmdResult / CmdError / JSON 编解码
//   媒体：  media_protocol.h     MediaParam（0x01xx，OSD 五条 + 预留）
//   通信：  comm_protocol.h      CommParam （0x02xx，首期空骨架）
//   升级：  upgrade_protocol.h   UpgradeParam（0x03xx，首期空骨架）
//
// ★ 线格式 = 信封头 + 体（2026-12-03 起；头四个方向共用，体各自独立）
//
//   JSON（MQTT）：
//     { "v":1, "component":"media", "action":261, "seq":7,
//       "msg":{ "channel":0, "selector":"crosshair", "value":60 } }
//      └─────────── 头 Envelope ───────────┘ └──── 体 CmdBody ────┘
//
//   二进制（UDP/TLV，见文件末尾的布局注释）：
//     [component u8][action u16][channel u16][TLV…]  ← 前 5 字节就是头 + 通道
//
// 为什么要拆「头 / 体」：
//   · 头描述**路由**（谁收、做什么、怎么关联），四个方向完全一样 → 一份 Envelope
//   · 体描述**内容**（cmd 有 value/selector，report 有 code/gen，evt 是异构 JSON）
//         → C++14 没有 std::variant，体不可能合并成一个结构体，硬合并只会让
//           每个方向的字段有一半永远为空
//
// 三层寻址（一条命令必须能唯一定位到一个参数）：
//
//   ① 头  TargetProcess component   → 发给哪个进程（media / comm / upgrade）
//   ② 体  uint16 channel            → 哪一路（osd 是**每通道一个节点**：osd0 / osd1；
//                                     kChannelAll = 0xFFFF 表示"所有通道"）
//   ③ 头  uint16 action             → 哪个动作/参数（编号：0x01xx / 0x02xx / 0x03xx；
//                                     枚举由 <component>_protocol_gen.h 提供）
//
//   ★ action 走**编号**而不是字符串：二进制 TLV 只要 2 字节，JSON 也接受数字；
//     需要人类可读时用 ActionName() / ActionEnumName() 反查（见下），
//     底层就是 ParamSpec 表里的 name / cxx 两个字段（由 <component>.json 生成）。
//
//   值永远是同一个 CmdValue 结构体，由 action 决定读哪一格（b / i / rgb / text）——
//   这就是"结构体一样，靠枚举追到具体参数"的落法。C++14 没有 std::variant，
//   也不允许非平凡成员的 union，所以四格并列存而不是 union。
//
// 不变量（ValidateEnvelope 负责检查，三个 Decode 入口都自动调用）：
//   · v == kProtocolVersion
//   · component != kInvalid
//   · action != 0，且 action 的高字节所代表的组件段必须与 component 一致
//     （防止"发给 media 却带着 0x03xx 的升级动作"这类错配）
//   · value.type != kNone（每条命令都必须带值；动作型命令用 kNone 是唯一例外，
//     由组件自己的 Decode* 决定是否放宽）
//
// ★ 线格式从未 memcpy 结构体：padding / 对齐 / 大小端在跨编译器与跨架构时都会变
//   （DESIGN_IPC.md §6.1 已写明）。内存里用 std::string，序列化时逐字段写。
//   · MQTT：JSON 文本（DecodeJson / EncodeJson），topic 见 DESIGN_IPC.md §5.1
//   · UDP ：32 B 定长头 + 变长 payload（DESIGN_IPC.md §6.1，本轮未实现）
// ============================================================

#include <cstdint>
#include <string>

namespace evs {
namespace cmd {

// 协议版本。不认识就丢弃（向前兼容只做"加字段"，不做"改语义"）。
const uint8_t kProtocolVersion = 1;

// channel 的通配值：这条命令不针对某一路。媒体进程会把它展开成"该进程所有 osd 节点"。
const uint16_t kChannelAll = 0xFFFF;

// ---- 外层：这条命令发给哪个进程（数值只许追加，禁止复用）----
enum class TargetProcess : uint8_t
{
  kInvalid = 0,
  kMedia = 1,   // evs_media（图像处理进程，OSD 节点在它这里）
  kComm = 2,    // evs_comm
  kUpgrade = 3, // evs_upgrade
};

// ---- 值类型：告诉接收端"读 CmdValue 的哪一格"----
enum class ValueType : uint8_t
{
  kNone = 0,  // 无值（查询 / 保存这类动作命令）
  kBool = 1,  // 读 b
  kInt = 2,   // 读 i
  kColor = 3, // 读 rgb（sRGB 0~255；写进 NV12 前由节点按 BT.601 有限范围转 YUV）
  kText = 4,  // 读 text（selector 之外的自由文本 / patch JSON）
};

// 唯一的"值"结构体：同一个结构体，由参数 ID 决定读哪一格。
struct CmdValue
{
  ValueType type = ValueType::kNone;
  bool b = false;                // kBool
  int32_t i = 0;                 // kInt
  uint8_t rgb[3] = {0, 0, 0};    // kColor
  std::string text;              // kText
};

// ---- 信封头：四个方向（cmd / reply / report / evt）共用 ----
// 只描述「路由」，不描述「内容」：谁收（component）、做什么（action）、怎么关联（seq）。
// 四个方向的头完全同形 —— 这就是 evt 方向不需要另立一套信封的原因。
struct Envelope
{
  uint8_t version = kProtocolVersion;                // 线上键名 "v"
  TargetProcess component = TargetProcess::kInvalid; // 线上键名 "component"
  uint16_t action = 0;                               // 线上键名 "action"（编号，含组件段）
  uint32_t seq = 0;                                  // 线上键名 "seq"（0 = 不要求关联回执）
};

// ---- 体：cmd 方向（下行命令）—— 线上键名 "msg" ----
struct CmdBody
{
  uint16_t channel = kChannelAll; // ② 哪一路；kChannelAll = 全部
  std::string selector;           // 元素寻址（可空，语义由 action 决定）
  CmdValue value;
};

// ---- 一条命令 = 头 + 体（三个进程共用这一种信封）----
struct CmdMessage
{
  Envelope hdr;
  CmdBody body; // ★ 线上键名是 "msg"；C++ 成员叫 body，避免出现 m.msg.channel 这种读法
};

// ---- 回执：成功失败都回，错误串直接透出下层原文（别自己重编）----
enum class CmdError : uint16_t
{
  kOk = 0,
  kBadVersion = 1,  // version 不认识
  kBadTarget = 2,   // component 非法（原 target），或与 action 编号段不一致
  kUnknownCmd = 3,  // 该进程没有这个 action
  kBadValue = 4,    // 值类型 / 范围 / 长度不对
  kNoChannel = 5,   // 没有这个通道的 osd 节点
  kNoElement = 6,   // selector 命中 0 条
  kNotReady = 7,    // 参数对象未装载（配置被拒 / 节点没起来）
  kRejected = 8,    // 参数对象校验拒绝（err 里是 OsdParams 给的原话）
};

// ---- 体：reply 方向（命令结果）—— 线上键名 "msg" ----
// ★ 2026-12-03 起这个体走 reply 方向（主题 <root>/<component>/rpy），不再走 report ——
//   report 方向改为"周期性状态上报"（reports 表，心跳 / 统计一类）。
//   名字保留 ReportBody 是历史命名（同日 ack → report → reply 的演进），避免大范围重命名；
//   语义看这里：它**只描述一条命令的结果**，字段对所有命令统一（所以 replies 表是空的）。
struct ReportBody
{
  uint16_t channel = kChannelAll;
  CmdError code = CmdError::kOk;
  std::string err;    // 失败原因（可空）
  uint64_t gen = 0;   // OsdParams::generation()，证明命令真的落地了（别的进程可填 0）
  bool dirty = false; // 是否已有未回写改动（媒体进程填 hot_dirty()）
};

// ---- 一条结果 = 头 + 体（头的 component/action/seq 原样回带，便于云端关联）----
struct CmdResult
{
  Envelope hdr;
  ReportBody body;
};

// ---- 枚举 ↔ 字符串（日志 / JSON 共用一份口径）----
const char *ToString(TargetProcess t);       // "media" / "comm" / "upgrade" / "invalid"
bool ParseTargetProcess(const char *text, TargetProcess *out); // 不区分大小写
const char *ToString(ValueType t);           // "none" / "bool" / "int" / "color" / "text"
const char *ToString(CmdError e);            // "ok" / "bad_value" / …

// action 编号段 → 组件：0x01xx=media、0x02xx=comm、0x03xx=upgrade，其余 kInvalid。
// 用途：component 与 action 的交叉自检（见文件头"不变量"）。
// ★ 分段分配让「按编号反查组件」变成纯位运算，是 UDP/TLV 侧不需要额外字段的原因。
TargetProcess TargetOfCmd(uint16_t action);

// ============================================================
// 编号 → 人类可读名：**唯一的解释入口**
//
// 这就是「action 走编号、另配 map 解释枚举名」的落点。底层不是新造表，而是各组件
// 生成物里已有的 ParamSpec 表（name = 助记符，cxx = 枚举名，与 <component>.json 同源），
// 本门面只负责「先按 component 选表，再按 action 查行」。
//
// 为什么用线性 FindSpec 而不是 std::map / unordered_map：
//   · 当前 11 条、上限量级几十条，查一次 ~11 次比较（几十纳秒），map 的
//     静态初始化 + 堆分配反而更贵；
//   · 静态常量数组可放 .rodata，无启动期构造，不怕"静态初始化顺序"；
//   · 编号是分段且递增分配的，条数上千时改二分即可（表本来就有序），
//     接口不变 —— 所以现在不必为性能提前付出复杂度。
// ============================================================
struct ActionInfo
{
  TargetProcess component = TargetProcess::kInvalid;
  uint16_t action = 0;
  const char *name = NULL;     // 助记符 "osd.crosshair.size"（ParamSpec::name）
  const char *cxx_name = NULL; // 枚举名 "kCrosshairSize"（ParamSpec::cxx）
};

// 按 component + 编号查表。找不到返回 false（*out 不写）。
bool ResolveAction(TargetProcess component, uint16_t action, ActionInfo *out);

// 只要助记符的便捷版；找不到返回 "unknown"（日志里不必判空）。
// 典型用法：LOG_INFO("收到 %s/%s ch=%u", ToString(hdr.component), ActionName(...), ch);
const char *ActionName(TargetProcess component, uint16_t action);

// 信封自检（只校验「头」，与体无关 —— cmd / reply / report / evt 四个方向复用同一份）。
// 失败返回 false 并写 code / err（err 形如 "action: 0x0301 属于 upgrade，
// 而 component=media"），成功返回 true。
bool ValidateEnvelope(const Envelope &hdr, CmdError *code, std::string *err);

// ============================================================
// topic ↔ 信封头：同一信息存在两处，就必须互相校验
//
//   MQTT 主题： evs/v1/<component>/<dir>[/<suffix>]
//                └──┬──┘        └───┬───┘  └──┬──┘
//              transport.root  Envelope.component  方向段
//
// 为什么第 3 段必须等于 hdr.component：
//   它让 broker **不必解包**就能路由（订阅 evs/v1/media/cmd 只收媒体的命令，
//   订阅 evs/v1/# 才收全部）；代价是同一信息存在两处 —— 两处不一致时必须拒收，
//   否则「主题 evs/v1/comm/cmd 却带 component=media 的信封」会被 comm 收下并执行，
//   等于跨进程越权。一次 strcmp 换掉这类事故，值。
//
// ★ 这就是「topic 必须进协议真源」的第二个理由：主题的组件段不是运维自己拍的，
//   它和 component 同源（由 <component>.json 的 component 键生成，见
//   gen_protocol.py 的 transport 段），否则人一定会写歪。
// ============================================================

// 主题方向段。与 cmd / reply / report 三个方向一一对应（不是又一套概念）。
// 方向键（json 里的 directions 键）↔ 主题段名（wire 上那一段）↔ 消息表：
//   cmd    /cmd    commands   下行请求
//   reply  /rpy    replies    命令结果（回带请求的 action）  ← 2026-12-03 从 report 分出
//   report /report reports    上行（事件 + 周期状态）：完整主题 = /report/<suffix>
// ★ reply 的段名是 "rpy" 而不是 "reply"：与 cmd 同为 3 字母，且与 /report 一眼可辨
//   （/reply 与 /report 前缀几乎相同，抓包里会认错）。表段的权威来源是
//   <component>.json 的 transport.directions，这里只是 C++ 侧的枚举，段名由 ToString() 给出。
// ★ 2026-12-03：evt 方向已删除（并进 report），上行只剩一条通道 —— 详见 media.json notes。
enum class TopicDir : uint8_t
{
  kCmd = 0,    // 下行命令（订阅方 = 目标组件）
  kReply = 1,  // 命令结果（回带请求的 action，体为 ReportBody；订阅方 = 发起方）
  kReport = 2, // 上行上报（事件 + 周期状态；订阅方 = 云 / evs_comm）
  // ★ 整数值不落 wire（topic 是字符串），这里的顺序与 json 的 transport.directions 一致，
  //   纯粹为了让「枚举顺序 = 协议里声明的顺序」。删 evt 时重排过一次：原来的做法是把
  //   kReply 追加在末尾以免扰动旧值，但删掉 kEvt 后中间会留一个空洞（2 没人用），
  //   空洞比重新编号更难读。
};

// 返回**主题段名**（wire 上那一段），不是方向键："cmd" / "rpy" / "report"。
// 用法：FindMediaDirection(ToString(dir))->table 选表 —— 段名与 json 的 segment 同源。
const char *ToString(TopicDir d); // "cmd" / "rpy" / "report"

// 解析主题：取第 3 段（组件）与第 4 段（方向）。方向段之后的一切都是业务后缀
// （report 的 suffix 由 reports[].suffix 决定，见 <component>_protocol_gen.h）。
// 段数不足 4 / 有空段 / 组件名不认识 / 方向段不认识 → false 且 *err 写原因（可 NULL）。
bool ParseTopic(const char *topic, size_t len, TargetProcess *component, TopicDir *dir,
                std::string *err);

// 交叉自检：主题的组件段必须等于信封头的 component。
// 不一致返回 false，*err 形如
//   "topic: evs/v1/comm/cmd 的组件段是 comm，而信封头 component=media"
// 用法（MQTT 回调里，解包成功之后立刻调）：
//   if (!CheckTopicComponent(frame.topic.data(), frame.topic.size(), msg.hdr.component, &err))
//     { LOG_WARN("丢弃：%s", err.c_str()); return; }
bool CheckTopicComponent(const char *topic, size_t len, TargetProcess hdr_component,
                         std::string *err);

// ---- 颜色小工具（协议层与组件层共用；与 OsdParams 的 sscanf("#%6x") 口径一致）----
// 接受 "#RRGGBB"，也接受不带 '#' 的 "RRGGBB"（6 位十六进制，大小写均可）。
bool ParseHexColor(const std::string &text, uint8_t rgb[3]);
// 输出规范的 "#RRGGBB"（大写）。
std::string FormatHexColor(const uint8_t rgb[3]);

// ---- 线的三种表示：同一份 CmdMessage，三个解码入口（同名重载）----
//
// 调用点统一写 `Decode(wire, &msg, &code, &err)`，不用自己判断"这是哪条通道来的"。
//
//   JsonWire  MQTT payload（UTF-8 JSON）
//   BinWire   UDP 原始字节（TLV，见 protocol/README.md 的二进制编码一节）
//   HexWire   调试 / 上位机粘贴的 ASCII 十六进制 —— **只是输入法**，
//             内部先换成字节再走 BinWire，不是第三种协议
//
// ★ 三个入口最终都落到同一份 ValidateEnvelope + 组件参数校验，
//   所以"语义等价"是结构保证的，不靠人守。新增线格式时只加一个入口，不加一份校验。
struct JsonWire
{
  std::string text;
};

struct HexWire
{
  std::string hex; // "01 05 00 00 …"；允许空格 / 换行 / ':' / 开头的 0x，大小写不限
};

struct BinWire
{
  const uint8_t *data = NULL; // ★ 只在本次调用期间有效，不拷贝
  size_t size = 0;
};

// 整包预算：不是 broker 的能力上限（config/mosquitto.conf 的 1 MiB），
// 而是控制面的自我约束 —— 超过它说明"这条不该走控制面"（该走引用式/共享内存）。
// 与字段级上限（kSelectorMaxLen / kTextValueMaxLen）是两层：先卡整包，再卡字段。
const size_t kMaxPayloadBytes = 16 * 1024;  // MQTT JSON 整包
const size_t kMaxDatagramBytes = 1200;      // UDP 单帧（DESIGN_IPC §6.3 的工程值）
const size_t kMaxBinaryMessageBytes = 4096; // 二进制单消息（多帧重组后的总量，见 §6.3）

// 认识的字段（JSON，分两层）：
//   头：v / component / action / seq
//   体（"msg" 对象内）：channel / selector / value
// 忽略的字段：ts / src / msg_id / boot_id …（DESIGN_IPC 的通用字段，由进程层补）
//
// action 允许写**数字编号**，也允许写**助记符**（经 ResolveCmdName 查三张组件表）——
//   但编解码后的 CmdMessage 里**只存编号**：二进制侧只有 2 字节，两种线格式必须同构。
//   写助记符只是输入便利（MQTTX 手打），不是第二种协议。
// channel 缺省 = kChannelAll；"msg" 整个缺省 = 全缺省体（空命令，一般会被组件层拒）。
bool Decode(const JsonWire &w, CmdMessage *out, CmdError *code, std::string *err);
bool Decode(const HexWire &w, CmdMessage *out, CmdError *code, std::string *err);
bool Decode(const BinWire &w, CmdMessage *out, CmdError *code, std::string *err);

// 兼容包装（老调用点 / 已有测试）：等价于 Decode(JsonWire{payload}, …)
bool DecodeJson(const std::string &payload, CmdMessage *out, CmdError *code,
                std::string *err);

// 生成 JSON（给测试 / CLI / 上位机当参考实现；进程层一般只编码 CmdResult）。
std::string EncodeJson(const CmdMessage &msg);
std::string EncodeResultJson(const CmdResult &res);

// 助记符 → 编号：按 media → comm → upgrade 顺序查三张表；找不到返回 false。
// ★ 产物是**编号**（不是字符串）：两种线格式都只认编号，字符串只是输入便利。
bool ResolveCmdName(const std::string &name, uint16_t *action_out);

// 反向：编号 → 助记符，跨组件自动选表。等价于 ResolveAction(...).name，失败返回 false。
bool ResolveCmdId(uint16_t action, std::string *name_out);

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_CMD_PROTOCOL_H
