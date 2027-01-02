"""End-to-end tests: runs the built program against a deliberately hostile local server.

Usage: python -I tests/e2e.py build/dm.exe [words in the name of a test]
"""
import base64
import concurrent.futures
import contextlib
import ctypes
import hashlib
import http.server
import json
import os
import pathlib
import random
import re
import select
import shutil
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
import io

WIN = os.name == "nt"
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ed25519
if WIN:
    import winreg
else:
    import linux_desktop
# The names that differ: of programs, of the app in a release, and of its folder.
EXE = ".exe" if WIN else ""
RELEASED = "snifang.exe" if WIN else "snifang-linux-x64"
OWN = "Snifang" if WIN else "snifang"
YTDLP = "yt-dlp.exe" if WIN else "yt-dlp_linux"
DENO = "deno-x86_64-pc-windows-msvc.zip" if WIN else "deno-x86_64-unknown-linux-gnu.zip"
FFMPEG = ["ffmpeg-essentials_build.7z", "ffmpeg-essentials_build.zip"] if WIN else ["ffmpeg-master-latest-linux64-gpl.tar.xz"]

# Test windows must not pop up on the desktop of whoever runs this.
HIDDEN = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=subprocess.SW_HIDE) if WIN else None
DATA = random.Random(7).randbytes(24 * 1024 * 1024 + 123)
MANY = DATA * 4
LOCK = threading.Lock()
HITS = {}
SEEN = {}
AGENTS = {}
SENT = {}
BUSY = {}
PEAK = {}


def home_env(home):
    """Variables that give the app a home of its own. Both systems also get LOCALAPPDATA, where the tests look."""
    return {**(os.environ if WIN else linux_desktop.environment(home)), "LOCALAPPDATA": str(home), "USERPROFILE": str(home)}


def end(pid):
    """Ends a program by force, as Task Manager does."""
    if WIN:
        subprocess.run(["taskkill", "/F", "/PID", str(pid)], capture_output=True)
    else:
        linux_desktop.kill(pid)


@contextlib.contextmanager
def in_use(path):
    """Another program holds the file, so nobody else can read it."""
    if WIN:
        k = ctypes.windll.kernel32
        k.CreateFileW.restype = ctypes.c_void_p
        h = ctypes.c_void_p(k.CreateFileW(str(path), 0x80000000, 0, None, 3, 0, None))
        assert h.value != ctypes.c_void_p(-1).value, "could not hold the file"
        try:
            yield
        finally:
            k.CloseHandle(h)
    else:
        mode = path.stat().st_mode
        path.chmod(0)
        try:
            yield
        finally:
            path.chmod(mode)


def hit(path):
    with LOCK:
        HITS[path] = HITS.get(path, 0) + 1
        return HITS[path]


ZIP = io.BytesIO()
with zipfile.ZipFile(ZIP, "w") as z:
    z.writestr("inner/tool.exe", b"MZ hello")
ZIP = ZIP.getvalue()
PROXIED = []


