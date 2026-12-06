#include "osd_params.h"

#include "frame_drawer.h" // 只用 pre::FrameDrawer::rgb_to_yuv（颜色在配置期换算一次）

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

#include <iostream>

namespace
{

// 边界常量：配置期就挡掉明显越界的数字，避免运行期拿脏数据去算指针
const size_t kMaxElements = 64;   // 单帧最多画 64 个元素（再多改配置，别堆 JSON）
const int kMaxCoord = 16384;      // 坐标上限（远大于 8K 宽度，够用又能挡住溢出写法）
const int kMaxThickness = 64;
const int kMaxPadding = 64;
const int kMaxScale = 8;
const int kMaxCrosshairSize = 4096;
const int kMaxLabels = 100;       // AI 元素最多给多少个框画标签（框本身不限）

// 取整数并做区间校验：JSON 里的数字可能是 float / string，这里只接受整数类型
bool IntField(const json &v, int &out, std::string &err, const std::string &field,
              int lo, int hi)
{
  if (!v.is_number_integer())
  {
    err = field + ": 必须是整数";
    return false;
  }
  const long long n = v.get<long long>();
  if (n < lo || n > hi)
  {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s: 取值 %lld 超出范围 [%d, %d]", field.c_str(),
                  n, lo, hi);
    err = buf;
    return false;
  }
  out = static_cast<int>(n);
  return true;
}

// 解析 "#RRGGBB" 或 [r,g,b] / [r,g,b,a]；alpha 只在该字段允许时被写出
bool ParseColor(const json &v, pre::YuvColor &out, bool allow_alpha,
                uint8_t &alpha_io, std::string &err, const std::string &field)
{
  int r = 0, g = 0, b = 0, a = -1;

  if (v.is_string())
  {
    const std::string s = v.get<std::string>();
    if (s.size() != 7 || s[0] != '#')
    {
      err = field + ": 颜色字符串必须是 \"#RRGGBB\"（当前 \"" + s + "\"）";
      return false;
    }
    unsigned int rgb = 0;
    if (std::sscanf(s.c_str(), "#%6x", &rgb) != 1)
    {
      err = field + ": 颜色字符串含非十六进制字符（当前 \"" + s + "\"）";
      return false;
    }
    r = static_cast<int>((rgb >> 16) & 0xFF);
    g = static_cast<int>((rgb >> 8) & 0xFF);
    b = static_cast<int>(rgb & 0xFF);
  }
  else if (v.is_array())
  {
    const size_t n = v.size();
    if (n != 3 && n != 4)
    {
      err = field + ": 颜色数组必须是 [r,g,b] 或 [r,g,b,a]";
      return false;
    }
    int comp[4] = {0, 0, 0, -1};
    for (size_t i = 0; i < n; ++i)
    {
      if (!v[i].is_number_integer())
      {
        err = field + ": 颜色分量必须是整数";
        return false;
      }
      const long long c = v[i].get<long long>();
      if (c < 0 || c > 255)
      {
        err = field + ": 颜色分量必须在 0~255";
        return false;
      }
      comp[i] = static_cast<int>(c);
    }
    r = comp[0];
    g = comp[1];
    b = comp[2];
    a = comp[3];
  }
  else
  {
    err = field + ": 颜色必须是 \"#RRGGBB\" 字符串或 [r,g,b] 数组";
    return false;
  }

  if (a >= 0)
  {
    if (!allow_alpha)
    {
      err = field + ": 该字段不接受颜色自带 alpha，请用单独的 \"alpha\" 字段";
      return false;
    }
    alpha_io = static_cast<uint8_t>(a);
  }

  out = pre::FrameDrawer::rgb_to_yuv(static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                                     static_cast<uint8_t>(b));
  return true;
}

// 解析 [x, y, w, h]；w/h 必须 > 0（空矩形没有意义，配置期就拒）
bool ParseRect(const json &v, pre::Rect &out, std::string &err,
               const std::string &field)
{
  if (!v.is_array() || v.size() != 4)
  {
    err = field + ": 必须是 [x, y, w, h] 四元数组";
    return false;
  }
  int val[4] = {0, 0, 0, 0};
  const char *names[4] = {"x", "y", "w", "h"};
  for (int i = 0; i < 4; ++i)
  {
    if (!IntField(v[static_cast<size_t>(i)], val[i], err,
                  field + "." + names[i], 0, kMaxCoord))
      return false;
  }
  if (val[2] <= 0 || val[3] <= 0)
  {
    err = field + ": 宽高必须 > 0（当前 " + std::to_string(val[2]) + "x" +
          std::to_string(val[3]) + "）";
    return false;
  }
  out = pre::Rect(val[0], val[1], val[2], val[3]);
  return true;
}

bool BoolField(const json &v, bool &out, std::string &err, const std::string &field)
{
  if (!v.is_boolean())
  {
    err = field + ": 必须是 true / false";
    return false;
  }
  out = v.get<bool>();
  return true;
}

