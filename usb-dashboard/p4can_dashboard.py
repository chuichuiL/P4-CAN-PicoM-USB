#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""P4-CAN Headless Dashboard — 通过 USB(Type-C/串口) 完整复刻原 WiFi 仪表盘。

架构:
  浏览器  <--HTTP-->  本脚本(本地 HTTP server)  <--串口-->  ESP32-P4 开发板
  dashboard_source.html 原样复用, 其 fetch('/api/...') 由本脚本桥接到串口,
  板子上的 SerialWebServer 复用原 web_api.h 的全部 handler。

用法:
  python3 p4can_dashboard.py                      # 自动检测串口, 默认 http://127.0.0.1:8765
  python3 p4can_dashboard.py --port /dev/cu.usbmodem5CF71350041
  python3 p4can_dashboard.py --baud 460800 --web 8000
"""
import argparse
import glob
import os
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import serial
import serial.tools.list_ports

HERE = os.path.dirname(os.path.abspath(__file__))


def _resolve_web_root():
    """Locate the directory that holds dashboard_source.html / zh-CN / assets / fonts."""
    for cand in (
        os.path.join(HERE, "web"),                        # packaged bundle
        os.path.join(HERE, "P4-CAN-Universal-v3.35.3"),    # dev layout
        HERE,                                             # same folder
    ):
        if (os.path.isfile(os.path.join(cand, "zh-CN", "dashboard_source.zh-CN.html"))
                or os.path.isfile(os.path.join(cand, "dashboard_source.html"))):
            return cand
    return os.path.join(HERE, "web")


# 界面资源根目录 (含 dashboard_source.html / fonts / assets)
PROJECT = _resolve_web_root()

DASHBOARD_HTML = os.path.join(PROJECT, "zh-CN", "dashboard_source.zh-CN.html")
APPLE_TOUCH_ICON = os.path.join(PROJECT, "assets", "apple-touch-icon.png")
FONT_LAB = os.path.join(PROJECT, "fonts", "geist-latin.woff2")
FONT_MONO = os.path.join(PROJECT, "fonts", "geist-mono-latin.woff2")


class Board:
    """串口桥: 请求 'GET/POST path?query' -> 响应 (code, ctype, body)。
    掉线不崩溃、自动重连。"""

    def __init__(self, port, baud=115200):
        self.port = port
        self.baud = baud
        self.ser = None
        self.lock = threading.Lock()
        self._connect()

    def _connect(self):
        try:
            if self.ser is not None:
                try:
                    self.ser.close()
                except Exception:
                    pass
            self.ser = serial.Serial(self.port, self.baud, timeout=1)
            try:
                self.ser.reset_input_buffer()
            except Exception:
                pass
            return True
        except Exception:
            self.ser = None
            return False

    def _alive(self):
        return self.ser is not None and getattr(self.ser, "is_open", False)

    def request(self, method, path, query=""):
        with self.lock:
            if not self._alive() and not self._connect():
                return 503, "application/json", b'{"ok":false,"error":"serial disconnected"}'
            try:
                target = path + (("?" + query) if query else "")
                self.ser.reset_input_buffer()
                self.ser.write(f"{method} {target}\n".encode("utf-8"))
                # 读响应头 "<code>|<ctype>|<len>\n", 跳过 bootloader 日志行
                header = None
                deadline = time.time() + 5
                while time.time() < deadline:
                    line = self.ser.readline()
                    if not line:
                        return 504, "application/json", b'{"ok":false,"error":"no response"}'
                    try:
                        txt = line.decode("utf-8", "replace").strip()
                    except Exception:
                        continue
                    if "|" in txt and txt.split("|", 1)[0].isdigit():
                        header = txt
                        break
                if header is None:
                    return 504, "application/json", b'{"ok":false,"error":"no response"}'
                parts = header.split("|")
                code = int(parts[0])
                ctype = parts[1] if len(parts) > 1 else "application/json"
                length = int(parts[2]) if len(parts) > 2 else 0
                body = self._read_exact(length)
                return code, ctype, body
            except Exception:
                # 串口掉线（拔线/复位/重新枚举）：关闭，下次请求自动重连
                try:
                    self.ser.close()
                except Exception:
                    pass
                self.ser = None
                return 503, "application/json", b'{"ok":false,"error":"serial lost; reconnecting"}'

    def _read_exact(self, length):
        buf = b""
        while len(buf) < length:
            chunk = self.ser.read(length - len(buf))
            if not chunk:
                break
            buf += chunk
        # 吃掉结尾换行
        self.ser.readline()
        return buf


def find_port():
    # macOS / Linux
    candidates = [c for c in sorted(glob.glob("/dev/cu.usbmodem*")) if "Bluetooth" not in c]
    if candidates:
        return candidates[0]
    # Cross-platform (incl. Windows COMx): prefer USB-serial adapters (CH343/CH340/CP210x/FTDI)
    ports = list(serial.tools.list_ports.comports())
    usb_keys = ("ch343", "ch340", "usb-serial", "usb serial", "wch", "cp210", "ftdi",
                "espressif", "usbmodem", "usbserial", "usb jtag")
    for p in ports:
        desc = ((p.description or "") + " " + (p.hwid or "") + " " + (p.manufacturer or "")).lower()
        if any(k in desc for k in usb_keys):
            return p.device
    # Fallback: any port (user can still pass --port)
    if ports:
        return ports[0].device
    return None


class Handler(BaseHTTPRequestHandler):
    board = None

    def _file(self, path, ctype):
        if not os.path.isfile(path):
            self.send_error(404)
            return
        data = open(path, "rb").read()
        try:
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass

    def _proxy(self):
        # 解析 method + path + query
        parts = self.path.split("?", 1)
        path = parts[0]
        query = parts[1] if len(parts) > 1 else ""
        try:
            code, ctype, body = self.board.request(self.command, path, query)
        except Exception:
            code, ctype, body = 502, "application/json", b'{"ok":false,"error":"bridge error"}'
        try:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError, OSError):
            # 浏览器已关闭连接，忽略
            pass

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            self._file(DASHBOARD_HTML, "text/html; charset=utf-8")
        elif self.path == "/apple-touch-icon.png":
            self._file(APPLE_TOUCH_ICON, "image/png")
        elif self.path == "/fonts/geist-lab.woff2":
            self._file(FONT_LAB, "font/woff2")
        elif self.path == "/fonts/geist-mono-lab.woff2":
            self._file(FONT_MONO, "font/woff2")
        else:
            self._proxy()

    def do_POST(self):
        if self.path == "/update":
            # OTA 通过 USB 串口不走; 提示用 esptool 烧录
            body = b'{"ok":false,"error":"OTA disabled over USB bridge. Flash via esptool."}'
            self.send_response(503)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self._proxy()

    def log_message(self, *args):
        pass


def main():
    ap = argparse.ArgumentParser(description="P4-CAN headless dashboard over USB")
    ap.add_argument("--port", help="串口设备, 默认自动检测")
    ap.add_argument("--baud", type=int, default=460800, help="串口波特率 (默认 460800)")
    ap.add_argument("--web", type=int, default=8765, help="HTTP 端口 (默认 8765)")
    ap.add_argument("--no-browser", action="store_true", help="不自动打开浏览器")
    ap.add_argument("--project", default=PROJECT, help="项目目录 (含 dashboard_source.html)")
    ap.add_argument("--lang", choices=["zh", "en"], default="zh", help="界面语言 (默认 zh 中文)")
    args = ap.parse_args()

    global DASHBOARD_HTML, APPLE_TOUCH_ICON, FONT_LAB, FONT_MONO
    if args.lang == "zh":
        DASHBOARD_HTML = os.path.join(args.project, "zh-CN", "dashboard_source.zh-CN.html")
    else:
        DASHBOARD_HTML = os.path.join(args.project, "dashboard_source.html")
    APPLE_TOUCH_ICON = os.path.join(args.project, "assets", "apple-touch-icon.png")
    FONT_LAB = os.path.join(args.project, "fonts", "geist-latin.woff2")
    FONT_MONO = os.path.join(args.project, "fonts", "geist-mono-latin.woff2")

    if not os.path.isfile(DASHBOARD_HTML):
        print(f"[错误] 找不到 dashboard 界面: {DASHBOARD_HTML}")
        print("      请用 --project 指定项目目录。")
        return

    port = args.port or find_port()
    if not port:
        print("[错误] 未找到串口。请用 --port 指定。")
        return

    print(f"[串口] {port} @ {args.baud}")
    board = Board(port, args.baud)
    if board.ser is None:
        print("[警告] 暂时连不上串口，界面照常启动，插好线后会自动重连。")

    # 初始探活
    code, _, _ = board.request("GET", "/api/profile/status")
    print(f"[探活] /api/profile/status -> HTTP {code}")

    Handler.board = board
    server = ThreadingHTTPServer(("127.0.0.1", args.web), Handler)
    url = f"http://127.0.0.1:{args.web}"
    print(f"[界面] {url}")
    if not args.no_browser:
        threading.Thread(target=lambda: webbrowser.open(url), daemon=True).start()
    print("[提示] Ctrl+C 退出。烧录固件前请先退出本脚本。")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[退出]")
        try:
            if board.ser is not None:
                board.ser.close()
        except Exception:
            pass


if __name__ == "__main__":
    main()
