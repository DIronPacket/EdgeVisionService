#include "cmd_protocol.h"

#include "comm_protocol.h"
#include "media_protocol.h"
#include "upgrade_protocol.h"

#include <json.hpp>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace evs {
namespace cmd {

namespace
{

// 本文件内部的 json 别名：不叫 json，避免与 pipeline 里全局的 `using json = ...` 冲突
typedef nlohmann::json Json;

std::string ToLower(const std::string &s)
{
  std::string r = s;
  for (size_t i = 0; i < r.size(); ++i)
    r[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[i])));
  return r;
}

// 统一的失败出口：只在指针非空时写（调用方可以只关心 code 或只关心 err）
void Fail(CmdError *code, std::string *err, CmdError c, const std::string &msg)
{
  if (code != NULL)
    *code = c;
  if (err != NULL)
    *err = msg;
}

// JSON 的 value → CmdValue（**不做参数级校验**，那是组件层的活）：
//   bool → kBool；整数 → kInt；"#RRGGBB"/"RRGGBB" → kColor；其余字符串 → kText；
//   [r,g,b] / [r,g,b,a] → kColor
bool JsonToValue(const Json &v, CmdValue *out, std::string *err)
{
  if (v.is_boolean())
  {
    out->type = ValueType::kBool;
    out->b = v.get<bool>();
    return true;
  }
  if (v.is_number_integer())
  {
    const long long x = v.get<long long>();
    if (x < -2147483647LL - 1 || x > 2147483647LL)
    {
      if (err != NULL)
        *err = "payload.value: 整数超出 int32 范围";
      return false;
    }
    out->type = ValueType::kInt;
    out->i = static_cast<int32_t>(x);
    return true;
  }
  if (v.is_string())
  {
    const std::string s = v.get<std::string>();
    uint8_t rgb[3];
    if (ParseHexColor(s, rgb))
    {
      out->type = ValueType::kColor;
      out->rgb[0] = rgb[0];
      out->rgb[1] = rgb[1];
      out->rgb[2] = rgb[2];
      return true;
    }
    out->type = ValueType::kText;
    out->text = s;
    return true;
  }
  if (v.is_array())
  {
    if (v.size() != 3 && v.size() != 4)
    {
      if (err != NULL)
        *err = "payload.value: 颜色数组必须是 [r,g,b] 或 [r,g,b,a]";
      return false;
    }
    uint8_t rgb[3];
    for (size_t i = 0; i < 3; ++i)
    {
      if (!v[i].is_number_integer())
      {
        if (err != NULL)
          *err = "payload.value[" + std::to_string(i) + "]: 必须是 0..255 的整数";
        return false;
      }
      const long long c = v[i].get<long long>();
      if (c < 0 || c > 255)
      {
        if (err != NULL)
          *err = "payload.value[" + std::to_string(i) + "]: 必须在 0..255（当前 " +
                 std::to_string(c) + "）";
        return false;
      }
      rgb[i] = static_cast<uint8_t>(c);
    }
    out->type = ValueType::kColor;
    out->rgb[0] = rgb[0];
    out->rgb[1] = rgb[1];
    out->rgb[2] = rgb[2];
    return true;
  }
  if (err != NULL)
    *err = "payload.value: 不支持的类型（bool / 整数 / \"#RRGGBB\" / [r,g,b] / 字符串）";
  return false;
}

} // namespace

const char *ToString(TargetProcess t)
{
  switch (t)
  {
  case TargetProcess::kMedia:
    return "media";
  case TargetProcess::kComm:
    return "comm";
  case TargetProcess::kUpgrade:
    return "upgrade";
  default:
    return "invalid";
  }
}

bool ParseTargetProcess(const char *text, TargetProcess *out)
{
  if (text == NULL || out == NULL)
    return false;
  const std::string s = ToLower(std::string(text));
  if (s == "media")
  {
    *out = TargetProcess::kMedia;
    return true;
  }
  if (s == "comm")
  {
    *out = TargetProcess::kComm;
    return true;
  }
  if (s == "upgrade")
  {
    *out = TargetProcess::kUpgrade;
    return true;
  }
  return false;
}

