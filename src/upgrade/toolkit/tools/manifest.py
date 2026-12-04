#!/usr/bin/env python3
"""生成 manifest.json（build_packages.sh 调用，参数全走环境变量）。

为什么单独一个文件而不是塞进 bash heredoc：清单里 files[] 要对**包内每个文件**算
sha256 + 权限，还要保证字段顺序稳定（好 diff、好 review）。这里做三件事：

  1. 遍历包内容（src_dir，就是解包后的相对路径根），逐文件算 sha256 与 mode；
  2. 算整包 payload_sha256 与 size_bytes（设备侧下载后先比这两个再解包）；
  3. 按固定顺序写 JSON。

硬约束（device 侧 VerifyStagedFiles / ParseManifest 会拒）：
  · 不许出现符号链接 / 设备 / 管道 —— 打包机上就该拦住，不该等到设备解包后才失败；
  · files[] 是**白名单**：包里多一个没声明的文件就是 E_SCHEMA；
  · path 必须是相对路径、不含 ".."。

环境变量：SRC_DIR PKG_PATH OUT_PATH KIND COMP VER M_HW M_ABI M_MIN_FROM
          M_COMMIT M_BUILT_AT [STAMP] [REQS] [PROTO_VER] [COMP_VER] [COMPONENTS_VER]

COMP_VER / COMPONENTS_VER（2026-12-04）：组件自己的版本号。
  单组件包 → manifest.component_version（设备侧按它判重，不下载不切链）；
  整包     → manifest.components{media,comm,upgrade}（云端一看清单就知道这一套里各自几版）。
"""
import hashlib
import json
import os
import re
import sys

ENV = os.environ

# 组件版本 = 3~5 段纯数字，**不带构建戳**：代码没变就不该动版本，否则判重没意义。
# 与 C++ 侧 SplitVersion / install.sh 的 VER_RE 逐字对齐，三处不一致就会出现
# 「打包过、设备拒收」这种最难查的错配。
COMP_VER_RE = re.compile(r"^\d{1,9}(\.\d{1,9}){2,4}$")


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    src = ENV["SRC_DIR"]
    if not os.path.isdir(src):
        sys.exit("[pkg][FAIL] 源目录不存在：%s" % src)

    files = []
    for root, dirs, names in os.walk(src):
        dirs.sort()
        for name in sorted(names):
            full = os.path.join(root, name)
            if os.path.islink(full):
                sys.exit("[pkg][FAIL] 包内出现符号链接（设备侧会拒）：%s" % full)
            if not os.path.isfile(full):
                sys.exit("[pkg][FAIL] 包内出现非普通文件（设备侧会拒）：%s" % full)
            st = os.stat(full)
            files.append({
                "path": os.path.relpath(full, src),
                "sha256": sha256_of(full),
                "mode": "0%o" % (st.st_mode & 0o777),
            })
    if not files:
        sys.exit("[pkg][FAIL] 包内一个文件都没有：%s" % src)
    files.sort(key=lambda f: f["path"])

    kind = ENV["KIND"]
    manifest = {
        "schema": 1,
        "version": ENV["VER"],
        "git_commit": ENV["M_COMMIT"],
        "built_at": ENV["M_BUILT_AT"],
        "target": {
            "hw": ENV["M_HW"],
            "abi": ENV["M_ABI"],
            "min_from": ENV["M_MIN_FROM"],
        },
        "payload_sha256": sha256_of(ENV["PKG_PATH"]),
        "size_bytes": os.path.getsize(ENV["PKG_PATH"]),
        "files": files,
        "rollback": {"keep_versions": 2, "boot_count_max": 3},
        "kind": kind,
    }
    if kind == "component":
        manifest["component"] = ENV["COMP"]
        manifest["proto_ver"] = int(ENV.get("PROTO_VER") or 0)
        cv = (ENV.get("COMP_VER") or "").strip()
        if cv:
            if not COMP_VER_RE.match(cv):
                sys.exit("[pkg][FAIL] component_version '%s' 不是 3~5 段纯数字（例 1.02.01，"
                         "不要带构建戳）" % cv)
            manifest["component_version"] = cv
        if ENV.get("STAMP"):
            manifest["abi_stamp"] = ENV["STAMP"]
        if ENV.get("REQS"):
            manifest["requires"] = json.loads(ENV["REQS"])
    elif kind == "full":
        # 整包也把三个组件各自的版本记下来：否则「这一套里 media 是几版」只能靠翻
        # 包内 version.json 才知道，云端/发布记录里完全看不出来。
        comps = {}
        for pair in (ENV.get("COMPONENTS_VER") or "").split(","):
            if "=" not in pair:
                continue
            c, v = pair.split("=", 1)
            if c and v:
                comps[c] = v
        if comps:
            manifest["components"] = comps

    with open(ENV["OUT_PATH"], "w") as fh:
        fh.write(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
    print("      files=%d size=%d kind=%s" %
          (len(files), manifest["size_bytes"], kind))


if __name__ == "__main__":
    main()
