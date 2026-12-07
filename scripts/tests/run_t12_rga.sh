#!/usr/bin/env bash
# T12 RGA 适配层验收（platform/rga 子库：librga_api.so）
#
# 用法：./scripts/tests/run_t12_rga.sh
#   BUILD 环境变量可改构建目录（默认 out）；与 make 同一棵构建树。
#
# 为什么要这个脚本（2026-12-07 RGA 收进 platform 层）：
#   1) 静态部分：把「依赖边界」变成断言 —— RGA 只允许出现在 pipeline_api 里，
#      evs_comm / evs_upgrade 这种不画图的进程**不许**被 DT_NEEDED librga。
#      以前这条纪律靠人看 CMakeLists（HANDOFF §2.5 第 8 条），T8 只覆盖了 MPP/RKNN。
#   2) 动态部分：像素级验证两个原语（crop_to_origin / blit）与参数闸门，见
#      scripts/tests/t12_rga.cpp。节点日志里的 `rga_fail=0` 只能说明"没报错"，
#      说明不了"落位对不对、有没有写坏别人的内存"。
#
# 非 rk3588（或 BUILD_RGA=OFF）时动态部分记 SKIP —— 静态部分照查。
# 记录见 docs/history/TESTLOG.md（L2 · T12）。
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

echo "== T12 RGA 适配层 =="
echo "   build=${BUILD}  platform=${PLATFORM} (uname -m=${MACHINE})"

if [ ! -f "${LIB_DIR}/librga_api.so" ]; then
  echo "缺少 ${LIB_DIR}/librga_api.so —— 先跑 make" >&2
  exit 2
fi

# ---------------------------------------------------------------- 断言 1~4（静态）
ok "1. librga_api.so 存在（platform/rga 子库已建）"

# 厂商库是 librga.so，自研库必须叫 librga_api.so —— 同名会让 DT_NEEDED 解析到自己身上
if readelf -d "${LIB_DIR}/librga_api.so" 2>/dev/null | grep -q 'SONAME.*\[librga_api.so\]'; then
  ok "2. SONAME = librga_api.so（未与厂商 librga.so 撞名）"
else
  bad "2. SONAME 不是 librga_api.so —— 会与厂商 librga.so 撞名（链接期 undefined reference 风暴）"
fi

if readelf -d "${LIB_DIR}/libpipeline_api.so" 2>/dev/null | grep -q 'Shared library: \[librga_api.so\]'; then
  ok "3. libpipeline_api.so 正确 DT_NEEDED librga_api（OSD PiP + AI 预处理共用）"
else
  bad "3. libpipeline_api.so 没有 DT_NEEDED librga_api"
fi

for bin in evs_comm evs_upgrade; do
  if [ ! -x "${BIN_DIR}/${bin}" ]; then
    skip "4. ${bin} 不存在（当前构建没选它）"
    continue
  fi
  if readelf -d "${BIN_DIR}/${bin}" 2>/dev/null | grep -q 'librga'; then
    bad "4. ${bin} 被 DT_NEEDED librga —— 不画图的进程不许加载硬件 2D"
  else
    ok "4. ${bin} 无 librga 依赖（RGA 没泄出 pipeline_api）"
  fi
done

# V4L2 采集的「YUYV → NV12 + 缩放」自 2026-12-07 起走 RGA（替 sws_scale），
# 所以 librga_api 必须出现在 libcapture.so 的 DT_NEEDED 里 —— 这一条是"代码里
# 写了 RGA 但链接没跟上"的机器证据（漏链时运行期是 undefined symbol / 直接回落 CPU，
# 日志里只会静默少一条「色转+缩放后端: rga」）。
if readelf -d "${LIB_DIR}/libcapture.so" 2>/dev/null | grep -q 'Shared library: \[librga_api.so\]'; then
  ok "6. libcapture.so 正确 DT_NEEDED librga_api（V4L2 采集用 RGA 替 sws_scale）"
else
  bad "6. libcapture.so 没有 DT_NEEDED librga_api —— V4L2 采集的 YUYV→NV12 只能走 CPU"
fi

# ---------------------------------------------------------------- 断言 5（动态）
if [ "$PLATFORM" != "rk3588" ]; then
  skip "5. 像素级探针（非 rk3588，没有硬件 2D）"
else
  if [ ! -x "${BIN_DIR}/test_rga" ]; then
    skip "5. ${BIN_DIR}/test_rga 不存在（未构建）"
  else
    echo "---- test_rga ----"
    "${BIN_DIR}/test_rga"
    rc=$?
    echo "------------------"
    case "$rc" in
      0) ok "5. 像素级探针全过（crop_to_origin / blit NV12→NV12 / blit NV12→RGB888 / 越界拒绝 / YUYV422→NV12 3 倍放大 / YUV420P 按预期被驱动拒）" ;;
      1) skip "5. 运行期 RGA 不可用（BUILD_RGA=OFF 或头库版本不匹配）" ;;
      *) bad "5. 像素级探针失败（rc=${rc}，见上面的 FAIL 行）" ;;
    esac
  fi
fi

echo "----------------------------------------"
echo "PASS=${PASS}  FAIL=${FAIL}  SKIP=${SKIP}"
[ "$FAIL" -eq 0 ] && echo "T12 RGA: ALL PASS" || echo "T12 RGA: FAILED"
exit $(( FAIL > 0 ? 1 : 0 ))
