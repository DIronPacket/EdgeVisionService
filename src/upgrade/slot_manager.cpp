#include "slot_manager.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

#include <json.hpp>

#include "abi_stamp.h"       // AbiStamp / ReadAbiStampFile（M3 ABI 门禁）
#include "elf_abi.h"         // ElfInfo（M3 依赖闭包；自己读 ELF，不依赖 binutils）
#include "manifest.h"        // CompareVersion / ManifestFile
#include "proc_util.h"       // RunProcess（tar 子进程）
#include "service_control.h" // ServiceController（systemctl）
#include "verifier.h"        // Sha256File / HexEqual

namespace evs {
namespace upgrade {
namespace {

// 把一个文件/目录 fsync 到盘：**这步最容易被省**，只 fsync 文件不 fsync 目录，
// 掉电后目录项仍可能丢，rename 等于没做（§6.3）。
void FsyncDirOf(const std::string &path) {
  const int fd = ::open(DirName(path).c_str(), O_RDONLY | O_DIRECTORY);
  if (fd < 0) return;
  ::fsync(fd);
  ::close(fd);
}

bool WriteAll(int fd, const char *data, size_t size, std::string *err) {
  size_t written = 0;
  while (written < size) {
    const ssize_t n = ::write(fd, data + written, size - written);
    if (n < 0) {
      if (errno == EINTR) continue;
      if (err != nullptr)
        *err = std::string("write 失败: ") + std::strerror(errno);
      return false;
    }
    written += static_cast<size_t>(n);
  }
  return true;
}

// 读 current/previous 指向的版本名。指针不存在不算错误（首装就是这种状态）。
bool ReadLinkVersion(const std::string &link_path, std::string *version,
                     std::string *err) {
  if (version == nullptr) return false;
  version->clear();
  char buf[512];
  const ssize_t n = ::readlink(link_path.c_str(), buf, sizeof(buf) - 1);
  if (n < 0) {
    if (errno == ENOENT) return true;
    if (err != nullptr)
      *err = "读符号链接 " + link_path + " 失败: " + std::strerror(errno);
    return false;
  }
  buf[n] = '\0';
  const std::string target(buf);
  const size_t pos = target.find_last_of('/');
  *version = (pos == std::string::npos) ? target : target.substr(pos + 1);
  return true;
}

// fsync 一个目录本身（不是它的父目录）：解包后新增的目录项必须落盘
bool FsyncPath(const std::string &path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY);
  if (fd < 0) return false;
  const bool ok = (::fsync(fd) == 0);
  ::close(fd);
  return ok;
}

// manifest 里的 mode 是八进制文本（"0755"）。解析失败返回 false，
// 调用方必须当作清单错误处理 —— 默认 0644 会把可执行文件装成不可执行。
bool ParseModeText(const std::string &text, mode_t *out) {
  if (out == nullptr || text.empty()) return false;
  char *endp = nullptr;
  const long v = std::strtol(text.c_str(), &endp, 8);
  if (endp == text.c_str() || *endp != '\0' || v < 0 || v > 07777) return false;
  *out = static_cast<mode_t>(v);
  return true;
}

// 递归遍历 root 下的普通文件（rel 为相对 root 的路径）。
// **不跟随符号链接**：遇到链接/设备/管道直接报错 —— 包里出现这些东西本身就是
// 攻击特征或打包事故，逐文件校验也没法覆盖它们。
bool WalkRegularFiles(const std::string &root, const std::string &rel,
                      std::vector<std::string> *files,
                      std::vector<std::string> *dirs, std::string *err) {
  const std::string dir = rel.empty() ? root : (root + "/" + rel);
  DIR *d = ::opendir(dir.c_str());
  if (d == nullptr) {
    if (err != nullptr)
      *err = "打开目录 " + dir + " 失败: " + std::strerror(errno);
    return false;
  }
  if (dirs != nullptr) dirs->push_back(rel);
  std::vector<std::string> subdirs;
  bool ok = true;
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    const std::string child_rel = rel.empty() ? name : (rel + "/" + name);
    const std::string full = root + "/" + child_rel;
    struct stat st;
    if (::lstat(full.c_str(), &st) != 0) {
      if (err != nullptr)
        *err = "lstat " + full + " 失败: " + std::strerror(errno);
      ok = false;
      break;
    }
    if (S_ISDIR(st.st_mode)) {
      subdirs.push_back(child_rel);
    } else if (S_ISREG(st.st_mode)) {
      if (files != nullptr) files->push_back(child_rel);
    } else {
      if (err != nullptr)
        *err = "解包目录里出现非普通文件（符号链接/设备/管道）：" + child_rel +
               " —— 拒绝继续（打包事故或路径穿越攻击）";
      ok = false;
      break;
    }
  }
  ::closedir(d);
  if (!ok) return false;
  for (size_t i = 0; i < subdirs.size(); ++i) {
    if (!WalkRegularFiles(root, subdirs[i], files, dirs, err)) return false;
  }
  return true;
}

}  // namespace

std::string DirName(const std::string &path) {
  if (path.empty()) return std::string(".");
  std::string p = path;
  while (p.size() > 1 && p[p.size() - 1] == '/') p.erase(p.size() - 1);
  const size_t pos = p.find_last_of('/');
  if (pos == std::string::npos) return std::string(".");
  if (pos == 0) return std::string("/");
  return p.substr(0, pos);
}

bool MakeDirs(const std::string &path, std::string *err) {
  if (path.empty()) {
    if (err != nullptr) *err = "目录路径为空";
    return false;
  }
  std::string cur = (path[0] == '/') ? std::string("/") : std::string();
  size_t pos = (path[0] == '/') ? 1 : 0;
  while (pos <= path.size()) {
    size_t next = path.find('/', pos);
    if (next == std::string::npos) next = path.size();
    const std::string comp = path.substr(pos, next - pos);
    if (!comp.empty()) {
      if (cur.empty()) {
        cur = comp;
      } else if (cur == "/") {
        cur += comp;
      } else {
        cur += "/" + comp;
      }
      if (::mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) {
        if (err != nullptr)
          *err = "创建目录 " + cur + " 失败: " + std::strerror(errno);
        return false;
      }
    }
    if (next == path.size()) break;
    pos = next + 1;
  }
  return true;
}

bool WriteFileAtomic(const std::string &path, const std::string &data,
                     std::string *err) {
  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    if (err != nullptr)
      *err = "打开临时文件 " + tmp + " 失败: " + std::strerror(errno);
    return false;
  }
  bool ok = WriteAll(fd, data.data(), data.size(), err);
  if (ok && ::fsync(fd) != 0) {
    ok = false;
    if (err != nullptr)
      *err = std::string("fsync 临时文件失败: ") + std::strerror(errno);
  }
  ::close(fd);
  if (!ok) {
    ::unlink(tmp.c_str());
    return false;
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    if (err != nullptr)
      *err = "rename " + tmp + " → " + path + " 失败: " + std::strerror(errno);
    ::unlink(tmp.c_str());
    return false;
  }
  FsyncDirOf(path);
  return true;
}

