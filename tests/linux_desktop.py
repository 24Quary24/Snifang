"""What the tests need from a desktop on Linux: an invisible screen for each app, its windows, and clicks.

Needs Xvfb, openbox, xdotool, wmctrl and xprop.
"""
import itertools
import os
import pathlib
import re
import signal
import subprocess
import time

QUIET = {"stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
started = []


numbers = itertools.count(100 + os.getpid() % 400 * 50)


def screen():
    """Starts a screen with a window manager. Returns its name for DISPLAY."""
    # Xvfb's own choice would be one that WSL already uses.
    number = next(n for n in numbers if not os.path.exists(f"/tmp/.X11-unix/X{n}"))
    started.append(subprocess.Popen(["Xvfb", f":{number}", "-screen", "0", "1400x900x24", "-nolisten", "tcp"], **QUIET))
    for _ in range(100):
        if os.path.exists(f"/tmp/.X11-unix/X{number}"):
            break
        time.sleep(0.05)
    started.append(subprocess.Popen(["openbox"], env={**os.environ, "DISPLAY": f":{number}"}, **QUIET))
    time.sleep(0.3)
    return f":{number}"


def stop():
    for p in reversed(started):
        p.kill()
        p.wait()


def environment(home):
    """Variables that give a program a home and a screen of its own."""
    return {**{k: v for k, v in os.environ.items() if k != "WAYLAND_DISPLAY"}, "HOME": str(home), "XDG_DATA_HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"), "DISPLAY": screen()}


def variables(pid):
    return dict(x.split("=", 1) for x in pathlib.Path(f"/proc/{pid}/environ").read_bytes().decode().split("\0") if "=" in x)


def ask(env, *command):
    return subprocess.run(command, env=env, capture_output=True, text=True, timeout=10).stdout


def windows_of(pid):
    """Titles, numbers and visibility of a program's windows, front to back."""
    try:
        env = variables(pid)
    except OSError:
        return []
    order = re.findall(r"0x[0-9a-f]+", ask(env, "xprop", "-root", "_NET_CLIENT_LIST_STACKING").partition("#")[2])
    found = []
    for w in reversed(order):
        about = ask(env, "xprop", "-id", w, "_NET_WM_PID", "_NET_WM_NAME")
        owner, title = re.search(r"_NET_WM_PID\(CARDINAL\) = (\d+)", about), re.search(r'_NET_WM_NAME\(UTF8_STRING\) = "(.*)"', about)
        if owner and title and int(owner[1]) == pid and title[1].startswith(("Snifang", "Download ")):
            found.append((title[1], w, True))
    return found


def close(pid, w):
    subprocess.run(["wmctrl", "-i", "-c", w], env=variables(pid), check=True, timeout=10)


def lower(pid, w):
    env = variables(pid)
    subprocess.run(["xdotool", "windowlower", w], env=env, check=True, timeout=10)


def click(pid, w, x, y):
    env = variables(pid)
    subprocess.run(["xdotool", "windowraise", w, "mousemove", "--window", w, str(x), str(y), "sleep", "0.15", "click", "1"], env=env, check=True, timeout=10)


def write(pid, text):
    subprocess.run(["xdotool", "type", "--delay", "20", text], env=variables(pid), check=True, timeout=30)
    time.sleep(0.5)


def running(program):
    """Process ids of a program, by its full path, without the ones that only watch over another."""
    found = []
    for p in pathlib.Path("/proc").iterdir():
        try:
            if p.name.isdigit() and os.readlink(p / "exe") == str(program) and b"--watch" not in (p / "cmdline").read_bytes():
                found.append(int(p.name))
        except OSError:
            pass
    return found


def children(pid, name):
    found = []
    for p in pathlib.Path("/proc").iterdir():
        try:
            # "1234 (name) S 1 ...", with the parent as the second word after the name.
            if p.name.isdigit() and int((p / "stat").read_text().rpartition(")")[2].split()[1]) == pid and os.readlink(p / "exe").endswith("/" + name):
                found.append(int(p.name))
        except OSError:
            pass
    return found


def kill(pid):
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def crash(pid):
    os.kill(pid, signal.SIGSEGV)
