"""Puts the built app and the Zen extension in dist. Usage: python scripts/pack.py [build/snifang.exe]"""
import pathlib
import shutil
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
dist = ROOT / "dist"
dist.mkdir(exist_ok=True)
shutil.copy2(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build" / "snifang.exe", dist / "snifang.exe")
with zipfile.ZipFile(dist / "snifang.xpi", "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted((ROOT / "extension").iterdir()):
        if f.is_file() and f.name != "package.json":  # that one is only for the Node tests
            z.write(f, f.name)
print(*(f"{f.name} {f.stat().st_size:,} bytes" for f in dist.iterdir()), sep="\n")