bool StrField(const json &v, std::string &out, std::string &err, const std::string &field)
{
  if (!v.is_string())
  {
    err = field + ": 必须是字符串";
    return false;
  }
  out = v.get<std::string>();
  return true;
}

bool ParseAlpha(const json &v, uint8_t &out, std::string &err, const std::string &field)
{
  int a = 0;
  if (!IntField(v, a, err, field, 0, 255))
    return false;
  out = static_cast<uint8_t>(a);
  return true;
}

// 解析单个元素。字段集合由 type 决定，多余字段按「没用到」忽略（便于前后兼容）。
bool ParseElement(const json &e, size_t idx, OsdElement &out, std::string &err)
{
  const std::string base = "elements[" + std::to_string(idx) + "]";

  if (!e.is_object())
  {
    err = base + ": 必须是对象";
    return false;
  }
  if (!e.contains("type"))
  {
    err = base + ".type: 缺失（可用：text / box / crosshair / track / pip / ai）";
    return false;
  }

  std::string type;
  if (!StrField(e["type"], type, err, base + ".type"))
    return false;

  if (type == "text")
    out.type = OsdElementType::TEXT;
  else if (type == "box")
    out.type = OsdElementType::BOX;
  else if (type == "crosshair")
    out.type = OsdElementType::CROSSHAIR;
  else if (type == "track")
    out.type = OsdElementType::TRACK;
  else if (type == "pip")
    out.type = OsdElementType::PIP;
  else if (type == "ai")
    out.type = OsdElementType::AI;
  else
  {
    err = base + ".type: 未知类型 \"" + type +
          "\"（可用：text / box / crosshair / track / pip / ai）";
    return false;
  }

  // 稳定标识：显式 id 优先，否则 "<type>#<下标>"。热更按它寻址（见 README §11）。
  out.id_explicit = false;
  if (e.contains("id"))
  {
    if (!StrField(e["id"], out.id, err, base + ".id"))
      return false;
    if (out.id.empty())
    {
      err = base + ".id: 不能为空字符串（删掉该字段即用自动 id）";
      return false;
    }
    out.id_explicit = true;
  }
  else
  {
    out.id = type + "#" + std::to_string(idx);
  }

  // ---- 所有类型都认的通用字段 ----
  if (e.contains("enable") && !BoolField(e["enable"], out.enable, err, base + ".enable"))
    return false;

  if (e.contains("alpha") && !ParseAlpha(e["alpha"], out.alpha, err, base + ".alpha"))
    return false;

  if (e.contains("color") &&
      !ParseColor(e["color"], out.color, true, out.alpha, err, base + ".color"))
    return false;

  if (e.contains("thickness") &&
      !IntField(e["thickness"], out.thickness, err, base + ".thickness", 0, kMaxThickness))
    return false;

  if (e.contains("filled") && !BoolField(e["filled"], out.filled, err, base + ".filled"))
    return false;

  // ---- 按类型校验必填字段 ----
  switch (out.type)
  {
  case OsdElementType::TEXT:
  {
    if (!e.contains("text"))
    {
      err = base + ".text: text 元素必须有 text 字段";
      return false;
    }
    if (!StrField(e["text"], out.text, err, base + ".text"))
      return false;
    if (out.text.empty())
    {
      err = base + ".text: 不能为空字符串（不想显示就设 enable=false 或删掉该元素）";
      return false;
    }

    // 文本用 x / y 当左上角，宽高由字体测量得到
    int x = 0, y = 0;
    if (e.contains("x") && !IntField(e["x"], x, err, base + ".x", 0, kMaxCoord))
      return false;
    if (e.contains("y") && !IntField(e["y"], y, err, base + ".y", 0, kMaxCoord))
      return false;
    out.rect = pre::Rect(x, y, 0, 0);

    if (e.contains("scale") &&
        !IntField(e["scale"], out.scale, err, base + ".scale", 1, kMaxScale))
      return false;
    if (e.contains("padding") &&
        !IntField(e["padding"], out.padding, err, base + ".padding", 0, kMaxPadding))
      return false;
    if (e.contains("bg") && !BoolField(e["bg"], out.draw_bg, err, base + ".bg"))
      return false;
    if (e.contains("bg_color") &&
        !ParseColor(e["bg_color"], out.bg_color, true, out.bg_alpha, err,
                    base + ".bg_color"))
      return false;
    if (e.contains("bg_alpha") &&
        !ParseAlpha(e["bg_alpha"], out.bg_alpha, err, base + ".bg_alpha"))
      return false;
    break;
  }

  case OsdElementType::BOX:
  {
    if (!e.contains("rect"))
    {
      err = base + ".rect: box 元素必须有 rect";
      return false;
    }
    if (!ParseRect(e["rect"], out.rect, err, base + ".rect"))
      return false;
    if (!out.filled && out.thickness <= 0)
    {
      err = base + ".thickness: 空心框线宽必须 >= 1（实心请用 filled=true）";
      return false;
    }
    break;
  }

  case OsdElementType::CROSSHAIR:
  {
    int x = 0, y = 0;
    if (!e.contains("x"))
    {
      err = base + ".x: crosshair 元素必须有 x";
      return false;
    }
    if (!IntField(e["x"], x, err, base + ".x", 0, kMaxCoord))
      return false;
    if (!e.contains("y"))
    {
      err = base + ".y: crosshair 元素必须有 y";
      return false;
    }
    if (!IntField(e["y"], y, err, base + ".y", 0, kMaxCoord))
      return false;
    out.rect = pre::Rect(x, y, 0, 0);
    if (e.contains("size") &&
        !IntField(e["size"], out.size, err, base + ".size", 1, kMaxCrosshairSize))
      return false;
    if (out.thickness <= 0)
    {
      err = base + ".thickness: crosshair 线宽必须 >= 1";
      return false;
    }
    break;
  }

  case OsdElementType::TRACK:
  {
    if (!e.contains("rect"))
    {
      err = base + ".rect: track 元素必须有 rect";
      return false;
    }
    if (!ParseRect(e["rect"], out.rect, err, base + ".rect"))
      return false;
    if (!out.filled && out.thickness <= 0)
    {
      err = base + ".thickness: 空心目标框线宽必须 >= 1（实心请用 filled=true）";
      return false;
    }
    if (e.contains("label") && !StrField(e["label"], out.text, err, base + ".label"))
      return false;
    if (e.contains("scale") &&
        !IntField(e["scale"], out.scale, err, base + ".scale", 1, kMaxScale))
      return false;
    if (e.contains("padding") &&
        !IntField(e["padding"], out.padding, err, base + ".padding", 0, kMaxPadding))
      return false;
    if (e.contains("bg") && !BoolField(e["bg"], out.draw_bg, err, base + ".bg"))
      return false;
    if (e.contains("bg_color") &&
        !ParseColor(e["bg_color"], out.bg_color, true, out.bg_alpha, err,
                    base + ".bg_color"))
      return false;
    if (e.contains("bg_alpha") &&
        !ParseAlpha(e["bg_alpha"], out.bg_alpha, err, base + ".bg_alpha"))
      return false;
    break;
  }

  case OsdElementType::PIP:
  {
    if (!e.contains("src_rect") || !e.contains("dst_rect"))
    {
      err = base + ": pip 元素必须同时有 src_rect 与 dst_rect";
      return false;
    }
    if (!ParseRect(e["src_rect"], out.src_rect, err, base + ".src_rect"))
      return false;
    if (!ParseRect(e["dst_rect"], out.dst_rect, err, base + ".dst_rect"))
      return false;
    // 1:1 是硬约束：本节点只做搬移，不做缩放（缩放属于 vpss / RGA 缩放通路）
    if (out.src_rect.w != out.dst_rect.w || out.src_rect.h != out.dst_rect.h)
    {
      char buf[200];
      std::snprintf(buf, sizeof(buf),
                    "%s: pip 只支持 1:1 搬移（src %dx%d != dst %dx%d）",
                    base.c_str(), out.src_rect.w, out.src_rect.h, out.dst_rect.w,
                    out.dst_rect.h);
      err = buf;
      return false;
    }
    if (e.contains("border_thickness") &&
        !IntField(e["border_thickness"], out.border_thickness, err,
                  base + ".border_thickness", 0, kMaxThickness))
      return false;
    if (e.contains("border_color") &&
        !ParseColor(e["border_color"], out.border_color, true, out.alpha, err,
                    base + ".border_color"))
      return false;
    break;
  }

  case OsdElementType::AI:
  {
    // 框的位置 / 宽高来自块上 "ai" 槽位的检测结果，配置里**不写** rect：
    //   写了也忽略（多余字段按"没用到"处理，与其他类型的口径一致）。
    if (!out.filled && out.thickness <= 0)
    {
      err = base + ".thickness: ai 框线宽必须 >= 1（实心请用 filled=true）";
      return false;
    }

    // label 是**枚举**而不是任意文本：AI 元素的标签内容由检测结果生成
    //   （写 "person" 这种静态文本是 text 元素的事，别混）
    if (e.contains("label"))
    {
      std::string lm;
      if (!StrField(e["label"], lm, err, base + ".label"))
        return false;
      if (lm == "none")
        out.label_mode = 0;
      else if (lm == "cls")
        out.label_mode = 1;
      else if (lm == "cls_score")
        out.label_mode = 2;
      else if (lm == "score")
        out.label_mode = 3;
      else
      {
        err = base + ".label: 取值 \"" + lm +
              "\" 无效（可用：none / cls / cls_score / score）";
        return false;
      }
    }

    if (e.contains("max_labels") &&
        !IntField(e["max_labels"], out.max_labels, err, base + ".max_labels", 1,
                  kMaxLabels))
      return false;
    if (e.contains("scale") &&
        !IntField(e["scale"], out.scale, err, base + ".scale", 1, kMaxScale))
      return false;
    if (e.contains("padding") &&
        !IntField(e["padding"], out.padding, err, base + ".padding", 0, kMaxPadding))
      return false;
    if (e.contains("bg") && !BoolField(e["bg"], out.draw_bg, err, base + ".bg"))
      return false;
    if (e.contains("bg_color") &&
        !ParseColor(e["bg_color"], out.bg_color, true, out.bg_alpha, err,
                    base + ".bg_color"))
      return false;
    if (e.contains("bg_alpha") &&
        !ParseAlpha(e["bg_alpha"], out.bg_alpha, err, base + ".bg_alpha"))
      return false;
    break;
  }
  }

  return true;
}

} // namespace

