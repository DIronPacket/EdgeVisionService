#!/usr/bin/env bash
# ============================================================================
# mqtt_upgrade.sh —— 当 MQTT 客户端用：给设备发升级命令，实时看它升到哪一步
# ----------------------------------------------------------------------------
# 它只做一件事：
#   连 broker → 订阅 evs/v1/upgrade/evt/# → 往 evs/v1/upgrade/cmd/<action> 发命令
#   → 把设备回的事件（progress / done / failed）逐行打出来 → 收到终态退出。
#
# 它**不**造包、**不**需要本机 evs_upgrade、**不**碰任何本地部署。
# 升级包本体不走 MQTT（几十 MB，协议里没这设计）：设备按 http(s) 自己下载，
# 所以要么用设备 config 里的 source.base_url，要么用 --url 明确告诉它包在哪。
#
# 用法：
#   mqtt_upgrade.sh --broker 192.168.1.50:1883                       # 直接开升
#   mqtt_upgrade.sh --broker 192.168.1.50:1883 --action check        # 只看有没有新版本
#   mqtt_upgrade.sh --broker 192.168.1.50:1883 --action rollback
#   mqtt_upgrade.sh --broker 192.168.1.50:1883 \
#                   --url http://192.168.1.10:8080/1.0.0/full/       # 显式包地址
#   mqtt_upgrade.sh --broker 192.168.1.50:1883 \
#                   --serve examples/payloads/dist --serve-port 8080 # 顺手把包发出去
#
# 退出码：0 = evt/done（含"已是最新"）；2 = evt/failed；3 = 超时没等到终态；1 = 用法/环境错
# ============================================================================
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

BROKER=""
ACTION="apply"
URL=""
REASON=""
FORCE=0
WAIT_SEC=900
PREFIX="evs/v1/upgrade"
MQTT_BIN=""
SERVE_DIR=""
SERVE_PORT="8080"
SERVE_HOST=""
LOG="/tmp/mqtt_upgrade_$(date +%H%M%S).log"

log()  { printf '[ota] %s\n' "$*"; }
warn() { printf '[ota][WARN] %s\n' "$*" >&2; }
die()  { printf '[ota][FAIL] %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'USAGE'
用法：mqtt_upgrade.sh --broker HOST:PORT [选项]

必填：
  --broker HOST:PORT        设备上的 broker（如 192.168.1.50:1883）

动作：
  --action apply            默认：检查 + 下载 + 校验 + 切换（一次升完）
  --action check            只问"有没有新版本"，不下载
  --action download         只下载并校验，不切换
  --action rollback         回滚到 previous（可配 --reason）
  --force                   payload 带 force:true（允许从失败态继续）

包从哪来：
  --url URL                 显式包地址（设备下这个 tar.gz）；不写 = 用设备
                            config 的 source.base_url + 固定包名
  --serve DIR               顺手在本机起 http 把 DIR 发出去（如 examples/payloads/dist）
  --serve-port N            http 端口（默认 8080）
  --serve-host IP           http 对外广播的 IP（默认自动探测本机 IP）

其它：
  --wait N                  等终态的最长秒数（默认 900）
  --mqtt-bin DIR            mosquitto_pub/sub 所在目录（默认 install/<平台>/bin，
                            再不然用 PATH 里的）
  --prefix P                主题前缀（默认 evs/v1/upgrade）
  -h|--help
USAGE
}

while [ $# -gt 0 ]; do
  case "$1" in
    --broker)      BROKER="${2:?--broker 需要 HOST:PORT}"; shift ;;
    --broker=*)    BROKER="${1#*=}" ;;
    --action)      ACTION="${2:?--action 需要值}"; shift ;;
    --action=*)    ACTION="${1#*=}" ;;
    --url)         URL="${2:?--url 需要地址}"; shift ;;
    --url=*)       URL="${1#*=}" ;;
    --reason)      REASON="${2:?--reason 需要文本}"; shift ;;
    --reason=*)    REASON="${1#*=}" ;;
    --force)       FORCE=1 ;;
    --wait)        WAIT_SEC="${2:?--wait 需要秒数}"; shift ;;
    --wait=*)      WAIT_SEC="${1#*=}" ;;
    --mqtt-bin)    MQTT_BIN="${2:?--mqtt-bin 需要目录}"; shift ;;
    --mqtt-bin=*)  MQTT_BIN="${1#*=}" ;;
    --prefix)      PREFIX="${2:?--prefix 需要值}"; shift ;;
    --prefix=*)    PREFIX="${1#*=}" ;;
    --serve)       SERVE_DIR="${2:?--serve 需要目录}"; shift ;;
    --serve=*)     SERVE_DIR="${1#*=}" ;;
    --serve-port)  SERVE_PORT="${2:?--serve-port 需要端口}"; shift ;;
    --serve-port=*) SERVE_PORT="${1#*=}" ;;
    --serve-host)  SERVE_HOST="${2:?--serve-host 需要 IP}"; shift ;;
    --serve-host=*) SERVE_HOST="${1#*=}" ;;
    -h|--help)     usage; exit 0 ;;
    *) die "不认识的参数：$1（--help 看用法）" ;;
  esac
  shift
