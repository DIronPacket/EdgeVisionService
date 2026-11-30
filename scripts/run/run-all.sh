#!/usr/bin/env bash
# ============================================================================
# 全栈一起跑（开发态）：evs_broker + evs_media + evs_comm + evs_upgrade
# ----------------------------------------------------------------------------
#   make run-all                          # = bash scripts/run/run-all.sh out
#   bash scripts/run/run-all.sh out       # 直接调（构建目录可换 build）
#   make logs                             # 另开终端 tail -f out/logs/*.log
#
# 单独跑某一个（同样可用，各自只起一个进程）：
#   make run-broker / make run-media / make run-comm / make run-upgrade
#
# 与 systemd（scripts/deploy/evs.target）的差别：
#   - 不需要 root、不改系统；日志落 <build>/logs/*.log，不是 journal
#   - 启动顺序：broker → media → comm → upgrade（与 evs-broker 的 Before= 一致）
#   - 停机顺序：media（有序 stop_all → FreeMem，最多等 25 s）→ comm / upgrade → broker
#   - 任一业务进程提前退出（崩了）→ 打印它的 rc，然后整体收尾并返回非 0
#   - 某个二进制没编（EVS_PROCESS 没选它）→ 跳过并告警，不中断其它进程
#   - broker 由本脚本拉起时才会在收尾时停掉；1883 已有进程在听则**复用**不接管
#   - broker 中途挂了只告警不整体收尾（evs_comm 会退避重试，等 broker 回来）
#
# 可覆盖的环境变量：
#   EVS_BROKER=0                 不起 broker（用外部 broker）
#   EVS_BROKER_CONF=/abs/xx.conf 换 broker 配置（默认 config/mosquitto.conf）
#   EVS_BROKER_PORT=1883         就绪探针/复用判断用的端口
#   EVS_PLATFORM=rk3588          broker 二进制所在平台目录
# ============================================================================
set -u

