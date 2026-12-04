// ============================================================
// T7 验收：升级库（upgrade_api）
//
// 覆盖（全部本机、临时目录，不碰 /opt、不联网、不需要 root）：
//   1. 状态码映射：Phase / ErrorCode ↔ 字符串、枚举值冻结、IsTerminal
//   2. semver 比较与非法版本拒绝
//   3. manifest 解析：正常路径 + 每一条错误路径（schema/version/target/sha256/
//      size_bytes/路径穿越/绝对路径/files 类型/rollback 范围）
//   4. 兼容性判定：hw / abi / 降级 / 同版本 / min_from / allow_downgrade
//   5. SHA-256 已知向量（空串、"abc"）+ 文件摘要 + 大小写不敏感比较
//   6. Ed25519 验签：缺公钥 / 长度不对 → 失败；给了密钥对（argv）→ 正负例都验
//   7. 槽位：目录布局、原子换链（current/previous）、状态文件往返、原子写文件
//   8. 取数：file 源拷贝 + .part 落盘 + 缺文件时的重试与失败分类
//   9. RTSP URL 解析 + 端口探活（真起一个 listen socket）
//  10. ELF 只读解析（M3）：真实 .so 的 DT_NEEDED / 导出符号、顺序稳定、非 ELF 拒绝
//  11. ABI 戳（M3）：确定性、proto/公开头变化改戳、non_elf 计数、abi.json 往返
//  12. 组合式 release（M3）：本组件 rename + 其余硬链接（同 inode）、删旧版不悬空
//  13. 两道门禁（M3）：E_DEPS 闭包 / E_ABI 契约（含 require_stamp 两种取值）
//
// 运行：./scripts/tests/run_t7_upgrade.sh
//   （脚本会生成临时 Ed25519 密钥对并签名一份清单，再以 argv 传进来）
// 记录见 docs/history/TESTLOG.md（L2 · T7 升级库）。
// ============================================================

#include <arpa/inet.h>
#include <ftw.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "abi_stamp.h"
#include "elf_abi.h"
#include "fetcher.h"
#include "health_check.h"
#include "manifest.h"
#include "service_control.h"
#include "slot_manager.h"
#include "upgrade_types.h"
#include "verifier.h"

namespace {

int g_fail = 0;

void Check(bool ok, const std::string &what) {
  std::cout << (ok ? "[PASS] " : "[FAIL] ") << what << std::endl;
  if (!ok) ++g_fail;
}

std::string TempRoot() {
  char buf[256];
  std::snprintf(buf, sizeof(buf), "/tmp/evs_t7_%ld",
                static_cast<long>(::getpid()));
  return std::string(buf);
}

int RemoveEntry(const char *path, const struct stat *, int, struct FTW *) {
  ::remove(path);
  return 0;
}

void RemoveTree(const std::string &path) {
  ::nftw(path.c_str(), RemoveEntry, 16, FTW_DEPTH | FTW_PHYS);
}

bool WriteText(const std::string &path, const std::string &text) {
  std::ofstream ofs(path.c_str(), std::ios::out | std::ios::binary);
  if (!ofs.is_open()) return false;
  ofs << text;
  return ofs.good();
}

bool Exists(const std::string &path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0;
}

// 一份合法清单（下面用字符串替换构造各种错误用例）
std::string GoodManifestText() {
  return "{\n"
         "  \"schema\": 1,\n"
         "  \"version\": \"1.4.2\",\n"
         "  \"git_commit\": \"422b2c4\",\n"
         "  \"built_at\": \"2026-11-20T02:10:00Z\",\n"
         "  \"target\": { \"hw\": \"rk3588\", \"abi\": \"glibc-2.35\", "
         "\"min_from\": \"1.3.0\" },\n"
         "  \"payload_sha256\": "
         "\"9f2c8e1d0b3a4c5e6f708192a3b4c5d6e7f8091a2b3c4d5e6f708192a3b4c5d6\",\n"
         "  \"size_bytes\": 48219136,\n"
         "  \"files\": [\n"
         "    { \"path\": \"bin/evs_media\", \"sha256\": "
         "\"1111111111111111111111111111111111111111111111111111111111111111\", "
         "\"mode\": \"0755\" },\n"
         "    { \"path\": \"lib/libcomm_api.so\", \"sha256\": "
         "\"2222222222222222222222222222222222222222222222222222222222222222\" }\n"
         "  ],\n"
         "  \"rollback\": { \"keep_versions\": 3, \"boot_count_max\": 5 }\n"
         "}\n";
}


void TestPhaseAndErrorCodes() {
  std::cout << "---- 1. 状态码映射 ----" << std::endl;
  Check(std::string(evs::upgrade::ToString(evs::upgrade::Phase::kHealthChecking)) ==
            "HEALTH_CHECKING",
        "ToString(kHealthChecking) == HEALTH_CHECKING");
  Check(std::string(evs::upgrade::PhaseToPayload(
            evs::upgrade::Phase::kHealthChecking)) == "health_checking",
        "PhaseToPayload 是小写（上报 JSON 用）");

  // 状态文件里存的是数字：这些值**不能再变**，否则老状态文件会被解释成别的阶段
  Check(static_cast<int>(evs::upgrade::Phase::kIdle) == 0 &&
            static_cast<int>(evs::upgrade::Phase::kChecking) == 1 &&
            static_cast<int>(evs::upgrade::Phase::kDownloading) == 2 &&
            static_cast<int>(evs::upgrade::Phase::kVerifying) == 3 &&
            static_cast<int>(evs::upgrade::Phase::kStaging) == 4 &&
            static_cast<int>(evs::upgrade::Phase::kActivating) == 5 &&
            static_cast<int>(evs::upgrade::Phase::kHealthChecking) == 6 &&
            static_cast<int>(evs::upgrade::Phase::kCommitted) == 7 &&
            static_cast<int>(evs::upgrade::Phase::kRollingBack) == 8 &&
            static_cast<int>(evs::upgrade::Phase::kFailed) == 9 &&
            static_cast<int>(evs::upgrade::Phase::kRecovery) == 10,
        "Phase 枚举值按设计冻结（0..10，只能追加不能重排）");

  evs::upgrade::Phase parsed = evs::upgrade::Phase::kIdle;
  Check(evs::upgrade::ParsePhase("rolling_back", &parsed) &&
            parsed == evs::upgrade::Phase::kRollingBack,
        "ParsePhase 认得小写 rolling_back");
  Check(evs::upgrade::ParsePhase("DOWNLOADING", &parsed) &&
            parsed == evs::upgrade::Phase::kDownloading,
        "ParsePhase 认得大写 DOWNLOADING");
  Check(!evs::upgrade::ParsePhase("bogus", &parsed), "ParsePhase 拒绝未知字符串");

  Check(evs::upgrade::IsTerminal(evs::upgrade::Phase::kCommitted) &&
            evs::upgrade::IsTerminal(evs::upgrade::Phase::kFailed) &&
            evs::upgrade::IsTerminal(evs::upgrade::Phase::kRecovery) &&
            !evs::upgrade::IsTerminal(evs::upgrade::Phase::kDownloading),
        "IsTerminal 只认 COMMITTED / FAILED / RECOVERY");

  // 原因码必须与 §9.3 表逐字一致（云侧按字符串归类，拼错等于丢告警）
  Check(std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kNet)) == "E_NET" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kHttp)) ==
                "E_HTTP" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kHash)) ==
                "E_HASH" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kSig)) ==
                "E_SIG" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kSchema)) ==
                "E_SCHEMA" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kHw)) == "E_HW" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kAbi)) ==
                "E_ABI" &&
            std::string(evs::upgrade::ToString(
                evs::upgrade::ErrorCode::kDowngrade)) == "E_DOWNGRADE" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kMinFrom)) ==
                "E_MIN_FROM" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kSpace)) ==
                "E_SPACE" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kApply)) ==
                "E_APPLY" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kHealth)) ==
                "E_HEALTH" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kRollback)) ==
                "E_ROLLBACK" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kBusy)) ==
                "E_BUSY" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kRecovery)) ==
                "E_RECOVERY" &&
            std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kConfig)) ==
                "E_CONFIG",
        "ErrorCode 16 个正式码与 §9.3 表逐字一致");
  Check(std::string(evs::upgrade::ToString(evs::upgrade::ErrorCode::kNotImpl)) ==
            "E_NOTIMPL",
        "骨架期临时码 E_NOTIMPL 存在（P2 补齐后必须删除）");

  Check(evs::upgrade::NowMs() > 1600000000000LL, "NowMs 返回毫秒时间戳");
  Check(!evs::upgrade::FormatTimeMs(evs::upgrade::NowMs()).empty(),
        "FormatTimeMs 能格式化");
}