bool AtomicSymlink(const std::string &target, const std::string &link_path,
                   std::string *err) {
  const std::string tmp = link_path + ".tmp";
  ::unlink(tmp.c_str());
  if (::symlink(target.c_str(), tmp.c_str()) != 0) {
    if (err != nullptr)
      *err = "symlink " + tmp + " → " + target + " 失败: " + std::strerror(errno);
    return false;
  }
  if (::rename(tmp.c_str(), link_path.c_str()) != 0) {
    if (err != nullptr)
      *err = "rename " + tmp + " → " + link_path + " 失败: " +
             std::strerror(errno);
    ::unlink(tmp.c_str());
    return false;
  }
  FsyncDirOf(link_path);
  return true;
}

long long FreeSpaceMbOf(const std::string &path) {
  struct statvfs vfs;
  if (::statvfs(path.c_str(), &vfs) != 0) return -1;
  return static_cast<long long>(vfs.f_bavail) *
         static_cast<long long>(vfs.f_frsize) / (1024LL * 1024LL);
}

SlotManager::SlotManager() {}

SlotManager::SlotManager(const SlotConfig &cfg) : cfg_(cfg) {}

std::string SlotManager::releases_dir() const {
  return cfg_.install_root + "/releases";
}

std::string SlotManager::staging_dir() const {
  return cfg_.install_root + "/.staging";
}

std::string SlotManager::current_link() const {
  return cfg_.install_root + "/current";
}

std::string SlotManager::previous_link() const {
  return cfg_.install_root + "/previous";
}

std::string SlotManager::release_dir(const std::string &version) const {
  return releases_dir() + "/" + version;
}

std::string SlotManager::download_dir() const {
  return cfg_.data_root + "/ota/download";
}

std::string SlotManager::state_file() const {
  return cfg_.data_root + "/state/upgrade.json";
}

std::string SlotManager::config_dir() const {
  return cfg_.data_root + "/config";
}

std::string SlotManager::logs_dir() const { return cfg_.data_root + "/logs"; }

bool SlotManager::EnsureLayout(std::string *err) {
  const std::string dirs[] = {cfg_.install_root, releases_dir(), staging_dir(),
                              download_dir(),       DirName(state_file()),
                              config_dir(),         logs_dir()};
  for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
    if (!MakeDirs(dirs[i], err)) return false;
  }
  return true;
}

bool SlotManager::ReadCurrentVersion(std::string *version,
                                     std::string *err) const {
  return ReadLinkVersion(current_link(), version, err);
}

bool SlotManager::ReadPreviousVersion(std::string *version,
                                      std::string *err) const {
  return ReadLinkVersion(previous_link(), version, err);
}

bool SlotManager::WriteVersionPointer(const std::string &link_path,
                                      const std::string &version,
                                      std::string *err) {
  // 符号链接目标用**相对路径**（releases/1.4.2）：整个 install_root 被整体搬走时仍然有效
  return AtomicSymlink("releases/" + version, link_path, err);
}

bool SlotManager::SwitchCurrent(const std::string &version,
                                bool keep_previous, std::string *err) {
  if (version.empty()) {
    if (err != nullptr) *err = "目标版本为空";
    return false;
  }
  if (::access(release_dir(version).c_str(), F_OK) != 0) {
    if (err != nullptr)
      *err = "release 目录不存在: " + release_dir(version) +
             "（解包还没做？）";
    return false;
  }

  std::string current;
  if (!ReadCurrentVersion(&current, err)) return false;

  // 掉电安全顺序（§6.3）：先把 previous 指向老版本，再动 current。
  // 反过来的话，两次 rename 之间掉电会出现「current 已换、previous 还没记」→ 无法回滚。
  if (keep_previous && !current.empty() && current != version) {
    if (!WriteVersionPointer(previous_link(), current, err)) return false;
  }
  return WriteVersionPointer(current_link(), version, err);
}

bool SlotManager::ReadState(UpgradeState *state, std::string *err) const {
  if (state == nullptr) return false;
  *state = UpgradeState();

  std::string text;
  std::string rerr;
  if (!ReadFileBytes(state_file(), &text, &rerr)) {
    // 文件不存在 = 从来没升级过（首装）：不是错误，按 IDLE 处理
    if (::access(state_file().c_str(), F_OK) != 0) return true;
    if (err != nullptr) *err = rerr;
    return false;
  }

  nlohmann::json j;
  try {
    j = nlohmann::json::parse(text);
  } catch (const std::exception &e) {
    if (err != nullptr)
      *err = "状态文件 JSON 语法错误（" + state_file() + "）: " + e.what();
    return false;
  }
  if (!j.is_object()) {
    if (err != nullptr) *err = "状态文件根节点必须是对象";
    return false;
  }

  std::string phase_text;
  if (j.contains("phase") && j["phase"].is_string())
    phase_text = j["phase"].get<std::string>();
  if (!ParsePhase(phase_text, &state->phase)) {
    if (err != nullptr) *err = "状态文件 phase 字段不认识: '" + phase_text + "'";
    return false;
  }
  if (j.contains("from") && j["from"].is_string())
    state->from = j["from"].get<std::string>();
  if (j.contains("to") && j["to"].is_string())
    state->to = j["to"].get<std::string>();
  if (j.contains("code") && j["code"].is_string())
    state->code = j["code"].get<std::string>();
  if (j.contains("message") && j["message"].is_string())
    state->message = j["message"].get<std::string>();
  if (j.contains("boot_count") && j["boot_count"].is_number_integer())
    state->boot_count = j["boot_count"].get<int>();
  if (j.contains("percent") && j["percent"].is_number_integer())
    state->percent = j["percent"].get<int>();
  if (j.contains("updated_at_ms") && j["updated_at_ms"].is_number_integer())
    state->updated_at_ms = j["updated_at_ms"].get<long long>();
  return true;
}

bool SlotManager::WriteState(const UpgradeState &state, std::string *err) {
  nlohmann::json j;
  j["phase"] = PhaseToPayload(state.phase);            // 人可读
  j["phase_id"] = static_cast<int>(state.phase);       // 程序读（枚举顺序冻结）
  j["from"] = state.from;
  j["to"] = state.to;
  j["boot_count"] = state.boot_count;
  j["percent"] = state.percent;
  j["code"] = state.code;
  j["message"] = state.message;
  j["updated_at_ms"] = state.updated_at_ms > 0 ? state.updated_at_ms : NowMs();

  std::string mkerr;
  if (!MakeDirs(DirName(state_file()), &mkerr)) {
    if (err != nullptr) *err = mkerr;
    return false;
  }
  return WriteFileAtomic(state_file(), j.dump(2) + "\n", err);
}

