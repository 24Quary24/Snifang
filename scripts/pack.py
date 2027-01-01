"""Puts the built app and the Firefox extension in dist.

Usage: python scripts/pack.py [build/snifang.exe] [signed.xpi]
With a file signed by Mozilla, that one is used instead of packing the extension folder.
"""
import hashlib
import json
import pathlib
import shutil
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
dist = ROOT / "dist"
dist.mkdir(exist_ok=True)
version = json.loads((ROOT / "extension" / "manifest.json").read_text("utf-8"))["version"]
if f'VERSION: str = "{version}"' not in (ROOT / "src" / "update.blood").read_text("utf-8"):
    sys.exit(f"the extension is {version}, but src/update.blood has another version")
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
# Firefox browsers read this to update the extension by themselves.
digest = hashlib.sha256((dist / "snifang.xpi").read_bytes()).hexdigest()
link = f"https://github.com/24Quary24/Snifang/releases/download/v{version}/snifang.xpi"
(dist / "updates.json").write_text(json.dumps({"addons": {"snifang@snifang.app": {"updates": [
    {"version": version, "update_link": link, "update_hash": f"sha256:{digest}"}]}}}, indent=2), "utf-8")
print(*(f"{f.name} {f.stat().st_size:,} bytes" for f in dist.iterdir()), sep="\n")
