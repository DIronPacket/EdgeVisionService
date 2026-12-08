#!/usr/bin/env bash
# T16 验收：媒体进程的三类控制命令（OSD 开关 / 变倍命令 / 录像开关）
#
# 用法：
#   ./scripts/tests/run_t16_cmd.sh          # 全部离线检查，不需要 broker / 相机 / RGA
#
# 四步分别守什么：
#   1) 编译 test_cmd（链接 comm_api + pipeline_api，复用**同一份**解码与节点实现）
#   2) 协议层断言：zoom.ratio / record.enable / osd.enable 的编号、范围、patch 形状，
#      以及三种线格式（JSON / hex / 二进制 TLV）编出同一个 patch
#   3) 节点层断言：VpssNode::hot_apply_patch 改期望倍率（越界不改）、
#      RecordNode::hot_set_enabled 必须让 wants_encoded_packet() 翻转
#   4) 源码守卫 —— 专治"命令成功但没效果"的三处静默失效（都是本轮改造前的真实形态）：
#      · 分发器假设"所有命令都是 OSD"（不按 spec->node 分流）
#      · push 只在 start() 时算一次 publish_encoded_（运行期打开录制 → 一段都录不到）
#      · record 的 wants_encoded_packet() 用配置项 enable_ 而不是运行期 live_enable_
#   另有协议防漂移两道：media.json 每条命令都有合法 node；生成物与 json 一致（--check）。
#
# 证明见 docs/history/TESTLOG.md（L2 · T16）。
set -uo pipefail   # 故意不用 -e：要跑完所有断言再汇总

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"

