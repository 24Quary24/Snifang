"""Puts the built app and the Firefox extension in dist.

Usage: python scripts/pack.py [build/snifang.exe] [signed.xpi]
With a file signed by Mozilla, that one is used instead of packing the extension folder.
dist/catalog gets the file for Mozilla's catalog. It differs because the catalog does the updates,
needs its own version number, and forbids keeping anything from private windows.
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
shutil.copy2(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build" / "snifang.exe", dist / "snifang.exe")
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
# Firefox browsers read this to update the extension by themselves.
digest = hashlib.sha256((dist / "snifang.xpi").read_bytes()).hexdigest()
link = f"https://github.com/24Quary24/Snifang/releases/download/v{numbers["VERSION"]}/snifang.xpi"
(dist / "updates.json").write_text(json.dumps({"addons": {"snifang@snifang.app": {"updates": [
    {"version": version, "update_link": link, "update_hash": f"sha256:{digest}"}]}}}, indent=2), "utf-8")
print(*(f"{f.name} {f.stat().st_size:,} bytes" for f in sorted(dist.rglob("*")) if f.is_file()), sep="\n")
