"""Builds the program that downloads torrents, which the app then carries.

Usage: python scripts/torrent.py
Needs Visual Studio 2022 or newer with C++, CMake, Ninja and Git. vcpkg fetches and builds libtorrent,
Boost and OpenSSL, which takes about 15 minutes the first time. The result is
build/torrent/snifang-torrent.exe. It needs no other files and runs on any 64-bit processor.
"""
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "src" / "torrent"
WORK = ROOT / "build" / "torrent"
VCPKG = WORK / "vcpkg"
TRIPLET = "x64-snif"
# The state of vcpkg's recipes, and so the exact versions and checksums of everything.
COMMIT = "e9adee4ffe1961b5fcb1376b7c330f996067612b"


def run(*command, **more):
    print(">", *command, flush=True)
    subprocess.run([str(c) for c in command], check=True, **more)


def compiler():
    """The environment of the newest Visual Studio 2022 compiler."""
    found = subprocess.run([pathlib.Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe", "-products", "*", "-version", "[17,18)",
                            "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-latest", "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    if not found:
        sys.exit("Visual Studio 2022 with C++ was not found")
    script = pathlib.Path(found) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
    lines = subprocess.run(f'"{script}" >nul && set', shell=True, capture_output=True, text=True, check=True).stdout.splitlines()
    return dict(line.split("=", 1) for line in lines if "=" in line)


os.environ["VCPKG_DISABLE_METRICS"] = "1"
# The compiler puts the names of source files into the program. This cuts off the folder of the project, which can
# contain the name of whoever builds it. Given this way, because OpenSSL also writes its ordinary options down.
os.environ["_CL_"] = f'"/d1trimfile:{ROOT}"'
WORK.mkdir(parents=True, exist_ok=True)
if not (VCPKG / ".git").exists():
    VCPKG.mkdir(exist_ok=True)
    run("git", "init", "-q", VCPKG)
    run("git", "-C", VCPKG, "fetch", "-q", "--depth", "1", "https://github.com/microsoft/vcpkg.git", COMMIT)
    run("git", "-C", VCPKG, "checkout", "-q", "FETCH_HEAD")
if not (VCPKG / "vcpkg.exe").exists():
    run("cmd", "/c", VCPKG / "bootstrap-vcpkg.bat", "-disableMetrics")
# Without WebTorrent, which Snifang does not use.
run(VCPKG / "vcpkg.exe", "install", f"libtorrent[core]:{TRIPLET}", f"--overlay-triplets={SOURCE}", f"--host-triplet={TRIPLET}")
env = compiler()
run("cmake", "-S", SOURCE, "-B", WORK / "out", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_COMPILER=cl", f"-DCMAKE_TOOLCHAIN_FILE={VCPKG / 'scripts/buildsystems/vcpkg.cmake'}",
    f"-DVCPKG_TARGET_TRIPLET={TRIPLET}", f"-DVCPKG_OVERLAY_TRIPLETS={SOURCE}", env=env)
run("cmake", "--build", WORK / "out", env=env)
made = WORK / "out" / "snifang-torrent.exe"
if any(str(folder).encode() in made.read_bytes() for folder in (ROOT, pathlib.Path.home())):
    sys.exit(f"{made} contains the name of a folder on this computer. Delete {VCPKG / 'installed'} and run this again")
target = WORK / "snifang-torrent.exe"
if not target.exists() or target.read_bytes() != made.read_bytes():
    target.write_bytes(made.read_bytes())
share = VCPKG / "installed" / TRIPLET / "share"
notices = "snifang-torrent.exe contains these programs, which have their own licences.\n"
for name, folder in (("libtorrent (libtorrent.org)", "libtorrent"), ("OpenSSL (openssl.org)", "openssl"), ("Boost (boost.org)", "boost-asio")):
    notices += f"\n{'=' * 78}\n{name}\n{'=' * 78}\n\n" + (share / folder / "copyright").read_text("utf-8").strip() + "\n"
(WORK / "snifang-torrent-licenses.txt").write_text(notices, "utf-8")
print(f"{target} {target.stat().st_size:,} bytes")