void TestVersionCompare() {
  std::cout << "---- 2. semver 比较 ----" << std::endl;
  Check(evs::upgrade::CompareVersion("1.4.2", "1.4.1") == 1, "1.4.2 > 1.4.1");
  Check(evs::upgrade::CompareVersion("1.4.10", "1.4.9") == 1,
        "1.4.10 > 1.4.9（按数字比，不是字符串比）");
  Check(evs::upgrade::CompareVersion("2.0.0", "1.99.99") == 1, "2.0.0 > 1.99.99");
  Check(evs::upgrade::CompareVersion("1.4.2", "1.4.2") == 0, "同版本 == 0");
  Check(evs::upgrade::CompareVersion("1.3.0", "1.4.1") == -1, "1.3.0 < 1.4.1");
  Check(evs::upgrade::CompareVersion("1.4", "1.4.1") == 2,
        "两段版本号被判非法（返回 2）");
  Check(evs::upgrade::CompareVersion("1.4.2-rc1", "1.4.2") == 2,
        "带后缀的版本被拒（只认 3~5 段纯数字）");
  Check(evs::upgrade::CompareVersion("a.b.c", "1.0.0") == 2, "非数字版本被拒");

  // ---- 3~5 段：第 4/5 段是构建自动追加的「日期 + 时分秒」（manifest.cpp SplitVersion）
  // 为什么要支持到 5 段：同一语义版本重出包（只改配置 / 只修一个 bug）时版本号必须变，
  // 否则 CheckManifest 里 cmp==0 会按「重复下发」拒掉，新包永远上不去。
  Check(evs::upgrade::CompareVersion("1.00.00.20261204.183211", "1.00.00") == 1,
        "5 段 > 同语义的 3 段（短的一侧按 0 补齐再比）");
  Check(evs::upgrade::CompareVersion("1.0.0.0.0", "1.0.0") == 0,
        "补齐后相等 → 0（1.0.0 与 1.0.0.0.0 是同一个版本）");
  Check(evs::upgrade::CompareVersion("1.00.00.20261204.183211",
                                     "1.00.00.20261204.183210") == 1,
        "同语义版本按构建戳分先后（重出包能判出新的那个）");
  Check(evs::upgrade::CompareVersion("1.00.01.20260101.000000",
                                     "1.00.00.20261204.183211") == 1,
        "语义版本优先于构建戳：1.00.01 早构建也大于 1.00.00 晚构建");
  Check(evs::upgrade::CompareVersion("1.0.0.0.0.0", "1.0.0") == 2,
        "6 段被拒（上限 5 段：再长只会让目录名/包名看花眼）");
  Check(evs::upgrade::CompareVersion("1.0.0.2026120418", "1.0.0") == 2,
        "某段超 9 位被拒（与 SplitVersion 的段长上限一致）");
}


// 无 files / rollback 的最小合法清单：结构类错误用例都在它后面拼
std::string BaseNoFiles() {
  return "{ \"schema\": 1, \"version\": \"1.4.2\", \"git_commit\": \"abc\", "
         "\"built_at\": \"2026-11-20T02:10:00Z\", "
         "\"target\": {\"hw\": \"rk3588\", \"abi\": \"glibc-2.35\", "
         "\"min_from\": \"1.3.0\"}, "
         "\"payload_sha256\": "
         "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\", "
         "\"size_bytes\": 1024";
}

std::string ReplaceOnce(const std::string &text, const std::string &from,
                        const std::string &to) {
  std::string out = text;
  const size_t pos = out.find(from);
  if (pos != std::string::npos) out.replace(pos, from.size(), to);
  return out;
}

void TestManifestParse() {
  std::cout << "---- 3. manifest 解析 ----" << std::endl;
  using evs::upgrade::ErrorCode;

  evs::upgrade::Manifest m;
  ErrorCode code = ErrorCode::kNone;
  std::string err;
  Check(evs::upgrade::ParseManifest(GoodManifestText(), &m, &code, &err),
        "合法清单解析成功");
  Check(m.version == "1.4.2" && m.git_commit == "422b2c4" &&
            m.hw == "rk3588" && m.abi == "glibc-2.35" &&
            m.min_from == "1.3.0" && m.size_bytes == 48219136,
        "字段取值正确");
  Check(m.files.size() == 2 && m.files[0].path == "bin/evs_media" &&
            m.files[0].mode == "0755" && m.files[1].mode.empty(),
        "files[] 解析（缺 mode 时为空）");
  Check(m.keep_versions == 3 && m.boot_count_max == 5, "rollback 段覆盖默认值");

  const std::string round = evs::upgrade::ManifestToJson(m);
  evs::upgrade::Manifest m2;
  Check(evs::upgrade::ParseManifest(round, &m2, &code, &err) &&
            m2.version == m.version && m2.files.size() == m.files.size() &&
            m2.keep_versions == m.keep_versions,
        "ManifestToJson → ParseManifest 往返一致（release 内留档用）");

  // ---- 字段类错误：每一条都必须被拒，且错误串能指到具体字段 ----
  const std::string good = GoodManifestText();
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"schema\": 1", "\"schema\": 2"), &m2, &code, &err) &&
            code == ErrorCode::kSchema && err.find("schema=2") != std::string::npos,
        "schema=2 → E_SCHEMA，提示不认识该格式版本");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"version\": \"1.4.2\"", "\"version\": \"1.4\""), &m2,
            &code, &err) &&
            code == ErrorCode::kSchema,
        "version 两段 → E_SCHEMA");
  // 5 段版本（make package 的产物格式）必须被清单接受，否则整条 OTA 链路断在第一步
  Check(evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"version\": \"1.4.2\"",
                        "\"version\": \"1.00.00.20261204.183211\""),
            &m2, &code, &err) &&
            m2.version == "1.00.00.20261204.183211",
        "version 5 段（语义版本 + 构建戳）→ 接受");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"version\": \"1.4.2\"",
                        "\"version\": \"1.0.0.0.0.0\""),
            &m2, &code, &err) &&
            code == ErrorCode::kSchema,
        "version 6 段 → E_SCHEMA（超过 5 段上限）");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "  \"git_commit\": \"422b2c4\",\n", ""), &m2, &code,
            &err) &&
            code == ErrorCode::kSchema && err.find("git_commit") != std::string::npos,
        "缺 git_commit → E_SCHEMA（错误串带字段名）");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"abi\": \"glibc-2.35\", ", ""), &m2, &code, &err) &&
            code == ErrorCode::kSchema && err.find("target.abi") != std::string::npos,
        "缺 target.abi → E_SCHEMA（错误串带 target.abi）");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good,
                        "9f2c8e1d0b3a4c5e6f708192a3b4c5d6e7f8091a2b3c4d5e6f708192a3b4c5d6",
                        "zz2c8e1d0b3a4c5e6f708192a3b4c5d6e7f8091a2b3c4d5e6f708192a3b4c5d6"),
            &m2, &code, &err) &&
            code == ErrorCode::kSchema &&
            err.find("payload_sha256") != std::string::npos,
        "payload_sha256 非十六进制 → E_SCHEMA");
  Check(!evs::upgrade::ParseManifest(
            ReplaceOnce(good, "\"size_bytes\": 48219136", "\"size_bytes\": 0"), &m2,
            &code, &err) &&
            code == ErrorCode::kSchema && err.find("size_bytes") != std::string::npos,
        "size_bytes=0 → E_SCHEMA（下载前就要能判）");
}


void TestManifestStructure() {
  std::cout << "---- 3b. manifest 结构与路径安全 ----" << std::endl;
  using evs::upgrade::ErrorCode;
  evs::upgrade::Manifest m;
  ErrorCode code = ErrorCode::kNone;
  std::string err;

  Check(evs::upgrade::ParseManifest(BaseNoFiles() + "}", &m, &code, &err) &&
            m.files.empty() && m.keep_versions == 2 && m.boot_count_max == 3,
        "files / rollback 都是选填；缺省 keep_versions=2 boot_count_max=3");
  Check(!evs::upgrade::ParseManifest(BaseNoFiles() + ", \"files\": 7}", &m, &code,
                                     &err) &&
            code == ErrorCode::kSchema && err.find("files") != std::string::npos,
        "files 不是数组 → E_SCHEMA");
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"files\": [{\"path\": \"../etc/passwd\", \"sha256\": "
                "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]}",
            &m, &code, &err) &&
            code == ErrorCode::kSchema && err.find("'..'") != std::string::npos,
        "files[].path 含 '..' → 拒绝（防解包穿越，§8.1）");
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"files\": [{\"path\": \"/etc/passwd\", \"sha256\": "
                "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]}",
            &m, &code, &err) &&
            code == ErrorCode::kSchema && err.find("绝对路径") != std::string::npos,
        "files[].path 是绝对路径 → 拒绝");
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"files\": [{\"path\": \"bin/x\", \"sha256\": \"abc\"}]}", &m, &code,
            &err) &&
            code == ErrorCode::kSchema,
        "files[].sha256 长度不对 → E_SCHEMA");
  Check(!evs::upgrade::ParseManifest(BaseNoFiles() + ", \"rollback\": 5}", &m, &code,
                                     &err) &&
            code == ErrorCode::kSchema,
        "rollback 不是对象 → E_SCHEMA");
  Check(!evs::upgrade::ParseManifest("not json", &m, &code, &err) &&
            code == ErrorCode::kSchema,
        "非 JSON → E_SCHEMA（不抛异常）");
  Check(!evs::upgrade::ParseManifest("[]", &m, &code, &err) &&
            code == ErrorCode::kSchema,
        "根节点不是对象 → E_SCHEMA");
  Check(evs::upgrade::ParseManifest(
            BaseNoFiles() + ", \"rollback\": {\"keep_versions\": 0}}", &m, &code,
            &err) &&
            m.keep_versions == 2,
        "rollback.keep_versions=0 越界 → 回落默认 2（不为配置细节整包作废）");

  // ---- M3：kind / component / abi_stamp / requires ----
  Check(evs::upgrade::ParseManifest(BaseNoFiles() + "}", &m, &code, &err) &&
            m.kind == "full" && m.component.empty() && m.requires.empty(),
        "缺 kind → 整包（老清单一个字节都不用改）");
  Check(evs::upgrade::ParseManifest(
            BaseNoFiles() + ", \"kind\": \"component\", \"component\": \"comm\"}",
            &m, &code, &err) &&
            m.kind == "component" && m.component == "comm",
        "kind=component + component 解析正确");
  Check(!evs::upgrade::ParseManifest(BaseNoFiles() + ", \"kind\": \"component\"}",
                                     &m, &code, &err) &&
            code == ErrorCode::kSchema && err.find("component") != std::string::npos,
        "kind=component 但没写 component → E_SCHEMA（不知道该覆盖哪棵子树）");
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"kind\": \"component\", \"component\": \"../media\"}",
            &m, &code, &err) &&
            code == ErrorCode::kSchema,
        "component 含 '..' → E_SCHEMA（组件名会拼进 releases 路径）");
  Check(!evs::upgrade::ParseManifest(BaseNoFiles() + ", \"kind\": \"patch\"}", &m,
                                     &code, &err) &&
            code == ErrorCode::kSchema && err.find("kind") != std::string::npos,
        "kind 取值不认识 → E_SCHEMA");
  Check(!evs::upgrade::ParseManifest(BaseNoFiles() + ", \"abi_stamp\": \"abc\"}",
                                     &m, &code, &err) &&
            code == ErrorCode::kSchema && err.find("abi_stamp") != std::string::npos,
        "abi_stamp 不是 64 位十六进制 → E_SCHEMA");
  {
    const std::string ok = BaseNoFiles() +
                           ", \"kind\": \"component\", \"component\": \"comm\", "
                           "\"proto_ver\": 2, \"abi_stamp\": \"" +
                           std::string(64, 'a') +
                           "\", \"requires\": [{\"component\": \"media\", "
                           "\"abi_stamp\": \"" +
                           std::string(64, 'b') + "\"}]}";
    Check(evs::upgrade::ParseManifest(ok, &m, &code, &err) && m.proto_ver == 2 &&
              m.abi_stamp == std::string(64, 'a') && m.requires.size() == 1 &&
              m.requires[0].component == "media",
          "proto_ver / abi_stamp / requires 全解析");
    // 序列化 → 再解析必须一致（发布侧写清单走的就是这条路）
    evs::upgrade::Manifest m2;
    Check(evs::upgrade::ParseManifest(evs::upgrade::ManifestToJson(m), &m2, &code,
                                      &err) &&
              m2.kind == m.kind && m2.component == m.component &&
              m2.proto_ver == m.proto_ver && m2.abi_stamp == m.abi_stamp &&
              m2.requires.size() == 1,
          "ManifestToJson → ParseManifest 往返不丢 M3 字段");
  }
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"kind\": \"component\", \"component\": \"comm\", "
                "\"requires\": [{\"component\": \"media\"}]}",
            &m, &code, &err) &&
            code == ErrorCode::kSchema &&
            err.find("abi_stamp") != std::string::npos,
        "requires[] 缺 abi_stamp → E_SCHEMA（比对不了就别假装有依赖约束）");
  Check(!evs::upgrade::ParseManifest(
            BaseNoFiles() +
                ", \"kind\": \"component\", \"component\": \"comm\", "
                "\"requires\": [{\"component\": \"comm\", \"abi_stamp\": \"" +
                std::string(64, 'c') + "\"}]}",
            &m, &code, &err) &&
            code == ErrorCode::kSchema,
        "requires 指向本包自己的组件 → E_SCHEMA（自己依赖自己永远对不上）");
}


