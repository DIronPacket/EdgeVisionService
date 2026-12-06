#!/usr/bin/env bash
# T9 验收脚本：OsdNode 的配置解析 / 校验（JSON → 结构体，含六类元素的边界）
#
# 用法：./scripts/tests/run_t9_osd.sh
#   环境变量 BUILD 可改构建目录（默认 out，与仓库当前默认一致）
# 特点：纯 JSON 解析 —— 不起线程、不碰硬件、不读字体文件、不开 RTSP。
# 记录见 docs/history/TESTLOG.md（L2 · T9）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"

echo "== 1/3 generate（构建目录：${BUILD}）=="
cmake -S . -B "${BUILD}" > /dev/null

echo "== 2/3 编译 pipeline_api + test_osd =="
cmake --build "${BUILD}" --target test_osd -j"$(nproc)"

echo "== 3/3 运行（需要找到 libpipeline_api.so 与它的平台依赖）=="
export LD_LIBRARY_PATH="${BUILD}/lib:${ROOT}/install/rk3588/lib:${LD_LIBRARY_PATH:-}"
"./${BUILD}/bin/test_osd"
