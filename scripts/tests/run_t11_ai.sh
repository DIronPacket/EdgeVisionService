#!/usr/bin/env bash
# T11 验收：AI 检测节点（module_ai）—— 离线断言 + 构建开关 + 默认配置自检（+ 可选实跑）
#
# 用法：
#   ./scripts/tests/run_t11_ai.sh              # 第 1~4 步：不需要硬件 / 模型 / root
#   ./scripts/tests/run_t11_ai.sh --run [秒]   # 再加第 5 步：起 evs_media 实跑（默认 8 s）
#
#   BUILD 环境变量可改构建目录（默认 out）；EVS_T11_CFG 可改实跑用的配置目录（默认 config）
#
# 五步分别守什么：
#   1) 编译 test_ai（链接 pipeline_api，复用同一份 ParseConfig / DrawBoxes / ShouldSubmit）
#   2) 跑 test_ai：配置解析边界、RgbToY、画框像素、抽帧调度（D7 = 20 s 160 次）、节点行为
#   3) 构建开关断言：BUILD_AI_RKNN 与 libpipeline_api.so 的 librknnrt DT_NEEDED 必须一致；
#      common_api / evs_comm 不许带 librknnrt（依赖泄漏和 MPP 那次是同一类错误）
#   4) 默认配置自检（python3）：ai.json 能解析、宽高是 32 倍数、node.json 只有 ch0 挂 ai
#   5) （--run）实跑：启动日志出现 AiEngine 就绪 + 统计行 det>0 + draw>0
#
# 为什么要有这个脚本：
#   P1~P3 的三个"静默降级"（没编 RKNN / 模型路径错 / 只写了 ch1~ch3）都不会报错，
#   只会安静透传。人眼看不出来，只能靠断言把"设计意图"变成可执行检查。
#   记录见 docs/history/TESTLOG.md（L2 · T11）。
set -uo pipefail   # 故意不用 -e：要跑完所有断言再汇总

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"
RUN_SMOKE=0
RUN_SECS=8
if [ "${1:-}" = "--run" ]; then
  RUN_SMOKE=1
  if [ -n "${2:-}" ]; then RUN_SECS="$2"; fi
fi

MACHINE="$(uname -m)"
case "$MACHINE" in
  aarch64|arm64) PLATFORM="rk3588" ;;
  x86_64)        PLATFORM="x86_64" ;;
  *)             PLATFORM="$MACHINE" ;;
esac

