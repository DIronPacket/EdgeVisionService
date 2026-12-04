#ifndef EVS_UPGRADE_ABI_STAMP_H
#define EVS_UPGRADE_ABI_STAMP_H

#include <string>

namespace evs {
namespace upgrade {

// 一个组件的 ABI 戳：把「二进制导出了什么」+「公开头长什么样」+「协议版本号」
// 压成一个 64 位十六进制哈希。**改一个导出符号就变，重编不改代码就不变**。
//
// 为什么需要它（DESIGN_UPGRADE §12.3）：
//   单组件升级允许「只换 comm，media 不动」。可 comm 与 media 之间是有契约的
//   （libcomm_api 的导出符号、OSD 参数协议号）。如果没有一道门禁，就会出现
//   「只升级了一半」的现场：新 comm 起得来、老 media 一调新符号就 -ENOSYS，
//   或者两边协议号对不上，表现成「升级成功但不出图」。这类故障事后极难定位，
//   因为升级流程本身报的是 done。
//   戳就是把这个契约变成**可比较的字符串**：发布侧算好写进清单，设备侧算好
//   存进 abi.json，升级前比一下就完事。
//
// 为什么把 headers 也算进来：只比导出符号会漏掉「结构体布局变了但符号名没变」
// 这类 ABI 破坏（典型：结构体加字段、枚举重排）。公开头是这类变化的唯一
// 可靠信号。
struct AbiStamp {
  std::string component;       // "media" / "comm" / "upgrade"
  // 组件自己的版本号（2026-12-04 新增）：media / comm / upgrade 各自独立演进，
  // 不再共用整包版本。**不参与 stamp 哈希** —— 版本号是「这批代码叫什么」，
  // 契约是「这批代码导出了什么」；把版本号算进戳会出现「改了版本号，ABI 门禁
  // 突然说 media 不匹配」的荒谬故障。它的用途只有两个：
  //   ① 设备侧判重（同组件版本不重复下发，见 CheckManifest）；
  //   ② 排障/上报时一眼看出「当前 media 是 1.02.01、comm 还是 1.01.03」。
  std::string version;
  int proto_ver = 0;          // 组件间协议版本（OSD/命令协议号），0 = 未声明
  int libs = 0;               // 参与计算的 .so 个数
  int non_elf = 0;            // 其中解析失败（不是 ELF64）的个数，>0 = 戳不可信
  std::string exports_sha256;
  std::string headers_sha256;  // 没有公开头时 = 空输入的 sha256（不是空串）
  std::string stamp;           // 64 位十六进制，最终门禁比较用的就是它
};

// 算戳。component_dir 下找 lib/*.so*；headers_dir 递归找 *.h / *.hpp
// （空 = 不参与，用空输入哈希占位）。失败（目录不可读 / 哈希算不出）返回 false。
// version 只落进 abi.json 的 version 字段，**不进 stamp**（理由见 AbiStamp::version）。
bool ComputeAbiStamp(const std::string &component, const std::string &version,
                     const std::string &component_dir,
                     const std::string &headers_dir, int proto_ver,
                     AbiStamp *out, std::string *err);

// abi.json 的读写。文件固定放在 <component_dir>/abi.json —— 跟着组件一起被
// 硬链接组合、被回滚，不需要额外的版本映射表。
std::string AbiStampFilePath(const std::string &component_dir);
std::string AbiStampToJson(const AbiStamp &stamp);
bool ParseAbiStampJson(const std::string &text, AbiStamp *out, std::string *err);
bool WriteAbiStampFile(const std::string &component_dir, const AbiStamp &stamp,
                       std::string *err);
// 读不到 / 格式不对 → false + err（调用方决定是拒还是只警告）
bool ReadAbiStampFile(const std::string &component_dir, AbiStamp *out,
                      std::string *err);

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_ABI_STAMP_H
