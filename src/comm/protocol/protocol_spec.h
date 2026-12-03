#ifndef EVS_COMM_PROTOCOL_PROTOCOL_SPEC_H
#define EVS_COMM_PROTOCOL_PROTOCOL_SPEC_H

// ============================================================
// 协议「参数表」的契约 —— 手写一次，之后永不再动
//
// 这个文件只定义**数据形状**，不含任何具体命令的知识。具体命令由
// <component>.json 描述、由 scripts/protocol/gen_protocol.py 生成为
// <component>_protocol_gen.{h,cpp}（生成物入库，构建不依赖 python）。
//
// 为什么要有这一层（2026-12-03）：
//   原来 media_protocol.cpp 484 行里有 69% 是把同一条命令的规则写了 5 遍
//   （ToString / ParseMediaParam / IsPatchParam / Decode 的 switch / ToPatch 的 switch）。
//   11 条命令 × 5 处 × 6 行 ≈ 330 行。改成「一张表 + 一份通用引擎」后：
//     · 加一条命令 = json 里加一条 + 重新生成（代码里一行都不用改）
//     · 枚举 / 助记符 / 范围 / patch 形状 / README 表格全部同源，不会再漂移
//     · JSON 与二进制（hex/TLV）两个解码入口共用同一份校验（CheckParam）
//
// ★ 线格式与「有哪些命令」完全解耦：本文件 + 引擎（*.cpp 里的 CheckParam /
//   BuildPatch）只认 ParamSpec 的字段，不认识 osd.enable 这些助记符。
// ============================================================

#include "cmd_protocol.h"

#include <cstddef>
#include <cstdint>

namespace evs {
namespace cmd {

// selector（元素寻址）策略。四选一，由 json 的 "selector" 决定。
enum class SelPolicy : uint8_t
{
  kForbidden = 0, // 不接受 selector（必须为空）
  kEmptyOk = 1,   // 可空；空了就"不寻址"（保留给将来"整段"语义）
  kDefault = 2,   // 可空；空了用 sel_default 补上（如 osd.color → "text"）
  kRequired = 3,  // 必填（元素级命令）
};

const char *ToString(SelPolicy p); // "forbidden" / "empty_ok" / "default" / "required"

// 编译成 OsdNode::hot_apply_patch 的形状。与组件无关的通用三种 + 无。
enum class PatchShape : uint8_t
{
  kNone = 0,      // 动作型：不是 patch（query / save），由分发器直接调 hot_*
  kTopEnable = 1, // {"enable":<bool>}               整节点级
  kElement = 2,   // {"elements":[{"select":…,<field>:<value>}]}
  kRaw = 3,       // 原样透出（escape hatch，仅 kText 用）
};

const char *ToString(PatchShape s); // "none" / "top_enable" / "element" / "raw"

// 一条命令的全部静态知识。POD，可静态初始化（生成物是编译期常量数组）。
//
// ★ 新增字段时只允许**尾部追加**，并同步更新 gen_protocol.py 的模板；
//   生成物与引擎必须一起重编（同一 repo 内不存在版本错配问题）。
struct ParamSpec
{
  uint16_t cmd;         // 0x0105 —— 线格式里的编号（含进程段）
  const char *name;     // "osd.crosshair.size" —— 助记符，线上可写，日志/回执用
  const char *cxx;      // "kCrosshairSize" —— 枚举名，只给生成物自检用
  ValueType value;      // kBool / kInt / kColor / kText / kNone
  SelPolicy sel;        // selector 策略
  const char *sel_default; // sel==kDefault 时补的值；否则 NULL
  int32_t value_min;    // 仅 value==kInt 有效（含）
  int32_t value_max;    // 仅 value==kInt 有效（含）
  size_t max_len;       // 仅 value==kText 有效（字节，0 = 用 kTextValueMaxLen）
  PatchShape shape;     // patch 形状
  const char *field;    // shape==kElement 时的字段名（"color" / "enable" / "size"）
  bool is_action;       // true = 动作型（没有值，分发器直接调 hot_*）
  const char *note;     // 中文说明（生成到注释与 README 表格）
};

// 一条上报（上行 report）的全部静态知识。
//
// 与 ParamSpec 同构，但上报是**上行**：没有 value / selector / patch；
// 它多出来的是**传输策略** —— report 的 topic 后缀决定 QoS 与 retain
// （`heartbeat` / `offline` 必须 retain=1，否则云端一连上不知道设备在不在）。
//
// ★ 上报编号与命令编号共用同一编号空间（都带组件段），必须**跨表唯一**：
//   0x0101 是命令、0x01A0 是上报，两者不能撞号（由 Validate<Enum>ReportTable 报出）。
// ★ suffix 不是装饰：它是主题最后一段，也是「主题级 QoS/retain 策略」的载体。
// ★ 2026-12-03：原来的 evt / EventSpec 已删除，上行**只留这一条通道**
//   （完整主题 = <root>/<component>/report/<suffix>）。删除原因见 media.json 的 notes：
//   「跃变 vs 周期」是按假设拆的通道，换来的是订阅方要订两条主题、分发器两套解析。
struct ReportSpec
{
  uint16_t id;        // 0x01A0 —— 线格式里 Envelope.action 的取值
  const char *name;   // "report.heartbeat" —— 助记符
  const char *cxx;    // "kReportHeartbeat" —— 枚举名
  const char *suffix; // "heartbeat" —— topic 末段：<root>/<component>/report/<suffix>
  uint8_t qos;        // 0 / 1 / 2 —— 这条上报的发布 QoS
  bool retain;        // true = broker 保留最后一条（heartbeat / offline / LWT）
  const char *note;   // 中文说明
};

// 按编号 / 助记符 / topic 末段查上报表。找不到返回 NULL。
const ReportSpec *FindReport(const ReportSpec *table, size_t count, uint16_t id);
const ReportSpec *FindReportByName(const ReportSpec *table, size_t count, const char *name);
const ReportSpec *FindReportBySuffix(const ReportSpec *table, size_t count, const char *suffix);

// 上报表自检。返回 false 并写 err：
//   · 编号重复 / 助记符重复 / 后缀重复 / 编号 0（保留）
//   · qos > 2 / suffix 为空或含 '/'（会让主题段数漂移）
bool ValidateReportTable(const ReportSpec *table, size_t count, std::string *err);

// 按编号 / 助记符查表。找不到返回 NULL（调用方决定报 kUnknownCmd 还是别的）。
const ParamSpec *FindSpec(const ParamSpec *table, size_t count, uint16_t cmd);
const ParamSpec *FindSpecByName(const ParamSpec *table, size_t count, const char *name);

// 表自检（启动或单测里调一次）。返回 false 并写 err：
//   · 编号重复 / 助记符重复 / 枚举名重复
//   · 编号 0（保留）/ value==kInt 但 min>max / sel==kDefault 但没给默认值
//   · sel!=kDefault 却给了默认值 / shape==kElement 但 field 为空
// 这是表驱动取代 `-Wswitch` 后的**替代保护**（且比它更强：能查重复）。
bool ValidateSpecTable(const ParamSpec *table, size_t count, std::string *err);

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_PROTOCOL_SPEC_H