void TestCompatibility() {
  std::cout << "---- 4. 兼容性 / 防降级 ----" << std::endl;
  using evs::upgrade::ErrorCode;

  evs::upgrade::Manifest m;
  ErrorCode code = ErrorCode::kNone;
  std::string err;
  if (!evs::upgrade::ParseManifest(GoodManifestText(), &m, &code, &err)) {
    Check(false, "兼容性用例前置：合法清单解析失败");
    return;
  }

  evs::upgrade::ManifestContext ctx;
  ctx.hw = "rk3588";
  ctx.abi = "glibc-2.35";
  ctx.current_version = "1.4.1";
  Check(evs::upgrade::CheckManifest(m, ctx, &code, &err) && code == ErrorCode::kNone,
        "1.4.1 → 1.4.2 放行");

  ctx.hw = "rk3568";
  Check(!evs::upgrade::CheckManifest(m, ctx, &code, &err) && code == ErrorCode::kHw,
        "target.hw 不符 → E_HW");
  ctx.hw = "rk3588";

  ctx.abi = "glibc-2.31";
  Check(!evs::upgrade::CheckManifest(m, ctx, &code, &err) && code == ErrorCode::kAbi,
        "target.abi 不符 → E_ABI（换过 rootfs 的包）");
  ctx.abi = "glibc-2.35";

  ctx.current_version = "1.4.2";
  Check(!evs::upgrade::CheckManifest(m, ctx, &code, &err) &&
            code == ErrorCode::kDowngrade && err.find("相同") != std::string::npos,
        "同版本 → E_DOWNGRADE（上层按重复下发处理）");

  ctx.current_version = "1.5.0";
  Check(!evs::upgrade::CheckManifest(m, ctx, &code, &err) &&
            code == ErrorCode::kDowngrade,
        "降级 → E_DOWNGRADE");
  ctx.allow_downgrade = true;
  Check(evs::upgrade::CheckManifest(m, ctx, &code, &err),
        "allow_downgrade=true 时降级放行（仅调试用）");
  ctx.allow_downgrade = false;

  ctx.current_version = "1.2.0";
  Check(!evs::upgrade::CheckManifest(m, ctx, &code, &err) &&
            code == ErrorCode::kMinFrom,
        "源版本低于 min_from=1.3.0 → E_MIN_FROM");

  ctx.current_version = "";
  Check(evs::upgrade::CheckManifest(m, ctx, &code, &err),
        "首装（current 为空）不做版本比较，只校验 hw/abi");

  ctx.current_version = "1.4.1";
  ctx.abi = "";
  Check(evs::upgrade::CheckManifest(m, ctx, &code, &err),
        "abi 配空 = 不校验（开发机调试用）");

  // ---- 单组件：组件自身版本判重（2026-12-04「每个进程一个版本号」）----
  // 这一组盯的是：整包版本带构建戳、永远「更新」，所以判重只能靠组件版本。
  {
    evs::upgrade::Manifest cm = m;   // 复用上面解析好的合法清单，只改单组件相关字段
    cm.kind = "component";
    cm.component = "media";
    cm.component_version = "1.02.01";

    evs::upgrade::ManifestContext cctx;   // 全新上下文，不受上面改过的字段影响
    cctx.hw = "rk3588";
    cctx.abi = "glibc-2.35";
    cctx.current_version = "1.4.1";
    cctx.installed_component_version = "1.02.00";
    Check(evs::upgrade::CheckManifest(cm, cctx, &code, &err) &&
              code == ErrorCode::kNone,
          "组件 1.02.00 → 1.02.01 放行（整包版本也更大）");

    cctx.installed_component_version = "1.02.01";
    Check(!evs::upgrade::CheckManifest(cm, cctx, &code, &err) &&
              code == ErrorCode::kDowngrade &&
              err.find("已是 1.02.01") != std::string::npos,
          "组件版本没变 → E_DOWNGRADE（上层当重复下发：不下载、不停服、不切链）");

    cctx.installed_component_version = "1.03.00";
    Check(!evs::upgrade::CheckManifest(cm, cctx, &code, &err) &&
              code == ErrorCode::kDowngrade &&
              err.find("低于设备已装") != std::string::npos,
          "组件降级 → E_DOWNGRADE");

    cctx.allow_downgrade = true;
    Check(evs::upgrade::CheckManifest(cm, cctx, &code, &err),
          "allow_downgrade=true 时组件降级放行（仅调试用）");

    // 关键不变量：组件判定发生在整包 cmp **之前**。这里整包 1.0.0 → 1.4.2 明明是升级，
    // 但组件版本没变，必须先按「重复下发」拦下 —— 否则单组件包每次都要白下一次。
    cctx.allow_downgrade = false;
    cctx.installed_component_version = "1.02.01";
    cctx.current_version = "1.0.0";
    Check(!evs::upgrade::CheckManifest(cm, cctx, &code, &err) &&
              err.find("组件版本未变") != std::string::npos,
          "整包版本更大时也先按组件版本判重（不然后者永远判不出来）");

    // 设备侧读不到组件版本（2026-12-04 之前的老包 abi.json 没有 version）→
    // 跳过组件判定，退化成只看整包版本：行为与加这个字段之前完全一致，不误拒。
    cctx.installed_component_version.clear();
    cctx.current_version = "1.4.1";
    Check(evs::upgrade::CheckManifest(cm, cctx, &code, &err),
          "设备侧没有组件版本（老包）→ 跳过判重，只按整包版本判");

    // component_version 的格式必须当场拒：写成 2 段就去判重，等于比较一个假版本号
    evs::upgrade::Manifest bad = cm;
    bad.component_version = "1.2";
    evs::upgrade::Manifest dummy;
    Check(!evs::upgrade::ParseManifest(evs::upgrade::ManifestToJson(bad), &dummy,
                                       &code, &err) &&
              code == ErrorCode::kSchema,
          "component_version 只有 2 段 → E_SCHEMA（宁可拒，不悄悄不判重）");

    // 往返：序列化 → 解析，component_version 不能丢（丢了设备侧就静默退化）
    evs::upgrade::Manifest back;
    Check(evs::upgrade::ParseManifest(evs::upgrade::ManifestToJson(cm), &back,
                                      &code, &err) &&
              back.component_version == "1.02.01" && back.component == "media",
          "清单往返保留 component_version / component");
  }
}