// ==========================================
// 元素类型名（日志 / 选择器 / 自动 id 共用）
// ==========================================
const char *OsdElementTypeName(OsdElementType t)
{
  switch (t)
  {
  case OsdElementType::TEXT: return "text";
  case OsdElementType::BOX: return "box";
  case OsdElementType::CROSSHAIR: return "crosshair";
  case OsdElementType::TRACK: return "track";
  case OsdElementType::PIP: return "pip";
  case OsdElementType::AI: return "ai";
  }
  return "?";
}

// ==========================================
// 段级解析 + 校验（纯函数：不碰硬件、不起线程、不读写文件）
// ==========================================
bool ParseOsdSegment(const json &o, OsdConfig &out, std::string &err)
{
  out = OsdConfig();
  err.clear();

  if (!o.is_object())
  {
    err = "osd: 必须是对象";
    return false;
  }

  if (o.contains("enable") && !BoolField(o["enable"], out.enable, err, "enable"))
    return false;

  if (o.contains("src_slot"))
  {
    if (!StrField(o["src_slot"], out.src_slot, err, "src_slot"))
      return false;
    if (out.src_slot.empty())
    {
      err = "src_slot: 不能为空（默认 nv12）";
      return false;
    }
  }

  // ---- font ----
  if (o.contains("font"))
  {
    if (!o["font"].is_object())
    {
      err = "font: 必须是对象 { path, size, bitmap_path }";
      return false;
    }
    const json &f = o["font"];
    if (f.contains("path") && !StrField(f["path"], out.font.path, err, "font.path"))
      return false;
    if (f.contains("bitmap_path") &&
        !StrField(f["bitmap_path"], out.font.bitmap_path, err, "font.bitmap_path"))
      return false;
    if (f.contains("size") &&
        !IntField(f["size"], out.font.size, err, "font.size", 6, 256))
      return false;
  }

  // ---- engine ----
  if (o.contains("engine"))
  {
    if (!o["engine"].is_object())
    {
      err = "engine: 必须是对象 { blend, rga_pip }";
      return false;
    }
    const json &g = o["engine"];
    if (g.contains("blend"))
    {
      if (!StrField(g["blend"], out.engine.blend, err, "engine.blend"))
        return false;
      if (out.engine.blend != "auto" && out.engine.blend != "cpu" &&
          out.engine.blend != "rga")
      {
        err = "engine.blend: 只能是 \"auto\" / \"cpu\" / \"rga\"（当前 \"" +
              out.engine.blend + "\"）";
        return false;
      }
    }
    if (g.contains("rga_pip") &&
        !BoolField(g["rga_pip"], out.engine.rga_pip, err, "engine.rga_pip"))
      return false;
  }

  // ---- elements ----
  if (o.contains("elements"))
  {
    if (!o["elements"].is_array())
    {
      err = "elements: 必须是数组";
      return false;
    }
    const json &arr = o["elements"];
    if (arr.size() > kMaxElements)
    {
      err = "elements: 元素个数 " + std::to_string(arr.size()) + " 超过上限 " +
            std::to_string(kMaxElements);
      return false;
    }
    out.elements.reserve(arr.size());
    for (size_t i = 0; i < arr.size(); ++i)
    {
      OsdElement el;
      if (!ParseElement(arr[i], i, el, err))
        return false;
      out.elements.push_back(el);
    }
  }

  return true;
}

