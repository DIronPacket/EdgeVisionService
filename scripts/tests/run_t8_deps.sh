#!/usr/bin/env bash
# T8 依赖守卫（库边界断言）：MPP 只允许出现在真正分配/解码帧的目标里
#
# 用法：./scripts/tests/run_t8_deps.sh
#   BUILD 环境变量可改构建目录（默认 out）。
# 特点：纯静态检查（readelf / nm / ldd），不启动任何进程、不碰硬件、不需要 root。
#       只需要先构建过一遍（make），否则相关文件不存在会 SKIP。
#
# 为什么要有这个脚本：
#   frame_mem.cpp 曾经编进 common_api，于是 libcommon_api.so 对 librockchip_mpp.so
#   产生 DT_NEEDED —— evs_comm / evs_upgrade 这种完全不碰视频的进程一启动也会
#   加载 MPP 库（板端 log 多一行 `mpp[..]: mpp_platform: client 12 driver is not
#   ready!`）。把帧内存池拆成 frame_pool_api 之后，靠人眼看 CMakeLists 是守不住的：
#   只要有人把 frame_mem.cpp 挪回 common_api、或给 comm 加一行链接，问题就静默回来。
#   这里把"设计意图"变成可执行断言：谁能带 MPP、谁不能带，一条条检查。
#
# 记录见 docs/history/TESTLOG.md（L2 · T8）。
set -uo pipefail   # 故意不用 -e：要跑完全部断言再汇总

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

LD_LIBRARY_PATH="${LIB_DIR}:${ROOT}/install/${PLATFORM}/lib:${LD_LIBRARY_PATH:-}"
export LD_LIBRARY_PATH

PASS=0
FAIL=0
SKIP=0

