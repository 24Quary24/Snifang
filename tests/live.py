"""Broadcasts and video playlists, recorded from a local server that ffmpeg feeds.

python -I tests/live.py EXE [words of a test's name]   needs yt-dlp, ffmpeg and ffprobe on the PATH
"""
import concurrent.futures
import contextlib
import functools
import http.server
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
WIN = os.name == "nt"
if WIN:
    import ctypes
    from ctypes import wintypes
else:
    import linux_desktop
OWN = "Snifang" if WIN else "snifang"
HIDDEN = subprocess.STARTUPINFO(dwFlags=1, wShowWindow=0) if WIN else None


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


def wait_for(check, what, seconds=40):
    deadline = time.time() + seconds
    while not (got := check()):
        assert time.time() < deadline, f"timed out: {what}"
        time.sleep(0.2)
    return got


def probe(path):
    """Codecs and length of a file, which must also play without errors."""
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name:format=format_name,duration", "-of", "json", str(path)], capture_output=True, text=True, check=True)
    info = json.loads(out.stdout)
    play = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", str(path), "-f", "null", "-"], capture_output=True, text=True)
    assert play.returncode == 0, play.stderr
    return sorted(s["codec_name"] for s in info["streams"]), float(info["format"]["duration"]), info["format"]["format_name"]


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    root = pathlib.Path(tempfile.mkdtemp(prefix="dm-live-"))
    web = root / "web"
    web.mkdir()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=str(web)))
    server.daemon_threads = True
    server.handle_error = lambda *a: None
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_port}"
    casts = []

    def cast(name, kind, seconds, live=True):
        """Starts a broadcast, or makes a whole video, and returns its address."""
        (web / name).mkdir()
        out = web / name / ("show." + kind)
        how = (["-f", "hls", "-hls_time", "1", "-hls_list_size", "6" if live else "0"] if kind == "m3u8"
               else ["-f", "dash", "-seg_duration", "1"] + (["-window_size", "6", "-extra_window_size", "4"] if live else []))
        args = ["ffmpeg", "-nostdin", "-v", "error"] + (["-re"] if live else []) + ["-f", "lavfi", "-i", "testsrc2=s=320x180:r=25"] + (["-re"] if live else []) + [
            "-f", "lavfi", "-i", "sine", "-c:v", "libx264", "-preset", "ultrafast", "-g", "25", "-c:a", "aac", "-t", str(seconds), *how, out.as_posix()]
        p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if live:
            casts.append(p)
            wait_for(out.exists, "the broadcast")
            time.sleep(3)
        else:
            assert p.wait(60) == 0
        return f"{base}/{name}/show.{kind}"

    def env_of(home):
        if WIN:
            return {**os.environ, "LOCALAPPDATA": str(home), "USERPROFILE": str(home), "SNIFANG_TEST": "1"}
        return {**linux_desktop.environment(home), "LOCALAPPDATA": str(home), "USERPROFILE": str(home), "SNIFANG_TEST": "1"}

    class App:
        def __init__(self, name, **settings):
            self.home = root / name
            self.own = self.home / OWN
            self.own.mkdir(parents=True)
            self.folder = self.home / "got"
            (self.own / "settings.json").write_text(json.dumps({"welcomed": True, "folder": self.folder.as_posix(), "ytdlp_auto": False, **settings}))
            self.env = env_of(self.home)
            # The yt-dlp that the app installs. One from a Python of the Microsoft Store outlives the app.
            kit = os.environ.get("SNIFANG_KIT")
            if kit:
                shutil.copytree(kit, self.own / "tools")
            self.open()

        def open(self):
            self.window = subprocess.Popen([exe], env=self.env, startupinfo=HIDDEN)
            wait_for((self.own / ".window.lock.lock").exists, "window start")
            time.sleep(0.5)

        def close(self):
            self.window.kill()
            self.window.wait()

        def send(self, url, media=True, **more):
            raw = json.dumps({"url": url, "headers": [], "media": media, "name": "", **more}).encode()
            p = subprocess.run([exe, "host.json", "snifang@snifang.app"], input=struct.pack("<I", len(raw)) + raw, capture_output=True, env=self.env, timeout=30)
            assert json.loads(p.stdout[4:])["ok"], p.stdout

        def job(self):
            for _ in range(30):
                with contextlib.suppress(OSError, ValueError, IndexError):
                    return json.loads((self.own / "downloads.json").read_text("utf-8"))[0]
                time.sleep(0.1)
            return {"state": "", "live": False, "error": ""}

        def recording(self, least=500_000, saved=False):
            """Waits until it has recorded something."""
            def enough():
                job = self.job()
                assert job["state"] != "Failed", job["error"]
                return job["live"] and sum(f.stat().st_size for f in [*self.folder.glob(".snifang-*/*"), *(self.folder.glob("*.mp4") if saved else [])]) >= least
            wait_for(enough, "the recording")

        def done(self, seconds=60):
            def ended():
                job = self.job()
                assert job["state"] != "Failed", job["error"]
                return job["state"] == "Done" and job
            return wait_for(ended, "the end", seconds)

        def stop(self):
            click(self.window.pid, 400, 383)

        def files(self):
            return sorted(f.name for f in self.folder.iterdir())

    def click(pid, x, y):
        """Clicks in the small window, which is 480 wide."""
        found = wait_for(lambda: [(t, w) for t, w in windows(pid) if t.startswith("Download ")], "the small window")
        w = found[0][1]
        if not WIN:
            linux_desktop.click(pid, w, x, y - 36)
            return
        user = ctypes.windll.user32
        w = ctypes.c_void_p(w)
        user.SetWindowLongW(w, -20, user.GetWindowLongW(w, -20) | 0x80 | 0x08000000)
        user.SetWindowPos(w, None, -6000, 0, 0, 0, 0x1 | 0x4 | 0x10 | 0x40)
        time.sleep(1)
        size = wintypes.RECT()
        user.GetClientRect(w, ctypes.byref(size))
        at = int(y * size.right / 480) << 16 | int(x * size.right / 480)
        for message, button in ((0x200, 0), (0x201, 1), (0x202, 0)):
            user.PostMessageW(w, message, button, at)
            time.sleep(0.08)

    def windows(pid):
        if not WIN:
            return [(t, w) for t, w, _ in linux_desktop.windows_of(pid)]
        user, found = ctypes.windll.user32, []

        def each(w, _):
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(w, ctypes.byref(owner))
            if owner.value == pid:
                text = ctypes.create_unicode_buffer(200)
                user.GetWindowTextW(w, text, 200)
                found.append((text.value, w))
            return True
        user.EnumWindows(ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)(each), 0)
        return found

    @contextlib.contextmanager
    def app(name, **settings):
        a = App(name, **settings)
        try:
            yield a
        finally:
            a.close()

    BOTH = ["aac", "h264"]

    def stopped(kind):
        url = cast("stop-" + kind, kind, 100)
        with app("stop-" + kind) as a:
            a.send(url)
            a.recording(saved=kind == "mpd")
            a.stop()
            path = pathlib.Path(a.done()["path"])
            codecs, seconds, form = probe(path)
            assert path.suffix == ".mp4" and "mp4" in form and codecs == BOTH, (path, codecs, seconds, form)
            # Some builds of ffmpeg crash while they read a live mpd. The recording then goes on in another file.
            parts = [probe(a.folder / n) for n in a.files()] if kind == "mpd" else [(codecs, seconds, form)]
            assert sum(p[1] for p in parts) > 3 and all(p[0] == BOTH for p in parts), parts
            assert path.name in a.files() and (kind == "mpd" or len(a.files()) == 1), a.files()

    def ends():
        url = cast("ends", "m3u8", 25)
        with app("ends", video_file="Mkv") as a:
            a.send(url)
            path = pathlib.Path(a.done(90)["path"])
            codecs, seconds, form = probe(path)
            assert path.suffix == ".mkv" and "matroska" in form and codecs == BOTH and seconds > 8, (path, codecs, seconds)
            assert a.files() == [path.name], a.files()

    def closed():
        url = cast("closed", "m3u8", 100)
        with app("closed") as a:
            a.send(url)
            a.recording()
            a.close()
            a.open()
            wait_for(lambda: a.files() and any(n.endswith(".mp4") for n in a.files()), "the first part")
            a.recording()
            a.stop()
            a.done()
            assert len(a.files()) == 2 and all(probe(a.folder / n)[0] == BOTH for n in a.files()), a.files()

    def breaks():
        """The program that records dies. What there is must be kept, and the recording go on."""
        url = cast("breaks", "m3u8", 100)
        with app("breaks") as a:
            a.send(url)
            a.recording()
            kill_recorder("breaks/show.m3u8")
            wait_for(lambda: any(n.endswith(".mp4") for n in a.files()), "the first part")
            a.recording()
            a.stop()
            a.done()
            assert len(a.files()) == 2 and all(probe(a.folder / n)[0] == BOTH for n in a.files()), a.files()

    def recorders(mark):
        """Programs that still record something of this test."""
        time.sleep(2)
        if WIN:
            p = subprocess.run(["powershell", "-NoProfile", "-Command", f"(Get-CimInstance Win32_Process -Filter \"Name='ffmpeg.exe'\" | Where-Object {{ $_.CommandLine -like '*{mark}*' }}).ProcessId"], capture_output=True, text=True, check=True)
        else:
            p = subprocess.run(["pgrep", "-f", f"ffmpeg.*{mark}"], capture_output=True, text=True)
        return p.stdout.split()

    def kill_recorder(mark):
        if WIN:
            subprocess.run(["powershell", "-NoProfile", "-Command", f"Get-CimInstance Win32_Process -Filter \"Name='ffmpeg.exe'\" | Where-Object {{ $_.CommandLine -like '*http*{mark}*' }} | ForEach-Object {{ Stop-Process -Id $_.ProcessId -Force }}"], check=True)
        else:
            subprocess.run(["pkill", "-9", "-f", f"ffmpeg.*http.*{mark}"], check=True)

    def playlist(kind, save, ext):
        """The link of a playlist, clicked like any file, becomes the video."""
        url = cast(f"list-{kind}-{save}", kind, 12, live=False)
        with app(f"list-{kind}-{save}", video_file=save) as a:
            a.send(url, media=False)
            path = pathlib.Path(a.done()["path"])
            codecs, seconds, _ = probe(path)
            assert path.suffix == ext and codecs == BOTH and 11 < seconds < 13, (path, codecs, seconds)
            assert a.files() == [path.name], a.files()

    tests = {
        "a broadcast is stopped and saved": lambda: stopped("m3u8"),
        "a broadcast from an mpd": lambda: stopped("mpd"),
        "a broadcast ends by itself, as mkv": ends,
        "closing the app keeps the recording": closed,
        "a recording that breaks off goes on": breaks,
        "an m3u8 link becomes an mp4": lambda: playlist("m3u8", "Original", ".mp4"),
        "an m3u8 link becomes an mkv": lambda: playlist("m3u8", "Mkv", ".mkv"),
        "an mpd link becomes an mkv": lambda: playlist("mpd", "Mkv", ".mkv"),
    }
    tests = {k: v for k, v in tests.items() if all(word in k for word in sys.argv[2:])}
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        jobs = {name: pool.submit(fn) for name, fn in tests.items()}
        for name, job in jobs.items():
            try:
                job.result()
                print(f"PASS {name}", flush=True)
            except Exception as e:  # report every failing test, not just the first
                bad += 1
                print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
    for p in casts:
        p.kill()
    left = recorders(root.name)
    if left:
        bad += 1
        print("FAIL nothing goes on recording:", left)
    if not WIN:
        linux_desktop.stop()
    print(f"{len(tests) - bad}/{len(tests)} passed" + (f"; files in {root}" if bad else ""))
    if not bad:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
