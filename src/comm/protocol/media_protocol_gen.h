// ============================================================
// 本文件由脚本生成，**不要手改**（改了会在 --check 里被判为漂移）
//
//   源文件：src/comm/protocol/media.json（sha256 28db772f26ec1631…）
//   重新生成：python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json
//
// 手工要改的东西请改 json。引擎（protocol_spec.h / CheckParam / 各线格式解码入口）
// 是手写的，与「有哪些命令」无关。
// ============================================================

#ifndef EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_GEN_H
#define EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_GEN_H

#include "protocol_spec.h"

#include <cstddef>
#include <cstdint>

namespace evs {
namespace cmd {

// 编号段 [0x0100, 0x01FF]；数值只许追加，禁止复用。
enum class MediaParam : uint16_t
{
  kNone = 0x0000,
  kOsdEnable = 0x0101, // osd.enable —— 整节点开关；不接受 selector（元素级开关用 osd.element.enable）
  kOsdColor = 0x0102, // osd.color —— OSD 文字颜色；selector 缺省 = text（十字有专属命令）
  kCrosshairEnable = 0x0103, // osd.crosshair.enable —— 十字光标开关；selector 缺省 = crosshair（该通道全部十字）
  kCrosshairColor = 0x0104, // osd.crosshair.color —— 十字光标颜色；selector 缺省 = crosshair
  kCrosshairSize = 0x0105, // osd.crosshair.size —— 十字光标单侧臂长（总跨度 2N+1）；与 osd_params.cpp 的 kMaxCrosshairSize 对齐
  kOsdElementEnable = 0x0110, // osd.element.enable —— 任意元素开关，selector 必填（元素 id 或类型名）
  kOsdElementColor = 0x0111, // osd.element.color —— 任意元素颜色，selector 必填
  kOsdElementSize = 0x0112, // osd.element.size —— 任意元素尺寸，selector 必填；配置里只有 crosshair 认 size，其它类型静默忽略
  kOsdPatch = 0x011F, // osd.patch —— 逃生口：直接给完整 patch JSON（走 hot_apply_patch，原样透出）
  kZoomRatio = 0x0120, // zoom.ratio —— 电子变倍倍数，**百分比整数**：100 = 1.00×（关），250 = 2.50×，上限 700 = 7.00×（8× 被 RGA 驱动拒单）；落到 VpssNode::hot_set_zoom，运行期生效、不落盘
  kRecordEnable = 0x0130, // record.enable —— 录像开关：true = 开始录（下个 IDR 起开新段），false = 收口当前段后停；落到 RecordNode::hot_set_enabled，运行期生效、不落盘
  kOsdQuery = 0x0180, // osd.query —— 查询当前参数（动作型）；回执默认不放 hot_dump()，易超 4 KB
  kOsdSave = 0x0181, // osd.save —— 立刻回写 config/osd.json（动作型，调 hot_save_now）
};

// 协议声明的上限（与 json 的 limits 同源）
const size_t kSelectorMaxLen = 96;
const size_t kTextValueMaxLen = 4096;

// ---- 传输：topic（MQTT）----
// ★ 第 3 段就是信封头的 component，与 json 的 component **同源**：
//   同一信息不许手写两处（手写必漂 —— 曾出现文档写 set_osd、协议里没有这个动作）。
// ★ 方向段只到 cmd / reply / report，**不带动作**：action 已经是信封头的字段，
//   topic 再带一个动作就是双重寻址（两个「谁说了算」的源）。
// ★ report 是**前缀**：完整主题 = kMediaTopicReport + "/" + reports[].suffix
const char *const kMediaTopicRoot = "evs/v1";
const char *const kMediaTopicCmd = "evs/v1/media/cmd";
const char *const kMediaTopicReply = "evs/v1/media/rpy";
const char *const kMediaTopicReport = "evs/v1/media/report";
// 订阅通配（只想收自己的命令 / 想收全部上报时用；# 只能用于订阅，不能用于发布）
const char *const kMediaTopicCmdWildcard = "evs/v1/media/cmd/#";
const char *const kMediaTopicReportWildcard = "evs/v1/media/report/#";

// ---- 方向 → 消息表（生成期已保证：每张表至少被一个方向引用）----
// 为什么需要这张表：靠「cmd」和「commands」名字相似来暗示对应关系等于没定义 ——
// 写错（command 少个 s）不报错，读代码的人也只能猜。主流做法都是「方向侧显式
// 引用消息类型」（AsyncAPI 3.x 的 operations.messages.$ref、OpenAPI 的
// requestBody / responses.$ref、gRPC 的 rpc 请求/响应位置）；消息体本身不标方向 ——
// ★ 同一条命令既走 cmd（请求）又出现在 reply（结果回带），标在消息上无法表达。
// ★ 键与段名故意不同：reply 的键是全词（对 TopicDir::kReply），段是 "rpy" ——
//   3 字母、与 cmd 同族，且与 /report 一眼可辨（/reply 与 /report 前缀几乎相同）。
//   cmd    → /cmd    → commands
//   reply  → /rpy    → replies
//   report → /report → reports
//   注意 replies 目前是**空表**（结果体统一为 ReportBody，没有成员可登记），
//   空表也照常出现在这张映射里 ——「表还没内容」和「表不存在」是两件事。
// 用法：ParseTopic() 得到 TopicDir → ToString(dir) → FindMediaDirection()
//       → ->table 决定去查哪张表（上报分发器靠它按表分派，不靠 switch 硬编码）。
struct DirectionSpec
{
  const char *segment; // topic 里的方向段："cmd" / "rpy" / "report"
  const char *table;   // 本协议里的消息表键："commands" / "replies" / "reports"
};
extern const DirectionSpec kMediaDirections[];
extern const size_t kMediaDirectionsCount;

// 方向段 → 方向表项（未知返回 NULL；大小写敏感，与 topic 段一致）
const DirectionSpec *FindMediaDirection(const char *segment);

// 参数表：13 条命令的全部静态知识（引擎只读表，不认具体助记符）
extern const ParamSpec kMediaSpecs[];
extern const size_t kMediaSpecsCount;

// 枚举 → 助记符（日志/回执用；未知编号返回 "unknown"）
const char *ToString(MediaParam p);
// 助记符（不区分大小写）或编号（十进制 / 0x 前缀）→ 枚举；失败返回 false 且不写 *out
bool ParseMediaParam(const char *text, MediaParam *out);
// 编号 → 表项（未知返回 NULL）
const ParamSpec *FindMediaParam(uint16_t cmd);

// 表自检（单测 / 启动时调一次）：查重复、查段外、查策略自相矛盾、查漏项
bool ValidateMediaParamTable(std::string *err);

// ---- 上报（上行 report）：与命令**共用** Envelope.action 的编号空间 ----
// 上报没有 value / selector / patch；它多出来的是 topic 后缀与 QoS/retain 策略
// （heartbeat / offline 必须 retain=1，否则云端一连上不知道设备在不在）。
// 编号段 [0x01A0, 0x01BF]；与命令表**跨表唯一**（撞号在 ValidateMediaReportTable 里报出）。
// ★ 2026-12-03：原来的 evt 通道已并入这里 —— 上行只有 /report/<suffix> 一条通道。
enum class MediaReport : uint16_t
{
  kNone = 0x0000,
  kReportStarted = 0x01A0, // report.started —— 流启动完成；带原因码与耗时
  kReportStopped = 0x01A1, // report.stopped —— 流已停止（正常或按命令）
  kReportError = 0x01A2, // report.error —— 运行期错误；带原因码（采集 / 编码 / 推流哪一层失败）
  kReportHeartbeat = 0x01A3, // report.heartbeat —— 1 Hz 在线心跳；retain=1 让云端一连上就知在线（丢了不影响业务，所以 QoS0）
  kReportStats = 0x01A4, // report.stats —— 1 Hz 聚合统计：fps / 码率 / 丢帧 / 编码耗时
  kReportOffline = 0x01A5, // report.offline —— 遗嘱（LWT）：连接异常断开时由 broker 代发，所以 retain=1 且本进程不发
  kReportDetect = 0x01A6, // report.detect —— AI 检测结果（module_ai）：ch / w·h（源分辨率，boxes 的坐标系）/ frame_ts / infer_ms / dropped / boxes[{cls,score,x,y,w,h}]
};

// 上报表：7 条的静态知识（含 topic 后缀 / qos / retain）
extern const ReportSpec kMediaReports[];
extern const size_t kMediaReportsCount;

// 编号 → 上报表项（未知返回 NULL）
const ReportSpec *FindMediaReport(uint16_t id);
// 编号 → 完整 topic（如 "evs/v1/media/report/heartbeat"）；未知编号返回 NULL
const char *MediaReportTopic(uint16_t id);
// 编号 → 助记符（日志/回执用；未知返回 "unknown"）
const char *ToString(MediaReport e);
// 助记符（不区分大小写）或编号（十进制 / 0x 前缀）→ 枚举；失败返回 false 且不写 *out
bool ParseMediaReport(const char *text, MediaReport *out);
// 上报表自检：查重复 / 查后缀 / **与命令表跨表撞号** / 查漏项
bool ValidateMediaReportTable(std::string *err);

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_GEN_H
