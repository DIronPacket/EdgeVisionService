#!/usr/bin/env bash
# ============================================================================
# scripts/deploy/install.sh —— 组件闭包布局 / 三进程开机自启 / 自检 / 卸载
# ----------------------------------------------------------------------------
# 两个动作，职责分开（M0/M1）：
#   layout   把 out/ 的产物按「组件闭包」装成
#              <install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}
#            再落 current / previous 指针。出厂时 current 与 previous 指向同一版本
#            ——**这样第一次升级就有回滚点**（否则升级失败只能返厂）。
#   install  把 scripts/deploy/evs-*.service 与 evs.target 的 @@占位符@@ 渲染成本机
#            绝对路径，装进 /etc/systemd/system/，再 daemon-reload + enable。
#
# ★ 为什么要 layout：unit 的 ExecStart 指向 <install-root>/current/<组件>/bin/...，
#   升级只要原子换 current 这一个符号链接，三个进程下次启动就是新版本。
#   之前 ExecStart 直接指仓库里的 out/bin（源码目录），换链接等于没换 —— 这是
#   「A/B 升级在这套部署下完全无效」的根因。
#
# 用法（在仓库根执行）：
#   sudo scripts/deploy/install.sh layout
#        scripts/deploy/install.sh layout --dry-run              # 只打印计划（不需要 root）
#        scripts/deploy/install.sh layout --install-root /tmp/evs --version 1.4.2
#   sudo scripts/deploy/install.sh install                        # 装 6 个 unit + 开机自启 + 立即启动
#   sudo scripts/deploy/install.sh install --no-start             # 只 enable，不启动
#        scripts/deploy/install.sh install --dry-run             # 渲染到临时目录 + systemd-analyze verify
#        scripts/deploy/install.sh status                        # 聚合状态 + 三个进程 + LimitCORE
#   sudo scripts/deploy/install.sh uninstall                      # 停服 + 删 unit（数据目录保留）
#
# 可覆盖：
#   --install-root DIR  组件闭包根（默认 /opt/edgevision）；ExecStart 指向它
#   --root DIR          源码/构建根（默认 = 本脚本所在仓库根）
#   --version X.Y.Z     layout 的版本号（默认从 git tag / commit 派生，见 default_version）
#   --user NAME         进程运行用户（默认 root；采集与 systemctl 都需要权限）
#   --data-dir DIR      运行数据目录（默认 /data/edgevision，与 config/upgrade.json 一致）
#   --platform P        库目录平台名（默认 rk3588）
#
# 退出码：0 成功；1 用法/环境错误；2 校验失败
# ============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
INSTALL_ROOT="/opt/edgevision"
VERSION=""
# 每个组件自己的版本号（2026-12-04）：形如 media=1.02.01,comm=1.01.03,upgrade=1.00.05。
# 与整包 VERSION 分离：整包版本每次打包带构建戳（总是「更新」），组件版本不带戳，
# 才能表达「这个进程的代码到底改没改」。空 = 三个组件都回退成整包版本（旧行为）。
COMP_VERSIONS=""
USER_NAME="root"
# 默认值必须与 config/upgrade.json 的 data_root 一致：
# 两个数据根各写一份（install.sh 里 /var/lib/evs、upgrade.json 里 /data/edgevision）
# 会让崩溃报告与升级状态落在两个地方，排障时只找到一半（§16 #6）。
DATA_DIR="/data/edgevision"
PLATFORM="rk3588"
ONLY="all"
DO_START=1
DRY_RUN=0
ACTION="install"
UNITS="evs-broker.service evs-media.service evs-comm.service evs-upgrade.service evs-rollback.service evs.target"
SYSD_DIR="/etc/systemd/system"
COMPONENTS="media comm upgrade"

log()  { printf '[deploy] %s\n' "$*"; }
warn() { printf '[deploy][WARN] %s\n' "$*" >&2; }
die()  { printf '[deploy][FAIL] %s\n' "$*" >&2; exit 2; }

