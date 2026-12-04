#!/usr/bin/env bash
# ============================================================================
# build_packages.sh —— 造「升级包 + 清单 + 签名」，产物全部落在 payloads/dist/
# ----------------------------------------------------------------------------
# 产物结构（**每个 target 独占一个 base_url 目录**）：
#
#   payloads/dist/<ver>/full/{manifest.json, manifest.sig, evs-app-<ver>-<hw>.tar.gz}
#   payloads/dist/<ver>/media/{…}
#   payloads/dist/<ver>/comm/{…}
#   payloads/dist/<ver>/upgrade/{…}
#
# 为什么每个 target 一个目录：设备侧包名规则写死是 evs-app-<version>-<hw>.tar.gz
# （DESIGN_UPGRADE §5.1 / upgrade_service.cpp DoDownload），四个包放同一目录会互相
# 覆盖。分包目录 + 各自一个 base_url 是最省事、也最不容易配错的做法。
#
# 包内结构 = 部署后的 release 结构（device 侧 ExtractPackage → PromoteStaged 直接
# rename 成 releases/<ver>，所以包里的相对路径必须和部署布局一模一样）：
#
#   full   : <comp>/bin/evs_<comp>  <comp>/lib/*.so  <comp>/version.json  <comp>/abi.json
#   single : bin/evs_<comp>  lib/*.so  version.json  abi.json
#
# 包内容从哪来：直接调 scripts/deploy/install.sh layout 到一个临时 install_root，
# 复用它算出来的「自研库闭包 + abi.json」。不在这里重写一遍 readelf 闭包逻辑 ——
# 发布侧和部署侧各算一套，迟早会不一致，而且第一现场很难看出来。
# ============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"          # 仓库根

VERSION="1.0.0"
HW=""
ABI=""
MIN_FROM="0.0.0"
PLATFORM="rk3588"
KEY=""
OUT="$SCRIPT_DIR/payloads"
SKIP_LAYOUT=0
NO_BUILD=1          # 默认不碰构建：缺产物只报错 + 给命令；--build 才自动补编
COMPONENTS="media comm upgrade"
ONLY=""             # 空 = full + 三个组件全打；否则只打列出来的那些（逗号分隔）
# 每个组件自己的版本号（2026-12-04）：media=1.02.01,comm=1.01.03,upgrade=1.00.05。
# 空 = 从仓库根 .versions 读；再空 = 三个组件都落整包版本（旧行为）。
COMP_VERSIONS=""

log()  { printf '[pkg] %s\n' "$*"; }
warn() { printf '[pkg][WARN] %s\n' "$*" >&2; }
die()  { printf '[pkg][FAIL] %s\n' "$*" >&2; exit 2; }

# 取某个组件自己的版本号（media=1.02.01,comm=1.01.03 里对应的那一项）；没配 → 空。
component_version_of() {   # component_version_of <comp>
  local want="$1" kv
  [ -n "$COMP_VERSIONS" ] || return 0
  local IFS=','
  for kv in $COMP_VERSIONS; do
    case "$kv" in
      "$want"=*) printf '%s' "${kv#*=}"; return 0 ;;
    esac
  done
}

# 读仓库根的 .versions（一组件一行 media=1.02.01，允许空行与 # 注释），
# 输出成 media=1.02.01,comm=1.01.03,upgrade=1.00.05。
# 为什么默认读文件而不是让命令行传：组件版本是人工维护的真源，跟 .version（整包语义版本）
# 对称；每次 make package 都手打 --component-versions 迟早会漏，漏了就等于「三个组件又
# 共用一个版本」，而这个退化在包体上完全看不出来（只有设备侧的判重会悄悄失效）。
read_versions_file() {   # read_versions_file <file>
  local f="$1" out="" line comp ver
  [ -f "$f" ] || return 0
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    case "$line" in ''|'#'*) continue ;; esac
    comp="${line%%=*}"
    ver="${line#*=}"
    comp="${comp//[[:space:]]/}"
    ver="${ver//[[:space:]]/}"
    [ -n "$comp" ] && [ -n "$ver" ] || continue
    out="${out:+$out,}$comp=$ver"
  done < "$f"
  printf '%s' "$out"
}

