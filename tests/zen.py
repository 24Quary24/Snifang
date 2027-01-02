"""Runs the extension in a real, hidden Zen or Firefox with a throwaway profile, against a local site.

Usage: python -I tests/zen.py build/snifang.exe [dist/snifang.xpi] [--youtube | --x] [--firefox]
Needs ffmpeg and yt-dlp. Adds the app's own browser entry to the registry for the test if it is missing.
"""
import contextlib
import base64
import hashlib
import http.server
import json
import os
import pathlib
import random
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import winreg

# Test windows must not pop up on the desktop of whoever runs this.
HIDDEN = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=subprocess.SW_HIDE)
KEY = r"Software\Mozilla\NativeMessagingHosts\app.snifang.bridge"
ID = "snifang@snifang.app"
REPORT = random.Random(3).randbytes(3_000_000)
HITS = []
FILES = {}
PAGE = b"""<!doctype html><title>Night Drive</title><body>
<a id=file href=/get/report.zip>file</a> <a id=named download=notes.txt href=/get/notes.txt>named</a>
<a id=once href=/once/ticket.zip>once</a> <a id=human href=/wall/locked.zip>wall</a>
<a id=addon href=/addon/tool.xpi>add-on</a>
<form method=post action=/form/answer.zip><button id=form>form</button></form>
<img src=/logo.png><img src=/cover.png><video id=v muted src=/clip.dat></video>
<script>document.cookie = "pass=ok; path=/";
fetch("/data/list.txt").then(r => r.text()); fetch("/api/track?id=7"); fetch("/style.json");
fetch("/hls/seg0.png");</script>"""

# A player that hides its address, as most big sites do.
PLAYER = b"""<!doctype html><title>Hidden Player</title><meta property="og:video" content="http://HOST/clip.mp4">
<body style="margin:0"><video id=v muted loop style="width:640px;height:360px"></video>
<script>fetch("/clip.mp4?x").then(r => r.blob()).then(b => { v.src = URL.createObjectURL(b); v.play(); });</script>"""

# The same player two frames deep, with another site between, as pages with series have it.
OUTER = b"""<!doctype html><title>Episode 1</title><body style="margin:0;height:2000px"><iframe allowfullscreen style="position:absolute;left:60px;top:200px;width:640px;height:360px;border:0" src="http://127.0.0.1:PORT/nest"></iframe>"""
NEST = b"""<!doctype html><body style="margin:0"><iframe allowfullscreen style="display:block;width:100%;height:360px;border:0" src="http://localhost:PORT/player?framed"></iframe>"""

# A feed like Instagram's: several people's videos on a page whose own address is no video. The page
# grabs the mouse for swiping and closes things when it is pressed, as the real one does.
SLIDE = '<li style="position:absolute;width:400px;transform:translateX(%dpx)"><video muted loop style="width:400px;height:300px"></video></li>'
FEED = ("""<!doctype html><title>Feed</title><style>body{margin:0}article{height:330px;width:400px;position:relative}ul{margin:0;padding:0;list-style:none}</style>
<article><a href="/some.one/">some.one</a><video muted loop style="display:block;width:400px;height:300px"></video><a href="/p/First11/liked_by/">likes</a><a href="/p/First11/"><time>1h</time></a></article>
<article><a href="/shop/">Advert</a><video muted loop style="display:block;width:400px;height:300px"></video></article>
<article><div id=slides style="width:400px;height:300px;overflow:hidden;position:relative"><ul>""" + "".join(SLIDE % (400 * n) for n in range(3))
        + """</ul></div><a href="/p/Third33/"><time>2h</time></a></article><div style="height:900px"></div>
<script>document.body.dataset.pressed = 0; for (const t of ["pointerdown", "mousedown"]) document.addEventListener(t, () => document.body.dataset.pressed++);
slides.scrollLeft = 400;
// Chromium sometimes loses its first connection to this small server.
const clip = (left) => fetch("/clip.mp4?x").then(r => r.blob()).catch(e => { if (!left) throw e; return clip(left - 1); });
clip(3).then(b => { for (const v of document.querySelectorAll("video")) { v.src = URL.createObjectURL(b); } document.querySelector("video").play(); });
for (let n = 0; n < 3; n++) fetch("/clip.mp4?part=" + n + "&bytestart=0&byteend=200000");</script>""").encode()
# Reels: one under the other, no links to them, and an address that stays at the first. Only the page's own data tells them apart.
REELS = ("""<!doctype html><title>Reels</title><style>body{margin:0}#s{height:100vh;overflow-y:scroll;scroll-snap-type:y mandatory}#s>div{height:100vh;scroll-snap-align:start}video{display:block;width:360px;height:90vh}</style><div id=s>"""
         + "".join(f'<div data-code="{c}"><a href="/some.one/reels/">some.one</a><div><video muted loop></video></div></div>' for c in ("Reel1111", "Reel2222", "Reel3333"))
         + """</div><script>for (const d of document.querySelectorAll("[data-code]")) { d.querySelector("video")["__reactFiber$x"] = { memoizedProps: { b: 1 }, return: null };
d.querySelector("video").parentElement["__reactFiber$x"] = { memoizedProps: { a: 1 }, return: { memoizedProps: { queryReference: { code: d.dataset.code } }, return: null } }; }
fetch("/clip.mp4?x").then(r => r.blob()).then(b => { for (const v of document.querySelectorAll("video")) { v.src = URL.createObjectURL(b); v.play(); } });</script>""").encode()
# Where the icons are, top to bottom, including those that are hidden.
ICONS = "[...document.documentElement.children].filter(e => e.style.zIndex === '2147483647').map(h => h.getBoundingClientRect()).filter(r => r.width).map(r => [r.left, r.top, r.width, r.height]).sort((a, b) => a[1] - b[1])"