const char *ToString(ValueType t)
{
  switch (t)
  {
  case ValueType::kBool:
    return "bool";
  case ValueType::kInt:
    return "int";
  case ValueType::kColor:
    return "color";
  case ValueType::kText:
    return "text";
  default:
    return "none";
  }
}

const char *ToString(CmdError e)
{
  switch (e)
  {
  case CmdError::kOk:
    return "ok";
  case CmdError::kBadVersion:
    return "bad_version";
  case CmdError::kBadTarget:
    return "bad_target";
  case CmdError::kUnknownCmd:
    return "unknown_cmd";
  case CmdError::kBadValue:
    return "bad_value";
  case CmdError::kNoChannel:
    return "no_channel";
  case CmdError::kNoElement:
    return "no_element";
  case CmdError::kNotReady:
    return "not_ready";
  case CmdError::kRejected:
    return "rejected";
  default:
    return "unknown";
  }
}

TargetProcess TargetOfCmd(uint16_t cmd)
{
  const uint16_t hi = static_cast<uint16_t>(cmd >> 8);
  if (hi == 0x01)
    return TargetProcess::kMedia;
  if (hi == 0x02)
    return TargetProcess::kComm;
  if (hi == 0x03)
    return TargetProcess::kUpgrade;
  return TargetProcess::kInvalid;
}

bool ValidateEnvelope(const Envelope &hdr, CmdError *code, std::string *err)
{
  if (code != NULL)
    *code = CmdError::kOk;
  if (err != NULL)
    err->clear();

  if (hdr.version != kProtocolVersion)
  {
    Fail(code, err, CmdError::kBadVersion,
         "v: 不认识的协议版本 " + std::to_string(hdr.version) + "（本端只认 " +
             std::to_string(kProtocolVersion) + "）");
    return false;
  }
  if (hdr.component == TargetProcess::kInvalid)
  {
    Fail(code, err, CmdError::kBadTarget, "component: 未指定（media / comm / upgrade）");
    return false;
  }
  if (hdr.action == 0)
  {
    Fail(code, err, CmdError::kUnknownCmd, "action: 未指定动作编号");
    return false;
  }

  const TargetProcess owner = TargetOfCmd(hdr.action);
  char hex[8];
  std::snprintf(hex, sizeof(hex), "%04X", static_cast<unsigned>(hdr.action));
  if (owner == TargetProcess::kInvalid)
  {
    Fail(code, err, CmdError::kUnknownCmd,
         std::string("action: 0x") + hex +
             " 不属于任何组件编号段（0x01xx media / 0x02xx comm / 0x03xx upgrade）");
    return false;
  }
  if (owner != hdr.component)
  {
    Fail(code, err, CmdError::kBadTarget,
         std::string("action: 0x") + hex + " 属于 " + ToString(owner) + "，而 component=" +
             ToString(hdr.component));
    return false;
  }
  return true;
}

// ---- topic ↔ 信封头（MQTT 侧的自检，详见 cmd_protocol.h 的说明）----

const char *ToString(TopicDir d)
{
  switch (d)
  {
  case TopicDir::kCmd:
    return "cmd";
  case TopicDir::kReply:
    return "rpy"; // ★ 段名不是 "reply"：与 cmd 同为 3 字母，且与 report 一眼可辨
  case TopicDir::kReport:
    return "report";
  }
  return "unknown";
}

