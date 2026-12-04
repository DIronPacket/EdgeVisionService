#ifndef EVS_UPGRADE_SLOT_MANAGER_H
#define EVS_UPGRADE_SLOT_MANAGER_H

#include <string>
#include <vector>

#include "manifest.h"  // ManifestFile
#include "upgrade_types.h"

namespace evs {
namespace upgrade {

// 槽位配置（config/upgrade.json 的顶层与 release 段，§10.2）
struct SlotConfig {
  std::string install_root = "/opt/edgevision";  // releases/ current previous .staging
  std::string data_root = "/data/edgevision";    // config/ ota/ state/ logs/
  int keep_versions = 2;
  int free_space_min_mb = 256;

  // ---- P2 补齐：外部命令与 systemd 白名单 ----
  // 两个 bin 默认走 PATH；板端建议在 upgrade.json 里写绝对路径
  // （systemd 单元的 PATH 与交互 shell 不同，走 PATH 失败是常见坑）。
  std::string tar_bin = "tar";
  std::string systemctl_bin = "systemctl";
  // 允许停/起的 unit。空 = 只按 evs-<name>.service 规则校验（见 service_control.h）
  std::vector<std::string> allowed_units;
};

// 组合式 release 里「这个组件从哪来」的一条记录（写进 release 的 version.json）。
// 排障价值：设备上出现「media 是新版、comm 是旧版」时，第一句话能问出
// 「comm 是 1.2.2 硬链接过来的」而不是靠猜。
struct ReleaseComponentSource {
  std::string component;  // "media" / "comm" / "upgrade"
  std::string from;       // 来源版本；空 = 该组件在本 release 里不存在
  std::string mode;       // "package"（本包自带）/ "hardlink"（从 from 克隆）
};

// ---- 磁盘原语（公开出来是为了单元测试能直接验证"原子性"这条不变量）----

// mkdir -p（已存在不算错）
bool MakeDirs(const std::string &path, std::string *err);
// 原子写：open(tmp) → write → fsync → close → rename → fsync(dir)（§6.3）
bool WriteFileAtomic(const std::string &path, const std::string &data,
                     std::string *err);
// 原子换符号链接：symlink(tmp) → rename(tmp, link) → fsync(dir)。
// **不要**先 unlink 再 symlink —— 中间窗口设备不可用（§6.3）
bool AtomicSymlink(const std::string &target, const std::string &link_path,
                   std::string *err);
std::string DirName(const std::string &path);
long long FreeSpaceMbOf(const std::string &path);
// 递归删除（不存在不算错）。失败即中止，绝不吞掉 errno —— 半删状态比不删更危险。
bool RemoveTree(const std::string &path, std::string *err);
// 列出 root 下的**直接子目录**（不递归，不跟随符号链接，跳过 . / ..）
bool ListSubdirs(const std::string &root, std::vector<std::string> *names,
                 std::string *err);

// A/B 目录（releases/ + current/previous 符号链接）的管理者。
//
// 职责边界：只回答"盘上现在是什么、能不能安全改成什么"；
// **不判断新版本健康与否**（那是 health_check + 状态机的事）。
class SlotManager {
 public:
  SlotManager();
  explicit SlotManager(const SlotConfig &cfg);

  void set_config(const SlotConfig &cfg) { cfg_ = cfg; }
  const SlotConfig &config() const { return cfg_; }

  // ---- 路径（纯字符串拼接，不碰磁盘）----
  std::string releases_dir() const;                       // install_root/releases
  std::string staging_dir() const;                        // install_root/.staging
  std::string current_link() const;                       // install_root/current
  std::string previous_link() const;                      // install_root/previous
  std::string release_dir(const std::string &version) const;
  std::string download_dir() const;                       // data_root/ota/download
  std::string state_file() const;                         // data_root/state/upgrade.json
  std::string config_dir() const;                         // data_root/config
  std::string logs_dir() const;                           // data_root/logs

  // ---- 已实现 ----
  bool EnsureLayout(std::string *err);
  // 读 current/previous 指向的版本名；指针不存在时 version 置空并返回 true
  bool ReadCurrentVersion(std::string *version, std::string *err) const;
  bool ReadPreviousVersion(std::string *version, std::string *err) const;
  // 原子切到 version：先落 previous（若 keep_previous），再 rename current
  bool SwitchCurrent(const std::string &version, bool keep_previous,
                     std::string *err);
  bool ReadState(UpgradeState *state, std::string *err) const;
  bool WriteState(const UpgradeState &state, std::string *err);
  long long FreeSpaceMb(const std::string &path) const;

  // ---- 暂存区（解包 → 校验 → 晋升，三段分开是为了每段都能单独失败）----
  //
  // staging_dir()/<version>.tmp  →(ExtractPackage)→  staging_dir()/<version>
  //   →(VerifyStagedFiles)→  →(PromoteStaged)→  releases/<version>
  // 只有全部通过才 PromoteStaged；任何一段失败都不会污染 releases/。
  std::string staged_dir(const std::string &version) const;  // .staging/<version>
  std::string staged_tmp_dir(const std::string &version) const;  // .staging/<version>.tmp

