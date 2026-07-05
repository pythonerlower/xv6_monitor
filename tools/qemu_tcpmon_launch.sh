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

export TCPMON_QEMU_CMD="$QEMU_CMD"
export TCPMON_PORT="$PORT"
export TCPMON_LOGFILE="$LOGFILE"
export TCPMON_AUTO_GUI="$AUTO_GUI"

SESSION_RUN='cd "'$PWD'"; bash tools/qemu_tcpmon.sh "$TCPMON_QEMU_CMD" "$TCPMON_PORT" "$TCPMON_LOGFILE" "$TCPMON_AUTO_GUI"'

if command -v x-terminal-emulator >/dev/null 2>&1; then
  x-terminal-emulator -T "xv6-tcpmon" -e bash -lc "$SESSION_RUN" >/dev/null 2>&1 &
  disown || true
  echo "[tcpmon] xv6 session started in new terminal; this terminal stays free."
  exit 0
fi

if command -v gnome-terminal >/dev/null 2>&1; then
  gnome-terminal --title="xv6-tcpmon" -- bash -lc "$SESSION_RUN" >/dev/null 2>&1 &
  disown || true
  echo "[tcpmon] xv6 session started in new terminal; this terminal stays free."
  exit 0
fi

echo "[tcpmon] no GUI terminal emulator found; falling back to current terminal." >&2
bash tools/qemu_tcpmon.sh "$QEMU_CMD" "$PORT" "$LOGFILE" "$AUTO_GUI"
