#!/usr/bin/env python3
"""算出单组件包清单里的 requires[]（build_packages.sh 调用）。

语义（DESIGN_UPGRADE §12.3 / manifest.h）：

    "requires": [{"component": "media", "abi_stamp": "9f2c…"}]

不是说「media 必须是我编译时那一版」，而是「media 的 ABI 必须和这个戳一致」——
media 只是重编（没动导出符号/契约头）时戳不变，升级照样通过；改了一个导出符号就拒。

用法：requires.py <releases/<ver> 目录> <本包组件> <组件全集...>
输出：JSON 数组（stdout 一行）
"""
import json
import os
import sys


def main():
    if len(sys.argv) < 4:
        sys.exit("用法: requires.py <release_root> <本组件> <组件...>")
    root, me = sys.argv[1], sys.argv[2]
    comps = sys.argv[3:]

    out = []
    for comp in comps:
        if comp == me:
            continue                      # 不写自己：自己的戳走 abi_stamp 字段
        path = os.path.join(root, comp, "abi.json")
        if not os.path.exists(path):
            # 缺邻居的 abi.json 时不写这条：设备侧 require_stamp=false 时会跳过，
            # 但写一个空戳会让 ParseManifest 直接拒（abi_stamp 必须是 64 位十六进制）。
            continue
        with open(path) as fh:
            stamp = json.load(fh).get("stamp", "")
        if len(stamp) == 64:
            out.append({"component": comp, "abi_stamp": stamp})
    print(json.dumps(out))


if __name__ == "__main__":
    main()
