"""WebDAV 同步的集成测试（ime-303）：两个真的 SuzuServer 各用一个用户目录，经本机的 WebDAV 互相同步。

用法：python offline_sync_test.py <测试目录> <工作目录>
测试目录里要有 SuzuServer.exe、rime_llm.dll，以及 settings\\ 下用 -p:SuzuEnableTestCli=true 发布的设置程序和 SuzuControl.dll。
只连 127.0.0.1，不碰真实的用户目录和凭据管理器。
"""
import base64, ctypes, http.server, json, os, pathlib, shutil, subprocess, sys, threading, urllib.parse, uuid
from xml.sax.saxutils import escape

stage, work = (pathlib.Path(p).resolve() for p in sys.argv[1:3])
if work.exists():
    shutil.rmtree(work)
LOGIN = "Basic " + base64.b64encode(b"alice:pw").decode()
SCHEMA = """schema: {schema_id: rime_ice, name: 测试, version: '1.0'}
switches:
  - {name: ascii_mode, reset: 0}
menu: {page_size: 5}
engine:
  processors: [speller, selector, navigator, express_editor]
  segmentors: [abc_segmentor]
  translators: [script_translator]
speller: {alphabet: zyxwvutsrqponmlkjihgfedcba}
translator: {dictionary: rime_ice, enable_user_dict: true}
"""


class Dav(http.server.BaseHTTPRequestHandler):
    """内存里的 WebDAV 目录。mode 用来扮演断网和空间不足。"""
    files, dirs, puts, mode, version = {}, {"/dav/"}, 0, "", 0

    def log_message(self, *_):
        pass

    def reply(self, status, body=b"", **headers):
        self.send_response(status)
        for k, v in headers.items():
            self.send_header(k.replace("_", "-"), v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def act(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        path = urllib.parse.unquote(self.path)
        parent = path.rstrip("/").rsplit("/", 1)[0] + "/"
        assert path.startswith("/dav/Suzu/"), "越出同步目录：" + path
        if Dav.mode == "down":
            self.connection.close()
            return
        if self.headers.get("Authorization") != LOGIN:
            return self.reply(401, WWW_Authenticate='Basic realm="test"')
        if self.command == "MKCOL":
            Dav.dirs.add(path)
            return self.reply(201)
        if self.command == "PROPFIND":
            if path not in Dav.dirs:
                return self.reply(404)
            item = "<D:response><D:href>%s</D:href><D:propstat><D:prop>%s</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            x = item % (escape(self.path), "<D:resourcetype><D:collection/></D:resourcetype>")
            for name, (_, version) in Dav.files.items():
                x += item % (escape(urllib.parse.quote(name)), '<D:resourcetype/><D:getetag>"%d"</D:getetag>' % version)
            return self.reply(207, ('<?xml version="1.0"?><D:multistatus xmlns:D="DAV:">%s</D:multistatus>' % x).encode(), Content_Type="application/xml")
        if self.command == "PUT":
            if Dav.mode == "full":
                return self.reply(507)
            if parent not in Dav.dirs:
                return self.reply(409)
            Dav.puts += 1
            Dav.version += 1
            Dav.files[path] = (body, Dav.version)
            return self.reply(201)
        if self.command == "GET":
            return self.reply(200, Dav.files[path][0]) if path in Dav.files else self.reply(404)
        if self.command == "DELETE":
            return self.reply(204 if Dav.files.pop(path, None) else 404)
        self.reply(405)

    do_GET = do_PUT = do_DELETE = do_PROPFIND = do_MKCOL = act

    def handle(self):
        try:
            super().handle()
        except (ConnectionError, ValueError, OSError):
            pass


kernel = ctypes.WinDLL("kernel32", use_last_error=True)
kernel.CreateEventW.restype = ctypes.c_void_p
kernel.CreateEventW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_wchar_p]
kernel.SetEvent.argtypes = [ctypes.c_void_p]
kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]


class Device:
    def __init__(self, name, shared):
        self.name, self.root = name, work / name
        self.user, self.shared = self.root / "rime", shared
        self.user.mkdir(parents=True)
        self.start()

    def start(self):
        tag = uuid.uuid4().hex[:8]
        self.pipe = r"\\.\pipe\Suzu.Test.%s.Ctl" % tag
        ready, self.stopping = (kernel.CreateEventW(None, 1, 0, r"Local\Suzu%s.%s" % (n, tag)) for n in ("Ready", "Stop"))
        self.log = open(work / (self.name + ".log"), "ab")
        self.process = subprocess.Popen(
            [stage / "SuzuServer.exe", "--pipe-name", r"\\.\pipe\Suzu.Test.%s.In" % tag, "--control-pipe-name", self.pipe, "--mutex-name", r"Local\SuzuTestMutex." + tag,
             "--data-dir", self.root, "--shared-data-dir", self.shared, "--core-dir", stage,
             "--ready-event", r"Local\SuzuReady." + tag, "--stop-event", r"Local\SuzuStop." + tag], stderr=self.log, stdout=self.log)
        check(kernel.WaitForSingleObject(ready, 15000) == 0, self.name + " 没有启动")

    def stop(self):
        kernel.SetEvent(self.stopping)
        check(self.process.wait(10) == 0, self.name + " 没有正常退出")

    def ask(self, *args, password="pw", wait=True):
        p = subprocess.Popen([stage / "settings" / "SuzuSettings.exe", "--offline-test", self.pipe, self.user, *args], stdout=subprocess.PIPE,
                             env={**os.environ, "SUZU_TEST_DAV_PASSWORD": password})
        if not wait:
            return p
        out = p.communicate(timeout=60)[0].decode("utf-8", "replace")
        return json.loads(out)

    def sync(self):
        r = self.ask("sync")
        check(r and r["ok"], f"{self.name} 同步：{r}")

    @property
    def mapping(self):
        path = self.user / "emoji_custom.txt"
        return path.read_text("utf-8") if path.exists() else ""

    def map(self, key, word):
        (self.user / "emoji_custom.txt").write_text(self.mapping.rstrip("\n") + f"\n{key}\t{word}\n", "utf-8", newline="\n")


checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("没有通过：" + what)


def main():
    shared = work / "shared"
    shared.mkdir(parents=True)
    for name, text in {"default.yaml": "config_version: '1.0'\nschema_list:\n  - schema: rime_ice\nmenu: {page_size: 5}\n", "rime_ice.schema.yaml": SCHEMA,
                       "rime_ice.dict.yaml": "---\nname: rime_ice\nversion: '1.0'\nsort: by_weight\n...\n行\txing\t300\n星\txing\t100\n"}.items():
        (shared / name).write_text(text, "utf-8", newline="\n")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Dav)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}/dav/"
    devices = []
    try:
        a, b = (devices.append(Device(n, shared)) or devices[-1] for n in ("a 甲", "b"))
        check(a.ask("create", url, password="bad")["Problem"] == "账号或密码不对" and not a.ask("state")["joined"], "密码不对时不开启")
        a.map("ceshi", "甲的映射")
        r = a.ask("create", url)
        check(r["Problem"] is None and not r["Found"], f"新建：{r}")
        a.sync()
        state = a.ask("state")
        check(state["state"] == "ok" and len(Dav.files) == 1, f"上传本机的内容：{state}")
        check("nearby_on" not in os.listdir(a.user / "suzu_sync") and b"bluetooth" not in (work / "a 甲.log").read_bytes(), "没有动蓝牙同步的开关")

        check(b.ask("create", url)["Found"], "目录里已有同步时先问")
        invite, code = a.ask("invite"), a.ask("code")
        check("pw" not in invite and code not in invite.split()[0], "加入信息不含密码")
        check(b.ask("join", url, "A" * 25)["Problem"] is not None and not b.ask("state")["joined"], "同步码抄错")
        b.map("yide", "乙的映射")
        check(b.ask("join", url, "请加入：\n" + invite)["Problem"] is None, "加入")
        b.sync()
        a.sync()
        check(all("甲的映射" in d.mapping and "乙的映射" in d.mapping for d in (a, b)), f"两边都有对方的内容：{a.mapping!r} {b.mapping!r}")
        check(len(a.ask("state")["devices"]) == 2, "设备列表里有两台")
        before = Dav.puts
        for d in (a, b):
            d.sync()
        check(Dav.puts == before, "没有新内容时不再上传")
        check(all("映射".encode() not in f[0] and code.encode() not in f[0] for f in Dav.files.values()), "服务器上没有明文")

        # 断网、空间不足、密码错误：本机内容不变，原因正确
        a.map("sanhao", "第三条")
        kept = a.mapping
        for mode, password, failure in (("down", "pw", "network"), ("full", "pw", "full"), ("", "bad", "auth")):
            Dav.mode = mode
            r = a.ask("sync", password=password)
            check(r["failure"] == failure and a.mapping == kept, f"{failure}：{r}")
        Dav.mode = ""
        check(a.ask("background") == "Skipped", "密码错误后自动同步停下")
        a.sync()
        check(a.ask("background") == "Done", "手动同步成功后恢复自动同步")
        b.sync()
        check("第三条" in b.mapping, "恢复后内容到了另一台")

        # 服务重启后接着用
        b.stop()
        b.start()
        check(b.ask("state")["joined"], "重启后还在同步里")
        b.sync()

        # 换同步码：另一台停下，重新加入后恢复
        check(a.ask("rotate")["ok"] and a.ask("code") != code, "更换同步码")
        check(b.ask("sync")["moved"] and b.ask("state")["state"] == "moved" and b.ask("background") == "Skipped", "另一台停下")
        check(b.ask("join", url, a.ask("invite"))["Problem"] is None, "重新加入")
        b.sync()
        a.sync()
        check(a.ask("state")["old_spaces"] == 1 and a.ask("clean", "force")["ok"] and a.ask("state")["old_spaces"] == 0, "清理旧文件")
        slot = next(d["slot"] for d in a.ask("state")["devices"] if not d["self"])
        check(a.ask("remove", slot, "force")["ok"] and len(a.ask("state")["devices"]) == 1, "清理旧设备")
        check(b.ask("leave") == "ok" and not b.ask("state")["joined"] and "甲的映射" in b.mapping, "停用后内容保留")
        for d in devices:
            d.stop()
        logs = b"".join(p.read_bytes() for p in work.rglob("*.log"))
        check(all(s.encode() not in logs for s in (code, "映射", "alice", "127.0.0.1")), "日志里没有同步码、词条、账号和地址")
        print(f"两台设备：{checks} 项通过")
    finally:
        for d in devices:
            if d.process.poll() is None:
                d.process.kill()


main()