long long SlotManager::FreeSpaceMb(const std::string &path) const {
  return FreeSpaceMbOf(path);
}

bool RemoveTree(const std::string &path, std::string *err) {
  struct stat st;
  if (::lstat(path.c_str(), &st) != 0) {
    if (errno == ENOENT) return true;  // 不存在 = 目标状态已达成
    if (err != nullptr)
      *err = "lstat " + path + " 失败: " + std::strerror(errno);
    return false;
  }
  if (!S_ISDIR(st.st_mode)) {
    if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
      if (err != nullptr)
        *err = "删除 " + path + " 失败: " + std::strerror(errno);
      return false;
    }
    return true;
  }
  DIR *d = ::opendir(path.c_str());
  if (d == nullptr) {
    if (err != nullptr)
      *err = "打开目录 " + path + " 失败: " + std::strerror(errno);
    return false;
  }
  std::vector<std::string> children;
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    children.push_back(name);
  }
  ::closedir(d);
  for (size_t i = 0; i < children.size(); ++i) {
    if (!RemoveTree(path + "/" + children[i], err)) return false;
  }
  if (::rmdir(path.c_str()) != 0 && errno != ENOENT) {
    if (err != nullptr)
      *err = "删除目录 " + path + " 失败: " + std::strerror(errno);
    return false;
  }
  return true;
}

bool ListSubdirs(const std::string &root, std::vector<std::string> *names,
                 std::string *err) {
  if (names == nullptr) return false;
  names->clear();
  DIR *d = ::opendir(root.c_str());
  if (d == nullptr) {
    if (errno == ENOENT) return true;  // 还没有 releases/ ＝ 空列表，不是错误
    if (err != nullptr)
      *err = "打开目录 " + root + " 失败: " + std::strerror(errno);
    return false;
  }
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    struct stat st;
    if (::lstat((root + "/" + name).c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) names->push_back(name);
  }
  ::closedir(d);
  return true;
}

std::string SlotManager::staged_dir(const std::string &version) const {
  return staging_dir() + "/" + version;
}

std::string SlotManager::staged_tmp_dir(const std::string &version) const {
  return staging_dir() + "/" + version + ".tmp";
}

// ---------------------------------------------------------------------------
// 解包（§6.2 STAGING）
//
// 为什么调 tar 子进程而不是自己写 tar 解析：GNU tar 已经处理了长文件名/稀疏文件/
// 压缩流这些边界，自己解只会把「升级失败」升级成「升级把盘写坏」。
// 但 tar 的**路径穿越不拦**（GNU tar 只是剥掉前导 '/' 并对 .. 打警告），
// 所以解完必须自己扫一遍：WalkRegularFiles 拒绝一切非普通文件（符号链接/设备/
// FIFO），这是「解包目录里不许有链接」这条不变量的唯一执行点。
//
// 两跳解包：包内如果还有 payload.tar.gz（发布机常见做法：外层放 manifest+签名，
// 内层放实体），这里就地再解一次并删掉内层包 —— 对外只有一层目录结构。
// ---------------------------------------------------------------------------
bool SlotManager::ExtractPackage(const std::string &pkg_path,
                                 const std::string &version, ErrorCode *code,
                                 std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };

  if (pkg_path.empty()) return fail(ErrorCode::kApply, "包路径为空");
  // 版本号既是目录名也是符号链接目标的一部分，必须是 3~5 段纯数字
  if (CompareVersion(version, version) != 0)
    return fail(ErrorCode::kApply, "版本号不是 3~5 段纯数字: '" + version +
                                       "'（会被拼进目录名，必须先拦住）");

  struct stat pst;
  if (::stat(pkg_path.c_str(), &pst) != 0)
    return fail(ErrorCode::kApply, "包不可访问: " + pkg_path + "（" +
                                       std::strerror(errno) + "）");
  if (!S_ISREG(pst.st_mode))
    return fail(ErrorCode::kApply, "包不是普通文件: " + pkg_path);

  const std::string tmp = staged_tmp_dir(version);
  const std::string final_dir = staged_dir(version);

  std::string e;
  if (!MakeDirs(staging_dir(), &e)) return fail(ErrorCode::kApply, e);

  // 空间水位：解包峰值按「压缩包大小 ×3 + 32MB + 保留水位」估（两层 tar + 元数据）。
  // 宁可提前拒绝，也不要在写到一半时 ENOSPC —— 那会把 install_root 写脏。
  const long long pkg_mb = static_cast<long long>(pst.st_size) / (1024LL * 1024LL);
  const long long need_mb = pkg_mb * 3 + 32 + cfg_.free_space_min_mb;
  const long long free_mb = FreeSpaceMb(cfg_.install_root);
  if (free_mb >= 0 && free_mb < need_mb)
    return fail(ErrorCode::kSpace,
                "空间不足：解包预计需要 " + std::to_string(need_mb) +
                    "MB（含保留水位 " + std::to_string(cfg_.free_space_min_mb) +
                    "MB），" + cfg_.install_root + " 只剩 " +
                    std::to_string(free_mb) + "MB");

  // 上一次失败的残留必须先清掉，否则会与新内容混在一起
  if (!RemoveTree(tmp, &e)) return fail(ErrorCode::kApply, e);
  if (!MakeDirs(tmp, &e)) return fail(ErrorCode::kApply, e);

  const std::string tar_bin = cfg_.tar_bin.empty() ? std::string("tar") : cfg_.tar_bin;
  auto tar_extract = [&](const std::string &pkg, const std::string &dst,
                         std::string *terr) -> bool {
    std::vector<std::string> argv;
    argv.push_back(tar_bin);
    // -xf（不带压缩字母）：GNU tar 读取时自动识别 gz/xz/zst。
    // 写死 -z 会在发布侧换压缩算法后立刻失败，属于自找的耦合。
    argv.push_back("-xf");
    argv.push_back(pkg);
    argv.push_back("-C");
    argv.push_back(dst);
    argv.push_back("--no-same-owner");       // 不还原属主：别以 root 解出任意 uid
    argv.push_back("--no-same-permissions");  // 权限最终以 manifest.mode 为准
    const ProcResult r = RunProcess(argv, 180 * 1000);
    if (!r.started) {
      *terr = "fork/exec " + tar_bin + " 失败: " + r.out;
      return false;
    }
    if (r.exit_code != 0) {
      *terr = tar_bin + " 解包失败（exit=" + std::to_string(r.exit_code) +
              (r.timed_out ? "，超时被终止" : "") + "）: " + r.out;
      return false;
    }
    return true;
  };

  if (!tar_extract(pkg_path, tmp, &e)) {
    std::string ignore;
    RemoveTree(tmp, &ignore);
    return fail(ErrorCode::kApply, e);
  }

  const std::string inner = tmp + "/payload.tar.gz";
  struct stat ist;
  if (::lstat(inner.c_str(), &ist) == 0) {
    if (!S_ISREG(ist.st_mode)) {
      std::string ignore;
      RemoveTree(tmp, &ignore);
      return fail(ErrorCode::kApply,
                  "包内 payload.tar.gz 不是普通文件（被替换成链接？）");
    }
    if (!tar_extract(inner, tmp, &e)) {
      std::string ignore;
      RemoveTree(tmp, &ignore);
      return fail(ErrorCode::kApply, e);
    }
    if (::unlink(inner.c_str()) != 0) {
      std::string ignore;
      RemoveTree(tmp, &ignore);
      return fail(ErrorCode::kApply,
                  "删除内层包 " + inner + " 失败: " + std::strerror(errno));
    }
  }


  // ---- 安全扫描：拒绝链接/设备/管道，并确认至少有一个普通文件 ----
  std::vector<std::string> files;
  std::vector<std::string> dirs;
  if (!WalkRegularFiles(tmp, std::string(), &files, &dirs, &e)) {
    std::string ignore;
    RemoveTree(tmp, &ignore);
    return fail(ErrorCode::kApply, e);
  }
  if (files.empty()) {
    std::string ignore;
    RemoveTree(tmp, &ignore);
    return fail(ErrorCode::kApply,
                "包内没有任何普通文件（空包或结构不对）: " + pkg_path);
  }

  // ---- 逐文件 fsync：只 rename 目录不 fsync 内容，掉电后可能是「目录在、内容是空洞」----
  for (size_t i = 0; i < files.size(); ++i) {
    const std::string full = tmp + "/" + files[i];
    const int fd = ::open(full.c_str(), O_RDONLY);
    if (fd < 0) {
      const std::string fe = "打开解出的文件失败 " + full + ": " +
                             std::strerror(errno);
      std::string ignore;
      RemoveTree(tmp, &ignore);
      return fail(ErrorCode::kApply, fe);
    }
    const int rc = ::fsync(fd);
    ::close(fd);
    if (rc != 0) {
      const std::string fe = "fsync " + full + " 失败: " + std::strerror(errno);
      std::string ignore;
      RemoveTree(tmp, &ignore);
      return fail(ErrorCode::kApply, fe);
    }
  }
  // 目录也要 fsync（dirs 是前序遍历，倒着遍历即自底向上）
  for (size_t i = dirs.size(); i > 0; --i) {
    const std::string full = dirs[i - 1].empty() ? tmp : (tmp + "/" + dirs[i - 1]);
    FsyncPath(full);  // 失败不致命：内容已 fsync，最坏是目录项晚一拍落盘
  }

  if (!RemoveTree(final_dir, &e)) {
    std::string ignore;
    RemoveTree(tmp, &ignore);
    return fail(ErrorCode::kApply, e);
  }
  if (::rename(tmp.c_str(), final_dir.c_str()) != 0) {
    const std::string re = std::string("rename ") + tmp + " → " + final_dir +
                           " 失败: " + std::strerror(errno);
    std::string ignore;
    RemoveTree(tmp, &ignore);
    return fail(ErrorCode::kApply, re);
  }
  FsyncPath(staging_dir());
  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}