bool ParseOsdConfigString(const std::string &config_str, OsdConfig &out,
                          std::string &err)
{
  out = OsdConfig();
  err.clear();

  if (config_str.empty())
  {
    err = "配置字符串为空";
    return false;
  }

  json j;
  try
  {
    j = json::parse(config_str);
  }
  catch (const json::parse_error &e)
  {
    err = std::string("JSON 解析失败: ") + e.what();
    return false;
  }

  if (!j.is_object() || !j.contains("osd") || !j["osd"].is_object())
  {
    err = "配置中没有 osd 段（节点保持关闭）";
    return false;
  }

  return ParseOsdSegment(j["osd"], out, err);
}

// ==========================================
// 文件工具（原子写 / 整读）
// ==========================================
namespace
{

std::string DirOf(const std::string &path)
{
  const size_t p = path.find_last_of('/');
  if (p == std::string::npos)
    return std::string(".");
  if (p == 0)
    return std::string("/");
  return path.substr(0, p);
}

// rename 之后必须 fsync 目录，否则掉电时目录项可能仍是旧的（文件已换、名字没换）
bool FsyncDir(const std::string &dir, std::string &err)
{
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  if (fd < 0)
  {
    err = "打开目录失败: " + dir + "（" + std::strerror(errno) + "）";
    return false;
  }
  const bool ok = (::fsync(fd) == 0);
  const int saved = errno;
  ::close(fd);
  if (!ok)
  {
    err = "fsync 目录失败: " + dir + "（" + std::strerror(saved) + "）";
    return false;
  }
  return true;
}

} // namespace

