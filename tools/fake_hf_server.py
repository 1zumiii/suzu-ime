"""本机模拟 HuggingFace 下载服务，用来在仓库公开前、或不想走外网时测试模型下载。

按 pleroma.json（或 models.json 同结构）名录，把本地文件以 HF 的地址
  /{repo}/resolve/{revision}/{file}
提供出来，支持 Range（分段下载与断点续传都走它）。只提供名录里写到的文件，
地址拼错会 404，便于发现客户端的问题。启动时按名录核对每个文件的 SHA-256。

用法：
  python3 tools/fake_hf_server.py --catalog pleroma.json --files <放模型文件的目录> [--port 8765]

--files 目录里的文件按 HF 上的文件名放：模型文件名（file）、词表远端名（vocab_remote，
缺省为 file + ".vocab.txt"）。缺的文件只警告，客户端请求时 404。

客户端指向它（只在 Debug / 测试构建生效）：
  Windows 设置程序：环境变量 SUZU_DEV_MODEL_HOST=http://127.0.0.1:8765
  安卓：adb reverse tcp:8765 tcp:8765，Debug 构建把下载源换成 http://127.0.0.1:8765

运行中切换故障模式（另开终端 curl，或浏览器打开）：
  /_mode/normal   正常
  /_mode/slow     每 128 KB 停 0.2 秒（方便点“停止”）
  /_mode/stall    每个连接传 512 KB 后不再发数据也不断开（测卡住检测）
  /_mode/stall2m  同上，传 2 MB 后卡住（重连能补齐，应自动下完）
  /_mode/drop     每个连接传 2 MB 后断开（测断线续传）
  /_mode/corrupt  模型文件第 4096 字节取反（测哈希校验拒收）
  /_stats         已收到的下载请求（Range 起点）与发出的字节数
  /_reset         清零统计
"""
import argparse
import hashlib
import http.server
import json
import os
import re
import sys
import threading
import time

STATE = {"mode": "normal", "served": 0, "requests": []}
LOCK = threading.Lock()
ROUTES = {}   # url path -> (local path, is_model)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def load_routes(catalog_path, files_dir):
    with open(catalog_path, encoding="utf-8") as f:
        cat = json.load(f)
    models = cat.get("models", cat if isinstance(cat, list) else [])
    ok = True
    for m in models:
        repo, rev, file = m.get("repo"), m.get("revision"), m.get("file")
        if not (repo and rev and file):
            continue
        vocab = m.get("vocab_remote") or file + ".vocab.txt"
        for name, want, is_model in ((file, m.get("sha256"), True), (vocab, m.get("vocab_sha256"), False)):
            local = os.path.join(files_dir, name)
            url = f"/{repo}/resolve/{rev}/{name}"
            if not os.path.isfile(local):
                print(f"  缺文件  {name}（{m.get('id')}）：请求时返回 404")
                continue
            if want:
                got = sha256(local)
                if got != want:
                    print(f"  哈希不符 {name}：名录 {want[:12]}…，本地 {got[:12]}…（照样提供，客户端应拒收）")
                    ok = False
            ROUTES[url] = (local, is_model)
            print(f"  提供    {url}")
    return ok


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("[fake-hf] " + (fmt % args) + "\n")

    def _json(self, obj):
        body = json.dumps(obj, ensure_ascii=False, indent=1).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_HEAD(self):
        self.do_GET(head=True)

    def do_GET(self, head=False):
        if self.path.startswith("/_mode/"):
            STATE["mode"] = self.path[len("/_mode/"):]
            return self._json({"mode": STATE["mode"]})
        if self.path == "/_stats":
            with LOCK:
                return self._json({"mode": STATE["mode"], "served_bytes": STATE["served"], "requests": STATE["requests"]})
        if self.path == "/_reset":
            with LOCK:
                STATE["served"] = 0
                STATE["requests"] = []
            return self._json({"reset": True})

        route = ROUTES.get(self.path.split("?", 1)[0])
        if not route:
            self.send_error(404, "not in catalog")
            return
        path, is_model = route
        size = os.path.getsize(path)
        a, b = 0, size - 1
        m = re.match(r"bytes=(\d+)-(\d*)$", self.headers.get("Range", "").strip())
        if m:
            a = int(m.group(1))
            b = min(int(m.group(2)), size - 1) if m.group(2) else size - 1
            if a > b:
                self.send_response(416)
                self.send_header("Content-Range", f"bytes */{size}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {a}-{b}/{size}")
        else:
            self.send_response(200)
        self.send_header("Content-Length", str(b - a + 1))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Connection", "close")
        self.end_headers()
        if head:
            return
        with LOCK:
            STATE["requests"].append({"file": os.path.basename(path), "start": a, "end": b})
        mode = STATE["mode"]
        sent = 0
        try:
            with open(path, "rb") as f:
                f.seek(a)
                pos, left = a, b - a + 1
                while left > 0:
                    chunk = bytearray(f.read(min(128 * 1024, left)))
                    if is_model:
                        if mode in ("stall", "stall2m") and sent >= (512 << 10 if mode == "stall" else 2 << 20):
                            time.sleep(3600)
                        if mode == "drop" and sent >= 2 << 20:
                            return
                        if mode == "corrupt" and pos <= 4096 < pos + len(chunk):
                            chunk[4096 - pos] ^= 0xFF
                    self.wfile.write(chunk)
                    sent += len(chunk)
                    pos += len(chunk)
                    left -= len(chunk)
                    with LOCK:
                        STATE["served"] += len(chunk)
                    if is_model and mode == "slow":
                        time.sleep(0.2)
        except (ConnectionError, OSError):
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--catalog", required=True, help="pleroma.json 或同结构的名录")
    ap.add_argument("--files", required=True, help="按 HF 文件名放模型与词表的目录")
    ap.add_argument("--host", default="127.0.0.1", help="只建议监听本机（默认 127.0.0.1）")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--mode", default="normal")
    args = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    STATE["mode"] = args.mode
    print(f"名录 {args.catalog}，文件目录 {args.files}")
    load_routes(args.catalog, args.files)
    srv = http.server.ThreadingHTTPServer((args.host, args.port), Handler)
    srv.daemon_threads = True
    print(f"已在 http://{args.host}:{args.port} 提供，模式 {STATE['mode']}。Ctrl+C 结束。")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
