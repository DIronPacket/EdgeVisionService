#!/usr/bin/env bash
# T5 验收脚本：NodeFactory（type -> 节点对象）+ PipelineBuilder（拓扑校验 / 装配 / 连线）
#
# 用法：./scripts/tests/run_t5_builder.sh [node.json 路径]
# 特点：只 build 不 start —— 不碰硬件、不起线程、不开 RTSP、不推流。
# 构建目录默认 out/（与 make 一致；build/ 是历史目录）。test_builder 在 src/main/test，
# 默认不编（BUILD_LEGACY_TEST=OFF）→ 这里显式打开。
# 记录见 docs/history/TESTLOG.md §5.8（L2 · T5）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

BUILD="${BUILD:-out}"

echo "== 1/3 generate（BUILD=${BUILD}，打开 BUILD_LEGACY_TEST 才有 test_builder）=="
cmake -S . -B "$BUILD" -DBUILD_LEGACY_TEST=ON > /dev/null

echo "== 2/3 编译 test_builder =="
cmake --build "$BUILD" --target test_builder -j"$(nproc)"

echo "== 3/3 运行（工作目录 = 仓库根）=="
"./${BUILD}/bin/test_builder" "${1:-config/node.json}"