# The same feed as X would show it. Chromium opens Instagram only over HTTPS, which the local site does not have.
FEED_X = FEED.replace(b"/p/First11/", b"/one/status/1111").replace(b"1111liked_by/", b"1111/likes").replace(b"/p/Third33/", b"/three/status/3333")


# A post on X: the picture lies under a link, so the browser only sees the link.
PHOTOS = b"""<!doctype html><title>Photo</title><body style="margin:0"><img src="http://127.0.0.1:PORT/media/Under1" style="position:absolute;left:50px;top:50px;width:300px;height:200px">
<a id=over href="/one/status/1111/photo/1" style="position:absolute;left:50px;top:50px;width:300px;height:200px">&nbsp;</a>"""


def framed(load, run, icon, move, drag, hit):
    """The button of a player in a frame can leave it, and its cross hides it until the next load."""
    at = lambda *want: lambda: (icon() or [])[:2] == list(want)
    inside = "[...frames[0][0].document.documentElement.children].some(e => e.style.zIndex === '2147483647' && e.getBoundingClientRect().width > 0)"
    load()
    wait_for(at(656, 212), "the button on the player in a frame")
    time.sleep(1.5)
    assert at(656, 212)() and not run(inside), ("two buttons, or it moved", icon())
    drag(672, 228, 300, 116)  # far above the player, all in one pull
    wait_for(at(284, 100), "the button outside the player", 5)
    time.sleep(6)  # longer than a silent frame is kept
    assert at(284, 100)(), icon()
    load()
    wait_for(at(284, 100), "the button at its place after loading again")
    move(300, 116)
    time.sleep(0.3)
    hit(284 + 31, 100 + 1)
    wait_for(lambda: not icon(), "the button to hide", 5)
    time.sleep(3)
    assert not icon() and not run(inside), "it came back by itself"
    load()
    wait_for(at(284, 100), "the button after hiding and loading again")
    run("document.querySelector('iframe').remove()")
    wait_for(lambda: not icon(), "the button to go with its player", 5)
    load()
    wait_for(at(284, 100), "the button once more")


def feed(run, drag, hit, jobs, found, first, third):
    """What both browsers must do on a feed. `run` runs code in the page, `jobs` lists the addresses the app has."""
    icons = lambda: run(ICONS)
    wait_for(lambda: [i[:2] for i in icons()] == [[356, y] for y in (run("document.querySelectorAll('video')[0].getBoundingClientRect().top") + 12, run("document.querySelectorAll('video')[1].getBoundingClientRect().top") + 12, run("document.getElementById('slides').getBoundingClientRect().top") + 12)], "one icon per post")

    def first_line(n):
        """Opens the menu of an icon and presses its first line."""
        x, y = icons()[n][:2]
        hit(x + 16, y + 16)
        box = wait_for(lambda: next((i for i in icons() if i[2] > 200), None), "the menu")
        below = box[1] < y + 5
        time.sleep(0.5)
        box = next(i for i in icons() if i[2] > 200)
        hit(box[0] + 60, (box[1] + 40 if below else box[1]) + 6 + 50 + 18)
        time.sleep(0.5)

    before = set(jobs())
    first_line(0)
    wait_for(lambda: set(jobs()) - before == {first}, "the first post")
    wait_for(lambda: len(icons()) == 3 and all(i[2] == 32 for i in icons()), "the icons again")
    first_line(1)
    time.sleep(1)
    assert len(set(jobs()) - before) == 1, f"the advert sent something: {jobs()}"
    wait_for(lambda: len(icons()) == 3 and all(i[2] == 32 for i in icons()), "the icons again")
    first_line(2)
    wait_for(lambda: set(jobs()) - before == {first, third}, "the third post")
    wait_for(lambda: len(icons()) == 3 and all(i[2] == 32 for i in icons()), "the icons again")
    assert run("document.body.dataset.pressed") == "0", "the page noticed the presses"
    # One quick pull, which leaves the icon with its first step.
    x, y = icons()[0][:2]
    drag(x + 16, y + 16, x - 184, y + 96)
    wait_for(lambda: [round(v) for v in icons()[0][:2]] == [round(x - 200), round(y + 80)], "the icon at its new place", 5)
    assert not [i for i in icons() if i[2] > 200], "letting go opened the menu"
    items = found()
    assert [d for _, d in items].count("Video from " + first.split("//")[1].replace("www.", "").rstrip("/")) == 1 and not [u for u, _ in items if "bytestart" in u], items


