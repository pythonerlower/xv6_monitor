#!/usr/bin/env python3
import argparse
import queue
import socket
import threading
import tkinter as tk
from tkinter import ttk

FIELDS = [
    ("cpu_busy", "CPU Busy %"),
    ("cpu_sys", "CPU Sys %"),
    ("cpu_user", "CPU User %"),
    ("mem_pct", "Mem %"),
    ("mem_used_kb", "Mem Used KB"),
    ("mem_total_kb", "Mem Total KB"),
    ("pf_s", "PageFault/s"),
    ("disk_kbs", "Disk KB/s"),
    ("disk_r", "Disk R/s"),
    ("disk_w", "Disk W/s"),
    ("uart_s", "UART Int/s"),
    ("cache_hit_pct", "Cache Hit %"),
    ("inode_locks", "Inode Locks"),
    ("files", "Active Files"),
    ("log_commits_s", "Log Commit/s"),
    ("proc", "Proc Count"),
]


def parse_mon(line):
    line = line.strip()
    if not line.startswith("MON|"):
        return None
    out = {}
    for part in line.split("|")[1:]:
        if "=" not in part:
            continue
        k, v = part.split("=", 1)
        out[k] = v
    return out


def recv_thread(host, port, q):
    while True:
        try:
            with socket.create_connection((host, port), timeout=3) as s:
                s.settimeout(1.0)
                buf = ""
                q.put(("status", f"connected {host}:{port}"))
                while True:
                    try:
                        chunk = s.recv(4096)
                    except socket.timeout:
                        continue
                    if not chunk:
                        raise ConnectionError("socket closed")
                    buf += chunk.decode("utf-8", "ignore")
                    while "\n" in buf:
                        line, buf = buf.split("\n", 1)
                        data = parse_mon(line)
                        if data:
                            q.put(("data", data))
        except Exception as e:
            q.put(("status", f"reconnecting: {e}"))
            import time
            time.sleep(1)


def main():
    ap = argparse.ArgumentParser(description="xv6 monitor tcp GUI")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7007)
    args = ap.parse_args()

    root = tk.Tk()
    root.title("xv6 TCP Monitor")
    root.geometry("540x540")

    status_var = tk.StringVar(value="connecting...")
    ttk.Label(root, textvariable=status_var, foreground="#3366cc").pack(anchor="w", padx=10, pady=6)

    frame = ttk.Frame(root)
    frame.pack(fill="both", expand=True, padx=10, pady=10)

    vars_map = {}
    for i, (k, label) in enumerate(FIELDS):
      ttk.Label(frame, text=label + ":", width=16).grid(row=i, column=0, sticky="w", pady=2)
      v = tk.StringVar(value="-")
      ttk.Label(frame, textvariable=v, width=24).grid(row=i, column=1, sticky="w", pady=2)
      vars_map[k] = v

    q = queue.Queue()
    t = threading.Thread(target=recv_thread, args=(args.host, args.port, q), daemon=True)
    t.start()

    def poll():
        try:
            while True:
                typ, payload = q.get_nowait()
                if typ == "status":
                    status_var.set(payload)
                elif typ == "data":
                    for k, _ in FIELDS:
                        if k in payload:
                            vars_map[k].set(payload[k])
        except queue.Empty:
            pass
        root.after(100, poll)

    poll()
    root.mainloop()


if __name__ == "__main__":
    main()