bool ReadWholeFile(const std::string &path, std::string &out)
{
  out.clear();
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0)
    return false;

  char buf[4096];
  for (;;)
  {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n == 0)
      break;
    if (n < 0)
    {
      if (errno == EINTR)
        continue;
      ::close(fd);
      return false;
    }
    out.append(buf, static_cast<size_t>(n));
  }
  ::close(fd);
  return !out.empty();
}

bool WriteFileAtomic(const std::string &path, const std::string &data, std::string &err)
{
  err.clear();
  if (path.empty())
  {
    err = "写入路径为空";
    return false;
  }

  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0)
  {
    err = "创建临时文件失败: " + tmp + "（" + std::strerror(errno) + "）";
    return false;
  }

  size_t off = 0;
  while (off < data.size())
  {
    const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
    if (n < 0)
    {
      if (errno == EINTR)
        continue;
      err = "写临时文件失败: " + tmp + "（" + std::strerror(errno) + "）";
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    off += static_cast<size_t>(n);
  }

  if (::fsync(fd) != 0)
  {
    err = "fsync 临时文件失败: " + tmp + "（" + std::strerror(errno) + "）";
    ::close(fd);
    ::unlink(tmp.c_str());
    return false;
  }
  if (::close(fd) != 0)
  {
    err = "关闭临时文件失败: " + tmp + "（" + std::strerror(errno) + "）";
    ::unlink(tmp.c_str());
    return false;
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0)
  {
    err = "rename 失败: " + tmp + " → " + path + "（" + std::strerror(errno) + "）";
    ::unlink(tmp.c_str());
    return false;
  }
  return FsyncDir(DirOf(path), err);
}

// ==========================================
// OsdParams
// ==========================================
OsdParams::OsdParams() : raw_(json::object()) {}

std::shared_ptr<const OsdConfig> OsdParams::snapshot() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return snapshot_;
}

bool OsdParams::Load(const std::string &config_str, std::string &err)
{
  std::lock_guard<std::mutex> lock(mtx_);
  err.clear();

  // 失败一律回到「未装配」状态：宁可不画，也不能拿上一次的旧参数继续画
  raw_ = json::object();
  snapshot_.reset();
  include_file_.clear();
  include_key_.clear();
  loaded_ = false;
  dirty_ = false;

  json j;
  if (config_str.empty())
  {
    err = "配置字符串为空";
    last_error_ = err;
    return false;
  }
  try
  {
    j = json::parse(config_str);
  }
  catch (const json::parse_error &e)
  {
    err = std::string("JSON 解析失败: ") + e.what();
    last_error_ = err;
    return false;
  }

  if (!j.is_object() || !j.contains("osd") || !j["osd"].is_object())
  {
    err = "配置中没有 osd 段（节点保持关闭）";
    last_error_ = err;
    return false;
  }

  json seg = j["osd"];
  OsdConfig cfg;
  if (!ParseOsdSegment(seg, cfg, err))
  {
    last_error_ = err;
    return false;
  }

  // 回写目标（NodeConfigManager::ExpandInclude 注入；内联配置时没有这一层）
  if (seg.contains("_include_file") && seg["_include_file"].is_string())
    include_file_ = seg["_include_file"].get<std::string>();
  if (seg.contains("_include_key") && seg["_include_key"].is_string())
    include_key_ = seg["_include_key"].get<std::string>();

  raw_ = seg;
  snapshot_ = std::make_shared<const OsdConfig>(cfg);
  loaded_ = true;
  dirty_ = false;
  ++gen_;
  last_error_.clear();
  return true;
}

