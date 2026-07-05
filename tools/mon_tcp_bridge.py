#!/usr/bin/env python3
import argparse
import os
import re
import socket
import threading
import time

ANSI_RE = re.compile(r"\x1B\[[0-?]*[ -/]*[@-~]")


class ClientSet:
    def __init__(self):
        self._lock = threading.Lock()
        self._clients = []

    def add(self, conn):
        with self._lock:
            self._clients.append(conn)

    def remove(self, conn):
        with self._lock:
            if conn in self._clients:
                self._clients.remove(conn)

    def broadcast(self, msg):
        dead = []
        with self._lock:
            for c in self._clients:
                try:
                    c.sendall(msg.encode("utf-8", "replace"))
                except OSError:
                    dead.append(c)
            for c in dead:
                try:
                    c.close()
                except OSError:
                    pass
                if c in self._clients:
                    self._clients.remove(c)



def strip_ansi(text):
    return ANSI_RE.sub("", text)


class MonExtractor:
    # Accept two encodings:
    # 1) plain line: MON|...\\n
    # 2) APC control string: ESC _ MON|... ESC \\
    def __init__(self):
        self.line_buf = ""
        self.apc_buf = ""
        self.state = "normal"
        self.esc_pending = False

    def feed(self, chunk_bytes):
        out = []
        text = chunk_bytes.decode("utf-8", "ignore")

        for ch in text:
            if self.state == "apc":
                if self.esc_pending:
                    if ch == "\\":
                        payload = self.apc_buf.strip()
                        if payload.startswith("MON|"):
                            out.append(payload + "\n")
                        self.apc_buf = ""
                        self.state = "normal"
                    else:
                        self.apc_buf += "\x1b" + ch
                    self.esc_pending = False
                    continue

                if ch == "\x1b":
                    self.esc_pending = True
                else:
                    self.apc_buf += ch
                continue

            # normal state
            if self.esc_pending:
                if ch == "_":
                    self.state = "apc"
                    self.apc_buf = ""
                # ignore other escape starts for monitoring extraction
                self.esc_pending = False
                continue

            if ch == "\x1b":
                self.esc_pending = True
                continue

            if ch == "\r":
                continue

            self.line_buf += ch
            if ch == "\n":
                clean = strip_ansi(self.line_buf).strip()
                idx = clean.find("MON|")
                if idx >= 0:
                    out.append(clean[idx:] + "\n")
                self.line_buf = ""

            if len(self.line_buf) > 8192:
                self.line_buf = self.line_buf[-2048:]

        return out



def tail_and_forward(path, clients, stop_ev, verbose=False):
    while not os.path.exists(path) and not stop_ev.is_set():
        time.sleep(0.1)

    if stop_ev.is_set():
        return

    ext = MonExtractor()
    with open(path, "rb") as f:
        f.seek(0, os.SEEK_END)
        while not stop_ev.is_set():
            chunk = f.read(4096)
            if not chunk:
                time.sleep(0.05)
                continue
            for mon in ext.feed(chunk):
                if verbose:
                    print(f"[bridge] {mon.strip()}", flush=True)
                clients.broadcast(mon)



def serve_tcp(host, port, clients, stop_ev):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((host, port))
    srv.listen(8)
    srv.settimeout(0.5)

    print(f"[bridge] listening tcp://{host}:{port}", flush=True)

    try:
        while not stop_ev.is_set():
            try:
                conn, addr = srv.accept()
            except socket.timeout:
                continue
            conn.setblocking(True)
            clients.add(conn)
            print(f"[bridge] client connected: {addr[0]}:{addr[1]}", flush=True)
    finally:
        srv.close()



def main():
    ap = argparse.ArgumentParser(description="Forward MON| lines from qemu log to TCP clients")
    ap.add_argument("--file", required=True, help="qemu console log file")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7007)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    clients = ClientSet()
    stop_ev = threading.Event()

    t1 = threading.Thread(target=serve_tcp, args=(args.host, args.port, clients, stop_ev), daemon=True)
    t2 = threading.Thread(target=tail_and_forward, args=(args.file, clients, stop_ev, args.verbose), daemon=True)
    t1.start()
    t2.start()

    try:
        while True:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        stop_ev.set()
        time.sleep(0.2)


if __name__ == "__main__":
    main()
