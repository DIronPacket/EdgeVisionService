#ifndef EVS_UPGRADE_MANIFEST_H
#define EVS_UPGRADE_MANIFEST_H

#include <string>
#include <vector>

#include "upgrade_types.h"

namespace evs {
namespace upgrade {

// manifest.json 的逐文件条目（§5.2 的 files[]，可选字段但推荐填）
struct ManifestFile {
  std::string path;    // 相对 payload/ 的路径，如 "bin/evs_media"（绝对路径 / ".." 一律拒）
  std::string sha256;  // 64 位十六进制
  std::string mode;    // "0755" / "0644"，格式化时透传
};

// 单组件升级（§12.3）里「本包依赖别的同时装着的组件什么 ABI」。
// 例：新版 comm 的清单写
//   "requires": [ { "component": "media", "abi_stamp": "9f2c…" } ]
// 含义不是「media 必须是我编译时那一版」，而是「media 的 ABI 必须和这个戳一致」——
// media 仅仅重编（没改接口）时戳不变，升级照样通过；改了一个导出符号就拒。
struct ManifestRequirement {
  std::string component;   // "media" / "comm" / "upgrade"
  std::string abi_stamp;   // 64 位十六进制，与 releases/<ver>/<comp>/abi.json 的 stamp 比
};


// manifest.json 的解析结果。字段语义见 docs/design/DESIGN_UPGRADE.md §5.2。
// 不认识的字段直接忽略（向前兼容，§9.2 同一原则）。
struct Manifest {
  int schema = 0;                 // 首期只认 1
  std::string version;            // 3~5 段纯数字：1.0.0 或 1.00.00.20261204.183211
  std::string git_commit;
  std::string built_at;           // ISO-8601 UTC，只做非空校验（不做时区解析）
  std::string hw;                 // target.hw，例如 "rk3588"
  std::string abi;                // target.abi，例如 "glibc-2.35"
  std::string min_from;           // target.min_from
  std::string payload_sha256;     // payload/ 打包流的 SHA-256
  long long size_bytes = 0;       // 下载前先查磁盘（§6.2 DOWNLOADING）
  std::vector<ManifestFile> files;
  int keep_versions = 2;          // rollback.keep_versions
  int boot_count_max = 3;         // rollback.boot_count_max

  // ---- 单组件升级（§12.3，2026-12-04 新增；缺省 = 整包，老清单照旧可用）----
  std::string kind = "full";           // "full" | "component"
  std::string component;               // kind=component 必填："media" / "comm" / "upgrade"
  // 组件自己的版本号（2026-12-04 新增）：**每个进程一个，独立于整包 version**。
  // 整包 version 每次打包都带构建戳，天生「总是更新」，因此**判不了重**——只改
  // media 一个字节和什么都没改，打出来的清单对设备来说长得一样，结果每次都要白
  // 下一次整包、白停一次服务、白切一次链。组件版本不带构建戳（代码没变就不动），
  // 才是「这个组件已经装过了，别再动它」的可靠依据（见 CheckManifest）。
  // 单组件包强烈建议必填；缺失时设备侧退化为「只按整包 version 判」，不拒装。
  std::string component_version;
  int proto_ver = 0;                   // 组件间协议版本（进 ABI 戳），0 = 未声明
  std::string abi_stamp;               // 本包所属组件的 ABI 戳（选填，但推荐填）
  std::vector<ManifestRequirement> requires;  // 依赖的其他组件 ABI
};


// 判定 target.* 与版本关系所需的本机信息
struct ManifestContext {
  std::string current_version;      // 当前 release 版本；空 = 没有可用版本（首装）
  std::string hw;                   // 期望值，例如 "rk3588"；空 = 不校验
  std::string abi;                  // 期望值，例如 "glibc-2.35"；空 = 不校验
  bool allow_downgrade = false;     // verify.allow_downgrade（只调试用）
  // 设备上**已装的同一组件**的版本（kind=component 时才用得上）：
  // 调用方从 releases/<current>/<component>/abi.json（老包回退 version.json）读，
  // 读不到就留空 = 无从判定，退化成只按整包 version 判。
  std::string installed_component_version;
};

// 解析清单文本。失败返回 false，*code 固定为 kSchema，err 指明**哪个字段**出错
// （例如 "target.abi: 缺失或不是字符串"）。
// 只做「字段完整性 + 取值范围」校验；验签是 verifier 的职责，不在本函数里。
bool ParseManifest(const std::string &text, Manifest *out, ErrorCode *code,
                   std::string *err);

// 组件名合法性：小写字母/数字/下划线，长度 1..31。
//
// 为什么必须校验：组件名会被拼进 releases/<ver>/<name> 路径、也会进 abi.json /
// version.json 的键。允许 "/" 或 ".." 就等于把清单变成写任意路径的入口
//（与 files[] 的路径检查同一个威胁模型，§8.1）。
bool IsSafeComponentName(const std::string &name);


// 语义化版本比较：a > b 返回 1，a < b 返回 -1，相等返回 0。
// 版本号是 3~5 段纯数字（前 3 段语义版本，第 4/5 段构建时间）；段数不同的两侧
// 按 0 补齐再比 —— 1.0.0 == 1.0.0.0.0 < 1.0.0.20261204.183211。
// 任一侧不是 3~5 段纯数字（段数不对 / 含非数字 / 某段超 9 位）返回 2 —— 调用方按 kSchema 处理。
int CompareVersion(const std::string &a, const std::string &b);

// 兼容性 / 防降级判定（§5.5 的表）。返回 false 时 *code 指出具体原因，
// 调用方据此决定是「拒」还是「直接回 done（幂等）」。
bool CheckManifest(const Manifest &m, const ManifestContext &ctx, ErrorCode *code,
                   std::string *err);

// 序列化（写进 release 内留档 / 单元测试用）。排版为 2 空格缩进 + 结尾换行。
std::string ManifestToJson(const Manifest &m);

// 读文件全文（二进制安全：签名/包体里可能有 0x00）。失败返回 false 并写 err。
bool ReadFileBytes(const std::string &path, std::string *out, std::string *err);

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_MANIFEST_H
