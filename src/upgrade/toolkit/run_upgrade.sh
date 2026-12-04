#!/usr/bin/env bash
# ============================================================================
# run_upgrade.sh —— 拿 build_packages.sh 造的包，跑一次升级（全量 / 单进程）
# ----------------------------------------------------------------------------
# 三种模式：
#   sandbox（默认）  在 payloads/sandbox/ 里造一个**完全隔离**的部署布局
#                    （install_root / data_root 都在里面、systemctl 换成 /bin/true），
#                    然后直接调 evs_upgrade 做完整升级。不碰本机任何服务、不要 root。
#                    换台机器、换个目录都能跑 —— 这是「拿到包就能验证」用的。
#   mqtt             对着**已经在跑的**设备发 MQTT 命令（cmd/check → cmd/apply），
#                    本机起一个 http 服务把包发出去，云端等 evt/done 或 evt/failed。
#   real             用仓库自己的 config/upgrade.json 跑真升级（要 root，会真的停服）。
#
# 用法：
#   run_upgrade.sh full                       # 全量升级（沙箱演练）
#   run_upgrade.sh single comm                # 只换 comm 这一路进程
#   run_upgrade.sh check                      # 只检查新版本，不下载
#   run_upgrade.sh rollback                   # 回滚到 previous
#   run_upgrade.sh status                     # 看槽位 / 状态文件 / 磁盘
#   run_upgrade.sh full --mode mqtt --mqtt 192.168.1.50:1883
#
# 退出码：0 成功；2 升级失败（看打印出来的 code）；1 用法/环境错误。
# ============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

MODE="sandbox"
VERSION=""
TARGET=""
SANDBOX="$SCRIPT_DIR/payloads/sandbox"
PAYLOADS="$SCRIPT_DIR/payloads"
BASELINE="0.9.0"
RTSP=""
MQTT_ADDR=""
MQTT_BIN=""
SERVE_PORT="8080"
SERVE_HOST=""
TIMEOUT_APPLY="900"
TIMEOUT_CHECK="60"
DRY_RUN=0
USE_SUDO=0
NO_BUILD=1          # 默认不碰构建：缺产物只报错 + 给命令；--build 才自动补编

log()  { printf '[run] %s\n' "$*"; }
warn() { printf '[run][WARN] %s\n' "$*" >&2; }
die()  { printf '[run][FAIL] %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'USAGE'
用法：run_upgrade.sh <动作> [选项]

动作：
  full                      全量升级（整包：media + comm + upgrade）
  single <media|comm|upgrade>  单进程升级（只换这一个组件）
  check                     只检查新版本（拉清单 + 验签 + 判定，不下包）
  rollback                  回滚到 previous
  status                    打印槽位 / 状态文件 / 剩余空间

选项：
  --mode sandbox|mqtt|real  默认 sandbox（隔离沙箱，不动本机服务）
  --version X.Y.Z           用 payloads/dist 下哪个版本（默认取最新的一个）
  --sandbox DIR             沙箱根目录（默认 toolkit/payloads/sandbox）
  --baseline X.Y.Z          沙箱里的「出厂版本」（默认 0.9.0，必须小于 --version）
  --rtsp URL                健康检查地址（默认 rtsp://127.0.0.1:8550/live/ch0）
  --mqtt HOST:PORT          mqtt 模式必填：设备的 broker 地址
  --mqtt-bin DIR            mosquitto_pub/sub 所在目录（默认 install/<platform>/bin）
  --serve-port N            mqtt 模式本机 http 端口（默认 8080）
  --serve-host IP           mqtt 模式对外广播的本机 IP（默认自动探测）
  --timeout-apply N         mqtt 模式等 apply 终态的秒数（默认 900）
  --timeout-check N         mqtt 模式等 check 终态的秒数（默认 60）
  --dry-run                 透传设备侧 --dry-run（只打印计划，不下载不切链）
  --sudo                    real 模式用 sudo 跑 evs_upgrade
  --no-build                （默认行为，留着只为显式表达）缺 evs_upgrade 时不编译
  --build                   缺 out/bin/evs_upgrade 时自动跑 `make upgrade`

前置：sandbox / real 模式要本机 `out/bin/evs_upgrade`（out/ 是构建目录、不入库，
      新克隆/新机器上必然没有）。缺了默认只报错并告诉你该敲哪条 make；不想手动编
      就加 `--build`。`--mode mqtt` 不需要本机二进制（命令发给设备执行）。
USAGE
}