bool ParseTopic(const char *topic, size_t len, TargetProcess *component, TopicDir *dir,
                std::string *err)
{
  if (component != NULL)
    *component = TargetProcess::kInvalid;
  if (dir != NULL)
    *dir = TopicDir::kCmd;
  if (err != NULL)
    err->clear();
  if (topic == NULL || len == 0)
  {
    if (err != NULL)
      *err = "topic: 为空";
    return false;
  }

  // 按 '/' 切段，只留下第 3 段（组件）与第 4 段（方向）：
  //   [0]=evs [1]=v1 [2]=<component> [3]=<dir> [4..]=业务后缀（report 用）
  std::string segs[4];
  size_t seg_count = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; ++i)
  {
    if (i != len && topic[i] != '/')
      continue;
    const size_t n = i - start;
    if (n == 0)
    {
      if (err != NULL)
        *err = std::string("topic: 有空段（多余的 '/'）：") + std::string(topic, len);
      return false;
    }
    if (seg_count < 4)
      segs[seg_count].assign(topic + start, n);
    ++seg_count;
    start = i + 1;
  }

  if (seg_count < 4)
  {
    if (err != NULL)
      *err = std::string("topic: 段数不足 4（应为 <root>/<component>/cmd|rpy|report），实际 ") +
             std::to_string(seg_count) + " 段：" + std::string(topic, len);
    return false;
  }

  TargetProcess comp = TargetProcess::kInvalid;
  if (!ParseTargetProcess(segs[2].c_str(), &comp))
  {
    if (err != NULL)
      *err = "topic: 组件段不认识：" + segs[2];
    return false;
  }

  TopicDir d;
  if (segs[3] == "cmd")
    d = TopicDir::kCmd;
  else if (segs[3] == "rpy")
    d = TopicDir::kReply;
  else if (segs[3] == "report")
    d = TopicDir::kReport;
  else
  {
    // 报错列的是**段名**（wire 上的写法），不是 json 里的方向键：
    // reply 的键叫 reply、段叫 rpy，只报键的话照着写的运维会写出 /reply 这种不存在的主题。
    if (err != NULL)
      *err = "topic: 方向段只能是 cmd / rpy / report，实际：" + segs[3];
    return false;
  }

  if (component != NULL)
    *component = comp;
  if (dir != NULL)
    *dir = d;
  return true;
}

bool CheckTopicComponent(const char *topic, size_t len, TargetProcess hdr_component,
                         std::string *err)
{
  TargetProcess comp = TargetProcess::kInvalid;
  if (!ParseTopic(topic, len, &comp, NULL, err))
    return false;
  if (comp != hdr_component)
  {
    if (err != NULL)
      *err = std::string("topic: ") + std::string(topic, len) + " 的组件段是 " +
             ToString(comp) + "，而信封头 component=" + ToString(hdr_component);
    return false;
  }
  return true;
}

bool ParseHexColor(const std::string &text, uint8_t rgb[3])
{
  if (rgb == NULL)
    return false;
  size_t i = 0;
  if (!text.empty() && text[0] == '#')
    i = 1;
  if (text.size() < i || (text.size() - i) != 6)
    return false;

  unsigned int value = 0;
  for (; i < text.size(); ++i)
  {
    const char c = text[i];
    int d = 0;
    if (c >= '0' && c <= '9')
      d = c - '0';
    else if (c >= 'a' && c <= 'f')
      d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      d = c - 'A' + 10;
    else
      return false;
    value = (value << 4) | static_cast<unsigned int>(d);
  }
  rgb[0] = static_cast<uint8_t>((value >> 16) & 0xFF);
  rgb[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
  rgb[2] = static_cast<uint8_t>(value & 0xFF);
  return true;
}

std::string FormatHexColor(const uint8_t rgb[3])
{
  if (rgb == NULL)
    return std::string();
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<unsigned>(rgb[0]),
                static_cast<unsigned>(rgb[1]), static_cast<unsigned>(rgb[2]));
  return std::string(buf);
}

// ==========================================
// 线格式入口 ①：JSON（MQTT payload）
// ==========================================