// 暂存区 → releases/：同一文件系统内 rename，原子。失败不会影响现有版本。
bool SlotManager::PromoteStaged(const std::string &version, ErrorCode *code,
                                std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };
  const std::string src = staged_dir(version);
  const std::string dst = release_dir(version);
  std::string e;
  if (!MakeDirs(releases_dir(), &e)) return fail(ErrorCode::kApply, e);

  struct stat st;
  if (::lstat(src.c_str(), &st) != 0)
    return fail(ErrorCode::kApply,
                "暂存目录不存在: " + src + "（必须先在 STAGING 解包并校验）");
  if (!RemoveTree(dst, &e)) return fail(ErrorCode::kApply, e);
  if (::rename(src.c_str(), dst.c_str()) != 0)
    return fail(ErrorCode::kApply, std::string("晋升 rename ") + src + " → " +
                                       dst + " 失败: " + std::strerror(errno));
  FsyncPath(releases_dir());
  FsyncPath(staging_dir());
  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}

// ---------------------------------------------------------------------------
// 逐文件校验（§6.2 STAGING 收尾）
//
// 三条判据，缺一不可：
//   1. 清单里列的文件**都在**，且 sha256 一致（大小写不敏感比较）
//   2. 权限与 manifest.mode 一致（不一致就 chmod 再验一次 —— 权限错了的
//      evs_media 起来就是 203/EXEC，比 sha 错更难查）
//   3. 包里**没有**清单外的文件（清单是白名单，不是"至少包含"）
//
// files 为空时只做「跳过」并留痕：整包 payload_sha256 在 VERIFYING 阶段已比过，
// 但必须在 err 里写出来，避免以后被误认为"逐文件校验也通过了"。
// ---------------------------------------------------------------------------
bool SlotManager::VerifyStagedFiles(const std::string &version,
                                    const std::vector<ManifestFile> &files,
                                    ErrorCode *code, std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };
  const std::string root = staged_dir(version);
  struct stat rst;
  if (::stat(root.c_str(), &rst) != 0)
    return fail(ErrorCode::kApply,
                "暂存目录不存在: " + root + "（先在 STAGING 阶段解包）");

  if (files.empty()) {
    if (code != nullptr) *code = ErrorCode::kNone;
    if (err != nullptr)
      *err = "manifest.files 为空：跳过逐文件校验（仅整包 sha256 兜底）";
    return true;
  }

  std::vector<std::string> declared;
  for (size_t i = 0; i < files.size(); ++i) {
    const std::string &rel = files[i].path;
    if (rel.empty()) return fail(ErrorCode::kSchema, "manifest.files 有空路径");
    if (rel[0] == '/')
      return fail(ErrorCode::kSchema, "manifest.files 出现绝对路径: " + rel);
    if (rel.find("..") != std::string::npos)
      return fail(ErrorCode::kSchema, "manifest.files 出现 '..': " + rel);
    declared.push_back(rel);

    const std::string full = root + "/" + rel;
    struct stat st;
    if (::lstat(full.c_str(), &st) != 0)
      return fail(ErrorCode::kApply, "清单里的文件不在包里: " + rel);
    if (!S_ISREG(st.st_mode))
      return fail(ErrorCode::kApply, "清单里的路径不是普通文件: " + rel);

    std::string hex;
    std::string herr;
    if (!Sha256File(full, &hex, &herr))
      return fail(ErrorCode::kApply, "算 sha256 失败 " + rel + ": " + herr);
    if (!HexEqual(hex, files[i].sha256))
      return fail(ErrorCode::kHash,
                  "sha256 不符: " + rel + "（包内 " + hex + " / 清单 " +
                      files[i].sha256 + "）");

    if (!files[i].mode.empty()) {
      mode_t want = 0;
      if (!ParseModeText(files[i].mode, &want))
        return fail(ErrorCode::kSchema, "mode 不是八进制: " + rel + " → '" +
                                            files[i].mode + "'");
      if ((st.st_mode & 07777) != want) {
        if (::chmod(full.c_str(), want) != 0)
          return fail(ErrorCode::kApply, "chmod " + rel + " 到 " +
                                             files[i].mode + " 失败: " +
                                             std::strerror(errno));
        struct stat st2;
        if (::lstat(full.c_str(), &st2) != 0 || (st2.st_mode & 07777) != want)
          return fail(ErrorCode::kApply, "chmod 后权限仍不符: " + rel);
      }
    }
  }

  // ---- 白名单检查：包里多出来的文件一律视为打包事故或篡改 ----
  std::vector<std::string> actual;
  std::string we;
  if (!WalkRegularFiles(root, std::string(), &actual, nullptr, &we))
    return fail(ErrorCode::kApply, we);
  std::vector<std::string> extra;
  for (size_t i = 0; i < actual.size(); ++i) {
    const std::string &rel = actual[i];
    // 允许的元文件：清单自身与签名（发布机把它们跟 payload 放同一层）
    if (rel == "manifest.json" || rel == "manifest.sig" || rel == "version.json")
      continue;
    bool found = false;
    for (size_t k = 0; k < declared.size(); ++k) {
      if (declared[k] == rel) {
        found = true;
        break;
      }
    }
    if (!found) extra.push_back(rel);
  }
  if (!extra.empty()) {
    std::string list;
    for (size_t i = 0; i < extra.size() && i < 5; ++i)
      list += (i == 0 ? "" : ", ") + extra[i];
    if (extra.size() > 5) list += " …共 " + std::to_string(extra.size()) + " 个";
    return fail(ErrorCode::kSchema,
                "包内存在清单外文件（白名单校验失败）: " + list);
  }

  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}