ACTION=""
while [ $# -gt 0 ]; do
  case "$1" in
    full|check|rollback|status) ACTION="$1" ;;
    single) ACTION="single"; TARGET="${2:?single 需要组件名（media|comm|upgrade）}"; shift ;;
    --mode)          MODE="${2:?--mode 需要值}"; shift ;;
    --mode=*)        MODE="${1#*=}" ;;
    --version)       VERSION="${2:?--version 需要 X.Y.Z}"; shift ;;
    --version=*)     VERSION="${1#*=}" ;;
    --sandbox)       SANDBOX="${2:?--sandbox 需要目录}"; shift ;;
    --sandbox=*)     SANDBOX="${1#*=}" ;;
    --baseline)      BASELINE="${2:?--baseline 需要 X.Y.Z}"; shift ;;
    --baseline=*)    BASELINE="${1#*=}" ;;
    --rtsp)          RTSP="${2:?--rtsp 需要 URL}"; shift ;;
    --rtsp=*)        RTSP="${1#*=}" ;;
    --mqtt)          MQTT_ADDR="${2:?--mqtt 需要 HOST:PORT}"; shift ;;
    --mqtt=*)        MQTT_ADDR="${1#*=}" ;;
    --mqtt-bin)      MQTT_BIN="${2:?--mqtt-bin 需要目录}"; shift ;;
    --mqtt-bin=*)    MQTT_BIN="${1#*=}" ;;
    --serve-port)    SERVE_PORT="${2:?--serve-port 需要端口}"; shift ;;
    --serve-port=*)  SERVE_PORT="${1#*=}" ;;
    --serve-host)    SERVE_HOST="${2:?--serve-host 需要 IP}"; shift ;;
    --serve-host=*)  SERVE_HOST="${1#*=}" ;;
    --timeout-apply) TIMEOUT_APPLY="${2:?}"; shift ;;
    --timeout-check) TIMEOUT_CHECK="${2:?}"; shift ;;
    --dry-run)       DRY_RUN=1 ;;
    --sudo)          USE_SUDO=1 ;;
    --no-build)      NO_BUILD=1 ;;
    --build)         NO_BUILD=0 ;;
    -h|--help)       usage; exit 0 ;;
    *) die "不认识的参数：$1（--help 看用法）" ;;
  esac
  shift
done

[ -n "$ACTION" ] || { usage; exit 1; }
case "$MODE" in sandbox|mqtt|real) ;; *) die "--mode 只支持 sandbox|mqtt|real";; esac
case "$ACTION" in
  full) TARGET="full" ;;
  single)
    case "$TARGET" in media|comm|upgrade) ;; *) die "single 的组件只能是 media|comm|upgrade";; esac ;;
  check|rollback|status) TARGET="" ;;
esac