bool Decode(const JsonWire &wire, CmdMessage *out, CmdError *code, std::string *err)
{
  // 函数体沿用原来对 payload 的写法（只改入口签名，不改任何字段校验逻辑）
  const std::string &payload = wire.text;

  // 整包预算：先卡总量（否则一个 1 MiB 的 payload 会一路被拷进 std::string 再拼错误串）
  if (payload.size() > kMaxPayloadBytes)
  {
    Fail(code, err, CmdError::kBadValue,
         "payload: " + std::to_string(payload.size()) + " 字节，超过整包预算 " +
             std::to_string(kMaxPayloadBytes) + "（该走引用式载荷 / 共享内存）");
    return false;
  }

  if (code != NULL)
    *code = CmdError::kOk;
  if (err != NULL)
    err->clear();
  if (out == NULL)
  {
    Fail(code, err, CmdError::kBadValue, "DecodeJson: out 是空指针");
    return false;
  }

  Json j;
  try
  {
    j = Json::parse(payload);
  }
  catch (const std::exception &e)
  {
    Fail(code, err, CmdError::kBadValue,
         std::string("payload: JSON 解析失败: ") + e.what());
    return false;
  }
  if (!j.is_object())
  {
    Fail(code, err, CmdError::kBadValue, "payload: 顶层必须是对象");
    return false;
  }

  CmdMessage msg;

  // ---- v（必填，且必须等于本端版本）----
  if (!j.contains("v") || !j["v"].is_number_integer())
  {
    Fail(code, err, CmdError::kBadVersion,
         "payload.v: 缺少或不是整数（当前协议版本 " +
             std::to_string(kProtocolVersion) + "）");
    return false;
  }
  const long long ver = j["v"].get<long long>();
  if (ver != static_cast<long long>(kProtocolVersion))
  {
    Fail(code, err, CmdError::kBadVersion,
         "payload.v: 不认识的协议版本 " + std::to_string(ver) + "（本端只认 " +
             std::to_string(kProtocolVersion) + "）");
    return false;
  }
  msg.hdr.version = static_cast<uint8_t>(ver);

  // ---- component（必填；原 target，语义不变，只改名）----
  if (!j.contains("component") || !j["component"].is_string())
  {
    Fail(code, err, CmdError::kBadTarget,
         "payload.component: 缺少或不是字符串（media / comm / upgrade）");
    return false;
  }
  const std::string component_text = j["component"].get<std::string>();
  if (!ParseTargetProcess(component_text.c_str(), &msg.hdr.component))
  {
    Fail(code, err, CmdError::kBadTarget,
         "payload.component: 取值非法 '" + component_text +
             "'（可选 media / comm / upgrade）");
    return false;
  }

  // ---- action（必填；数字编号 或 助记符）----
  // 两种写法都落到同一个 uint16_t：线格式（尤其二进制 TLV）只认编号。
  if (!j.contains("action"))
  {
    Fail(code, err, CmdError::kUnknownCmd,
         "payload.action: 缺少（数字编号或助记符，如 \"osd.crosshair.size\"）");
    return false;
  }
  const Json &ja = j["action"];
  if (ja.is_number_integer())
  {
    const long long av = ja.get<long long>();
    if (av <= 0 || av > 0xFFFF)
    {
      Fail(code, err, CmdError::kBadValue,
           "payload.action: 编号必须在 1..65535（当前 " + std::to_string(av) + "）");
      return false;
    }
    msg.hdr.action = static_cast<uint16_t>(av);
  }
  else if (ja.is_string())
  {
    const std::string name = ja.get<std::string>();
    if (!ResolveCmdName(name, &msg.hdr.action))
    {
      Fail(code, err, CmdError::kUnknownCmd,
           "payload.action: 未知的助记符 \"" + name +
               "\"（见 src/comm/protocol/*_protocol.h 的枚举）");
      return false;
    }
  }
  else
  {
    Fail(code, err, CmdError::kUnknownCmd,
         "payload.action: 必须是整数编号或字符串助记符");
    return false;
  }

  // ---- seq（可选，**头字段**：回执原样带回，不属于业务内容）----
  if (j.contains("seq"))
  {
    if (!j["seq"].is_number_integer())
    {
      Fail(code, err, CmdError::kBadValue, "payload.seq: 必须是整数");
      return false;
    }
    const long long sq = j["seq"].get<long long>();
    if (sq < 0 || sq > 4294967295LL)
    {
      Fail(code, err, CmdError::kBadValue, "payload.seq: 必须在 0..4294967295");
      return false;
    }
    msg.hdr.seq = static_cast<uint32_t>(sq);
  }

  // ---- msg（体；缺省 = 全缺省体，等价于"这条命令只带头"）----
  // 这是本次改结构的唯一实质变化：头（v/component/action/seq）走路由，
  // 体（channel/selector/value）走业务。以后要在头上加 ts/src/msg_id 时，
  // 直接加在顶层即可，**不需要动 msg 里的任何字段**。
  const Json *body = &j;
  const Json::const_iterator body_it = j.find("msg");
  if (body_it != j.end())
  {
    if (!body_it->is_object())
    {
      Fail(code, err, CmdError::kBadValue, "payload.msg: 必须是对象");
      return false;
    }
    body = &(*body_it);
  }

  // ---- channel（可选；缺省 = 所有通道）----
  msg.body.channel = kChannelAll;
  if (body->contains("channel"))
  {
    const Json &jch = (*body)["channel"];
    if (jch.is_string() && ToLower(jch.get<std::string>()) == "all")
      msg.body.channel = kChannelAll;
    else if (jch.is_number_integer())
    {
      const long long ch = jch.get<long long>();
      if (ch < 0 || ch > 0xFFFF)
      {
        Fail(code, err, CmdError::kBadValue,
             "payload.msg.channel: 必须在 0..65535（65535 = 所有通道，当前 " +
                 std::to_string(ch) + "）");
        return false;
      }
      msg.body.channel = static_cast<uint16_t>(ch);
    }
    else
    {
      Fail(code, err, CmdError::kBadValue,
           "payload.msg.channel: 必须是整数或字符串 \"all\"");
      return false;
    }
  }

  // ---- selector（可选，类型由组件自己校验；长度上限也在组件层）----
  if (body->contains("selector"))
  {
    if (!(*body)["selector"].is_string())
    {
      Fail(code, err, CmdError::kBadValue, "payload.msg.selector: 必须是字符串");
      return false;
    }
    msg.body.selector = (*body)["selector"].get<std::string>();
  }

  // ---- value（可选：动作型命令没有值，由组件层判断 kNone 是否合法）----
  if (body->contains("value"))
  {
    std::string verr;
    if (!JsonToValue((*body)["value"], &msg.body.value, &verr))
    {
      Fail(code, err, CmdError::kBadValue, verr);
      return false;
    }
  }

  // 信封自检：v / component / action 段一致性（只校验头，与体无关）
  if (!ValidateEnvelope(msg.hdr, code, err))
    return false;

  *out = msg;
  return true;
}