usage() {
  cat <<'USAGE'
用法：build_packages.sh [选项]

  --version X.Y.Z[.日期.时分秒]
                    包版本（默认 1.0.0）；3~5 段纯数字，必须严格大于设备 current。
                    推荐 1.00.00.<构建日期>.<时分秒>，例如 1.00.00.20261204.183211
  --only LIST       只打这些 target，逗号分隔（full|media|comm|upgrade）。
                    不给 = full + media + comm + upgrade 全打（旧行为不变）。
                    例：--only media（只出单进程升级包）/ --only full
  --hw NAME         manifest.target.hw（默认取 config/upgrade.json 的 target.hw）
  --abi NAME        manifest.target.abi（默认取 config/upgrade.json 的 target.abi）
  --min-from X.Y.Z  manifest.target.min_from（默认 0.0.0 = 不限制最低起升版本）
  --component-versions LIST
                    每个组件自己的版本号，逗号分隔：media=1.02.01,comm=1.01.03,upgrade=1.00.05
                    默认从仓库根 .versions 读（一组件一行 media=1.02.01）。
                    ★ 只写要改的那一个即可（例：--component-versions media=1.02.01），
                      其余组件自动按 .versions 补齐 —— 不补齐会让未提到的组件静默丢掉
                      component_version，设备侧判重失效（包体上看不出来）。
                    写进 <组件>/version.json + abi.json，并作为 manifest 的 component_version：
                    设备侧按它判重 —— 同组件版本重复下发直接 done，不下载不切链。
                    3~5 段纯数字，**不带构建戳**（组件代码没变就不该动版本）。
  --platform P      库平台名，传给 install.sh --platform（默认 rk3588）
  --key FILE        ed25519 私钥（默认 payloads/keys/ota_ed25519.pem，不存在则生成）
  --out DIR         产物根（默认 <本目录>/payloads）
  --skip-layout     复用已有 payloads/stage/<ver>/root（不重跑 install.sh layout）
  --no-build        （默认行为，留着只为显式表达）缺 out/bin/evs_* 时不编译
  --build           缺 out/bin/evs_{media,comm,upgrade} 时自动跑 `make media comm upgrade`

前置：layout 要从 out/bin 拷二进制、算自研库闭包，所以三个进程必须已经编出来。
      即使 --only 只打一个组件，布局也要三个进程齐全 —— 单组件清单里的 requires
      写的是「另外两个组件的 ABI 戳」，那两份 abi.json 只能由 layout 现算。
      out/ 是构建目录、不入库 —— 新克隆/新机器上必然没有：默认只报错并给出该敲的
      命令，加 `--build` 才让脚本自己编（约 10 s 增量 / 首次几分钟）。
USAGE
}

while [ $# -gt 0 ]; do
  case "$1" in
    --version)     VERSION="${2:?--version 需要 X.Y.Z}"; shift ;;
    --version=*)   VERSION="${1#*=}" ;;
    --hw)          HW="${2:?--hw 需要值}"; shift ;;
    --hw=*)        HW="${1#*=}" ;;
    --abi)         ABI="${2:?--abi 需要值}"; shift ;;
    --abi=*)       ABI="${1#*=}" ;;
    --min-from)    MIN_FROM="${2:?--min-from 需要 X.Y.Z}"; shift ;;
    --min-from=*)  MIN_FROM="${1#*=}" ;;
    --component-versions)   COMP_VERSIONS="${2:?--component-versions 需要 media=1.0.0,comm=1.0.0,...}"; shift ;;
    --component-versions=*) COMP_VERSIONS="${1#*=}" ;;
    --platform)    PLATFORM="${2:?--platform 需要值}"; shift ;;
    --platform=*)  PLATFORM="${1#*=}" ;;
    --key)         KEY="${2:?--key 需要文件}"; shift ;;
    --key=*)       KEY="${1#*=}" ;;
    --out)         OUT="${2:?--out 需要目录}"; shift ;;
    --out=*)       OUT="${1#*=}" ;;
    --skip-layout) SKIP_LAYOUT=1 ;;
    --only)        ONLY="${2:?--only 需要值（full|media|comm|upgrade，逗号分隔）}"; shift ;;
    --only=*)      ONLY="${1#*=}" ;;
    --no-build)    NO_BUILD=1 ;;
    --build)       NO_BUILD=0 ;;
    -h|--help)     usage; exit 0 ;;
    *) die "不认识的参数：$1（--help 看用法）" ;;
  esac
  shift
