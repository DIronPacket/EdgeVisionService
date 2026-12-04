#include "manifest.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include <json.hpp>

namespace evs {
namespace upgrade {
namespace {

std::string Join(const std::string &where, const char *key) {
  if (where.empty()) return std::string(key);
  return where + "." + key;
}

// 必填字符串字段。缺失 / 类型不对 / 空串一律算错，err 里带完整字段路径。
bool RequireString(const nlohmann::json &o, const char *key,
                   const std::string &where, std::string *dst, std::string *err) {
  const std::string path = Join(where, key);
  if (!o.is_object() || !o.contains(key) || !o[key].is_string() ||
      o[key].get<std::string>().empty()) {
    if (err != nullptr) *err = path + ": 缺失、不是字符串或为空";
    return false;
  }
  *dst = o[key].get<std::string>();
  return true;
}

// 选填字符串字段：缺失就保持 dst 原值
void OptionalString(const nlohmann::json &o, const char *key, std::string *dst) {
  if (o.is_object() && o.contains(key) && o[key].is_string())
    *dst = o[key].get<std::string>();
}

// 选填整数字段：缺失 / 类型不对 / 越界就保持默认值
void OptionalInt(const nlohmann::json &o, const char *key, int min_value,
                 int max_value, int *dst) {
  if (!o.is_object() || !o.contains(key) || !o[key].is_number_integer()) return;
  const int v = o[key].get<int>();
  if (v < min_value || v > max_value) return;
  *dst = v;
}

bool IsHex64(const std::string &s) {
  if (s.size() != 64) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  return true;
}

std::string ToLowerCopy(const std::string &s) {
  std::string out = s;
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
  return out;
}

// 版本号 = 3~5 段纯数字，每段 ≤ 9 位：
//   1.00.00              前 3 段 = 人工维护的语义版本（兼容性 / 防降级只看它）
//   .20261204.183211     第 4/5 段 = 构建时自动追加的日期 + 时分秒
// 为什么允许到 5 段：同一个语义版本重出包（只改配置 / 只重修某个 bug）也要能分辨
// 先后，否则设备侧 CheckManifest 里 cmp==0 会按「重复下发」拒掉，新包永远上不去。
// 为什么不再多：版本号会被拼进 releases/<ver>/ 目录名和 evs-app-<ver>-<hw>.tar.gz
// 包名，再长只会让现场排障时看花眼，没有实际收益。
bool SplitVersion(const std::string &v, std::vector<long long> *parts) {
  parts->clear();
  std::string cur;
  for (size_t i = 0; i <= v.size(); ++i) {
    if (i == v.size() || v[i] == '.') {
      if (cur.empty() || cur.size() > 9) return false;
      for (size_t k = 0; k < cur.size(); ++k) {
        if (!std::isdigit(static_cast<unsigned char>(cur[k]))) return false;
      }
      parts->push_back(std::atoll(cur.c_str()));
      cur.clear();
    } else {
      cur.push_back(v[i]);
    }
  }
  return parts->size() >= 3 && parts->size() <= 5;
}

// 路径必须是相对路径、不含 ".." 分量 —— 防止解包时被写到 payload/ 之外（§8.1）
bool IsSafeRelativePath(const std::string &path, std::string *why) {
  if (path.empty()) {
    if (why != nullptr) *why = "空路径";
    return false;
  }
  if (path[0] == '/') {
    if (why != nullptr) *why = "绝对路径";
    return false;
  }
  std::string cur;
  for (size_t i = 0; i <= path.size(); ++i) {
    if (i == path.size() || path[i] == '/') {
      if (cur == "..") {
        if (why != nullptr) *why = "含 '..' 分量";
        return false;
      }
      cur.clear();
    } else {
      cur.push_back(path[i]);
    }
  }
  return true;
}

}  // namespace

bool ReadFileBytes(const std::string &path, std::string *out, std::string *err) {
  std::ifstream ifs(path.c_str(), std::ios::in | std::ios::binary);
  if (!ifs.is_open()) {
    if (err != nullptr) *err = "打不开文件: " + path;
    return false;
  }
  std::ostringstream oss;
  oss << ifs.rdbuf();
  *out = oss.str();
  if (ifs.bad()) {
    if (err != nullptr) *err = "读文件出错: " + path;
    return false;
  }
  return true;
}

bool ParseManifest(const std::string &text, Manifest *out, ErrorCode *code,
                   std::string *err) {
  if (code != nullptr) *code = ErrorCode::kSchema;
  if (out == nullptr) {
    if (err != nullptr) *err = "Manifest 输出指针为空";
    return false;
  }

  nlohmann::json root;
  try {
    root = nlohmann::json::parse(text);
  } catch (const std::exception &e) {
    if (err != nullptr) *err = std::string("JSON 语法错误: ") + e.what();
    return false;
  }
  if (!root.is_object()) {
    if (err != nullptr) *err = "清单根节点必须是对象";
    return false;
  }

  Manifest m;
  if (!root.contains("schema") || !root["schema"].is_number_integer()) {
    if (err != nullptr) *err = "schema: 缺失或不是整数";
    return false;
  }
  m.schema = root["schema"].get<int>();
  if (m.schema != 1) {
    if (err != nullptr)
      *err = "schema=" + std::to_string(m.schema) + " 不认识（本程序只支持 1）";
    return false;
  }

  if (!RequireString(root, "version", "", &m.version, err)) return false;
  if (CompareVersion(m.version, m.version) == 2) {
    if (err != nullptr)
      *err = "version='" + m.version +
             "' 不是 3~5 段纯数字版本号（合法例：1.0.0 / 1.00.00.20261204.183211）";
    return false;
  }
  if (!RequireString(root, "git_commit", "", &m.git_commit, err)) return false;
  if (!RequireString(root, "built_at", "", &m.built_at, err)) return false;

  if (!root.contains("target") || !root["target"].is_object()) {
    if (err != nullptr) *err = "target: 缺失或不是对象";
    return false;
  }
  const nlohmann::json &target = root["target"];
  if (!RequireString(target, "hw", "target", &m.hw, err)) return false;
  if (!RequireString(target, "abi", "target", &m.abi, err)) return false;
  if (!RequireString(target, "min_from", "target", &m.min_from, err)) return false;
  if (CompareVersion(m.min_from, m.min_from) == 2) {
    if (err != nullptr)
      *err = "target.min_from='" + m.min_from +
             "' 不是 3~5 段纯数字版本号（合法例：0.0.0 / 1.00.00）";
    return false;
  }

  if (!RequireString(root, "payload_sha256", "", &m.payload_sha256, err))
    return false;
  m.payload_sha256 = ToLowerCopy(m.payload_sha256);
  if (!IsHex64(m.payload_sha256)) {
    if (err != nullptr) *err = "payload_sha256: 必须是 64 位十六进制";
    return false;
  }

  if (!root.contains("size_bytes") || !root["size_bytes"].is_number_integer() ||
      root["size_bytes"].get<long long>() <= 0) {
    if (err != nullptr) *err = "size_bytes: 缺失、不是整数或不大于 0";
    return false;
  }
  m.size_bytes = root["size_bytes"].get<long long>();

  if (root.contains("files")) {
    if (!root["files"].is_array()) {
      if (err != nullptr) *err = "files: 必须是数组";
      return false;
    }
    for (size_t i = 0; i < root["files"].size(); ++i) {
      const std::string where = "files[" + std::to_string(i) + "]";
      const nlohmann::json &item = root["files"][i];
      if (!item.is_object()) {
        if (err != nullptr) *err = where + ": 必须是对象";
        return false;
      }
      ManifestFile f;
      if (!RequireString(item, "path", where, &f.path, err)) return false;
      std::string why;
      if (!IsSafeRelativePath(f.path, &why)) {
        if (err != nullptr) *err = where + ".path='" + f.path + "': " + why;
        return false;
      }
      if (!RequireString(item, "sha256", where, &f.sha256, err)) return false;
      f.sha256 = ToLowerCopy(f.sha256);
      if (!IsHex64(f.sha256)) {
        if (err != nullptr) *err = where + ".sha256: 必须是 64 位十六进制";
        return false;
      }
      OptionalString(item, "mode", &f.mode);
      m.files.push_back(f);
    }
  }

  if (root.contains("rollback")) {
    if (!root["rollback"].is_object()) {
      if (err != nullptr) *err = "rollback: 必须是对象";
      return false;
    }
    OptionalInt(root["rollback"], "keep_versions", 1, 100, &m.keep_versions);
    OptionalInt(root["rollback"], "boot_count_max", 1, 100, &m.boot_count_max);
  }

  // ---- 单组件升级（§12.3）。缺 kind = 整包：老清单一个字节都不用改 ----
  if (root.contains("kind")) {
    if (!root["kind"].is_string()) {
      if (err != nullptr) *err = "kind: 必须是字符串（full / component）";
      return false;
    }
    m.kind = root["kind"].get<std::string>();
    if (m.kind != "full" && m.kind != "component") {
      if (err != nullptr)
        *err = "kind='" + m.kind + "' 不认识（只支持 full / component）";
      return false;
    }
  }
  if (m.kind == "component") {
    // 组件包必须自报家门：没有 component 就不知道该覆盖 releases/<ver> 下哪个子树，
    // 猜错等于把 comm 的二进制铺到 media 目录里 —— 必须当场拒。
    if (!RequireString(root, "component", "", &m.component, err)) return false;
    if (!IsSafeComponentName(m.component)) {
      if (err != nullptr)
        *err = "component='" + m.component +
               "' 非法（只允许小写字母/数字/下划线，长度 1..31）";
      return false;
    }
  } else if (root.contains("component") && root["component"].is_string()) {
    // 整包带 component 只当注释看，不参与决策（避免"整包其实是组件包"的歧义）
    m.component.clear();
  }
  OptionalInt(root, "proto_ver", 0, 1000000, &m.proto_ver);
  // 组件自己的版本号（§12.3）。只有单组件包才认：整包写它无意义（整包不是一个组件），
  // 直接丢掉，免得有人拿它去和某个组件的版本比。
  if (root.contains("component_version")) {
    if (!root["component_version"].is_string()) {
      if (err != nullptr) *err = "component_version: 必须是字符串";
      return false;
    }
    const std::string cv = root["component_version"].get<std::string>();
    if (m.kind == "component") {
      std::vector<long long> parts;
      if (!SplitVersion(cv, &parts)) {
        if (err != nullptr)
          *err = "component_version='" + cv +
                 "' 必须是 3~5 段纯数字（如 1.02.01；不带构建戳）";
        return false;
      }
      m.component_version = cv;
    }
  }
  // 缺失不拒：2026-12-04 之前打的单组件包没有这个字段，拒了等于把存量包全作废。
  // 缺失时设备侧退化为「只按整包 version 判」，行为与以前完全一致。
  if (root.contains("abi_stamp")) {
    if (!root["abi_stamp"].is_string()) {
      if (err != nullptr) *err = "abi_stamp: 必须是字符串";
      return false;
    }
    m.abi_stamp = ToLowerCopy(root["abi_stamp"].get<std::string>());
    if (!IsHex64(m.abi_stamp)) {
      if (err != nullptr) *err = "abi_stamp: 必须是 64 位十六进制";
      return false;
    }
  }
  if (root.contains("requires")) {
    if (!root["requires"].is_array()) {
      if (err != nullptr) *err = "requires: 必须是数组";
      return false;
    }
    for (size_t i = 0; i < root["requires"].size(); ++i) {
      const std::string where = "requires[" + std::to_string(i) + "]";
      const nlohmann::json &item = root["requires"][i];
      if (!item.is_object()) {
        if (err != nullptr) *err = where + ": 必须是对象";
        return false;
      }
      ManifestRequirement req;
      if (!RequireString(item, "component", where, &req.component, err))
        return false;
      if (!IsSafeComponentName(req.component)) {
        if (err != nullptr)
          *err = where + ".component='" + req.component + "' 非法";
        return false;
      }
      if (!RequireString(item, "abi_stamp", where, &req.abi_stamp, err))
        return false;
      req.abi_stamp = ToLowerCopy(req.abi_stamp);
      if (!IsHex64(req.abi_stamp)) {
        if (err != nullptr) *err = where + ".abi_stamp: 必须是 64 位十六进制";
        return false;
      }
      if (req.component == m.component) {
        if (err != nullptr)
          *err = where + ".component 指向本包自己的组件 '" + req.component +
                 "'（自己不能依赖自己的 ABI 戳，否则永远对不上）";
        return false;
      }
      m.requires.push_back(req);
    }
  }

  *out = m;
  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}

bool IsSafeComponentName(const std::string &name) {
  if (name.empty() || name.size() > 31) return false;
  for (size_t i = 0; i < name.size(); ++i) {
    const char c = name[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok) return false;
  }
  return true;
}


int CompareVersion(const std::string &a, const std::string &b) {
  std::vector<long long> va;
  std::vector<long long> vb;
  if (!SplitVersion(a, &va) || !SplitVersion(b, &vb)) return 2;
  // 两边段数可能不同（3 段的老包 vs 5 段的新包）：短的一侧按 0 补齐再逐段比。
  // 于是 1.0.0 == 1.0.0.0.0 < 1.0.0.20261204.183211 —— 老包既能装、也能被判出新旧，
  // 升级链不会因为「版本号格式换了」而断掉。
  const size_t n = va.size() > vb.size() ? va.size() : vb.size();
  for (size_t i = 0; i < n; ++i) {
    const long long x = i < va.size() ? va[i] : 0;
    const long long y = i < vb.size() ? vb[i] : 0;
    if (x > y) return 1;
    if (x < y) return -1;
  }
  return 0;
}

bool CheckManifest(const Manifest &m, const ManifestContext &ctx, ErrorCode *code,
                   std::string *err) {
  if (code != nullptr) *code = ErrorCode::kNone;

  if (!ctx.hw.empty() && m.hw != ctx.hw) {
    if (code != nullptr) *code = ErrorCode::kHw;
    if (err != nullptr)
      *err = "target.hw='" + m.hw + "'，本机是 '" + ctx.hw + "'";
    return false;
  }
  if (!ctx.abi.empty() && m.abi != ctx.abi) {
    if (code != nullptr) *code = ErrorCode::kAbi;
    if (err != nullptr)
      *err = "target.abi='" + m.abi + "'，本机是 '" + ctx.abi + "'";
    return false;
  }

  // 首装（current 为空）不参与版本比较，但仍然要过上面的硬件 / ABI 判定
  if (ctx.current_version.empty()) return true;

  if (CompareVersion(ctx.current_version, m.min_from) == 2 ||
      CompareVersion(m.version, ctx.current_version) == 2) {
    if (code != nullptr) *code = ErrorCode::kSchema;
    if (err != nullptr)
      *err = "版本号无法比较（current='" + ctx.current_version + "' min_from='" +
             m.min_from + "'）";
    return false;
  }

  // ---- 单组件：组件自身版本判定（2026-12-04）----
  // 整包 version 带构建戳，天生「总是比 current 大」，所以判不了重：什么都没改
  // 也会白下一次包、白停一次服务、白切一次链。组件版本不带戳，才回答得了
  // 「这个进程装过没有」。放在整包 cmp 判定**之前**：单组件包永远走不到下面的
  // cmp==0 分支，只有这里能给出一句准确的「media 已是 1.02.01」。
  if (m.kind == "component" && !m.component_version.empty() &&
      !ctx.installed_component_version.empty()) {
    const int ccmp =
        CompareVersion(m.component_version, ctx.installed_component_version);
    if (ccmp == 2) {
      if (code != nullptr) *code = ErrorCode::kSchema;
      if (err != nullptr)
        *err = "组件版本号无法比较（清单 '" + m.component_version +
               "' / 设备已装 '" + ctx.installed_component_version + "'）";
      return false;
    }
    if (ccmp == 0) {
      // 组件版本没变 = 重复下发。上层按幂等收尾（done / result=up-to-date），
      // 不下载、不切链 —— 这是「每个进程一个版本号」最直接的收益。
      if (code != nullptr) *code = ErrorCode::kDowngrade;
      if (err != nullptr)
        *err = "组件 '" + m.component + "' 已是 " +
               ctx.installed_component_version + "（清单 " + m.component_version +
               "，组件版本未变，不重复安装）";
      return false;
    }
    if (ccmp < 0 && !ctx.allow_downgrade) {
      if (code != nullptr) *code = ErrorCode::kDowngrade;
      if (err != nullptr)
        *err = "组件 '" + m.component + "' 清单版本 " + m.component_version +
               " 低于设备已装 " + ctx.installed_component_version +
               "（allow_downgrade=false 时拒绝组件降级）";
      return false;
    }
  }

  const int cmp = CompareVersion(m.version, ctx.current_version);
  if (cmp == 0) {
    // 同版本：调用方按「重复下发」处理（§5.5 最后一行）。这里不改成功/失败语义，
    // 只把原因说清楚，让上层能回 done / result=up-to-date。
    if (code != nullptr) *code = ErrorCode::kDowngrade;
    if (err != nullptr)
      *err = "清单版本 " + m.version + " 与当前版本相同（重复下发）";
    return false;
  }
  if (cmp < 0 && !ctx.allow_downgrade) {
    if (code != nullptr) *code = ErrorCode::kDowngrade;
    if (err != nullptr)
      *err = "清单版本 " + m.version + " 低于当前版本 " + ctx.current_version +
             "（allow_downgrade=false 时拒绝降级）";
    return false;
  }
  if (CompareVersion(ctx.current_version, m.min_from) < 0) {
    if (code != nullptr) *code = ErrorCode::kMinFrom;
    if (err != nullptr)
      *err = "当前版本 " + ctx.current_version + " 低于 target.min_from " +
             m.min_from + "（不允许跨大版本直接升）";
    return false;
  }
  return true;
}

std::string ManifestToJson(const Manifest &m) {
  nlohmann::json root;
  root["schema"] = m.schema;
  root["version"] = m.version;
  root["git_commit"] = m.git_commit;
  root["built_at"] = m.built_at;
  root["target"]["hw"] = m.hw;
  root["target"]["abi"] = m.abi;
  root["target"]["min_from"] = m.min_from;
  root["payload_sha256"] = m.payload_sha256;
  root["size_bytes"] = m.size_bytes;
  root["files"] = nlohmann::json::array();
  for (size_t i = 0; i < m.files.size(); ++i) {
    nlohmann::json f;
    f["path"] = m.files[i].path;
    f["sha256"] = m.files[i].sha256;
    if (!m.files[i].mode.empty()) f["mode"] = m.files[i].mode;
    root["files"].push_back(f);
  }
  root["rollback"]["keep_versions"] = m.keep_versions;
  root["rollback"]["boot_count_max"] = m.boot_count_max;
  if (m.kind != "full") root["kind"] = m.kind;
  if (!m.component.empty()) root["component"] = m.component;
  if (!m.component_version.empty())
    root["component_version"] = m.component_version;
  if (m.proto_ver > 0) root["proto_ver"] = m.proto_ver;
  if (!m.abi_stamp.empty()) root["abi_stamp"] = m.abi_stamp;
  if (!m.requires.empty()) {
    root["requires"] = nlohmann::json::array();
    for (size_t i = 0; i < m.requires.size(); ++i) {
      nlohmann::json r;
      r["component"] = m.requires[i].component;
      r["abi_stamp"] = m.requires[i].abi_stamp;
      root["requires"].push_back(r);
    }
  }
  return root.dump(2) + "\n";
}

}  // namespace upgrade
}  // namespace evs
