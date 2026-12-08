#include "media_protocol.h"

#include <json.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

namespace evs {
namespace cmd {

namespace
{

// 本文件内部的 json 别名（不与 pipeline 里全局的 `using json = ...` 撞名）
typedef nlohmann::json Json;

void Fail(CmdError *code, std::string *err, CmdError c, const std::string &msg)
{
  if (code != NULL)
    *code = c;
  if (err != NULL)
    *err = msg;
}

// OsdElementTypeName() 认的五类（见 osd_params.h）。协议层只认这五个名字是"类型"，
// 其余一律当元素 id —— 规则比 OsdParams::SelectorToJson 简单，已在头文件写明差异。
const char *const kElementTypeNames[5] = {"text", "box", "crosshair", "track", "pip"};

bool IsElementTypeName(const std::string &s)
{
  for (int i = 0; i < 5; ++i)
  {
    if (s == kElementTypeNames[i])
      return true;
  }
  return false;
}

// selector → OsdParams 的 select 对象：{"type":"crosshair"} 或 {"id":"center"}
bool SelectObject(const std::string &selector, Json *sel, std::string *err)
{
  if (sel == NULL)
  {
    if (err != NULL)
      *err = "select: 内部错误（sel 为空指针）";
    return false;
  }
  if (selector.empty())
  {
    if (err != NULL)
      *err = "selector: 不能为空（元素 id 或类型名 text/box/crosshair/track/pip）";
    return false;
  }
  if (selector.size() > kSelectorMaxLen)
  {
    if (err != NULL)
      *err = "selector: 长度 " + std::to_string(selector.size()) + " 超过上限 " +
             std::to_string(kSelectorMaxLen) + " 字节";
    return false;
  }

  *sel = Json::object();
  if (IsElementTypeName(selector))
    (*sel)["type"] = selector;
  else
    (*sel)["id"] = selector;
  return true;
}

// 颜色必填校验：kColor 直接用；kText 里是 "#RRGGBB" 也接受（程序化调用方便），
// 其余一律拒（不"猜"）。
bool RequireColor(CmdValue *v, CmdError *code, std::string *err,
                  const std::string &cmd_name)
{
  if (v->type == ValueType::kColor)
    return true;

  if (v->type == ValueType::kText)
  {
    uint8_t rgb[3];
    if (ParseHexColor(v->text, rgb))
    {
      v->type = ValueType::kColor;
      v->rgb[0] = rgb[0];
      v->rgb[1] = rgb[1];
      v->rgb[2] = rgb[2];
      v->text.clear();
      return true;
    }
  }

  Fail(code, err, CmdError::kBadValue,
       "value: " + cmd_name + " 必须是颜色 \"#RRGGBB\"（或 [r,g,b]），当前类型是 " +
           ToString(v->type));
  return false;
}

// bool 必填校验
bool RequireBool(const CmdValue &v, CmdError *code, std::string *err,
                 const std::string &cmd_name)
{
  if (v.type == ValueType::kBool)
    return true;
  Fail(code, err, CmdError::kBadValue,
       "value: " + cmd_name + " 必须是 true / false，当前类型是 " + ToString(v.type));
  return false;
}

// 整数 + 范围校验
bool RequireInt(const CmdValue &v, int32_t lo, int32_t hi, CmdError *code,
                std::string *err, const std::string &cmd_name)
{
  if (v.type != ValueType::kInt)
  {
    Fail(code, err, CmdError::kBadValue,
         "value: " + cmd_name + " 必须是整数，当前类型是 " + ToString(v.type));
    return false;
  }
  if (v.i < lo || v.i > hi)
  {
    Fail(code, err, CmdError::kBadValue,
         "value: " + cmd_name + " 必须在 " + std::to_string(lo) + ".." +
             std::to_string(hi) + "（当前 " + std::to_string(v.i) + "）");
    return false;
  }
  return true;
}

} // namespace

// ToString(MediaParam) / ParseMediaParam() / FindMediaParam() / ValidateMediaParamTable()
// 由 media_protocol_gen.cpp 生成（唯一真源 = media.json，加命令只改 json）。

bool DecodeMediaCommand(const CmdMessage &msg, MediaCommand *out, CmdError *code,
                        std::string *err)
{
  if (code != NULL)
    *code = CmdError::kOk;
  if (err != NULL)
    err->clear();
  if (out == NULL)
  {
    Fail(code, err, CmdError::kBadValue, "DecodeMediaCommand: out 是空指针");
    return false;
  }

  // 信封层先过一遍（v / component / action 段一致性）
  if (!ValidateEnvelope(msg.hdr, code, err))
    return false;
  if (msg.hdr.component != TargetProcess::kMedia)
  {
    Fail(code, err, CmdError::kBadTarget,
         std::string("component: ") + ToString(msg.hdr.component) + " 不是 media");
    return false;
  }
  if (msg.body.selector.size() > kSelectorMaxLen)
  {
    Fail(code, err, CmdError::kBadValue,
         "selector: 长度 " + std::to_string(msg.body.selector.size()) + " 超过上限 " +
             std::to_string(kSelectorMaxLen) + " 字节");
    return false;
  }

  // ★ 全部命令知识都在表里（由 media.json 生成）；下面只有一份通用逻辑，
  //   与「有几条命令」无关 —— 加命令只改 json + 重新生成，本文件一行都不用动。
  const ParamSpec *spec = FindMediaParam(msg.hdr.action);
  if (spec == NULL)
  {
    char hex[8];
    std::snprintf(hex, sizeof(hex), "%04X", static_cast<unsigned>(msg.hdr.action));
    Fail(code, err, CmdError::kUnknownCmd,
         std::string("action: 0x") + hex +
             " 不是已知的媒体动作（见 media.json / MediaParam；助记符用 ActionName() 反查）");
    return false;
  }

  MediaCommand c;
  c.channel = msg.body.channel;
  c.param = static_cast<MediaParam>(msg.hdr.action);
  c.selector = msg.body.selector;
  c.value = msg.body.value;

  // ---- ① selector 策略（4 种，与命令数量无关）----
  switch (spec->sel)
  {
  case SelPolicy::kForbidden:
    if (!c.selector.empty())
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("selector: ") + spec->name +
               " 不接受 selector（要寻址请用对应的 osd.element.* 命令）");
      return false;
    }
    break;
  case SelPolicy::kEmptyOk:
    break;
  case SelPolicy::kDefault:
    if (c.selector.empty() && spec->sel_default != NULL)
      c.selector = spec->sel_default;
    break;
  case SelPolicy::kRequired:
    if (c.selector.empty())
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("selector: ") + spec->name +
               " 必须给元素 id 或类型名（如 \"center\" / \"crosshair\"）");
      return false;
    }
    break;
  }

  // ---- ② 值类型 / 范围 / 长度（5 种，与命令数量无关）----
  // 注意：-Wswitch 仍然有效 —— 新增 ValueType / SelPolicy 时编译器会报漏分支；
  // 新增**命令**只要在 json 里加一行（这正是表驱动想要的：数据变了，引擎不变）。
  switch (spec->value)
  {
  case ValueType::kBool:
    if (!RequireBool(c.value, code, err, spec->name))
      return false;
    break;

  case ValueType::kInt:
    if (!RequireInt(c.value, spec->value_min, spec->value_max, code, err, spec->name))
      return false;
    break;

  case ValueType::kColor:
    if (!RequireColor(&c.value, code, err, spec->name))
      return false;
    break;

  case ValueType::kText:
  {
    if (c.value.type != ValueType::kText || c.value.text.empty())
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("value: ") + spec->name + " 必须是 JSON 字符串（当前类型 " +
               ToString(c.value.type) + "）");
      return false;
    }
    const size_t cap = (spec->max_len > 0) ? spec->max_len : kTextValueMaxLen;
    if (c.value.text.size() > cap)
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("value: ") + spec->name + " 长度 " +
               std::to_string(c.value.text.size()) + " 超过上限 " +
               std::to_string(cap) + " 字节");
      return false;
    }
    break;
  }

  case ValueType::kNone:
    if (c.value.type != ValueType::kNone)
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("value: ") + spec->name + " 不接受值（当前类型 " +
               ToString(c.value.type) + "）");
      return false;
    }
    break;
  }

  *out = c;
  return true;
}