class Site(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, code, kind, body, **extra):
        self.send_response(code)
        for k, v in {"Content-Type": kind, "Content-Length": str(len(body)), **extra}.items():
            self.send_header(k.replace("_", "-"), v)
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.do_GET()

    def do_GET(self):
        path = self.path.split("?")[0]
        agent = "Snifang" if self.headers.get("Accept-Encoding") == "identity" else "browser"
        HITS.append((path, agent, self.headers.get("Cookie"), self.headers.get("Referer")))
        if path == "/":
            return self.reply(200, "text/html", PAGE)
        if path == "/feed":
            return self.reply(200, "text/html; charset=utf-8", FEED if "instagram" in self.headers["Host"] else FEED_X)
        if path.startswith("/reels/"):
            return self.reply(200, "text/html; charset=utf-8", REELS)
        if path in ("/outer", "/nest"):
            return self.reply(200, "text/html", (OUTER if path == "/outer" else NEST).replace(b"PORT", str(self.server.server_port).encode()))
        if path == "/player":
            return self.reply(200, "text/html", PLAYER.replace(b"HOST", self.headers["Host"].encode()).replace(b"Hidden", b"Framed" if "framed" in self.path else b"Hidden"))
        if path.startswith("/get/"):
            if "pass=ok" not in (self.headers.get("Cookie") or "") or not self.headers.get("Referer"):
                return self.reply(403, "text/plain", b"no")
            return self.reply(200, "application/octet-stream", REPORT, Content_Disposition="attachment")
        if path.startswith("/once/"):
            if sum(h[0] == path for h in HITS) > 1:
                return self.reply(403, "text/plain", b"used")
            return self.reply(200, "application/zip", REPORT)
        if path.startswith("/addon/"):
            return self.reply(200, "application/x-xpinstall", REPORT)
        if path == "/photos":
            return self.reply(200, "text/html", PHOTOS.replace(b"PORT", str(self.server.server_port).encode()))
        if path == "/media/Under1":
            return self.reply(200, "image/jpeg", REPORT)
        if path.startswith("/form/"):
            # Asked for without the form, it gives some other file.
            return self.reply(200, "application/zip", REPORT if self.command == "POST" else b"PK something else")
        if path.startswith("/wall/"):
            if "Mozilla" in self.headers.get("User-Agent", "") and agent == "browser":
                return self.reply(200, "application/zip", REPORT)
            return self.reply(200, "text/html", b"<h1>Are you human?</h1>")
        if path in FILES:
            return self.reply(200, *FILES[path])
        self.reply(404, "text/plain", b"")


class Zen:
    """Just enough of Firefox's remote control protocol."""

    def __init__(self, port):
        for _ in range(200):
            try:
                self.s = socket.create_connection(("127.0.0.1", port))
                break
            except OSError:
                time.sleep(0.1)
        self.f = self.s.makefile("rb")
        self.n = 0
        self.read()

    def read(self):
        size = b""
        while (c := self.f.read(1)) != b":":
            assert c, "Zen closed the connection"
            size += c
        return json.loads(self.f.read(int(size)))

    def do(self, name, **args):
        self.n += 1
        raw = json.dumps([0, self.n, name, args]).encode()
        self.s.sendall(str(len(raw)).encode() + b":" + raw)
        _, _, error, result = self.read()
        assert not error, f"{name}: {error and error['message']}"
        return result

    def js(self, code, *args):
        return self.do("WebDriver:ExecuteScript", script=code, args=list(args), sandbox="default")["value"]

    def chrome(self, code):
        self.do("Marionette:SetContext", value="chrome")
        try:
            return self.do("WebDriver:ExecuteScript", script=code, args=[])["value"]
        finally:
            self.do("Marionette:SetContext", value="content")