done

# 版本号 3~5 段纯数字（与设备侧 SplitVersion 完全对齐：每段 ≤ 9 位）。
# 前 3 段是语义版本，第 4/5 段留给构建自动追加的日期 + 时分秒：
#   1.00.00.20261204.183211
# 注意前导 0 是允许的（1.00.00 等价于 1.0.0）：设备侧按数字比，不按字符串比。
VER_RE='^[0-9]{1,9}(\.[0-9]{1,9}){2,4}$'
printf '%s' "$VERSION" | grep -Eq "$VER_RE" \
  || die "版本号 '$VERSION' 不是 3~5 段纯数字（例：1.0.0 或 1.00.00.20261204.183211；设备侧会拼进目录名，直接拒）"
printf '%s' "$MIN_FROM" | grep -Eq "$VER_RE" \
  || die "min_from '$MIN_FROM' 不是 3~5 段纯数字（清单里这一项必填且要能解析）"

# ---- 组件版本：--component-versions 优先，否则读仓库根 .versions ----
# ★ 命令行只点了部分组件（很常见：这次只升 media）时，其余组件**从 .versions 补齐**，
#   且命令行的值优先。不补齐的话「没提到」会被当成「没版本」：包体里那些组件静默丢掉
#   component_version（manifest.py 对空值直接跳过），设备侧判重失效 —— 而这个退化
#   在包体上完全看不出来，只有「设备每次都重下一遍」这个现象。
COMP_VERSIONS_FROM=""
_FILE_VERSIONS="$(read_versions_file "$ROOT/.versions")"
if [ -z "$COMP_VERSIONS" ]; then
  COMP_VERSIONS="$_FILE_VERSIONS"
  [ -n "$COMP_VERSIONS" ] && COMP_VERSIONS_FROM="$ROOT/.versions"
else
  COMP_VERSIONS_FROM="--component-versions"
  if [ -n "$_FILE_VERSIONS" ]; then
    _merged="$COMP_VERSIONS"
    _added=""
    _IFS_SAVE="$IFS"
    IFS=','
    for _fkv in $_FILE_VERSIONS; do
      _fc="${_fkv%%=*}"
      case ",$_merged," in
        *",$_fc="*) ;;                                      # 命令行已给 → 命令行优先
        *) _merged="${_merged:+$_merged,}$_fkv"; _added="${_added:+$_added,}$_fkv" ;;
      esac
    done
    IFS="$_IFS_SAVE"
    [ -n "$_added" ] && log "组件版本：命令行未提到的按 .versions 补齐（$_added）"
    COMP_VERSIONS="$_merged"
    unset _merged _added _IFS_SAVE _fkv _fc
  fi
fi
if [ -n "$COMP_VERSIONS" ]; then
  IFS=',' read -ra _cv_pairs <<< "$COMP_VERSIONS"
  for _kv in "${_cv_pairs[@]}"; do
    case "$_kv" in
      *=*) ;;
      *) die "--component-versions 格式应为 media=1.0.0,comm=1.0.0,upgrade=1.0.0（得到 '$_kv'）" ;;
    esac
    _c="${_kv%%=*}"
    _v="${_kv#*=}"
    case " $COMPONENTS " in
      *" $_c "*) ;;
      *) die "--component-versions 里的组件名 '$_c' 不认识（只认 $COMPONENTS）" ;;
    esac
    printf '%s' "$_v" | grep -Eq "$VER_RE" \
      || die "组件 '$_c' 的版本 '$_v' 不是 3~5 段纯数字（例 1.02.01；设备侧按它判重，必须能比）"
  done
  unset _cv_pairs _kv _c _v
