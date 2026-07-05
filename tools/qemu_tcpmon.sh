#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 1 ]; then
  echo "usage: $0 '<qemu command>' [port] [logfile] [auto_gui:1|0]" >&2
  exit 1
fi

QEMU_CMD="$1"
PORT="${2:-7007}"
LOGFILE="${3:-target/monitor/qemu-console.log}"
AUTO_GUI="${4:-1}"
RUNTIME_DIR="target/monitor/runtime"
LOCK_FILE="$RUNTIME_DIR/qemu-tcpmon.lock"
BRIDGE_PID_FILE="$RUNTIME_DIR/bridge.pid"
GUI_PID_FILE="$RUNTIME_DIR/gui.pid"

mkdir -p "$(dirname "$LOGFILE")"
mkdir -p "$RUNTIME_DIR"
: > "$LOGFILE"

cleanup_stale_by_pidfile() {
  local pid_file="$1"
  local match="$2"
  local pid
  if [ ! -f "$pid_file" ]; then
    return
  fi
  pid="$(cat "$pid_file" 2>/dev/null || true)"
  if [ -n "$pid" ] && kill -0 "$pid" >/dev/null 2>&1; then
    if ps -p "$pid" -o args= 2>/dev/null | grep -F "$match" >/dev/null 2>&1; then
      kill "$pid" >/dev/null 2>&1 || true
      sleep 0.1
      kill -9 "$pid" >/dev/null 2>&1 || true
    fi
  fi
  rm -f "$pid_file"
}

cleanup_stale_by_pattern() {
  local pattern="$1"
  local pids
  pids="$(pgrep -f "$pattern" || true)"
  if [ -z "$pids" ]; then
    return
  fi
  for pid in $pids; do
    if [ "$pid" = "$$" ]; then
      continue
    fi
    kill "$pid" >/dev/null 2>&1 || true
    sleep 0.05
    kill -9 "$pid" >/dev/null 2>&1 || true
  done
}

exec 9>"$LOCK_FILE"
if ! flock -n 9; then
  echo "[tcpmon] another qemu-tcpmon session is running; stop it first." >&2
  exit 1
fi

cleanup_stale_by_pidfile "$BRIDGE_PID_FILE" "tools/mon_tcp_bridge.py"
cleanup_stale_by_pidfile "$GUI_PID_FILE" "tools/mon_gui.py"
cleanup_stale_by_pattern "python3 tools/mon_tcp_bridge.py --file $LOGFILE --port $PORT"
cleanup_stale_by_pattern "python3 tools/mon_gui.py --host 127.0.0.1 --port $PORT"

python3 tools/mon_tcp_bridge.py --file "$LOGFILE" --port "$PORT" &
BRIDGE_PID=$!
echo "$BRIDGE_PID" > "$BRIDGE_PID_FILE"
GUI_PID=""

launch_gui() {
  if [ "$AUTO_GUI" != "1" ]; then
    return
  fi

  if ! python3 - <<'PY' >/dev/null 2>&1
import tkinter
PY
  then
    echo "[tcpmon] tkinter is unavailable; skip auto GUI. install python3-tk if needed." >&2
    return
  fi

  # Tkinter GUI itself is a standalone window; no extra terminal is needed.
  python3 tools/mon_gui.py --host 127.0.0.1 --port "$PORT" >/tmp/xv6mon_gui.log 2>&1 &
  GUI_PID=$!
  echo "$GUI_PID" > "$GUI_PID_FILE"
  echo "[tcpmon] GUI launched (pid=$GUI_PID)" >&2
}

cleanup() {
  kill "$BRIDGE_PID" >/dev/null 2>&1 || true
  rm -f "$BRIDGE_PID_FILE"

  if [ -n "$GUI_PID" ]; then
    kill "$GUI_PID" >/dev/null 2>&1 || true
  fi
  rm -f "$GUI_PID_FILE"
}
trap cleanup EXIT INT TERM HUP

launch_gui

# Keep QEMU directly attached to terminal for stable interactive input.
# Mirror console stream to LOGFILE via stdio chardev logfile.
QEMU_CMD_WITH_LOG="$QEMU_CMD -chardev stdio,id=tcpmonstdio,mux=on,signal=off,logfile=$LOGFILE -serial chardev:tcpmonstdio -mon chardev=tcpmonstdio,mode=readline"
eval "$QEMU_CMD_WITH_LOG"
