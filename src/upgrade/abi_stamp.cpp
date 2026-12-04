#include "abi_stamp.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>

#include <json.hpp>

#include "elf_abi.h"
#include "manifest.h"      // ReadFileBytes
#include "slot_manager.h"  // WriteFileAtomic
#include "upgrade_types.h" // NowMs
#include "verifier.h"      // Sha256Bytes / Sha256File

namespace evs {
namespace upgrade {
namespace {

bool IsRegularFile(const std::string &path) {
  struct stat st;
  return ::lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool IsDir(const std::string &path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// 目录下的普通文件名（不递归、不跟随链接）。目录不存在 = 空列表。
bool ListFiles(const std::string &dir, std::vector<std::string> *names,
               std::string *err) {
  names->clear();
  DIR *d = ::opendir(dir.c_str());
  if (d == nullptr) {
    if (errno == ENOENT) return true;
    if (err != nullptr)
      *err = "打开目录 " + dir + " 失败: " + std::strerror(errno);
    return false;
  }
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    if (IsRegularFile(dir + "/" + name)) names->push_back(name);
  }
  ::closedir(d);
  std::sort(names->begin(), names->end());
  return true;
}

// 递归收集 headers_dir 下 *.h / *.hpp 的相对路径（排序后哈希才稳定）
bool WalkHeaders(const std::string &root, const std::string &rel,
                 std::vector<std::string> *out, std::string *err) {
  const std::string dir = rel.empty() ? root : (root + "/" + rel);
  DIR *d = ::opendir(dir.c_str());
  if (d == nullptr) {
    if (errno == ENOENT) return true;
    if (err != nullptr)
      *err = "打开目录 " + dir + " 失败: " + std::strerror(errno);
    return false;
  }
  std::vector<std::string> subdirs;
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    const std::string child_rel = rel.empty() ? name : (rel + "/" + name);
    const std::string full = root + "/" + child_rel;
    struct stat st;
    if (::lstat(full.c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      subdirs.push_back(child_rel);
    } else if (S_ISREG(st.st_mode)) {
      const size_t dot = name.find_last_of('.');
      if (dot != std::string::npos) {
        const std::string ext = name.substr(dot);
        if (ext == ".h" || ext == ".hpp") out->push_back(child_rel);
      }
    }
  }
  ::closedir(d);
  std::sort(subdirs.begin(), subdirs.end());
  for (size_t i = 0; i < subdirs.size(); ++i) {
    if (!WalkHeaders(root, subdirs[i], out, err)) return false;
  }
  return true;
}

// 空输入也要出哈希（SHA-256("") 是确定值），不返回空串 —— 上游靠"空串=失败"
// 来区分「算不出来」和「没有头文件」。
std::string Sha256OfText(const std::string &text, const char *what,
                         std::string *err) {
  std::string hex;
  if (!Sha256Bytes(text.empty() ? nullptr : text.data(), text.size(), &hex)) {
    if (err != nullptr) *err = std::string("算 ") + what + " sha256 失败";
    return std::string();
  }
  return hex;
}

}  // namespace


bool ComputeAbiStamp(const std::string &component, const std::string &version,
                     const std::string &component_dir,
                     const std::string &headers_dir, int proto_ver,
                     AbiStamp *out, std::string *err) {
  if (out == nullptr) {
    if (err != nullptr) *err = "AbiStamp 输出指针为空";
    return false;
  }
  if (component.empty()) {
    if (err != nullptr) *err = "组件名为空，算不出 ABI 戳";
    return false;
  }

  AbiStamp s;
  s.component = component;
  s.version = version;  // 只记录，不进哈希（见 abi_stamp.h 的 AbiStamp::version）
  s.proto_ver = proto_ver < 0 ? 0 : proto_ver;

  // ---- ① 导出符号（按库名 + 符号名排序，跨机可复现）----
  std::vector<std::string> libs;
  std::string e;
  if (!ListFiles(component_dir + "/lib", &libs, &e)) {
    if (err != nullptr) *err = e;
    return false;
  }
  std::string export_text;
  for (size_t i = 0; i < libs.size(); ++i) {
    const std::string &name = libs[i];
    // 只认 .so：lib/ 下偶尔有 .a 或数据文件，那些不参与 ABI 判定
    if (name.find(".so") == std::string::npos) continue;
    ElfInfo info;
    std::string ierr;
    if (!ReadElfInfo(component_dir + "/lib/" + name, &info, &ierr)) {
      // 不是 ELF（测试里的假 .so、打包事故）：计入 non_elf，让戳如实带上这个事实
      ++s.non_elf;
      continue;
    }
    ++s.libs;
    export_text += name + ":";
    for (size_t k = 0; k < info.exports.size(); ++k) {
      if (k > 0) export_text += ",";
      export_text += info.exports[k];
    }
    export_text += "\n";
  }
  s.exports_sha256 = Sha256OfText(export_text, "导出符号", err);
  if (s.exports_sha256.empty()) return false;

  // ---- ② 公开头（结构体布局/枚举这类「符号名不变但 ABI 变了」的唯一信号）----
  std::string header_text;
  if (!headers_dir.empty() && IsDir(headers_dir)) {
    std::vector<std::string> headers;
    if (!WalkHeaders(headers_dir, std::string(), &headers, &e)) {
      if (err != nullptr) *err = e;
      return false;
    }
    std::sort(headers.begin(), headers.end());
    for (size_t i = 0; i < headers.size(); ++i) {
      std::string hex;
      std::string herr;
      if (!Sha256File(headers_dir + "/" + headers[i], &hex, &herr)) {
        if (err != nullptr) *err = "算头文件摘要失败 " + headers[i] + ": " + herr;
        return false;
      }
      header_text += headers[i] + ":" + hex + "\n";
    }
  }
  s.headers_sha256 = Sha256OfText(header_text, "公开头", err);
  if (s.headers_sha256.empty()) return false;

  // ---- ③ 合成最终戳：任何一项变了戳就变（明文里带名字，便于人看诊断信息）----
  std::string canonical;
  canonical += "component=" + s.component + "\n";
  canonical += "proto_ver=" + std::to_string(s.proto_ver) + "\n";
  canonical += "libs=" + std::to_string(s.libs) + "\n";
  canonical += "non_elf=" + std::to_string(s.non_elf) + "\n";
  canonical += "exports=" + s.exports_sha256 + "\n";
  canonical += "headers=" + s.headers_sha256 + "\n";
  s.stamp = Sha256OfText(canonical, "ABI 戳", err);
  if (s.stamp.empty()) return false;

  *out = s;
  return true;
}

std::string AbiStampFilePath(const std::string &component_dir) {
  return component_dir + "/abi.json";
}

std::string AbiStampToJson(const AbiStamp &stamp) {
  nlohmann::json j;
  j["component"] = stamp.component;
  if (!stamp.version.empty()) j["version"] = stamp.version;
  j["proto_ver"] = stamp.proto_ver;
  j["libs"] = stamp.libs;
  j["non_elf"] = stamp.non_elf;
  j["exports_sha256"] = stamp.exports_sha256;
  j["headers_sha256"] = stamp.headers_sha256;
  j["stamp"] = stamp.stamp;
  j["generated_at_ms"] = NowMs();
  j["_comment"] =
      "abi_stamp = sha256(component|proto_ver|libs|non_elf|exports|headers)；"
      "version 是组件自己的版本号、**不参与** stamp 哈希（版本号变了不等于契约变了）；"
      "由 evs_upgrade --gen-abi-stamp 生成，见 DESIGN_UPGRADE §12.3";
  return j.dump(2) + "\n";
}

bool ParseAbiStampJson(const std::string &text, AbiStamp *out, std::string *err) {
  if (out == nullptr) {
    if (err != nullptr) *err = "AbiStamp 输出指针为空";
    return false;
  }
  nlohmann::json root;
  try {
    root = nlohmann::json::parse(text);
  } catch (const std::exception &e) {
    if (err != nullptr) *err = std::string("abi.json 语法错误: ") + e.what();
    return false;
  }
  if (!root.is_object()) {
    if (err != nullptr) *err = "abi.json 根节点必须是对象";
    return false;
  }
  AbiStamp s;
  if (!root.contains("component") || !root["component"].is_string() ||
      root["component"].get<std::string>().empty()) {
    if (err != nullptr) *err = "abi.json: component 缺失或为空";
    return false;
  }
  s.component = root["component"].get<std::string>();
  if (!root.contains("stamp") || !root["stamp"].is_string()) {
    if (err != nullptr) *err = "abi.json: stamp 缺失";
    return false;
  }
  s.stamp = root["stamp"].get<std::string>();
  if (s.stamp.size() != 64) {
    if (err != nullptr) *err = "abi.json: stamp 不是 64 位十六进制";
    return false;
  }
  if (root.contains("version") && root["version"].is_string())
    s.version = root["version"].get<std::string>();
  if (root.contains("proto_ver") && root["proto_ver"].is_number_integer())
    s.proto_ver = root["proto_ver"].get<int>();
  if (root.contains("libs") && root["libs"].is_number_integer())
    s.libs = root["libs"].get<int>();
  if (root.contains("non_elf") && root["non_elf"].is_number_integer())
    s.non_elf = root["non_elf"].get<int>();
  if (root.contains("exports_sha256") && root["exports_sha256"].is_string())
    s.exports_sha256 = root["exports_sha256"].get<std::string>();
  if (root.contains("headers_sha256") && root["headers_sha256"].is_string())
    s.headers_sha256 = root["headers_sha256"].get<std::string>();
  *out = s;
  return true;
}

bool WriteAbiStampFile(const std::string &component_dir, const AbiStamp &stamp,
                       std::string *err) {
  return WriteFileAtomic(AbiStampFilePath(component_dir), AbiStampToJson(stamp),
                         err);
}

bool ReadAbiStampFile(const std::string &component_dir, AbiStamp *out,
                      std::string *err) {
  std::string text;
  if (!ReadFileBytes(AbiStampFilePath(component_dir), &text, err)) return false;
  return ParseAbiStampJson(text, out, err);
}

}  // namespace upgrade
}  // namespace evs

