"""Puts the built app and the extensions in dist.

Usage: python scripts/pack.py [build/snifang.exe] [signed.xpi]
With a file signed by Mozilla, that one is used instead of packing the extension folder.
dist/catalog gets the file for Mozilla's catalog. It differs because the catalog does the updates,
needs its own version number, and forbids keeping anything from private windows.
It also gets the edition for the Chrome Web Store, which cannot download from YouTube because the
store forbids that. The app itself carries the full edition for Chromium browsers.
"""
import hashlib
import json
import pathlib
import re
import shutil
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
dist = ROOT / "dist"
dist.mkdir(exist_ok=True)
version = json.loads((ROOT / "extension" / "manifest.json").read_text("utf-8"))["version"]
numbers = dict(re.findall(r'pub const (VERSION|ADDON): str = "([\d.]+)"', (ROOT / "src" / "update.blood").read_text("utf-8")))
if numbers["ADDON"] != version:
    sys.exit(f"the extension is {version}, but src/update.blood expects {numbers['ADDON']}")
chromium = json.loads((ROOT / "extension-chromium" / "manifest.json").read_text("utf-8"))
if chromium["version"] != version:
    sys.exit(f"the Chromium extension is {chromium['version']}, but the Firefox one is {version}")
# What the app carries: the name in the extension's folder, and where the file comes from.
carried = (ROOT / "src" / "native" / "addon_files.h").read_text("utf-8")
sources = re.findall(r'#embed "\.\./\.\./(.+?)"', carried)
names = re.findall(r'\{ NAME\("(.+?)"\), ', carried)
layout = {n: (ROOT / s).read_bytes() for n, s in zip(names, sources, strict=True)}
exe = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build" / "snifang.exe"
program = exe.read_bytes()
if old := [n for n, data in layout.items() if data not in program]:
    sys.exit(f"{exe} carries an older extension ({', '.join(old)}). Delete .blood and build it again")
helper = ROOT / "build" / "torrent" / "snifang-torrent.exe"
if b"This belongs to Snifang, which starts it for torrents." not in program or (helper.exists() and helper.read_bytes() not in program):
    sys.exit(f"{exe} does not carry the current torrent program. Run scripts/torrent.py, delete .blood and build it again")
# Blood builds for processors from 2013 on unless told otherwise. Those builds are full of this instruction.
# Only the app's own code counts: the torrent program it carries looks at the processor by itself.
at = program.index(b".text\0\0\0")
size, start = (int.from_bytes(program[at + n:at + n + 4], "little") for n in (16, 20))
if len(re.findall(rb"\xc4[\x43\x63\xc3\xe3]\x7b\xf0", program[start:start + size])) > 100:
    sys.exit(f"{exe} does not run on older processors. Build it with BLOOD_CPU=x86-64")
shutil.copy2(exe, dist / "snifang.exe")
if len(sys.argv) > 2:
    with zipfile.ZipFile(sys.argv[2]) as z:
        signed = json.loads(z.read("manifest.json"))["version"]
        if signed != version or "META-INF/mozilla.rsa" not in z.namelist():
            sys.exit(f"{sys.argv[2]} is version {signed}, or not signed by Mozilla")
    shutil.copy2(sys.argv[2], dist / "snifang.xpi")
else:
    with zipfile.ZipFile(dist / "snifang.xpi", "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted((ROOT / "extension").iterdir()):
            if f.is_file() and f.name != "package.json":  # that one is only for the Node tests
                z.write(f, f.name)
(dist / "catalog").mkdir(exist_ok=True)
with zipfile.ZipFile(dist / "catalog" / "snifang-catalog.xpi", "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted((ROOT / "extension").iterdir()):
        if f.name == "manifest.json":
            m = json.loads(f.read_text("utf-8"))
            m["version"] += ".1"
            m["incognito"] = "not_allowed"
            del m["browser_specific_settings"]["gecko"]["update_url"]
            z.writestr(f.name, json.dumps(m, indent=2))
        elif f.is_file() and f.name != "package.json":
            z.write(f, f.name)
# The store names the extension itself, so it refuses a key. YouTube's pages are left alone entirely.
del chromium["key"]
chromium["permissions"].remove("scripting")
for s in chromium["content_scripts"]:
    s["exclude_matches"] = ["*://*.youtube.com/*", "*://*.youtube-nocookie.com/*"]
edition = layout["edition.js"].replace(b"YOUTUBE = true", b"YOUTUBE = false")
if edition == layout["edition.js"]:
    sys.exit("extension-chromium/edition.js has no switch for YouTube")
store = {**layout, "manifest.json": json.dumps(chromium, indent=2).encode(), "edition.js": edition}
with zipfile.ZipFile(dist / "catalog" / "snifang-chrome-store.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for n, data in store.items():
        z.writestr(n, data)
# Firefox browsers read this to update the extension by themselves.
digest = hashlib.sha256((dist / "snifang.xpi").read_bytes()).hexdigest()
link = f"https://github.com/24Quary24/Snifang/releases/download/v{numbers["VERSION"]}/snifang.xpi"
(dist / "updates.json").write_text(json.dumps({"addons": {"snifang@snifang.app": {"updates": [
    {"version": version, "update_link": link, "update_hash": f"sha256:{digest}"}]}}}, indent=2), "utf-8")
print(*(f"{f.name} {f.stat().st_size:,} bytes" for f in sorted(dist.rglob("*")) if f.is_file()), sep="\n")