fi

# ---- 要打哪些 target：--only 给什么打什么，不给就全打（保持旧行为）----
TARGETS="full $COMPONENTS"
if [ -n "$ONLY" ]; then
  TARGETS="$(printf '%s' "$ONLY" | tr ',' ' ')"
  [ -n "${TARGETS// /}" ] || die "--only 给了空值"
  for t in $TARGETS; do
    case " full $COMPONENTS " in
      *" $t "*) ;;
      *) die "--only 不认识 '$t'（只能是 full|media|comm|upgrade，逗号分隔）" ;;
    esac
  done
fi

# ---- 平台默认值从设备配置里抄，避免「包说 rk3588、设备说 rk3588x」这种低级错配 ----
CONFIG="$ROOT/config/upgrade.json"
[ -f "$CONFIG" ] || die "缺 $CONFIG"
CONF_HW="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1])).get("target",{}).get("hw",""))' "$CONFIG")"
CONF_ABI="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1])).get("target",{}).get("abi",""))' "$CONFIG")"
[ -n "$HW" ]  || HW="$CONF_HW"
[ -n "$ABI" ] || ABI="$CONF_ABI"
[ -n "$HW" ]  || die "不知道 target.hw：config 里为空，请用 --hw 指定"
[ -n "$ABI" ] || die "不知道 target.abi：config 里为空，请用 --abi 指定"

for t in python3 openssl tar sha256sum; do
  command -v "$t" >/dev/null 2>&1 || die "缺工具：$t"
done
command -v make >/dev/null 2>&1 || warn "找不到 make：要是 out/ 里没有产物，只能自己先编好"

# ---------------------------------------------------------------------------
# 前置：layout 是从 out/bin 拷二进制 + 算库闭包的（install.sh §layout），
# 所以三个进程必须已经编出来。out/ 是构建目录、不入库 → 新克隆/新机器上必然没有，
# 这里缺了就自动补编（`--no-build` 关掉，交给 CI 自己控制构建顺序）。
# 只编这三个 target、不改 CMakeCache 里的 EVS_PROCESS：用户在 make proc PROC=xxx
# 之后的"只编某个进程"设置不会被这个脚本悄悄改回去。
# ---------------------------------------------------------------------------
ensure_bins() {
  local missing="" b
  for b in evs_media evs_comm evs_upgrade; do
    [ -x "$ROOT/out/bin/$b" ] || missing="$missing $b"
  done
  [ -n "$missing" ] || return 0
  missing="${missing# }"
  if [ "$NO_BUILD" = 1 ]; then
    die "缺编译产物：${missing// /, } —— out/ 不入库，先编一次：make -C $ROOT media comm upgrade；不想手动编就加 --build"
  fi
  warn "缺编译产物：${missing// /, } （out/ 是构建目录，不入库）→ 已指定 --build，现在编"
  mkdir -p "$OUT"
  log "自动构建：make -C $ROOT media comm upgrade（日志 $OUT/build.log）"
  if ! make -C "$ROOT" media comm upgrade >"$OUT/build.log" 2>&1; then
    tail -25 "$OUT/build.log" >&2 || true
    die "构建失败（完整日志 $OUT/build.log）"
  fi
  for b in evs_media evs_comm evs_upgrade; do
    [ -x "$ROOT/out/bin/$b" ] || die "编完了还是缺 $ROOT/out/bin/$b（看 $OUT/build.log）"
  done
  log "构建完成：out/bin/{evs_media,evs_comm,evs_upgrade}"
}

STAGE="$OUT/stage/$VERSION"
DIST="$OUT/dist/$VERSION"
KEYS="$OUT/keys"
[ -n "$KEY" ] || KEY="$KEYS/ota_ed25519.pem"
PUBKEY="${KEY%.pem}.pub"