bool IsPatchParam(MediaParam p)
{
  // 表里 is_action=false ⇔ 能编译成 patch（生成器保证 action=false 时 shape != none）
  const ParamSpec *s = FindMediaParam(static_cast<uint16_t>(p));
  return (s != NULL) && !s->is_action;
}

bool MediaParamToPatch(const MediaCommand &cmd, std::string *patch_json, CmdError *code,
                       std::string *err)
{
  if (code != NULL)
    *code = CmdError::kOk;
  if (err != NULL)
    err->clear();
  if (patch_json == NULL)
  {
    Fail(code, err, CmdError::kBadValue, "MediaParamToPatch: patch_json 是空指针");
    return false;
  }

  // 形状与字段名全部来自表（media.json）；本函数不认识任何具体命令
  const ParamSpec *spec = FindMediaParam(static_cast<uint16_t>(cmd.param));
  if (spec == NULL)
  {
    Fail(code, err, CmdError::kUnknownCmd,
         std::string("patch: 未知的媒体参数 0x") + ToString(cmd.param));
    return false;
  }
  if (spec->is_action)
  {
    Fail(code, err, CmdError::kRejected,
         std::string("patch: ") + spec->name +
             " 不是 patch 型命令（分发器直接调 hot_dump() / hot_save_now()）");
    return false;
  }

  // 整节点开关：最小 patch（OsdParams::ApplyPatch 支持段级 enable）
  if (spec->shape == PatchShape::kTopEnable)
  {
    Json p;
    p["enable"] = cmd.value.b;
    *patch_json = p.dump();
    return true;
  }

  // 逃生口：内容由调用方给，这里只保证"确实是 JSON 对象"（原样透出，不重排格式）
  if (spec->shape == PatchShape::kRaw)
  {
    Json raw;
    try
    {
      raw = Json::parse(cmd.value.text);
    }
    catch (const std::exception &e)
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("value: osd.patch 不是合法 JSON: ") + e.what());
      return false;
    }
    if (!raw.is_object())
    {
      Fail(code, err, CmdError::kBadValue, "value: osd.patch 顶层必须是对象");
      return false;
    }
    *patch_json = cmd.value.text;
    return true;
  }

  // 变倍：{"zoom":{"ratio":<float>}}
  // 值在线上是**百分比整数**（100 = 1.0×），到这里换成倍率浮点 —— 节点侧的配置项
  // 本来就是 `"zoom": {"ratio": 2.0}`，不必让节点再记一套"百分之"口径。
  if (spec->shape == PatchShape::kZoom)
  {
    if (spec->field == NULL)
    {
      Fail(code, err, CmdError::kBadValue,
           std::string("patch: ") + spec->name + " 的 shape=zoom 缺少 field（media.json 配错）");
      return false;
    }
    Json z;
    z[spec->field] = static_cast<double>(cmd.value.i) / 100.0;
    Json p;
    p["zoom"] = z;
    *patch_json = p.dump();
    return true;
  }

  // 元素级：{"elements":[{"select":…, <字段>: <值>}]}
  Json sel;
  std::string serr;
  if (!SelectObject(cmd.selector, &sel, &serr))
  {
    Fail(code, err, CmdError::kBadValue, serr);
    return false;
  }

  Json item;
  item["select"] = sel;
  // 键名来自表（spec->field），值来自 value 类型 —— 不写 per-command 分支
  switch (spec->value)
  {
  case ValueType::kColor:
    item[spec->field] = FormatHexColor(cmd.value.rgb);
    break;
  case ValueType::kBool:
    item[spec->field] = cmd.value.b;
    break;
  case ValueType::kInt:
    item[spec->field] = cmd.value.i;
    break;
  case ValueType::kText:
  case ValueType::kNone:
    Fail(code, err, CmdError::kRejected,
         std::string("patch: ") + spec->name + " 的 shape=element 与 value 类型不匹配");
    return false;
  }

  Json p;
  p["elements"] = Json::array();
  p["elements"].push_back(item);
  *patch_json = p.dump();
  return true;
}

// ==========================================
// 三个解码入口：线格式 → CmdMessage → 参数级校验
//
// ★ 结构上保证"参数校验只写一份"：三个入口都落到 DecodeMediaCommand。
//   新增线格式时只加一个 6 行的入口，不加任何校验逻辑。
// ==========================================

bool Decode(const JsonWire &w, MediaCommand *out, CmdError *code, std::string *err)
{
  CmdMessage msg;
  if (!cmd::Decode(w, &msg, code, err)) // 信封层（同名重载，靠第 2 个参数区分）
    return false;
  return DecodeMediaCommand(msg, out, code, err);
}

bool Decode(const HexWire &w, MediaCommand *out, CmdError *code, std::string *err)
{
  CmdMessage msg;
  if (!cmd::Decode(w, &msg, code, err))
    return false;
  return DecodeMediaCommand(msg, out, code, err);
}

bool Decode(const BinWire &w, MediaCommand *out, CmdError *code, std::string *err)
{
  CmdMessage msg;
  if (!cmd::Decode(w, &msg, code, err))
    return false;
  return DecodeMediaCommand(msg, out, code, err);
}

} // namespace cmd
} // namespace evs