std::string EncodeJson(const CmdMessage &msg)
{
  Json j;
  // ---- 头 ----
  j["v"] = msg.hdr.version;
  j["component"] = ToString(msg.hdr.component);
  // 只编码编号（助记符用 ActionName(hdr.component, hdr.action) 另取）：
  // 保证 EncodeJson 的输出与二进制线格式**语义同构**，不会出现"JSON 给名字、
  // 二进制给编号"这种两套口径。
  j["action"] = msg.hdr.action;
  if (msg.hdr.seq != 0)
    j["seq"] = msg.hdr.seq;

  // ---- 体 ----
  Json b;
  b["channel"] = msg.body.channel;
  if (!msg.body.selector.empty())
    b["selector"] = msg.body.selector;

  switch (msg.body.value.type)
  {
  case ValueType::kBool:
    b["value"] = msg.body.value.b;
    break;
  case ValueType::kInt:
    b["value"] = msg.body.value.i;
    break;
  case ValueType::kColor:
    b["value"] = FormatHexColor(msg.body.value.rgb);
    break;
  case ValueType::kText:
    b["value"] = msg.body.value.text;
    break;
  default:
    break; // kNone：不写 value
  }
  j["msg"] = b;
  return j.dump();
}

std::string EncodeResultJson(const CmdResult &res)
{
  Json j;
  // ---- 头（component/action/seq 原样回带，云端靠 seq 关联请求）----
  j["v"] = res.hdr.version;
  j["component"] = ToString(res.hdr.component);
  j["action"] = res.hdr.action;
  if (res.hdr.seq != 0)
    j["seq"] = res.hdr.seq;

  // ---- 体 ----
  Json b;
  b["channel"] = res.body.channel;
  b["ok"] = (res.body.code == CmdError::kOk);
  b["code"] = ToString(res.body.code);
  if (!res.body.err.empty())
    b["err"] = res.body.err;
  if (res.body.gen != 0)
    b["gen"] = res.body.gen;
  b["dirty"] = res.body.dirty;
  j["msg"] = b;
  return j.dump();
}

bool ResolveCmdName(const std::string &name, uint16_t *action_out)
{
  if (action_out == NULL)
    return false;

  MediaParam mp = MediaParam::kNone;
  if (ParseMediaParam(name.c_str(), &mp) && mp != MediaParam::kNone)
  {
    *action_out = static_cast<uint16_t>(mp);
    return true;
  }
  CommParam cp = CommParam::kNone;
  if (ParseCommParam(name.c_str(), &cp) && cp != CommParam::kNone)
  {
    *action_out = static_cast<uint16_t>(cp);
    return true;
  }
  UpgradeParam up = UpgradeParam::kNone;
  if (ParseUpgradeParam(name.c_str(), &up) && up != UpgradeParam::kNone)
  {
    *action_out = static_cast<uint16_t>(up);
    return true;
  }
  return false;
}

