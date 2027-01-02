"""Runs the Chromium extension in a real, hidden browser with a throwaway profile, against a local site.

Usage: python -I tests/chromium.py build/snifang.exe [browser.exe] [--store] [--youtube]
Without a browser it uses Chrome. --store tests dist/catalog/snifang-chrome-store.zip, which has to
leave YouTube alone. Needs ffmpeg and yt-dlp. Puts the browsers' registry entries back afterwards.
"""
import base64
import hashlib
import http.server
import json
import msvcrt
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import winreg
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from zen import FILES, HIDDEN, HITS, PAGE, REPORT, Site, feed, framed, make_media, wait_for  # noqa: E402

BROWSER = next((a for a in sys.argv[2:] if a.lower().endswith(".exe")), r"C:\Program Files\Google\Chrome\Application\chrome.exe")
# Each browser only gets the entry it reads. Brave reads Chrome's, so don't test those two at once.
PLACE = {"msedge.exe": r"Microsoft\Edge", "chrome.exe": r"Google\Chrome", "brave.exe": r"Google\Chrome"}.get(pathlib.Path(BROWSER).name.lower(), "Chromium")
KEYS = [rf"Software\{PLACE}\NativeMessagingHosts\app.snifang.bridge"]
YOUTUBE = "--youtube" in sys.argv
STORE = "--store" in sys.argv
# Chromium hides what pictures load, so the disguised playlist is asked for as a player would.
START = PAGE.replace(b"<img src=/cover.png>", b"").replace(b'fetch("/api/track?id=7");', b"""fetch("/cover.png").then(r => r.blob());
const x = new XMLHttpRequest(); x.open("GET", "/api/track?id=7"); x.responseType = "arraybuffer"; x.send();
fetch("/hls2/seg0.jpg"); fetch("/piece.mp4"); fetch("/post", { method: "POST" });""")


class Page(Site):
    def do_GET(self):
        if self.path == "/":
            HITS.append(("/", "browser", None, None))
            return self.reply(200, "text/html", START)
        super().do_GET()

    def do_POST(self):
        self.reply(200, "video/mp4", b"x" * 200_000)


class Browser:
    """The browser's remote control protocol over two pipes, so no port is open."""

    def __init__(self, exe, profile, env, *flags):
        (theirs, self.out), (self.into, back) = os.pipe(), os.pipe()
        handles = [msvcrt.get_osfhandle(h) for h in (theirs, back)]
        for h in handles:
            os.set_handle_inheritable(h, True)
        look = subprocess.STARTUPINFO(dwFlags=HIDDEN.dwFlags, wShowWindow=HIDDEN.wShowWindow, lpAttributeList={"handle_list": handles})
        self.process = subprocess.Popen([exe, "--headless=new", "--mute-audio", "--no-first-run", "--no-default-browser-check", f"--user-data-dir={profile}",
                                         "--remote-debugging-pipe", f"--remote-debugging-io-pipes={handles[0]},{handles[1]}", "--enable-unsafe-extension-debugging",
                                         "--autoplay-policy=no-user-gesture-required", "--window-size=1280,900", *flags, "about:blank"], env=env, startupinfo=look, close_fds=True)
        os.close(theirs)
        os.close(back)
        self.n = 0
        self.answers = {}
        self.came = threading.Condition()
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        rest = b""
        while part := os.read(self.into, 1 << 16):
            *whole, rest = (rest + part).split(b"\0")
            with self.came:
                for m in map(json.loads, whole):
                    if "id" in m:
                        self.answers[m["id"]] = m
                self.came.notify_all()

    def do(self, method, session=None, **params):
        self.n += 1
        n = self.n
        os.write(self.out, json.dumps({"id": n, "method": method, "params": params, **({"sessionId": session} if session else {})}).encode() + b"\0")
        with self.came:
            assert self.came.wait_for(lambda: n in self.answers, 20), f"{method}: no answer"
            m = self.answers.pop(n)
        assert "error" not in m, f"{method}: {m.get('error')}"
        return m["result"]

    def attach(self, target):
        return self.do("Target.attachToTarget", targetId=target, flatten=True)["sessionId"]

    def targets(self, kind):
        return [t for t in self.do("Target.getTargets")["targetInfos"] if t["type"] == kind]


def js(b, session, code):
    r = b.do("Runtime.evaluate", session, expression=code, awaitPromise=True, returnByValue=True)
    assert "exceptionDetails" not in r, r["exceptionDetails"]
    return r["result"].get("value")