void TestCrypto(const std::string &root) {
  std::cout << "---- 5. SHA-256 ----" << std::endl;
  std::string hex_abc;
  std::string hex_empty;
  Check(evs::upgrade::Sha256Bytes("abc", 3, &hex_abc) &&
            hex_abc ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "sha256(\"abc\") 命中已知向量");
  Check(evs::upgrade::Sha256Bytes("", 0, &hex_empty) &&
            hex_empty ==
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "sha256(\"\") 命中已知向量");

  const std::string f = root + "/abc.txt";
  std::string err;
  Check(WriteText(f, "abc"), "写临时文件 abc.txt");
  std::string fhex;
  Check(evs::upgrade::Sha256File(f, &fhex, &err) && fhex == hex_abc,
        "Sha256File 与 Sha256Bytes(\"abc\") 一致");
  Check(!evs::upgrade::Sha256File(root + "/missing.txt", &fhex, &err),
        "文件不存在 → 返回 false（不崩、不抛）");
  Check(evs::upgrade::HexEqual("ABCDEF", "abcdef"), "HexEqual 大小写不敏感");
  Check(!evs::upgrade::HexEqual("abcd", "abce"), "HexEqual 内容不同 → false");
  Check(!evs::upgrade::HexEqual("ab", "abc"), "HexEqual 长度不同 → false");
}

// argv 传入的密钥/清单；缺省则只跑反例
void TestSignature(const std::string &pub_pem, const std::string &pub_raw,
                   const std::string &manifest_path, const std::string &sig_path) {
  std::cout << "---- 6. Ed25519 验签 ----" << std::endl;
  std::string err;

  if (!pub_pem.empty()) {
    Check(evs::upgrade::VerifyManifestSignature(pub_pem, manifest_path, sig_path,
                                                &err),
          "正例（PEM 公钥）：签名与清单匹配 → 通过");
    if (!pub_raw.empty())
      Check(evs::upgrade::VerifyManifestSignature(pub_raw, manifest_path, sig_path,
                                                  &err),
            "正例（32 字节裸公钥）：同一条签名 → 通过");

    std::string text;
    Check(evs::upgrade::ReadFileBytes(manifest_path, &text, &err), "读回清单原文");
    std::string sig;
    evs::upgrade::ReadFileBytes(sig_path, &sig, &err);

    std::string tampered = text;
    if (!tampered.empty())
      tampered[0] = (tampered[0] == 'x') ? 'y' : 'x';
    Check(!evs::upgrade::VerifyEd25519(pub_pem, tampered, sig, &err),
          "反例：清单被改一个字节 → 验签失败（整条信任链的根）");
    Check(!evs::upgrade::VerifyEd25519(pub_pem, text, std::string(64, 'x'), &err),
          "反例：签名内容不对 → 失败");
    Check(!evs::upgrade::VerifyEd25519(pub_pem, text, sig.substr(0, 32), &err) &&
              err.find("64") != std::string::npos,
          "反例：签名只有 32 字节 → 明确报「不是 64 字节」");
    Check(!evs::upgrade::VerifyManifestSignature(pub_pem, manifest_path,
                                                 manifest_path + ".nope", &err),
          "反例：签名文件不存在 → 失败");
  } else {
    std::cout << "[SKIP] 没给密钥/清单参数（run_t7_upgrade.sh 会自动生成）"
              << std::endl;
  }

  Check(!evs::upgrade::VerifyEd25519("/nonexistent/ota_ed25519.pub", "x",
                                     std::string(64, 'a'), &err),
        "公钥不存在 → 失败（绝不降级为「跳过验签」，§10.2）");
}


void TestSlots(const std::string &root) {
  std::cout << "---- 7. 槽位 / 原子写 ----" << std::endl;
  evs::upgrade::SlotConfig cfg;
  cfg.install_root = root + "/opt";
  cfg.data_root = root + "/data";
  evs::upgrade::SlotManager slots(cfg);
  std::string err;

  Check(slots.EnsureLayout(&err), "EnsureLayout 建出 releases/.staging/ota/state/logs");
  Check(Exists(slots.releases_dir()) && Exists(slots.staging_dir()) &&
            Exists(slots.download_dir()) && Exists(slots.logs_dir()),
        "四个关键目录都在");
  Check(slots.state_file() == root + "/data/state/upgrade.json",
        "状态文件路径 = data_root/state/upgrade.json（§4.2）");

  Check(evs::upgrade::MakeDirs(slots.release_dir("1.4.1"), &err) &&
            evs::upgrade::MakeDirs(slots.release_dir("1.4.2"), &err),
        "建两个 release 目录（模拟已安装 + 新解包）");

  std::string ver;
  Check(slots.ReadCurrentVersion(&ver, &err) && ver.empty(),
        "没有 current 指针 → 返回空串而不是报错（首装状态）");

  Check(slots.SwitchCurrent("1.4.1", true, &err), "首次切 current → 1.4.1");
  Check(slots.ReadCurrentVersion(&ver, &err) && ver == "1.4.1", "current = 1.4.1");
  std::string prev;
  Check(slots.ReadPreviousVersion(&prev, &err) && prev.empty(),
        "首次切换不写 previous（没有旧版本可指）");

  Check(slots.SwitchCurrent("1.4.2", true, &err), "切 current → 1.4.2（保留 previous）");
  Check(slots.ReadCurrentVersion(&ver, &err) && ver == "1.4.2", "current = 1.4.2");
  Check(slots.ReadPreviousVersion(&prev, &err) && prev == "1.4.1", "previous = 1.4.1");
  Check(!Exists(slots.current_link() + ".tmp"), "换链后不留 .tmp（rename 是原子的）");

  Check(!slots.SwitchCurrent("9.9.9", true, &err),
        "切到不存在的 release → 失败（不会留下坏指针）");
  Check(slots.ReadCurrentVersion(&ver, &err) && ver == "1.4.2",
        "失败后 current 仍是 1.4.2（原子性）");

  // ---- 状态文件往返（掉电恢复的唯一依据）----
  evs::upgrade::UpgradeState st;
  Check(slots.ReadState(&st, &err) && st.phase == evs::upgrade::Phase::kIdle,
        "没有状态文件 → 按 IDLE 处理（不是错误）");
  st.phase = evs::upgrade::Phase::kHealthChecking;
  st.from = "1.4.1";
  st.to = "1.4.2";
  st.boot_count = 2;
  st.percent = 42;
  Check(slots.WriteState(st, &err), "写状态（原子：tmp → fsync → rename → fsync dir）");
  evs::upgrade::UpgradeState st2;
  Check(slots.ReadState(&st2, &err) &&
            st2.phase == evs::upgrade::Phase::kHealthChecking &&
            st2.boot_count == 2 && st2.from == "1.4.1" && st2.to == "1.4.2" &&
            st2.percent == 42,
        "状态往返一致（phase/from/to/boot_count/percent）");
  Check(st2.updated_at_ms > 0, "状态里带 updated_at_ms");

  // ---- 原子写文件 ----
  const std::string f = root + "/data/logs/atomic.txt";
  Check(evs::upgrade::WriteFileAtomic(f, "hello", &err), "WriteFileAtomic 写文件");
  std::string text;
  Check(evs::upgrade::ReadFileBytes(f, &text, &err) && text == "hello", "内容正确");
  Check(evs::upgrade::WriteFileAtomic(f, "hello2", &err) &&
            evs::upgrade::ReadFileBytes(f, &text, &err) && text == "hello2",
        "覆盖写也走同一条原子路径");
  Check(!Exists(f + ".tmp"), "成功后不留 .tmp");

  Check(evs::upgrade::FreeSpaceMbOf(root) > 0, "FreeSpaceMbOf 能读到剩余空间");
  Check(evs::upgrade::DirName("/a/b/c") == "/a/b" &&
            evs::upgrade::DirName("a.txt") == "." &&
            evs::upgrade::DirName("/a") == "/",
        "DirName 边界（绝对 / 相对 / 单段）");

  // ---- 7b. 解包 / 逐文件校验 / 晋升（P2 补齐，不再是桩）----
  evs::upgrade::ErrorCode code = evs::upgrade::ErrorCode::kNone;
  const std::string pkgroot = root + "/pkg";
  Check(evs::upgrade::MakeDirs(pkgroot + "/bin", &err) &&
            evs::upgrade::MakeDirs(pkgroot + "/lib", &err),
        "准备包内容目录（bin/ + lib/）");
  Check(WriteText(pkgroot + "/bin/evs_media", "#!/bin/sh\necho media\n") &&
            WriteText(pkgroot + "/lib/libcommon_api.so", "ELF-FAKE-COMMON"),
        "写 payload 文件");

  // 两层打包：内层 payload.tar.gz（实体）+ 外层包（manifest + 内层）
  const std::string inner_tgz = root + "/payload.tar.gz";
  const std::string outer_dir = root + "/outer";
  const std::string pkg = root + "/evs-app-1.4.3-rk3588.tar.gz";
  Check(evs::upgrade::MakeDirs(outer_dir, &err), "建外层目录");
  Check(std::system(("tar -czf '" + inner_tgz + "' -C '" + pkgroot + "' .").c_str()) == 0,
        "打内层 payload.tar.gz");
  Check(std::system(("mv '" + inner_tgz + "' '" + outer_dir + "/payload.tar.gz'").c_str()) == 0,
        "内层包放进外层目录");
  Check(WriteText(outer_dir + "/manifest.json", GoodManifestText()),
        "外层放 manifest.json");
  Check(std::system(("tar -czf '" + pkg + "' -C '" + outer_dir + "' .").c_str()) == 0,
        "打外层包（设备侧用 tar -xf，压缩算法自动识别）");

  Check(!slots.ExtractPackage(pkg, "1.4", &code, &err) &&
            code == evs::upgrade::ErrorCode::kApply,
        "版本号不是 3~5 段纯数字 → E_APPLY（它会拼进目录名，必须先拦）");
  Check(!slots.ExtractPackage(root + "/nope.tar.gz", "1.4.3", &code, &err) &&
            code == evs::upgrade::ErrorCode::kApply,
        "包不存在 → E_APPLY");
  Check(slots.ExtractPackage(pkg, "1.4.3", &code, &err) &&
            code == evs::upgrade::ErrorCode::kNone,
        "解包成功（外层 + 内层 payload.tar.gz 两跳）");
  const std::string staged = slots.staged_dir("1.4.3");
  Check(Exists(staged + "/bin/evs_media") &&
            Exists(staged + "/lib/libcommon_api.so"),
        "解出的目录结构 = 包内原样");
  Check(!Exists(staged + "/payload.tar.gz"), "内层 payload.tar.gz 已展开并删除");
  Check(!Exists(slots.staged_tmp_dir("1.4.3")), "成功后不留 .tmp 暂存目录");

  // ---- 逐文件校验：sha256 / mode / 白名单 ----
  std::vector<evs::upgrade::ManifestFile> files;
  {
    evs::upgrade::ManifestFile a;
    a.path = "bin/evs_media";
    a.mode = "0755";
    evs::upgrade::ManifestFile b;
    b.path = "lib/libcommon_api.so";
    b.mode = "0644";
    std::string e2;
    Check(evs::upgrade::Sha256File(staged + "/bin/evs_media", &a.sha256, &e2) &&
              evs::upgrade::Sha256File(staged + "/lib/libcommon_api.so", &b.sha256, &e2),
          "算解出文件的真实 sha256（当作清单值）");
    files.push_back(a);
    files.push_back(b);
  }
  Check(slots.VerifyStagedFiles("1.4.3", files, &code, &err) &&
            code == evs::upgrade::ErrorCode::kNone,
        "逐文件校验通过（sha256 + mode + 白名单）");
  {
    struct stat st;
    mode_t m = 0;
    if (::stat((staged + "/bin/evs_media").c_str(), &st) == 0) m = st.st_mode & 07777;
    Check(m == 0755, "可执行位被纠正成清单里的 0755（权限错了 evs_media 起不来）");
  }
  {
    std::vector<evs::upgrade::ManifestFile> bad = files;
    bad[0].sha256 = std::string(64, 'a');
    Check(!slots.VerifyStagedFiles("1.4.3", bad, &code, &err) &&
              code == evs::upgrade::ErrorCode::kHash,
          "sha256 不符 → E_HASH");
  }
  Check(WriteText(staged + "/extra.txt", "x"), "往暂存区塞一个清单外文件");
  Check(!slots.VerifyStagedFiles("1.4.3", files, &code, &err) &&
            code == evs::upgrade::ErrorCode::kSchema,
        "清单外文件 → E_SCHEMA（清单是白名单，不是「至少包含」）");
  ::unlink((staged + "/extra.txt").c_str());
  {
    std::vector<evs::upgrade::ManifestFile> none;
    Check(slots.VerifyStagedFiles("1.4.3", none, &code, &err) &&
              err.find("跳过") != std::string::npos,
          "files 为空 → 通过但明确留痕（不静默当作「也校验了」）");
  }

  // ---- 晋升 + 清理 ----
  Check(slots.PromoteStaged("1.4.3", &code, &err), "晋升到 releases/1.4.3");
  Check(Exists(slots.release_dir("1.4.3") + "/bin/evs_media"), "release 里能看到 bin");
  Check(!Exists(staged), "暂存目录已消失（rename 不是拷贝）");
  Check(slots.SwitchCurrent("1.4.3", true, &err), "current → 1.4.3（previous → 1.4.2）");
  Check(slots.PruneOldReleases(&err), "PruneOldReleases 成功");
  Check(!Exists(slots.release_dir("1.4.1")), "最老版本被清理");
  Check(Exists(slots.release_dir("1.4.2")) && Exists(slots.release_dir("1.4.3")),
        "current / previous 永不删（回滚的最后一条腿）");
}


