"""Builds the two programs that Snifang for Linux carries: one for torrents, one that opens archives.

Usage: python3 scripts/linux_helpers.py [folder for vcpkg]
Needs GCC, CMake, Ninja, Git, curl, zip, autoconf, automake, libtool, bison and flex. vcpkg fetches
and builds libtorrent, Boost, OpenSSL and libarchive, which takes about 15 minutes the first time.
The results in build/torrent only need the C library of the system this runs on, or a newer one.
"""
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "src" / "torrent"
WORK = ROOT / "build" / "torrent"
VCPKG = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else WORK / "vcpkg-linux"
TRIPLET = "x64-snif-linux"
# The same state of vcpkg's recipes as in scripts/torrent.py.
COMMIT = "e9adee4ffe1961b5fcb1376b7c330f996067612b"


def run(*command):
    print(">", *command, flush=True)
    subprocess.run([str(c) for c in command], check=True)


os.environ["VCPKG_DISABLE_METRICS"] = "1"
WORK.mkdir(parents=True, exist_ok=True)
if not (VCPKG / ".git").exists():
    VCPKG.mkdir(parents=True, exist_ok=True)
    run("git", "init", "-q", VCPKG)
    run("git", "-C", VCPKG, "fetch", "-q", "--depth", "1", "https://github.com/microsoft/vcpkg.git", COMMIT)
    run("git", "-C", VCPKG, "checkout", "-q", "FETCH_HEAD")
if not (VCPKG / "vcpkg").exists():
    run(VCPKG / "bootstrap-vcpkg.sh", "-disableMetrics")
run(VCPKG / "vcpkg", "install", f"libtorrent[core]:{TRIPLET}", f"libarchive[core,bzip2,lzma,zstd]:{TRIPLET}", f"--overlay-triplets={SOURCE}", f"--host-triplet={TRIPLET}")
run("cmake", "-S", SOURCE, "-B", WORK / "out-linux", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_TOOLCHAIN_FILE={VCPKG / 'scripts/buildsystems/vcpkg.cmake'}",
    f"-DVCPKG_TARGET_TRIPLET={TRIPLET}", f"-DVCPKG_OVERLAY_TRIPLETS={SOURCE}")
run("cmake", "--build", WORK / "out-linux")
share = VCPKG / "installed" / TRIPLET / "share"
notices = "snifang-torrent and snifang-unpack contain these programs, which have their own licences.\n"
for name, folder in (("libtorrent (libtorrent.org)", "libtorrent"), ("OpenSSL (openssl.org)", "openssl"), ("Boost (boost.org)", "boost-asio"), ("libarchive (libarchive.org)", "libarchive"),
                     ("XZ Utils (tukaani.org/xz)", "liblzma"), ("bzip2 (sourceware.org/bzip2)", "bzip2"), ("Zstandard (github.com/facebook/zstd)", "zstd"), ("zlib (zlib.net)", "zlib")):
    notices += f"\n{'=' * 78}\n{name}\n{'=' * 78}\n\n" + (share / folder / "copyright").read_text("utf-8", "replace").strip() + "\n"
(WORK / "snifang-helpers-licenses.txt").write_text(notices, "utf-8")
for name in ("snifang-torrent", "snifang-unpack"):
    shutil.copy2(WORK / "out-linux" / name, WORK / name)
    print(f"{WORK / name} {(WORK / name).stat().st_size:,} bytes")