// ---------------------------------------------------------------------------
// 清理旧版本（§7.5 COMMIT 之后）
//
// 保留集 = {current, previous} ∪ 最新 keep_versions 个。
// 「current / previous 永不删」这条写死在代码里，不交给调用方判断 ——
// 一旦把 previous 删了，回滚就无路可走（这是回滚能力的最后一条腿）。
//
// 删除是**尽力而为**：单个目录删不掉不中断其余删除，但最后如实返回 false
// 并带上第一条错误（"清不干净"必须上报，不能静默成功）。
// ---------------------------------------------------------------------------
bool SlotManager::PruneOldReleases(std::string *err) {
  std::string e;
  std::string cur;
  std::string prev;
  if (!ReadCurrentVersion(&cur, &e)) {
    if (err != nullptr) *err = "读 current 失败: " + e;
    return false;
  }
  if (!ReadPreviousVersion(&prev, &e)) {
    if (err != nullptr) *err = "读 previous 失败: " + e;
    return false;
  }

  std::vector<std::string> names;
  if (!ListSubdirs(releases_dir(), &names, &e)) {
    if (err != nullptr) *err = e;
    return false;
  }

  // 只处理 semver 目录；其它名字（人工放的调试目录）一律不碰
  std::vector<std::string> versions;
  for (size_t i = 0; i < names.size(); ++i) {
    if (CompareVersion(names[i], names[i]) == 0) versions.push_back(names[i]);
  }
  std::sort(versions.begin(), versions.end(),
            [](const std::string &a, const std::string &b) {
              return CompareVersion(a, b) > 0;  // 从新到旧
            });

  std::vector<std::string> keep;
  if (!cur.empty()) keep.push_back(cur);
  if (!prev.empty()) keep.push_back(prev);
  // 再补到 keep_versions 个（计入已钉住的 current/previous）：
  // keep_versions 的语义是"盘上总共留几个版本"，不是"额外再留几个"。
  int counted = 0;
  for (size_t i = 0; i < versions.size() && counted < cfg_.keep_versions; ++i) {
    ++counted;
    bool dup = false;
    for (size_t k = 0; k < keep.size(); ++k) {
      if (keep[k] == versions[i]) dup = true;
    }
    if (!dup) keep.push_back(versions[i]);
  }

  std::string first_err;
  int removed = 0;
  for (size_t i = 0; i < versions.size(); ++i) {
    bool pinned = false;
    for (size_t k = 0; k < keep.size(); ++k) {
      if (keep[k] == versions[i]) pinned = true;
    }
    if (pinned) continue;
    std::string re;
    if (!RemoveTree(release_dir(versions[i]), &re)) {
      if (first_err.empty()) first_err = re;
      continue;
    }
    ++removed;
  }

  // 顺手清掉 STAGING 里 *.tmp 失败残留（不碰已校验的正式暂存目录）
  std::vector<std::string> staged;
  if (ListSubdirs(staging_dir(), &staged, &e)) {
    for (size_t i = 0; i < staged.size(); ++i) {
      const std::string &n = staged[i];
      if (n.size() > 4 && n.compare(n.size() - 4, 4, ".tmp") == 0) {
        std::string re;
        if (!RemoveTree(staging_dir() + "/" + n, &re)) {
          if (first_err.empty()) first_err = re;
        }
      }
    }
  }

  if (!first_err.empty()) {
    if (err != nullptr)
      *err = "清理旧版本部分失败（已删 " + std::to_string(removed) +
             " 个）: " + first_err;
    return false;
  }
  return true;
}

// ===========================================================================
// M3（§12.3）：单组件升级 —— 硬链接组合 + ABI 门禁 + 依赖闭包
// ===========================================================================