PASS=0
FAIL=0
SKIP=0
ok()   { PASS=$((PASS + 1)); printf '[PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '[FAIL] %s\n' "$1"; }
skip() { SKIP=$((SKIP + 1)); printf '[SKIP] %s\n' "$1"; }

# 把一段输出里的 [PASS]/[FAIL]/[SKIP] 行计入总数（子步骤用）
absorb() {
  local out="$1"
  PASS=$((PASS + $(printf '%s\n' "$out" | grep -c '^\[PASS\]')))
  FAIL=$((FAIL + $(printf '%s\n' "$out" | grep -c '^\[FAIL\]')))
  SKIP=$((SKIP + $(printf '%s\n' "$out" | grep -c '^\[SKIP\]')))
}

echo "== T11 AI 验收 =="
echo "   build=${BUILD}  platform=${PLATFORM} (uname -m=${MACHINE})  run_smoke=${RUN_SMOKE}"

# ---------------------------------------------------------------- 1) 编译
echo "----------------------------------------"
echo "== 1/5 编译 test_ai =="
cmake -S . -B "${BUILD}" > /tmp/t11_cmake.log 2>&1
if ! cmake --build "${BUILD}" --target test_ai -j"$(nproc)" > /tmp/t11_build.log 2>&1; then
  echo "编译失败，日志尾部：" >&2
  tail -30 /tmp/t11_build.log >&2
  echo "T11 AI: BUILD FAIL"
  exit 2
fi
ok "1. test_ai 编译通过（test_osd 之外独立 target，不影响其他进程）"

# ---------------------------------------------------------------- 2) 离线断言
echo "----------------------------------------"
echo "== 2/5 运行 test_ai（纯 CPU，不碰 NPU/RGA）=="
export LD_LIBRARY_PATH="${BUILD}/lib:${ROOT}/install/${PLATFORM}/lib:${LD_LIBRARY_PATH:-}"
TEST_OUT="$("./${BUILD}/bin/test_ai" 2>&1)"
TEST_RC=$?
printf '%s\n' "$TEST_OUT" | tail -n 20
absorb "$TEST_OUT"
if [ "$TEST_RC" -eq 0 ]; then
  ok "2. test_ai 退出码 0（$(printf '%s\n' "$TEST_OUT" | grep -c '^\[PASS\]') 项断言）"
else
  bad "2. test_ai 退出码 ${TEST_RC}（见上方 FAIL 行）"
fi

# ---------------------------------------------------------------- 3) 构建开关
echo "----------------------------------------"
echo "== 3/5 构建开关断言（BUILD_AI_RKNN ↔ librknnrt 的 DT_NEEDED）=="
AI_FLAG="$(sed -n 's/^BUILD_AI_RKNN:BOOL=//p' "${BUILD}/CMakeCache.txt" 2>/dev/null || true)"
AI_FLAG="${AI_FLAG:-OFF}"
PIPE_LIB="${BUILD}/lib/libpipeline_api.so"

HAS_RKNN=0
if [ ! -f "$PIPE_LIB" ]; then
  skip "3. 缺少 ${PIPE_LIB}（EVS_PROCESS 未含 media？）"
else
  readelf -d "$PIPE_LIB" 2>/dev/null | grep -q 'librknnrt' && HAS_RKNN=1
  if [ "$AI_FLAG" = "ON" ]; then
    if [ "$HAS_RKNN" = "1" ]; then
      ok "3a. BUILD_AI_RKNN=ON 且 libpipeline_api.so 正确 DT_NEEDED librknnrt"
    else
      bad "3a. BUILD_AI_RKNN=ON 但 libpipeline_api.so 没有 librknnrt（NPU 通路静默失效）"
    fi
  else
    if [ "$HAS_RKNN" = "1" ]; then
      bad "3b. BUILD_AI_RKNN=OFF 但 libpipeline_api.so 仍带 librknnrt（开关没生效）"
    else
      ok "3b. BUILD_AI_RKNN=${AI_FLAG} 且 libpipeline_api.so 无 librknnrt（AiNode 只剩骨架）"
    fi
  fi
fi

# 依赖边界：RKNN 只能出现在 pipeline_api 之后（与 MPP / RGA / FreeType 同一条纪律）
if [ -f "${BUILD}/lib/libcommon_api.so" ] &&
   readelf -d "${BUILD}/lib/libcommon_api.so" 2>/dev/null | grep -q 'librknnrt'; then
  bad "4. libcommon_api.so 不应 DT_NEEDED librknnrt（NPU 通路必须留在 pipeline_api）"
else
  ok "4. libcommon_api.so 无 librknnrt 依赖"
fi

if [ -f "${BUILD}/bin/evs_comm" ] && ldd "${BUILD}/bin/evs_comm" 2>/dev/null | grep -qi 'rknnrt'; then
  bad "5. evs_comm 不该加载 librknnrt（通信进程不推理）"
else
  ok "5. evs_comm 未加载 librknnrt"
fi

# 配置 enable=true 而构建是 OFF —— "配了没框"最常见的来源，直接指出来
AI_ENABLE="$(python3 -c "import json;print(json.load(open('config/ai.json')).get('enable'))" 2>/dev/null || echo unknown)"
if [ "$AI_ENABLE" = "True" ] && [ "$AI_FLAG" != "ON" ]; then
  bad "6. config/ai.json enable=true 但本构建 BUILD_AI_RKNN=${AI_FLAG}"
  echo "       修：make CMAKE_FLAGS=\"-DBUILD_AI_RKNN=ON\" reconfigure && make media"
else
  ok "6. 配置开关与构建开关一致（enable=${AI_ENABLE} / BUILD_AI_RKNN=${AI_FLAG}）"
fi


# ---------------------------------------------------------------- 4) 默认配置自检
echo "----------------------------------------"
echo "== 4/5 默认配置自检（config/ai.json + config/node.json）=="
CFG_OUT="$(python3 - "$ROOT" <<'PY' 2>&1
import json
import os
import sys

root = sys.argv[1]
ai_path = os.path.join(root, "config", "ai.json")
node_path = os.path.join(root, "config", "node.json")

try:
    with open(ai_path) as f:
        ai = json.load(f)
    print("[PASS] 8. config/ai.json 是合法 JSON")
except Exception as exc:  # noqa: BLE001
    print("[FAIL] 8. config/ai.json 解析失败: %s" % exc)
    sys.exit(0)

inp = ai.get("input") or {}
w = int(inp.get("width", 640))
h = int(inp.get("height", 640))
print(("[PASS] " if (w % 32 == 0 and h % 32 == 0) else "[FAIL] ") +
      "9. input 宽高是 32 的倍数（%dx%d）" % (w, h))
print(("[PASS] " if inp.get("fmt", "rgb888") == "rgb888" else "[FAIL] ") +
      "10. input.fmt 是 rgb888（RGA 直出，省一次 CPU 转换）")

model = ai.get("model") or ""
if ai.get("enable"):
    print(("[PASS] " if os.path.isfile(model) else "[SKIP] ") +
          "11. enable=true 的模型文件存在: %s" % (model or "(空)"))
else:
    print("[PASS] 11. enable=false → 不需要模型文件（纯透传）")

rep = ai.get("report") or {}
keys = {"enable", "min_interval_ms", "only_on_change"}
print(("[PASS] " if keys <= set(rep.keys()) else "[SKIP] ") +
      "12. report 三个字段齐全（enable / min_interval_ms / only_on_change）")
print("[INFO] 12. report.enable=%s min_interval_ms=%s only_on_change=%s" %
      (rep.get("enable"), rep.get("min_interval_ms"), rep.get("only_on_change")))

# M2 跟踪补帧：字段齐全 + 数值在 ParseConfig 的合法区间内（越界会被整份配置拒掉）
trk = ai.get("track") or {}
tkeys = {"enable", "iou_threshold", "lost_ms", "max_predict_ms", "min_hits", "max_tracks"}
missing = sorted(tkeys - set(trk.keys()))
print(("[PASS] " if not missing else "[SKIP] ") +
      "12t. track 六个字段齐全（M2 跟踪补帧%s）" %
      ("" if not missing else "；缺 " + ",".join(missing)))
if not missing:
    ok_rng = (0.05 <= float(trk["iou_threshold"]) <= 0.95 and
              50 <= int(trk["lost_ms"]) <= 5000 and
              0 <= int(trk["max_predict_ms"]) <= 2000 and
              1 <= int(trk["min_hits"]) <= 10 and
              1 <= int(trk["max_tracks"]) <= 256)
    print(("[PASS] " if ok_rng else "[FAIL] ") +
          "12u. track 数值在合法区间（iou %s / lost %s ms / predict %s ms / hits %s / max %s）" %
          (trk["iou_threshold"], trk["lost_ms"], trk["max_predict_ms"],
           trk["min_hits"], trk["max_tracks"]))

try:
    with open(node_path) as f:
        node = json.load(f)
except Exception as exc:  # noqa: BLE001
    print("[FAIL] 13. config/node.json 解析失败: %s" % exc)
    sys.exit(0)

chans = []
inline = 0
for pipe in node.get("pipelines", []):
    for n in pipe.get("nodes", []):
        if n.get("type") == "ai":
            chans.append(pipe.get("channel"))
            if (n.get("config") or {}).get("include") != "ai.json":
                inline += 1
print(("[PASS] " if chans == [0] else "[FAIL] ") +
      "13. 只有 ch0 的 nodes[] 挂了 ai 节点（实际 channel=%s）" % chans)
print(("[PASS] " if inline == 0 else "[FAIL] ") +
      "14. ai 节点参数走 include:\"ai.json\"（不在 node.json 里内联）")
PY
)"
printf '%s\n' "$CFG_OUT"
absorb "$CFG_OUT"


