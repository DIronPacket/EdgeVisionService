#include "protocol_spec.h"

#include <cstring>
#include <set>
#include <string>

namespace evs {
namespace cmd {

namespace
{

// 不依赖 locale 的小写比较（strcasecmp 是 POSIX，Windows 上没有）
bool IEquals(const char *a, const char *b)
{
  if (a == NULL || b == NULL)
    return a == b;
  for (; *a != '\0' && *b != '\0'; ++a, ++b)
  {
    char ca = *a;
    char cb = *b;
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
  }
  return *a == '\0' && *b == '\0';
}

void Append(std::string *err, const std::string &one)
{
  if (err == NULL)
    return;
  if (!err->empty())
    *err += "；";
  *err += one;
}

const char *Hex4(uint16_t v, char *buf)
{
  static const char *kHex = "0123456789ABCDEF";
  buf[0] = '0';
  buf[1] = 'x';
  buf[2] = kHex[(v >> 12) & 0xF];
  buf[3] = kHex[(v >> 8) & 0xF];
  buf[4] = kHex[(v >> 4) & 0xF];
  buf[5] = kHex[v & 0xF];
  buf[6] = '\0';
  return buf;
}

} // namespace

const char *ToString(SelPolicy p)
{
  switch (p)
  {
  case SelPolicy::kForbidden:
    return "forbidden";
  case SelPolicy::kEmptyOk:
    return "empty_ok";
  case SelPolicy::kDefault:
    return "default";
  case SelPolicy::kRequired:
    return "required";
  }
  return "unknown";
}

const char *ToString(PatchShape s)
{
  switch (s)
  {
  case PatchShape::kNone:
    return "none";
  case PatchShape::kTopEnable:
    return "top_enable";
  case PatchShape::kElement:
    return "element";
  case PatchShape::kRaw:
    return "raw";
  case PatchShape::kZoom:
    return "zoom";
  }
  return "unknown";
}

// 命令落到哪一类节点（2026-12-09）。值只在日志 / --emit-md / 测试里出现，
// **不上 wire**：wire 上只有 action 编号，节点归属是设备内部的实现细节。
const char *ToString(NodeTarget t)
{
  switch (t)
  {
  case NodeTarget::kOsd:
    return "osd";
  case NodeTarget::kVpss:
    return "vpss";
  case NodeTarget::kRecord:
    return "record";
  }
  return "unknown";
}

bool ParseNodeTarget(const char *text, NodeTarget *out)
{
  if (text == NULL || out == NULL)
    return false;
  if (IEquals(text, "osd"))
  {
    *out = NodeTarget::kOsd;
    return true;
  }
  if (IEquals(text, "vpss"))
  {
    *out = NodeTarget::kVpss;
    return true;
  }
  if (IEquals(text, "record"))
  {
    *out = NodeTarget::kRecord;
    return true;
  }
  return false;
}

const ParamSpec *FindSpec(const ParamSpec *table, size_t count, uint16_t cmd)
{
  if (table == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i)
  {
    if (table[i].cmd == cmd)
      return &table[i];
  }
  return NULL;
}

const ParamSpec *FindSpecByName(const ParamSpec *table, size_t count, const char *name)
{
  if (table == NULL || name == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i)
  {
    if (IEquals(table[i].name, name))
      return &table[i];
  }
  return NULL;
}

bool ValidateSpecTable(const ParamSpec *table, size_t count, std::string *err)
{
  if (err != NULL)
    err->clear();
  if (table == NULL || count == 0)
  {
    Append(err, "参数表为空");
    return false;
  }

  std::set<uint16_t> ids;
  std::set<std::string> names;
  std::set<std::string> cxxs;

  for (size_t i = 0; i < count; ++i)
  {
    const ParamSpec &s = table[i];
    char hex[8];
    const std::string where = std::string("第 ") + std::to_string(i) + " 项 " +
                              (s.name != NULL ? s.name : "(name=NULL)") + " (" +
                              Hex4(s.cmd, hex) + ")";

    if (s.name == NULL || s.cxx == NULL)
    {
      Append(err, where + ": name / cxx 不能为空");
      continue;
    }
    if (s.cmd == 0)
      Append(err, where + ": 编号 0 保留（kNone），不能作为命令");
    if (!ids.insert(s.cmd).second)
      Append(err, where + ": 编号重复");
    if (!names.insert(s.name).second)
      Append(err, where + ": 助记符重复");
    if (!cxxs.insert(s.cxx).second)
      Append(err, where + ": 枚举名重复");

    if (s.value == ValueType::kInt && s.value_min > s.value_max)
      Append(err, where + ": kInt 但 value_min > value_max");
    if (s.value == ValueType::kText && s.max_len == 0)
      Append(err, where + ": kText 但没给 max_len（生成器应填 kTextValueMaxLen 的默认值）");

    if (s.sel == SelPolicy::kDefault)
    {
      if (s.sel_default == NULL || s.sel_default[0] == '\0')
        Append(err, where + ": sel=default 但没给 sel_default");
    }
    else if (s.sel_default != NULL && s.sel_default[0] != '\0')
    {
      Append(err, where + ": sel 不是 default 却给了 sel_default（会让人误判语义）");
    }

    if (s.shape == PatchShape::kElement && (s.field == NULL || s.field[0] == '\0'))
      Append(err, where + ": shape=element 但 field 为空");
    if (s.shape == PatchShape::kElement && s.sel == SelPolicy::kForbidden)
      Append(err, where + ": shape=element 但 sel=forbidden（元素级必须能寻址）");
    if (s.shape == PatchShape::kRaw && s.value != ValueType::kText)
      Append(err, where + ": shape=raw 只对 kText 有意义");
    if (s.shape == PatchShape::kTopEnable && s.value != ValueType::kBool)
      Append(err, where + ": shape=top_enable 只对 kBool 有意义");
    if (s.is_action && s.shape != PatchShape::kNone)
      Append(err, where + ": is_action=true 但 shape 不是 none");
    if (!s.is_action && s.shape == PatchShape::kNone)
      Append(err, where + ": 不是动作型却没有 patch 形状（分发器会不知道怎么落地）");
  }

  return err == NULL || err->empty();
}

// ---- 上报表（上行 report）：与参数表同构，多出来的是 topic 后缀 + QoS/retain ----

const ReportSpec *FindReport(const ReportSpec *table, size_t count, uint16_t id)
{
  if (table == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i)
  {
    if (table[i].id == id)
      return &table[i];
  }
  return NULL;
}

const ReportSpec *FindReportByName(const ReportSpec *table, size_t count, const char *name)
{
  if (table == NULL || name == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i)
  {
    if (IEquals(table[i].name, name))
      return &table[i];
  }
  return NULL;
}

const ReportSpec *FindReportBySuffix(const ReportSpec *table, size_t count, const char *suffix)
{
  if (table == NULL || suffix == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i)
  {
    if (table[i].suffix != NULL && std::strcmp(table[i].suffix, suffix) == 0)
      return &table[i];
  }
  return NULL;
}

bool ValidateReportTable(const ReportSpec *table, size_t count, std::string *err)
{
  if (err != NULL)
    err->clear();
  if (table == NULL || count == 0)
  {
    Append(err, "上报表为空");
    return false;
  }

  std::set<uint16_t> ids;
  std::set<std::string> names;
  std::set<std::string> suffixes;

  for (size_t i = 0; i < count; ++i)
  {
    const ReportSpec &s = table[i];
    char hex[8];
    const std::string where = std::string("第 ") + std::to_string(i) + " 项 " +
                              (s.name != NULL ? s.name : "(name=NULL)") + " (" +
                              Hex4(s.id, hex) + ")";

    if (s.name == NULL || s.cxx == NULL || s.suffix == NULL)
    {
      Append(err, where + ": name / cxx / suffix 不能为空");
      continue;
    }
    if (s.id == 0)
      Append(err, where + ": 编号 0 保留（kNone），不能作为上报");
    if (!ids.insert(s.id).second)
      Append(err, where + ": 编号重复");
    if (!names.insert(s.name).second)
      Append(err, where + ": 助记符重复");
    if (!suffixes.insert(s.suffix).second)
      Append(err, where + ": topic 后缀重复");

    if (s.suffix[0] == '\0')
      Append(err, where + ": suffix 为空");
    else if (std::strchr(s.suffix, '/') != NULL)
      Append(err, where + ": suffix 不能含 '/'（会让主题段数漂移）");
    if (s.qos > 2)
      Append(err, where + ": qos 只能是 0 / 1 / 2");
  }

  return err == NULL || err->empty();
}

} // namespace cmd
} // namespace evs