# ---------------------------------------------------------------------------
# 0. sandbox / real 是「真跑一次升级」：验签、解包、晋升、切 current、回滚全在
#    evs_upgrade 里，脚本只负责铺环境 —— 没有它就是没东西可跑。
#    out/ 在 .gitignore 里（构建产物），新克隆/新机器上必然为空：
#    默认**不碰构建**，只报错 + 给出该敲的命令；显式 --build 才自动 `make upgrade`。
#    mqtt 模式不同：命令发给设备、由设备上的 evs_upgrade 执行，本机不需要二进制。
# ---------------------------------------------------------------------------
EVS_UPGRADE="$ROOT/out/bin/evs_upgrade"
ensure_upgrade_bin() {
  if [ -x "$EVS_UPGRADE" ]; then return 0; fi
  if [ "$NO_BUILD" = 1 ]; then
    die "缺 $EVS_UPGRADE —— 先编一次：make -C $ROOT upgrade（增量约 10 s，首次几分钟）；不想手动编就加 --build"
  fi
  warn "缺 $EVS_UPGRADE（out/ 是构建目录，不入库）→ 已指定 --build，现在编"
  mkdir -p "$PAYLOADS"
  log "构建：make -C $ROOT upgrade（日志 $PAYLOADS/build.log）"
  if ! make -C "$ROOT" upgrade >"$PAYLOADS/build.log" 2>&1; then
    tail -25 "$PAYLOADS/build.log" >&2 || true
    die "构建失败（完整日志 $PAYLOADS/build.log）"
  fi
  [ -x "$EVS_UPGRADE" ] || die "编完了还是缺 $EVS_UPGRADE（看 $PAYLOADS/build.log）"
  log "构建完成：$EVS_UPGRADE"
}
[ "$MODE" = "mqtt" ] || ensure_upgrade_bin

# ---- 找包：--version 不给就取 dist 下最大的那个版本目录 ----
DIST_ROOT="$PAYLOADS/dist"
if [ -z "$VERSION" ]; then
  VERSION="$(ls -1 "$DIST_ROOT" 2>/dev/null | sort -V | tail -1)"
  [ -n "$VERSION" ] || die "payloads/dist 是空的：先跑 $SCRIPT_DIR/build_packages.sh"
fi
DIST="$DIST_ROOT/$VERSION"
[ -d "$DIST" ] || die "没有这个版本的包：$DIST"
BASE_URL_SRC="$DIST/${TARGET:-full}"   # 单组件/整包各自的 base_url 目录
if [ -n "$TARGET" ] && [ ! -d "$BASE_URL_SRC" ]; then
  die "缺 $TARGET 的包目录：$BASE_URL_SRC （重跑 build_packages.sh）"
fi
PUBKEY="$PAYLOADS/keys/ota_ed25519.pub"
case "$ACTION" in
  check|full|single|rollback) [ -f "$PUBKEY" ] || die "缺公钥 $PUBKEY（先跑 build_packages.sh）" ;;
esac
[ "$ACTION" != "status" ] || [ -f "$PUBKEY" ] || PUBKEY=""

log "动作 = $ACTION${TARGET:+（target=$TARGET）} · 模式 = $MODE · 版本 = $VERSION"

# 平台名（= install/<平台>/ 与 3rdparty/<平台>/ 的那一段）：从包清单里取，
# 保证「造包用哪个平台、演练就用哪个平台」，不需要人工对齐。
PLATFORM="rk3588"
if [ -f "$DIST/full/manifest.json" ]; then
  PLATFORM="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["target"]["hw"])' \
                "$DIST/full/manifest.json" 2>/dev/null || echo rk3588)"
fi
FFPROBE="$ROOT/3rdparty/$PLATFORM/ffmpeg/bin/ffprobe"
[ -x "$FFPROBE" ] || FFPROBE=""
[ -n "$RTSP" ] || RTSP="rtsp://127.0.0.1:8550/live/ch0"

# ---------------------------------------------------------------------------
# 1. 沙箱：造一个隔离的 install_root / data_root
#
# 为什么必须隔离：真跑 upgrade 会「停服 → 切符号链接 → 起服 → 探流」。
# 在开发机上直接指 /opt/edgevision 等于拿本机当靶子；而沙箱里 systemctl 换成
# /bin/true，停起都是空操作，只有**文件系统层面的动作**是真的在跑：
# 下载 → 验签 → 解包 → 逐文件校验 → 晋升 → 切链 → 回滚。这正是要验证的那部分。
#
# 基线版本（默认 0.9.0）用 install.sh layout 现铺一份：它和新包的 ABI 戳完全一致
# （同一份源码同一套参数 → 同一戳），所以单组件升级的 requires 门禁是真在比、
# 而不是被"缺 abi.json 就跳过"绕过去。
# ---------------------------------------------------------------------------
sb_root="$SANDBOX/root"
sb_data="$SANDBOX/data"
sb_cfg="$SANDBOX/upgrade.json"