done

[ -n "$BROKER" ] || { usage; exit 1; }
case "$ACTION" in
  check|download|apply|rollback) ;;
  *) die "--action 只支持 check|download|apply|rollback" ;;
esac


# ---------------------------------------------------------------------------
# 1. 找 mosquitto 客户端
#    仓库/板端那套在 install/<平台>/bin，动态库在 ../lib 且不在 ld 缓存里
#    （实测直接跑会报 libmosquitto.so.1: cannot open shared object file），
#    所以这里自己补 LD_LIBRARY_PATH。
# ---------------------------------------------------------------------------
PLATFORM="rk3588"
if [ -f "$ROOT/config/upgrade.json" ]; then
  PLATFORM="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1])).get("target",{}).get("hw","rk3588"))' \
              "$ROOT/config/upgrade.json" 2>/dev/null || echo rk3588)"
fi

PUB=""; SUB=""
if [ -n "$MQTT_BIN" ]; then
  PUB="$MQTT_BIN/mosquitto_pub"; SUB="$MQTT_BIN/mosquitto_sub"
  if [ -d "$MQTT_BIN/../lib" ]; then
    export LD_LIBRARY_PATH="$(cd "$MQTT_BIN/../lib" && pwd)${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  fi
elif [ -x "$ROOT/install/$PLATFORM/bin/mosquitto_pub" ]; then
  PUB="$ROOT/install/$PLATFORM/bin/mosquitto_pub"
  SUB="$ROOT/install/$PLATFORM/bin/mosquitto_sub"
  export LD_LIBRARY_PATH="$ROOT/install/$PLATFORM/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
else
  PUB="$(command -v mosquitto_pub || true)"
  SUB="$(command -v mosquitto_sub || true)"
fi
[ -x "$PUB" ] || die "找不到 mosquitto_pub（用 --mqtt-bin 指目录，或 apt install mosquitto-clients）"
[ -x "$SUB" ] || die "找不到 mosquitto_sub（用 --mqtt-bin 指目录）"

HOST="${BROKER%:*}"
PORT="${BROKER##*:}"
[ "$PORT" != "$HOST" ] || PORT="1883"

EVT_FILE="$LOG.evt"
: >"$EVT_FILE"

HTTP_PID=""
SUB_PID=""
cleanup() {
  [ -n "$SUB_PID" ] && kill "$SUB_PID" 2>/dev/null
  [ -n "$HTTP_PID" ] && kill "$HTTP_PID" 2>/dev/null
  return 0
}
trap cleanup EXIT INT TERM

# ---------------------------------------------------------------------------
# 2. 可选：本机把包发出去（设备总得从某个 http 地址下 tar.gz）
# ---------------------------------------------------------------------------
if [ -n "$SERVE_DIR" ]; then
  [ -d "$SERVE_DIR" ] || die "--serve 目录不存在：$SERVE_DIR"
  SERVE_DIR="$(cd "$SERVE_DIR" && pwd)"
  [ -n "$SERVE_HOST" ] || SERVE_HOST="$(ip route get 1.1.1.1 2>/dev/null | awk '{print $7; exit}' || true)"
  [ -n "$SERVE_HOST" ] || SERVE_HOST="$(hostname -I 2>/dev/null | awk '{print $1}' || true)"
  [ -n "$SERVE_HOST" ] || die "探测不到本机 IP：用 --serve-host 指定"
  command -v python3 >/dev/null 2>&1 || die "--serve 需要 python3"
  python3 -m http.server "$SERVE_PORT" --bind 0.0.0.0 --directory "$SERVE_DIR" \
      >"$LOG.http" 2>&1 &
  HTTP_PID=$!
  sleep 1
  kill -0 "$HTTP_PID" 2>/dev/null || die "http 服务没起来（看 $LOG.http，端口 $SERVE_PORT 可能被占）"
  log "已把 $SERVE_DIR 发布到 http://$SERVE_HOST:$SERVE_PORT/（pid=$HTTP_PID）"
  if [ -z "$URL" ]; then
    warn "没给 --url：设备会按自己 config 的 source.base_url 找包，"
    warn "  那边必须指向 http://$SERVE_HOST:$SERVE_PORT/<版本>/<target>/（如 /1.0.0/full/）"
  fi
fi

# ---------------------------------------------------------------------------
# 3. 先订阅事件，再发命令 —— 反过来的话前面几个 phase 会漏掉
# ---------------------------------------------------------------------------
"$SUB" -h "$HOST" -p "$PORT" -v -t "$PREFIX/evt/#" >"$EVT_FILE" 2>>"$LOG" &
SUB_PID=$!
sleep 0.5
kill -0 "$SUB_PID" 2>/dev/null || die "订阅失败：连不上 $BROKER（mosquitto_sub 已退出，看 $LOG）"