bool OsdParams::Commit(const json &raw_copy, std::string &err)
{
  // 调用方已持锁：这里只做「校验 → 原子替换」，失败时不动任何成员
  OsdConfig cfg;
  if (!ParseOsdSegment(raw_copy, cfg, err))
  {
    last_error_ = err;
    return false;
  }
  raw_ = raw_copy;
  snapshot_ = std::make_shared<const OsdConfig>(cfg);
  ++gen_;
  dirty_ = true;
  last_error_.clear();
  return true;
}

std::string OsdParams::ElementIdAt(const json &elements, size_t idx)
{
  if (!elements.is_array() || idx >= elements.size() || !elements[idx].is_object())
    return std::string();
  const json &e = elements[idx];
  if (e.contains("id") && e["id"].is_string())
    return e["id"].get<std::string>();
  std::string type = "?";
  if (e.contains("type") && e["type"].is_string())
    type = e["type"].get<std::string>();
  return type + "#" + std::to_string(idx);
}

bool OsdParams::FindElements(const json &sel, std::vector<size_t> &hits,
                             std::string &err) const
{
  hits.clear();
  if (!sel.is_object())
  {
    err = "select: 必须是对象（可用键：id / type / index）";
    return false;
  }
  if (!raw_.contains("elements") || !raw_["elements"].is_array())
  {
    err = "select: 当前参数里没有 elements（先热更加一个元素）";
    return false;
  }
  const json &arr = raw_["elements"];

  std::string want_id;
  std::string want_type;
  bool has_index = false;
  size_t want_index = 0;
  for (json::const_iterator it = sel.begin(); it != sel.end(); ++it)
  {
    const std::string k = it.key();
    if (k == "id")
    {
      if (!it.value().is_string())
      {
        err = "select.id: 必须是字符串";
        return false;
      }
      want_id = it.value().get<std::string>();
    }
    else if (k == "type")
    {
      if (!it.value().is_string())
      {
        err = "select.type: 必须是字符串";
        return false;
      }
      want_type = it.value().get<std::string>();
    }
    else if (k == "index")
    {
      if (!it.value().is_number_integer())
      {
        err = "select.index: 必须是整数（elements 数组下标，从 0 起）";
        return false;
      }
      const long long v = it.value().get<long long>();
      if (v < 0 || static_cast<size_t>(v) >= arr.size())
      {
        err = "select.index: 下标 " + std::to_string(v) + " 越界（当前 " +
              std::to_string(arr.size()) + " 个元素）";
        return false;
      }
      want_index = static_cast<size_t>(v);
      has_index = true;
    }
    else
    {
      err = "select: 未知键 \"" + k + "\"（可用：id / type / index）";
      return false;
    }
  }

  if (want_id.empty() && want_type.empty() && !has_index)
  {
    err = "select: 至少要给 id / type / index 之一";
    return false;
  }

  for (size_t i = 0; i < arr.size(); ++i)
  {
    if (has_index && i != want_index)
      continue;
    if (!want_type.empty())
    {
      if (!arr[i].is_object() || !arr[i].contains("type") ||
          !arr[i]["type"].is_string() || arr[i]["type"].get<std::string>() != want_type)
        continue;
    }
    if (!want_id.empty() && ElementIdAt(arr, i) != want_id)
      continue;
    hits.push_back(i);
  }

  if (hits.empty())
  {
    err = "select: 没有匹配的元素（";
    if (!want_id.empty())
      err += "id=\"" + want_id + "\" ";
    if (!want_type.empty())
      err += "type=\"" + want_type + "\" ";
    if (has_index)
      err += "index=" + std::to_string(want_index);
    err += "）";
    return false;
  }
  return true;
}

bool OsdParams::SelectorToJson(const std::string &selector, json &sel,
                               std::string &err) const
{
  sel = json::object();
  if (selector.empty())
  {
    err = "selector: 不能为空（元素 id 或类型名）";
    return false;
  }

  // ① 显式 id 优先（用户自己起的名字最明确）
  if (snapshot_)
  {
    for (size_t i = 0; i < snapshot_->elements.size(); ++i)
    {
      const OsdElement &e = snapshot_->elements[i];
      if (e.id_explicit && e.id == selector)
      {
        sel["id"] = selector;
        return true;
      }
    }
  }

  // ② 类型名（该类型可能有多条 → 批量生效，日志里会打印命中数）
  static const char *kTypes[6] = {"text",  "box", "crosshair",
                                  "track", "pip", "ai"};
  for (int i = 0; i < 6; ++i)
  {
    if (selector == kTypes[i])
    {
      sel["type"] = selector;
      return true;
    }
  }

  // ③ 自动 id（"crosshair#1" 这种）
  if (snapshot_)
  {
    for (size_t i = 0; i < snapshot_->elements.size(); ++i)
    {
      if (snapshot_->elements[i].id == selector)
      {
        sel["id"] = selector;
        return true;
      }
    }
  }

  err = "selector: \"" + selector +
        "\" 既不是元素 id（含自动 id 如 crosshair#1）也不是类型名"
        "（text / box / crosshair / track / pip / ai）";
  return false;
}