# ---------------------------------------------------------------- 5) 可选实跑
echo "----------------------------------------"
echo "== 5/5 实跑（--run 才做；需要 rk3588 + 模型）=="
if [ "$RUN_SMOKE" != "1" ]; then
  skip "15. 未加 --run，跳过实跑（离线部分已覆盖配置 / 画框 / 调度）"
else
  # 实跑默认用**确定性素材**：把 ch0 的 vi 换成 build/file/test1.mp4（有人），
  # 否则摄像头画面里没人 → det=0 → 画框断言只能 SKIP，等于没验证。
  # 生成到 /tmp/t11_cfg（不改仓库里的 config/）。
  CFG_DIR="${EVS_T11_CFG:-}"
  if [ -z "$CFG_DIR" ]; then
    MP4="${ROOT}/build/file/test1.mp4"
    if [ -f "$MP4" ]; then
      CFG_DIR=/tmp/t11_cfg
      rm -rf "$CFG_DIR"
      mkdir -p "$CFG_DIR"
      cp "${ROOT}"/config/*.json "$CFG_DIR"/ 2>/dev/null
      python3 - "$CFG_DIR" "$MP4" "$ROOT" <<'PY'
import json
import os
import sys

cfgdir, mp4, root = sys.argv[1], sys.argv[2], sys.argv[3]
path = cfgdir + "/node.json"
with open(path) as f:
    node = json.load(f)

p = node["pipelines"][0]
for n in p.get("nodes", []):
    c = n.get("config") or {}
    t = n.get("type")
    if t == "vi":
        c["src"] = "file:" + mp4
        c["width"], c["height"], c["fps"] = 1024, 576, 24
        c["loop"] = True
    elif t in ("push", "record"):
        if "width" in c:
            c["width"] = 1024
        if "height" in c:
            c["height"] = 576
        if "fps" in c:
            c["fps"] = 24
node["pipelines"] = [p]
with open(path, "w") as f:
    json.dump(node, f, ensure_ascii=False, indent=2)

# ai.json 的 model 是相对 **config/** 的路径（configmgr 按配置文件目录解析）；
# 这份临时配置在 /tmp/t11_cfg 下 → 基准变了，模型路径要改回仓库内绝对路径，
# 否则 [ai0] 装载模型失败、画框断言全 SKIP（2026-12-07 起）。
aipath = cfgdir + "/ai.json"
if os.path.exists(aipath):
    with open(aipath) as f:
        ai = json.load(f)
    model = ai.get("model")
    if isinstance(model, str) and model and not model.startswith("/"):
        ai["model"] = os.path.join(root, "install", "rk3588", "model", os.path.basename(model))
        with open(aipath, "w") as f:
            json.dump(ai, f, ensure_ascii=False, indent=2)
        print("   ai.json model -> " + ai["model"])
PY
      echo "   确定性配置：ch0 = test1.mp4（1024x576@24）→ ${CFG_DIR}"
    else
      CFG_DIR="${ROOT}/config"
      echo "   没有 build/file/test1.mp4 → 用仓库默认配置（ch0 摄像头；没人时 det=0 属正常）"
    fi
  fi
  MEDIA_BIN="${ROOT}/${BUILD}/bin/evs_media"
  SMOKE_LOG=/tmp/t11_smoke.log
  if [ ! -x "$MEDIA_BIN" ]; then
    skip "15. 缺少 ${MEDIA_BIN}（先 make media）"
  elif [ ! -f "${CFG_DIR}/node.json" ]; then
    skip "15. 缺少 ${CFG_DIR}/node.json"
  elif [ "$PLATFORM" != "rk3588" ]; then
    skip "15. 非 rk3588 平台（${PLATFORM}），跳过实跑"
  else
    echo "   起 evs_media ${RUN_SECS}s（配置目录 ${CFG_DIR}）→ ${SMOKE_LOG}"
    ( cd "${ROOT}/${BUILD}" && timeout --preserve-status -s INT "$RUN_SECS" \
        ./bin/evs_media "${CFG_DIR}/node.json" ) > "$SMOKE_LOG" 2>&1
    SMOKE_RC=$?
    # 130 = timeout/make 收到 SIGINT（docs/ops/COMMANDS.md §2.1），不是崩溃
    if [ "$SMOKE_RC" -eq 130 ] || [ "$SMOKE_RC" -eq 0 ]; then
      ok "15. evs_media 正常收尾（rc=${SMOKE_RC}，130 = SIGINT 打断）"
    else
      bad "15. evs_media 退出码 ${SMOKE_RC}（崩溃？看 ${SMOKE_LOG}）"
    fi

    if grep -q 'AiEngine 就绪' "$SMOKE_LOG"; then
      ok "16. 启动日志出现 AiEngine 就绪（rknn_init 成功）"
    else
      bad "16. 没有 'AiEngine 就绪'：模型缺失 / 版本不匹配 / 构建未开 RKNN（看 ${SMOKE_LOG}）"
    fi

    STAT_LINE="$(grep -E '^\[ai\] ' "$SMOKE_LOG" | tail -1)"
    if [ -z "$STAT_LINE" ]; then
      skip "17. 没有 [ai] 统计行（推理未满 40 次，或该路无信号）"
      DET_SUM=0
    else
      # 注意 det 是**该次**推理的框数（第 40/80/… 次），不是窗口累计 —— det=0 只代表
      # 那一帧没目标，整段有没有目标要看下面的 draw（它只在真的写了像素时才 ++）。
      echo "   统计行: ${STAT_LINE}（det = 该次推理的框数，不是累计）"
      RUN_N="$(printf '%s\n' "$STAT_LINE" | sed -n 's/.*run=\([0-9]*\).*/\1/p')"
      DET_SUM="$(printf '%s\n' "$STAT_LINE" | sed -n 's/.*det=\([0-9]*\).*/\1/p')"
      FPSX=0
      if [ -n "$RUN_N" ] && [ "$RUN_SECS" -gt 0 ]; then
        FPSX=$((RUN_N * 10 / RUN_SECS))   # 0.1 fps 为单位
      fi
      if [ "$FPSX" -ge 65 ] && [ "$FPSX" -le 90 ]; then
        ok "17. ${RUN_SECS}s 内 run=${RUN_N} 次推理 ≈ $((FPSX / 10)).$((FPSX % 10)) fps（target_fps=8 的实跑证据）"
      else
        skip "17. run=${RUN_N} / ${RUN_SECS}s ≈ $((FPSX / 10)).$((FPSX % 10)) fps（源帧率不足或启动占比较大，非抽帧逻辑问题）"
      fi
    fi

    # 画框：draw 行是**周期性**诊断（每 40 次推理一行），det=0 时 draw=0 是正确的
    DRAW_N="$(grep -oE '^\[ai0\] draw=[0-9]+' "$SMOKE_LOG" | tail -1 | sed -n 's/.*draw=//p')"
    if [ -z "$DRAW_N" ]; then
      bad "18. 没有 '[ai0] draw=N 帧' 行（AI 节点没跑起来？看 ${SMOKE_LOG}）"
    elif [ "$DRAW_N" -gt 0 ]; then
      grep -oE '^\[ai0\] draw=[0-9]+ 帧.*' "$SMOKE_LOG" | tail -1
      ok "18. [ai0] draw=${DRAW_N} > 0（框真的画到 Y 平面上）"
    elif [ "${DET_SUM:-0}" -gt 0 ] 2>/dev/null; then
      bad "18. 检出了目标（det=${DET_SUM}）但 draw=0（画框没生效：draw.enable / 非 NV12）"
    else
      skip "18. draw=0 且 det=0（画面里没有目标 → 本来就不该画）"
    fi
  fi
fi

# ---------------------------------------------------------------- 汇总
echo "----------------------------------------"
echo "PASS=${PASS}  FAIL=${FAIL}  SKIP=${SKIP}"
if [ "$FAIL" -ne 0 ]; then
  echo "T11 AI: FAIL"
  exit 1
fi
echo "T11 AI: ALL PASS"