def keys_now():
    out = {}
    for key in KEYS:
        try:
            out[key] = winreg.QueryValue(winreg.HKEY_CURRENT_USER, key)
        except OSError:
            out[key] = None
    return out


def missing_parents():
    out = []
    for key in KEYS:
        parts = key.split("\\")
        for n in range(len(parts) - 1, 1, -1):
            try:
                winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, "\\".join(parts[:n])))
            except OSError:
                out.append("\\".join(parts[:n]))
    return sorted(set(out), key=len, reverse=True)


def main():
    exe = pathlib.Path(sys.argv[1]).resolve()
    root = pathlib.Path(tempfile.mkdtemp(prefix="snif-chromium-"))
    home, profile, media, saved = (root / n for n in ("home", "profile", "media", "browser"))
    addon = root / "store" if STORE else home / "Snifang" / "chrome-extension"
    for d in (addon, home / "Snifang", profile / "Default", media, saved):
        d.mkdir(parents=True, exist_ok=True)
    make_media(media)
    subprocess.run(["ffmpeg", "-v", "error", "-i", "clip.mp4", "-c", "copy", "-movflags", "frag_keyframe+empty_moov+default_base_moof", "whole.mp4"], cwd=media, check=True)
    whole = (media / "whole.mp4").read_bytes()
    FILES["/piece.mp4"] = ("video/mp4", whole[whole.index(b"moof") - 4:])  # a later piece that calls itself a video
    FILES["/post"] = ("video/mp4", b"")
    (profile / "Default" / "Preferences").write_text(json.dumps({"download": {"default_directory": str(saved), "prompt_for_download": False}, "profile": {"default_content_setting_values": {"automatic_downloads": 1}}, "extensions": {"ui": {"developer_mode": True}}}))
    site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Page)
    site.daemon_threads = True
    site.handle_error = lambda *a: None
    threading.Thread(target=site.serve_forever, daemon=True).start()
    address = f"http://127.0.0.1:{site.server_port}"
    env = {**os.environ, "LOCALAPPDATA": str(home), "SNIFANG_TEST": "1"}
    if not YOUTUBE:
        env["HTTPS_PROXY"] = "http://127.0.0.1:1"  # what yt-dlp asks real sites for must not get out
    (home / "Snifang" / "settings.json").write_text(json.dumps({"folder": str(home / "got").replace("\\", "/"), "accent": 0x2563EB, "welcomed": True}))
    got = home / "got"
    if STORE:
        with zipfile.ZipFile(ROOT / "dist" / "catalog" / "snifang-chrome-store.zip") as z:
            z.extractall(addon)
        # The store names its edition. The app only listens to names it knows, so here it gets ours.
        m = json.loads((addon / "manifest.json").read_text("utf-8"))
        assert "key" not in m, "the store refuses a key"
        key = json.loads((ROOT / "extension-chromium" / "manifest.json").read_text("utf-8"))["key"]
        (addon / "manifest.json").write_text(json.dumps({**m, "key": key}))
    else:
        # What an older app left behind. The new app has to replace it, and the browser to notice.
        for d in ("extension", "extension-chromium"):
            for f in (ROOT / d).iterdir():
                if f.is_file():
                    shutil.copy2(f, addon / ("shared-look.js" if d == "extension" and f.name == "look.js" else f.name))
        m = json.loads((addon / "manifest.json").read_text("utf-8"))
        (addon / "manifest.json").write_text(json.dumps({**m, "version": "0.5.9"}))
    before, parents = keys_now(), missing_parents()
    window = b = None
    bad = 0
    try:
        window = subprocess.Popen([exe], env=env, startupinfo=HIDDEN)
        b = Browser(BROWSER, profile, env, "--host-resolver-rules=MAP test.x.com 127.0.0.1", "--no-proxy-server")
        host = home / "host.json"
        host.write_text(json.dumps({"name": "app.snifang.bridge", "description": "Snifang", "path": str(exe), "type": "stdio", "allowed_origins": ["chrome-extension://ojnlkbkeikdkkhncknngmkohplmlgaca/"]}))
        for key in KEYS:
            winreg.SetValue(winreg.HKEY_CURRENT_USER, key, winreg.REG_SZ, str(host))
        ident = b.do("Extensions.loadUnpacked", path=str(addon))["id"]
        pages = f"chrome-extension://{ident}/"

        def worker(code):
            for t in b.targets("service_worker"):
                if t["url"].startswith(pages):
                    try:
                        return js(b, b.attach(t["targetId"]), code)
                    except AssertionError:
                        return None  # it is just starting or stopping

        target = b.do("Target.createTarget", url="about:blank")["targetId"]
        page = b.attach(target)
        popup = None
        tab = 0

        def go(session, url):
            b.do("Page.bringToFront", session)
            b.do("Page.navigate", session, url=url)
            wait_for(lambda: js(b, session, f"document.readyState === 'complete' && location.href.startsWith({json.dumps(url.split('?')[0])})"), url)

        def check(name, test, online=False):
            nonlocal bad
            if YOUTUBE != online:
                return
            try:
                test()
                print("PASS", name, flush=True)
            except Exception as e:
                bad += 1
                if test is connected:
                    raise  # nothing else can work
                print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
                if popup:
                    print("    downloads:", js(b, popup, "chrome.downloads.search({}).then(l => l.map(d => [d.finalUrl, d.state, d.error, d.danger, d.paused, d.filename]))"), flush=True)

        def connected():
            nonlocal popup, tab
            if not STORE:
                wait_for(lambda: json.loads((addon / "manifest.json").read_text("utf-8"))["version"] != "0.5.9", "new files in the folder")
                wait_for(lambda: worker("chrome.runtime.getManifest().version") not in (None, "0.5.9"), "the browser to load the new version")
            wait_for(lambda: any(t["url"] == pages + "welcome.html" for t in b.targets("page")), "the welcome page")
            popup = b.attach(b.do("Target.createTarget", url="about:blank")["targetId"])
            go(popup, pages + "welcome.html")
            state = "[document.getElementById('link').className, getComputedStyle(document.getElementById('done')).backgroundColor]"
            wait_for(lambda: js(b, popup, state) == ["link on", "rgb(37, 99, 235)"], "a connection in the app's color")
            assert (home / "Snifang" / "browser.seen").exists()
            go(page, address + "/")
            tab = js(b, popup, f"chrome.tabs.query({{}}).then(l => l.find(t => t.url.startsWith({json.dumps(address)})).id)")

        def found():
            go(popup, f"{pages}popup.html?tab={tab}")
            time.sleep(0.3)
            return js(b, popup, "[...document.querySelectorAll('li')].map(l => [l.querySelector('.name').title, l.querySelector('.detail').textContent])")

        def sniffing():
            wait_for(lambda: len(found()) >= 4, "four finds", 15)
            time.sleep(2)  # wrong ones may come late
            items = {u.split("/", 3)[3]: d for u, d in found()}
            want = {"data/list.txt": "Video stream", "cover.png": "Video stream", "clip.dat": "video", "api/track?id=7": "audio"}
            assert items.keys() == want.keys() and all(items[k].startswith(want[k]) for k in want), items

        def survives():
            """The browser stops the extension's script when idle. The list has to outlive that."""
            b.do("Target.closeTarget", targetId=next(t["targetId"] for t in b.targets("service_worker") if t["url"].startswith(pages)))
            wait_for(lambda: not [t for t in b.targets("service_worker") if t["url"].startswith(pages)], "the script to stop", 5)
            assert len(found()) == 4, found()

        def stream(path):
            found()
            old = set(got.glob("*.mp4"))
            js(b, popup, f"[...document.querySelectorAll('li')].find(l => l.querySelector('.name').title.endsWith({json.dumps(path)})).querySelector('button').click()")
            f = wait_for(lambda: set(got.glob("*.mp4")) - old, "video file").pop()

            def plays():
                out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration:stream=codec_type", "-of", "csv=p=0", f], capture_output=True, text=True).stdout.split()
                return sorted(out[:2]) == ["audio", "video"] and 5 < float(out[2]) < 7.5

            wait_for(plays, "video with sound", 10)

        def same(f):
            return f.exists() and hashlib.sha256(f.read_bytes()).digest() == hashlib.sha256(REPORT).digest()

        def click(link):
            b.do("Page.bringToFront", page)
            b.do("Runtime.evaluate", page, expression=f"document.getElementById('{link}').click()", userGesture=True)

        def taken(link, name):
            click(link)
            wait_for(lambda: same(got / name), f"{name} in the app")
            time.sleep(0.5)
            assert not list(saved.iterdir()), f"the browser saved it too: {list(saved.iterdir())}"
            assert not js(b, popup, "chrome.downloads.search({}).then(l => l.length)"), "the browser still lists it"

        def left(link, name):
            click(link)
            wait_for(lambda: same(saved / name), f"{name} in the browser")
            assert not (got / name).exists()
            wait_for(lambda: js(b, popup, "chrome.downloads.search({ state: 'in_progress' }).then(l => !l.length)"), "the browser to finish")
            for _ in range(20):
                try:
                    (saved / name).unlink()
                    break
                except PermissionError:
                    time.sleep(0.2)
            js(b, popup, "chrome.downloads.erase({}).then(() => 1)")

        def mouse(kind, x, y, held=0):
            b.do("Input.dispatchMouseEvent", page, type=kind, x=x, y=y, button="none" if kind == "mouseMoved" and not held else "left", buttons=held, clickCount=0 if kind == "mouseMoved" else 1)

        def hit(x, y):
            mouse("mouseMoved", x, y)
            mouse("mousePressed", x, y, 1)
            mouse("mouseReleased", x, y)

        def icon():
            return js(b, page, "(() => { const h = [...document.documentElement.children].findLast(e => e.style.zIndex === '2147483647'), r = h?.getBoundingClientRect(); return r?.width ? [r.left, r.top, r.width, r.height] : null })()")

        def steady():
            x = icon()
            time.sleep(0.4)
            return x if x and x == icon() else None

        def choose(row, rows):
            """Opens the menu of the player and clicks one of its lines."""
            old = set(got.glob("*"))
            x = wait_for(steady, "the button")
            hit(x[0] + 16, x[1] + 16)
            wait_for(lambda: (icon() or [0] * 4)[3] >= 32 + 8 + 12 + 50 + 36 * rows, "the list of qualities", 20)
            (root / "menu.png").write_bytes(base64.b64decode(b.do("Page.captureScreenshot", page)["data"]))
            x = icon()
            hit(x[0] + 60, x[1] + 32 + 8 + 6 + 50 + 36 * row + 18)
            return wait_for(lambda: [f for f in set(got.glob("*")) - old if f.is_file()], "the video", 40)[0]

        def movable():
            go(page, address + "/player")
            assert wait_for(steady, "the icon") == [596, 12, 32, 32], icon()
            b.do("Runtime.evaluate", page, expression="v.requestFullscreen()", userGesture=True)
            wait_for(lambda: js(b, page, "!!document.fullscreenElement") and not icon(), "the icon to hide in fullscreen", 5)
            js(b, page, "document.exitFullscreen()")
            wait_for(lambda: icon() == [596, 12, 32, 32], "the icon after fullscreen")
            mouse("mouseMoved", 612, 28)
            mouse("mousePressed", 612, 28, 1)
            for n in range(1, 21):
                mouse("mouseMoved", 612 - 10 * n, 28 + 4 * n, 1)
            mouse("mouseReleased", 412, 108)
            wait_for(lambda: icon() == [396, 92, 32, 32], "the icon at its new place", 5)
            go(page, address + "/player")
            assert wait_for(steady, "the icon after a reload") == [396, 92, 32, 32], icon()

        def shaped():
            """The sliders on the settings page change the icon on a page that is already open."""
            def slide(**to):
                go(popup, pages + "options.html")
                wait_for(lambda: js(b, popup, "!!document.getElementById('round')"), "the sliders")
                for name, value in to.items():
                    js(b, popup, f"(() => {{ const e = document.getElementById('{name}'); e.value = {value}; e.dispatchEvent(new Event('input')); e.dispatchEvent(new Event('change')) }})()")
                look = js(b, popup, "(() => { const c = getComputedStyle(document.querySelector('.square')); return [c.width, c.borderTopLeftRadius] })()")
                b.do("Page.bringToFront", page)
                return look

            go(page, address + "/player")
            wait_for(lambda: icon() == [596, 12, 32, 32], "the icon")
            assert slide(size=24, round=0) == ["24px", "12px"]
            wait_for(lambda: icon() == [604, 12, 24, 24], "a smaller icon", 5)
            assert slide(size=32, round=42) == ["32px", "2.56px"]
            wait_for(lambda: icon() == [596, 12, 32, 32], "the usual icon", 5)

        def best():
            assert choose(0, 2).stat().st_size > 1_000_000

        def quality():
            f = choose(5, 8)  # best, audio, 4K, 1440p, 1080p, 720p, 480p, all
            assert " 720p." in f.name, f.name

        def drag(x, y, to_x, to_y):
            mouse("mouseMoved", x, y)
            mouse("mousePressed", x, y, 1)
            mouse("mouseMoved", to_x, to_y, 1)
            mouse("mouseReleased", to_x, to_y)

        def in_frames():
            framed(lambda: go(page, f"http://localhost:{site.server_port}/outer"), lambda code: js(b, page, code), icon, lambda x, y: mouse("mouseMoved", x, y), drag, hit)
            assert choose(0, 2).stat().st_size > 1_000_000

        def feeds():
            go(page, f"http://test.x.com:{site.server_port}/feed")

            kept = home / "Snifang" / "downloads.json"
            feed(lambda code: js(b, page, code), drag, hit, lambda: [j["url"] for j in json.loads(kept.read_text("utf-8"))] if kept.exists() else [], found,
                 "https://x.com/one/status/1111", "https://x.com/three/status/3333")

        def photo():
            go(page, f"http://test.x.com:{site.server_port}/photos")
            time.sleep(1)
            for kind in ("mousePressed", "mouseReleased"):
                b.do("Input.dispatchMouseEvent", page, type=kind, x=200, y=150, button="right", buttons=2, clickCount=1)
            time.sleep(0.5)
            link = f"http://test.x.com:{site.server_port}/one/status/1111/photo/1"
            tab_now = f"(await chrome.tabs.query({{}})).find(t => t.url.endsWith('/photos'))"
            # The menu itself belongs to the system, so its event is sent by hand.
            js(b, popup, "chrome.runtime.sendMessage({ cmd: 'hello' })")
            wait_for(lambda: worker(f"(async () => {{ chrome.contextMenus.onClicked.dispatch({{ menuItemId: 'link', linkUrl: {json.dumps(link)}, frameId: 0 }}, {tab_now}); return 1 }})()"), "the menu")
            wait_for(lambda: same(got / "Under1.jpg"), "the picture")
            go(page, address + "/player")  # where the next tests go on

        def video_page():
            b.do("Network.setCookie", page, name="SOCS", value="CAI", domain=".youtube.com", path="/", secure=True)
            go(page, "https://www.youtube.com/watch?v=jNQXAC9IVRw")
            wait_for(lambda: js(b, page, "!!document.querySelector('video')?.currentSrc"), "the video")

        def youtube():
            video_page()
            f = choose(0, 4)
            print("    got", f.name, f.stat().st_size)

        def no_youtube():
            video_page()
            time.sleep(6)
            assert not icon(), "the store's edition has a button on YouTube"
            go(popup, f"{pages}popup.html?tab={tab}")
            said = js(b, popup, f"chrome.runtime.sendMessage({{ cmd: 'page', tabId: {tab} }})")
            assert said == {"ok": False, "error": "this edition does not download from YouTube"}, said
            assert found() == [], found()

        if YOUTUBE:
            connected()
        check("connects by itself" + ("" if STORE else ", after loading the files of a newer app"), connected)
        check("finds disguised streams, video and audio, and nothing else", sniffing)
        check("keeps its list when the browser stops its script", survives)
        check("downloads a playlist disguised as .txt", lambda: stream("list.txt"))
        check("downloads a playlist disguised as .png with pictures glued to its pieces", lambda: stream("cover.png"))
        check("takes over a file that needs cookies and referrer", lambda: taken("file", "report.zip"))
        check("takes over a link with a download attribute", lambda: taken("named", "notes.txt"))
        check("leaves a link that works once to the browser", lambda: left("once", "ticket.zip"))
        check("leaves a file behind a human check to the browser", lambda: left("human", "locked.zip"))
        check("the icon's size and shape can be changed", shaped)
        check("the icon shows by itself, hides in fullscreen and stays where it is dragged", movable)
        check("right click on a picture of X under its link", photo)
        check("button on a player that hides its address", best)
        check("a quality picked from the list", quality)
        check("a player in a frame: its button leaves the player, hides and downloads", in_frames)
        check("a feed: each video's own post, and quick pulls", feeds)
        if STORE:
            check("leaves YouTube alone", no_youtube, online=True)
        else:
            check("button on a real YouTube video", youtube, online=True)
        print("all passed" if not bad else f"{bad} failed; files in {root}")
    finally:
        for key, value in before.items():
            try:
                winreg.SetValue(winreg.HKEY_CURRENT_USER, key, winreg.REG_SZ, value) if value else winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
            except OSError:
                pass
        for key in parents:
            try:
                winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
            except OSError:
                pass
        if b:
            try:
                b.do("Browser.close")
                b.process.wait(8)
            except (AssertionError, OSError, subprocess.TimeoutExpired):
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(b.process.pid)], capture_output=True)
        if window and window.poll() is None:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(window.pid)], capture_output=True)
            window.wait()
    if not bad:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