// 7c. systemd 控制：用**假 systemctl 脚本**验证顺序与反补，绝不碰真实服务。
//
// 为什么必须假：本机真的装着 evs-media/evs-comm，测试里真 stop 一下就把用户的
// 业务进程停了。假脚本还能稳定构造"第 N 步失败"这种真机上极难复现的时序。
void TestServiceControl(const std::string &root) {
  std::cout << "---- 7c. systemd 控制（假 systemctl）----" << std::endl;

  Check(evs::upgrade::IsSafeUnitName("evs-media.service"),
        "单元名规则：接受 evs-media.service");
  Check(!evs::upgrade::IsSafeUnitName("sshd.service"),
        "单元名规则：拒绝 sshd.service（白名单第一道）");
  Check(!evs::upgrade::IsSafeUnitName("evs-media.service; rm -rf /"),
        "单元名规则：拒绝注入串");
  Check(!evs::upgrade::IsSafeUnitName("evs-.service"), "单元名规则：拒绝空名字");

  const std::string log = root + "/ctl.log";
  const std::string fake = root + "/fake_systemctl.sh";
  const std::string script =
      "#!/bin/sh\n"
      "echo \"$*\" >> '" + log + "'\n"
      "if [ -n \"$FAKE_FAIL_UNIT\" ]; then\n"
      "  case \"$*\" in *\"$FAKE_FAIL_UNIT\"*) echo fake-failure >&2; exit 1;; esac\n"
      "fi\n"
      "if [ \"$1\" = show ]; then\n"
      "  case \"$3\" in ActiveState) echo active ;; NRestarts) echo 0 ;; *) echo 0 ;; esac\n"
      "fi\n"
      "exit 0\n";
  Check(WriteText(fake, script) && ::chmod(fake.c_str(), 0755) == 0,
        "写一个可执行的假 systemctl（记录 argv 到日志）");

  evs::upgrade::ServiceControlConfig cfg;
  cfg.systemctl_bin = fake;
  cfg.allowed_units.push_back("evs-media.service");
  cfg.allowed_units.push_back("evs-comm.service");
  evs::upgrade::ServiceController ctl(cfg);

  std::string err;
  bool active = false;
  Check(ctl.IsActive("evs-media.service", &active, &err) && active,
        "IsActive：ActiveState=active 解析正确");
  int restarts = -1;
  Check(ctl.Restarts("evs-media.service", &restarts, &err) && restarts == 0,
        "NRestarts 解析正确");
  Check(!ctl.Stop("evs-camera.service", 1, &err) &&
            err.find("白名单") != std::string::npos,
        "不在 services.allowed 里的单元 → 拒绝（白名单第二道）");

  // 启动顺序 = [media, comm] → 停服必须逆序（先 comm），起服必须正序（先 media）
  std::vector<std::string> units;
  units.push_back("evs-media.service");
  units.push_back("evs-comm.service");
  ::unlink(log.c_str());
  Check(ctl.StopAll(units, 1, &err), "StopAll 成功（无失败）");
  Check(ctl.StartAll(units, 1, &err), "StartAll 成功（无失败）");
  std::string text;
  evs::upgrade::ReadFileBytes(log, &text, &err);
  {
    const size_t stop_comm = text.find("stop evs-comm.service");
    const size_t stop_media = text.find("stop evs-media.service");
    Check(stop_comm != std::string::npos && stop_media != std::string::npos &&
              stop_comm < stop_media,
          "停服逆序：comm 先于 media（下游先停，不留半停中间态）");
    const size_t start_media = text.find("start evs-media.service");
    const size_t start_comm = text.find("start evs-comm.service");
    Check(start_media != std::string::npos && start_comm != std::string::npos &&
              start_media < start_comm,
          "起服正序：media 先于 comm");
  }

  // 停到一半失败 → 必须把已停的起回来（否则设备永久半停）
  ::unlink(log.c_str());
  ::setenv("FAKE_FAIL_UNIT", "evs-media.service", 1);
  const bool stopped = ctl.StopAll(units, 1, &err);
  ::unsetenv("FAKE_FAIL_UNIT");
  Check(!stopped && err.find("回滚") != std::string::npos,
        "StopAll 中途失败 → 自动反补并如实报错（不会静默半停）");
  text.clear();
  evs::upgrade::ReadFileBytes(log, &text, &err);
  Check(text.find("start evs-comm.service") != std::string::npos,
        "反补真的执行了：已停下的 comm 被起回");

  // 起服失败 → 把已起的停回去
  ::unlink(log.c_str());
  ::setenv("FAKE_FAIL_UNIT", "evs-comm.service", 1);
  const bool started = ctl.StartAll(units, 1, &err);
  ::unsetenv("FAKE_FAIL_UNIT");
  Check(!started && err.find("回滚") != std::string::npos,
        "StartAll 中途失败 → 把已起的停回去并如实报错");

  evs::upgrade::ServiceControlConfig no_bin;
  no_bin.systemctl_bin = root + "/no-such-systemctl";
  evs::upgrade::ServiceController ctl2(no_bin);
  Check(!ctl2.Stop("evs-media.service", 1, &err) &&
            err.find("127") != std::string::npos,
        "systemctl 不存在 → 明确报 exit=127（不是「停服成功」）");
}