BUILD="${1:-out}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
case "$BUILD" in
  /*) BUILD_DIR="$BUILD" ;;          # 允许绝对路径（临时构建树，例如 /tmp/evs-comm-only）
  *)  BUILD_DIR="$ROOT/$BUILD" ;;
esac
LOG_DIR="$BUILD_DIR/logs"
PLATFORM="${EVS_PLATFORM:-rk3588}"

MEDIA_TIMEOUT=25     # media 有序停止（stop_all → FreeMem）的等待上限
OTHER_TIMEOUT=5      # comm / upgrade 的等待上限

die() { echo "[run-all] $*" >&2; exit 1; }

[ -d "$BUILD_DIR" ] || die "构建目录不存在: $BUILD_DIR（先 make）"
[ -f "$BUILD_DIR/Makefile" ] || die "$BUILD_DIR 没有 CMake 缓存（先 make）"

mkdir -p "$LOG_DIR" || die "无法创建日志目录: $LOG_DIR"

LIBS="$BUILD_DIR/lib"
[ -d "$ROOT/install/$PLATFORM/lib" ] && LIBS="$LIBS:$ROOT/install/$PLATFORM/lib"
export LD_LIBRARY_PATH="$LIBS${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export EVS_CRASH_DIR="${EVS_CRASH_DIR:-$ROOT/crash}"
mkdir -p "$EVS_CRASH_DIR" 2>/dev/null || true
ulimit -c unlimited 2>/dev/null

cd "$BUILD_DIR" || die "cd $BUILD_DIR 失败"

# ---------------------------------------------------------------- broker（MQTT 服务端）
# broker = 设备侧 MQTT 服务端（mosquitto）。它是本脚本的**第一步**：
#   evs_comm 起来后才连得上；broker 后到的情形由 evs_comm 的退避重试兜底。
BROKER_BIN="$ROOT/install/$PLATFORM/sbin/mosquitto"
BROKER_CONF="${EVS_BROKER_CONF:-$ROOT/config/mosquitto.conf}"
BROKER_PORT="${EVS_BROKER_PORT:-1883}"
BROKER_LOG="$LOG_DIR/broker.log"
BROKER_PID=0
BROKER_OWNED=0

# 本机 TCP 就绪探针（bash 内建 /dev/tcp，不依赖 nc/ss）
port_open() {  # port_open <port>
  (exec 3<>"/dev/tcp/127.0.0.1/$1") >/dev/null 2>&1
}

start_broker() {
  if [ "${EVS_BROKER:-1}" = "0" ]; then
    echo "[run-all] broker: EVS_BROKER=0 → 不起 broker（使用外部 broker）"
    return 0
  fi
  if port_open "$BROKER_PORT"; then
    echo "[run-all] broker: 127.0.0.1:$BROKER_PORT 已在监听 → 复用现有 broker（本脚本不接管，退出也不停它）"
    return 0
  fi
  if [ ! -x "$BROKER_BIN" ]; then
    echo "[run-all] 警告: 缺 broker 可执行 $BROKER_BIN → 跳过（evs_comm 会按 reconnect_delay_ms 退避重试）"
    return 0
  fi
  if [ ! -f "$BROKER_CONF" ]; then
    echo "[run-all] 警告: 缺 broker 配置 $BROKER_CONF → 跳过（evs_comm 会按 reconnect_delay_ms 退避重试）"
    return 0
  fi
  : > "$BROKER_LOG"
  # stdbuf：mosquitto 的 stderr 在「不是终端」时是全缓冲的，直接重定向到文件会
  # 让 out/logs/broker.log 长时间是空的（实测：运行中 0 字节，退出时才冲出 114 字节）。
  # 用 -oL -eL 强制行缓冲，日志就能实时 tail。
  local launcher=()
  if command -v stdbuf >/dev/null 2>&1; then
    launcher=(stdbuf -oL -eL)
  fi
  # 子 shell 内 exec：$! 就是 mosquitto 本身，SIGTERM 直接到它
  ( cd "$ROOT" && exec ${launcher[@]+"${launcher[@]}"} "$BROKER_BIN" -c "$BROKER_CONF" ) \
      >> "$BROKER_LOG" 2>&1 &
  BROKER_PID=$!
  BROKER_OWNED=1
  local i
  for i in $(seq 1 25); do          # 最多等 5 s（mosquitto 冷启动是毫秒级）
    port_open "$BROKER_PORT" && break
    kill -0 "$BROKER_PID" 2>/dev/null || break
    sleep 0.2
  done
  if port_open "$BROKER_PORT"; then
    echo "[run-all] broker  pid=${BROKER_PID}  端口=${BROKER_PORT}  已就绪  日志=${BROKER_LOG#$ROOT/}"
  else
    echo "[run-all] 警告: broker 5 s 内未监听 $BROKER_PORT（看 ${BROKER_LOG#$ROOT/}）→ evs_comm 会退避重试"
  fi
}

stop_broker() {
  # 只停自己拉起的那个；复用外部 broker 时 BROKER_OWNED=0，什么都不做
  if [ "$BROKER_OWNED" -ne 1 ] || [ "${BROKER_PID:-0}" -le 0 ]; then
    return 0
  fi
  kill -TERM "$BROKER_PID" 2>/dev/null || true
  local i
  for i in $(seq 1 25); do
    kill -0 "$BROKER_PID" 2>/dev/null || break
    sleep 0.2
  done
  if kill -0 "$BROKER_PID" 2>/dev/null; then
    echo "[run-all] 警告: broker 5 s 内未退出 → SIGKILL"
    kill -KILL "$BROKER_PID" 2>/dev/null || true
  fi
  wait "$BROKER_PID" 2>/dev/null
  local rc=$?
  BROKER_OWNED=0
  echo "[run-all] broker 已停止（rc=$rc）"
}

# ---------------------------------------------------------------- 进程表
NAMES=(media comm upgrade)
BINS=(bin/evs_media bin/evs_comm bin/evs_upgrade)
CFGS=("$ROOT/config/node.json" "$ROOT/config/comm.json" "$ROOT/config/upgrade.json")  # 绝对路径：cwd 是构建目录，配置不跟着构建目录走
TIMEOUTS=("$MEDIA_TIMEOUT" "$OTHER_TIMEOUT" "$OTHER_TIMEOUT")   # 停止时的等待上限
PIDS=(0 0 0)
RUNNING=(0 0 0)
LOGS=("$LOG_DIR/media.log" "$LOG_DIR/comm.log" "$LOG_DIR/upgrade.log")

echo "[run-all] 构建目录 = $BUILD_DIR"
echo "[run-all] 日志目录 = $LOG_DIR"
echo "[run-all] EVS_CRASH_DIR = $EVS_CRASH_DIR"

SIGNAL=0
EXIT_CODE=0

on_signal() {
  SIGNAL=1
  echo ""
  echo "[run-all] 收到退出信号 → 按 media → comm → upgrade → broker 顺序停止"
}
trap on_signal INT TERM

# ---------------------------------------------------------------- 启动
start_one() {  # start_one <idx>
  local i="$1"
  local exe="$BUILD_DIR/${BINS[$i]}" cfg="${CFGS[$i]}" log="${LOGS[$i]}"
  if [ ! -x "$exe" ]; then
    echo "[run-all] 跳过 ${NAMES[$i]}：$exe 不存在（当前 EVS_PROCESS 没选它？make info 可查）"
    return 1
  fi
  if [ ! -f "$cfg" ]; then
    echo "[run-all] 跳过 ${NAMES[$i]}：配置不存在: $cfg"
    return 1
  fi
  : > "$log"
  "${exe}" "$cfg" >> "$log" 2>&1 &
  PIDS[$i]=$!
  RUNNING[$i]=1
  echo "[run-all] ${NAMES[$i]}  pid=${PIDS[$i]}  日志=${log#$ROOT/}"
}

# 1) broker 先起（MQTT 服务端）：与 systemd 里 evs-broker.service 的 Before= 一致
start_broker
# 2) media 先起：upgrade 的 health_check 与 systemd 的 After=evs-media 都是这个隐含前提
start_one 0
if [ "${RUNNING[0]}" -eq 1 ]; then
  # 等它把链路拉起来（日志出现「条链路已启动」），最多 8 s；进程先死了就立刻收尾
  for _ in $(seq 1 40); do
    kill -0 "${PIDS[0]}" 2>/dev/null || break
    grep -q "条链路已启动" "${LOGS[0]}" 2>/dev/null && break
    sleep 0.2
  done
fi
start_one 1
start_one 2

STARTED=0
for i in 0 1 2; do [ "${RUNNING[$i]}" -eq 1 ] && STARTED=$((STARTED + 1)); done
[ "$STARTED" -gt 0 ] || die "三个进程一个都没起来（先 make 全编：make）"

echo "[run-all] 已启动 $STARTED 个进程；Ctrl+C 停止全部；实时日志：make logs"

# ---------------------------------------------------------------- 监视
while [ "$SIGNAL" -eq 0 ]; do
  # broker 中途挂了：只告警，不收尾（evs_comm 会退避重试，等它被重新拉起）
  if [ "$BROKER_OWNED" -eq 1 ] && ! kill -0 "$BROKER_PID" 2>/dev/null; then
    wait "$BROKER_PID" 2>/dev/null
    brc=$?
    BROKER_OWNED=0
    echo "[run-all] 警告: broker 已退出（rc=$brc）→ 其它进程继续跑，evs_comm 会退避重试（重新起 broker 后自动连回）"
  fi
  for i in 0 1 2; do
    [ "${RUNNING[$i]}" -eq 1 ] || continue
    if ! kill -0 "${PIDS[$i]}" 2>/dev/null; then
      wait "${PIDS[$i]}" 2>/dev/null
      rc=$?
      RUNNING[$i]=0
      echo "[run-all] ${NAMES[$i]} 已退出（rc=$rc）→ 收尾"
      [ "$rc" -ne 0 ] && EXIT_CODE=1
      SIGNAL=2
      break
    fi
  done
  [ "$SIGNAL" -eq 0 ] && sleep 1
done

# ---------------------------------------------------------------- 收尾
wait_exit() {  # wait_exit <idx>
  local i="$1" pid="${PIDS[$1]}"
  # pid=0 表示这个进程根本没起来（被跳过）：绝不能 kill -0 0 / kill 0 —— 那是当前进程组，会误杀自己
  if [ "${pid:-0}" -le 0 ]; then RUNNING[$i]=0; return 0; fi
  local limit="${TIMEOUTS[$1]}" n=0
  while kill -0 "$pid" 2>/dev/null; do
    if [ "$n" -ge $((limit * 5)) ]; then
      echo "[run-all] 警告: ${NAMES[$i]} ${limit}s 内未退出 → SIGKILL"
      kill -KILL "$pid" 2>/dev/null
      break
    fi
    sleep 0.2
    n=$((n + 1))
  done
  wait "$pid" 2>/dev/null
  local rc=$?
  RUNNING[$i]=0
  echo "[run-all] ${NAMES[$i]} 已停止（rc=$rc）"
  [ "$rc" -ne 0 ] && [ "$rc" -ne 130 ] && EXIT_CODE=1
  return 0
}

stop_one() {  # stop_one <idx>
  local i="$1"
  [ "${RUNNING[$i]}" -eq 1 ] || return 0
  kill -INT "${PIDS[$i]}" 2>/dev/null || true
}

# 先 media（唯一的「重」进程：stop_all → FreeMem），再 comm / upgrade，最后 broker
stop_one 0
wait_exit 0
stop_one 1; stop_one 2
wait_exit 1; wait_exit 2
stop_broker

if [ "$SIGNAL" -eq 2 ]; then
  echo "[run-all] 因进程提前退出而收尾（见上方 rc）"
fi
echo "[run-all] 全部结束（exit=$EXIT_CODE）；日志在 ${LOG_DIR#$ROOT/}"
exit "$EXIT_CODE"