namespace {

bool IsDirPath(const std::string &path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool IsRegularPath(const std::string &path) {
  struct stat st;
  return ::lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// 目录下的普通文件名（不递归）。目录不存在 = 空列表，不是错误。
bool ListRegularFiles(const std::string &dir, std::vector<std::string> *names,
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
    if (IsRegularPath(dir + "/" + name)) names->push_back(name);
  }
  ::closedir(d);
  return true;
}

// NEEDED 名是否属于「我们自己的库」。用前缀匹配是为了同时覆盖
// libcomm_api.so 与 libcomm_api.so.1 这两种 soname 写法。
bool MatchesOwnPrefix(const std::string &name,
                      const std::vector<std::string> &prefixes) {
  for (size_t i = 0; i < prefixes.size(); ++i) {
    const std::string &p = prefixes[i];
    if (!p.empty() && name.size() >= p.size() &&
        name.compare(0, p.size(), p) == 0)
      return true;
  }
  return false;
}

}  // namespace

bool SlotManager::HardLinkTree(const std::string &src, const std::string &dst,
                               std::string *err) {
  struct stat st;
  if (::lstat(src.c_str(), &st) != 0) {
    if (err != nullptr)
      *err = "硬链接源不存在: " + src + "（" + std::strerror(errno) + "）";
    return false;
  }
  if (!S_ISDIR(st.st_mode)) {
    if (err != nullptr) *err = "硬链接源不是目录: " + src;
    return false;
  }
  std::string e;
  if (!MakeDirs(dst, &e)) {
    if (err != nullptr) *err = e;
    return false;
  }

  DIR *d = ::opendir(src.c_str());
  if (d == nullptr) {
    if (err != nullptr)
      *err = "打开目录 " + src + " 失败: " + std::strerror(errno);
    return false;
  }
  std::vector<std::string> subdirs;
  std::vector<std::string> files;
  for (;;) {
    struct dirent *ent = ::readdir(d);
    if (ent == nullptr) break;
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    struct stat cst;
    if (::lstat((src + "/" + name).c_str(), &cst) != 0) continue;
    if (S_ISDIR(cst.st_mode)) {
      subdirs.push_back(name);
    } else if (S_ISREG(cst.st_mode)) {
      files.push_back(name);
    } else {
      ::closedir(d);
      if (err != nullptr)
        *err = "发布目录里出现非普通文件（链接/设备/管道）：" + src + "/" + name +
               " —— 拒绝克隆（发布目录只允许 bin/lib 普通文件）";
      return false;
    }
  }
  ::closedir(d);

  for (size_t i = 0; i < files.size(); ++i) {
    const std::string s = src + "/" + files[i];
    const std::string t = dst + "/" + files[i];
    if (::link(s.c_str(), t.c_str()) != 0) {
      if (errno == EEXIST) {
        // 目标已存在：先删再链（组合式 release 允许重入修复）
        if (::unlink(t.c_str()) != 0 || ::link(s.c_str(), t.c_str()) != 0) {
          if (err != nullptr)
            *err = "硬链接 " + s + " → " + t + " 失败: " + std::strerror(errno);
          return false;
        }
      } else {
        if (err != nullptr)
          *err = "硬链接 " + s + " → " + t + " 失败: " + std::strerror(errno) +
                 "（EXDEV 说明 releases/ 跨了文件系统，硬链接不可能成功）";
        return false;
      }
    }
  }
  for (size_t i = 0; i < subdirs.size(); ++i) {
    if (!HardLinkTree(src + "/" + subdirs[i], dst + "/" + subdirs[i], err))
      return false;
  }
  FsyncPath(dst);  // 目录项落盘；失败不致命（内容已随 inode 在盘上）
  return true;
}

bool SlotManager::WriteReleaseInfo(const std::string &version,
                                   const std::string &kind,
                                   const std::string &component,
                                   const std::vector<ReleaseComponentSource> &sources,
                                   std::string *err) {
  nlohmann::json j;
  j["version"] = version;
  j["kind"] = kind;
  if (!component.empty()) j["component"] = component;
  j["created_at_ms"] = NowMs();
  j["_comment"] =
      "本文件由 evs_upgrade 在晋升时写；components[].from 指明该组件来自哪个版本"
      "（hardlink = 从上一版本硬链接克隆，package = 本包自带，absent = 不存在）";
  nlohmann::json comps = nlohmann::json::object();
  for (size_t i = 0; i < sources.size(); ++i) {
    nlohmann::json c;
    c["from"] = sources[i].from;
    c["mode"] = sources[i].mode;
    comps[sources[i].component] = c;
  }
  j["components"] = comps;

  std::string e;
  if (!MakeDirs(release_dir(version), &e)) {
    if (err != nullptr) *err = e;
    return false;
  }
  return WriteFileAtomic(release_dir(version) + "/version.json", j.dump(2) + "\n",
                         err);
}

bool SlotManager::PromoteComponentStaged(
    const std::string &version, const std::string &component,
    const std::vector<std::string> &all_components,
    const std::string &prev_version, ErrorCode *code, std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };

  if (!IsSafeComponentName(component))
    return fail(ErrorCode::kSchema,
                "组件名 '" + component + "' 非法（会被拼进 releases/<ver>/ 路径）");
  if (CompareVersion(version, version) != 0)
    return fail(ErrorCode::kApply,
                "版本号不是 3~5 段纯数字: '" + version + "'");
  bool listed = false;
  for (size_t i = 0; i < all_components.size(); ++i) {
    if (all_components[i] == component) listed = true;
  }
  if (!listed)
    return fail(ErrorCode::kSchema,
                "组件 '" + component +
                    "' 不在 components 列表里（配置 services.components），"
                    "拒绝组合出谁也说不清内容的 release");

  const std::string src = staged_dir(version);
  if (!IsDirPath(src))
    return fail(ErrorCode::kApply,
                "暂存目录不存在: " + src + "（必须先在 STAGING 解包并校验）");

  // 前置条件必须**全部验收完再动盘**：rename 一旦执行，暂存区就没了，
  // 后面任何失败都只能删 dst_root 回退，暂存内容找不回来 —— 现场表现就是
  // 「同一个包重试一次反而报暂存目录不存在」，比原始错误更难查。
  const bool prev_ok =
      !prev_version.empty() && IsDirPath(release_dir(prev_version));
  if (!prev_ok && all_components.size() > 1)
    return fail(ErrorCode::kApply,
                "盘上没有 previous release，无法把其余 " +
                    std::to_string(all_components.size() - 1) +
                    " 个组件组合进来（单组件包不能用于首装；首装请用整包）");
  for (size_t i = 0; i < all_components.size(); ++i) {
    const std::string &c = all_components[i];
    if (c == component || !prev_ok) continue;
    if (!IsDirPath(release_dir(prev_version) + "/" + c))
      return fail(ErrorCode::kDeps,
                  "previous " + prev_version + " 里没有组件 '" + c +
                      "'，组合出来的 release 会缺一个组件"
                      "（先确认出厂预置是否完整，或改用整包升级）");
  }