PAYLOAD="$(python3 - "$ACTION" "$URL" "$REASON" "$FORCE" <<'PY'
import json, sys
action, url, reason, force = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4] == "1"
j = {"action": action}
if url:
    j["url"] = url
if reason:
    j["reason"] = reason
if force:
    j["force"] = True
print(json.dumps(j, ensure_ascii=False, separators=(",", ":")))
PY
)"

TOPIC="$PREFIX/cmd/$ACTION"
log "broker = $BROKER（客户端 $PUB）"
log "发布   = $TOPIC : $PAYLOAD"
"$PUB" -h "$HOST" -p "$PORT" -t "$TOPIC" -m "$PAYLOAD" || die "发布命令失败（broker 可达吗？）"
log "等待设备事件（最多 ${WAIT_SEC}s，事件日志 $EVT_FILE）"

# ---------------------------------------------------------------------------
# 4. 边等边把事件打成一行一行（mosquitto_sub -v 输出：<topic> <payload>）
# ---------------------------------------------------------------------------
seen=0
final=""
deadline=$(( $(date +%s) + WAIT_SEC ))
while [ "$(date +%s)" -lt "$deadline" ]; do
  while IFS= read -r line; do
    [ -n "$line" ] || continue
    # topic 必须只看第一个空格之前那段：payload 里的 message 也含 '/'
    # （如 http://.../manifest.json），用 ${line##*/} 会把叶片切成 message 尾部。
    topic="${line%% *}"
    leaf="${topic##*/}"
    json="${line#* }"
    case "$leaf" in
      progress)
        phase="$(printf '%s' "$json" | sed -n 's/.*"phase":"\([^"]*\)".*/\1/p')"
        pct="$(printf '%s' "$json" | sed -n 's/.*"percent":\([0-9]*\).*/\1/p')"
        from="$(printf '%s' "$json" | sed -n 's/.*"from":"\([^"]*\)".*/\1/p')"
        to="$(printf '%s' "$json" | sed -n 's/.*"to":"\([^"]*\)".*/\1/p')"
        printf '[ota] %-18s %s%s%s\n' "$phase" \
          "${from:+$from}" "${to:+ → $to}" "${pct:+  ${pct}%}"
        ;;
      done)
        result="$(printf '%s' "$json" | sed -n 's/.*"result":"\([^"]*\)".*/\1/p')"
        to="$(printf '%s' "$json" | sed -n 's/.*"to":"\([^"]*\)".*/\1/p')"
        if [ "$ACTION" = "check" ]; then
          if [ "$result" = "up-to-date" ]; then
            printf '[ota] ✅ 已是最新（%s）\n' "$to"
          else
            printf '[ota] ✅ 有新版本可升：%s\n' "$to"
          fi
        elif [ "$result" = "up-to-date" ]; then
          printf '[ota] ✅ 已是最新（to=%s）\n' "$to"
        elif [ "$ACTION" = "download" ]; then
          printf '[ota] ✅ 已下载并校验（to=%s，未切换）\n' "$to"
        else
          printf '[ota] ✅ 升级完成（to=%s）\n' "$to"
        fi
        final="done"
        ;;
      failed)
        code="$(printf '%s' "$json" | sed -n 's/.*"code":"\([^"]*\)".*/\1/p')"
        msg="$(printf '%s' "$json" | sed -n 's/.*"message":"\([^"]*\)".*/\1/p')"
        rb="$(printf '%s' "$json" | sed -n 's/.*"rolled_back":\(true\|false\).*/\1/p')"
        # 设备的 rollback 命令上报是 failed + rolled_back=true + code 空
        #（语义是"这次升级尝试失败、已回滚"）。对这种用户主动回滚的场景，
        # 回滚做完就是成功，退出码给 0，否则 CLI 永远只能拿到 2。
        if [ "$ACTION" = "rollback" ] && [ "$rb" = "true" ] && [ -z "$code" ]; then
          printf '[ota] ↩ 已回滚%s\n' "${msg:+ —— $msg}"
          final="done"
        else
          printf '[ota] ❌ 失败 code=%s%s%s\n' "${code:-<空>}" \
            "${rb:+ rolled_back=$rb}" "${msg:+ —— $msg}"
          final="failed"
        fi
        ;;
      *) printf '[ota] %s\n' "$line" ;;
    esac
    seen=$((seen + 1))
  done < <(tail -n "+$((seen + 1))" "$EVT_FILE" 2>/dev/null)

  [ -n "$final" ] && break
  sleep 0.3
done

if [ -z "$final" ]; then
  warn "超时 ${WAIT_SEC}s 没等到 evt/done|failed（升级跑得久就 --wait 1800）"
  warn "已收到的事件：$EVT_FILE；设备侧日志：journalctl -u evs-upgrade -n 100"
  exit 3
fi
[ "$final" = "done" ] && exit 0
exit 2

