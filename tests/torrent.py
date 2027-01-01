"""Tests torrents with the built program, on this computer only: a tracker and someone who shares the
files both run here. Nothing reaches the internet.

Usage: python -I tests/torrent.py build/snifang.exe [words in the name of a test]
"""
import concurrent.futures
import contextlib
import ctypes
import hashlib
import http.server
import json
import os
import pathlib
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

WIN = os.name == "nt"
if not WIN:
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import linux_desktop
HIDDEN = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=subprocess.SW_HIDE) if WIN else None
OWN = "Snifang" if WIN else "snifang"
PIECE = 65536
ROOT = pathlib.Path(tempfile.mkdtemp(prefix="snifang-torrents-"))
HELPER = ROOT / "helper.exe"
PEERS, FILES, PROXIED = {}, {}, []
LOCK = threading.Lock()


def bencode(x):
    if isinstance(x, int):
        return b"i%de" % x
    if isinstance(x, str):
        x = x.encode()
    if isinstance(x, bytes):
        return b"%d:%s" % (len(x), x)
    if isinstance(x, list):
        return b"l" + b"".join(map(bencode, x)) + b"e"
    return b"d" + b"".join(bencode(k) + bencode(v) for k, v in sorted(x.items())) + b"e"


def content(seed, size):
    return random.Random(seed).randbytes(size)