usage() {
  cat <<'USAGE'
用法：
  install.sh layout [--install-root DIR] [--version X.Y.Z] [--versions media=1.0.0,...] [--data-dir DIR] [--dry-run]
  install.sh install [--no-start] [--only broker,media,comm,upgrade,rollback,target] [--dry-run]
  install.sh status
  install.sh uninstall

layout  把 out/ 产物装成 <install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}
        + current/previous 指针（出厂预置 previous = current，保证第一次升级可回滚）
install 渲染并安装 systemd unit（ExecStart 指向 <install-root>/current/<组件>/bin）
status  看聚合状态 / 三个进程 / LimitCORE
uninstall 停服并删除 unit（数据目录保留）

可覆盖：--install-root（默认 /opt/edgevision）、--root（源码根）、--version、--versions、
        --user（默认 root）、--data-dir（默认 /data/edgevision）、--platform（默认 rk3588）

--version  整包 release 版本（拼进 releases/<ver>/ 目录名）
--versions 每个组件自己的版本号，逗号分隔：media=1.02.01,comm=1.01.03,upgrade=1.00.05
           写进 <组件>/version.json 的 version 与 abi.json 的 version（设备侧按它判重）
           不给 = 三个组件都记整包版本（2026-12-04 之前的旧行为）
USAGE
}

# ---------------------------------------------------------------- 参数解析
while [ $# -gt 0 ]; do
  case "$1" in
    install|status|uninstall|layout) ACTION="$1" ;;
    --install-root)   INSTALL_ROOT="${2:?--install-root 需要目录}"; shift ;;
    --install-root=*) INSTALL_ROOT="${1#*=}" ;;
    --version)        VERSION="${2:?--version 需要 X.Y.Z}"; shift ;;
    --version=*)      VERSION="${1#*=}" ;;
    --versions)       COMP_VERSIONS="${2:?--versions 需要 media=1.0.0,comm=1.0.0,...}"; shift ;;
    --versions=*)     COMP_VERSIONS="${1#*=}" ;;
    --root)       ROOT="${2:?--root 需要目录}"; shift ;;
    --root=*)     ROOT="${1#*=}" ;;
    --user)       USER_NAME="${2:?--user 需要用户名}"; shift ;;
    --user=*)     USER_NAME="${1#*=}" ;;
    --data-dir)   DATA_DIR="${2:?--data-dir 需要目录}"; shift ;;
    --data-dir=*) DATA_DIR="${1#*=}" ;;
    --platform)   PLATFORM="${2:?--platform 需要值}"; shift ;;
    --platform=*) PLATFORM="${1#*=}" ;;
    --only)       ONLY="${2:?--only 需要 media,comm,...}"; shift ;;
    --only=*)     ONLY="${1#*=}" ;;
    --no-start)   DO_START=0 ;;
    --dry-run)    DRY_RUN=1 ;;
    -h|--help)    usage; exit 0 ;;
    *) die "不认识的参数：$1（--help 看用法）" ;;
  esac
  shift
done

INSTALL_ROOT="${INSTALL_ROOT%/}"
ROOT="$(cd "$ROOT" && pwd)"
LIB_PATH="$ROOT/out/lib:$ROOT/install/$PLATFORM/lib"

# ---------------------------------------------------------------- 前置检查
check_artifacts() {
  local missing=0 b
  for b in evs_media evs_comm evs_upgrade; do
    if [ ! -x "$ROOT/out/bin/$b" ]; then
      warn "缺可执行文件：$ROOT/out/bin/$b"
      missing=1
    fi
  done
  [ -d "$ROOT/install/$PLATFORM/lib" ] || warn "缺库目录：$ROOT/install/$PLATFORM/lib（LD_LIBRARY_PATH 会少一段）"
  if [ "$missing" = 1 ]; then
    die "先构建：make            （或只编某个：make media / make comm / make upgrade）"
  fi
  # broker（MQTT 服务端）：二进制随 install/<平台> 一起入库，配置文件在 config/
  if want broker; then
    [ -x "$ROOT/install/$PLATFORM/sbin/mosquitto" ] || \
      die "缺 broker 可执行：$ROOT/install/$PLATFORM/sbin/mosquitto（设备侧 MQTT 服务端）"
    [ -f "$ROOT/config/mosquitto.conf" ] || \
      die "缺 broker 配置：$ROOT/config/mosquitto.conf"
  fi
}

