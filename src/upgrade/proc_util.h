#ifndef EVS_UPGRADE_PROC_UTIL_H
#define EVS_UPGRADE_PROC_UTIL_H

#include <string>
#include <vector>

namespace evs {
namespace upgrade {

// 子进程执行结果。
//
// ★ 语义边界（很容易被误读，写在类型里）：
//   started=true 只代表 fork/exec **发起**成功，**不代表**命令成功。
//   exec 找不到可执行文件时，子进程按约定 _exit(127)，此时 started=true 且
//   exit_code=127 —— 调用方必须看 exit_code，不许只看 started。
struct ProcResult {
  bool started = false;    // fork 成功（exec 失败也会是 true，见上）
  bool timed_out = false;  // 超时后被我们主动杀掉
  int exit_code = -1;      // 正常退出码；被信号杀死时保持 -1
  int term_signal = 0;     // 非 0 = 被信号 X 杀死
  std::string out;         // stdout + stderr 合并（最多 capture_max_bytes）
};

// 非交互执行 argv（**不经 shell**：不做引号/通配/重定向解析，杜绝注入口）。
//
// timeout_ms <= 0 表示不限时（不建议用于 systemctl/tar）。
// capture_max_bytes 之后的输出会被丢弃（防止一条报错把 journal 写爆）。
//
// 超时处理：先 SIGTERM 到**进程组**（子进程 setpgid(0,0)，避免只杀到 systemctl
// 而漏掉它拉起的 helper），2 秒后仍在则 SIGKILL。
ProcResult RunProcess(const std::vector<std::string> &argv, int timeout_ms,
                      size_t capture_max_bytes = 64 * 1024);

bool IsExecutable(const std::string &path);

// PATH 查找：name 含 '/' 时按路径判断，否则按 PATH 逐项找。
// 找不到返回空串（调用方据此给出「请配绝对路径」的明确报错）。
std::string FindInPath(const std::string &name);

// 单调时钟毫秒（不受系统时间被 NTP 调整影响）
long long MonoMs();

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_PROC_UTIL_H
