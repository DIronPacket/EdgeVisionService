#ifndef EVS_COMM_PROTOCOL_COMM_PROTOCOL_H
#define EVS_COMM_PROTOCOL_COMM_PROTOCOL_H

// ============================================================
// 通信进程（evs_comm）命令协议 —— 编号段 0x02xx
//
// ★ 首期：**空骨架**。只有编号段归属 + 解码入口，没有任何具体命令 ——
//   目的是先把 0x02xx 这一段占住，避免 media(0x01xx) / upgrade(0x03xx)
//   的编号被别的组件误用，并让 ResolveCmdName 有地方接。
//
// 为什么是 header-only：空骨架没有状态也没有实现量，单独一个 .cpp 只会往构建里
//   塞空目标。等第一条命令落地时再拆 .h/.cpp（与 media_protocol 一致）。
//
// 将来要加命令（按 DESIGN_IPC.md §5.1 的表）：
//   0x0201 kHealth   { "v":1, …, "cmd":"comm.health" }    → 立即回一条 health
//   0x0202 kStats    → 通道级收发计数（后续按需）
// 加命令的步骤见 src/comm/protocol/README.md §5。
// ============================================================

#include "cmd_protocol.h"

#include <cstdint>

namespace evs {
namespace cmd {

// 通信进程参数 ID（0x02xx）。数值只许追加，禁止复用。
enum class CommParam : uint16_t
{
  kNone = 0x0000,
  // 0x0201 kHealth   ← 预留（DESIGN_IPC.md §5.1 的 evs/v1/comm/cmd/health）
};

inline const char *ToString(CommParam p)
{
  (void)p;
  return "none"; // 首期没有任何命令
}

// 助记符 → 编号。首期恒 false（没有可解析的名字）。
inline bool ParseCommParam(const char *text, CommParam *out)
{
  (void)text;
  (void)out;
  return false;
}

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_COMM_PROTOCOL_H