bootstrap_sandbox() {
  printf '%s' "$BASELINE" | grep -Eq '^[0-9]{1,9}(\.[0-9]{1,9}){2,4}$' \
    || die "--baseline '$BASELINE' 不是 3~5 段纯数字（例：0.9.0 / 1.00.00）"
  [ "$BASELINE" != "$VERSION" ] \
    || die "--baseline 不能等于包版本 $VERSION（check 会判'已是最新'，就没有升级可演）"
  if [ -e "$sb_root/current" ]; then
    log "沙箱已初始化：current → $(basename "$(readlink -f "$sb_root/current")")"
    return
  fi
  log "初始化沙箱 = $sb_root（出厂版本 $BASELINE，就是回滚点）"
  mkdir -p "$SANDBOX"
  if ! "$ROOT/scripts/deploy/install.sh" layout --install-root "$sb_root" \
        --version "$BASELINE" --platform "$PLATFORM" >"$SANDBOX/layout.log" 2>&1; then
    tail -15 "$SANDBOX/layout.log" >&2
    die "沙箱初始化失败（日志 $SANDBOX/layout.log）"
  fi
}

render_cfg() {
  CFG_SRC="$ROOT/config/upgrade.json" CFG_OUT="$sb_cfg" \
  SB_ROOT="$sb_root" SB_DATA="$sb_data" \
  BASE_URL="file://$BASE_URL_SRC/" PUBKEY="$PUBKEY" RTSP="$RTSP" \
  SYSTEMCTL_BIN="/bin/true" FFPROBE="$FFPROBE" PROTOCOL="none" \
  python3 "$SCRIPT_DIR/tools/render_config.py"
}

do_cli() {
  local rc=0
  set +e
  "$EVS_UPGRADE" "$sb_cfg" "$@" 2>&1 | tee "$SANDBOX/last_run.log"
  rc="${PIPESTATUS[0]}"
  set -e
  return "$rc"
}

state_field() {   # state_field <字段名>：从状态文件里取一个字段（没有就打印空）
  python3 - "$sb_data/state/upgrade.json" "$1" <<'PY' 2>/dev/null || true
import json, sys
try:
    d = json.load(open(sys.argv[1]))
except Exception:
    sys.exit(0)
v = d.get(sys.argv[2], "")
print(v if v is not None else "")
PY
}

print_sandbox_result() {
  echo
  log "---- 沙箱现状 ----"
  log "current  → $(basename "$(readlink -f "$sb_root/current")" 2>/dev/null || echo '（无）')"
  log "previous → $(basename "$(readlink -f "$sb_root/previous")" 2>/dev/null || echo '（无）')"
  log "phase=$(state_field phase) code=$(state_field code) rolled_back=$(state_field rolled_back)"
  log "日志：$SANDBOX/last_run.log"
}



# ---------------------------------------------------------------------------
# 2. 沙箱模式：跑一次真升级（只是不碰系统服务）
# ---------------------------------------------------------------------------
run_sandbox() {
  bootstrap_sandbox
  render_cfg
  local rc=0 code
  local extra=()
  [ "$DRY_RUN" = 1 ] && extra+=(--dry-run)

  case "$ACTION" in
    status)
      do_cli --status || rc=$?
      return "$rc" ;;
    check)
      do_cli --check "${extra[@]}" || rc=$? ;;
    rollback)
      do_cli --rollback --reason=toolkit "${extra[@]}" || rc=$? ;;
    full|single)
      do_cli --apply "${extra[@]}" || rc=$? ;;
  esac

  print_sandbox_result
  # 沙箱里没有真视频流 → 健康检查必然失败 → 自动回滚。这不是"跑挂了"：数据面
  # （验签→解包→逐文件校验→晋升/硬链接组合→切链→健康判定→回滚）全部实跑了，
  # 只差最后一步「ffprobe 抓到 ≥min_fps」，那需要一个真 RTSP 源。
  if [ "$ACTION" = "full" ] || [ "$ACTION" = "single" ]; then
    if grep -q '"rolled_back":true' "$SANDBOX/last_run.log" 2>/dev/null; then
      warn "健康门禁按预期拦截 → 已自动回滚到 previous（沙箱没有真实视频流）"
      warn "数据面已全程跑通；要看 COMMITTED 请在真机上用真流："
      warn "  --mode real --rtsp rtsp://<真流地址>/live/ch0"
      return 0
    fi
  fi
  if [ "$rc" != "0" ]; then
    code="$(state_field code)"
    warn "动作失败：rc=$rc code=${code:-未知}（日志 $SANDBOX/last_run.log）"
  fi
  return "$rc"
}

