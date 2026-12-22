#!/usr/bin/env python3
"""
JG OS YouTube Local Relay Server
Bypasses YouTube's unauthenticated ~60-second HTTP 403 cutoff by downloading
clean progressive H.264+AAC MP4 via yt-dlp on your host Windows PC and
serving it over fast LAN HTTP (with Range / 206 support) to JG OS webbrowser.exe.

Usage:
    python yt_relay_server.py [port]
Default port: 8787
"""

import http.server
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import urllib.parse

CACHE_DIR = os.path.join(tempfile.gettempdir(), "jgos_yt_cache")
os.makedirs(CACHE_DIR, exist_ok=True)
_dl_locks = {}
_dl_locks_mu = threading.Lock()


def get_lock(key):
    with _dl_locks_mu:
        lk = _dl_locks.get(key)
        if lk is None:
            lk = threading.Lock()
            _dl_locks[key] = lk
        return lk


def sanitize_vid(v):
    if not v or not re.fullmatch(r"[A-Za-z0-9_-]{6,20}", v):
        return None
    return v


def ensure_mp4(vid, quality):
    q = quality if quality in (360, 480, 720, 1080) else 720
    key = f"{vid}_{q}"
    out_path = os.path.join(CACHE_DIR, f"{key}.mp4")
    if os.path.isfile(out_path) and os.path.getsize(out_path) > 4096:
        return out_path

    lk = get_lock(key)
    with lk:
        if os.path.isfile(out_path) and os.path.getsize(out_path) > 4096:
            return out_path
        tmp_path = out_path + ".part.mp4"
        if os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass
        fmt = (
            f"best[ext=mp4][vcodec^=avc1][height<={q}]/"
            f"bestvideo[ext=mp4][vcodec^=avc1][height<={q}]+bestaudio[ext=m4a]/"
            f"best[ext=mp4][height<={q}]/best[ext=mp4]"
        )
        cmd = [
            sys.executable, "-m", "yt_dlp",
            "--no-playlist",
            "--no-warnings",
            "-f", fmt,
            "--merge-output-format", "mp4",
            "-o", tmp_path,
            f"https://www.youtube.com/watch?v={vid}",
        ]
        print(f"[RELAY] Downloading {vid} ({q}p) -> {out_path}")
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if res.returncode != 0 or not os.path.isfile(tmp_path) or os.path.getsize(tmp_path) < 4096:
            print(f"[RELAY] yt-dlp failed ({res.returncode}):\n{res.stdout[-500:]}")
            return None
        os.replace(tmp_path, out_path)
        print(f"[RELAY] Ready: {out_path} ({os.path.getsize(out_path)} bytes)")
        return out_path


class RelayHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        print(f"[HTTP] {self.address_string()} {fmt % args}")

    def send_file_with_range(self, path, content_type="video/mp4"):
        total = os.path.getsize(path)
        rng = self.headers.get("Range")
        start, end = 0, total - 1
        code = 200
        if rng and rng.startswith("bytes="):
            m = re.match(r"bytes=(\d*)-(\d*)", rng)
            if m:
                if m.group(1):
                    start = int(m.group(1))
                if m.group(2):
                    end = min(int(m.group(2)), total - 1)
                if start >= total or start > end:
                    self.send_response(416)
                    self.send_header("Content-Range", f"bytes */{total}")
                    self.end_headers()
                    return
                code = 206

        length = end - start + 1
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(length))
        if code == 206:
            self.send_header("Content-Range", f"bytes {start}-{end}/{total}")
        self.send_header("Connection", "close")
        self.end_headers()

        with open(path, "rb") as f:
            f.seek(start)
            left = length
            while left > 0:
                chunk = f.read(min(65536, left))
                if not chunk:
                    break
                try:
                    self.wfile.write(chunk)
                except (BrokenPipeError, ConnectionResetError):
                    break
                left -= len(chunk)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(parsed.query)

        if parsed.path == "/health":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"OK")
            return

        if parsed.path == "/yt":
            vid = sanitize_vid((qs.get("v") or [""])[0])
            try:
                q = int((qs.get("q") or ["720"])[0])
            except ValueError:
                q = 720
            if not vid:
                self.send_error(400, "Invalid video id")
                return
            mp4 = ensure_mp4(vid, q)
            if not mp4:
                self.send_error(502, "yt-dlp download failed")
                return
            self.send_file_with_range(mp4, "video/mp4")
            return

        self.send_error(404, "Not found")


def get_lan_ip():
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8787
    lan_ip = get_lan_ip()
    print("=" * 60)
    print("  JG OS YouTube Local Relay Server")
    print(f"  Listening : http://0.0.0.0:{port}")
    print(f"  Put this in WinApps/webbrowser/yt_relay.cfg:")
    print(f"      http://{lan_ip}:{port}")
    print(f"  Cache dir : {CACHE_DIR}")
    print("=" * 60)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", port), RelayHandler)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[RELAY] Stopped.")


if __name__ == "__main__":
    main()
