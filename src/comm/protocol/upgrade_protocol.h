#ifndef EVS_COMM_PROTOCOL_UPGRADE_PROTOCOL_H
#define EVS_COMM_PROTOCOL_UPGRADE_PROTOCOL_H

// ============================================================
// 升级进程（evs_upgrade）命令协议 —— 编号段 0x03xx
//
// ★ 首期：**空骨架**。只有编号段归属 + 解码入口，没有任何具体命令。
//   目的同 comm_protocol.h：先占住 0x03xx，让 ResolveCmdName 有地方接。
//
// ★ 与升级库的关系：真正的动作语义在 src/upgrade/（状态机 upgrade_service.cpp，
//   设计见 docs/design/DESIGN_UPGRADE.md）；本文件只描述"线上长什么样"，**不复制**
//   状态机与错误码。将来命令落地时，分发器把 UpgradeParam 翻译成升级库的调用。
//
// 为什么是 header-only：空骨架没有实现量（同 comm_protocol.h）。
//
// 将来要加命令（按 DESIGN_IPC.md §5.1 / DESIGN_UPGRADE.md §9 的表）：
//   0x0301 kCheck     { "cmd":"upgrade.check" }              → 拉清单 + 比对版本
//   0x0302 kDownload  { "cmd":"upgrade.download" }           → 取包（进度走 evt/progress）
//   0x0303 kApply     { "cmd":"upgrade.apply", "value":"…" } → 切槽 + 重启
//   0x0304 kRollback  { "cmd":"upgrade.rollback" }           → 回滚到 previous
// 加命令的步骤见 src/comm/protocol/README.md §5。
// ============================================================

#include "cmd_protocol.h"

#include <cstdint>

namespace evs {
namespace cmd {

// 升级进程参数 ID（0x03xx）。数值只许追加，禁止复用。
enum class UpgradeParam : uint16_t
{
  kNone = 0x0000,
  // 0x0301 kCheck / 0x0302 kDownload / 0x0303 kApply / 0x0304 kRollback ← 预留
};

inline const char *ToString(UpgradeParam p)
{
  (void)p;
  return "none"; // 首期没有任何命令
}

// 助记符 → 编号。首期恒 false（没有可解析的名字）。
inline bool ParseUpgradeParam(const char *text, UpgradeParam *out)
{
  (void)text;
  (void)out;
  return false;
}

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_UPGRADE_PROTOCOL_H