log "源码根        = $ROOT"
log "版本 / 平台   = $VERSION / $PLATFORM（hw=$HW abi=$ABI min_from=$MIN_FROM）"
if [ -n "$COMP_VERSIONS" ]; then
  log "组件版本      = $COMP_VERSIONS（来源 $COMP_VERSIONS_FROM）"
else
  warn "没配组件版本（$ROOT/.versions 不存在）→ 三个组件都落整包版本，设备侧判重会退化"
fi
log "打包 target   = $TARGETS$([ -n "$ONLY" ] && echo "（--only 指定）")"
log "产物根        = $DIST"
mkdir -p "$STAGE" "$DIST"
ensure_bins


# ---------------------------------------------------------------------------
# 1. 用 install.sh layout 铺一份 release（拿到「自研库闭包 + abi.json」）
# ---------------------------------------------------------------------------
RELEASE_ROOT="$STAGE/root/releases/$VERSION"
if [ "$SKIP_LAYOUT" = 1 ] && [ -d "$RELEASE_ROOT" ]; then
  log "复用已有布局：$RELEASE_ROOT"
else
  log "跑 scripts/deploy/install.sh layout → $STAGE/root"
  if ! "$ROOT/scripts/deploy/install.sh" layout --install-root "$STAGE/root" \
        --version "$VERSION" --platform "$PLATFORM" \
        ${COMP_VERSIONS:+--versions "$COMP_VERSIONS"} >"$STAGE/layout.log" 2>&1; then
    tail -15 "$STAGE/layout.log" >&2 || true
    die "layout 失败（完整日志：$STAGE/layout.log）"
  fi
fi
[ -d "$RELEASE_ROOT" ] || die "layout 没产出 $RELEASE_ROOT"

# 每个组件的 ABI 戳（单组件清单里的 abi_stamp / requires 用它）
stamp_of() { python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["stamp"])' \
               "$RELEASE_ROOT/$1/abi.json"; }
for comp in $COMPONENTS; do
  [ -f "$RELEASE_ROOT/$comp/abi.json" ] || die "$comp 缺 abi.json（layout 没跑完？）"
done

# ---------------------------------------------------------------------------
# 2. 密钥：没有就生成一对演示密钥
#
# 为什么不把私钥入库：仓库里躺一份私钥，早晚会被人原样搬到产线上。演示密钥只保证
# 「本机造包 → 本机验签」跑得通；真实发布请用 --key 指定离线私钥，并把公钥装到
# 设备 /etc/evs/ota_ed25519.pub —— install.sh 有意不装它：公钥必须放在可升级目录
# 之外，否则「换掉公钥」就等于「换掉签名」。
# ---------------------------------------------------------------------------
mkdir -p "$(dirname "$KEY")"
if [ ! -f "$KEY" ]; then
  log "生成演示密钥对：$KEY"
  ( umask 077; openssl genpkey -algorithm ed25519 -out "$KEY" 2>/dev/null ) \
    || die "openssl 生成 ed25519 私钥失败（需要 OpenSSL 1.1.1+）"
fi
openssl pkey -in "$KEY" -pubout -out "$PUBKEY" 2>/dev/null || die "导出公钥失败：$PUBKEY"
chmod 0644 "$PUBKEY"
log "公钥          = $PUBKEY"


# ---------------------------------------------------------------------------
# 3. 逐个 target 打包 + 写清单 + 签名
# ---------------------------------------------------------------------------
GIT_COMMIT="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
BUILT_AT="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
PKG_NAME="evs-app-$VERSION-$HW.tar.gz"     # 设备侧默认包名规则（§5.1），不要改
mkdir -p "$DIST"
SUMMARY=""

make_manifest() {   # make_manifest <src_dir> <pkg> <out> <kind> <comp>
  SRC_DIR="$1" PKG_PATH="$2" OUT_PATH="$3" KIND="$4" COMP="$5" \
  COMP_VER="$(component_version_of "$5")" COMPONENTS_VER="$COMP_VERSIONS" \
  VER="$VERSION" M_HW="$HW" M_ABI="$ABI" M_MIN_FROM="$MIN_FROM" \
  M_COMMIT="$GIT_COMMIT" M_BUILT_AT="$BUILT_AT" \
  python3 "$SCRIPT_DIR/tools/manifest.py"
}