def make_media(folder):
    run = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=640x360:r=25:d=6", "-f", "lavfi", "-i", "sine=d=6"]
    subprocess.run([*run, "-c:v", "libx264", "-preset", "ultrafast", "-c:a", "aac", "-movflags", "faststart", "clip.mp4"], cwd=folder, check=True)
    subprocess.run([*run[:3], "-i", "clip.mp4", "-c", "copy", "-f", "hls", "-hls_time", "2", "-hls_segment_filename", "seg%d.ts", "list.m3u8"], cwd=folder, check=True)
    subprocess.run([*run[:3], "-f", "lavfi", "-i", "sine=d=12", "-b:a", "128k", "track.mp3"], cwd=folder, check=True)
    subprocess.run([*run[:3], "-f", "lavfi", "-i", "color=red:s=8x8:d=1", "-frames:v", "1", "logo.png"], cwd=folder, check=True)
    logo = (folder / "logo.png").read_bytes()
    text = (folder / "list.m3u8").read_text()
    FILES["/data/list.txt"] = ("text/plain", re.sub(r"seg(\d+)\.ts", r"/hls/seg\1.png", text).encode())
    FILES["/cover.png"] = ("image/png", re.sub(r"seg(\d+)\.ts", r"/hls2/seg\1.jpg", text).encode())
    for f in folder.glob("seg*.ts"):
        FILES[f"/hls/{f.stem}.png"] = ("image/png", f.read_bytes())
        # The nastier trick: a real picture glued in front of the video.
        FILES[f"/hls2/{f.stem}.jpg"] = ("image/jpeg", logo + f.read_bytes())
    FILES["/clip.dat"] = ("application/octet-stream", (folder / "clip.mp4").read_bytes())
    FILES["/clip.mp4"] = ("video/mp4", FILES["/clip.dat"][1])
    FILES["/api/track"] = ("application/octet-stream", (folder / "track.mp3").read_bytes())
    FILES["/logo.png"] = ("image/png", logo)
    FILES["/style.json"] = ("application/json", b"{}")


def wait_for(check, what, seconds=25):
    end = time.time() + seconds
    while time.time() < end:
        if got := check():
            return got
        time.sleep(0.15)
    raise AssertionError(f"timed out: {what}; site saw {[h[:2] for h in HITS[-5:]]}")


