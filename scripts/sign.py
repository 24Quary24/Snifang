"""Signs the files of a release, so that the app accepts them as an update.

Usage: python scripts/sign.py KEY.pem [dist]
Writes dist/signed.txt. The key must be one of those in src/signed.blood. It is never part of the project.
"""
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
key = pathlib.Path(sys.argv[1]).resolve()
dist = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "dist"
version = re.search(r'pub const VERSION: str = "([\d.]+)"', (ROOT / "src" / "update.blood").read_text("utf-8"))[1]
known = re.search(r"const MAKER: .*", (ROOT / "src" / "signed.blood").read_text("utf-8"))[0]
public = subprocess.run(["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"], capture_output=True, check=True).stdout[-32:]
if public.hex() not in known:
    sys.exit("the app does not know this key")
text = f"snifang {version}\n"
for name in ("snifang.exe", "snifang.xpi", "snifang-setup.exe", "snifang-linux-x64", "snifang-linux-x64.tar.gz"):
    text += f"{hashlib.sha256((dist / name).read_bytes()).hexdigest()}  {name}\n"
with tempfile.TemporaryDirectory() as folder:
    message = pathlib.Path(folder, "text")
    message.write_bytes(text.encode())
    signature = subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", message], capture_output=True, check=True).stdout
(dist / "signed.txt").write_bytes((text + f"signature {signature.hex()}\n").encode())
print(f"signed version {version}")