PASS=0
FAIL=0
SKIP=0
ok()   { PASS=$((PASS + 1)); printf '[PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '[FAIL] %s\n' "$1"; }
skip() { SKIP=$((SKIP + 1)); printf '[SKIP] %s\n' "$1"; }

absorb() {
  local out="$1"
  PASS=$((PASS + $(printf '%s\n' "$out" | grep -c '^\[PASS\]')))
  FAIL=$((FAIL + $(printf '%s\n' "$out" | grep -c '^\[FAIL\]')))
  SKIP=$((SKIP + $(printf '%s\n' "$out" | grep -c '^\[SKIP\]')))
}

echo "== T16 媒体控制命令验收（osd.enable / zoom.ratio / record.enable）=="
echo "   build=${BUILD}"

# ---------------------------------------------------------------- 1) 编译
echo "----------------------------------------"
echo "== 1/4 编译 test_cmd =="
cmake -S . -B "${BUILD}" > /tmp/t16_cmake.log 2>&1
if ! cmake --build "${BUILD}" --target test_cmd -j"$(nproc)" > /tmp/t16_build.log 2>&1; then
  echo "编译失败，日志尾部：" >&2
  tail -30 /tmp/t16_build.log >&2
  echo "T16 CMD: BUILD FAIL"
  exit 2
fi
ok "1. test_cmd 编译通过（独立 target，不影响三个进程）"

# ---------------------------------------------------------------- 2) + 3) 断言
echo "----------------------------------------"
echo "== 2/4 运行 test_cmd（纯 CPU：协议解码 + 节点热更）=="
TEST_OUT="$("./${BUILD}/bin/test_cmd" 2>&1)"
TEST_RC=$?
printf '%s\n' "$TEST_OUT" | tail -n 6
absorb "$TEST_OUT"
if [ "$TEST_RC" -eq 0 ]; then
  ok "2. test_cmd 退出码 0（$(printf '%s\n' "$TEST_OUT" | grep -c '^\[PASS\]') 项断言）"
else
  bad "2. test_cmd 退出码 ${TEST_RC}（见上方 FAIL 行）"
fi

# ---------------------------------------------------------------- 4) 源码守卫
echo "----------------------------------------"
echo "== 3/4 源码守卫（三处「命令成功但没效果」不许回归）=="

# 4a 分发器必须按协议表的 node 分流，而不是假设全是 OSD
BRIDGE="src/main/media/media_command_bridge.cpp"
if grep -q 'spec->node' "$BRIDGE" && grep -q 'NodeTarget::kVpss' "$BRIDGE" \
   && grep -q 'NodeTarget::kRecord' "$BRIDGE"; then
  ok "3a. 分发器按 spec->node 分流到 osd / vpss / record（不是只会 OSD）"
else
  bad "3a. 分发器没有按 spec->node 分流 —— 变倍 / 录像命令会打到 OsdNode 上"
fi
if grep -q 'collect_vpss' "$BRIDGE" && grep -q 'collect_record' "$BRIDGE"; then
  ok "3b. 三类节点各有 collect_*（channel 过滤口径共用 CollectNodes 模板）"
else
  bad "3b. 缺 collect_vpss / collect_record —— 新命令找不到目标节点"
fi

# 4b push 必须**每帧**重算"下游要不要编码包"
PUSH="src/pipeline/module_push/module_push.cpp"
if awk '/void PushNode::publish_encoded_packet/,/^}/' "$PUSH" | grep -q 'wants_encoded_packet()'; then
  ok "3c. push 每帧重算 wants_encoded_packet()（运行期开录制才可能录到）"
else
  bad "3c. push 只用 start() 的一次性快照 —— 命令打开录制也一段都录不到"
fi

# 4c record 的 wants_encoded_packet() 必须看运行期开关
REC_H="src/pipeline/module_record/module_record.h"
WEP="$(awk '/bool wants_encoded_packet/,/^  }/' "$REC_H")"
if printf '%s' "$WEP" | grep -q 'live_enable_'; then
  ok "3d. record 用运行期开关 live_enable_ 判断是否索取编码包"
else
  bad "3d. record 仍用配置项 enable_ —— 命令打开录制后 push 不会发布编码包"
fi
if printf '%s' "$WEP" | grep -q 'param_ready_' \
   && grep -q 'RecordNode::observe_packet' src/pipeline/module_record/module_record.cpp; then
  ok "3d-2. 关闭期也攒参数集（param_ready_ 探针）—— 否则运行期开录「参数集不完整」"
else
  bad "3d-2. 没有参数集探针：MPP 只在流启动时带 VPS/SPS/PPS，中途开录必失败"
fi

# 4d vpss 的 run() 必须在帧边界落地变倍（能力位只在流水线线程改）
VPSS="src/pipeline/module_vpss/module_vpss.cpp"
RUN_BODY="$(awk '/^void VpssNode::run\(\)/,/^}/' "$VPSS")"
if printf '%s' "$RUN_BODY" | grep -q 'zoom_pending_.exchange(false)' \
   && printf '%s' "$RUN_BODY" | grep -q 'reconcile_zoom()'; then
  ok "3e. vpss run() 在帧边界 reconcile_zoom()（不在 hot 线程改 need_process_）"
else
  bad "3e. vpss run() 没有落地热更 —— 变倍命令会只改期望值、画面不动"
fi

# 4e 协议防漂移：每条命令都有合法 node，且生成物与 json 一致
PROTO_OUT="$(python3 - "$ROOT/src/comm/protocol/media.json" <<'PY' 2>&1
import json, sys
path = sys.argv[1]
try:
    doc = json.load(open(path, encoding="utf-8"))
except Exception as e:
    print("[FAIL] 3f. media.json 无法解析: %s" % e); sys.exit(0)
cmds = doc.get("commands") or []
legal = {"osd", "vpss", "record"}
bad = [c.get("name", "?") for c in cmds if c.get("node") not in legal]
if bad:
    print("[FAIL] 3f. 这些命令的 node 缺失或非法（合法 %s）：%s" % (sorted(legal), ", ".join(bad)))
else:
    print("[PASS] 3f. %d 条命令都声明了合法 node（osd / vpss / record）" % len(cmds))
want = {"zoom.ratio": "vpss", "record.enable": "record", "osd.enable": "osd"}
wrong = [n for n, t in want.items()
         if next((c.get("node") for c in cmds if c.get("name") == n), None) != t]
if wrong:
    print("[FAIL] 3g. 关键命令的 node 归属不对：%s" % ", ".join(wrong))
else:
    print("[PASS] 3g. zoom.ratio→vpss / record.enable→record / osd.enable→osd")
PY
)"
printf '%s\n' "$PROTO_OUT"
absorb "$PROTO_OUT"

if python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json --check \
     > /tmp/t16_gen_check.log 2>&1; then
  ok "3h. 生成物与 media.json 一致（--check 无漂移）"
else
  bad "3h. 生成物漂移：$(tail -2 /tmp/t16_gen_check.log | tr '\n' ' ')"
fi

echo "----------------------------------------"
echo "T16 CMD: ${PASS} PASS / ${FAIL} FAIL / ${SKIP} SKIP"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