class Proxy(socketserver.StreamRequestHandler):
    """Speaks SOCKS5 and HTTP on one port. Both need the login me / p:w'1."""

    def handle(self):
        first = self.rfile.read(1)
        if first == b"\x05":
            assert 2 in self.rfile.read(self.rfile.read(1)[0])
            self.wfile.write(b"\x05\x02")
            self.rfile.read(1)
            user = self.rfile.read(self.rfile.read(1)[0])
            word = self.rfile.read(self.rfile.read(1)[0])
            good = (user, word) == (b"me", b"p:w'1")
            self.wfile.write(b"\x01" + (b"\0" if good else b"\1"))
            if not good:
                return
            kind = self.rfile.read(4)[3]
            host = socket.inet_ntoa(self.rfile.read(4)) if kind == 1 else self.rfile.read(self.rfile.read(1)[0]).decode()
            port = int.from_bytes(self.rfile.read(2), "big")
            assert host == "files.invalid"
            up = socket.create_connection(("127.0.0.1", port))
            self.wfile.write(b"\x05\0\0\x01" + bytes(6))
            PROXIED.append("socks")
        else:
            head = first
            while not head.endswith(b"\r\n\r\n"):
                head += self.rfile.readline()
            want = b"Proxy-Authorization: Basic " + base64.b64encode(b"me:p:w'1")
            if want not in head:
                self.wfile.write(b"HTTP/1.1 407 No\r\nContent-Length: 0\r\n\r\n")
                return
            host, port = re.match(rb"GET http://([^:/]+):(\d+)/", head).groups()
            assert host == b"files.invalid"
            up = socket.create_connection(("127.0.0.1", int(port)))
            up.sendall(re.sub(rb"^GET http://[^/]+", b"GET ", head))
            PROXIED.append("http")
        with up, contextlib.suppress(OSError):
            while True:
                for s in select.select([self.connection, up], [], [])[0]:
                    data = s.recv(65536)
                    if not data:
                        return
                    (up if s is self.connection else self.connection).sendall(data)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, code, headers, body=b""):
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path
        n = hit(path)
        with LOCK:
            SEEN.setdefault(path, []).append(dict(self.headers))
            AGENTS.setdefault(path, []).append(self.headers.get_all("User-Agent"))
        if path.startswith("/redirect"):
            # A different host name, so this counts as leaving the site.
            return self.reply(302, {"Location": f"http://localhost:{self.server.server_port}/landed.bin"})
        if path.startswith("/loop"):
            return self.reply(302, {"Location": path})
        if path.startswith("/page"):
            return self.reply(200, {"Content-Type": "text/html; charset=utf-8"}, b"<h1>Are you human?</h1>")
        if path.startswith("/login"):
            if self.headers.get("Authorization") != "Basic " + base64.b64encode(b"jo:pw").decode():
                return self.reply(401, {}, b"no")
        if "/ytdlp/" in path:
            # A newer version each time the app starts. The last one is damaged.
            kind = path.split("/")[1]
            base = f"http://127.0.0.1:{self.server.server_port}/{kind}/ytdlp/"
            if kind != "tool":
                return self.reply(404, {}, b"")
            if not path.endswith("/latest"):
                return self.reply(200, {}, path.encode())
            n = min(n, 3)
            file = f"/{kind}/ytdlp/{n}/{YTDLP}"
            digest = hashlib.sha256(b"other" if n == 3 else file.encode()).hexdigest()
            return self.reply(200, {}, json.dumps({"tag_name": f"2026.0{n}.01", "assets": [{"name": YTDLP, "browser_download_url": f"{base}{n}/{YTDLP}", "digest": "sha256:" + digest}]}).encode())
        if "/deno/" in path or "/ffmpeg/" in path:
            # Real archives with a small program in them. The 7z is broken, so the zip has to do.
            _, kind, slug, rest = path.split("/", 3)
            if kind != "kits":
                return self.reply(404, {}, b"")
            if rest != "latest":
                return self.reply(200, {}, self.server.kits[rest])
            names = {"deno": [DENO], "ffmpeg": FFMPEG}[slug]
            tag = {"deno": "v2.0.1", "ffmpeg": "9.1"}[slug] if n == 1 else {"deno": "v2.1.0", "ffmpeg": "9.2"}[slug]
            base = f"http://127.0.0.1:{self.server.server_port}/kits/{slug}/"
            sums = {x: hashlib.sha256(b"other" if n > 1 and slug == "deno" else self.server.kits[x]).hexdigest() for x in names}
            return self.reply(200, {}, json.dumps({"tag_name": tag, "assets": [{"name": x, "browser_download_url": base + x, "digest": "sha256:" + sums[x]} for x in names]}).encode())
        if path.endswith("/feed"):
            # The new version is offered once, so the updated app does not update again.
            kind = path.split("/")[1]
            base = f"http://127.0.0.1:{self.server.server_port}/{kind}/"
            files = {RELEASED: b"damaged" if kind == "damaged" else self.server.program(kind), "snifang.xpi": b"new extension"}
            papers = {} if kind == "unsigned" else {"signed.txt": b""}
            assets = [{"name": k, "browser_download_url": base + k, "digest": "sha256:" + hashlib.sha256(v).hexdigest()} for k, v in (files | papers).items()]
            return self.reply(200 if n == 1 or kind in BAD else 404, {}, json.dumps({"tag_name": "v99.0.0", "assets": assets}).encode())
        if path.endswith("/" + RELEASED):
            return self.reply(200, {}, self.server.program(path.split("/")[1]))
        if path.endswith("/signed.txt"):
            kind = path.split("/")[1]
            files = {RELEASED: b"damaged" if kind == "damaged" else self.server.program(kind), "snifang.xpi": b"new extension"}
            return self.reply(200, {}, ed25519.paper("99.0.0", files, b"x" * 32 if kind == "forged" else ed25519.SEED))
        if path.endswith("/snifang.xpi"):
            return self.reply(200, {}, b"new extension")
        if path.startswith("/picture"):
            return self.reply(200, {"Content-Type": "image/jpeg"}, DATA[:5000])
        if path.startswith("/huge"):
            return self.reply(206, {"Content-Range": f"bytes 0-{10**14 - 1}/{10**14}"}, b"x")
        if path.startswith("/gauge/"):
            # 2 MB/s per connection, so 8 connections make 16 MB/s, which is 128 Mbps.
            size = int(path.split("=")[1])
            self.send_response(200)
            self.send_header("Content-Length", str(size))
            self.end_headers()
            start = time.monotonic()  # the other clock jumps by seconds in WSL
            for i in range(0, size, 50_000):
                self.wfile.write(DATA[:50_000])
                time.sleep(max(0, start + (i + 50_000) / 2_000_000 - time.monotonic()))
            return
        if path.startswith("/refused"):
            # The address is looked up first and then refused once, as YouTube sometimes does.
            if path == "/refused-always.mp4" and n > 1 and n % 2 == 0 or n == 2:
                return self.reply(403, {}, b"no")
            return self.reply(200, {"Content-Type": "video/mp4"}, DATA[:300_000])
        if path.startswith("/tools.zip"):
            return self.reply(200, {"Content-Type": "application/zip"}, ZIP)
        if path.startswith("/missing"):
            return self.reply(404, {}, b"no")
        if path.startswith("/empty"):
            return self.reply(200, {"ETag": '"e"'})
        # A link that works once, and a host that allows one connection at a time.
        if path.startswith("/once") and n > 1:
            return self.reply(403, {}, b"used")
        if path.startswith("/strict"):
            with LOCK:
                BUSY[path] = BUSY.get(path, 0) + 1
                crowded = BUSY[path] > 1
            try:
                return self.reply(429, {}, b"one at a time") if crowded else self.file(path, n)
            finally:
                with LOCK:
                    BUSY[path] -= 1
        if path.startswith("/mirror.bin"):
            # Each request is sent to another server, and each server has a tag of its own.
            return self.reply(302, {"Location": f"/mirror {n % 2}/m.bin"})
        if path.startswith("/expires.bin"):
            return self.reply(302, {"Location": f"/expired-{n}.bin"})
        if path.startswith("/expired") and n > 4:
            return self.reply(403, {}, b"too late")
        if path.startswith("/flaky") and n == 2:
            return self.reply(503, {}, b"busy")
        mood = self.server.moods.get(path)
        if mood == "page":
            return self.reply(200, {"Content-Type": "text/html"}, b"<h1>Please sign in</h1>")
        if mood == "gone":
            return self.reply(403, {}, b"too late")
        if mood == "down":
            self.close_connection = True
            return
        if path.startswith("/busy") and n % 3 == 2:
            return self.reply(503, {"Retry-After": "1"}, b"busy")

        self.file(path, n)

    def file(self, path, n):
        etag = '"v1"'
        if path.startswith("/changes") and self.server.changed:
            etag = '"v2"'
        body = DATA if etag == '"v1"' and self.server.moods.get(path) != "other" else DATA[::-1]
        if path.startswith("/mirror"):
            etag = f'"{path[:11]}"'
        if path.startswith("/many"):
            body = memoryview(MANY)  # without a copy for each of the 192 connections
        headers = {} if "-plain" in path else {"ETag": etag}
        if path.startswith("/long-name"):
            headers["Content-Disposition"] = f'attachment; filename="{"a" * 236}.bin"'
        if path.startswith("/named"):
            headers["Content-Disposition"] = 'attachment; filename="..\\\\..\\\\evil name.bin"'
        rng = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        if_range = self.headers.get("If-Range")
        whole = path.startswith(("/norange", "/flaky")) or self.server.moods.get(path) == "whole"
        whole = whole or (path.startswith("/sloppy") and n % 2 == 0) or (path.startswith("/stubborn") and rng and rng[1] != "0")
        if whole or not rng or (if_range and if_range != etag):
            part, code = body, 200
        else:
            lo, hi = int(rng[1]), min(int(rng[2] or len(body)), len(body) - 1)
            part, code = body[lo:hi + 1], 206
            size = "*" if path.startswith("/nosize") else len(body)
            headers["Content-Range"] = f"bytes {lo}-{hi}/{size}"
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(part)))
        self.end_headers()
        # Half the chunk requests die in the middle.
        if (path.startswith("/drops") and len(part) > 1 and n % 2 == 0) or (path.startswith("/flaky") and n == 1):
            self.wfile.write(part[: len(part) // 2])
            self.wfile.flush()
            self.close_connection = True
            return
        if path.startswith("/many"):
            with LOCK:
                BUSY[path] = BUSY.get(path, 0) + 1
                PEAK[path] = max(PEAK.get(path, 0), BUSY[path])
            try:
                for i in range(0, len(part), 65536):
                    self.wfile.write(part[i:i + 65536])
                    time.sleep(0.08)
            finally:
                with LOCK:
                    BUSY[path] -= 1
            return
        slow = path.startswith(("/slow", "/changes", "/strict"))
        for i in range(0, len(part), 65536):
            if self.server.moods.get(path) == "down":
                self.close_connection = True
                return
            self.wfile.write(part[i:i + 65536])
            with LOCK:
                SENT[path] = SENT.get(path, 0) + 65536
            if slow:
                time.sleep(0.004 if path.startswith("/strict") else 0.03)


# Updates that do not work: no program at all, one that ends at once, and one that crashes.
BAD = ("broken", "silent", "locked", "crashing")


class Server(http.server.ThreadingHTTPServer):
    def program(self, kind):
        """What the newest version is made of."""
        if kind == "broken":
            return b"this is no program"
        if kind in ("silent", "locked"):
            return pathlib.Path(r"C:\Windows\System32\whoami.exe" if WIN else "/bin/true").read_bytes()
        return self.fresh

    daemon_threads = True
    request_queue_size = 512
    changed = False

    def __init__(self, *args):
        super().__init__(*args)
        self.moods = {}  # path -> how the server treats it from now on: "down", "page" or "whole"

    def handle_error(self, request, client_address):
        pass


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    server = Server(("127.0.0.1", 0), Handler)
    server.fresh = pathlib.Path(exe).read_bytes() + b"new version"
    threading.Thread(target=server.serve_forever, daemon=True).start()
    proxy = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Proxy)
    proxy.daemon_threads = True
    proxy.handle_error = lambda *a: None
    threading.Thread(target=proxy.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_port}"
    good = hashlib.sha256(DATA).hexdigest()
    root = pathlib.Path(tempfile.mkdtemp(prefix="dm-e2e-")).resolve()  # without short names like RUNNER~1

    def command(path, folder, *extra):
        return [exe, "get", base + path, str(folder), *extra]

    def run(path, *extra, folder=None):
        folder = folder or root / re.sub(r"\W", "_", path)
        folder.mkdir(exist_ok=True)
        p = subprocess.run(command(path, folder, *extra), capture_output=True, text=True, encoding="utf-8", timeout=60)
        return p, folder

    def digest(f):
        # A file can be locked for a moment after it appears, while it is marked and scanned.
        for _ in range(30):
            with contextlib.suppress(PermissionError):
                return hashlib.sha256(f.read_bytes()).hexdigest()
            time.sleep(0.1)
        return hashlib.sha256(f.read_bytes()).hexdigest()

    def only(folder):
        files = sorted(x.name for x in folder.iterdir())
        assert len(files) == 1, f"expected one finished file, found {files}"
        return folder / files[0]

    def downloads(path):
        p, folder = run(path)
        assert p.returncode == 0, p.stdout + p.stderr
        assert digest(only(folder)) == good, "checksum differs"
        return folder

    def normal():
        assert only(downloads("/normal.bin")).name == "normal.bin"
        assert 4 <= HITS["/normal.bin"] < 40, f"{HITS['/normal.bin']} requests"

    def not_runnable(f):
        assert not f.stat().st_mode & 0o111, "a download can be run"

    def named():
        assert only(downloads("/named.bin")).name == ".._.._evil name.bin"

    def secrets():
        p, folder = run("/redirect.bin", "Cookie: id=secret", "Authorization: Bearer secret", "X-Keep: yes")
        assert p.returncode == 0, p.stdout + p.stderr
        assert digest(only(folder)) == good
        assert SEEN["/redirect.bin"][0].get("Cookie") == "id=secret", "cookie missing on original site"
        for h in SEEN["/landed.bin"]:
            assert "Cookie" not in h and "Authorization" not in h, "secret leaked across sites"
            assert h.get("X-Keep") == "yes"

    def fails(path):
        p, folder = run(path)
        assert p.returncode != 0, "should have failed"
        assert list(folder.iterdir()) == [], "left files behind"

    def empty():
        p, folder = run("/empty.bin")
        assert p.returncode == 0, p.stdout + p.stderr
        assert only(folder).stat().st_size == 0

    def no_overwrite():
        folder = root / "keep"
        folder.mkdir()
        (folder / "keep.bin").write_bytes(b"mine")
        p, _ = run("/keep.bin", folder=folder)
        assert p.returncode == 0, p.stdout + p.stderr
        assert (folder / "keep.bin").read_bytes() == b"mine", "overwrote an existing file"
        assert digest(folder / "keep (1).bin") == good

    def kill_midway(path, folder):
        folder.mkdir()
        p = subprocess.Popen(command(path, folder), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.time() + 20
            while time.time() < deadline:
                for f in folder.glob("*.json"):
                    try:
                        if sum(json.loads(f.read_text("utf-8"))["done"]) > 4 * 1024 * 1024:
                            return
                    except (OSError, ValueError):
                        pass
                time.sleep(0.05)
            raise AssertionError("no saved progress appeared")
        finally:
            p.kill()
            p.wait()

    def resume():
        folder = root / "resume"
        kill_midway("/slow.bin", folder)
        saved = sum(json.loads(next(folder.glob("*.json")).read_text("utf-8"))["done"])
        time.sleep(0.3)
        before = SENT["/slow.bin"]
        p, _ = run("/slow.bin", folder=folder)
        assert p.returncode == 0, p.stdout + p.stderr
        assert digest(only(folder)) == good, "resumed file differs"
        # Connections closed early leave a little unread data on the wire.
        extra = SENT["/slow.bin"] - before - (len(DATA) - saved)
        assert extra < 6 * 1024 * 1024 and extra < saved, f"downloaded {extra} bytes again, saved {saved}"

    def no_version():
        """The server never says which version of the file it has."""
        folder = root / "no version"
        kill_midway("/slow-plain.bin", folder)
        saved = sum(json.loads(next(folder.glob("*.json")).read_text("utf-8"))["done"])
        time.sleep(0.3)
        before = SENT["/slow-plain.bin"]
        p, _ = run("/slow-plain.bin", folder=folder)
        assert p.returncode == 0 and digest(only(folder)) == good, p.stderr or "a broken file"
        extra = SENT["/slow-plain.bin"] - before - (len(DATA) - saved)
        assert extra < saved, f"downloaded {extra} bytes again, saved {saved}"

    def other_file():
        """The same, but the file is another one by now. Only its content tells."""
        folder = root / "other file"
        kill_midway("/slow-plain-other.bin", folder)
        server.moods["/slow-plain-other.bin"] = "other"
        p, _ = run("/slow-plain-other.bin", folder=folder)
        assert p.returncode == 0 and digest(only(folder)) == hashlib.sha256(DATA[::-1]).hexdigest(), p.stderr or "mixed two files"

    def notes_in_use():
        folder = root / "notes in use"
        kill_midway("/slow-notes.bin", folder)
        notes = next(folder.glob("*.json"))
        kept = notes.read_bytes()
        with in_use(notes):
            p, _ = run("/slow-notes.bin", folder=folder)
        assert p.returncode == 1 and "already there" in p.stderr, p.stderr
        assert notes.read_bytes() == kept, "lost the progress"
        p, _ = run("/slow-notes.bin", folder=folder)
        assert p.returncode == 0 and digest(only(folder)) == good, p.stderr

    def too_big():
        p, folder = run("/huge.bin")
        assert p.returncode == 1 and "not enough room" in p.stderr and "TB more" in p.stderr, p.stderr
        assert not list(folder.iterdir()), list(folder.iterdir())

    def held(which):
        """The list or the settings cannot be read when the window starts, and for a while after."""
        home = root / ("held " + which)
        own = home / OWN
        (own / "torrents").mkdir(parents=True)
        env = {**home_env(home), "SNIFANG_TEST": "1"}
        job = lambda i: {"id": i, "url": f"{base}/old{i}.bin", "folder": str(home), "headers": [], "media": False, "name": f"old{i}.bin", "path": "", "state": "Paused", "received": 0, "total": 0, "error": ""}
        (own / "downloads.json").write_text(json.dumps([job(i) for i in range(1, 6)]))
        (own / "settings.json").write_text(json.dumps({"welcomed": True, "accent": 0x0F766E}))
        (own / "torrents" / "old.json").write_text("{}")
        raw = json.dumps({"url": base + "/held.bin", "headers": [], "media": False, "name": ""}).encode()
        send = lambda: json.loads(subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=30).stdout[4:])
        kept = {f: (own / f).read_bytes() for f in ("downloads.json", "settings.json")}
        with in_use(own / which):
            window = reopen(env)
            time.sleep(8)
            said = send()
            time.sleep(2)
        try:
            assert window.poll() is None, "the window closed"
            assert {f: (own / f).read_bytes() for f in kept} == kept, "wrote over it"
            assert (own / "torrents" / "old.json").exists(), "deleted the progress of torrents"
            if which == "settings.json":
                # Without the settings nobody knows the proxy, so the browser has to do it.
                assert said["ok"] is False and "settings" in said["error"], said
                time.sleep(2)
                said = send()
            assert said["ok"], said
            wait_for(lambda: saved_list(env).get("held.bin", {}).get("state") == "Done", "the new download")
            assert saved_list(env).keys() == {"held.bin", *(f"old{i}.bin" for i in range(1, 6))}, saved_list(env).keys()
            assert json.loads((own / "settings.json").read_text())["accent"] == 0x0F766E
        finally:
            window.kill()
            window.wait()

    def second_copy():
        """A list and settings that are damaged as a whole come back from their copies."""
        with app("copies", welcomed=True, accent=0x0F766E) as (send, folder, env):
            own = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            assert send("/copies.bin", headers=["Cookie: hush=1"])["ok"]
            wait_for(lambda: saved_list(env).get("copies.bin", {}).get("state") == "Done", "the download")
        # The first copy is made at the start, and the next one comes with the next start.
        window = reopen(env)
        wait_for(lambda: (own / "downloads.json.bak").exists() and "copies.bin" in (own / "downloads.json.bak").read_text("utf-8"), "a copy")
        window.kill()
        window.wait()
        assert "Cookie" not in (own / "downloads.json.bak").read_text("utf-8")
        (own / "settings.json.bak").write_text(json.dumps({"welcomed": True, "accent": 0x0F766E}))
        for f in ("downloads.json", "settings.json"):
            (own / f).write_bytes(bytes(300))
        window = reopen(env)
        try:
            wait_for(lambda: "copies.bin" in saved_list(env), "the list from its copy")
            raw = b'{"hello":true,"version":"0.5.9"}'
            p = subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=10)
            assert json.loads(p.stdout[4:])["accent"] == "#0f766e", p.stdout
        finally:
            window.kill()
            window.wait()

    def marked():
        if not WIN:
            # Linux has no such mark. A download must not be ready to run instead.
            return not_runnable(only(downloads("/marked.exe")))
        f = only(downloads("/marked.exe"))
        with open(str(f) + ":Zone.Identifier") as z:
            assert "ZoneId=3" in z.read()

    def signed_out():
        folder = root / "signed out"
        kill_midway("/slow-login.bin", folder)
        notes = next(folder.glob("*.json"))
        saved = sum(json.loads(notes.read_text("utf-8"))["done"])
        server.moods["/slow-login.bin"] = "page"
        p, _ = run("/slow-login.bin", folder=folder)
        assert p.returncode == 1 and "sign in" in p.stderr, p.stderr
        assert sum(json.loads(notes.read_text("utf-8"))["done"]) == saved, "lost the progress"
        del server.moods["/slow-login.bin"]
        p, _ = run("/slow-login.bin", folder=folder)
        assert p.returncode == 0 and digest(only(folder)) == good, p.stderr

    def forgetful():
        """The server sends everything for a while, and the program is ended just then."""
        folder = root / "forgetful"
        kill_midway("/slow-forgets.bin", folder)
        part = next(folder.glob("*.dmpart"))
        server.moods["/slow-forgets.bin"] = "whole"
        p = subprocess.Popen(command("/slow-forgets.bin", folder), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            wait_for(lambda: not list(folder.glob("*.json")) and part.stat().st_size > 1 << 20, "starting over")
        finally:
            p.kill()
            p.wait()
        del server.moods["/slow-forgets.bin"]
        p, _ = run("/slow-forgets.bin", folder=folder)
        assert p.returncode == 0 and digest(only(folder)) == good, p.stderr or "a broken file"

    def outage():
        folder = root / "outage"
        folder.mkdir()
        path = "/slow-outage.bin"
        p = subprocess.Popen(command(path, folder), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        try:
            wait_for(lambda: SENT.get(path, 0) > 6 << 20, "some progress")
            server.moods[path] = "down"
            time.sleep(25)  # all tries of one connection take 16 seconds
            assert p.poll() is None, "gave up: " + p.stderr.read()
            before = SENT[path]
            del server.moods[path]
            assert p.wait(50) == 0, p.stderr.read()
        finally:
            p.kill()
            p.wait()
        assert digest(only(folder)) == good
        assert SENT[path] - before < len(DATA) * 0.9, "started over"

    def long_name():
        f = only(downloads("/long-name"))
        assert len(f.name) == 200 and f.suffix == ".bin", f.name

    def damaged_data():
        home = root / "damaged data"
        (home / OWN).mkdir(parents=True)
        env = {**home_env(home), "SNIFANG_TEST": "1"}
        job = lambda i, state: {"id": i, "url": f"{base}/old{i}.bin", "folder": str(home), "headers": [], "media": False, "name": f"old{i}.bin", "path": "", "state": state, "received": 0, "total": 0, "error": ""}
        kept = json.dumps([job(1, "Paused"), job(2, "FromTheFuture"), job(3, "Paused")])
        (home / OWN / "downloads.json").write_text(kept)
        (home / OWN / "settings.json").write_text('{"accent": 1012334, "closing": "FromTheFuture"}')
        window = reopen(env)
        try:
            wait_for(lambda: (home / OWN / ".window.lock.lock").exists(), "window start")
            raw = json.dumps({"url": base + "/new.bin", "headers": [], "media": False, "name": ""}).encode()
            p = subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=30)
            assert json.loads(p.stdout[4:]) == {"ok": True, "accent": "#0f726e"}, p.stdout
            wait_for(lambda: "new.bin" in saved_list(env), "the new download in the list")
            assert saved_list(env).keys() == {"old1.bin", "old3.bin", "new.bin"}, saved_list(env).keys()
            assert (home / OWN / "downloads.json.damaged").read_text() == kept
            assert "FromTheFuture" in (home / OWN / "settings.json.damaged").read_text()
        finally:
            window.kill()
            window.wait()

    def videos_share():
        with app("share", limit_kb=1500) as (send, folder, env):
            paths = ["/shared-1.mp4", "/shared-2.mp4"]
            start, clock, took, seen = time.monotonic(), time.time(), [], []

            def look():
                """Notes each second what was sent, and the limits that yt-dlp was started with."""
                while len(took) < 2:
                    limits = ""
                    if WIN:
                        query = "(Get-CimInstance Win32_Process -Filter \"Name='yt-dlp.exe'\").CommandLine"
                        with contextlib.suppress(OSError, subprocess.SubprocessError):
                            text = subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, text=True, timeout=20).stdout
                            limits = ",".join(re.findall(r"--limit-rate (\S+).*?(shared-\d)", text) and ["/".join(x) for x in re.findall(r"--limit-rate (\S+).*?(shared-\d)", text)])
                    jobs = [(j["received"] >> 20, j["total"] >> 20) for j in saved_list(env).values()]
                    seen.append(f"{time.monotonic() - start:.0f}s {[SENT.get(x, 0) >> 20 for x in paths]} {jobs} {limits}")
                    time.sleep(1)
            threading.Thread(target=look, daemon=True).start()
            assert send(paths[0], media=True)["ok"]
            wait_for(lambda: SENT.get(paths[0], 0) > 1 << 20, "the first video", 40)
            assert send(paths[1], media=True)["ok"]
            for x in paths:
                name = pathlib.Path(x).stem
                f = wait_for(lambda: list(folder.glob(f"*{name}*.mp4")), "a whole video", 90)[0]
                assert digest(f) == good
                took.append(round(time.monotonic() - start, 1))
            # Systems buffer ahead of the reader, so only the time for everything is exact.
            speed = len(DATA) * len(paths) / (time.monotonic() - start) / 1024
            jumped = time.time() - clock - (time.monotonic() - start)
            assert speed < 1750 and took[0] > 12, f"limit 1500 KB/s, got {speed:.0f}; ready after {took} s; the clock jumped {jumped:.1f} s; sent {[SENT[x] >> 20 for x in paths]} MB in {[HITS[x] for x in paths]} requests; {seen[:14]}"

    def changed():
        folder = root / "changed"
        kill_midway("/changes.bin", folder)
        server.changed = True
        p, _ = run("/changes.bin", folder=folder)
        assert p.returncode == 0, p.stdout + p.stderr
        assert digest(only(folder)) == hashlib.sha256(DATA[::-1]).hexdigest(), "mixed two versions"

    @contextlib.contextmanager
    def app(name, program=exe, feed="1", **settings):
        """Runs the window with its own settings. Gives a way to send it links, and its download folder."""
        home = root / name
        (home / OWN).mkdir(parents=True)
        (home / OWN / "settings.json").write_text(json.dumps(settings))
        env = {**home_env(home), "SNIFANG_TEST": feed}

        def send(path, caller="snifang@snifang.app", url=None, headers=(), media=False):
            raw = json.dumps({"url": url or base + path, "headers": list(headers), "media": media, "name": ""}).encode()
            p = subprocess.run([exe, "host.json", caller], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=30)
            return json.loads(p.stdout[4:]) if p.stdout else None

        window = subprocess.Popen([str(program)], env=env, startupinfo=HIDDEN)
        send.window = window
        try:
            wait_for(lambda: (home / OWN / ".window.lock.lock").exists(), "window start")
            time.sleep(0.5)
            # An update may replace the window this early.
            assert program != exe or window.poll() is None, f"window exited with {window.returncode}"
            yield send, home / "Downloads" / "Snifang", env
        finally:
            window.kill()
            window.wait()

    def wait_for(check, what, seconds=25):
        deadline = time.time() + seconds
        while not (got := check()):
            assert time.time() < deadline, f"timed out: {what}"
            time.sleep(0.1)
        return got

    def browser():
        with app("browser") as (send, folder, env):
            assert send("/browser.bin", caller="other@example.com") is None, "accepted another extension"
            assert send("", url="file:///c:/x")["ok"] is False
            assert send("/missing.bin")["ok"] is False, "took a link it cannot download"
            assert send("/page.zip")["ok"] is False, "took a web page for a file"
            assert send("/browser.bin", headers=["User-Agent: TestBrowser", "Cookie: s=1"]) == {"ok": True, "accent": "#7c3aed"}
            wait_for((folder / "browser.bin").exists, "download")
            assert digest(folder / "browser.bin") == good
            assert all(a == ["TestBrowser"] for a in AGENTS["/browser.bin"]), AGENTS["/browser.bin"][0]
            job = wait_for(lambda: (j := saved_list(env).get("browser.bin")) and j["ended"] and j, "details in the list")
            assert job["url"] == base + "/browser.bin" and job["path"].endswith("/browser.bin"), job
            for when in (job["started"], job["ended"]):
                assert abs(time.mktime(time.strptime(when, "%Y-%m-%d %H:%M")) - time.time()) < 130, job
            assert subprocess.run([exe], env=env, timeout=10).returncode == 0, "second copy did not exit"

    def hello():
        with app("hello", accent=0x0F766E) as (_send, _folder, env):
            raw = b'{"hello":true,"version":"0.5.9"}'
            p = subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=10)
            assert json.loads(p.stdout[4:]) .items() >= {"ok": True, "accent": "#0f766e"}.items(), p.stdout
            assert re.fullmatch(r"\d+\.\d+\.\d+", json.loads(p.stdout[4:])["version"]), p.stdout
            seen, version = (pathlib.Path(env["LOCALAPPDATA"]) / OWN / "browser.seen").read_text().split()
            assert abs(int(seen) - time.time()) < 20 and version == "0.5.9", (seen, version)
            # The user hears once that it is old, and once that it was updated.
            told = pathlib.Path(env["LOCALAPPDATA"]) / OWN / "addon.told"
            newest = json.loads(p.stdout[4:])["addon"]
            wait_for(lambda: told.exists() and told.read_text() == f"old {newest};", "word of the old extension")
            raw = json.dumps({"hello": True, "version": newest}).encode()
            subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=10)
            wait_for(lambda: told.read_text() == f"old {newest};new {newest};", "word of the update")

    def running(program):
        """Process ids of a program, by its full path."""
        if not WIN:
            return linux_desktop.running(program)
        query = f"Get-CimInstance Win32_Process -Filter \"Name='{program.name}'\" | ? {{ $_.ExecutablePath -eq '{program}' -and $_.CommandLine -notlike '*--watch*' }} | % ProcessId"
        return [int(x) for x in subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, text=True, timeout=30).stdout.split()]

    def updated(kind):
        place = root / ("place " + kind)
        place.mkdir()
        program = place / f"snifang-{kind}{EXE}"
        shutil.copy2(exe, program)
        before = program.read_bytes()
        (place / "snifang.xpi").write_bytes(b"old extension")

        def now():
            with contextlib.suppress(OSError):  # it is being replaced, or scanned
                return program.read_bytes()

        # Windows lets nobody rename a file that is open like this, as a virus scanner may have it.
        held = program.open("rb") if kind == "held" else None

        try:
            with app(kind, program=program, feed=f"{base}/{kind}", auto_update=True):
                if kind == "damaged":
                    wait_for(lambda: HITS.get("/damaged/" + RELEASED), "download of the update")
                    time.sleep(2)
                    assert program.read_bytes() == before and running(program), "a damaged update was used"
                    assert HITS["/damaged/" + RELEASED] == 1, "keeps downloading a damaged update"
                    return
                if kind in ("unsigned", "forged"):
                    wait_for(lambda: HITS.get(f"/{kind}/feed"), "the check")
                    time.sleep(3)
                    assert program.read_bytes() == before and running(program), "an update without the right signature was used"
                    assert not HITS.get(f"/{kind}/{RELEASED}"), "downloaded it"
                    return
                if kind in BAD:
                    wait_for(lambda: now() == server.program(kind), "new program in place")
                    if kind == "locked" and WIN:
                        # A virus scanner looks at the lock while the old version's helper waits for it.
                        k = ctypes.windll.kernel32
                        k.CreateFileW.restype = ctypes.c_void_p
                        lock, none = str(root / kind / OWN / ".window.lock.lock"), ctypes.c_void_p(-1).value
                        h = wait_for(lambda: (x := k.CreateFileW(lock, 0xC0000000, 0, None, 3, 0, None)) != none and x, "the lock")
                        time.sleep(2)
                        k.CloseHandle(ctypes.c_void_p(h))
                    if kind == "crashing":
                        crash(wait_for(lambda: running(program), "start of the new version")[0])
                    wait_for(lambda: now() == before and running(program), "the old version", 40)
                    wait_for(lambda: sorted(x.name for x in place.iterdir()) == [program.name, "snifang.xpi"], "cleaning up")
                    assert (place / "snifang.xpi").read_bytes() == b"old extension"
                    assert (root / kind / OWN / "update-failed.txt").read_text() == "99.0.0"
                    wait_for(lambda: HITS[f"/{kind}/feed"] > 1, "the next check")
                    time.sleep(4)
                    assert HITS[f"/{kind}/{RELEASED}"] == 1, "installed it again"
                    assert len(running(program)) == 1, running(program)
                    return
                if held:
                    wait_for(lambda: HITS.get(f"/held/{RELEASED}"), "download of the update")
                    time.sleep(2)
                    assert not WIN or program.read_bytes() == before, "replaced while held, so this tests nothing"
                    held.close()
                wait_for(lambda: now() == server.fresh, "new program in place")
                assert (place / "snifang.xpi").read_bytes() == b"new extension"
                wait_for(lambda: HITS.get(f"/{kind}/feed", 0) > 1, "start of the new version")
                wait_for(lambda: sorted(x.name for x in place.iterdir()) == [program.name, "snifang.xpi"], "cleaning up")
                assert len(running(program)) == 1, running(program)
        finally:
            if held:
                held.close()
            for pid in running(program):
                end(pid)

    def speed(path):
        p = subprocess.run([exe, "speed"], env={**os.environ, "SNIFANG_TEST": base + path}, capture_output=True, text=True, timeout=40)
        if path == "/missing":
            assert p.returncode == 1 and "404" in p.stderr, p.stderr
            return
        got = re.fullmatch(r"([\d.]+) Mbps, (\d+) ms", p.stderr.strip())
        assert got and 110 < float(got[1]) < 140 and int(got[2]) < 200, p.stderr

    def own_ytdlp():
        tools = root / "tool" / OWN / "tools"
        env = {**home_env(root / "tool"), "SNIFANG_TEST": f"{base}/tool"}
        (root / "tool" / OWN).mkdir(parents=True)

        def start(check, what):
            window = subprocess.Popen([exe], env=env, startupinfo=HIDDEN)
            try:
                wait_for(check, what)
                time.sleep(1)
            finally:
                window.kill()
                window.wait()

        version = lambda: (tools / "yt-dlp.version").read_text() if (tools / "yt-dlp.version").exists() else ""
        start(lambda: version() == "2026.01.01", "first install")
        assert (tools / ("yt-dlp" + EXE)).read_bytes() == f"/tool/ytdlp/1/{YTDLP}".encode()
        start(lambda: version() == "2026.02.01", "update")
        assert (tools / ("yt-dlp" + EXE)).read_bytes() == f"/tool/ytdlp/2/{YTDLP}".encode()
        start(lambda: HITS.get(f"/tool/ytdlp/3/{YTDLP}"), "third download")
        assert version() == "2026.02.01" and (tools / ("yt-dlp" + EXE)).read_bytes() == f"/tool/ytdlp/2/{YTDLP}".encode(), "used a damaged yt-dlp"

    def own_kits():
        # A small program, and a folder without any of the ones that are looked for.
        if WIN:
            windows = os.environ["SystemRoot"] + "\\System32"
            small = (pathlib.Path(windows) / "where.exe").read_bytes()
        else:
            windows = str(root / "nothing")
            if os.environ.get("SNIFANG_NO_HELPER"):  # built without our own unpacker, so the app takes this one
                os.makedirs(windows)
                os.symlink(shutil.which("bsdtar"), windows + "/bsdtar")
            small = pathlib.Path("/bin/true").read_bytes()

        def packed(*names):
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w") as z:
                for x in names:
                    about = zipfile.ZipInfo(x)
                    about.external_attr = 0o100755 << 16
                    z.writestr(about, small)
            return out.getvalue()
        server.kits = {DENO: packed("deno" + EXE)}
        if WIN:
            server.kits |= {"ffmpeg-essentials_build.7z": b"not an archive", "ffmpeg-essentials_build.zip": packed("ffmpeg-9/bin/ffmpeg.exe", "ffmpeg-9/bin/ffplay.exe", "ffmpeg-9/bin/ffprobe.exe")}
        else:
            server.kits |= {FFMPEG[0]: packed("ffmpeg-9/bin/ffmpeg", "ffmpeg-9/bin/ffplay", "ffmpeg-9/bin/ffprobe")}
        home = root / "kits"
        tools = home / OWN / "tools"
        tools.mkdir(parents=True)
        env = {**home_env(home), "SNIFANG_TEST": f"{base}/kits"}
        version = lambda name: (tools / f"{name}.version").read_text().split()[0] if (tools / f"{name}.version").exists() else ""

        def start(path, check, what):
            window = subprocess.Popen([exe], env={**env, "PATH": path}, startupinfo=HIDDEN)
            try:
                check() if what is None else wait_for(check, what)
                time.sleep(1)
            finally:
                window.kill()
                window.wait()

        own = home / "own"
        own.mkdir()
        for x in ("ffmpeg", "node"):
            (own / (x + EXE)).write_bytes(small)
        start(f"{windows}{os.pathsep}{own}", lambda: time.sleep(3), None)
        assert not HITS.get("/kits/ffmpeg/latest") and not HITS.get("/kits/deno/latest"), "ignored the copies on the computer"
        start(windows, lambda: version("ffmpeg") == "9.1" and version("deno") == "v2.0.1", "installation")
        ours = {"snifang-unpack", "snifang-helpers-licenses.txt"}
        assert sorted(x.name for x in tools.iterdir() if x.name not in ours) == sorted(["deno" + EXE, "deno.version", "ffmpeg" + EXE, "ffmpeg.version", "ffprobe" + EXE]), list(tools.iterdir())
        start(windows, lambda: time.sleep(3), None)
        assert HITS["/kits/ffmpeg/latest"] == 1, "looked for a new one too soon"
        for name in ("deno", "ffmpeg"):
            (tools / f"{name}.version").write_text(version(name) + " 1000")
        start(windows, lambda: version("ffmpeg") == "9.2" and HITS.get(f"/kits/deno/{DENO}") == 2, "update")
        assert version("deno") == "v2.0.1" and (tools / ("deno" + EXE)).read_bytes() == small, "used a damaged download"

    def refused_video():
        with app("refused", retries=3) as (send, folder, env):
            assert send("/refused.mp4", media=True)["ok"]
            f = wait_for(lambda: list(folder.glob("*.mp4")), "video after a refusal", 40)[0]
            assert f.stat().st_size == 300_000, f.stat().st_size
            assert send("/refused-always.mp4", media=True)["ok"]
            wait_for(lambda: any(j["state"] == "Failed" and "403" in j["error"] for j in saved_list(env).values()), "giving up", 40)

    def in_tray():
        if not WIN:
            with app("tray", closing="Tray", autostart=True) as (send, folder, env):
                start = (pathlib.Path(env["LOCALAPPDATA"]) / OWN / "start.desktop").read_text()
                assert f'Exec="{exe}" --tray\n' in start, start
                pid = send.window.pid
                linux_desktop.close(pid, wait_for(lambda: windows_of(pid), "main window")[0][1])
                wait_for(lambda: not [t for t, _, _ in windows_of(pid) if t == "Snifang"], "the window to go", 5)
                assert send.window.poll() is None, "closing ended the app instead of hiding it"
                assert send("/tray.bin")["ok"]
                wait_for((folder / "tray.bin").exists, "download while hidden")
            with app("quits", closing="Quit") as (send, _, _env):
                linux_desktop.close(send.window.pid, wait_for(lambda: windows_of(send.window.pid), "main window")[0][1])
                assert send.window.wait(10) == 0
            return
        run_key = winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Run", 0, winreg.KEY_ALL_ACCESS)
        user = ctypes.windll.user32
        user.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
        user.FindWindowExW.restype = ctypes.c_void_p

        def window_of(pid, kind, title):
            w = None
            while w := user.FindWindowExW(None, w, kind, title):
                owner = ctypes.c_ulong()
                user.GetWindowThreadProcessId(ctypes.c_void_p(w), ctypes.byref(owner))
                if owner.value == pid:
                    return ctypes.c_void_p(w)

        try:
            with app("tray", closing="Tray", autostart=True) as (send, folder, _):
                pid = send.window.pid
                def entry():
                    with contextlib.suppress(OSError):
                        return winreg.QueryValueEx(run_key, "Snifang test")[0]
                start = wait_for(entry, "the entry in the registry")
                assert start == f'"{exe}" --tray', start
                user.PostMessageW(wait_for(lambda: window_of(pid, None, "Snifang"), "main window"), 0x10, 0, 0)  # WM_CLOSE
                time.sleep(1)
                assert send.window.poll() is None, "closing ended the app instead of hiding it"
                assert send("/tray.bin")["ok"]
                wait_for((folder / "tray.bin").exists, "download while hidden")
                user.PostMessageW(window_of(pid, "SnifangTray", None), 0x8003, 0, 0)  # Quit in the tray menu
                assert send.window.wait(10) == 0
            with app("quits", closing="Quit") as (send, _, _env):
                user.PostMessageW(wait_for(lambda: window_of(send.window.pid, None, "Snifang"), "main window"), 0x10, 0, 0)
                assert send.window.wait(10) == 0
        finally:
            with contextlib.suppress(OSError):
                winreg.DeleteValue(run_key, "Snifang test")

    def saved_list(env):
        """The saved downloads by name. The file is replaced while the app runs, so reading may take a few tries."""
        for _ in range(30):
            with contextlib.suppress(OSError, ValueError):
                return {j["name"]: j for j in json.loads((pathlib.Path(env["LOCALAPPDATA"]) / OWN / "downloads.json").read_text("utf-8"))}
            time.sleep(0.1)
        return {}

    def windows_of(pid):
        """Titles, handles and visibility of a program's windows, front to back."""
        if not WIN:
            return linux_desktop.windows_of(pid)
        user, found = ctypes.windll.user32, []

        @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
        def each(w, _):
            owner, title = ctypes.c_ulong(), ctypes.create_unicode_buffer(200)
            user.GetWindowThreadProcessId(ctypes.c_void_p(w), ctypes.byref(owner))
            user.GetWindowTextW(ctypes.c_void_p(w), title, 200)
            if owner.value == pid and title.value.startswith(("Snifang", "Download ")):
                found.append((title.value, w, bool(user.IsWindowVisible(ctypes.c_void_p(w)))))
            return True

        user.EnumWindows(each, None)
        return found

    def crash(pid):
        """Makes a program read memory that is not there, as a real bug would."""
        if not WIN:
            return linux_desktop.crash(pid)
        k = ctypes.windll.kernel32
        k.OpenProcess.restype = ctypes.c_void_p
        h = ctypes.c_void_p(k.OpenProcess(0x1F0FFF, False, pid))
        assert k.CreateRemoteThread(h, None, 0, ctypes.c_void_p(16), None, 0, None), "could not crash it"
        k.CloseHandle(h)

    def crashed():
        place = root / "place crash"
        place.mkdir()
        program = place / ("snifang-crash" + EXE)
        shutil.copy2(exe, program)
        try:
            with app("crash", program=program, connections=4, after="Nothing") as (send, folder, env):
                first = send.window.pid
                assert send("/slow-crash.bin")["ok"]
                wait_for(lambda: saved_list(env).get("slow-crash.bin", {}).get("part") and SENT.get("/slow-crash.bin", 0) > 8 << 20, "some progress", 40)
                crash(first)
                # Blood reports a bad memory access with its own code.
                assert send.window.wait(15) in (101, 0xC0000005, -11), hex(send.window.returncode)
                before = SENT["/slow-crash.bin"]
                again = wait_for(lambda: running(program), "start after the crash")
                assert again != [first] and len(again) == 1, again
                wait_for((folder / "slow-crash.bin").exists, "end of the download")
                assert digest(folder / "slow-crash.bin") == good
                assert wait_for(lambda: saved_list(env)["slow-crash.bin"]["ended"] and saved_list(env)["slow-crash.bin"]["spent_ms"], "time taken") < 60_000
                # While a program crashes, Linux goes on receiving several megabytes that it never reads.
                # So there, only what was fetched after the crash is counted.
                sent, most = (SENT["/slow-crash.bin"], 1.5) if WIN else (SENT["/slow-crash.bin"] - before, 0.92)
                assert sent < len(DATA) * most, f"{sent} bytes sent for {len(DATA)}"
                assert " code " in (pathlib.Path(env["LOCALAPPDATA"]) / OWN / "crashes.txt").read_text()
                # Ended by Task Manager, it stays closed.
                end(again[0])
                time.sleep(2)
                assert running(program) == [], "came back after Task Manager ended it"
        finally:
            for pid in running(program):
                end(pid)

    def reopen(env, *args):
        return subprocess.Popen([exe, *args], env=env, startupinfo=HIDDEN)

    def resumed_days_later(path, media):
        """Paused or cut off, closed, and opened again: nothing may depend on the program still running."""
        name = path.strip("/")
        with app("later-" + name, connections=3) as (send, folder, env):
            assert send(path, media=media)["ok"]
            wait_for(lambda: SENT.get(path, 0) > 10 << 20, "some progress", 40)
        before = SENT[path]
        time.sleep(3)
        window = reopen(env)
        try:
            f = wait_for(lambda: [x for x in folder.glob("*.*") if x.is_file() and x.suffix == pathlib.Path(name).suffix], "the rest", 60)[0]
            assert digest(f) == good
            assert SENT[path] - before < len(DATA) * 0.8, f"started over: {before} then {SENT[path] - before}"
        finally:
            window.kill()
            window.wait()

    def quiet_start():
        # A stand-in for Explorer, which would start the program with the real user's settings.
        place = root / "place quiet"
        place.mkdir()
        for name in ("snifang-quiet" + EXE, "explorer" + EXE):
            shutil.copy2(exe, place / name)
        env = {**home_env(place), "SNIFANG_TEST": "1", "PATH": f"{place}{os.pathsep}{os.environ['PATH']}"}
        (place / OWN).mkdir(exist_ok=True)
        (place / OWN / "settings.json").write_text('{"welcomed":true}')
        raw = json.dumps({"url": base + "/quiet.bin", "headers": [], "media": False, "name": ""}).encode()
        p = subprocess.run([str(place / ("snifang-quiet" + EXE)), "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=env, timeout=30)
        assert json.loads(p.stdout[4:])["ok"]
        assert abs(int((place / OWN / "quiet.start").read_text()) - time.time()) < 20
        if not WIN:
            # Here the real window starts, and has to outlive the program that the browser started.
            pid = wait_for(lambda: running(place / "snifang-quiet"), "start of the window")[0]
            try:
                wait_for((place / "Downloads" / "Snifang" / "quiet.bin").exists, "download")
                assert [t for t, _, _ in windows_of(pid) if t == "Snifang"] == [], "the main window is there"
            finally:
                end(pid)
        home = root / "quiet"
        (home / OWN).mkdir(parents=True)
        (home / OWN / "settings.json").write_text('{"welcomed":true}')
        (home / OWN / "quiet.start").write_text(str(int(time.time())))
        env = {**home_env(home), "SNIFANG_TEST": "1"}
        # Without HIDDEN: the program itself must keep the window away.
        window = subprocess.Popen([exe], env=env)
        try:
            if WIN:
                wait_for(lambda: windows_of(window.pid), "window")
            else:
                time.sleep(2)  # hidden windows cannot be found there
                assert window.poll() is None
            for _ in range(15):
                assert not any(seen for _, _, seen in windows_of(window.pid)), windows_of(window.pid)
                time.sleep(0.1)
        finally:
            window.kill()
            window.wait()

    def card_on_top():
        with app("front", welcomed=True) as (send, _, _env):
            pid = send.window.pid
            card = lambda n: next((w for t, w, _ in windows_of(pid) if t.startswith(f"Download {n}:")), None)
            for n, quality in ((1, "2160"), (2, "720")):
                # The same video twice, in two qualities, while the first is unfinished.
                raw = json.dumps({"url": base + "/slow-front.mp4", "headers": [], "media": True, "name": "", "quality": quality}).encode()
                p = subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=_env, timeout=30)
                assert json.loads(p.stdout[4:])["ok"]
                w = wait_for(lambda: card(n), f"small window {n}")
                if WIN:
                    main = ctypes.c_void_p(next(w for t, w, _ in windows_of(pid) if t == "Snifang"))
                    # Shown off the screen and behind the main window, as if another program were in front.
                    ctypes.windll.user32.SetWindowPos(ctypes.c_void_p(w), main, -6000, 0, 0, 0, 0x1 | 0x10 | 0x40)
                wait_for(lambda: [t.split(":")[0] for t, _, _ in windows_of(pid)][0] == f"Download {n}", f"small window {n} in front", 5)

    def at_the_end():
        with app("end", welcomed=True, after="ShutDown") as (send, folder, env):
            here = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            wait_for(lambda: '"after":"Nothing"' in (here / "settings.json").read_text().replace(" ", ""), "forgetting the old choice")
            assert send("/end1.bin")["ok"]
            wait_for((folder / "end1.bin").exists, "download")
            time.sleep(4)
            assert not (here / "ended.txt").exists(), "an old choice still counted"
        # After a crash the choice still holds, and only once.
        s = json.loads((here / "settings.json").read_text())
        (here / "settings.json").write_text(json.dumps({**s, "after": "Sleep"}))
        window = reopen(env, "--again", "1")
        try:
            time.sleep(3)
            assert not (here / "ended.txt").exists(), "went to sleep without having downloaded anything"
            assert send("/end2.bin")["ok"]
            wait_for((here / "ended.txt").exists, "the end")
            assert (folder / "end2.bin").exists() and (here / "ended.txt").read_text() == "When done: sleep"
            assert json.loads((here / "settings.json").read_text())["after"] == "Nothing"
        finally:
            window.kill()
            window.wait()

    def typed(pid, title, text):
        w = next(w for t, w, _ in windows_of(pid) if t.startswith(title))
        if not WIN:
            return linux_desktop.write(pid, text)
        for c in text:
            ctypes.windll.user32.PostMessageW(ctypes.c_void_p(w), 0x102, ord(c), 1)
        time.sleep(0.5)

    def clicker(pid, title="Snifang", wide=980):
        """Shows a window off the screen and gives a way to click in it, in sizes of a window this wide."""
        w = wait_for(lambda: next((w for t, w, _ in windows_of(pid) if t.startswith(title)), None), title)
        if not WIN:
            def real_click(x, y):
                # The desktop's title bar takes the place of ours, which is 36 high.
                linux_desktop.click(pid, w, x, y - 36)
                time.sleep(0.5)
            time.sleep(1)
            return real_click
        user = ctypes.windll.user32
        w = ctypes.c_void_p(w)
        # Never the active window, or windows of other tests would interrupt a press.
        user.SetWindowLongW(w, -20, user.GetWindowLongW(w, -20) | 0x80 | 0x08000000)
        user.SetWindowPos(w, None, -6000, 0, 0, 0, 0x1 | 0x4 | 0x10 | 0x40)
        time.sleep(1)
        size = (ctypes.c_long * 4)()
        user.GetClientRect(w, size)

        def click(x, y):
            at = int(y * size[2] / wide) << 16 | int(x * size[2] / wide)
            for message, button in ((0x200, 0), (0x201, 1), (0x202, 0)):
                user.PostMessageW(w, message, button, at)
                time.sleep(0.08)
            time.sleep(0.5)

        return click

    def removing():
        with app("removing", welcomed=True) as (send, folder, env):
            kept = lambda: json.loads((pathlib.Path(env["LOCALAPPDATA"]) / OWN / "settings.json").read_text())
            click = clicker(send.window.pid)
            for name in ("one", "two", "three"):
                assert send(f"/rm-{name}.zip")["ok"]
                wait_for(lambda: saved_list(env).get(f"rm-{name}.zip", {}).get("state") == "Done", "download")
            time.sleep(0.6)
            bin_button, cancel, go = (925, 244), (505, 442), (620, 442)
            click(*bin_button)
            click(*cancel)
            time.sleep(0.6)
            assert len(saved_list(env)) == 3, "cancel removed it"
            click(*bin_button)
            click(*go)
            wait_for(lambda: "rm-three.zip" not in saved_list(env), "removal from the list")
            assert (folder / "rm-three.zip").exists(), "the file was deleted without being asked to"
            click(*bin_button)
            click(679, 350)  # also the file
            click(679, 396)  # remember
            click(*go)
            wait_for(lambda: not (folder / "rm-two.zip").exists(), "deletion of the file")
            assert wait_for(lambda: kept().get("removing"), "settings") == "File", kept()
            click(*bin_button)  # no question this time
            wait_for(lambda: not saved_list(env) and not (folder / "rm-one.zip").exists(), "removal without a question")

    def whole_list():
        """Searching, picking several, and doing something with all, as well as the report of problems."""
        with app("list", welcomed=True) as (send, folder, env):
            here = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            send.window.kill()
            send.window.wait()
            job = lambda n, name, state, **more: {"id": n, "url": f"{base}/{name}", "folder": str(folder), "headers": [], "media": False, "name": name, "path": "", "state": state, "received": 0, "total": 0, "error": "", **more}
            (here / "downloads.json").write_text(json.dumps([job(1, "pear.bin", "Paused"), job(2, "apple.bin", "Paused"), job(3, "plum.bin", "Failed", error=f"no luck with {base}/plum.bin?key=hush"), job(4, "fig.bin", "Paused")]))
            window = reopen(env)
            try:
                click = clicker(window.pid)
                state = lambda name: saved_list(env)[name]["state"]
                click(688, 177)  # by name: apple, fig, pear, plum
                wait_for(lambda: json.loads((here / "settings.json").read_text()).get("order") == "Name", "the order in the settings")
                click(350, 177)
                typed(window.pid, "Snifang", "P")
                typed(window.pid, "Snifang", "l")  # only apple and plum are left
                click(915, 177)  # select
                click(450, 244)
                click(450, 312)
                click(835, 177)  # remove
                assert len(saved_list(env)) == 4, "removed without asking"
                click(620, 407)
                wait_for(lambda: set(saved_list(env)) == {"pear.bin", "fig.bin"}, "both to be removed")
                assert state("pear.bin") == state("fig.bin") == "Paused"
                click(350, 177)
                for _ in range(2):
                    typed(window.pid, "Snifang", "\b")
                click(840, 177)  # resume all
                wait_for((folder / "pear.bin").exists, "the first")
                wait_for((folder / "fig.bin").exists, "the second")
            finally:
                window.kill()
                window.wait()

    def report():
        """The report names the site of a failed download, but not its link."""
        with app("report", welcomed=True) as (send, folder, env):
            here = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            (here / "crashes.txt").write_text(f"{int(time.time()) - 7300} version 0.10.0 code 101\n")
            assert send("/expired-report.bin?key=hush")["ok"]
            server.moods["/expired-report.bin?key=hush"] = "gone"
            wait_for(lambda: [j for j in saved_list(env).values() if j["state"] in ("Done", "Failed")], "an end")
            click = clicker(send.window.pid)
            click(70, 656)
            click(70, 70)
            click(900, 629)
            text = wait_for(lambda: (here / "report.txt").exists() and (here / "report.txt").read_text("utf-8"), "the report", 5)
            assert text.startswith("Snifang ") and ("Windows 1" in text or not WIN), text
            assert "hush" not in text and "report.bin" not in text, text
            assert "Crashes: version 0.10.0 code 101 2 h ago" in text, text

    def show_closes():
        """Showing a finished file in its folder closes the small window, as opening it does."""
        with app("showing", welcomed=True) as (send, folder, env):
            assert send("/shown.bin")["ok"]
            wait_for((folder / "shown.bin").exists, "download")
            time.sleep(1)  # the window shrinks when the download is done
            click = clicker(send.window.pid, "Download 1:", 480)
            click(140, 282)
            shown = pathlib.Path(env["LOCALAPPDATA"]) / OWN / "shown.txt"
            wait_for(shown.exists, "the folder", 5)
            assert pathlib.Path(shown.read_text()) == folder / "shown.bin"
            wait_for(lambda: not [t for t, _, _ in windows_of(send.window.pid) if t.startswith("Download 1:")], "the small window to close", 5)

    def donating():
        """The Ko-fi button opens the page, and is gone when switched off."""
        for shown in (True, False):
            with app(f"kofi-{shown}", welcomed=True, kofi=shown) as (send, _folder, env):
                click = clicker(send.window.pid)
                opened = pathlib.Path(env["LOCALAPPDATA"]) / OWN / "opened.txt"
                click(90, 618)
                if shown:
                    wait_for(opened.exists, "the page", 5)
                    assert opened.read_text() == "https://ko-fi.com/24quary24"
                else:
                    time.sleep(0.5)
                    assert not opened.exists(), "the hidden button still works"

    def shortcuts():
        with app("shortcuts") as (send, _folder, env):
            # The first setup: the shortcut is on unless switched off.
            click = clicker(send.window.pid)
            for _ in range(3):
                click(790, 657)
            wait_for((pathlib.Path(env["LOCALAPPDATA"]) / OWN / ("menu.lnk" if WIN else "menu.desktop")).exists, "Start menu shortcut", 5)
            assert not (pathlib.Path(env["LOCALAPPDATA"]) / OWN / ("desktop.lnk" if WIN else "desktop.desktop")).exists()

    def hours():
        """Outside the hours a download waits, until it is started by hand."""
        now = time.localtime().tm_hour * 60 + time.localtime().tm_min
        with app("hours", welcomed=True, hours=True, hours_from=(now + 600) % 1440, hours_to=(now + 660) % 1440) as (send, folder, env):
            click = clicker(send.window.pid)
            assert send("/hours.bin")["ok"]
            wait_for(lambda: saved_list(env).get("hours.bin"), "the download in the list")
            time.sleep(3)
            assert saved_list(env)["hours.bin"]["state"] == "Queued" and not (folder / "hours.bin").exists(), "did not wait"
            click(785, 244)
            wait_for((folder / "hours.bin").exists, "download")
            assert digest(folder / "hours.bin") == good

    def own_limit():
        """One download keeps to a limit of its own, and another beside it does not."""
        with app("ownlimit", welcomed=True) as (send, folder, env):
            here = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            send.window.kill()
            send.window.wait()
            job = lambda n, **more: {"id": n, "url": f"{base}/own{n}.bin", "folder": str(folder), "headers": [], "media": False, "name": f"own{n}.bin", "path": "", "state": "Queued", "received": 0, "total": 0, "error": "", **more}
            (here / "downloads.json").write_text(json.dumps([job(1, limit_kb=2048), job(2)]))
            window = reopen(env)
            try:
                start = time.monotonic()
                wait_for((folder / "own2.bin").exists, "the one without a limit")
                free = time.monotonic() - start
                wait_for((folder / "own1.bin").exists, "the one with a limit", 40)
                slow = time.monotonic() - start
                assert digest(folder / "own1.bin") == good and slow > 9 and free < slow - 3, (free, slow)
            finally:
                window.kill()
                window.wait()

    def new_link():
        """A download whose link has expired goes on with a new one."""
        with app("newlink", welcomed=True, limit_kb=2048) as (send, folder, env):
            here = pathlib.Path(env["LOCALAPPDATA"]) / OWN
            job = lambda: json.loads((here / "downloads.json").read_text("utf-8"))[0]
            pid = send.window.pid
            assert send("/slow-gone.bin")["ok"]
            notes = lambda: [sum(json.loads(f.read_text("utf-8"))["done"]) for f in folder.glob("*.json")]
            wait_for(lambda: (notes() or [0])[0] > 1 << 20, "a part of it")
            click = clicker(pid, "Download 1:", 480)
            click(425, 340)
            wait_for(lambda: job()["state"] == "Paused", "pausing")
            server.moods["/slow-gone.bin"] = "gone"
            time.sleep(1)
            saved = notes()[0]
            click(345, 262)
            click(150, 262)
            typed(pid, "Download 1:", base + "/slow-gone.bin?new=1")
            click(366, 262)
            wait_for(lambda: job()["url"].endswith("?new=1"), "the new link")
            name = wait_for(lambda: list(folder.glob("*.json")), "its notes")[0]
            assert json.loads(name.read_text("utf-8"))["url"].endswith("?new=1") and notes()[0] >= saved, "lost the progress"
            wait_for((folder / "slow-gone.bin").exists, "the rest", 60)
            wait_for(lambda: job()["state"] == "Done", "the list to say so")
            assert digest(folder / "slow-gone.bin") == good

    def news():
        """After an update the notes show once."""
        with app("news", welcomed=True, seen_notes="0.9.8") as (send, _folder, env):
            kept = lambda: json.loads((pathlib.Path(env["LOCALAPPDATA"]) / OWN / "settings.json").read_text())["seen_notes"]
            click = clicker(send.window.pid)
            assert kept() == "0.9.8"
            click(715, 537)
            wait_for(lambda: kept() != "0.9.8", "the notes to be seen", 5)

    def many_connections():
        # Three files with 64 connections each, so all of them need room at once.
        with app("many", connections=64, at_once=3) as (send, folder, env):
            names = [f"/many-{i}.bin" for i in range(3)]
            for name in names:
                assert send(name)["ok"]
            whole = hashlib.sha256(MANY).hexdigest()
            for name in names:
                wait_for((folder / name[1:]).exists, "download", 50)
                assert digest(folder / name[1:]) == whole
            # The server notices closed connections a little late, on slow computers even later, and some
            # may end before the last ones start.
            most = 110 if "SNIFANG_AT_ONCE" in os.environ else 72
            assert all(40 <= PEAK[name] <= most for name in names), PEAK

    def secrets_on_disk():
        with app("sealed", limit_kb=2000) as (send, folder, env):
            start = time.monotonic()
            assert send("/sealed.bin", headers=["Cookie: s=topsecret"]) == {"ok": True, "accent": "#7c3aed"}
            saved = pathlib.Path(env["LOCALAPPDATA"]) / OWN / "downloads.json"
            wait_for(lambda: saved.exists() and "sealed:" in saved.read_text("utf-8"), "saved list")
            assert "topsecret" not in saved.read_text("utf-8")
            # Windows can buffer several ranges ahead of the reader. Time the completed download.
            file = folder / "sealed.bin"
            wait_for(file.exists, "speed-limited download")
            speed = len(DATA) / (time.monotonic() - start) / 1024
            assert digest(file) == good
            assert speed < 2500, f"limit 2000 KB/s, got {speed:.0f}"

    def proxied(mode, kind):
        with app("proxy" + kind, proxy=mode, proxy_host="127.0.0.1", proxy_port=proxy.server_address[1], proxy_user="me", proxy_pass="p:w'1") as (send, folder, _):
            # Only the proxy knows this name, so going around it cannot work.
            assert send("", url=f"http://files.invalid:{server.server_port}/via{kind}.bin") == {"ok": True, "accent": "#7c3aed"}
            wait_for((folder / f"via{kind}.bin").exists, "download")
            assert digest(folder / f"via{kind}.bin") == good
            assert PROXIED.count(kind) >= HITS[f"/via{kind}.bin"], "some requests went around the proxy"

    def dead_proxy():
        with app("deadproxy", proxy="Socks", proxy_host="127.0.0.1", proxy_port=1) as (send, _, _env):
            answer = send("", url="http://example.com/")
            assert answer == {"ok": False, "error": "could not connect through the proxy"}, answer

    def unpacks():
        with app("unpack", sort=True, unpack=True, drop_archive=True, logins=[{"site": "127.0.0.1", "user": "jo", "pass": "pw"}]) as (send, folder, _):
            assert send("/tools.zip") == {"ok": True, "accent": "#7c3aed"}
            tool = folder / "Archives" / "tools" / "inner" / "tool.exe"
            wait_for(tool.exists, "unpacked file")
            wait_for(lambda: not (folder / "Archives" / "tools.zip").exists(), "archive removal")
            if WIN:
                with open(str(tool) + ":Zone.Identifier") as z:
                    assert "ZoneId=3" in z.read()
            assert send("/login.mp4") == {"ok": True, "accent": "#7c3aed"}
            wait_for((folder / "Videos" / "login.mp4").exists, "download with a login")

    tests = {
        "browser to window to file": browser,
        "the browser says hello and gets the color": hello,
        "updates itself and starts again": lambda: updated("good"),
        "update waits for a virus scanner": lambda: updated("held"),
        "damaged update is refused": lambda: updated("damaged"),
        "update without a signature is refused": lambda: updated("unsigned"),
        "update signed by somebody else is refused": lambda: updated("forged"),
        "old version comes back if the update is no program": lambda: updated("broken"),
        "old version comes back if the update ends at once": lambda: updated("silent"),
        "old version comes back although its lock is held": lambda: updated("locked"),
        "old version comes back if the update crashes": lambda: updated("crashing"),
        "closes to the tray, starts with Windows": in_tray,
        "starts again after a crash and goes on": crashed,
        "file goes on after closing the app": lambda: resumed_days_later("/slow-later.bin", False),
        "video goes on after closing the app": lambda: resumed_days_later("/slow-later.mp4", True),
        "the browser starts it without the main window": quiet_start,
        "small window for every quality, in front": card_on_top,
        "small window closes after showing the file": show_closes,
        "sleeps or shuts down once, after the last download": at_the_end,
        "asks before removing, and deletes the file only if told to": removing,
        "searches, picks several and does something with all": whole_list,
        "report of problems without anything private": report,
        "first setup adds it to the Start menu": shortcuts,
        "the Ko-fi button opens the page and can be hidden": donating,
        "64 connections for each of three files": many_connections,
        "installs and updates yt-dlp": own_ytdlp,
        "installs and updates ffmpeg and Deno": own_kits,
        "refused video is asked for again": refused_video,
        "speed test measures right": lambda: speed("/gauge"),
        "speed test without a server": lambda: speed("/missing"),
        "cookies encrypted, speed limited": secrets_on_disk,
        "SOCKS5 proxy with password": lambda: proxied("Socks", "socks"),
        "HTTP proxy with password": lambda: proxied("Http", "http"),
        "broken proxy is never bypassed": dead_proxy,
        "login, sorting and unpacking": unpacks,
        "waits for its hours": hours,
        "limit of a single download": own_limit,
        "new link for an expired one": new_link,
        "notes after an update": news,
        "parallel download": normal,
        "server without ranges": lambda: downloads("/norange.bin"),
        "link that works once": lambda: downloads("/once.bin"),
        "host allowing one connection": lambda: downloads("/strict.bin"),
        "marked as from the internet": marked,
        "part of unknown size": lambda: downloads("/nosize.bin"),
        "connections dropped midway": lambda: downloads("/drops.bin"),
        "503 with Retry-After": lambda: downloads("/busy.bin"),
        "hostile file name": named,
        "secrets not sent to other sites": secrets,
        "404 fails cleanly": lambda: fails("/missing.bin"),
        "redirect loop fails cleanly": lambda: fails("/loop.bin"),
        "empty file": empty,
        "existing file kept": no_overwrite,
        "resume after a crash": resume,
        "file changed before resume": changed,
        "resume without a version": no_version,
        "another file without a version": other_file,
        "notes in use before resume": notes_in_use,
        "no room for the file": too_big,
        "picture without an ending": lambda: only(run("/picture?format=jpg")[1]).name == "picture.jpg" or 1 / 0,
        "list in use at the start": lambda: held("downloads.json"),
        "settings in use at the start": lambda: held("settings.json"),
        "damaged files come back from their copies": second_copy,
        "mirrors that differ": lambda: downloads("/mirror.bin"),
        "address that expires midway": lambda: downloads("/expires.bin"),
        "server that sometimes sends everything": lambda: downloads("/sloppy.bin"),
        "server that only sends parts from the start": lambda: downloads("/stubborn.bin"),
        "server without ranges fails twice": lambda: downloads("/flaky.bin"),
        "signed out before resume": signed_out,
        "crash while the server sends everything": forgetful,
        "outage in the middle": outage,
        "very long file name": long_name,
        "link with a space": lambda: downloads("/my file.bin"),
        "damaged list and settings": damaged_data,
        "videos share the speed limit": videos_share,
    }
    tests = {k: v for k, v in tests.items() if all(word in k for word in sys.argv[2:])}
    bad, failed = 0, []
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("SNIFANG_AT_ONCE", 9))) as pool:
        # These measure how much was saved by a certain moment, which a busy disk delays. The one with
        # 192 connections would starve the others of the server. So they go last, one at a time.
        alone = [name for name, fn in tests.items() if fn is many_connections or "after closing the app" in name]
        jobs = {name: pool.submit(fn) for name, fn in tests.items() if name not in alone}
        concurrent.futures.wait(jobs.values())
        for name in alone:
            jobs[name] = pool.submit(tests[name])
            concurrent.futures.wait([jobs[name]])
        for name, job in jobs.items():
            try:
                job.result()
                print(f"PASS {name}")
            except Exception as e:  # report every failing test, not just the first
                bad += 1
                print(f"FAIL {name}: {type(e).__name__}: {e}")
                failed.append(f"{name}: {type(e).__name__}: {e}"[:170 if "limit" not in name else 1500])
    if failed and os.environ.get("GITHUB_ACTIONS"):  # shown on the page of the run, also to those without an account
        print("::error title=Failed tests::" + "\n".join(failed).replace("%", "%25").replace("\r", "").replace("\n", "%0A"))
    if not WIN:
        linux_desktop.stop()
    print(f"{len(tests) - bad}/{len(tests)} passed" + (f"; files in {root}" if bad else ""))
    if not bad:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