ok()   { PASS=$((PASS + 1)); printf '[PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '[FAIL] %s\n' "$1"; }
skip() { SKIP=$((SKIP + 1)); printf '[SKIP] %s\n' "$1"; }

echo "== T8 依赖守卫 =="
echo "   build=${BUILD}  platform=${PLATFORM} (uname -m=${MACHINE})"

if [ ! -f "${LIB_DIR}/libcommon_api.so" ]; then
  echo "缺少 ${LIB_DIR}/libcommon_api.so —— 先跑 make" >&2
  exit 2
fi

# ---------------------------------------------------------------- 断言 1~3
# common_api：不得带 MPP（DT_NEEDED 与未定义符号都不许有）
if readelf -d "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q 'Shared library: \[librockchip_mpp'; then
  bad "1. libcommon_api.so 不应 DT_NEEDED librockchip_mpp（帧内存池必须留在 frame_pool_api）"
else
  ok "1. libcommon_api.so 无 librockchip_mpp 的 DT_NEEDED"
fi

if nm -D --undefined-only "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q ' mpp_'; then
  bad "2. libcommon_api.so 仍有未定义的 mpp_* 符号（有人把 MPP 调用编回去了）"
else
  ok "2. libcommon_api.so 无未定义 mpp_* 符号"
fi

# common_api 也不该自己实现 FrameMem*（实现必须在 frame_pool_api）
if nm -D --defined-only "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q 'FrameMemAlloc'; then
  bad "3. libcommon_api.so 定义了 pool::FrameMemAlloc（frame_mem.cpp 被挪回 common_api 了）"
else
  ok "3. libcommon_api.so 不含 pool::FrameMemAlloc 定义"
fi

# ---------------------------------------------------------------- 断言 4~6
# frame_pool_api：必须存在，且是唯一带 MPP 的公共库；FrameMem* 实现在这里
if [ -f "${LIB_DIR}/libframe_pool_api.so" ]; then
  ok "4. libframe_pool_api.so 存在"

  MISSING=""
  for sym in FrameMemAlloc FrameMemFree FrameMemDeinit FrameMemIsMpp FrameMemUsage FrameMemFd; do
    nm -D --defined-only "${LIB_DIR}/libframe_pool_api.so" 2>/dev/null | grep -q "${sym}" || MISSING="${MISSING} ${sym}"
  done
  if [ -n "$MISSING" ]; then
    bad "5. libframe_pool_api.so 缺少符号:${MISSING}"
  else
    ok "5. libframe_pool_api.so 导出 FrameMemAlloc/Free/Deinit/IsMpp/Usage/Fd"
  fi

  HAS_MPP=0
  readelf -d "${LIB_DIR}/libframe_pool_api.so" 2>/dev/null | grep -q 'Shared library: \[librockchip_mpp' && HAS_MPP=1
  if [ "$PLATFORM" = "rk3588" ]; then
    if [ "$HAS_MPP" = "1" ]; then
      ok "6. rk3588: libframe_pool_api.so 正确 DT_NEEDED librockchip_mpp"
    else
      bad "6. rk3588: libframe_pool_api.so 缺 librockchip_mpp 的 DT_NEEDED（帧内存没用上 DMA 缓冲？）"
    fi
  else
    if [ "$HAS_MPP" = "1" ]; then
      bad "6. ${PLATFORM}: libframe_pool_api.so 不应 DT_NEEDED librockchip_mpp（该平台走堆分配）"
    else
      ok "6. ${PLATFORM}: libframe_pool_api.so 无 MPP 依赖（堆后端）"
    fi
  fi
else
  bad "4. 缺少 ${LIB_DIR}/libframe_pool_api.so"
  bad "5. （跳过）libframe_pool_api.so 不存在"
  bad "6. （跳过）libframe_pool_api.so 不存在"
fi

# ---------------------------------------------------------------- 断言 7
# 业务库反向耦合：comm_api 不许链 frame_pool_api
if [ -f "${LIB_DIR}/libcomm_api.so" ]; then
  if readelf -d "${LIB_DIR}/libcomm_api.so" 2>/dev/null | grep -q 'Shared library: \[libframe_pool_api'; then
    bad "7. libcomm_api.so 不应链 frame_pool_api（通信层不该依赖帧内存池）"
  else
    ok "7. libcomm_api.so 未链 frame_pool_api"
  fi
else
  skip "7. libcomm_api.so 不存在（EVS_PROCESS 未含 comm？）"
fi

# ---------------------------------------------------------------- 断言 8
# pipeline：必须链 frame_pool_api（节点热路径用 MemQueue/FrameBuffer::Allocate）
if [ -f "${LIB_DIR}/libpipeline_api.so" ]; then
  if readelf -d "${LIB_DIR}/libpipeline_api.so" 2>/dev/null | grep -q 'Shared library: \[libframe_pool_api'; then
    ok "8. libpipeline_api.so 正确链 frame_pool_api"
  else
    bad "8. libpipeline_api.so 未链 frame_pool_api（节点拿不到 MemQueue 符号）"
  fi
else
  skip "8. libpipeline_api.so 不存在（EVS_PROCESS 未含 media？）"
fi

# ---------------------------------------------------------------- 断言 9~12
# 进程级：谁该带 MPP、谁不该带。
# 用 ldd（递归展开传递依赖）；顺带检查 not found，否则断言会因找不到库而失真。
check_bin_absent() { # $1=bin 名 $2=编号前缀 $3=描述 $4=不许出现的库正则
  local bin="${BIN_DIR}/$1"
  local tag="$2"
  local desc="$3"
  local pattern="$4"

  if [ ! -f "$bin" ]; then
    skip "${tag} ${bin} 不存在（EVS_PROCESS 未含该进程？）"
    return
  fi

  local out
  out="$(ldd "$bin" 2>&1)"
  if printf '%s\n' "$out" | grep -q 'not found'; then
    bad "${tag} ldd ${bin} 有 not found 依赖（检查 LD_LIBRARY_PATH）"
    return
  fi

  local hit
  hit="$(printf '%s\n' "$out" | grep -iE "$pattern" || true)"
  if [ -n "$hit" ]; then
    bad "${tag} ${bin} 不该依赖: $(printf '%s' "$hit" | tr '\n' ' ')"
  else
    ok "${tag} ${bin} 无 ${desc}"
  fi
}

check_bin_present() { # $1=bin 名 $2=编号前缀 $3=描述 $4=应出现的库正则
  local bin="${BIN_DIR}/$1"
  local tag="$2"
  local desc="$3"
  local pattern="$4"

  if [ ! -f "$bin" ]; then
    skip "${tag} ${bin} 不存在（EVS_PROCESS 未含该进程？）"
    return
  fi

  if ldd "$bin" 2>&1 | grep -qiE "$pattern"; then
    ok "${tag} ${bin} 含 ${desc}"
  else
    bad "${tag} ${bin} 缺 ${desc}"
  fi
}

HEAVY='librockchip_mpp|libframe_pool_api|libavcodec|libavformat|libavutil|libmk_api|librga|libfreetype|libosd_api'

check_bin_absent  "evs_comm"    "9. "  "MPP/FFmpeg/ZLM/frame_pool"    "$HEAVY"
check_bin_absent  "evs_upgrade" "10."  "MPP/FFmpeg/ZLM/frame_pool"    "$HEAVY"
check_bin_present "evs_media"   "11."  "libframe_pool_api（帧内存池）" 'libframe_pool_api'
check_bin_present "evs_media"   "12."  "librockchip_mpp"              'librockchip_mpp'

# ---------------------------------------------------------------- 断言 13
# 硬件 2D 通路（RGA）只允许出现在 pipeline_api（module_osd）后面。
# 曾经把 frame_mem.cpp 放进 common_api 让所有人加载 MPP，RGA 是同一类错误：
# 一旦 common_api DT_NEEDED librga，evs_comm / evs_upgrade 也会白白加载它。
if readelf -d "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q 'Shared library: \[librga'; then
  bad "13. libcommon_api.so 不应 DT_NEEDED librga（硬件 2D 通路属于 pipeline_api/module_osd）"
else
  ok "13. libcommon_api.so 无 librga 的 DT_NEEDED"
fi

# ---------------------------------------------------------------- 断言 13b~16
# OSD / FreeType 边界（2026-12-04 拆分）：
#   preprocess 曾编在 common_api 里，于是 libcommon_api.so 带 libfreetype 的
#   DT_NEEDED —— evs_comm / evs_upgrade 也白白加载一个字体解析器（多一份 mmap，
#   而且它的崩溃会同时打挂三个进程）。现在只有 osd_api 能带 freetype。
if readelf -d "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q 'Shared library: \[libfreetype'; then
  bad "13b. libcommon_api.so 不应 DT_NEEDED libfreetype（OSD 预处理必须留在 osd_api）"
else
  ok "13b. libcommon_api.so 无 libfreetype 的 DT_NEEDED"
fi

if [ -f "${LIB_DIR}/libosd_api.so" ]; then
  ok "14. libosd_api.so 存在（OSD/预处理独立成库）"
  FREETYPE_BUILD="$(sed -n 's/^BUILD_FREETYPE_OSD:BOOL=//p' "${BUILD}/CMakeCache.txt" 2>/dev/null || true)"
  HAS_FT=0
  readelf -d "${LIB_DIR}/libosd_api.so" 2>/dev/null | grep -q 'Shared library: \[libfreetype' && HAS_FT=1
  if [ "${FREETYPE_BUILD:-ON}" = "ON" ]; then
    if [ "$HAS_FT" = "1" ]; then
      ok "15. BUILD_FREETYPE_OSD=ON：libosd_api.so 正确 DT_NEEDED libfreetype"
    else
      bad "15. BUILD_FREETYPE_OSD=ON 但 libosd_api.so 没有 libfreetype（矢量字会静默失效）"
    fi
  else
    if [ "$HAS_FT" = "1" ]; then
      bad "15. BUILD_FREETYPE_OSD=OFF 但 libosd_api.so 仍带 libfreetype（开关没生效）"
    else
      ok "15. BUILD_FREETYPE_OSD=OFF：libosd_api.so 无 freetype 依赖（点阵字体路径）"
    fi
  fi
else
  bad "14. 缺少 ${LIB_DIR}/libosd_api.so"
  bad "15. （跳过）libosd_api.so 不存在"
fi

if [ -f "${BIN_DIR}/evs_media" ]; then
  if ldd "${BIN_DIR}/evs_media" 2>&1 | grep -q 'libosd_api'; then
    ok "16. evs_media 正确加载 libosd_api（OSD 节点要用）"
  else
    bad "16. evs_media 未加载 libosd_api（OSD 节点会缺符号）"
  fi
else
  skip "16. evs_media 不存在（EVS_PROCESS 未含 media？）"
fi

# ---------------------------------------------------------------- 断言 17~19
# AI / RKNN 边界（2026-12-06 · T11 配套）：
#   BUILD_AI_RKNN 决定 pipeline_api 要不要带 librknnrt。两件事都守：
#   ① 开关与产物一致 —— 不一致就是"config/ai.json 配了 enable=true 却永远没框"
#      的根源（日志只会说"本构建未启用 RKNN"，不报错）；
#   ② librknnrt 不许漏到 common_api / evs_comm —— NPU 运行时是重依赖，和
#      MPP / RGA / FreeType 同一条纪律：谁用谁带，不用的一律别加载。
AI_BUILD="$(sed -n 's/^BUILD_AI_RKNN:BOOL=//p' "${BUILD}/CMakeCache.txt" 2>/dev/null || true)"
if [ -f "${LIB_DIR}/libpipeline_api.so" ]; then
  HAS_RKNN=0
  readelf -d "${LIB_DIR}/libpipeline_api.so" 2>/dev/null | grep -q 'librknnrt' && HAS_RKNN=1
  if [ "${AI_BUILD:-OFF}" = "ON" ]; then
    if [ "$HAS_RKNN" = "1" ]; then
      ok "17. BUILD_AI_RKNN=ON：libpipeline_api.so 正确 DT_NEEDED librknnrt"
    else
      bad "17. BUILD_AI_RKNN=ON 但 libpipeline_api.so 没有 librknnrt（NPU 通路静默失效）"
    fi
  else
    if [ "$HAS_RKNN" = "1" ]; then
      bad "17. BUILD_AI_RKNN=${AI_BUILD:-OFF} 但 libpipeline_api.so 仍带 librknnrt（开关没生效）"
    else
      ok "17. BUILD_AI_RKNN=${AI_BUILD:-OFF}：libpipeline_api.so 无 librknnrt（AiNode 只剩骨架）"
    fi
  fi
else
  skip "17. libpipeline_api.so 不存在（EVS_PROCESS 未含 media？）"
fi

if readelf -d "${LIB_DIR}/libcommon_api.so" 2>/dev/null | grep -q 'librknnrt'; then
  bad "18. libcommon_api.so 不应 DT_NEEDED librknnrt（NPU 运行时属于 pipeline_api）"
else
  ok "18. libcommon_api.so 无 librknnrt 的 DT_NEEDED"
fi

check_bin_absent "evs_comm" "19." "RKNN（NPU 运行时）" 'rknnrt'

# ---------------------------------------------------------------- 汇总
echo "----------------------------------------"
echo "PASS=${PASS}  FAIL=${FAIL}  SKIP=${SKIP}"
if [ "$FAIL" -ne 0 ]; then
  echo "T8 DEPS: FAIL"
  exit 1
fi
echo "T8 DEPS: ALL PASS"