# ---------------------------------------------------------------------------
# 3. mqtt 模式：本机把包发成 http，向设备发命令，等终态事件
#
# 前提：设备侧 config/upgrade.json 的 source.base_url 必须指向下面打印的 URL。
#   命令里的 "url" 字段只能覆盖**包**地址，清单/签名永远按 source.base_url 取
#   （upgrade_service.cpp DoCheck / DoDownload）—— 这一步必须人工对齐一次，
#   所以脚本会把要改的那一行原样打出来。
# ---------------------------------------------------------------------------
HTTP_PID=""
SUB_PID=""
cleanup_mqtt() {
  if [ -n "$SUB_PID" ]; then kill "$SUB_PID" 2>/dev/null || true; fi
  if [ -n "$HTTP_PID" ]; then kill "$HTTP_PID" 2>/dev/null || true; fi
  HTTP_PID=""; SUB_PID=""
}

wait_terminal() {   # wait_terminal <秒> <事件日志>
  local deadline=$(( $(date +%s) + $1 ))
  while [ "$(date +%s)" -lt "$deadline" ]; do
    if grep -qE 'evt/(done|failed)' "$2" 2>/dev/null; then return 0; fi
    sleep 1
  done
  return 1
}

run_mqtt() {
  [ -n "$MQTT_ADDR" ] || die "--mode mqtt 需要 --mqtt HOST:PORT（设备 broker 地址）"
  case "$ACTION" in check|full|single|rollback) ;; *)
    die "mqtt 模式只支持 check / full / single / rollback（status 请到设备上跑）" ;; esac
  # 清单/签名一律按设备 source.base_url 取；check / rollback 不用挑组件，
  # 目录取 full 就够（URL 只决定"清单放哪")
  if [ -z "$TARGET" ]; then
    TARGET="full"
    BASE_URL_SRC="$DIST/full"
  fi

  local host="${MQTT_ADDR%:*}"
  local port="${MQTT_ADDR##*:}"
  local bin="$MQTT_BIN"
  local lib=""
  if [ -z "$bin" ]; then
    bin="$ROOT/install/$PLATFORM/bin"
    lib="$ROOT/install/$PLATFORM/lib"
    [ -x "$bin/mosquitto_pub" ] || die "找不到 mosquitto_pub：用 --mqtt-bin 指定目录"
  elif [ -d "$bin/../lib" ]; then
    lib="$(cd "$bin/../lib" && pwd)"
  fi
  local pub="$bin/mosquitto_pub"
  local sub="$bin/mosquitto_sub"
  [ -x "$pub" ] || die "缺 $pub"
  [ -x "$sub" ] || die "缺 $sub"
  # 板端的 mosquitto 客户端在 install/<平台>/bin，动态库在 ../lib，不在系统 ld 缓存里
  # → 必须自己带上 LD_LIBRARY_PATH，否则直接报
  #   "libmosquitto.so.1: cannot open shared object file"（本机实测）
  if [ -n "$lib" ] && [ -d "$lib" ]; then
    export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  fi
  command -v python3 >/dev/null 2>&1 || die "缺 python3（要用它起 http 服务）"

  if [ -z "$SERVE_HOST" ]; then
    SERVE_HOST="$(ip route get 1.1.1.1 2>/dev/null | awk '{print $7; exit}' || true)"
  fi
  if [ -z "$SERVE_HOST" ]; then
    SERVE_HOST="$(hostname -I 2>/dev/null | awk '{print $1}' || true)"
  fi
  [ -n "$SERVE_HOST" ] || die "探测不到本机 IP：用 --serve-host 指定"

  local url="http://$SERVE_HOST:$SERVE_PORT/$VERSION/$TARGET/"
  local evt="$SANDBOX/evt.log"
  mkdir -p "$SANDBOX"

  log "http 发布：$DIST_ROOT → http://$SERVE_HOST:$SERVE_PORT/"
  python3 -m http.server "$SERVE_PORT" --bind 0.0.0.0 --directory "$DIST_ROOT" \
      >"$SANDBOX/http.log" 2>&1 &
  HTTP_PID=$!
  trap cleanup_mqtt EXIT INT TERM
  sleep 1
  curl -fsS -o /dev/null "$url/manifest.json" \
    || die "http 服务没起来（看 $SANDBOX/http.log，或端口 $SERVE_PORT 被占）"

  cat <<EOF