// ==========================================
// 编号 → 人名：按组件选表（口径见 cmd_protocol.h 的 ActionInfo 注释）
// ==========================================

namespace
{

// 组件 → 参数表。用 switch 而不是静态注册表数组，两个原因：
//   ① kMediaSpecsCount 是 extern const（非常量表达式），无法初始化静态数组；
//   ② 加新组件时 -Wswitch 会提醒补 case，比数组漏填一行更安全。
// comm / upgrade 目前是**空骨架**（没有 ParamSpec 表，见 comm_protocol.h 头注释），
// 它们落地表驱动那天在这里补两行 case 即可，ResolveAction 本身不用改。
bool SpecsOf(TargetProcess component, const ParamSpec **specs, size_t *count)
{
  switch (component)
  {
  case TargetProcess::kMedia:
    *specs = kMediaSpecs;
    *count = kMediaSpecsCount;
    return true;
  case TargetProcess::kComm:
  case TargetProcess::kUpgrade:
  case TargetProcess::kInvalid:
    break;
  }
  return false;
}

} // namespace

bool ResolveAction(TargetProcess component, uint16_t action, ActionInfo *out)
{
  if (out == NULL || action == 0)
    return false;

  // 段自检：编号落在别家段里 → 不是这条（与 ValidateEnvelope 同一口径，
  // 所以这里查不到的编号，ValidateEnvelope 一定也判为 component 错配）。
  if (TargetOfCmd(action) != component)
    return false;

  const ParamSpec *specs = NULL;
  size_t count = 0;
  if (!SpecsOf(component, &specs, &count) || specs == NULL)
    return false;

  const ParamSpec *spec = FindSpec(specs, count, action);
  if (spec == NULL)
    return false;

  out->component = component;
  out->action = action;
  out->name = spec->name;         // "osd.crosshair.size"（助记符）
  out->cxx_name = spec->cxx;      // "kCrosshairSize"（枚举名）
  return true;
}

const char *ActionName(TargetProcess component, uint16_t action)
{
  ActionInfo info;
  return ResolveAction(component, action, &info) ? info.name : "unknown";
}

bool ResolveCmdId(uint16_t action, std::string *name_out)
{
  if (name_out == NULL)
    return false;
  ActionInfo info;
  if (!ResolveAction(TargetOfCmd(action), action, &info))
    return false;
  *name_out = info.name;
  return true;
}

// ==========================================
// 线格式入口 ②：二进制（UDP / TLV）与 ③：十六进制输入法
//
// payload 布局（与 JSON 字段一一对应，不另立语义）：
//
//   [0]     component u8    1=media 2=comm 3=upgrade
//   [1..2]  action    u16   LE（编号，含组件段；与 JSON 的 action 同值）
//   [3..4]  channel   u16   LE（0xFFFF = 所有通道）
//   [5..]   TLV 区（可空）：tag u8 + len u16 LE + value
//
//   tag 0x10 selector  UTF-8 原始字节（不带 NUL）
//   tag 0x20 value.bool   len=1（0x00 / 0x01）
//   tag 0x21 value.int32  len=4（小端）
//   tag 0x22 value.color  len=3（R,G,B）
//   tag 0x23 value.text   len=N（UTF-8）
//   tag 0x24 value.none   len=0（动作型命令）
//   其余 tag              保留：**跳过**（等价于 JSON 忽略未知字段，向前兼容）
//
// ★ 三条纪律：
//   1. 不做 memcpy(结构体)，逐字节读小端（padding / 对齐 / 大小端三重坑）。
//   2. 每个字段都做边界检查（C 系协议的头号漏洞来源）。
//   3. 同一 tag 出现两次 → 拒绝（后写覆盖前写会造成"同一条命令两种解释"）。
// ==========================================

namespace
{

const size_t kBinPrefixLen = 5;

const uint8_t kTagSelector = 0x10;
const uint8_t kTagBool = 0x20;
const uint8_t kTagInt = 0x21;
const uint8_t kTagColor = 0x22;
const uint8_t kTagText = 0x23;
const uint8_t kTagNone = 0x24;

class BinReader
{
public:
  BinReader(const uint8_t *p, size_t n) : p_(p), n_(n), off_(0) {}

