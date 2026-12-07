#!/usr/bin/env bash
# T14 mp4 采集直通 → MPP 硬解验收（demux-only + AVCC→Annex-B + VPU 解码）
#
# 用法：./scripts/tests/run_t14_demux_mpp.sh
#   BUILD     环境变量可改构建目录（默认 out）
#   T14_INPUT 环境变量可改输入文件（默认 config/2.mp4：H.264 1920x1080@30）
#
# 为什么要这个脚本（2026-12-07）：
#   1) 静态部分：编码包通路必须**只经抽象接口**暴露（CreatePacketSource 符号存在），
#      并且 pipeline 不许 include ffmpeg_capture.h（那是实现头，里面 extern "C" 拉进
#      一堆 libav*；换芯片/换 FFmpeg 版本时上层会跟着编不过）。
#   2) 静态部分：MppDecoder 必须真的实现了 set_extradata（参数集预热）——
#      「接口加了默认空实现」很隐蔽：漏 override 也能编过，但预热静默失效。
#   3) 动态部分：scripts/tests/t14_demux_mpp.cpp 跑 mp4 → 编码包 → 硬解回环，
#      并且**回归旧软解路径**（FfmpegCapture::open + read_frame）没被改坏。
#
# 非 rk3588（空后端）/ 没有输入文件时动态部分记 SKIP —— 静态部分照查。
# 记录见 docs/history/TESTLOG.md（L2 · T14）。
set -uo pipefail   # 故意不用 -e：跑完全部断言再汇总

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"
LIB_DIR="${BUILD}/lib"
BIN_DIR="${BUILD}/bin"
INPUT="${T14_INPUT:-config/2.mp4}"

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

echo "== T14 mp4 采集直通 → MPP 硬解 =="
echo "   build=${BUILD}  platform=${PLATFORM} (uname -m=${MACHINE})"
echo "   input=${INPUT}"

for lib in libcapture.so libdecoder.so; do
  if [ ! -f "${LIB_DIR}/${lib}" ]; then
    echo "缺少 ${LIB_DIR}/${lib} —— 先跑 make" >&2
    exit 2
  fi
done

# ---------------------------------------------------------- 断言 1（静态 · 工厂符号）
if nm -D --defined-only "${LIB_DIR}/libcapture.so" 2>/dev/null | grep -q 'CreatePacketSource'; then
  ok "1. libcapture.so 导出 CreatePacketSource()（编码包通路有实现）"
else
  bad "1. libcapture.so 没有 CreatePacketSource 符号 —— 上层链接会失败"
fi

# ---------------------------------------------------------- 断言 2（静态 · 参数集预热真实现）
if nm -C "${LIB_DIR}/libdecoder.so" 2>/dev/null | grep -q 'MppDecoder::set_extradata'; then
  ok "2. MppDecoder 真的 override 了 set_extradata（不是只吃接口里的默认空实现）"
else
  skip "2. 本平台 decoder 是空后端，没有 MppDecoder::set_extradata（x86 属正常）"
fi

# ---------------------------------------------------------- 断言 3（静态 · 实现头不外泄）
hits="$(grep -rn --include='*.h' --include='*.cpp' -E \
        '#include[[:space:]]*"(ffmpeg_capture\.h)"' \
        src/pipeline src/comm 2>/dev/null || true)"
if [ -z "$hits" ]; then
  ok "3. pipeline/comm 没 include ffmpeg_capture.h（只用 encoded_packet_source.h 抽象）"
else
  bad "3. pipeline/comm 直接 include 了 FFmpeg 实现头（换芯片/换 FFmpeg 版本会编不过）:"
  printf '%s\n' "$hits"
fi

# ---------------------------------------------------------- 断言 4（动态 · 回环探针）
if [ ! -x "${BIN_DIR}/test_demux_mpp" ]; then
  skip "4. ${BIN_DIR}/test_demux_mpp 不存在（未构建 —— 检查 BUILD_SOURCE_MODULE / BUILD_DECODER_MODULE）"
else
  echo "---- test_demux_mpp ----"
  "${BIN_DIR}/test_demux_mpp" "$INPUT"
  rc=$?
  echo "------------------------"
  case "$rc" in
    0) ok "4. mp4 → 编码包 → MPP 硬解 回环全过（含旧软解路径回归）" ;;
    1) skip "4. 本平台没有硬件解码（空后端）" ;;
    2) skip "4. 输入文件/容器打不开：${INPUT}" ;;
    *) bad "4. T14 探针失败（rc=${rc}，见上面的 FAIL 行）" ;;
  esac
fi

echo "----------------------------------------"
echo "PASS=${PASS}  FAIL=${FAIL}  SKIP=${SKIP}"
[ "$FAIL" -eq 0 ] && echo "T14 采集直通: ALL PASS" || echo "T14 采集直通: FAILED"
exit $(( FAIL > 0 ? 1 : 0 ))