  // ---- P2 已补齐（原为骨架桩）----
  bool ExtractPackage(const std::string &pkg_path, const std::string &version,
                      ErrorCode *code, std::string *err);
  bool VerifyStagedFiles(const std::string &version,
                         const std::vector<ManifestFile> &files, ErrorCode *code,
                         std::string *err);
  // 暂存区通过校验后晋升到 releases/<version>（同一文件系统内的 rename，原子）
  bool PromoteStaged(const std::string &version, ErrorCode *code,
                     std::string *err);
  bool PruneOldReleases(std::string *err);
  // action 支持 stop / start / restart / is-active（后者仅通过返回值表达，
  // 需要状态请直接用 ServiceController）
  bool ControlService(const std::string &unit, const std::string &action,
                      int timeout_sec, std::string *err);

  // ================= M3：单组件升级 / 组合式 release（§12.3）=================
  //
  // 为什么叫「组合式」：组件包只带自己那一棵子树（bin/ + lib/），其余组件必须
  // 从上一版本**硬链接**过来拼成一个完整 release。这样 releases/<ver>/ 永远是
  // 自洽的（任何组件都能从这一个目录里找到自己需要的库），回滚也只是把 current
  // 指回上一版本 —— 不需要「按组件回滚」这种没人测得完的东西。
  //
  // 为什么是硬链接而不是符号链接/副本：
  //   · 副本：59MB 的闭包每个版本复制一份，两次升级就吃满 /opt（板上 4GB eMMC）；
  //   · 符号链接：PruneOldReleases 删掉 previous 之后，新版本里那些「指向 previous
  //     的链接」会**瞬间悬空**，设备当场起不来 —— 这是最隐蔽的一种，因为升级时
  //     一切正常，故障要等到下一次清理或回滚才爆；
  //   · 硬链接：共享 inode，删旧版本只是减一个链接数，新版本的文件依然有效。
  //     代价是「发布目录必须视为只读」—— 改文件内容会同时改掉另一个版本，
  //     所以这一层只允许 rename/link/unlink，不允许就地改写。
  bool HardLinkTree(const std::string &src, const std::string &dst,
                    std::string *err);

  // 组件包晋升：.staging/<ver>（组件内容）→ releases/<ver>/<component>，
  // 其余 all_components 从 releases/<prev> 硬链接克隆。
  // prev_version 为空（盘上还没有任何 release）时只允许 all_components 单元素。
  bool PromoteComponentStaged(const std::string &version,
                              const std::string &component,
                              const std::vector<std::string> &all_components,
                              const std::string &prev_version, ErrorCode *code,
                              std::string *err);

  // 写 releases/<version>/version.json（记录每个组件来自哪个版本）。
  // 整包也会调它：以后排障第一句话就是「这版 media 到底是哪次打的」。
  bool WriteReleaseInfo(const std::string &version, const std::string &kind,
                        const std::string &component,
                        const std::vector<ReleaseComponentSource> &sources,
                        std::string *err);

  // 依赖闭包检查（E_DEPS）：release 里每个 bin/lib 的 DT_NEEDED，
  // 凡命中 own_lib_prefixes（自研库）的，必须能在**这个 release 的某个 lib/**
  // 或 extra_lib_dirs（平台基线库，如 install/<hw>/lib）里找到同名文件。
  // 系统库（libc/libstdc++/…）不在判据内：那是 rootfs 的责任，缺了进程也起不来。
  bool CheckClosure(const std::string &version,
                    const std::vector<std::string> &own_lib_prefixes,
                    const std::vector<std::string> &extra_lib_dirs,
                    ErrorCode *code, std::string *err);

  // ABI 门禁：requires 里每条都必须与 release 内该组件 abi.json 的 stamp 相等。
  // require_stamp=true 时「abi.json 缺失」也算失败（出厂/产线建议打开）。
  bool CheckAbiRequirements(const std::string &version,
                            const std::vector<ManifestRequirement> &requires,
                            bool require_stamp, ErrorCode *code,
                            std::string *err);

  // 组件包自身与清单声明的一致性：manifest.abi_stamp 必须等于装好的 abi.json。
  // 防的是「清单说这是 media-1.2.3 的构建，包里其实是另一个构建」。
  bool CheckOwnAbiStamp(const std::string &version, const std::string &component,
                        const std::string &expected_stamp, bool require_stamp,
                        ErrorCode *code, std::string *err);

  // 读「设备上这个 release 里已装的某组件版本」，供 CheckManifest 判重
  //（ctx.installed_component_version）。整包场景传 component 为空 = 不适用，返回 true 且 out 空。
  //
  // 只认 <component>/abi.json 的 version 字段，**绝不回退去读 version.json**：
  // 2026-12-04 之前打的包里 abi.json 没有 version，而那些包的 version.json 记的是
  // **整包版本**（带构建戳，如 1.00.00.20261204.194342）。拿它跟新清单的组件版本
  // 1.00.00 比 → 零填充比较得出「设备已装比清单更新」→ 判成组件降级 → 正常升级被拒。
  // 宁可「读不到就跳过判重」（行为与加这个字段之前完全一致），也不能误拒。
  bool ReadComponentVersion(const std::string &version,
                            const std::string &component, std::string *out,
                            std::string *err) const;

 private:
  bool WriteVersionPointer(const std::string &link_path,
                           const std::string &version, std::string *err);
  SlotConfig cfg_;
};

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_SLOT_MANAGER_H
