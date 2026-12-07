#!/usr/bin/env bash
# T13 编解码适配器验收（platform 层：encoder 工厂 + decoder 工厂）
#
# 用法：./scripts/tests/run_t13_adapters.sh
#   BUILD 环境变量可改构建目录（默认 out）；与 make 同一棵构建树。
#
# 为什么要这个脚本（2026-12-07 "外层只调用" 收口）：
#   1) 静态部分：把「pipeline 不许 include RK 实现头」变成断言。
#      以前这条纪律只写在文档里 —— module_push.h 一边 include rk_mpp_encoder.h
#      → rockchip/rk_mpi.h，一边又宣称"platform 隔离"，换芯片第一个编不过的
#      反而是 pipeline（含 node_factory.cpp）。
#   2) 静态部分：两个工厂符号必须真的存在（decoder 侧曾长期只有声明没实现，
#      任何调用都是链接错误；这种"缺实现"只有查符号表才能发现）。
#   3) 动态部分：scripts/tests/t13_adapters.cpp 跑「编码 → 解码」回环 ——
#      MppDecoder 从写下那天起就没有调用方，本轮才第一次被执行。
#
# 非 rk3588（空后端）时动态部分记 SKIP —— 静态部分照查。
# 记录见 docs/history/TESTLOG.md（L2 · T13）。
set -uo pipefail   # 故意不用 -e：跑完全部断言再汇总

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"
LIB_DIR="${BUILD}/lib"
BIN_DIR="${BUILD}/bin"

MACHINE="$(uname -m)"
case "$MACHINE" in
  aarch64|arm64) PLATFORM="rk3588" ;;
  x86_64)        PLATFORM="x86_64" ;;
  *)             PLATFORM="$MACHINE" ;;
esac

LD_LIBRARY_PATH="${ROOT}/${LIB_DIR}:${ROOT}/install/${PLATFORM}/lib:${LD_LIBRARY_PATH:-}"
export LD_LIBRARY_PATH

PASS=0
FAIL=0
SKIP=0

ok()   { PASS=$((PASS + 1)); printf '[PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '[FAIL] %s\n' "$1"; }
skip() { SKIP=$((SKIP + 1)); printf '[SKIP] %s\n' "$1"; }

echo "== T13 编解码适配器 =="
echo "   build=${BUILD}  platform=${PLATFORM} (uname -m=${MACHINE})"

for lib in libencoder.so libdecoder.so; do
  if [ ! -f "${LIB_DIR}/${lib}" ]; then
    echo "缺少 ${LIB_DIR}/${lib} —— 先跑 make" >&2
    exit 2
  fi
done

# ---------------------------------------------------------- 断言 1（静态 · 依赖方向）
# pipeline 里只许出现 platform/include 的**抽象接口**头，不许出现实现头
hits="$(grep -rn --include='*.h' --include='*.cpp' -E \
        '#include[[:space:]]*"(rk_mpp_[a-z]+\.h|im2d\.h|rockchip/[^"]+)"' \
        src/pipeline 2>/dev/null || true)"
if [ -z "$hits" ]; then
  ok "1. src/pipeline 无 RK 实现头 include（只依赖 platform/include 的接口）"
else
  bad "1. src/pipeline 仍在 include RK 实现头（换芯片时 pipeline 会编不过）:"
  printf '%s\n' "$hits"
fi

# ---------------------------------------------------------- 断言 2~3（静态 · 工厂符号）
if nm -D --defined-only "${LIB_DIR}/libencoder.so" 2>/dev/null | grep -q 'CreateEncoder'; then
  ok "2. libencoder.so 导出 CreateEncoder()（工厂有实现，上层不再 new 具体类）"
else
  bad "2. libencoder.so 没有 CreateEncoder 符号 —— module_push 链接会失败"
fi

if nm -D --defined-only "${LIB_DIR}/libdecoder.so" 2>/dev/null | grep -q 'create_decoder'; then
  ok "3. libdecoder.so 导出 create_decoder()（历史孤儿声明已闭环）"
else
  bad "3. libdecoder.so 没有 create_decoder 符号 —— 声明了却没实现（调用即链接错误）"
fi

# ---------------------------------------------------------- 断言 4（静态 · 不漏给不画图的进程）
for bin in evs_comm evs_upgrade; do
  if [ ! -x "${BIN_DIR}/${bin}" ]; then
    skip "4. ${bin} 不存在（当前构建没选它）"
    continue
  fi
  if readelf -d "${BIN_DIR}/${bin}" 2>/dev/null | grep -qE 'libencoder|libdecoder'; then
    bad "4. ${bin} 被 DT_NEEDED 编解码器 —— 不推流/不录像的进程不该背 MPU 依赖"
  else
    ok "4. ${bin} 无编解码器依赖（encoder/decoder 没泄出 pipeline_api）"
  fi
done

# ---------------------------------------------------------- 断言 5（动态 · 编→解回环）
if [ ! -x "${BIN_DIR}/test_adapters" ]; then
  skip "5. ${BIN_DIR}/test_adapters 不存在（未构建 —— 检查 BUILD_ENCODER_MODULE / BUILD_DECODER_MODULE）"
else
  echo "---- test_adapters ----"
  "${BIN_DIR}/test_adapters"
  rc=$?
  echo "-----------------------"
  case "$rc" in
    0) ok "5. 编解码适配器探针全过（工厂 + 编码 3 帧 + Annex-B + 解码回环）" ;;
    1) skip "5. 本平台没有硬件编解码（空后端）" ;;
    *) bad "5. 编解码适配器探针失败（rc=${rc}，见上面的 FAIL 行）" ;;
  esac
fi

echo "----------------------------------------"
echo "PASS=${PASS}  FAIL=${FAIL}  SKIP=${SKIP}"
[ "$FAIL" -eq 0 ] && echo "T13 适配器: ALL PASS" || echo "T13 适配器: FAILED"
exit $(( FAIL > 0 ? 1 : 0 ))
