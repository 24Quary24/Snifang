"""Puts the built app and the Zen extension in dist. Usage: python scripts/pack.py"""
import pathlib
import shutil
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
dist = ROOT / "dist"
dist.mkdir(exist_ok=True)
shutil.copy2(ROOT / "build" / "snifang.exe", dist / "snifang.exe")
with zipfile.ZipFile(dist / "snifang.xpi", "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted((ROOT / "extension").iterdir()):
        if f.is_file() and f.name != "package.json":  # that one is only for the Node tests
            z.write(f, f.name)
print(*(f"{f.name} {f.stat().st_size:,} bytes" for f in dist.iterdir()), sep="\n")