build_one() {   # build_one <target: full|media|comm|upgrade>
  local target="$1" src dir stamp reqs proto kind comp
  dir="$DIST/$target"
  rm -rf "$dir"
  mkdir -p "$dir"
  kind="component"
  comp="$target"
  if [ "$target" = "full" ]; then
    src="$RELEASE_ROOT"
    kind="full"
    comp=""
  else
    src="$RELEASE_ROOT/$target"
    [ -d "$src" ] || die "缺组件目录：$src"
    stamp="$(stamp_of "$target")"
    proto="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1])).get("proto_ver",0))' "$src/abi.json")"
    # requires = 另外两个组件的 ABI 戳：单组件升级时设备侧会挨个比（E_ABI）。
    # 这两条要求正是「新 comm 配老 media」在切链之前就被拦下来的地方（§12.3）。
    reqs="$(python3 "$SCRIPT_DIR/tools/requires.py" "$RELEASE_ROOT" "$target" $COMPONENTS)"
    export STAMP="$stamp" REQS="$reqs" PROTO_VER="$proto"
  fi

  log "打包 $target ← $src"
  tar -czf "$dir/$PKG_NAME" -C "$src" . || die "tar 打包失败：$target"
  make_manifest "$src" "$dir/$PKG_NAME" "$dir/manifest.json" "$kind" "$comp"
  unset STAMP REQS PROTO_VER

  log "签名 $target/manifest.sig"
  openssl pkeyutl -sign -inkey "$KEY" -rawin \
      -in "$dir/manifest.json" -out "$dir/manifest.sig" 2>/dev/null \
    || die "签名失败（$target）"
  # 发布机自检：用公钥把刚签的东西验回来。设备侧 verifier 走的是同一条密码学路径
  #（Ed25519 over 原始字节，rawin），这里验过 = 设备侧不会因为签名格式被拒。
  openssl pkeyutl -verify -pubin -inkey "$PUBKEY" -rawin \
      -in "$dir/manifest.json" -sigfile "$dir/manifest.sig" >/dev/null 2>&1 \
    || die "自检失败：$target 的签名验不过"
  chmod 0644 "$dir/manifest.json" "$dir/manifest.sig" "$dir/$PKG_NAME"

  local sha size
  sha="$(sha256sum "$dir/$PKG_NAME" | cut -c1-16)"
  size="$(du -h "$dir/$PKG_NAME" | cut -f1)"
  SUMMARY="${SUMMARY}$(printf '  %-8s %-6s %s  sha256=%s…' "$target" "$size" "$PKG_NAME" "$sha")"$'\n'
}

for target in $TARGETS; do
  build_one "$target"
done

# 演练提示按本次真正打出来的第一个 target 生成（--only 只打一个组件时不会再喊 full）
DEMO_TARGET="${TARGETS%% *}"
case "$DEMO_TARGET" in
  full) DEMO_LINE="run_upgrade.sh full" ;;
  *)    DEMO_LINE="run_upgrade.sh single $DEMO_TARGET" ;;
esac

cat <<EOF

[pkg] 完成：$DIST
$SUMMARY
[pkg] 每个 target 目录都是一份可独立发布的 base_url（设备侧只认包名
      evs-app-<version>-<hw>.tar.gz，四个包必须分目录）：
        full    → 整包：media + comm + upgrade 一起换
        media   → 只换 media 进程（其余组件从上个版本硬链接过来）
        comm    → 只换 comm 进程
        upgrade → 只换 upgrade 进程（换掉的是升级程序自己，下次启动才生效）

[pkg] 公钥（装到设备 /etc/evs/ota_ed25519.pub）：$PUBKEY

[pkg] 下一步（下面这条演练的就是本次打的 target）：
        $SCRIPT_DIR/$DEMO_LINE
        $SCRIPT_DIR/run_upgrade.sh full --mode mqtt --mqtt <板子IP>:1883
EOF