void TestFetcher(const std::string &root) {
  std::cout << "---- 8. 取数（file 源）----" << std::endl;
  const std::string src = root + "/src";
  const std::string dst = root + "/dst";
  std::string err;
  Check(evs::upgrade::MakeDirs(src, &err) && evs::upgrade::MakeDirs(dst, &err),
        "建源 / 目标目录");
  Check(WriteText(src + "/manifest.json", GoodManifestText()), "准备源文件");

  evs::upgrade::FetchConfig cfg;
  cfg.type = "file";
  cfg.base_url = src;
  cfg.retry = 1;  // 测试里不等退避
  evs::upgrade::Fetcher fetcher(cfg);

  std::string loc;
  Check(fetcher.Resolve("manifest.json", &loc, &err) &&
            loc == src + "/manifest.json",
        "Resolve 拼出 file 位置");
  Check(fetcher.Resolve("/abs/x", &loc, &err) && loc == "/abs/x",
        "绝对路径原样返回（cmd 里带显式 url）");

  std::string text;
  evs::upgrade::ErrorCode code = evs::upgrade::ErrorCode::kNone;
  Check(fetcher.FetchToString("manifest.json", &text, &code, &err) &&
            text.find("\"version\": \"1.4.2\"") != std::string::npos,
        "FetchToString 取到清单原文");
  Check(!Exists(src + "/manifest.json.part"), "取数后不留 .part");

  const std::string local_dst = dst + "/pkg.tar.gz";
  Check(fetcher.FetchToFile("manifest.json", local_dst, &code, &err) &&
            Exists(local_dst),
        "FetchToFile 拷贝到目标路径");
  Check(!Exists(local_dst + ".part"), "成功后 .part 已 rename 掉（无半成品）");

  const std::string missing_dst = dst + "/missing.bin";
  Check(!fetcher.FetchToFile("nope.bin", missing_dst, &code, &err) &&
            code == evs::upgrade::ErrorCode::kNet,
        "源文件不存在 → E_NET");
  Check(!Exists(missing_dst), "失败时不留下目标文件");

  evs::upgrade::FetchConfig empty_cfg;
  evs::upgrade::Fetcher f2(empty_cfg);
  Check(!f2.Resolve("a.json", &loc, &err),
        "base_url 为空 → Resolve 拒绝（不拼出相对垃圾路径）");
}

void TestRtsp() {
  std::cout << "---- 9. RTSP URL 与端口探活 ----" << std::endl;
  std::string host;
  std::string path;
  int port = 0;
  Check(evs::upgrade::ParseRtspUrl("rtsp://127.0.0.1:8550/live/ch0", &host, &port,
                                   &path) &&
            host == "127.0.0.1" && port == 8550 && path == "/live/ch0",
        "解析 rtsp://host:port/path");
  Check(evs::upgrade::ParseRtspUrl("rtsp://cam.local/live", &host, &port, &path) &&
            host == "cam.local" && port == 554,
        "省略端口 → 默认 554");
  Check(!evs::upgrade::ParseRtspUrl("http://127.0.0.1/x", &host, &port, &path),
        "非 rtsp:// → 拒绝");
  Check(!evs::upgrade::ParseRtspUrl("rtsp:///live", &host, &port, &path),
        "没有主机名 → 拒绝");

  // 真起一个 listen socket，验证探活能连通 / 断开后能判不可达
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  Check(fd >= 0, "创建监听 socket");
  if (fd < 0) return;
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;  // 让内核挑一个空闲端口
  bool ok = ::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0 &&
            ::listen(fd, 1) == 0;
  socklen_t len = sizeof(addr);
  ok = ok && ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0;
  Check(ok, "监听 127.0.0.1 的临时端口");

  if (ok) {
    evs::upgrade::HealthConfig hc;
    hc.rtsp_url = "rtsp://127.0.0.1:" +
                  std::to_string(static_cast<int>(ntohs(addr.sin_port))) + "/live/ch0";
    evs::upgrade::HealthChecker checker(hc);
    const evs::upgrade::HealthResult r = checker.CheckPort(2);
    Check(r.port_alive && r.ok,
          "CheckPort：有监听 → 可达（" + r.detail + "）");

    ::close(fd);
    const evs::upgrade::HealthResult r2 = checker.CheckPort(2);
    Check(!r2.port_alive && !r2.ok,
          "CheckPort：端口关掉后 → 不可达（" + r2.detail + "）");
  } else {
    ::close(fd);
  }

  evs::upgrade::HealthConfig bad;
  bad.rtsp_url = "rtsp://127.0.0.1:1/live";
  evs::upgrade::HealthChecker c2(bad);
  Check(!c2.CheckPort(1).ok, "端口没人听 → 判不健康");
  Check(!c2.CheckFps().ok,
        "CheckFps：没有 ffprobe / 连不上 → 明确不健康 + 说明（不假装通过）");

  evs::upgrade::HealthConfig no_url;
  evs::upgrade::HealthChecker c3(no_url);
  const evs::upgrade::HealthResult r3 = c3.CheckPort(1);
  Check(!r3.ok && r3.detail.find("rtsp_url") != std::string::npos,
        "rtsp_url 为空/非法 → 明确指出是配置问题");
}


// ---------------------------------------------------------------------------
// M3：ELF 只读解析（DT_NEEDED / 导出符号）
//
// 用**真实的** out/lib/*.so 验证，不用假文件：假文件只能验证"拒绝"这条路，
// 而这段代码的价值恰恰在于"能把真 ELF 的依赖读对"。
// ---------------------------------------------------------------------------
std::string TestLibDir() {
  char buf[4096];
  const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return std::string();
  buf[n] = '\0';
  const std::string exe(buf);
  const size_t pos = exe.find_last_of('/');
  if (pos == std::string::npos) return std::string();
  return exe.substr(0, pos) + "/../lib";
}

void TestElfAbi(const std::string &root) {
  std::cout << "---- 10. ELF 只读解析（M3）----" << std::endl;
  const std::string libdir = TestLibDir();
  // 选 libdecoder.so 当样本：它 DT_NEEDED 里既有自研库（libframe_pool_api.so）
  // 又有系统库，正好覆盖「闭包检查要区分这两类」这个判据。
  const std::string consumer_so = libdir + "/libdecoder.so";
  if (!Exists(consumer_so)) {
    // 编了 test_upgrade 就一定有 libdecoder.so；走不到这里说明构建目录结构变了
    Check(false, "找不到 " + consumer_so + "（测试需要用真实 ELF 验证解析）");
    return;
  }

  std::vector<std::string> needed;
  std::string err;
  Check(evs::upgrade::ReadElfNeeded(consumer_so, &needed, &err),
        "ReadElfNeeded 能解析真实 .so");
  bool has_own = false;
  bool has_system = false;
  for (size_t i = 0; i < needed.size(); ++i) {
    if (needed[i] == "libframe_pool_api.so") has_own = true;
    if (needed[i].find("libc.so") == 0 || needed[i].find("libstdc++") == 0)
      has_system = true;
  }
  Check(has_own, "DT_NEEDED 里能读到自研库 libframe_pool_api.so（闭包检查的依据）");
  Check(has_system, "DT_NEEDED 里也能读到系统库（说明不是只挑了自研库）");

  std::vector<std::string> exports;
  Check(evs::upgrade::ReadElfExports(consumer_so, &exports, &err),
        "ReadElfExports 能解析真实 .so");
  Check(exports.size() > 10,
        "导出符号数量合理（" + std::to_string(exports.size()) + " 个）");
  {
    // 排序去重过：再读一遍必须完全一样（stamp 要求确定性）
    std::vector<std::string> again;
    evs::upgrade::ReadElfExports(consumer_so, &again, &err);
    Check(again == exports, "两次读取导出符号结果一致（顺序稳定，stamp 可复现）");
  }

  // 非 ELF：必须返回 false 且说清原因 —— 调用方靠 false 决定"跳过这个文件"
  const std::string fake = root + "/fake.so";
  Check(WriteText(fake, "ELF-FAKE-NOT-REALLY"), "写一个假 .so（纯文本）");
  std::vector<std::string> n2;
  Check(!evs::upgrade::ReadElfNeeded(fake, &n2, &err) &&
            err.find("ELF") != std::string::npos,
        "非 ELF → false + 说明（不是静默返回空依赖）");
  Check(!evs::upgrade::ReadElfNeeded(root + "/no-such-file.so", &n2, &err),
        "文件不存在 → false");
}
// ---------------------------------------------------------------------------
// M3：ABI 戳（导出符号 + 公开头 + proto_ver）
// ---------------------------------------------------------------------------
void TestAbiStamp(const std::string &root) {
  std::cout << "---- 11. ABI 戳（M3）----" << std::endl;
  const std::string libdir = TestLibDir();
  const std::string comp = root + "/stampcomp";
  const std::string hdrs = root + "/stamphdrs";
  std::string err;
  Check(evs::upgrade::MakeDirs(comp + "/lib", &err) &&
            evs::upgrade::MakeDirs(hdrs, &err),
        "准备组件目录（lib/ + 公开头）");
  Check(std::system(("cp '" + libdir + "/libdecoder.so' '" + comp +
                     "/lib/' 2>/dev/null").c_str()) == 0 &&
            std::system(("cp '" + libdir + "/libframe_pool_api.so' '" + comp +
                         "/lib/' 2>/dev/null").c_str()) == 0,
        "把两个真实 .so 放进组件 lib/（消费方 + 它依赖的自研库）");
  Check(WriteText(hdrs + "/media_api.h", "struct Frame { int w; };\n") &&
            WriteText(hdrs + "/osd.h", "enum Mode { A };\n"),
        "写两个公开头");

  evs::upgrade::AbiStamp s1;
  evs::upgrade::AbiStamp s2;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, hdrs, 1, &s1, &err),
        "算 ABI 戳（proto_ver=1）");
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, hdrs, 1, &s2, &err) &&
            s1.stamp == s2.stamp,
        "同一份内容两次算出同一个戳（确定性，跨机可复现）");
  // 组件版本只记录、不进戳：改了版本号但代码没动，ABI 门禁不该翻脸
  {
    evs::upgrade::AbiStamp sv;
    Check(evs::upgrade::ComputeAbiStamp("media", "9.99.99", comp, hdrs, 1, &sv, &err) &&
              sv.stamp == s1.stamp && sv.version == "9.99.99",
          "组件版本号不进 ABI 戳（改版本号 ≠ 改契约），但会记进 abi.json");
  }
  Check(s1.stamp.size() == 64 && s1.exports_sha256.size() == 64 &&
            s1.headers_sha256.size() == 64,
        "三段哈希都是 64 位十六进制");
  Check(s1.libs == 2 && s1.non_elf == 0, "统计到 2 个真 ELF 库、0 个非 ELF");

  // ① 只改 proto_ver → 戳必须变（协议号是 ABI 的一部分）
  evs::upgrade::AbiStamp s3;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, hdrs, 2, &s3, &err) &&
            s3.stamp != s1.stamp,
        "proto_ver 变了 → 戳变");
  // ② 只改公开头（结构体布局）→ 戳必须变（符号名没变，但 ABI 已经变了）
  Check(WriteText(hdrs + "/media_api.h", "struct Frame { int w; int h; };\n"),
        "改公开头的一个字段（模拟结构体加字段）");
  evs::upgrade::AbiStamp s4;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, hdrs, 1, &s4, &err) &&
            s4.stamp != s1.stamp && s4.exports_sha256 == s1.exports_sha256,
        "头变了但符号没变 → 只有 headers/exports 中头那一项变，戳变"
        "（这正是只比符号会漏掉的那类破坏）");
  // ③ 没有公开头 → 仍然算得出（用空输入哈希，不是空串）
  evs::upgrade::AbiStamp s5;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, std::string(), 1, &s5, &err) &&
            s5.headers_sha256.size() == 64 && s5.stamp != s1.stamp,
        "不给 --headers 也能算（headers=空输入哈希，且与给了头不同）");
  // ④ 不是 ELF 的 .so → 记进 non_elf，诚实反映"这个戳不完全可信"
  Check(WriteText(comp + "/lib/libfake.so", "not an elf"), "塞一个假 .so");
  evs::upgrade::AbiStamp s6;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", comp, hdrs, 1, &s6, &err) &&
            s6.non_elf == 1 && s6.stamp != s4.stamp,
        "假 .so 计入 non_elf=1 且戳随之改变");
  ::unlink((comp + "/lib/libfake.so").c_str());

  // abi.json 往返
  Check(evs::upgrade::WriteAbiStampFile(comp, s4, &err) &&
            Exists(evs::upgrade::AbiStampFilePath(comp)),
        "写 <组件目录>/abi.json");
  evs::upgrade::AbiStamp back;
  Check(evs::upgrade::ReadAbiStampFile(comp, &back, &err) &&
            back.stamp == s4.stamp && back.component == "media" &&
            back.proto_ver == s4.proto_ver,
        "读回来 stamp / component / proto_ver 都对");
  Check(!evs::upgrade::ParseAbiStampJson("{\"component\":\"media\"}", &back, &err) &&
            err.find("stamp") != std::string::npos,
        "abi.json 缺 stamp → 拒绝（不默认放行）");
  Check(!evs::upgrade::ParseAbiStampJson("{bad json", &back, &err),
        "abi.json 语法错误 → 拒绝");
  Check(!evs::upgrade::ComputeAbiStamp("", "1.00.00", comp, hdrs, 1, &s1, &err),
        "组件名为空 → 拒绝（组件名要进版本档案）");
}