  const std::string dst_root = release_dir(version);
  std::string e;
  if (!MakeDirs(releases_dir(), &e)) return fail(ErrorCode::kApply, e);
  // 半成品清理：上一次失败了也要能从干净目录重新组合（幂等）
  if (!RemoveTree(dst_root, &e)) return fail(ErrorCode::kApply, e);
  if (!MakeDirs(dst_root, &e)) return fail(ErrorCode::kApply, e);

  // 组合中途失败必须把整个 dst_root 删掉：留着就是一个「缺胳膊少腿但名字合法」
  // 的 release 目录，PruneOldReleases 会把它当正常版本统计，最坏会被手工切过去。
  auto fail_compose = [&](ErrorCode c, const std::string &msg) {
    std::string ignore;
    RemoveTree(dst_root, &ignore);
    return fail(c, msg);
  };

  // ① 本组件：rename（同一文件系统，原子；权限在建暂存区时已按清单定好）
  const std::string dst_comp = dst_root + "/" + component;
  if (::rename(src.c_str(), dst_comp.c_str()) != 0)
    return fail_compose(ErrorCode::kApply, std::string("rename ") + src + " → " +
                                                dst_comp + " 失败: " +
                                                std::strerror(errno));
  FsyncPath(staging_dir());
  FsyncPath(dst_root);

  // ② 其余组件：从上一版本硬链接克隆（可达性已在动盘前查过）
  std::vector<ReleaseComponentSource> sources;
  for (size_t i = 0; i < all_components.size(); ++i) {
    const std::string &c = all_components[i];
    ReleaseComponentSource s;
    s.component = c;
    if (c == component) {
      s.from = version;
      s.mode = "package";
      sources.push_back(s);
      continue;
    }
    if (!prev_ok) {
      // 只有单组件系统才会走到这里：组件本来就不存在，如实记录成 absent
      s.from.clear();
      s.mode = "absent";
      sources.push_back(s);
      continue;
    }
    const std::string from_dir = release_dir(prev_version) + "/" + c;
    if (!HardLinkTree(from_dir, dst_root + "/" + c, &e))
      return fail_compose(ErrorCode::kApply, "克隆组件 '" + c + "' 失败: " + e);
    s.from = prev_version;
    s.mode = "hardlink";
    sources.push_back(s);
  }

  // ③ 留档：这一版的每个组件分别来自哪里
  if (!WriteReleaseInfo(version, "component", component, sources, &e))
    return fail_compose(ErrorCode::kApply, "写 version.json 失败: " + e);

  FsyncPath(releases_dir());
  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}



// ---------------------------------------------------------------------------
// 依赖闭包检查（E_DEPS）
//
// 检查的是**装载器会做的事**：这个 release 里每个 bin/lib，它 DT_NEEDED 的
// 自研库在这个 release（或平台基线库目录）里到底在不在。
//
// 为什么必须在切链**之前**查：
//   切链之后才发现缺库，服务已经起不来了 —— 那已经不是「升级失败」，而是
//   「设备黑屏等回滚」。E_HEALTH 能兜住，但代价是一次完整的停服+回滚，
//   而且日志里看不出根因（ldd 报 "not found"，没人会去翻 release 目录）。
//
// 为什么不用 dlopen 验证：
//   dlopen 会真的把这个 .so 映射进当前进程、跑它的静态构造器，还会和已加载的
//   同名库抢符号。验证「能不能装载」的手段本身污染了运行中的升级进程 ——
//   正是不能接受的那类副作用（§12.3）。
// ---------------------------------------------------------------------------
bool SlotManager::CheckClosure(const std::string &version,
                               const std::vector<std::string> &own_lib_prefixes,
                               const std::vector<std::string> &extra_lib_dirs,
                               ErrorCode *code, std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };
  const std::string root = release_dir(version);
  if (!IsDirPath(root))
    return fail(ErrorCode::kApply,
                "release 目录不存在: " + root + "（闭包检查必须在晋升之后做）");

  std::string e;
  std::vector<std::string> comps;
  if (!ListSubdirs(root, &comps, &e)) return fail(ErrorCode::kApply, e);

  // 可用库名 = release 内所有 <comp>/lib/* ∪ extra_lib_dirs/*
  std::vector<std::string> available;
  for (size_t i = 0; i < comps.size(); ++i) {
    std::vector<std::string> names;
    if (!ListRegularFiles(root + "/" + comps[i] + "/lib", &names, &e))
      return fail(ErrorCode::kApply, e);
    available.insert(available.end(), names.begin(), names.end());
  }
  for (size_t i = 0; i < extra_lib_dirs.size(); ++i) {
    std::vector<std::string> names;
    if (!ListRegularFiles(extra_lib_dirs[i], &names, &e))
      return fail(ErrorCode::kApply, e);
    available.insert(available.end(), names.begin(), names.end());
  }
  auto available_has = [&](const std::string &name) {
    for (size_t i = 0; i < available.size(); ++i) {
      if (available[i] == name) return true;
    }
    return false;
  };

  std::vector<std::string> missing;
  int elf_files = 0;
  int system_refs = 0;
  for (size_t i = 0; i < comps.size(); ++i) {
    const std::string comp_dir = root + "/" + comps[i];
    const char *const kSubs[] = {"bin", "lib"};
    for (size_t s = 0; s < 2; ++s) {
      std::vector<std::string> files;
      if (!ListRegularFiles(comp_dir + "/" + kSubs[s], &files, &e))
        return fail(ErrorCode::kApply, e);
      for (size_t f = 0; f < files.size(); ++f) {
        // lib/ 下只查 .so：.a / 数据文件不参与动态装载
        if (std::string(kSubs[s]) == "lib" &&
            files[f].find(".so") == std::string::npos)
          continue;
        ElfInfo info;
        std::string ierr;
        if (!ReadElfInfo(comp_dir + "/" + kSubs[s] + "/" + files[f], &info, &ierr))
          continue;  // 不是 ELF（脚本/文本）：装载器也不会按动态库处理它
        ++elf_files;
        for (size_t k = 0; k < info.needed.size(); ++k) {
          const std::string &need = info.needed[k];
          if (available_has(need)) continue;
          if (!MatchesOwnPrefix(need, own_lib_prefixes)) {
            ++system_refs;  // 系统库：rootfs 的责任，缺了进程也起不来
            continue;
          }
          missing.push_back(comps[i] + "/" + kSubs[s] + "/" + files[f] +
                            " 需要 " + need);
        }
      }
    }
  }

  if (!missing.empty()) {
    std::string list;
    for (size_t i = 0; i < missing.size() && i < 5; ++i)
      list += (i == 0 ? "" : "; ") + missing[i];
    if (missing.size() > 5)
      list += "; …共 " + std::to_string(missing.size()) + " 处";
    return fail(ErrorCode::kDeps,
                "依赖闭包不完整（" + std::to_string(elf_files) + " 个 ELF 里有 " +
                    std::to_string(missing.size()) + " 处自研库缺文件，系统库引用 " +
                    std::to_string(system_refs) + " 处已忽略）: " + list +
                    "。检查组件闭包打包（scripts/deploy/install.sh layout）与 "
                    "services.platform_lib_dirs 配置");
  }
  if (code != nullptr) *code = ErrorCode::kNone;
  return true;
}