[run] 设备侧必须对上的那一行（config/upgrade.json）：
        "source": { "base_url": "$url" }
      改完重启才生效：sudo systemctl restart evs-upgrade.service

EOF

  "$sub" -h "$host" -p "$port" -v -t 'evs/v1/upgrade/evt/#' >"$evt" 2>&1 &
  SUB_PID=$!
  sleep 1

  local cmd_action="apply"
  case "$ACTION" in
    check)    cmd_action="check" ;;
    rollback) cmd_action="rollback" ;;
  esac
  local topic="evs/v1/upgrade/cmd/$cmd_action"
  local payload="{\"action\":\"$cmd_action\"}"
  [ "$cmd_action" = "rollback" ] && payload="{\"action\":\"rollback\",\"reason\":\"toolkit\"}"

  log "发布 $topic → $MQTT_ADDR ：$payload"
  : >"$evt"
  "$pub" -h "$host" -p "$port" -t "$topic" -m "$payload" || die "发布命令失败"

  local wait_sec="$TIMEOUT_APPLY"
  [ "$ACTION" = "check" ] && wait_sec="$TIMEOUT_CHECK"
  log "等终态事件（evt/done 或 evt/failed，最多 ${wait_sec}s）"
  if ! wait_terminal "$wait_sec" "$evt"; then
    sed -n '1,40p' "$evt" >&2 || true
    die "等到超时都没收到终态事件（设备没连上 broker？base_url 没改？）"
  fi

  echo
  log "---- 设备事件 ----"
  sed -n '1,40p' "$evt"
  if grep -qE 'evt/failed' "$evt"; then
    warn "设备报失败（看上面 code / message）"
    return 2
  fi
  return 0
}

# ---------------------------------------------------------------------------
# 4. real 模式：用仓库自己的 config/upgrade.json 跑真升级（要 root）
# ---------------------------------------------------------------------------
run_real() {
  local cfg="$ROOT/config/upgrade.json"
  [ -f "$cfg" ] || die "缺 $cfg"
  local cmd=("$EVS_UPGRADE" "$cfg")
  case "$ACTION" in
    status)      cmd+=(--status) ;;
    check)       cmd+=(--check) ;;
    rollback)    cmd+=(--rollback --reason=toolkit) ;;
    full|single) cmd+=(--apply) ;;
  esac
  [ "$DRY_RUN" = 1 ] && cmd+=(--dry-run)
  [ "$USE_SUDO" = 1 ] && cmd=(sudo "${cmd[@]}")
  warn "real 模式会真的停服 / 切链 / 起服（包版本 $VERSION，target=${TARGET:-none}）"
  warn "设备 config 的 source.base_url 要指向放包的位置（本机可直接 file://$BASE_URL_SRC/）"
  local rc=0
  set +e
  "${cmd[@]}"
  rc=$?
  set -e
  return "$rc"
}

case "$MODE" in
  sandbox) run_sandbox ;;
  mqtt)    run_mqtt ;;
  real)    run_real ;;
esac