// ---------------------------------------------------------------------------
// M3：组合式 release（单组件包 + 硬链接组合）+ 两道门禁
//
// 这个用例专门盯「硬链接 vs 符号链接」这个决策：删掉旧版本后，新版本里的
// 组件必须**依然可用**。用符号链接实现的话，这里会全挂（悬空链接），
// 而升级当时一切正常 —— 正是最该被测试抓住的那类缺陷。
// ---------------------------------------------------------------------------
void TestComponentCompose(const std::string &root) {
  std::cout << "---- 12. 组合式 release + ABI/闭包门禁（M3）----" << std::endl;
  const std::string libdir = TestLibDir();
  const std::string opt = root + "/compose_opt";
  evs::upgrade::SlotConfig cfg;
  cfg.install_root = opt;
  cfg.data_root = root + "/compose_data";
  cfg.keep_versions = 3;
  evs::upgrade::SlotManager slots(cfg);
  std::string err;
  Check(slots.EnsureLayout(&err), "建 layout（releases/ + current/previous）");

  // ---- ① 先放一个 1.0.0（media + comm 两个组件，用真实 .so 撑闭包）----
  const std::string r100 = slots.release_dir("1.0.0");
  Check(evs::upgrade::MakeDirs(r100 + "/media/bin", &err) &&
            evs::upgrade::MakeDirs(r100 + "/media/lib", &err) &&
            evs::upgrade::MakeDirs(r100 + "/comm/bin", &err) &&
            evs::upgrade::MakeDirs(r100 + "/comm/lib", &err),
        "造 1.0.0 的 media/ 与 comm/");
  Check(std::system(("cp '" + libdir + "/libframe_pool_api.so' '" + r100 +
                     "/media/lib/' 2>/dev/null").c_str()) == 0 &&
            std::system(("cp '" + libdir + "/libdecoder.so' '" + r100 +
                         "/comm/lib/' 2>/dev/null").c_str()) == 0,
        "两个组件各带一个真实 .so（comm 的库依赖 media 的那一个）");
  Check(WriteText(r100 + "/media/bin/evs_media", "media-1.0.0") &&
            WriteText(r100 + "/comm/bin/evs_comm", "comm-1.0.0"),
        "写各自的二进制");
  Check(slots.SwitchCurrent("1.0.0", true, &err), "current → 1.0.0");

  // ---- ② 只有 comm 的组件包 1.0.1（payload 只有 bin/ + lib/）----
  const std::string staged = slots.staged_dir("1.0.1");
  Check(evs::upgrade::MakeDirs(staged + "/bin", &err) &&
            evs::upgrade::MakeDirs(staged + "/lib", &err),
        "暂存区里只有本组件内容（组件包不带别的组件）");
  Check(WriteText(staged + "/bin/evs_comm", "comm-1.0.1") &&
            std::system(("cp '" + libdir + "/libdecoder.so' '" + staged +
                         "/lib/' 2>/dev/null").c_str()) == 0,
        "写新 comm 的二进制与库");
  evs::upgrade::ErrorCode code = evs::upgrade::ErrorCode::kNone;
  std::vector<std::string> comps;
  comps.push_back("media");
  comps.push_back("comm");
  Check(!slots.PromoteComponentStaged("1.0.1", "camera", comps, "1.0.0", &code,
                                      &err) &&
            code == evs::upgrade::ErrorCode::kSchema,
        "组件名不在 components 列表里 → E_SCHEMA（拒绝组合出说不清内容的 release）");
  Check(slots.PromoteComponentStaged("1.0.1", "comm", comps, "1.0.0", &code,
                                     &err) &&
            code == evs::upgrade::ErrorCode::kNone,
        "组件晋升成功（comm 来自本包，media 从 1.0.0 组合）");
  const std::string r101 = slots.release_dir("1.0.1");
  Check(Exists(r101 + "/comm/bin/evs_comm") && Exists(r101 + "/media/bin/evs_media"),
        "组合出的 release 两个组件都在（少一个服务就起不来）");

  // 关键断言：media 是硬链接（同 inode），不是副本、也不是符号链接
  struct stat a;
  struct stat b;
  const bool st_ok = ::stat((r100 + "/media/bin/evs_media").c_str(), &a) == 0 &&
                     ::stat((r101 + "/media/bin/evs_media").c_str(), &b) == 0;
  Check(st_ok && a.st_ino == b.st_ino && a.st_dev == b.st_dev,
        "未变的组件是**硬链接**（同 inode：省空间，且删旧版本不会悬空）");
  struct stat nb;
  Check(::lstat((r101 + "/media/bin/evs_media").c_str(), &nb) == 0 &&
            S_ISREG(nb.st_mode),
        "它是普通文件而不是符号链接（lstat 看本体）");
  Check(Exists(r101 + "/version.json"), "写了 version.json（每组件来源留档）");
  {
    std::string text;
    evs::upgrade::ReadFileBytes(r101 + "/version.json", &text, &err);
    Check(text.find("\"hardlink\"") != std::string::npos &&
              text.find("\"package\"") != std::string::npos,
          "version.json 里能看出谁来自包、谁是硬链接");
  }

  // ---- ③ 删掉 1.0.0 → 1.0.1 必须照常可用（这就是硬链接的意义）----
  Check(evs::upgrade::RemoveTree(r100, &err), "删掉旧版本 1.0.0（模拟 PruneOldReleases）");
  Check(Exists(r101 + "/media/bin/evs_media"),
        "旧版本删掉后，新版本里的 media 仍在（符号链接实现会在这里悬空）");
  {
    std::string text;
    Check(evs::upgrade::ReadFileBytes(r101 + "/media/bin/evs_media", &text, &err) &&
              text == "media-1.0.0",
          "内容完整可读（共享 inode 里的数据没被删）");
  }
}