want() {   # want <media|comm|upgrade|rollback|target>
  [ "$ONLY" = "all" ] && return 0
  case ",$ONLY," in *",$1,"*) return 0 ;; *) return 1 ;; esac
}

# ---------------------------------------------------------------- 渲染
render_one() {  # render_one <unit 文件名> <输出目录>
  local f="$1" out="$2"
  local src="$SCRIPT_DIR/$f"
  [ -f "$src" ] || die "缺模板：$src"
  sed -e "s|@@EVS_ROOT@@|$ROOT|g" \
      -e "s|@@EVS_APP@@|$INSTALL_ROOT|g" \
      -e "s|@@EVS_DATA@@|$DATA_DIR|g" \
      -e "s|@@EVS_USER@@|$USER_NAME|g" \
      -e "s|@@EVS_PLATFORM@@|$PLATFORM|g" \
      "$src" > "$out/$f"
  # ProtectHome=yes 会让 /home 与 /root 下的路径不可读 —— 仓库放在那里时必须关掉
  case "$ROOT" in
    /home/*|/root/*)
      sed -i 's|^ProtectHome=yes|#ProtectHome=yes   # 关掉：部署根在 /home 或 /root 下|' "$out/$f"
      ;;
  esac
}

render_all() {  # render_all <输出目录>
  local out="$1"
  mkdir -p "$out"
  local f
  for f in $UNITS; do
    case "$f" in
      evs-broker.service)   want broker  || continue ;;
      evs-media.service)    want media   || continue ;;
      evs-comm.service)     want comm    || continue ;;
      evs-upgrade.service)  want upgrade || continue ;;
      evs-rollback.service) want rollback || continue ;;
      evs.target)           want target  || continue ;;
    esac
    render_one "$f" "$out"
  done
  # 模板里注释掉的 OnFailure/ExecStartPost 由 run 阶段是否含 rollback/target 决定不了，
  # 这里保持模板原样（首期有意关闭），P4 联调时在模板里放开。
}

print_summary() {  # print_summary <unit 目录>
  local d="$1"
  local cur=""
  cur="$(readlink "$INSTALL_ROOT/current" 2>/dev/null || true)"
  log "源码根      = $ROOT"
  log "组件闭包根  = $INSTALL_ROOT（current → ${cur:-未布局，先跑 layout}）"
  log "运行用户    = $USER_NAME"
  log "数据目录    = $DATA_DIR（崩溃报告 → $DATA_DIR/crash）"
  log "平台第三方库 = $ROOT/install/$PLATFORM/lib（不随升级变化）"
  log "渲染产物    ="
  local f
  for f in $UNITS; do
    if [ -f "$d/$f" ]; then log "              $d/$f"; fi
  done
}

# ---------------------------------------------------------------- 语法校验
verify_units() {  # verify_units <unit 目录>；返回非 0 = 有硬错误
  local d="$1"
  if ! command -v systemd-analyze >/dev/null 2>&1; then
    warn "没有 systemd-analyze，跳过 unit 语法校验"
    return 0
  fi
  local files
  files="$(ls "$d"/*.service "$d"/*.target 2>/dev/null || true)"
  [ -n "$files" ] || return 0
  local out rc=0 noise keep
  # SYSTEMD_UNIT_PATH 必须带结尾冒号：追加而非替换默认路径，否则 sysinit.target 等找不到
  out="$(SYSTEMD_UNIT_PATH="$d:" systemd-analyze verify $files 2>&1)" || rc=$?
  if [ -n "$out" ]; then
    # 非 root 跑 verify 时，它读 /run/systemd/system 下的系统 unit 会 Permission denied，
    # 与本项目无关，过滤掉避免误判（保留计数，便于发现真的权限问题）
    noise="$(printf '%s\n' "$out" | grep -E '/run/systemd/system/|netplan' || true)"
    keep="$(printf '%s\n' "$out" | grep -vE '/run/systemd/system/|netplan' || true)"
    if [ -n "$keep" ]; then printf '%s\n' "$keep" | sed 's/^/[verify] /'; fi
    if [ -n "$noise" ]; then
      log "（已过滤 $(printf '%s\n' "$noise" | wc -l | tr -d ' ') 行与本项目无关的 verify 噪音）"
    fi
  fi
  return $rc
}

# ---------------------------------------------------------------- 组件闭包（layout）
#
# ★ 为什么要有这一层：unit 的 ExecStart 必须指向**部署根下的 current/<组件>**，
#   升级才可能靠「换一个符号链接」生效。指仓库 out/bin 的话，升级切链接等于没切。

default_version() {
  # 优先级：--version > 最近的 git tag（vX.Y.Z）> 0.1.0
  # 为什么必须能解析：设备侧 SlotManager 会把版本号拼进目录名与符号链接，
  # 不是 3~5 段纯数字会被 CompareVersion 直接拒绝（E_APPLY）。
  # 5 段的第 4/5 段是构建自动追加的日期 + 时分秒（make package 生成），见
  # manifest.cpp SplitVersion —— 这里必须用同一条规则，否则「本机 layout 通过、
  # 到设备上被拒」这种最难查的错配就会出现。
  if [ -n "$VERSION" ]; then printf '%s\n' "$VERSION"; return; fi
  local tag=""
  tag="$(git -C "$ROOT" describe --tags --abbrev=0 --match 'v[0-9]*' 2>/dev/null || true)"
  if [ -n "$tag" ]; then printf '%s\n' "${tag#v}"; return; fi
  printf '0.1.0\n'
}

# 取某个组件自己的版本号（--versions media=1.02.01,comm=1.01.03 里对应的那一项）。
# 没给 → 输出空，调用方回退成整包版本（与 2026-12-04 之前完全一致）。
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

# 前置校验：--versions 的每一项都必须是「认识的组件名 = 3~5 段纯数字」。
# 为什么在这里拦：设备侧 CheckManifest 会拿它跟已装版本比，格式错了就是 E_SCHEMA，
# 而那时包已经打到 / 上传到服务器了，返工成本比这里高一个数量级。
validate_component_versions() {
  [ -n "$COMP_VERSIONS" ] || return 0
  local kv comp cv
  local IFS=','
  for kv in $COMP_VERSIONS; do
    case "$kv" in
      *=*) ;;
      *) die "--versions 格式应为 media=1.0.0,comm=1.0.0,upgrade=1.0.0（得到 '$kv'）" ;;
    esac
    comp="${kv%%=*}"
    cv="${kv#*=}"
    case " $COMPONENTS " in
      *" $comp "*) ;;
      *) die "--versions 里的组件名 '$comp' 不认识（只认 $COMPONENTS）" ;;
    esac
    printf '%s' "$cv" | grep -Eq '^[0-9]{1,9}(\.[0-9]{1,9}){2,4}$' \
      || die "组件 '$comp' 的版本 '$cv' 不是 3~5 段纯数字（例 1.02.01；设备侧按它判重，必须能比）"
  done
}

# 递归算一个二进制的**自研库闭包**（只看 out/lib）。
# 为什么只算自研库：第三方库（mbedtls / mosquitto / mpp / rga / mk_api / freetype /
# crypto）属于平台基线，放在 install/<平台>/lib，升级不替换它们；把它们也拷进每个
# 组件目录只会让包体翻倍。真正会随升级变化的爆炸半径是「我们自己的 .so」。
lib_closure() {   # lib_closure <二进制路径>，输出一行一个库文件名
  local bin="$1"
  local queue=() seen=() out=()
  local needed=() n s hit
  mapfile -t needed < <(readelf -d "$bin" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
  queue=("${needed[@]:-}")
  while [ ${#queue[@]} -gt 0 ]; do
    local name="${queue[0]}"
    queue=("${queue[@]:1}")
    hit=""
    for s in "${seen[@]:-}"; do [ "$s" = "$name" ] && hit=1; done
    [ -n "$hit" ] && continue
    seen+=("$name")
    local path="$ROOT/out/lib/$name"
    if [ ! -f "$path" ]; then continue; fi     # 非自研库 → 交给平台 LD_LIBRARY_PATH
    out+=("$name")
    mapfile -t needed < <(readelf -d "$path" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
    for n in "${needed[@]:-}"; do [ -n "$n" ] && queue+=("$n"); done
  done
  for s in "${out[@]:-}"; do [ -n "$s" ] && printf '%s\n' "$s"; done
}

# ABI 戳的输入（组件 → 公开头目录 + 协议版本号）。
# 为什么放在这里列而不是"自动扫 src/"：戳必须**稳定且可解释**——哪几个头进了
# 哈希是发布纪律的一部分，扫全仓会让一次无关的注释改动就改掉戳。
# 加组件 / 改协议时同步改这一行，否则设备侧的 E_ABI 门禁比的是旧契约。
# proto_ver 目前统一 0（占位）：命令协议还没有独立的版本号字段；一旦引入，
# 这一列必须与协议改动同一提交里改。
component_abi_inputs() {   # component_abi_inputs <组件名> → "<headers_dir> <proto_ver>"
  case "$1" in
    media)   printf '%s 0\n' "$ROOT/src/comm/protocol" ;;   # media↔comm 契约头
    comm)    printf '%s 0\n' "$ROOT/src/comm/protocol" ;;
    upgrade) printf '%s 0\n' "$ROOT/src/upgrade" ;;
    *)       printf ' 0\n' ;;                                # 契约头未知 → 只用导出符号
  esac
}

# 给一个组件目录算 ABI 戳并写 <组件目录>/abi.json（调 evs_upgrade --gen-abi-stamp）。
# 为什么必须有：单组件升级时"新 comm 配老 media"不会立刻报错，只会在某次调用
# 上 -ENOSYS，表现成"升级成功但不出图"（DESIGN_UPGRADE §12.3）。戳存在组件目录里
# 跟着硬链接组合、跟着回滚走，不需要额外的映射表。
gen_component_abi_stamp() {   # gen_component_abi_stamp <组件目录> <组件名>
  local dir="$1" comp="$2" hp headers proto stamp cver
  local tool="$ROOT/out/bin/evs_upgrade"
  [ -x "$tool" ] || die "缺 $tool（ABI 戳由它生成，先 make）"
  hp="$(component_abi_inputs "$comp")"
  headers="${hp% *}"
  proto="${hp##* }"
  if [ -n "$headers" ] && [ ! -d "$headers" ]; then
    warn "契约头目录不存在：$headers（$comp 的戳只含导出符号，建议核对 component_abi_inputs）"
    headers=""
  fi
  cver="$(component_version_of "$comp")"
  local args=("--gen-abi-stamp=$dir" "--component=$comp" "--proto-ver=$proto")
  [ -n "$headers" ] && args+=("--headers=$headers")
  # 组件版本只记录进 abi.json（不参与戳的哈希，见 abi_stamp.h）；设备侧靠它判重。
  [ -n "$cver" ] && args+=("--component-version=$cver")
  # 工具把过程打到 stderr，最后一行 stdout 是戳
  stamp="$("$tool" "${args[@]}" | tail -1)"
  [ -f "$dir/abi.json" ] || die "$comp: ABI 戳没写出来（见上面的报错）"
  log "    abi.json  $comp  stamp=${stamp:0:16}…  proto_ver=$proto  version=${cver:-<未指定>}"
}

# 原子替换符号链接：先建 .tmp.<pid> 再 mv -T 覆盖。
# **不要**用 ln -sfn 直接覆盖：它内部是 unlink+create，中间那一瞬设备不可用。
make_link() {   # make_link <target（相对 install_root）> <link 绝对路径>
  local target="$1" link="$2"
  ln -sfn "$target" "$link.tmp.$$"
  mv -Tf "$link.tmp.$$" "$link"
}

ensure_data_dirs() {
  local d
  for d in crash config state ota/download logs run; do
    mkdir -p "$DATA_DIR/$d"
  done
}

do_layout() {
  local ver
  ver="$(default_version)"
  if ! printf '%s' "$ver" | grep -Eq '^[0-9]{1,9}(\.[0-9]{1,9}){2,4}$'; then
    die "版本号 '$ver' 不是 3~5 段纯数字（例：1.0.0 或 1.00.00.20261204.183211；设备侧会拒：它要拼进目录名）"
  fi
  validate_component_versions
  if ! command -v readelf >/dev/null 2>&1; then
    die "没有 readelf（binutils）：算不出库闭包，拒绝装出一个「缺 .so」的布局"
  fi
  local comp b
  for comp in $COMPONENTS; do
    b="$ROOT/out/bin/evs_$comp"
    [ -x "$b" ] || die "缺可执行文件：$b（先 make）"
  done

  local rel="$INSTALL_ROOT/releases/$ver"
  log "组件闭包布局"
  log "  源码根       = $ROOT"
  log "  install_root = $INSTALL_ROOT"
  log "  version      = $ver（整包 release 版本）"
  if [ -n "$COMP_VERSIONS" ]; then
    log "  组件版本     = $COMP_VERSIONS"
  fi
  log "  release 目录 = $rel"

  if [ "$DRY_RUN" = 1 ]; then
    local names n
    for comp in $COMPONENTS; do
      log "  [dry-run] $rel/$comp/bin/evs_$comp"
      names="$(lib_closure "$ROOT/out/bin/evs_$comp")"
      for n in $names; do log "  [dry-run] $rel/$comp/lib/$n"; done
      log "  [dry-run] $rel/$comp/abi.json（ABI 戳：$(component_abi_inputs "$comp")）"
    done
    log "  [dry-run] current → releases/$ver；previous 缺失时预置成同一版本"
    log "[dry-run] 未落盘。真实执行：sudo $0 layout"
    return 0
  fi

  local tmp="$INSTALL_ROOT/.layout.tmp"
  rm -rf "$tmp"
  mkdir -p "$tmp"
  for comp in $COMPONENTS; do
    b="$ROOT/out/bin/evs_$comp"
    mkdir -p "$tmp/$comp/bin" "$tmp/$comp/lib"
    install -m 0755 "$b" "$tmp/$comp/bin/evs_$comp"
    local n
    for n in $(lib_closure "$b"); do
      install -m 0644 "$ROOT/out/lib/$n" "$tmp/$comp/lib/$n"
    done
    # version.json：设备侧排障时第一眼要看的东西（哪个版本、哪次提交、什么时候装的）
    # version = **这个进程自己的**版本号（2026-12-04 起）；release = 它所属的整包版本。
    # 两个都要看：只报整包版本的话，「这版 media 到底是哪次打的」就永远答不出来。
    local cver
    cver="$(component_version_of "$comp")"
    [ -n "$cver" ] || cver="$ver"
    {
      printf '{\n'
      printf '  "component": "%s",\n' "$comp"
      printf '  "version": "%s",\n' "$cver"
      printf '  "release": "%s",\n' "$ver"
      printf '  "git_commit": "%s",\n' "$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
      printf '  "installed_at": "%s"\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
      printf '}\n'
    } > "$tmp/$comp/version.json"
    chmod 0644 "$tmp/$comp/version.json"
    # abi.json：M3 起每个组件都要带（单组件升级时的 ABI 门禁就比它）
    gen_component_abi_stamp "$tmp/$comp" "$comp"
  done

  mkdir -p "$INSTALL_ROOT/releases"
  rm -rf "$rel"
  mv "$tmp" "$rel"          # 与 releases/ 同一文件系统 → rename 原子
  sync

  make_link "releases/$ver" "$INSTALL_ROOT/current"
  log "current → releases/$ver"
  if [ ! -e "$INSTALL_ROOT/previous" ]; then
    # 出厂预置：previous 与 current 同版本。这样**第一次升级失败就有回滚点**，
    # 否则 first-upgrade 的 previous 为空，回滚直接无路可走。
    make_link "releases/$ver" "$INSTALL_ROOT/previous"
    log "previous → releases/$ver（出厂预置回滚点）"
  else
    log "previous 已存在（$(readlink "$INSTALL_ROOT/previous")），保持不动"
  fi

  log "各组件磁盘占用："
  local du1
  for comp in $COMPONENTS; do
    du1="$(du -sh "$rel/$comp" 2>/dev/null | cut -f1)"
    log "  $comp: $du1（bin/evs_$comp + $(ls "$rel/$comp/lib" 2>/dev/null | wc -l | tr -d ' ') 个自研 .so）"
  done
  log "总计: $(du -sh "$rel" 2>/dev/null | cut -f1)"
  log "完成。下一步：sudo $0 install（unit 的 ExecStart 指向 $INSTALL_ROOT/current/<组件>/bin）"
}

# ---------------------------------------------------------------- install
do_install() {
  check_artifacts

  local tmp
  tmp="$(mktemp -d /tmp/evs-units.XXXXXX)"
  render_all "$tmp"
  print_summary "$tmp"

  local vrc=0
  verify_units "$tmp" || vrc=$?
  if [ "$vrc" -ne 0 ]; then
    warn "systemd-analyze verify 返回 $vrc（见上面的 [verify] 行）"
  fi

  if [ "$DRY_RUN" = 1 ]; then
    log "dry-run：以上文件已渲染到 $tmp，未写入 $SYSD_DIR"
    log "dry-run：装到本机用  sudo scripts/deploy/install.sh install"
    [ "$vrc" -eq 0 ] || exit 2
    exit 0
  fi

  [ "$(id -u)" = "0" ] || die "install 需要 root：sudo scripts/deploy/install.sh install"

  # 单进程兼容壳与三进程栈不要同时开（会抢 RTSP 端口 8550）
  if systemctl is-enabled evs-edgevision.service >/dev/null 2>&1; then
    warn "evs-edgevision.service（单进程兼容壳）处于 enable 状态，先执行："
    warn "  sudo systemctl disable --now evs-edgevision"
  fi

  ensure_data_dirs
  log "数据目录已就绪：$DATA_DIR（crash/config/state/ota/download/logs/run）"

  if [ ! -e "$INSTALL_ROOT/current" ]; then
    warn "组件闭包指针不存在：$INSTALL_ROOT/current"
    warn "  unit 的 ExecStart 指向它，现在装上去会 203/EXEC 起不来"
    warn "  先跑：sudo $0 layout（或 --install-root 指向已有布局）"
  fi
  local f
  for f in $UNITS; do
    [ -f "$tmp/$f" ] || continue
    install -m 0644 "$tmp/$f" "$SYSD_DIR/$f"
    log "已安装 $SYSD_DIR/$f"
  done
  systemctl daemon-reload

  if want target; then
    systemctl enable evs.target
    log "已 enable evs.target（开机自启 broker + 三进程）"
  fi
  for f in evs-broker.service evs-media.service evs-comm.service evs-upgrade.service; do
    [ -f "$tmp/$f" ] && { systemctl enable "$f" >/dev/null 2>&1 || true; }
  done

  if [ "$DO_START" = 1 ]; then
    local started=""
    # 顺序很重要：broker 先起（evs-broker 的 Before= 在逐个 restart 时不起作用，
    # 只有同一次事务里才生效），再 media → comm → upgrade。
    for f in evs-broker.service evs-media.service evs-comm.service evs-upgrade.service; do
      [ -f "$tmp/$f" ] && started="$started $f"
    done
    if [ -n "$started" ]; then
      # 不用 `systemctl restart evs.target`：target 的 restart 语义是停/起整个 target，
      # 逐个 restart 更可控，也不会误停手工调试中的其他单元。
      systemctl restart $started
      log "已启动：$started"
    fi
  else
    log "--no-start：只 enable，未启动"
  fi

  rm -rf "$tmp"
  log "完成。自检：scripts/deploy/install.sh status"
  log "日志：journalctl -u evs-broker -u evs-media -u evs-comm -u evs-upgrade -f"
}

# ---------------------------------------------------------------- status
do_status() {
  local u missing=0
  for u in evs-broker.service evs-media.service evs-comm.service evs-upgrade.service evs-rollback.service evs.target; do
    if ! systemctl cat "$u" >/dev/null 2>&1; then
      warn "未安装：$u"
      missing=1
    fi
  done
  if [ "$missing" = 1 ]; then log "安装：sudo scripts/deploy/install.sh install"; fi

  for u in evs.target evs-broker.service evs-media.service evs-comm.service evs-upgrade.service; do
    systemctl cat "$u" >/dev/null 2>&1 || continue
    printf '\n==== %s ====\n' "$u"
    systemctl --no-pager -l status "$u" 2>&1 | sed -n '1,12p' || true
  done

  printf '\n==== MQTT 服务端（broker）====\n'
  if systemctl cat evs-broker.service >/dev/null 2>&1; then
    printf 'active=%s  exec=%s\n' \
      "$(systemctl show -p ActiveState --value evs-broker.service)" \
      "$(systemctl show -p ExecStart --value evs-broker.service | sed 's/^.*path=//;s/ ;.*$//')"
  fi
  # 端口是客户端能否连上的唯一判据（ss 不可用时退化为 rc 提示）
  if command -v ss >/dev/null 2>&1; then
    if ss -lnt 2>/dev/null | grep -qE ':1883[[:space:]]'; then
      ss -lntp 2>/dev/null | grep -E ':1883[[:space:]]' | sed 's/^/  /'
    else
      echo "  ⚠ 没有任何进程监听 1883（evs_comm 会按 reconnect_delay_ms 退避重试）"
    fi
  else
    echo "  （没有 ss，跳过端口检查：nc -vz 127.0.0.1 1883）"
  fi

  printf '\n==== 关键项（core 与 cwd） ====\n'
  for u in evs-media.service evs-comm.service evs-upgrade.service; do
    systemctl cat "$u" >/dev/null 2>&1 || continue
    printf '%-22s %s | %s\n' "$u" \
      "$(systemctl show -p LimitCORE --value "$u")" \
      "$(systemctl show -p WorkingDirectory --value "$u")"
  done
  printf '\n==== 进程 ====\n'
  pgrep -a -f 'sbin/mosquitto|out/bin/evs_(media|comm|upgrade)' || echo "（没有 mosquitto / evs_* 进程在跑）"
}

# ---------------------------------------------------------------- uninstall
do_uninstall() {
  [ "$(id -u)" = "0" ] || die "uninstall 需要 root：sudo scripts/deploy/install.sh uninstall"
  systemctl disable --now evs.target >/dev/null 2>&1 || true
  # broker 放最后停：先让 comm / media / upgrade 断开，再收服务端
  systemctl stop evs-media.service evs-comm.service evs-upgrade.service >/dev/null 2>&1 || true
  systemctl stop evs-broker.service >/dev/null 2>&1 || true
  local f
  for f in $UNITS; do
    if [ -f "$SYSD_DIR/$f" ]; then
      rm -f "$SYSD_DIR/$f"
      log "已删除 $SYSD_DIR/$f"
    fi
  done
  systemctl daemon-reload
  log "已卸载。数据目录保留：$DATA_DIR（要清就 rm -rf $DATA_DIR）"
}

case "$ACTION" in
  layout)    do_layout ;;
  install)   do_install ;;
  status)    do_status ;;
  uninstall) do_uninstall ;;
  *)         usage; exit 1 ;;
esac

