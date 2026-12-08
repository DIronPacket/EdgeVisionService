#!/usr/bin/env bash
# T15 验收：VpssNode 电子变倍（ROI 纯函数 + 配置口径 + 三处"静默降级"回归守卫）
#
# 用法：
#   ./scripts/tests/run_t15_vpss.sh          # 全部离线检查，不需要硬件 / RGA / root
#
# 四步分别守什么：
#   1) 编译 test_vpss（链接 pipeline_api，复用**同一份** VpssNode::ZoomRoi）
#   2) 跑断言：4:2:0 偶数对齐 / 帧内夹紧 / ≥2x2 / 幂等（违反任一条 RGA 会整帧失败）
#   3) 配置口径：config/node.json 的 zoom.ratio ∈ [1,7]、out_frames ∈ [2,32]，
#      且 **ratio 与 push.src_slot 必须一致**（ratio>1 配 nv12 = 白配；
#      ratio=1 配 vpss_out = 多一次回退告警）—— 这两个错都只表现为"画面没变"，
#      人眼看不出是配置写错还是代码没生效。
#   4) 源码守卫（防回归的两处静默降级）：
#      · need_process_ 的表达式里必须出现 zoom_enabled_（否则只配变倍 → 判成透传）
#      · run() 的透传判据里必须出现 zoom_enabled_（同上，两处缺一即失效）
#      证明见 docs/history/TESTLOG.md（L2 · T15）与 BUG_CASES §2.55。
set -uo pipefail   # 故意不用 -e：要跑完所有断言再汇总

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"
CFG="${EVS_T15_CFG:-config/node.json}"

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

echo "== T15 VPSS 电子变倍验收 =="
echo "   build=${BUILD}  cfg=${CFG}"

# ---------------------------------------------------------------- 1) 编译
echo "----------------------------------------"
echo "== 1/4 编译 test_vpss =="
cmake -S . -B "${BUILD}" > /tmp/t15_cmake.log 2>&1
if ! cmake --build "${BUILD}" --target test_vpss -j"$(nproc)" > /tmp/t15_build.log 2>&1; then
  echo "编译失败，日志尾部：" >&2
  tail -30 /tmp/t15_build.log >&2
  echo "T15 VPSS: BUILD FAIL"
  exit 2
fi
ok "1. test_vpss 编译通过（独立 target，不影响其他进程）"

# ---------------------------------------------------------------- 2) 断言
echo "----------------------------------------"
echo "== 2/4 运行 test_vpss（纯 CPU，不碰 RGA）=="
TEST_OUT="$("./${BUILD}/bin/test_vpss" 2>&1)"
TEST_RC=$?
printf '%s\n' "$TEST_OUT" | tail -n 8
absorb "$TEST_OUT"
if [ "$TEST_RC" -eq 0 ]; then
  ok "2. test_vpss 退出码 0（$(printf '%s\n' "$TEST_OUT" | grep -c '^\[PASS\]') 项断言）"
else
  bad "2. test_vpss 退出码 ${TEST_RC}（见上方 FAIL 行）"
fi

# ---------------------------------------------------------------- 3) 配置口径
echo "----------------------------------------"
echo "== 3/4 配置口径（zoom.ratio / out_frames / push.src_slot 三者自洽）=="
CFG_OUT="$(python3 - "$CFG" <<'PY' 2>&1
import json, sys
path = sys.argv[1]
try:
    j = json.load(open(path))
except Exception as e:
    print("[FAIL] 3a. 配置无法解析: %s" % e); sys.exit(0)

checked = 0
for p in j.get("pipelines", []):
    nodes = p.get("nodes", [])
    vpss = next((n for n in nodes if n.get("type") == "vpss"), None)
    push = next((n for n in nodes if n.get("type") == "push"), None)
    if vpss is None:
        continue
    cfg = vpss.get("config", {}) or {}
    zoom = cfg.get("zoom", {}) or {}
    ratio = float(zoom.get("ratio", 1.0))
    frames = int(cfg.get("out_frames", 12))
    name = p.get("name", "?")
    checked += 1
    if 1.0 <= ratio <= 7.0:
        print("[PASS] 3b. %s vpss.zoom.ratio=%.2f 在 [1,7]（8× 会被 RGA 驱动拒单）" % (name, ratio))
    else:
        print("[FAIL] 3b. %s vpss.zoom.ratio=%.2f 越界（合法 1.0~7.0）" % (name, ratio))
    if 2 <= frames <= 32:
        print("[PASS] 3c. %s vpss.out_frames=%d 在 [2,32]" % (name, frames))
    else:
        print("[FAIL] 3c. %s vpss.out_frames=%d 越界（合法 2~32）" % (name, frames))
    cx = float(zoom.get("cx", 0.5)); cy = float(zoom.get("cy", 0.5))
    if 0.0 <= cx <= 1.0 and 0.0 <= cy <= 1.0:
        print("[PASS] 3d. %s zoom 取景中心 (%.2f,%.2f) 归一化合法" % (name, cx, cy))
    else:
        print("[FAIL] 3d. %s zoom 取景中心 (%.2f,%.2f) 越界（合法 0~1）" % (name, cx, cy))
    if push is not None:
        slot = (push.get("config", {}) or {}).get("src_slot", "nv12")
        want = "vpss_out" if ratio > 1.0 else "nv12"
        if slot == want:
            print("[PASS] 3e. %s push.src_slot=%s 与 zoom.ratio=%.2f 自洽" % (name, slot, ratio))
        else:
            print("[FAIL] 3e. %s push.src_slot=%s 与 zoom.ratio=%.2f 不自洽（应为 %s；"
                  "否则变倍白配 / 白回退一次）" % (name, slot, ratio, want))
if checked == 0:
    print("[SKIP] 3a. 配置里没有 vpss 节点")
elif checked > 0:
    print("[PASS] 3a. 共检查 %d 条带 vpss 的链路" % checked)
PY
)"
printf '%s\n' "$CFG_OUT"
absorb "$CFG_OUT"

# ---------------------------------------------------------------- 4) 源码守卫
echo "----------------------------------------"
echo "== 4/4 源码守卫（两处静默降级不许回归）=="
SRC="src/pipeline/module_vpss/module_vpss.cpp"
if grep -qE 'need_process_ = zoom_enabled_' "$SRC"; then
  ok "4a. need_process_ 把 zoom_enabled_ 算进去了（否则只配变倍会被判成透传）"
else
  bad "4a. need_process_ 没有包含 zoom_enabled_（只配变倍 = 静默透传）"
fi
if grep -qE '!pre_opened_ && !zoom_enabled_' "$SRC"; then
  ok "4b. run() 透传判据同时看 pre_opened_ 与 zoom_enabled_"
else
  bad "4b. run() 透传判据只看 pre_opened_（只配变倍时预处理门面本来就不开 → 画面不变）"
fi
if grep -qE 'FrameRef\(' "$SRC"; then
  ok "4c. 输出帧以 FrameRef（借用视图）挂槽位，不与 MemMeta::clear() 抢所有权"
else
  bad "4c. 输出帧没有用 FrameRef —— 直接 set_ptr(dst) 会与 clear() 双重 delete"
fi

echo "----------------------------------------"
echo "T15 VPSS: ${PASS} PASS / ${FAIL} FAIL / ${SKIP} SKIP"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