class Server(http.server.BaseHTTPRequestHandler):
    """A tracker at /announce, and files at their names."""
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        path, _, query = self.path.partition("?")
        if path.startswith("http://"):  # asked as a proxy
            with LOCK:
                PROXIED.append(path)
            path = "/" + path.split("/", 3)[3]
        if path == "/announce":
            q = dict(part.split("=", 1) for part in query.split("&") if "=" in part)
            who = urllib.parse.unquote_to_bytes(q["info_hash"])
            port = int(q["port"])
            with LOCK:
                all_ = PEERS.setdefault(who, {})
                if q.get("event") == "stopped":
                    all_.pop(port, None)
                else:
                    all_[port] = time.time()
                found = [p for p in all_ if p != port]
            body = bencode({"interval": 2, "min interval": 1, "peers": b"".join(bytes([127, 0, 0, 1]) + struct.pack(">H", p) for p in found)})
        else:
            body = FILES.get(path)
        self.send_response(200 if body is not None else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.send_header("Content-Type", "application/x-bittorrent")
        self.end_headers()
        self.wfile.write(body or b"")


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
server.daemon_threads = True
server.handle_error = lambda *_: None  # programs that quit leave connections behind
threading.Thread(target=server.serve_forever, daemon=True).start()
BASE = f"http://127.0.0.1:{server.server_address[1]}"


class Torrent:
    """One torrent and its files. A plain `files` of bytes makes a torrent with a single file."""

    def __init__(self, name, files):
        self.name, self.files = name, files
        whole = files if isinstance(files, bytes) else b"".join(files.values())
        info = {"name": name, "piece length": PIECE, "pieces": b"".join(hashlib.sha1(whole[i:i + PIECE]).digest() for i in range(0, len(whole), PIECE))}
        if isinstance(files, bytes):
            info["length"] = len(files)
        else:
            info["files"] = [{"length": len(d), "path": p.split("/")} for p, d in files.items()]
        self.hash = hashlib.sha1(bencode(info)).digest()
        self.data = bencode({"announce": BASE + "/announce", "info": info})
        self.magnet = f"magnet:?xt=urn:btih:{self.hash.hex()}&dn={urllib.parse.quote(name)}&tr={urllib.parse.quote(BASE + '/announce', safe='')}"
        self.file = ROOT / f"{self.hash.hex()}.torrent"
        self.file.write_bytes(self.data)

    def put(self, folder):
        for path, data in ({self.name: self.files} if isinstance(self.files, bytes) else {f"{self.name}/{p}": d for p, d in self.files.items()}).items():
            (folder / path).parent.mkdir(parents=True, exist_ok=True)
            (folder / path).write_bytes(data)

    @property
    def asked(self):
        return self.hash in PEERS


class Helper:
    """The torrent program by itself."""

    def __init__(self, state, **settings):
        state.mkdir(parents=True, exist_ok=True)
        self.p = subprocess.Popen([HELPER, urllib.parse.quote(str(state))], stdin=subprocess.PIPE, stdout=subprocess.PIPE, startupinfo=HIDDEN)
        self.heard = []
        threading.Thread(target=self.listen, daemon=True).start()
        self.say("set", *(str(x) for kv in {"local": 1, "peers": 50, "pex": 1, **settings}.items() for x in kv))

    def listen(self):
        for line in self.p.stdout:
            self.heard.append(json.loads(line))

    def say(self, *words):
        self.p.stdin.write((" ".join(urllib.parse.quote(str(w), safe="") for w in words) + "\n").encode())
        self.p.stdin.flush()

    def last(self, event):
        return next((h for h in reversed(self.heard) if h["e"] == event), None)

    def close(self):
        if self.p.poll() is None:
            self.p.stdin.close()
            self.p.wait(20)


@contextlib.contextmanager
def sharing(torrent, **settings):
    """Someone who has all of it."""
    home = pathlib.Path(tempfile.mkdtemp(prefix="seed-", dir=ROOT))
    torrent.put(home / "have")
    h = Helper(home / "state", **settings)
    try:
        h.say("add", 1, home / "have", 0, 0, torrent.file)
        wait_for(lambda: h.last("done"), "the one who shares to be ready")
        yield h
    finally:
        h.close()


def wait_for(check, what, seconds=40):
    end = time.time() + seconds
    while not (got := check()):
        assert time.time() < end, f"timed out: {what}"
        time.sleep(0.05)
    return got


def same(folder, torrent, only=None):
    for path, data in ({"": torrent.files} if isinstance(torrent.files, bytes) else torrent.files).items():
        f = folder / torrent.name / path if path else folder / torrent.name
        if only is not None and path not in only:
            assert not f.exists(), f"{path} was not wanted"
            continue
        assert f.read_bytes() == data, f"{path or torrent.name} differs"
        if not WIN:
            assert not f.stat().st_mode & 0o111, "a download can be run"
            continue
        assert b"ZoneId=3" in pathlib.Path(str(f) + ":Zone.Identifier").read_bytes(), "not marked as from the internet"


class App:
    """The program with its own settings and folders."""

    def __init__(self, name, **settings):
        self.home = ROOT / name
        self.data = self.home / OWN
        self.data.mkdir(parents=True, exist_ok=True)
        self.folder = self.home / "Downloads" / "Snifang"
        self.env = {**(os.environ if WIN else linux_desktop.environment(self.home)), "LOCALAPPDATA": str(self.home), "USERPROFILE": str(self.home), "SNIFANG_TEST": "1"}
        if not (self.data / "settings.json").exists():
            (self.data / "settings.json").write_text(json.dumps({"welcomed": True, "torrent_ok": True, "torrent_ask": False, "ytdlp_auto": False, "updates": False, **({} if WIN else {"closing": "Quit"}), **settings}))
        self.start()

    def start(self, *args):
        self.p = subprocess.Popen([EXE, *args], env=self.env, startupinfo=HIDDEN)
        wait_for(lambda: (self.data / ".window.lock.lock").exists(), "window start")
        time.sleep(0.4)
        assert self.p.poll() is None, "the window closed"

    def open(self, what):
        """As Windows does for a link or file that opens with Snifang."""
        assert subprocess.run([EXE, str(what)], env=self.env, startupinfo=HIDDEN, timeout=30).returncode == 0

    def send(self, url):
        raw = json.dumps({"url": url, "headers": [], "media": False, "name": ""}).encode()
        p = subprocess.run([EXE, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=self.env, timeout=30)
        assert json.loads(p.stdout[4:])["ok"], p.stdout

    def jobs(self):
        try:
            return json.loads((self.data / "downloads.json").read_text("utf-8"))
        except (OSError, ValueError):
            return []

    def done(self, n=1):
        return wait_for(lambda: len([j for j in self.jobs() if j["state"] == "Done"]) == n and self.jobs(), "the download to finish")

    def helpers(self):
        if not WIN:
            return linux_desktop.children(self.p.pid, "snifang-torrent")
        out = subprocess.run(["wmic", "process", "where", f"ParentProcessId={self.p.pid}", "get", "ProcessId,Name"], capture_output=True, text=True).stdout if shutil.which("wmic") else \
            subprocess.run(["powershell", "-NoProfile", "-Command", f"Get-CimInstance Win32_Process -Filter 'ParentProcessId={self.p.pid}' | % {{ \"$($_.Name) $($_.ProcessId)\" }}"], capture_output=True, text=True).stdout
        return [int(w) for line in out.splitlines() if "snifang-torrent" in line for w in line.split() if w.isdigit()]

    def window(self, title):
        if not WIN:
            return next((w for t, w, _ in linux_desktop.windows_of(self.p.pid) if t.startswith(title)), None)
        user = ctypes.windll.user32
        found = []

        @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
        def each(w, _):
            pid, text = ctypes.c_ulong(), ctypes.create_unicode_buffer(200)
            user.GetWindowThreadProcessId(ctypes.c_void_p(w), ctypes.byref(pid))
            user.GetWindowTextW(ctypes.c_void_p(w), text, 200)
            if pid.value == self.p.pid and text.value.startswith(title):
                found.append(w)
            return True
        user.EnumWindows(each, None)
        return found[0] if found else None

    def click(self, title, wide, *places):
        """Clicks in a window that is off the screen, in sizes of a window that is `wide` points wide."""
        w = wait_for(lambda: self.window(title), f"the window {title}")
        if not WIN:
            time.sleep(1)
            for x, y in places:
                # The desktop's title bar takes the place of ours, which is 36 high.
                linux_desktop.click(self.p.pid, w, x, y - 36)
                time.sleep(0.5)
            return
        user = ctypes.windll.user32
        w = ctypes.c_void_p(w)
        user.SetWindowPos(w, None, -6000, 0, 0, 0, 0x1 | 0x4 | 0x10)
        user.ShowWindow(w, 4)
        time.sleep(1)
        box = (ctypes.c_long * 4)()
        user.GetClientRect(w, box)
        for x, y in places:
            at = round(y * box[2] / wide) << 16 | round(x * box[2] / wide)
            for message, button in ((0x200, 0), (0x201, 1), (0x202, 0)):
                user.PostMessageW(w, message, button, at)
                time.sleep(0.1)
            time.sleep(0.5)

    def quit(self):
        """Quits as the tray menu does, or on Linux as the window's own button."""
        if not WIN:
            linux_desktop.close(self.p.pid, wait_for(lambda: self.window("Snifang"), "the window"))
            self.p.wait(25)
            return
        ctypes.windll.user32.PostMessageW(ctypes.c_void_p(wait_for(lambda: self.tray(), "tray icon")), 0x8003, 0, 0)
        self.p.wait(25)

    def tray(self):
        user = ctypes.windll.user32
        w = None
        while w := user.FindWindowExW(None, ctypes.c_void_p(w), "SnifangTray", None):
            pid = ctypes.c_ulong()
            user.GetWindowThreadProcessId(ctypes.c_void_p(w), ctypes.byref(pid))
            if pid.value == self.p.pid:
                return w
        return None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()


if WIN:
    ctypes.windll.user32.FindWindowExW.restype = ctypes.c_void_p


def album(seed, size=900_000):
    return {"one.mp3": content(seed, size), "two.mp3": content(seed + 1, size // 2), "extra/cover.jpg": content(seed + 2, 70_000)}


def from_file():
    t = Torrent("Album é", album(1))
    with sharing(t), App("from-file") as a:
        a.open(t.file)
        job = a.done()[0]
        assert not a.window("Snifang: choose files"), "it asked although that is turned off"
        same(a.folder, t)
        assert job["url"].startswith("magnet:?") and job["path"].endswith("Album é"), job
        assert [f.name for f in a.folder.iterdir()] == ["Album é"], "something was left behind"
        wait_for(lambda: not [f for f in (a.data / "torrents").iterdir() if f.name != "network.dat"], "the helper's own files to go")
        wait_for(lambda: not a.helpers(), "the helper to stop when there is nothing to do")


def from_magnet():
    t = Torrent("single.iso", content(10, 1_500_000))
    with sharing(t), App("from-magnet", sort=True) as a:
        a.send(t.magnet)
        a.done()
        same(a.folder / "Archives", t)


def from_web():
    t = Torrent("from-web", album(20))
    FILES["/files/x.torrent"] = t.data
    with sharing(t), App("from-web") as a:
        a.send(BASE + "/files/x.torrent")
        wait_for(lambda: (a.folder / "from-web").exists() and a.done(), "torrent from a downloaded file")
        same(a.folder, t)
        assert not (a.folder / "x.torrent").exists() and len(a.jobs()) == 1


def kept_as_file():
    t = Torrent("kept", album(30))
    FILES["/files/kept.torrent"] = t.data
    with App("kept", torrent_files=False) as a:
        a.send(BASE + "/files/kept.torrent")
        a.done()
        assert (a.folder / "kept.torrent").read_bytes() == t.data and not t.asked


def tells_first():
    t = Torrent("first.bin", content(40, 400_000))
    with sharing(t) as seed, App("first", torrent_ok=False) as a:
        a.open(t.magnet)
        time.sleep(3)
        assert not a.helpers() and not seed.last("tick")["peers"], "it connected before asking"
        a.click("Snifang", 980, (671, 457))
        a.done()
        same(a.folder, t)
        assert json.loads((a.data / "settings.json").read_text())["torrent_ok"]


def chooses():
    t = Torrent("choose", album(50))
    with sharing(t), App("choose", torrent_ask=True) as a:
        a.open(t.magnet)
        # The rows are the files in order. The second one is turned off, then it starts.
        a.click("Snifang: choose files", 620, (200, 165), (545, 535))
        a.done()
        same(a.folder, t, ["one.mp3", "extra/cover.jpg"])


def one_file_asks_nothing():
    t = Torrent("alone.bin", content(60, 300_000))
    with sharing(t), App("alone", torrent_ask=True) as a:
        a.open(t.magnet)
        a.done()
        same(a.folder, t)


def goes_on(how):
    t = Torrent(f"resume-{how}", {"big.bin": content(how, 6_000_000), "small.bin": content(how + "s", 5000)})
    with sharing(t, up={"quit": 1500, "crash": 800, "helper": 250}[how]) as seed, App(f"resume-{how}") as a:
        a.open(t.file)
        part = lambda: seed.last("tick")["sent"] > (500_000 if how == "helper" else 2_500_000)
        wait_for(part, "some of it")
        if how == "quit":
            a.quit()
        elif how == "crash":
            time.sleep(1)
            a.p.kill()
            a.p.wait()
        else:
            # It notes its progress at the start and then every 15 seconds. This is right after the second time.
            noted = a.data / "torrents" / "1.resume"
            first = wait_for(lambda: noted.exists() and noted.stat().st_mtime_ns, "the first note")
            wait_for(lambda: noted.stat().st_mtime_ns != first, "the second note", 40)
            os.kill(wait_for(a.helpers, "the helper")[0], 9)
        before = seed.last("tick")["sent"]
        assert before < 5_500_000, "too late to tell"
        if how != "helper":
            time.sleep(1.5)
            a.start()
        a.done()
        same(a.folder, t)
        again = seed.last("tick")["sent"] - 6_005_000
        # After a crash, what came since the last note is fetched again. That is next to nothing for the
        # helper, and can be all of it for the app, which is stopped before the second note.
        most = {"quit": 400_000, "crash": 6_100_000, "helper": 1_000_000}[how]
        assert again < most, f"{again} bytes came twice"


def taken_name():
    t = Torrent("same.bin", content(70, 200_000))
    with sharing(t), App("same") as a:
        a.folder.mkdir(parents=True)
        (a.folder / "same.bin").write_text("mine")
        a.open(t.file)
        a.done()
        assert (a.folder / "same.bin").read_text() == "mine"
        assert (a.folder / "same (1).bin").read_bytes() == t.files


def gives_back():
    t = Torrent("giving.bin", content(80, 1_000_000))
    with App("giving", share="Once") as a:
        with sharing(t):
            a.open(t.file)
            assert a.done()[0]["sharing"]
        # Only the app has it now.
        h = Helper(ROOT / "giving-friend")
        h.say("add", 1, ROOT / "giving-friend-files", 0, 0, t.file)
        wait_for(lambda: h.last("done"), "a friend to get it from the app")
        assert (ROOT / "giving-friend-files" / "giving.bin").read_bytes() == t.files
        h.close()
        wait_for(lambda: not a.jobs()[0]["sharing"], "sharing to end at 1x")
        wait_for(lambda: not a.helpers(), "the helper to stop")
        same(a.folder, t)


def removed():
    t = Torrent("removed", {"big.bin": content(90, 8_000_000), "b": b"x"})
    with sharing(t, up=300), App("removed") as a:
        a.open(t.file)
        wait_for(lambda: list(a.folder.glob(".snifang-*/**/big.bin")), "the first part")
        a.click("Snifang", 980, (925, 194), (620, 412))
        wait_for(lambda: not a.jobs() and not list(a.folder.iterdir()), "everything to be gone")
        wait_for(lambda: not [f for f in (a.data / "torrents").iterdir() if f.name != "network.dat"], "the helper's own files to go")


def dead_proxy():
    t = Torrent("dead", album(100))
    with sharing(t) as seed, App("dead", proxy="Socks", proxy_host="127.0.0.1", proxy_port=9) as a:
        PEERS[t.hash] = {p: 0 for p in PEERS[t.hash]}
        a.open(t.file)
        wait_for(a.helpers, "the helper")
        time.sleep(6)
        assert len(PEERS[t.hash]) == 1 and not seed.last("tick")["peers"], "it went around the proxy"


def through_proxy():
    t = Torrent("proxied", album(110))
    with App("proxied", proxy="Http", proxy_host="127.0.0.1", proxy_port=server.server_address[1]) as a:
        a.open(t.file)
        wait_for(lambda: any("/announce" in p for p in PROXIED), "the tracker to be asked through the proxy")


def no_adapter():
    t = Torrent("adapter", album(120))
    with sharing(t) as seed, App("adapter", adapter="No such VPN") as a:
        a.open(t.file)
        wait_for(a.helpers, "the helper")
        time.sleep(5)
        assert len(PEERS[t.hash]) == 1 and not seed.last("tick")["peers"], "it connected without the adapter"


def sockets(pid):
    if not WIN:
        return [line for line in subprocess.run(["ss", "-tunaHp"], capture_output=True, text=True).stdout.splitlines() if f"pid={pid}," in line]
    lines = subprocess.run(["netstat", "-ano"], capture_output=True, text=True, creationflags=0x08000000).stdout.splitlines()
    found = [line.split() for line in lines if line.split()[-1:] == [str(pid)] and "TIME_WAIT" not in line]
    # It wakes itself up through a connection from itself to itself, which never leaves the computer.
    return [f for f in found if not any(f[1:3] == [o[2], o[1]] for o in found)]


def nothing_open():
    """Without its adapter the program opens no port and sends nothing, and closes what was open."""
    t = Torrent("closed", album(125))
    everything = {"dht": 1, "lsd": 1, "upnp": 1}
    h = Helper(ROOT / "closed-state", local=0, adapter="No such VPN", **everything)
    late = Helper(ROOT / "late-state")
    try:
        h.say("add", 1, ROOT / "closed-files", 0, 0, t.file)
        wait_for(lambda: h.last("network"), "the adapter to be missed")
        wait_for(lambda: sockets(late.p.pid), "the other one to open its port")
        late.say("set", "local", 1, "peers", 50, "adapter", "No such VPN")
        wait_for(lambda: late.last("network"), "the adapter to be missed later")
        wait_for(lambda: not sockets(late.p.pid), "the port to be closed", 10)
        for _ in range(5):
            time.sleep(1)
            assert not sockets(h.p.pid) and not sockets(late.p.pid), sockets(h.p.pid) + sockets(late.p.pid)
        assert not t.asked, "the tracker was asked"
    finally:
        h.close()
        late.close()


def hostile():
    evil = Torrent("evil", {"ok.bin": content(130, 100_000)})
    info = {"name": "..\\..\\up", "piece length": PIECE, "pieces": b"".join(hashlib.sha1(content(131, 100_000)[i:i + PIECE]).digest() for i in range(0, 100_000, PIECE)),
            "files": [{"length": 60_000, "path": ["..", "..", "..", "out.bin"]}, {"length": 40_000, "path": ["C:", "x\\..\\..\\y.bin"]}]}
    evil.hash = hashlib.sha1(bencode(info)).digest()
    evil.file.write_bytes(bencode({"announce": BASE + "/announce", "info": info}))
    data = content(131, 100_000)
    home = ROOT / "evil-seed"
    h = Helper(home / "state")
    h.say("add", 1, home / "deep" / "er" / "have", 0, 0, evil.file)
    # Where the library puts such names is what it also reads, so the files can be put there.
    names = wait_for(lambda: h.last("files"), "the names")["files"]
    h.say("stop", 1)
    wait_for(lambda: h.last("gone"), "the stop")
    at = 0
    for f in names:
        p = home / "deep" / "er" / "have" / f["path"]
        assert home / "deep" / "er" / "have" in p.resolve().parents, f"{f['path']} leaves its folder"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data[at:at + f["size"]])
        at += f["size"]
    for f in (home / "state").glob("1.*"):
        f.unlink()
    h.heard.clear()
    h.say("add", 1, home / "deep" / "er" / "have", 0, 0, evil.file)
    wait_for(lambda: h.last("done"), "the one who shares")
    with App("evil") as a:
        a.open(evil.file)
        path = pathlib.Path(a.done()[0]["path"])
        assert path.parent == a.folder, path
        assert sum(f.stat().st_size for f in path.rglob("*") if f.is_file()) == 100_000
        assert {p.name for p in a.home.iterdir()} <= {OWN, "Downloads", "appdata", ".config", ".cache"}
    h.close()


def broken():
    with App("broken") as a:
        bad = ROOT / "bad.torrent"
        bad.write_bytes(b"d4:infod6:lengthi-5eee" + b"x" * 50)
        a.open(bad)
        job = wait_for(lambda: [j for j in a.jobs() if j["state"] == "Failed"], "a clear failure")[0]
        assert "not a torrent" in job["error"], job["error"]


def twice():
    t = Torrent("twice", {"big.bin": content(140, 3_000_000), "b": b"x"})
    with sharing(t, up=800), App("twice") as a:
        a.open(t.file)
        time.sleep(1)
        a.open(t.magnet)
        job = wait_for(lambda: [j for j in a.jobs() if j["state"] == "Failed"], "the second one to be refused")[0]
        assert "already" in job["error"], job["error"]
        wait_for(lambda: [j for j in a.jobs() if j["state"] == "Done"], "the first one")
        same(a.folder, t)


def many():
    all_ = [Torrent(f"many-{i}", {"a": content(150 + i, 500_000), "b": b"%d" % i}) for i in range(6)]
    with contextlib.ExitStack() as stack:
        for t in all_:
            stack.enter_context(sharing(t))
        a = stack.enter_context(App("many", torrents_at_once=2))
        for t in all_:
            a.open(t.file)
        a.done(6)
        for t in all_:
            same(a.folder, t)
        assert len(a.helpers()) <= 1


TESTS = {
    "a .torrent file opened with Snifang": from_file,
    "a magnet link, sorted": from_magnet,
    "a .torrent file downloaded in the browser": from_web,
    "a .torrent file kept as a file": kept_as_file,
    "tells about uploading before the first": tells_first,
    "only the chosen files": chooses,
    "one file asks nothing": one_file_asks_nothing,
    "goes on after quitting": lambda: goes_on("quit"),
    "goes on after a crash": lambda: goes_on("crash"),
    "goes on after the helper crashed": lambda: goes_on("helper"),
    "existing file kept": taken_name,
    "gives back as much as it got": gives_back,
    "removed without a trace": removed,
    "a dead proxy is never bypassed": dead_proxy,
    "the tracker is asked through the proxy": through_proxy,
    "nothing without the chosen adapter": no_adapter,
    "no port is open without the adapter": nothing_open,
    "hostile names stay in the folder": hostile,
    "a broken file fails cleanly": broken,
    "the same torrent twice": twice,
    "six torrents, two at a time": many,
}


def main():
    tests = {k: v for k, v in TESTS.items() if all(word in k for word in sys.argv[2:])}
    program = pathlib.Path(EXE).read_bytes()
    helper = pathlib.Path(__file__).resolve().parent.parent / "build" / "torrent" / ("snifang-torrent.exe" if WIN else "snifang-torrent")
    if helper.read_bytes() not in program:
        sys.exit(f"{EXE} does not carry {helper}. Delete .blood and build it again")
    shutil.copy(helper, HELPER)
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        for name, job in [(name, pool.submit(fn)) for name, fn in tests.items()]:
            try:
                job.result()
                print(f"PASS {name}", flush=True)
            except Exception as e:  # report every failing test, not just the first
                bad += 1
                print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
    if not WIN:
        linux_desktop.stop()
    print(f"{len(tests) - bad}/{len(tests)} passed" + (f"; files in {ROOT}" if bad else ""))
    if not bad:
        shutil.rmtree(ROOT, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    EXE = str(pathlib.Path(sys.argv[1]).resolve())
    sys.exit(main())