  bool HasMore() const { return off_ < n_; }
  size_t offset() const { return off_; }

  bool U8(uint8_t *v)
  {
    if (off_ + 1 > n_)
      return false;
    *v = p_[off_++];
    return true;
  }

  bool U16(uint16_t *v)
  {
    if (off_ + 2 > n_)
      return false;
    *v = static_cast<uint16_t>(p_[off_] | (p_[off_ + 1] << 8));
    off_ += 2;
    return true;
  }

  // 读一个 TLV。返回 false = 结构截断（长度越界）；正常读完由 HasMore() 判断。
  bool Tlv(uint8_t *tag, const uint8_t **val, uint16_t *len)
  {
    if (off_ + 3 > n_)
      return false;
    const uint8_t t = p_[off_];
    const uint16_t l = static_cast<uint16_t>(p_[off_ + 1] | (p_[off_ + 2] << 8));
    if (off_ + 3 + static_cast<size_t>(l) > n_) // ★ 安全的全部就在这一行
      return false;
    *tag = t;
    *val = p_ + off_ + 3;
    *len = l;
    off_ += 3 + static_cast<size_t>(l);
    return true;
  }

private:
  const uint8_t *p_;
  size_t n_;
  size_t off_;
};

int HexDigit(char c)
{
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// "01 05 00 00" / "0x0105" / "01:05" → 原始字节。
// 允许空格 / 制表 / 换行 / ':' / '-' 作分隔；开头允许一个 0x / 0X。
bool HexToBytes(const std::string &hex, std::string *out, std::string *why)
{
  out->clear();
  size_t i = 0;
  if (hex.size() >= 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X'))
    i = 2;
  int hi = -1;
  for (; i < hex.size(); ++i)
  {
    const char c = hex[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ':' || c == '-')
      continue;
    const int d = HexDigit(c);
    if (d < 0)
    {
      if (why != NULL)
        *why = std::string("第 ") + std::to_string(i) + " 个字符 '" + c + "' 不是十六进制数字";
      return false;
    }
    if (hi < 0)
    {
      hi = d;
    }
    else
    {
      out->push_back(static_cast<char>((hi << 4) | d));
      hi = -1;
    }
  }
  if (hi >= 0)
  {
    if (why != NULL)
      *why = "十六进制位数是奇数（少半个字节）";
    return false;
  }
  return true;
}

} // namespace

bool Decode(const BinWire &w, CmdMessage *out, CmdError *code, std::string *err)
{
  if (code != NULL)
    *code = CmdError::kOk;
  if (err != NULL)
    err->clear();
  if (out == NULL)
  {
    Fail(code, err, CmdError::kBadValue, "Decode: out 是空指针");
    return false;
  }
  if (w.data == NULL || w.size == 0)
  {
    Fail(code, err, CmdError::kBadValue, "payload: 空（二进制至少要 5 字节前缀）");
    return false;
  }
  if (w.size > kMaxBinaryMessageBytes)
  {
    Fail(code, err, CmdError::kBadValue,
         "payload: " + std::to_string(w.size) + " 字节，超过二进制单消息上限 " +
             std::to_string(kMaxBinaryMessageBytes) + "（该换共享内存 / 引用式载荷）");
    return false;
  }
  if (w.size < kBinPrefixLen)
  {
    Fail(code, err, CmdError::kBadValue,
         "payload: 只有 " + std::to_string(w.size) +
             " 字节，至少要 5 字节（component + action + channel）");
    return false;
  }

  // 前 5 字节 = 头（component u8 + action u16）+ 体的 channel u16。
  // ★ action 在这里就是 2 字节编号 —— 这正是「编号而非字符串」的直接收益：
  //   JSON 侧写助记符只是输入便利，UDP 侧不需要携带/传输任何名字表。
  BinReader r(w.data, w.size);
  uint8_t component = 0;
  uint16_t action = 0;
  uint16_t channel = 0;
  if (!r.U8(&component) || !r.U16(&action) || !r.U16(&channel))
  {
    Fail(code, err, CmdError::kBadValue, "payload: 前缀被截断");
    return false;
  }

  CmdMessage msg;
  // 二进制没有 v 字段：版本由 UDP 帧头的 ver 保证（DESIGN_IPC §6.1），
  // 这里直接置本端版本，让 ValidateEnvelope 与 JSON 入口走完全同一份检查。
  msg.hdr.version = kProtocolVersion;
  msg.hdr.component = static_cast<TargetProcess>(component);
  msg.hdr.action = action;
  msg.body.channel = channel;
  msg.body.value.type = ValueType::kNone;

  bool seen_selector = false;
  bool seen_value = false;
  while (r.HasMore())
  {
    uint8_t tag = 0;
    const uint8_t *val = NULL;
    uint16_t len = 0;
    if (!r.Tlv(&tag, &val, &len))
    {
      Fail(code, err, CmdError::kBadValue,
           "payload: TLV 在偏移 " + std::to_string(r.offset()) + " 处被截断（len 越界）");
      return false;
    }

    switch (tag)
    {
    case kTagSelector:
      if (seen_selector)
      {
        Fail(code, err, CmdError::kBadValue, "selector: 在二进制 payload 里出现了两次");
        return false;
      }
      seen_selector = true;
      msg.body.selector.assign(reinterpret_cast<const char *>(val), len);
      break;

    case kTagBool:
    case kTagInt:
    case kTagColor:
    case kTagText:
    case kTagNone:
      if (seen_value)
      {
        Fail(code, err, CmdError::kBadValue, "value: 在二进制 payload 里出现了两次（tag 互斥）");
        return false;
      }
      seen_value = true;
      if (tag == kTagBool)
      {
        if (len != 1)
        {
          Fail(code, err, CmdError::kBadValue, "value: bool 的 len 必须是 1");
          return false;
        }
        msg.body.value.type = ValueType::kBool;
        msg.body.value.b = (val[0] != 0);
      }
      else if (tag == kTagInt)
      {
        if (len != 4)
        {
          Fail(code, err, CmdError::kBadValue, "value: int32 的 len 必须是 4");
          return false;
        }
        const uint32_t raw = static_cast<uint32_t>(val[0]) |
                             (static_cast<uint32_t>(val[1]) << 8) |
                             (static_cast<uint32_t>(val[2]) << 16) |
                             (static_cast<uint32_t>(val[3]) << 24);
        msg.body.value.type = ValueType::kInt;
        msg.body.value.i = static_cast<int32_t>(raw);
      }
      else if (tag == kTagColor)
      {
        if (len != 3)
        {
          Fail(code, err, CmdError::kBadValue, "value: color 的 len 必须是 3（R,G,B）");
          return false;
        }
        msg.body.value.type = ValueType::kColor;
        msg.body.value.rgb[0] = val[0];
        msg.body.value.rgb[1] = val[1];
        msg.body.value.rgb[2] = val[2];
      }
      else if (tag == kTagText)
      {
        msg.body.value.type = ValueType::kText;
        msg.body.value.text.assign(reinterpret_cast<const char *>(val), len);
      }
      else // kTagNone
      {
        if (len != 0)
        {
          Fail(code, err, CmdError::kBadValue, "value: none 的 len 必须是 0");
          return false;
        }
        msg.body.value.type = ValueType::kNone;
      }
      break;

    default:
      // 未知 tag：按 len 跳过（= JSON 忽略未知字段，向前兼容的落点）
      break;
    }
  }

  // 信封自检与 JSON 入口完全同一份（version / target / cmd 段一致性）
  if (!ValidateEnvelope(msg.hdr, code, err))
    return false;

  *out = msg;
  return true;
}

bool Decode(const HexWire &w, CmdMessage *out, CmdError *code, std::string *err)
{
  std::string bytes;
  std::string why;
  if (!HexToBytes(w.hex, &bytes, &why))
  {
    Fail(code, err, CmdError::kBadValue, "payload: 十六进制不合法（" + why + "）");
    return false;
  }
  BinWire bin;
  bin.data = reinterpret_cast<const uint8_t *>(bytes.data());
  bin.size = bytes.size();
  return Decode(bin, out, code, err);
}

bool DecodeJson(const std::string &payload, CmdMessage *out, CmdError *code,
                std::string *err)
{
  JsonWire wire;
  wire.text = payload;
  return Decode(wire, out, code, err);
}

} // namespace cmd

} // namespace evs
