#ifndef EVS_UPGRADE_ELF_ABI_H
#define EVS_UPGRADE_ELF_ABI_H

#include <string>
#include <vector>

namespace evs {
namespace upgrade {

// 一个 ELF 动态库 / 可执行文件的「链接期事实」：它需要谁（DT_NEEDED）、它导出谁
//（.dynsym 里已定义且绑定为 GLOBAL/WEAK 的符号）。
//
// 为什么自己读 ELF 而不调 readelf/nm（§12.3）：
//   1. 板端不一定有 binutils（rootfs 精简过），升级流程不能依赖「设备上恰好装了
//      binutils」这种偶然条件；
//   2. `nm -D` 的**输出格式**随版本漂移（--format=posix 也有细节差异），
//      而 abi_stamp 是要跨机比对的哈希输入 —— 格式一变，同一份二进制算出两个戳，
//      「ABI 没变却被判不兼容」比不检查更难查；
//   3. 子进程要 fork + 等管道，超时/僵尸都是额外状态；纯只读解析没有这些问题。
//
// 只支持 **ELF64 小端**（rk3588 aarch64 / 开发机 x86_64 都是）。32 位、大端、
// 非 ELF（脚本、被误当 .so 的文本）一律返回 false —— 调用方必须把 false 当作
// 「这个文件不参与 ABI 判定」，**不能**当作「检查失败」。
struct ElfInfo {
  std::vector<std::string> needed;   // DT_NEEDED，保持文件内顺序
  std::vector<std::string> exports;  // 已排序（stamp 需要确定性）
};

// 只读解析。**不改文件、不 mmap、dlopen、不执行任何代码**（这点很关键：
// 用 dlopen 验证闭包会把「装载失败」变成「本进程被污染」，见 §12.3）。
// 失败（文件打不开 / 不是 ELF64-LE / 节头被 strip 掉）返回 false 并写 err。
bool ReadElfInfo(const std::string &path, ElfInfo *out, std::string *err);

// 便捷封装：只要 NEEDED 列表。失败返回 false。
bool ReadElfNeeded(const std::string &path, std::vector<std::string> *needed,
                   std::string *err);

// 便捷封装：只要导出符号。失败返回 false。
bool ReadElfExports(const std::string &path, std::vector<std::string> *exports,
                    std::string *err);

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_ELF_ABI_H