// ---------------------------------------------------------------------------
// ABI 门禁（kAbi）
//
// 两道：
//   ① requires：本包依赖的其它组件，其 abi.json.stamp 必须与清单声明一致；
//   ② 自身：本包所属组件的 abi.json.stamp 必须与清单 abi_stamp 一致
//      （防「清单是 A 构建、包里是 B 构建」这种发布侧事故）。
//
// require_stamp=false（默认）时，缺 abi.json 只算「没法比」→ 放行。为什么不默认
// 强校验：现存的部署布局是 install.sh 用 readelf 拼出来的，没有 abi.json；
// 一刀切强制会让所有存量设备第一次升级就 E_ABI。等 layout 补上生成步骤
// （本轮 install.sh 已加）之后再在产线配置里打开 abi.require_stamp。
// ---------------------------------------------------------------------------
bool SlotManager::CheckAbiRequirements(
    const std::string &version, const std::vector<ManifestRequirement> &requires,
    bool require_stamp, ErrorCode *code, std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };
  if (code != nullptr) *code = ErrorCode::kNone;
  for (size_t i = 0; i < requires.size(); ++i) {
    const ManifestRequirement &req = requires[i];
    const std::string dir = release_dir(version) + "/" + req.component;
    AbiStamp st;
    std::string aerr;
    if (!ReadAbiStampFile(dir, &st, &aerr)) {
      if (require_stamp)
        return fail(ErrorCode::kAbi,
                    "组件 '" + req.component +
                        "' 的 abi.json 读不到，而 abi.require_stamp=true: " + aerr);
      continue;  // 没有戳 = 无从比较；不假装比过了
    }
    if (!HexEqual(st.stamp, req.abi_stamp))
      return fail(ErrorCode::kAbi,
                  "组件 '" + req.component + "' 的 ABI 戳与清单不符：设备 " +
                      st.stamp + " / 清单要求 " + req.abi_stamp + "（本包是按另一个 " +
                      req.component + " 编译的；换整包或先装匹配的组件版本）");
  }
  return true;
}

bool SlotManager::CheckOwnAbiStamp(const std::string &version,
                                   const std::string &component,
                                   const std::string &expected_stamp,
                                   bool require_stamp, ErrorCode *code,
                                   std::string *err) {
  auto fail = [&](ErrorCode c, const std::string &msg) {
    if (code != nullptr) *code = c;
    if (err != nullptr) *err = msg;
    return false;
  };
  if (code != nullptr) *code = ErrorCode::kNone;
  if (component.empty()) return true;

  const std::string dir = release_dir(version) + "/" + component;
  AbiStamp st;
  std::string aerr;
  const bool have = ReadAbiStampFile(dir, &st, &aerr);
  if (!have) {
    if (require_stamp)
      return fail(ErrorCode::kAbi, "组件 '" + component +
                                       "' 缺 abi.json，而 abi.require_stamp=true: " +
                                       aerr);
    return true;
  }
  if (expected_stamp.empty()) {
    if (require_stamp)
      return fail(
          ErrorCode::kAbi,
          "清单没有 abi_stamp，而 abi.require_stamp=true（发布侧必须带上戳）");
    return true;
  }
  if (!HexEqual(st.stamp, expected_stamp))
    return fail(ErrorCode::kAbi,
                "包内 '" + component + "' 的 ABI 戳与清单声明不符：装出来 " +
                    st.stamp + " / 清单 " + expected_stamp +
                    "（包里内容和清单不是同一次构建）");
  return true;
}

bool SlotManager::ReadComponentVersion(const std::string &version,
                                       const std::string &component,
                                       std::string *out, std::string *err) const {
  if (out == nullptr) {
    if (err != nullptr) *err = "ReadComponentVersion 输出指针为空";
    return false;
  }
  out->clear();
  if (component.empty()) return true;  // 整包：没有「某个组件的版本」这回事

  const std::string dir = release_dir(version) + "/" + component;
  AbiStamp st;
  std::string aerr;
  if (!ReadAbiStampFile(dir, &st, &aerr)) {
    // 文件不存在 / 格式坏 —— 都只是「无从判定」，不是升级失败。
    // 为什么不回退读 version.json：见 slot_manager.h 的注释（会把整包版本当组件
    // 版本，误判成降级，把正常升级拒掉）。
    if (err != nullptr) *err = aerr;
    return false;
  }
  if (st.version.empty()) {
    if (err != nullptr)
      *err = "组件 '" + component + "' 的 abi.json 没有 version 字段"
             "（2026-12-04 之前打的包），本次跳过组件版本判重";
    return false;
  }
  *out = st.version;
  return true;
}


// systemd 动作的统一入口。真正的实现在 service_control（白名单 + 超时 + 反补），
// 这里只做「动作名 → ServiceController 方法」的翻译，避免两处各写一份 systemctl。
bool SlotManager::ControlService(const std::string &unit,
                                 const std::string &action, int timeout_sec,
                                 std::string *err) {
  ServiceControlConfig sc;
  sc.systemctl_bin = cfg_.systemctl_bin;
  sc.allowed_units = cfg_.allowed_units;
  ServiceController ctl(sc);

  if (action == "stop") return ctl.Stop(unit, timeout_sec, err);
  if (action == "start") return ctl.Start(unit, timeout_sec, err);
  if (action == "is-active") {
    bool active = false;
    if (!ctl.IsActive(unit, &active, err)) return false;
    if (!active) {
      if (err != nullptr) *err = unit + " 不在 active 状态";
      return false;
    }
    return true;
  }
  if (action == "restart") {
    std::string e;
    if (!ctl.Stop(unit, timeout_sec, &e)) {
      if (err != nullptr) *err = e;
      return false;
    }
    if (!ctl.Start(unit, timeout_sec, &e)) {
      if (err != nullptr) *err = e;
      return false;
    }
    return true;
  }
  if (err != nullptr)
    *err = "ControlService: 不支持的动作 '" + action +
           "'（只支持 stop / start / restart / is-active）";
  return false;
}


}  // namespace upgrade
}  // namespace evs