bool OsdParams::ApplyPatch(const std::string &patch_json, std::string &err)
{
  err.clear();
  json p;
  try
  {
    p = json::parse(patch_json);
  }
  catch (const json::parse_error &e)
  {
    err = std::string("patch: JSON 解析失败: ") + e.what();
    return false;
  }
  if (!p.is_object())
  {
    err = "patch: 顶层必须是对象";
    return false;
  }

  std::lock_guard<std::mutex> lock(mtx_);
  if (!loaded_)
  {
    err = "参数对象尚未装载（配置被拒或没有 osd 段），拒绝热更";
    last_error_ = err;
    return false;
  }

  json raw = raw_; // 工作副本：任何一步失败都不提交（拒绝半生效）
  std::vector<size_t> removals;

  for (json::const_iterator it = p.begin(); it != p.end(); ++it)
  {
    const std::string k = it.key();
    if (k == "enable" || k == "src_slot")
    {
      raw[k] = it.value();
    }
    else if (k == "font" || k == "engine")
    {
      if (!it.value().is_object())
      {
        err = "patch." + k + ": 必须是对象";
        last_error_ = err;
        return false;
      }
      if (!raw.contains(k) || !raw[k].is_object())
        raw[k] = json::object();
      // font / engine 都只有一层：浅合并即"给哪个字段改哪个字段"
      for (json::const_iterator f = it.value().begin(); f != it.value().end(); ++f)
        raw[k][f.key()] = f.value();
    }
    else if (k == "elements")
    {
      if (!it.value().is_array())
      {
        err = "patch.elements: 必须是数组";
        last_error_ = err;
        return false;
      }
      if (!raw.contains("elements") || !raw["elements"].is_array())
        raw["elements"] = json::array();

      const json &items = it.value();
      for (size_t i = 0; i < items.size(); ++i)
      {
        const json &item = items[i];
        const std::string where = "patch.elements[" + std::to_string(i) + "]";
        if (!item.is_object())
        {
          err = where + ": 必须是对象";
          last_error_ = err;
          return false;
        }

        // 不带 select = 追加一条新元素（合法性交给 Commit 里那套统一校验）
        if (!item.contains("select"))
        {
          json add = item;
          add.erase("remove");
          raw["elements"].push_back(add);
          continue;
        }

        bool remove = false;
        if (item.contains("remove"))
        {
          if (!item["remove"].is_boolean())
          {
            err = where + ".remove: 必须是 true / false";
            last_error_ = err;
            return false;
          }
          remove = item["remove"].get<bool>();
        }

        std::vector<size_t> hits;
        if (!FindElements(item["select"], hits, err))
        {
          err = where + ": " + err;
          last_error_ = err;
          return false;
        }

        if (remove)
        {
          for (size_t h = 0; h < hits.size(); ++h)
            removals.push_back(hits[h]);
          continue;
        }

        for (size_t h = 0; h < hits.size(); ++h)
        {
          const size_t idx = hits[h];
          for (json::const_iterator f = item.begin(); f != item.end(); ++f)
          {
            if (f.key() == "select" || f.key() == "remove")
              continue;
            raw["elements"][idx][f.key()] = f.value();
          }
        }
      }
    }
    else
    {
      err = "patch: 未知字段 \"" + k +
            "\"（可用：enable / src_slot / font / engine / elements）";
      last_error_ = err;
      return false;
    }
  }

  // 删除放最后：合并期间下标保持稳定（先删会让后面的命中下标错位）
  if (!removals.empty())
  {
    std::sort(removals.begin(), removals.end());
    removals.erase(std::unique(removals.begin(), removals.end()), removals.end());

    json after = json::array();
    for (size_t i = 0; i < raw["elements"].size(); ++i)
    {
      if (std::binary_search(removals.begin(), removals.end(), i))
        continue;
      after.push_back(raw["elements"][i]);
    }
    raw["elements"] = after;
  }

  return Commit(raw, err);
}

// ---------- 便捷封装（通信层最常用的三条）----------

bool OsdParams::SetEnabled(bool on, std::string &err)
{
  json p;
  p["enable"] = on;
  return ApplyPatch(p.dump(), err);
}

bool OsdParams::SetElementEnabled(const std::string &selector, bool on, std::string &err)
{
  json sel;
  {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!loaded_)
    {
      err = "参数对象尚未装载（配置被拒或没有 osd 段），拒绝热更";
      last_error_ = err;
      return false;
    }
    if (!SelectorToJson(selector, sel, err))
    {
      last_error_ = err;
      return false;
    }
  }

  json item;
  item["select"] = sel;
  item["enable"] = on;
  json p;
  p["elements"] = json::array();
  p["elements"].push_back(item);
  return ApplyPatch(p.dump(), err);
}