def main():
    exe = pathlib.Path(sys.argv[1]).resolve()
    # The packed extension is installed for good, the folder only until Zen closes.
    addon = pathlib.Path(sys.argv[2]).resolve() if len(sys.argv) > 2 and sys.argv[2].endswith(".xpi") else pathlib.Path(__file__).resolve().parent.parent / "extension"
    zen_exe = r"C:\Program Files\Mozilla Firefox\firefox.exe" if "--firefox" in sys.argv else r"C:\Program Files\Zen Browser\zen.exe"
    root = pathlib.Path(tempfile.mkdtemp(prefix="snif-zen-"))
    home, profile, media, saved = (root / n for n in ("home", "profile", "media", "browser"))
    for d in (home / "Snifang", profile, media, saved):
        d.mkdir(parents=True)
    make_media(media)
    site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
    site.daemon_threads = True
    site.handle_error = lambda *a: None
    threading.Thread(target=site.serve_forever, daemon=True).start()
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    prefs = {
        "marionette.port": port, "media.volume_scale": "0.0", "xpinstall.signatures.required": False, "browser.download.folderList": 2, "browser.download.dir": str(saved),
        "browser.download.useDownloadDir": True, "browser.shell.checkDefaultBrowser": False, "media.autoplay.default": 0, "full-screen-api.allow-trusted-requests-only": False, "full-screen-api.warning.timeout": 0,
        "network.dns.localDomains": "test.instagram.com,test.x.com", "network.stricttransportsecurity.preloadlist": False, "dom.security.https_first": False,
        "zen.welcome-screen.seen": True, "app.update.enabled": False, "datareporting.policy.dataSubmissionEnabled": False,
        "toolkit.telemetry.enabled": False, "browser.safebrowsing.downloads.enabled": False, "extensions.update.enabled": False,
    }
    (profile / "user.js").write_text("".join(f"user_pref({json.dumps(k)}, {json.dumps(v)});\n" for k, v in prefs.items()))
    host = home / "host.json"
    host.write_text(json.dumps({"name": "app.snifang.bridge", "description": "Snifang", "path": str(exe), "type": "stdio", "allowed_extensions": [ID]}))
    try:
        before = winreg.QueryValue(winreg.HKEY_CURRENT_USER, KEY)
    except OSError:
        before = None
    env = {**os.environ, "LOCALAPPDATA": str(home), "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1", "SNIFANG_TEST": "1"}
    if "--youtube" not in sys.argv and "--x" not in sys.argv:
        env["HTTPS_PROXY"] = "http://127.0.0.1:1"  # what yt-dlp asks real sites for must not get out
    (home / "Snifang" / "settings.json").write_text(json.dumps({"folder": str(home / "got").replace("\\", "/"), "accent": 0x2563EB, "welcomed": True}))
    got = home / "got"
    window = zen = None
    bad = 0
    try:
        winreg.SetValue(winreg.HKEY_CURRENT_USER, KEY, winreg.REG_SZ, str(host))
        window = subprocess.Popen([exe], env=env, startupinfo=HIDDEN)
        zen = subprocess.Popen([zen_exe, "--headless", "--no-remote", "--marionette", "--profile", str(profile)],
                               env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        z = Zen(port)
        z.do("WebDriver:NewSession", capabilities={"alwaysMatch": {"pageLoadStrategy": "normal"}})
        z.do("Addon:Install", path=str(addon), temporary=addon.is_dir())
        uuid = wait_for(lambda: z.chrome(f"return WebExtensionPolicy.getByID('{ID}')?.mozExtensionHostname"), "the extension to start")
        time.sleep(1)
        # Zen starts on an empty tab that it hides from extensions, so use a normal one.

        def new_tab():
            # While Zen is still starting, its first tab can be replaced under us.
            try:
                z.do("WebDriver:SwitchToWindow", handle=z.do("WebDriver:GetWindowHandles")[0])
                return z.do("WebDriver:NewWindow", type="tab")["handle"]
            except AssertionError:
                return None

        page = wait_for(new_tab, "a new tab")
        z.do("WebDriver:SwitchToWindow", handle=page)
        z.do("WebDriver:Navigate", url=f"http://127.0.0.1:{site.server_port}/")
        popup = z.do("WebDriver:NewWindow", type="tab")["handle"]
        tab = 0

        def found():
            z.do("WebDriver:SwitchToWindow", handle=popup)
            z.do("WebDriver:Navigate", url=f"moz-extension://{uuid}/popup.html?tab={tab}")
            time.sleep(0.3)
            return z.js("return [...document.querySelectorAll('li')].map(l => [l.querySelector('.name').title, l.querySelector('.detail').textContent])")

        def check(name, test):
            nonlocal bad
            # YouTube changes without notice and needs the internet, so it is checked on its own.
            if ("--youtube" in sys.argv) != (test is youtube) or ("--x" in sys.argv) != (test is real_photo):
                return
            try:
                test()
                print("PASS", name, flush=True)
            except Exception as e:
                bad += 1
                print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
                if isinstance(e, OSError):
                    time.sleep(1)
                    print(f"    Zen's exit code: {zen.poll()}", flush=True)

        def look():
            # Tabs are numbered from 1; the page is whichever one has finds.
            nonlocal tab
            tab = tab % 5 + 1
            if len(found()) < 4:
                return False
            return True

        def sniffing():
            wait_for(look, "four finds", 15)
            items = {u.split("/", 3)[3]: d for u, d in found()}
            want = {"data/list.txt": "Video stream", "cover.png": "Video stream", "clip.dat": "video", "api/track?id=7": "audio"}
            assert items.keys() == want.keys() and all(items[k].startswith(want[k]) for k in want), items

        def stream(path):
            found()
            old = set(got.glob("*.mp4"))
            z.js("const l = [...document.querySelectorAll('li')].find(l => l.querySelector('.name').title.endsWith(arguments[0])); l.querySelector('button').click()", path)
            f = wait_for(lambda: set(got.glob("*.mp4")) - old, "video file").pop()

            def plays():
                # The file shows up before glued-in pictures are taken out of it.
                out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration:stream=codec_type", "-of", "csv=p=0", f], capture_output=True, text=True).stdout.split()
                return sorted(out[:2]) == ["audio", "video"] and 5 < float(out[2]) < 7.5

            wait_for(plays, "video with sound", 10)

        def click(link):
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.js("document.getElementById(arguments[0]).click()", link)

        def same(f):
            return f.exists() and hashlib.sha256(f.read_bytes()).digest() == hashlib.sha256(REPORT).digest()

        def taken(link, name):
            click(link)
            wait_for(lambda: same(got / name), f"{name} in the app")
            time.sleep(0.5)
            assert not list(saved.iterdir()), f"the browser saved it too: {list(saved.iterdir())}"

        def left(link, name):
            click(link)
            wait_for(lambda: same(saved / name), f"{name} in the browser")
            assert not (got / name).exists()
            for _ in range(20):
                try:
                    (saved / name).unlink()
                    break
                except PermissionError:
                    time.sleep(0.2)

        def answered():
            left("form", "answer.zip")
            time.sleep(4)  # the app would come a little later than the browser
            assert not (got / "answer.zip").exists(), "asked again without the form"

        def move(x, y, *then):
            for left in range(20, -1, -1):
                try:
                    return z.do("WebDriver:PerformActions", actions=[{"type": "pointer", "id": "mouse", "actions": [{"type": "pointerMove", "x": int(x), "y": int(y)}, *then]}])
                except AssertionError as e:
                    # While a page is being rebuilt there is nothing to point at, and nothing was clicked.
                    if "Failed to dispatch" not in str(e) or not left:
                        raise
                    time.sleep(0.25)

        def hit(x, y, again=None):
            """A real click, made only once the button is really under the mouse. `again` finds it anew when the page moved it."""
            def there():
                nonlocal x, y
                try:
                    if again:
                        x, y = again() or (x, y)
                    move(x, y)
                except AssertionError:
                    return False  # the page is being rebuilt right now
                return z.js("return document.elementFromPoint(arguments[0], arguments[1])?.style.zIndex === '2147483647'", int(x), int(y))

            wait_for(there, "the button under the mouse", 12)
            move(x, y, {"type": "pointerDown", "button": 0}, {"type": "pointerUp", "button": 0})

        def pick(left, top, row, rows):
            """Clicks a line of the open menu once all its lines are there."""
            full = 32 + 8 + 12 + 50 + 36 * rows
            wait_for(lambda: z.js("return document.documentElement.lastElementChild.getBoundingClientRect().height") >= full, "the list of qualities", 20)
            (pathlib.Path(sys.argv[1]).parent / "menu.png").write_bytes(base64.b64decode(z.do("WebDriver:TakeScreenshot", full=False, hash=False)["value"]))
            b = z.js("const b = document.documentElement.lastElementChild.getBoundingClientRect(); return [b.left, b.top]")
            hit(b[0] + 60, b[1] + 32 + 8 + 6 + 50 + 36 * row + 18)

        def still():
            """The icon without any mouse movement."""
            return z.js("const h = [...document.documentElement.children].findLast(e => e.style.zIndex === '2147483647'), b = h?.getBoundingClientRect(); return b?.width ? [b.left, b.top, b.width, b.height] : null")

        def movable():
            """The icon shows by itself, hides in fullscreen, and stays where it is dragged."""
            url = f"http://127.0.0.1:{site.server_port}/player"
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url=url)
            b = wait_for(still, "the icon")
            assert b == [596, 12, 32, 32], b
            z.js("document.getElementById('v').pause(); document.getElementById('v').requestFullscreen()")
            wait_for(lambda: z.js("return !!document.fullscreenElement"), "fullscreen")
            wait_for(lambda: not still(), "the icon to hide in fullscreen", 3)
            z.js("document.exitFullscreen()")
            wait_for(lambda: still() == b, "the icon after fullscreen")
            move(612, 28, {"type": "pointerDown", "button": 0}, *({"type": "pointerMove", "x": 612 - 10 * n, "y": 28 + 4 * n, "duration": 15} for n in range(1, 21)), {"type": "pointerUp", "button": 0})
            wait_for(lambda: still() == [396, 92, 32, 32], "the icon at its new place", 5)
            z.do("WebDriver:Navigate", url=url)
            b = wait_for(still, "the icon after a reload")
            assert b == [396, 92, 32, 32], b

        def shaped():
            """The sliders on the settings page change the icon on a page that is already open."""
            def slide(**to):
                z.do("WebDriver:SwitchToWindow", handle=popup)
                z.do("WebDriver:Navigate", url=f"moz-extension://{uuid}/options.html")
                wait_for(lambda: z.js("return !!document.getElementById('round')"), "the sliders")
                for name, value in to.items():
                    z.js("const e = document.getElementById(arguments[0]); e.value = arguments[1]; e.dispatchEvent(new Event('input')); e.dispatchEvent(new Event('change'))", name, value)
                look = z.js("const c = getComputedStyle(document.querySelector('.square')); return [c.width, c.borderTopLeftRadius]")
                z.do("WebDriver:SwitchToWindow", handle=page)
                return look

            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url=f"http://127.0.0.1:{site.server_port}/player")
            wait_for(lambda: still() == [596, 12, 32, 32], "the icon")
            assert slide(size=24, round=0) == ["24px", "12px"]
            wait_for(lambda: still() == [604, 12, 24, 24], "a smaller icon", 5)
            assert slide(size=32, round=42) == ["32px", "2.56px"]
            wait_for(lambda: still() == [596, 12, 32, 32], "the usual icon", 5)

        def qualities():
            old = set(got.glob("*"))
            b = still()
            hit(b[0] + 16, b[1] + 16)
            # Best, audio, 4K, 1440p, 1080p, 720p, 480p, all.
            pick(b[0], b[1], 5, 8)
            f = wait_for(lambda: [f for f in set(got.glob("*")) - old if f.is_file()], "the video", 30)[0]
            assert " 720p." in f.name, f.name

        def press(url, ready):
            """Opens a page, waits for the button on its player and clicks it with a real mouse event."""
            old = set(got.glob("*"))
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url=url)
            z.js(ready)
            find = ("const h = document.documentElement.lastElementChild; const b = h.getBoundingClientRect();"
                    "return h.style.zIndex === '2147483647' && b.width ? [b.left + 16, b.top + 16] : null")

            def spot():
                move(320, 200)
                move(330, 210)
                # Nobody clicks a button that is still moving.
                before = z.js(find)
                time.sleep(0.6)
                return before if before == z.js(find) else None

            x, y = wait_for(spot, "the button")
            if "--youtube" in sys.argv:
                shot = z.do("WebDriver:TakeScreenshot", full=False, hash=False)["value"]
                (pathlib.Path(sys.argv[1]).parent / "button.png").write_bytes(base64.b64decode(shot))
            hit(x, y, spot)
            pick(0, 0, 0, 2 if "--youtube" not in sys.argv else 4)
            if "--youtube" in sys.argv:
                time.sleep(1.5)
                (pathlib.Path(sys.argv[1]).parent / "after.png").write_bytes(base64.b64decode(z.do("WebDriver:TakeScreenshot", full=False, hash=False)["value"]))
            return wait_for(lambda: [f for f in set(got.glob("*")) - old if f.is_file()], "the video", 30)[0]

        def drag(x, y, to_x, to_y):
            move(x, y)
            move(x, y, {"type": "pointerDown", "button": 0}, {"type": "pointerMove", "x": int(to_x), "y": int(to_y), "duration": 0}, {"type": "pointerUp", "button": 0})

        def in_frames():
            def hover(x, y):
                move(x, y)
                time.sleep(0.3)
                (pathlib.Path(sys.argv[1]).parent / "cross.png").write_bytes(base64.b64decode(z.do("WebDriver:TakeScreenshot", full=False, hash=False)["value"]))

            def load():
                z.do("WebDriver:SwitchToWindow", handle=page)
                z.do("WebDriver:Navigate", url=f"http://localhost:{site.server_port}/outer")

            framed(load, lambda code: z.js("return " + code), still, hover, drag, hit)
            old = set(got.glob("*"))
            b = still()
            hit(b[0] + 16, b[1] + 16)
            pick(b[0], b[1], 0, 2)
            f = wait_for(lambda: [f for f in set(got.glob("*")) - old if f.is_file()], "the video", 30)[0]
            assert f.stat().st_size > 1_000_000, f

        def show(url):
            """Opens a page with videos. Now and then the browser itself loads none of them, and then it gets another try."""
            for _ in range(4):
                z.do("WebDriver:Navigate", url=url)
                with contextlib.suppress(AssertionError):
                    return wait_for(lambda: z.js("return [...document.querySelectorAll('video')].some((v) => v.readyState > 0)"), "a video", 6)
            raise AssertionError("the browser loads no videos")

        def feeds():
            z.do("WebDriver:SwitchToWindow", handle=page)
            show(f"http://test.instagram.com:{site.server_port}/feed")

            def listed():
                nonlocal tab
                for tab in range(1, 9):
                    items = found()
                    if any("instagram" in d for _, d in items):
                        return items
                return []

            feed(lambda code: z.js("return " + code), drag, hit, lambda: [j["url"] for j in json.loads((home / "Snifang" / "downloads.json").read_text("utf-8"))] if (home / "Snifang" / "downloads.json").exists() else [], listed,
                 "https://www.instagram.com/p/First11/", "https://www.instagram.com/p/Third33/?img_index=2")

        def reels():
            z.do("WebDriver:SwitchToWindow", handle=page)
            show(f"http://test.instagram.com:{site.server_port}/reels/Reel1111/")
            jobs = lambda: [j["url"] for j in json.loads((home / "Snifang" / "downloads.json").read_text("utf-8"))]
            for n, code in ((0, "Reel1111"), (1, "Reel2222"), (2, "Reel3333"), (1, "Reel2222")):
                z.js("document.getElementById('s').scrollTo({ top: innerHeight * arguments[0], behavior: 'instant' })", n)
                at = lambda: z.js("const v = document.querySelectorAll('video')[arguments[0]].getBoundingClientRect(); return [v.right - 44, v.top + 12]", n)
                b = wait_for(lambda: (i := z.js("return " + ICONS)) and len(i) == 1 and abs(i[0][0] - at()[0]) < 2 and abs(i[0][1] - at()[1]) < 30 and i[0], f"one button, on reel {n + 1}")
                if any(code in j for j in jobs()):
                    continue  # back at one it has already
                before = len(jobs())
                hit(b[0] + 16, b[1] + 16)
                menu = wait_for(lambda: next((i for i in z.js("return " + ICONS) if i[2] > 200), None), "the menu")
                hit(menu[0] + 60, menu[1] + 32 + 8 + 6 + 50 + 18)
                wait_for(lambda: len(jobs()) > before, "the download", 10)
                assert jobs()[-1] == f"https://www.instagram.com/p/{code}/", (code, jobs()[-1])
                wait_for(lambda: [i[2] for i in z.js("return " + ICONS)] == [32], "the small button again", 10)

        def connected():
            """The extension finds the app by itself, takes its color and shows the welcome page."""
            z.do("WebDriver:SwitchToWindow", handle=popup)
            z.do("WebDriver:Navigate", url=f"moz-extension://{uuid}/welcome.html")
            state = lambda: z.js("return [document.getElementById('link').className, getComputedStyle(document.getElementById('done')).backgroundColor]")
            wait_for(lambda: state() == ["link on", "rgb(37, 99, 235)"], "a connection in the app's color")
            assert (home / "Snifang" / "browser.seen").exists()
            opened = []
            for h in z.do("WebDriver:GetWindowHandles"):
                z.do("WebDriver:SwitchToWindow", handle=h)
                opened.append(z.js("return location.pathname"))
            assert opened.count("/welcome.html") == 2, opened

        def addon_left():
            click("addon")
            wait_for(lambda: [h for h in HITS if h[0] == "/addon/tool.xpi"], "the add-on")
            time.sleep(4)  # the app would come a little later
            assert {h[1] for h in HITS if h[0] == "/addon/tool.xpi"} == {"browser"} and not (got / "tool.xpi").exists(), "the app took it"

        def menu_link(x, y):
            """A right click, and then the line of the extension in the browser's own menu."""
            z.do("WebDriver:PerformActions", actions=[{"type": "pointer", "id": "r", "parameters": {"pointerType": "mouse"}, "actions": [
                {"type": "pointerMove", "x": x, "y": y, "duration": 0}, {"type": "pointerDown", "button": 2}, {"type": "pointerUp", "button": 2}]}])
            item = "[...document.querySelectorAll('#contentAreaContextMenu menuitem')].find(m => m.label === 'Download link with Snifang')"
            wait_for(lambda: z.chrome(f"return !!{item}"), "the menu")
            z.chrome(f"const m = {item}; m.closest('menupopup').activateItem(m)")

        def photo():
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url=f"http://test.x.com:{site.server_port}/photos")
            time.sleep(1)
            menu_link(200, 150)
            wait_for(lambda: same(got / "Under1.jpg"), "the picture")

        def real_photo():
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url="https://x.com/TheEllenShow/status/440322224407314432")
            spot = "const i = [...document.images].find(i => /pbs.twimg.com.media/.test(i.src)); if (!i) return null; i.scrollIntoView({ block: 'center' }); const r = i.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]"
            wait_for(lambda: z.js(spot), "the picture on X")
            time.sleep(2)
            menu_link(*map(int, z.js(spot)))
            f = wait_for(lambda: list(got.glob("BhxWutnCEAAtEQ6*.jpg")), "the picture")[0]
            assert f.read_bytes()[:2] == b"\xff\xd8" and f.stat().st_size > 200_000, f.stat().st_size
            print("    got", f.name, f.stat().st_size)

        def button():
            f = press(f"http://127.0.0.1:{site.server_port}/player", "")
            assert f.stat().st_size > 1_000_000, f

        def youtube():
            z.do("WebDriver:SwitchToWindow", handle=page)
            z.do("WebDriver:Navigate", url="https://www.youtube.com/robots.txt")
            z.do("WebDriver:AddCookie", cookie={"name": "SOCS", "value": "CAI", "domain": ".youtube.com", "path": "/", "secure": True})
            f = press("https://www.youtube.com/watch?v=jNQXAC9IVRw", "document.querySelector('video')?.play()")
            print("    got", f.name, f.stat().st_size)

            def listed():
                nonlocal tab
                tab = tab % 8 + 1
                return any(d == "Video on this page" for _, d in found())

            wait_for(listed, "the video in the popup", 15)

        check("connects by itself, with a welcome page and the app's color", connected)
        check("finds disguised streams, video and audio, and nothing else", sniffing)
        check("downloads a playlist disguised as .txt", lambda: stream("list.txt"))
        check("downloads a playlist disguised as .png with pictures glued to its pieces", lambda: stream("cover.png"))
        check("takes over a file that needs cookies and referrer", lambda: taken("file", "report.zip"))
        check("takes over a link with a download attribute", lambda: taken("named", "notes.txt"))
        check("leaves a link that works once to the browser", lambda: left("once", "ticket.zip"))
        check("leaves a file behind a human check to the browser", lambda: left("human", "locked.zip"))
        check("leaves the answer to a form to the browser", answered)
        check("leaves an add-on to the browser, which installs it", addon_left)
        check("right click on a picture of X under its link", photo)
        check("button on a player that hides its address", button)
        check("the icon's size and shape can be changed", shaped)
        check("the icon shows by itself, hides in fullscreen and stays where it is dragged", movable)
        check("a quality picked from the list", qualities)
        check("a player in a frame: its button leaves the player, hides and downloads", in_frames)
        check("reels: one button, for the reel on show", reels)
        check("a feed: each video's own post, and quick pulls", feeds)
        check("button on a real YouTube video", youtube)
        check("right click on a real picture on X", real_photo)
        print("all passed" if not bad else f"{bad} failed; files in {root}")
        try:
            z.do("Marionette:Quit", flags=["eForceQuit"])
        except (AssertionError, OSError):
            pass
    finally:
        if before is None:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, KEY)
        else:
            winreg.SetValue(winreg.HKEY_CURRENT_USER, KEY, winreg.REG_SZ, before)
        for p in (zen, window):
            if p and p.poll() is None:
                try:
                    p.wait(5 if p is zen else 0)
                except subprocess.TimeoutExpired:
                    subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
                    p.wait()
    if not bad:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