// ---------------------------------------------------------------------------
// M3：两道门禁（依赖闭包 E_DEPS / ABI 契约 E_ABI）
// ---------------------------------------------------------------------------
void TestAbiGates(const std::string &root) {
  std::cout << "---- 13. 门禁：E_DEPS / E_ABI（M3）----" << std::endl;
  const std::string libdir = TestLibDir();
  evs::upgrade::SlotConfig cfg;
  cfg.install_root = root + "/gate_opt";
  cfg.data_root = root + "/gate_data";
  evs::upgrade::SlotManager slots(cfg);
  std::string err;
  Check(slots.EnsureLayout(&err), "建独立 layout（门禁用例不复用上面的目录）");

  const std::string rel = slots.release_dir("2.0.0");
  Check(evs::upgrade::MakeDirs(rel + "/media/lib", &err) &&
            evs::upgrade::MakeDirs(rel + "/media/bin", &err) &&
            evs::upgrade::MakeDirs(rel + "/comm/lib", &err) &&
            evs::upgrade::MakeDirs(rel + "/comm/bin", &err),
        "造 2.0.0（media: libcommon_api / comm: libupgrade_api 依赖它）");
  Check(std::system(("cp '" + libdir + "/libframe_pool_api.so' '" + rel +
                     "/media/lib/' 2>/dev/null").c_str()) == 0 &&
            std::system(("cp '" + libdir + "/libdecoder.so' '" + rel +
                         "/comm/lib/' 2>/dev/null").c_str()) == 0 &&
            WriteText(rel + "/media/bin/evs_media", "#!/bin/sh\n") &&
            WriteText(rel + "/comm/bin/evs_comm", "#!/bin/sh\n"),
        "放两个真实 .so + 两个非 ELF 脚本（脚本要被跳过，不能算成检查失败）");

  std::vector<std::string> prefixes;
  prefixes.push_back("libframe_pool_api");
  prefixes.push_back("libdecoder");
  std::vector<std::string> extra;
  evs::upgrade::ErrorCode code = evs::upgrade::ErrorCode::kNone;

  Check(slots.CheckClosure("2.0.0", prefixes, extra, &code, &err) &&
            code == evs::upgrade::ErrorCode::kNone,
        "闭包完整 → 通过（libdecoder 需要的 libframe_pool_api 在 media/lib 里找到了）");

  // 把被依赖的库拿掉 → 必须 E_DEPS（而且在切链之前就能报出来）
  Check(::unlink((rel + "/media/lib/libframe_pool_api.so").c_str()) == 0,
        "删掉 media 的 libframe_pool_api.so（模拟闭包打包漏了库）");
  Check(!slots.CheckClosure("2.0.0", prefixes, extra, &code, &err) &&
            code == evs::upgrade::ErrorCode::kDeps &&
            err.find("libframe_pool_api.so") != std::string::npos,
        "缺库 → E_DEPS，且 err 指名哪个文件需要哪个库");
  Check(err.find("未知") == std::string::npos &&
            err.find("系统库引用") != std::string::npos,
        "系统库被单列统计（不是笼统报「依赖坏了」）");

  // 平台基线库目录能兜住它 → 又通过（证明 extra_lib_dirs 真进了可用集）
  extra.push_back(libdir);
  Check(slots.CheckClosure("2.0.0", prefixes, extra, &code, &err),
        "平台库目录里有时 → 通过（第三方/基线库不由组件闭包提供）");
  extra.clear();
  Check(slots.CheckClosure("9.9.9", prefixes, extra, &code, &err) == false &&
            code == evs::upgrade::ErrorCode::kApply,
        "release 不存在 → 明确报错（不是「闭包完整」）");

  // ---- ABI 门禁 ----
  evs::upgrade::AbiStamp media_stamp;
  evs::upgrade::AbiStamp comm_stamp;
  Check(evs::upgrade::ComputeAbiStamp("media", "1.00.00", rel + "/media", std::string(),
                                      1, &media_stamp, &err) &&
            evs::upgrade::ComputeAbiStamp("comm", "1.00.00", rel + "/comm",
                                          std::string(), 1, &comm_stamp, &err),
        "给两个组件算 ABI 戳");
  Check(evs::upgrade::WriteAbiStampFile(rel + "/media", media_stamp, &err) &&
            evs::upgrade::WriteAbiStampFile(rel + "/comm", comm_stamp, &err),
        "写进各自组件目录的 abi.json");

  std::vector<evs::upgrade::ManifestRequirement> reqs;
  {
    evs::upgrade::ManifestRequirement r;
    r.component = "media";
    r.abi_stamp = media_stamp.stamp;
    reqs.push_back(r);
  }
  Check(slots.CheckAbiRequirements("2.0.0", reqs, false, &code, &err) &&
            code == evs::upgrade::ErrorCode::kNone,
        "requires 的戳与设备上一致 → 通过");
  reqs[0].abi_stamp = std::string(64, 'b');
  Check(!slots.CheckAbiRequirements("2.0.0", reqs, false, &code, &err) &&
            code == evs::upgrade::ErrorCode::kAbi &&
            err.find("media") != std::string::npos,
        "戳不符 → E_ABI（新 comm 是按另一个 media 编译的）");
  Check(!slots.CheckAbiRequirements("2.0.0", reqs, true, &code, &err) &&
            code == evs::upgrade::ErrorCode::kAbi,
        "require_stamp=true 时同样拒绝（少一条腿不算通过）");

  // 缺 abi.json：默认放行（存量布局），require_stamp=true 时拒
  ::unlink(evs::upgrade::AbiStampFilePath(rel + "/media").c_str());
  reqs[0].abi_stamp = media_stamp.stamp;
  Check(slots.CheckAbiRequirements("2.0.0", reqs, false, &code, &err),
        "缺 abi.json + require_stamp=false → 放行（没法比就明说，不假装比过）");
  Check(!slots.CheckAbiRequirements("2.0.0", reqs, true, &code, &err) &&
            code == evs::upgrade::ErrorCode::kAbi &&
            err.find("abi.json") != std::string::npos,
        "缺 abi.json + require_stamp=true → E_ABI");

  // 自身戳一致性：防「清单是 A 构建、包里是 B 构建」
  Check(slots.CheckOwnAbiStamp("2.0.0", "comm", comm_stamp.stamp, true, &code, &err),
        "包内 comm 的戳与清单声明一致 → 通过");
  Check(!slots.CheckOwnAbiStamp("2.0.0", "comm", std::string(64, 'c'), true, &code,
                                &err) &&
            code == evs::upgrade::ErrorCode::kAbi,
        "清单声明与包内容不一致 → E_ABI");
  Check(slots.CheckOwnAbiStamp("2.0.0", std::string(), std::string(), true, &code,
                               &err),
        "整包（没有 component）时自身戳检查直接跳过");

  // 首装（盘上还没有任何 release）不允许用组件包：组出来的 release 会缺组件
  const std::string staged201 = slots.staged_dir("2.0.1");
  Check(evs::upgrade::MakeDirs(staged201 + "/bin", &err) &&
            WriteText(staged201 + "/bin/evs_comm", "comm-2.0.1"),
        "准备一个 2.0.1 的暂存区（排除「暂存区不存在」这个更早的失败原因）");
  std::vector<std::string> two_comps;
  two_comps.push_back("media");
  two_comps.push_back("comm");
  Check(!slots.PromoteComponentStaged("2.0.1", "comm", two_comps, std::string(),
                                      &code, &err) &&
            code == evs::upgrade::ErrorCode::kApply &&
            err.find("previous") != std::string::npos,
        "没有 previous 时多组件被拒（首装必须整包，否则缺组件）");
  // 单组件系统（components 只有一个）则允许首装，如实记成 package
  std::vector<std::string> one_comp;
  one_comp.push_back("comm");
  Check(slots.PromoteComponentStaged("2.0.1", "comm", one_comp, std::string(),
                                     &code, &err) &&
            code == evs::upgrade::ErrorCode::kNone &&
            Exists(slots.release_dir("2.0.1") + "/comm/bin/evs_comm"),
        "单组件系统首装：组件包直接成 release（记录来源，不需要 previous）");
}

}  // namespace

int main(int argc, char **argv) {
  const std::string root = TempRoot();
  RemoveTree(root);  // 清掉上次崩溃残留
  std::string err;
  if (!evs::upgrade::MakeDirs(root, &err)) {
    std::cout << "[FAIL] 无法创建临时目录 " << root << ": " << err << std::endl;
    return 1;
  }

  std::cout << "临时目录: " << root << std::endl;
  std::cout << "OpenSSL 编译期: " << evs::upgrade::OpenSslCompileTimeVersion()
            << std::endl;
  std::cout << "OpenSSL 运行期: " << evs::upgrade::OpenSslRuntimeVersion()
            << std::endl;
  if (std::string(evs::upgrade::OpenSslCompileTimeVersion()) !=
      std::string(evs::upgrade::OpenSslRuntimeVersion())) {
    std::cout << "[WARN] OpenSSL 头与运行库版本不一致（DESIGN_UPGRADE §11.2）"
              << std::endl;
  }

  TestPhaseAndErrorCodes();
  TestVersionCompare();
  TestManifestParse();
  TestManifestStructure();
  TestCompatibility();
  TestCrypto(root);
  // argv: <pub.pem> <pub_raw.bin> <manifest.json> <manifest.sig>（缺省 → SKIP）
  TestSignature(argc > 1 ? argv[1] : "", argc > 2 ? argv[2] : "",
                argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : "");
  TestSlots(root);
  TestServiceControl(root);
  TestFetcher(root);
  TestRtsp();
  TestElfAbi(root);
  TestAbiStamp(root);
  TestComponentCompose(root);
  TestAbiGates(root);

  std::cout << "==== 结果："
            << (g_fail == 0 ? "全部 PASS" : "存在 FAIL") << "（失败 " << g_fail
            << " 项）====" << std::endl;
  RemoveTree(root);
  return g_fail == 0 ? 0 : 1;
}