bool OsdParams::SetElementColor(const std::string &selector, const std::string &rgb,
                                std::string &err, const std::string &field)
{
  if (field != "color" && field != "bg_color" && field != "border_color")
  {
    err = "field: 只能是 color / bg_color / border_color（当前 \"" + field + "\"）";
    return false;
  }

  json sel;
  {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!loaded_)
    {
      err = "参数对象尚未装载（配置被拒或没有 osd 段），拒绝热更";
      last_error_ = err;
      return false;
    }
    if (!SelectorToJson(selector, sel, err))
    {
      last_error_ = err;
      return false;
    }
  }

  json item;
  item["select"] = sel;
  item[field] = rgb;
  json p;
  p["elements"] = json::array();
  p["elements"].push_back(item);
  return ApplyPatch(p.dump(), err);
}

// ---------- 回执 / 诊断 ----------

std::string OsdParams::Dump() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  json c = raw_;
  c.erase("_include_file");
  c.erase("_include_key");
  return c.dump(2);
}

bool OsdParams::dirty() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return dirty_;
}

std::string OsdParams::include_file() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return include_file_;
}

std::string OsdParams::include_key() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return include_key_;
}

std::string OsdParams::last_error() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return last_error_;
}

uint64_t OsdParams::generation() const
{
  std::lock_guard<std::mutex> lock(mtx_);
  return gen_;
}

// ---------- 回写（关机时把当前参数对象写回 config 里的那段 JSON）----------

bool OsdParams::Persist(std::string &err)
{
  err.clear();

  json seg;
  std::string file;
  std::string key;
  {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!dirty_)
      return true; // 没改过：一个字节都不碰（不重排格式、不动 mtime）
    if (!loaded_)
    {
      err = "参数对象未装载，无法回写";
      return false;
    }
    if (include_file_.empty())
    {
      err = "该节点的配置是内联在 node.json 里的（没有 include 外部文件），"
            "热更只在本进程内生效，无法回写";
      last_error_ = err;
      return false;
    }
    seg = raw_;
    file = include_file_;
    key = include_key_;
  }

  // 元信息不属于用户配置，写回前剔掉
  seg.erase("_include_file");
  seg.erase("_include_key");

  std::string text;
  if (!ReadWholeFile(file, text))
  {
    err = "回写失败：读不到 " + file + "（文件被删了？）";
    std::lock_guard<std::mutex> lock(mtx_);
    last_error_ = err;
    return false;
  }

  json doc;
  try
  {
    doc = json::parse(text);
  }
  catch (const json::parse_error &e)
  {
    err = "回写失败：" + file + " 已不是合法 JSON（" + e.what() + "），不动它";
    std::lock_guard<std::mutex> lock(mtx_);
    last_error_ = err;
    return false;
  }

  // 定位段：channels/<ch> → general → 整个文件
  json *slot = NULL;
  if (key.empty())
  {
    slot = &doc;
  }
  else if (key == "general")
  {
    if (!doc.contains("general") || !doc["general"].is_object())
    {
      err = "回写失败：" + file + " 里已经没有 general 段了，不动它";
      std::lock_guard<std::mutex> lock(mtx_);
      last_error_ = err;
      return false;
    }
    slot = &doc["general"];
  }
  else if (key.compare(0, 9, "channels/") == 0)
  {
    const std::string ch = key.substr(9);
    if (!doc.contains("channels") || !doc["channels"].is_object() ||
        !doc["channels"].contains(ch))
    {
      err = "回写失败：" + file + " 里已经没有 channels[\"" + ch + "\"] 段了，不动它";
      std::lock_guard<std::mutex> lock(mtx_);
      last_error_ = err;
      return false;
    }
    slot = &doc["channels"][ch];
  }
  else
  {
    err = "回写失败：不认识的 _include_key \"" + key + "\"";
    std::lock_guard<std::mutex> lock(mtx_);
    last_error_ = err;
    return false;
  }

  // 用户手写的 _comment 不能因为热更就丢：旧段有、新段没有就带过去
  if (slot->is_object() && slot->contains("_comment") && !seg.contains("_comment"))
    seg["_comment"] = (*slot)["_comment"];

  *slot = seg;

  const std::string out_text = doc.dump(2) + "\n";
  // 落盘前自检一次：能解析回来才允许覆盖（防止拼出一个坏文件把现场毁了）
  try
  {
    json check = json::parse(out_text);
    if (!check.is_object())
      throw std::runtime_error("顶层不是对象");
  }
  catch (const std::exception &e)
  {
    err = std::string("回写内容自检失败（内部错误：") + e.what() + "），不覆盖原文件";
    std::lock_guard<std::mutex> lock(mtx_);
    last_error_ = err;
    return false;
  }

  if (!WriteFileAtomic(file, out_text, err))
  {
    std::lock_guard<std::mutex> lock(mtx_);
    last_error_ = err;
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mtx_);
    dirty_ = false;
    last_error_.clear();
  }
  return true;
}

